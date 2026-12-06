# AT32F403A VS Code + CMake Environment Setup — Implementation Plan

> **For agentic workers:** REQUIRED SUB-SKILL: Use superpowers:subagent-driven-development (recommended) or superpowers:executing-plans to implement this plan task-by-task. Steps use checkbox (`- [ ]`) syntax for tracking.

**Goal:** Make this AT32F403A project configure, build, flash, and debug from VS Code using standard CMake Tools + Cortex-Debug, with no dependency on the Artery AT32 VS Code extension.

**Architecture:** Use the GCC 14.3.1 and Ninja 1.13.2 already shipped in the STM32Cube CLT bundle, exposed through the user `PATH`. Build through the project's existing CMake presets. Flash/debug through Cortex-Debug driving Artery's standalone OpenOCD 2.0.9 package over CMSIS-DAP (DAP-Link). Project-local `.vscode/` files hold all bindings; no machine-wide debugger settings beyond `PATH`.

**Tech Stack:** CMake 4.3.x, Ninja 1.13.2, arm-none-eabi-gcc/gdb 14.3.1, Artery OpenOCD 2.0.9, VS Code CMake Tools 1.25.10, C/C++ 1.35.6, Cortex-Debug 1.12.1.

**Spec:** Design agreed in conversation on 2026-12-06 (option 1 on both sides; DAP-Link; AT32 extension not used). No separate spec file.

**Repo note:** This directory is not a git repository, so commit steps are omitted throughout.

## Global Constraints

- GCC bin dir: `C:\Users\aditr\AppData\Local\stm32cube\bundles\gnu-tools-for-stm32\14.3.1+st.2\bin`
- Ninja bin dir: `C:\Users\aditr\AppData\Local\stm32cube\bundles\ninja\1.13.2+st.1\bin`
- OpenOCD install dir: `C:\Users\aditr\tools\at32-openocd` (new, empty before extraction)
- OpenOCD package URL: `https://www.arterytek.com/download/AT32%20IDE/OpenOCD_Windows_x86-64_V2.0.9.zip`
- Build preset: `Debug`, binary dir `build/Debug`, ELF `AT32F403A_Synchronous_Buck_DEM.elf`
- Probe: DAP-Link (CMSIS-DAP), SWD transport, target config `at32f403axG.cfg` (AT32F403A, 1 MB flash)
- Do not reference or invoke anything inside `arterytek.at32-vscode-ide`.
- Never truncate or rewrite the user `PATH`: read the User-scope value, append missing entries, write back.

## Review Focus

- VS Code started before the PATH change keeps the old environment; the user must fully quit and reopen it.
- A stale failed CMake cache in `build/Debug` masks a correct setup; must be deleted before verification.
- The OpenOCD zip may extract with a nested top-level folder, shifting `bin/` and `scripts/`.
- The AT32 target config may or may not select SWD itself; `transport select swd` must be supplied if it does not.
- Wrong target config variant (`xG` vs another suffix) silently flashes the wrong flash geometry.
- Project settings must override the user-level `C_Cpp.intelliSenseEngine: disabled`, or there is no code intelligence.

---

### Task 1: Back up and extend the user PATH

**Files:**
- Create: `C:\Users\aditr\at32-setup-backup-2026-12-06\user-path.txt`
- Create: `C:\Users\aditr\at32-setup-backup-2026-12-06\settings.json`
- Modify: User environment variable `Path` (User scope), via registry-backed API

**Interfaces:**
- Produces: `arm-none-eabi-gcc`, `arm-none-eabi-gdb`, `arm-none-eabi-objcopy`, `ninja` resolvable from any process started after VS Code restart.

- [ ] **Step 1: Back up current state**

```powershell
$backup = 'C:\Users\aditr\at32-setup-backup-2026-12-06'
New-Item -ItemType Directory -Force $backup | Out-Null
[Environment]::GetEnvironmentVariable('Path','User') | Set-Content -Encoding utf8 "$backup\user-path.txt"
Copy-Item "$env:APPDATA\Code\User\settings.json" "$backup\settings.json"
```

Expected: both files exist; `user-path.txt` has one long line.

- [ ] **Step 2: Append the two bin dirs only if absent**

```powershell
$gcc   = 'C:\Users\aditr\AppData\Local\stm32cube\bundles\gnu-tools-for-stm32\14.3.1+st.2\bin'
$ninja = 'C:\Users\aditr\AppData\Local\stm32cube\bundles\ninja\1.13.2+st.1\bin'
$old = [Environment]::GetEnvironmentVariable('Path','User')
$parts = @($old -split ';' | Where-Object { $_ -ne '' })
foreach ($p in @($gcc,$ninja)) { if ($parts -notcontains $p) { $parts += $p } }
[Environment]::SetEnvironmentVariable('Path', ($parts -join ';'), 'User')
```

