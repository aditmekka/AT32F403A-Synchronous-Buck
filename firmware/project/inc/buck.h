/**
    **************************************************************************
    * @file     buck.h
    * @brief    sensor-less diode emulation for the synchronous buck (LS = rectifier)
    **************************************************************************
    *
    * Timer scheme (set up by wk_tmr1_init() / wk_tmr2_init()):
    *   TMR1 CH1 (PB13, HS)   HS on for `hs` counts from the period start
    *   TMR1 CH2              rising edge at hs + DT, TRGO drives TMR2 reset
    *   TMR2 CH3 (PB10, LS)   LS on for `ls` counts after that edge
    *
    * DT = 100 ns. It is served at HS turn-off (LS starts DT after HS falls) and
    * before HS turn-on (LS ends DT before the period wraps).
    *
    * Port of website/docs/internals/diode-emulation.md (fugu-mppt-firmware, src/converter/buck.h).
    **************************************************************************
    */

#ifndef __BUCK_H
#define __BUCK_H

#ifdef __cplusplus
extern "C" {
#endif

#include <stdbool.h>
#include <stdint.h>

/* exported constants --------------------------------------------------------*/
#define BUCK_SW_FREQ_HZ          100000UL     /* one TMR1 period per switching cycle       */
#define BUCK_TMR_CLK_HZ          240000000UL  /* TMR1/TMR2 clock: APB2 120 MHz x2           */
#define BUCK_PERIOD_COUNTS       2400u        /* TMR1 PR + 1 (wk_tmr1_init: 2399)           */
#define BUCK_DEADTIME_COUNTS     24u          /* 100 ns at BUCK_TMR_CLK_HZ                  */

/* exported types ------------------------------------------------------------*/
typedef struct {
    /* zero-DC-bias coil inductance L0 [H]. Must be measured on the actual coil. With
          coil_l0_h <= 0 the CCM/DCM decision is unavailable and the converter stays in DCM. */
    float coil_l0_h;
    /* minimum LS on-time that refreshes the HS bootstrap cap [ns]. The writer used 2000 ns
          on a 39 kHz board, which is 7.8 % of the period. At 100 kHz it is 20 % of the period. */
    float boot_refresh_ns;
    /* measured LS timing correction [ns], positive = LS off later. 0 = uncalibrated. */
    float rect_offset_ns;
} buck_cfg_t;

typedef enum {
    BUCK_FAULT_NONE = 0,
    /* DCM and V_out/V_in at or above M_stop: the LS minimum pulse would pump energy into V_in */
    BUCK_FAULT_MIN_PULSE,
} buck_fault_t;

/* exported functions ------------------------------------------------------- */

/* Call after wk_tmr1_init() and wk_tmr2_init(). Enables CH1/CH2 preload, the TMR1
      overflow interrupt and leaves both outputs off until buck_start(). */
void buck_init(const buck_cfg_t *cfg);

/* Starts the converter if V_in > V_out + 1 V and V_out/V_in is below M_start.
      Clears a previous fault on success. Returns false otherwise. */
bool buck_start(float vin, float vout);

/* Stops both switches within one period. */
void buck_stop(void);

/* Requested HS duty cycle, 0..1. Applied on the next buck_update(). */
void buck_set_duty(float duty);

/* Control-rate update (main loop, e.g. 1 kHz). vin/vout in volts, iout in amps (NAN if
      no current sensor). Use filtered readings: the DCM decision and the stop protection
      both act on the values passed here. */
void buck_update(float vin, float vout, float iout);

bool buck_is_dcm(void);
buck_fault_t buck_fault(void);
uint16_t buck_hs_counts(void);
uint16_t buck_ls_span_counts(void);   /* commanded LS off, counts after HS turn-off (writer's pwmRect) */
float buck_voltage_ratio(void);       /* raw V_out/V_in, NAN when the readings are not usable */

#ifdef __cplusplus
}
#endif

#endif /* __BUCK_H */
