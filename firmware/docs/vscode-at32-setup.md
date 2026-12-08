# AT32F403A Development in VS Code with CMake

This guide sets up VS Code to build, flash, and debug this AT32F403A project
with standard tooling only: the project's CMake presets, CMake Tools,
C/C++, and Cortex-Debug. The Artery AT32 VS Code extension is not used.

The machine this was written on is already configured. Sections 1 and 2
apply if you set up another machine or need to repair this one.

## What gets used

| Piece | Version | Location on this machine |
| --- | --- | --- |
| CMake | 4.3.3 | `C:\Users\aditr\scoop\shims\cmake.exe` |
| Ninja | 1.13.2 | `C:\Users\aditr\AppData\Local\stm32cube\bundles\ninja\1.13.2+st.1\bin` |
| arm-none-eabi-gcc / g++ / gdb | 14.3.1 | `C:\Users\aditr\AppData\Local\stm32cube\bundles\gnu-tools-for-stm32\14.3.1+st.2\bin` |
| OpenOCD (Artery build, AT32 targets) | 0.11.0+dev (2026-06-22) | `C:\Users\aditr\tools\at32-openocd` |
| Debug probe | WCH-LinkE in ARM mode (CMSIS-DAP v2, VID 1A86:PID 8012), SWD | USB |

VS Code extensions: CMake Tools, C/C++, Cortex-Debug, and the MCU debug
helper extensions (Peripheral Viewer, Memory View). A serial monitor
extension is installed for UART output.

The GCC toolchain and Ninja come from the STM32Cube CLT bundle, not from
Artery. That is deliberate: the AT32 toolchain file only asks for
`arm-none-eabi-` on `PATH`, and this GCC builds and links the project
correctly (verified: 9,464 B flash, 1,576 B RAM).

## 1. One-time setup

### 1.1 Put the compiler and Ninja on `PATH`

Add these two directories to the **user** `PATH` (not the system `PATH`):

```
C:\Users\aditr\AppData\Local\stm32cube\bundles\gnu-tools-for-stm32\14.3.1+st.2\bin
C:\Users\aditr\AppData\Local\stm32cube\bundles\ninja\1.13.2+st.1\bin
```

PowerShell, appending without rewriting the existing value:

```powershell
$gcc   = 'C:\Users\aditr\AppData\Local\stm32cube\bundles\gnu-tools-for-stm32\14.3.1+st.2\bin'
$ninja = 'C:\Users\aditr\AppData\Local\stm32cube\bundles\ninja\1.13.2+st.1\bin'
$old   = [Environment]::GetEnvironmentVariable('Path','User')
$parts = @($old -split ';' | Where-Object { $_ -ne '' })
foreach ($p in @($gcc,$ninja)) { if ($parts -notcontains $p) { $parts += $p } }
[Environment]::SetEnvironmentVariable('Path', ($parts -join ';'), 'User')
```

Then **fully quit and reopen VS Code** (all windows). VS Code inherits
the environment from when it started; a running window keeps the old
`PATH`.

Check from a fresh terminal:

```powershell
where.exe arm-none-eabi-gcc
where.exe ninja
arm-none-eabi-gcc --version
ninja --version
```

Expected: the GCC path above, the Ninja path above, `14.3.1`, `1.13.2`.

### 1.2 Remove the old STM32Cube CMake override

If your user `settings.json` contains a `cmake.environment` entry, remove
it. It pointed at STM32Cube extension folders (`...build-cmake-1.45.0`,
`...core-1.3.0`) that no longer exist, and it overrides `PATH` for every
CMake configure. It is not needed now that GCC and Ninja are on the real
`PATH`.

### 1.3 Install Artery's OpenOCD

Upstream OpenOCD does not include AT32 flash algorithms, so the AT32
target scripts are required. Artery publishes a standalone package:

```
https://www.arterytek.com/download/AT32%20IDE/OpenOCD_Windows_x86-64_V2.0.9.zip
```