- [ ] **Step 3: Verify stored value and that the binaries resolve with it**

```powershell
$new = [Environment]::GetEnvironmentVariable('Path','User')
$new -split ';' | Where-Object { $_ -match 'gnu-tools|ninja' }
$new.Length
$testPath = "$gcc;$ninja;$env:PATH"
cmd /c "set PATH=$testPath&& arm-none-eabi-gcc --version && ninja --version"
```

Expected: both dirs listed; `Length` under 30000; GCC prints `14.3.1`; Ninja prints `1.13.2`.

---

### Task 2: Remove the stale CMake environment override and failed build

**Files:**
- Modify: `C:\Users\aditr\AppData\Roaming\Code\User\settings.json` (remove `cmake.environment`)
- Delete: `build\Debug\` (generated cache from the failed configure)

- [ ] **Step 1: Remove the `cmake.environment` property**

Delete the whole `"cmake.environment": { "PATH": "c:/Users/...;c:\\Users\\...;${env.PATH}" },` entry. It points at extension versions `1.45.0` and `1.3.0`, which are not installed.

- [ ] **Step 2: Verify settings still parse as JSONC and the key is gone**

```powershell
$s = Get-Content "$env:APPDATA\Code\User\settings.json" -Raw
$s -match 'cmake\.environment'   # expected: False
```

- [ ] **Step 3: Delete the failed build directory**

```powershell
Remove-Item -Recurse -Force 'C:\Users\aditr\Desktop\AT32_Workspace\AT32F403A_Synchronous_Buck_DEM\build\Debug' -Confirm:$false
```

Expected: `build\Debug` no longer exists; only the generated `CMakeCache.txt`, `CMakeFiles`, `.cmake` were removed.

---

### Task 3: Install Artery OpenOCD 2.0.9

**Files:**
- Create: `C:\Users\aditr\tools\at32-openocd\` (new empty directory)
- Create: `C:\Users\aditr\tools\at32-openocd\bin\openocd.exe`
- Create: `C:\Users\aditr\tools\at32-openocd\scripts\target\at32f403axG.cfg`
- Create: `C:\Users\aditr\tools\at32-openocd\scripts\interface\cmsis-dap.cfg`

**Interfaces:**
- Produces: absolute `openocd.exe` path and scripts root used by Task 4's launch/task configs.

- [ ] **Step 1: Download into a fresh empty directory and extract**

```powershell
$dir = 'C:\Users\aditr\tools\at32-openocd'
if (Test-Path $dir) { throw "Already exists: $dir" }
New-Item -ItemType Directory -Force $dir | Out-Null
Invoke-WebRequest -Uri 'https://www.arterytek.com/download/AT32%20IDE/OpenOCD_Windows_x86-64_V2.0.9.zip' -OutFile "$env:TEMP\at32-openocd-2.0.9.zip"
Expand-Archive -LiteralPath "$env:TEMP\at32-openocd-2.0.9.zip" -DestinationPath $dir -Force
```

- [ ] **Step 2: Normalize the layout if the zip has a nested folder**

```powershell
Get-ChildItem $dir | Select-Object Name,Mode
```

Expected: `bin\` and `scripts\` directly under `$dir`. If a single nested folder appears, move its contents up one level so `$dir\bin\openocd.exe` exists.

- [ ] **Step 3: Verify the binary and the AT32 configs exist**

```powershell
& 'C:\Users\aditr\tools\at32-openocd\bin\openocd.exe' --version
Get-ChildItem 'C:\Users\aditr\tools\at32-openocd\scripts\target\at32*' | Select-Object -ExpandProperty Name
Test-Path 'C:\Users\aditr\tools\at32-openocd\scripts\interface\cmsis-dap.cfg'
```

Expected: version banner; an `at32f403axG.cfg` (or the package's exact equivalent — record the real name); `True`.
If `at32f403axG.cfg` is absent, list the target dir and choose the exact AT32F403A 1 MB-flash config, then update Task 4 references accordingly.

- [ ] **Step 4: Check whether the target config selects SWD**

```powershell
Select-String -Path 'C:\Users\aditr\tools\at32-openocd\scripts\target\at32f403axG.cfg' -Pattern 'transport select'
```

Record the result: if no match, Task 4 must pass `transport select swd`.

---

### Task 4: Add project VS Code configuration

**Files:**
- Create: `.vscode\settings.json`
- Create: `.vscode\launch.json`
- Create: `.vscode\tasks.json`

**Interfaces:**
- Consumes: paths from Task 1 (GCC, Ninja) and Task 3 (OpenOCD, scripts, cfg names).
- Produces: preset binding `Debug`; launch configs `Debug (DAP-Link)` / `Attach (DAP-Link)`; task `AT32: Flash (OpenOCD)`.

- [ ] **Step 1: Write `.vscode\settings.json`**

```json
{
    "cmake.useCMakePresets": "always",
    "cmake.configurePreset": "Debug",
    "cmake.buildPreset": "Debug",
    "cmake.configureOnOpen": true,
    "C_Cpp.intelliSenseEngine": "default",
    "C_Cpp.default.compileCommands": "${workspaceFolder}/build/Debug/compile_commands.json",
    "files.associations": {
        "*.ld": "linkerscript",
        "*.s": "asm"
    },
    "cortex-debug.armToolchainPath": "C:/Users/aditr/AppData/Local/stm32cube/bundles/gnu-tools-for-stm32/14.3.1+st.2/bin",
    "cortex-debug.gdbPath": "C:/Users/aditr/AppData/Local/stm32cube/bundles/gnu-tools-for-stm32/14.3.1+st.2/bin/arm-none-eabi-gdb.exe",
    "cortex-debug.openocdPath": "C:/Users/aditr/tools/at32-openocd/bin/openocd.exe"
}
```

- [ ] **Step 2: Write `.vscode\launch.json`**

```json
{
    "version": "0.2.0",
    "configurations": [
        {
            "name": "Debug (DAP-Link)",
            "type": "cortex-debug",
            "request": "launch",
            "servertype": "openocd",
            "serverpath": "C:/Users/aditr/tools/at32-openocd/bin/openocd.exe",
            "searchDir": ["C:/Users/aditr/tools/at32-openocd/scripts"],
            "configFiles": ["interface/cmsis-dap.cfg", "target/at32f403axG.cfg"],
            "openOCDLaunchCommands": ["transport select swd"],
            "cwd": "${workspaceFolder}",
            "executable": "${workspaceFolder}/build/Debug/AT32F403A_Synchronous_Buck_DEM.elf",
            "gdbPath": "C:/Users/aditr/AppData/Local/stm32cube/bundles/gnu-tools-for-stm32/14.3.1+st.2/bin/arm-none-eabi-gdb.exe",
            "runToEntryPoint": "main"
        },
        {
            "name": "Attach (DAP-Link)",
            "type": "cortex-debug",
            "request": "attach",
            "servertype": "openocd",
            "serverpath": "C:/Users/aditr/tools/at32-openocd/bin/openocd.exe",
            "searchDir": ["C:/Users/aditr/tools/at32-openocd/scripts"],
            "configFiles": ["interface/cmsis-dap.cfg", "target/at32f403axG.cfg"],
            "openOCDLaunchCommands": ["transport select swd"],
            "cwd": "${workspaceFolder}",
            "executable": "${workspaceFolder}/build/Debug/AT32F403A_Synchronous_Buck_DEM.elf",
            "gdbPath": "C:/Users/aditr/AppData/Local/stm32cube/bundles/gnu-tools-for-stm32/14.3.1+st.2/bin/arm-none-eabi-gdb.exe"
        }
    ]
}
```

- [ ] **Step 3: Write `.vscode\tasks.json`**

```json
{
    "version": "2.0.0",
    "tasks": [
        {
            "label": "AT32: Flash (OpenOCD)",
            "type": "process",
            "command": "C:/Users/aditr/tools/at32-openocd/bin/openocd.exe",
            "args": [
                "-s", "C:/Users/aditr/tools/at32-openocd/scripts",
                "-f", "interface/cmsis-dap.cfg",
                "-f", "target/at32f403axG.cfg",
                "-c", "transport select swd",
                "-c", "program ${workspaceFolder}/build/Debug/AT32F403A_Synchronous_Buck_DEM.elf verify reset exit"
            ],
            "options": { "cwd": "${workspaceFolder}" },
            "problemMatcher": []
        }
    ]
}
```

- [ ] **Step 4: Verify JSON and referenced paths**

```powershell
foreach ($f in 'settings.json','launch.json','tasks.json') { Get-Content ".vscode\$f" -Raw | ConvertFrom-Json | Out-Null }
Test-Path 'C:\Users\aditr\tools\at32-openocd\scripts\target\at32f403axG.cfg'
```

Expected: no JSON errors; `True`.

---

### Task 5: Verify a clean configure and build with the new environment

**Files:**
- Generated: `build\Debug\CMakeCache.txt`, `build\Debug\compile_commands.json`, `build\Debug\AT32F403A_Synchronous_Buck_DEM.elf`

- [ ] **Step 1: Simulate a freshly restarted VS Code (new user PATH)**

```powershell
$userPath = [Environment]::GetEnvironmentVariable('Path','User')
$env:PATH = "$userPath;$env:PATH"
Set-Location 'C:\Users\aditr\Desktop\AT32_Workspace\AT32F403A_Synchronous_Buck_DEM'
cmake --preset Debug
```

Expected: `Build files have been written to: .../build/Debug`; compiler identification `GNU 14.3.1`.

- [ ] **Step 2: Build**

```powershell
cmake --build --preset Debug
```

Expected: 24 objects link; memory usage prints `FLASH ~9464 B`, `RAM ~1576 B`; ELF exists.

- [ ] **Step 3: Verify artifacts**

```powershell
Test-Path 'build\Debug\AT32F403A_Synchronous_Buck_DEM.elf'
Test-Path 'build\Debug\compile_commands.json'
```

Expected: both `True`.

---

### Task 6: Validate the OpenOCD configs without hardware

**Files:** none

- [ ] **Step 1: Parse the AT32 configs and attempt launch**

```powershell
& 'C:\Users\aditr\tools\at32-openocd\bin\openocd.exe' `
  -s 'C:\Users\aditr\tools\at32-openocd\scripts' `
  -f 'interface/cmsis-dap.cfg' -f 'target/at32f403axG.cfg' `
  -c 'transport select swd' -c 'shutdown'
```

Expected: no `Couldn't open config` / `invalid command` / unknown target errors. With no DAP-Link attached, expect an adapter-open failure such as `Error: unable to find a matching CMSIS-DAP device`. That failure is the pass condition for this task; it proves scripts loaded.

- [ ] **Step 2: Record the hardware verification checklist for the tutorial**

Flash with a DAP-Link connected: `Terminal > Run Task > AT32: Flash (OpenOCD)`; then `F5` → `Debug (DAP-Link)` should stop at `main`.

---

### Task 7: Write the setup tutorial

**Files:**
- Create: `docs\vscode-at32-setup.md`

- [ ] **Step 1: Write the tutorial**

Sections, with exact values from this plan:
1. What this environment is (CMake + Ninja + GCC + Cortex-Debug + OpenOCD) and the versions installed.
2. One-time setup: PATH entries, why the Artery extension is not used, OpenOCD install location and source URL.
3. Daily workflow: open folder, `Debug` preset, Build, Flash task, Debug/Attach, serial monitor note.
4. Hardware: DAP-Link wiring (SWDIO, SWCLK, GND, 3V3, optional NRST), target power, first-flash check.
5. Troubleshooting: `arm-none-eabi-gcc not found` (VS Code restart / PATH), `ninja not found`, CMake preset missing, `unable to find CMSIS-DAP`, wrong flash size, IntelliSense empty, stale `build` cache.
6. Maintenance: GCC/Ninja bundle paths are versioned under `stm32cube\bundles`; update the PATH entries and `.vscode` settings after a bundle update. Disabling `arterytek.at32-vscode-ide` avoids F7/F8 shortcut collisions.

- [ ] **Step 2: Verify the document's paths and commands**

Re-read the doc against Tasks 1–6 values; every absolute path must exist on disk. Check that no step references the AT32 extension.

---

## Self-Review

- Spec coverage: build via presets (Tasks 1, 5), stale settings cleanup (Task 2), flash/debug over DAP-Link (Tasks 3, 4, 6), tutorial (Task 7), no AT32 extension usage (Global Constraints, Task 7 step 2).
- Step scan: each step has one command/verification and an expected result.
- Type/name consistency: preset `Debug`; ELF name; `at32f403axG.cfg` used identically in Tasks 3, 4, 6; `transport select swd` conditional on Task 3 Step 4.
- Review Focus: each line has a task — PATH/restart (1/5), stale cache (2/5), nested zip (3.2), SWD (3.4/4), cfg variant (3.3), IntelliSense override (4.1), VS Code restart (1.3/7.5).
- Proportion: plan is configuration, not code; no implementation bodies beyond exact config values.