Extract it so that `bin\openocd.exe` and `scripts\` sit directly inside
`C:\Users\aditr\tools\at32-openocd`. Verify:

```powershell
& 'C:\Users\aditr\tools\at32-openocd\bin\openocd.exe' --version
Test-Path 'C:\Users\aditr\tools\at32-openocd\scripts\target\at32f403axG.cfg'
```

The project uses `at32f403axG.cfg` because the AT32F403ACGU7 has 1 MB of
flash. The `xx` and `xG` variants differ in flash geometry; using the
wrong one leads to failed programming or verify errors.

### 1.4 Project VS Code files

These live in `.vscode\` and are part of the project, so nothing is
machine-global except `PATH`:

- `settings.json` binds the `Debug` CMake preset, enables IntelliSense
  with `build/Debug/compile_commands.json`, and points Cortex-Debug at
  GCC, GDB, and OpenOCD.
- `launch.json` defines `Debug (DAP-Link)` and `Attach (DAP-Link)`.
- `tasks.json` defines `AT32: Flash (OpenOCD)`.
- `at32-openocd.cfg` loads the CMSIS-DAP driver, selects SWD, then loads
  the AT32F403A target script. The transport must be selected between
  those two steps, which is why it is a wrapper file rather than a list
  of `-f` arguments.

### 1.5 Windows driver for the WCH probe

The WCH-LinkE's CMSIS-DAP interface (`VID_1A86&PID_8012&MI_00`) is a
vendor-specific USB interface. Windows leaves it as `Other Device`
(`CM_PROB_FAILED_INSTALL`) until a WinUSB driver is bound, and OpenOCD
then reports `unable to find a matching CMSIS-DAP device` and
`No Valid JTAG Interface Configured`.

Install WCH's WHQL-signed driver from the WCH-LinkUtility package
(`Drv_Link\WCHLinkDrv_WHQL_S.exe`). It maps that interface to Microsoft's
WinUSB with the CMSIS-DAP GUID:

```powershell
Start-Process -FilePath 'C:\Users\aditr\Downloads\wch-link-driver-2026-12-06\WCHLinkDrv_WHQL_S.exe' -Verb RunAs
```

Unplug and replug the probe, then verify:

```powershell
Get-PnpDevice -PresentOnly | Where-Object InstanceId -like '*VID_1A86&PID_8012&MI_00*'
```

Expected: `Status OK`, `Problem CM_PROB_NONE`. The companion interface
`MI_01` stays a USB serial port (COMx) for the probe's UART bridge.

If the probe enumerates as `VID_1A86:PID_8010` instead, it is in RISC-V
mode and upstream OpenOCD cannot talk to it; switch it to ARM mode or use
WCH's own OpenOCD fork.

## 2. Build

1. Open the **project folder** in VS Code: `AT32F403A_Synchronous_Buck_DEM`
   (the folder containing `CMakePresets.json`). Opening the parent
   `AT32_Workspace` folder hides the presets.
2. CMake Tools configures automatically (`cmake.configureOnOpen`). If not,
   run `CMake: Configure` from the Command Palette.
3. Build with `CMake: Build`, or the status-bar Build button.

Equivalent command line:

```powershell
cmake --preset Debug
cmake --build --preset Debug
```

Artifacts land in `build\Debug\`:

- `AT32F403A_Synchronous_Buck_DEM.elf`
- `compile_commands.json`
- the map file `AT32F403A_Synchronous_Buck_DEM.map`

The linker prints `warning: ... has a LOAD segment with RWX permissions`.
It comes from the AT32 linker script and is harmless on this target.

## 3. Flash

1. Connect the DAP-Link to the board: `SWDIO`, `SWCLK`, `GND`, and the
   target's 3V3 reference. `NRST` is optional but improves connect-under-reset.
   Power the board (USB or bench supply).
2. Build first, so the ELF exists.
3. `Terminal > Run Task... > AT32: Flash (OpenOCD)`.

Expected output ends with `** Programming Finished **`, `** Verified OK **`,
and `** Resetting Target **`.

Flash-only command line:

```powershell
openocd -s C:/Users/aditr/tools/at32-openocd/scripts -s .vscode -f at32-openocd.cfg `
  -c "program build/Debug/AT32F403A_Synchronous_Buck_DEM.elf verify reset exit"
```

## 4. Debug

Press `F5` and choose **Debug (DAP-Link)**. The session flashes and resets
the target, then stops at `main`. Breakpoints, step, variables, and the
Peripheral Viewer all work.

**Attach (DAP-Link)** connects to an already-programmed target without
reflashing.

Without a probe attached, OpenOCD fails with `Error: unable to find a
matching CMSIS-DAP device`. That is the correct behavior, not a config
error.

## 5. Troubleshooting

| Symptom | Cause and fix |
| --- | --- |
| `arm-none-eabi-gcc not found` during configure | VS Code was started before the `PATH` change. Quit all VS Code windows, reopen. Check `where.exe arm-none-eabi-gcc`. |
| `ninja` not found | The Ninja bundle path is missing from `PATH`, or VS Code needs a restart. |
| No CMake presets / configure uses the wrong generator | The folder opened in VS Code is not the project root, or another CMake environment override exists. Open the folder with `CMakePresets.json` and remove `cmake.environment`. |
| Configure fails on a stale cache | Delete `build\Debug` and configure again. A cache written without a working compiler will not recover on its own. |
| `unable to find a matching CMSIS-DAP device` | Probe not connected, bad USB cable, or the missing WinUSB driver (section 1.5). |
| Probe shows as "Other Device", OpenOCD says `No Valid JTAG Interface Configured` | The CMSIS-DAP interface has no driver. Install WCH's signed driver (section 1.5), replug, retry. |
| Flash verify fails or programs the wrong size | Wrong target script. AT32F403ACGU7 = 1 MB flash → `at32f403axG.cfg`. |
| `Error: couldn't open C:UsersditrDesktop...` (slashes missing) | Tcl treats backslashes in a Windows path as escapes. Wrap the ELF path in braces in the `-c` string: `program {${workspaceFolder}/...elf}`. |
| Debug says executable is missing | Build the `Debug` preset first. `launch.json` points at `build/Debug/AT32F403A_Synchronous_Buck_DEM.elf`. |
| No IntelliSense | Build once so `compile_commands.json` exists. This project enables IntelliSense, overriding the user-level disabled setting. |
| `F7` / `F8` behave unexpectedly | The installed Artery AT32 extension binds those keys. Disable or uninstall `arterytek.at32-vscode-ide` if you do not use it. |

## 6. Maintenance

The GCC and Ninja paths contain their version (`14.3.1+st.2`,
`1.13.2+st.1`). An STM32Cube CLT update installs a new folder and leaves
the old path dead. After such an update:

1. List `C:\Users\aditr\AppData\Local\stm32cube\bundles\` to find the new
   versions.
2. Update the two `PATH` entries (section 1.1).
3. Update the GCC/GDB paths in `.vscode\settings.json` and
   `.vscode\launch.json`.
4. Restart VS Code and delete `build\Debug`.

The OpenOCD install is self-contained under `C:\Users\aditr\tools\at32-openocd`;
upgrading it means extracting a new package over that folder and updating
the `serverpath` values in `.vscode\launch.json` if the location changes.

## 7. Hardware verification checklist

Run these once with the DAP-Link connected; the software side was verified
without hardware.

- [ ] `openocd --version` reports the Artery build.
- [ ] `Terminal > Run Task > AT32: Flash (OpenOCD)` prints `Verified OK`.
- [ ] `F5` stops at `main`; a breakpoint in `project/src/main.c` hits.
- [ ] Peripheral Viewer shows AT32F403A registers (add an SVD file in
      `launch.json` via `svdFile` if it stays empty).
