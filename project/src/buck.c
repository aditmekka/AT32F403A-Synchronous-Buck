/**
    **************************************************************************
    * @file     buck.c
    * @brief    sensor-less diode emulation for the synchronous buck (LS = rectifier)
    **************************************************************************
    *
    * Pipeline (all compare writes happen in the TMR1 overflow ISR):
    *   buck_update() (main)  -> s_pub = {hs, ls}          IRQs masked while writing
    *   TMR1 overflow ISR (k) -> TMR2 CH3 = s_ls_latched   LS for period k
    *                            s_ls_latched = s_pub.ls   LS for period k+1
    *                            TMR1 CH1/CH2 preload = s_pub.hs (+DT)  latched at overflow k+1
    * HS and LS of one period always come from the same snapshot, and the TMR1 preload
    * transfer cannot fall between the two writes because both happen inside the ISR.
    *
    * Diode-emulation math follows website/docs/internals/diode-emulation.md and the writer's
    * src/converter/buck.h. Unlike the writer's MCU, all timing is in TMR counts: the ratio
    * t_LS/t_HS = 1/M - 1 is applied to hs directly, so no seconds conversion is needed per cycle.
    **************************************************************************
    */

#include "buck.h"
#include <math.h>
#include "at32f403a_407_wk_config.h"

_Static_assert(BUCK_TMR_CLK_HZ / BUCK_SW_FREQ_HZ == BUCK_PERIOD_COUNTS,
                              "TMR1 period must be one switching period");

/* constants -----------------------------------------------------------------*/
#define PERIOD                  ((int32_t) BUCK_PERIOD_COUNTS)
#define DT                      ((int32_t) BUCK_DEADTIME_COUNTS)
#define COUNTS_PER_NS           ((float) BUCK_TMR_CLK_HZ * 1e-9f)   /* 0.24 at 240 MHz */

#define VOLT_ERR                0.01f                               /* error per voltage reading */
#define WCEF                    ((1.f - VOLT_ERR) / (1.f + VOLT_ERR))  /* worst-case factor, two readings */
#define M_FLOOR                 0.01f
#define M_UNITY_CLAMP           0.99f
#define MIN_RATIO_V             0.1f                                /* below this, readings are not usable */
#define DC_BIAS_FACTOR          0.95f                               /* flat L margin (writer's InductivityDcBias) */
#define DCM_ENTER_RATIO         2.0f                                /* DCM when dI/2 > Io */
#define DCM_EXIT_RATIO          1.8f
#define DCM_FORCE_A             0.1f
#define SYNC_OFF_A              0.01f                               /* low-current cut-off, latched */
#define SYNC_ON_A               0.04f
#define SYNC_OFF_V              1.0f
#define LATE_DRAIN_NS           700.f                               /* drain budget before next HS */
#define LATE_BUDGET_FRAC        (1.f - WCEF)                        /* writer's LateDrainBudget */
#define START_MIN_DV            1.0f
#define START_MARGIN            0.02f
#define STOP_SAMPLES            4
#define HS_MIN_COUNTS           1

/* ISR-side state ------------------------------------------------------------*/
typedef struct {
    uint16_t hs;
    uint16_t ls;   /* TMR2 CH3 value */
} pair_t;

static volatile pair_t s_pub;     /* main writes with IRQs masked, ISR reads */
static uint16_t s_ls_latched;     /* ISR only: LS for the period whose HS is latched next */
static uint16_t s_ch2_cur;        /* ISR only: TMR1 CH2 active in this period */
static uint16_t s_ch2_prev;       /* ISR only: TMR1 CH2 active in the previous period */

/* main-loop state -----------------------------------------------------------*/
static struct {
    /* derived in buck_init() */
    float   fL;          /* f_sw * L0 * 0.95 [ohm]; <= 0 when L0 is unknown */
    int32_t ls_min;      /* boot refresh + DT: LS span floor, counts after HS turn-off */
    int32_t hs_max;      /* keeps LS span >= ls_min and LS end before the period wrap */
    int32_t late;        /* late-drain budget [counts] */
    int32_t offset;      /* rect_offset [counts] */

    /* run state */
    bool         running;
    bool         dcm;
    bool         sync_off;     /* latched low-current cut-off */
    uint8_t      stop_cnt;
    buck_fault_t fault;
    int32_t      hs_target;    /* requested HS on-time [counts] */
    int32_t      hs_applied;   /* HS on-time last published */
    int32_t      ls_span;      /* commanded LS off after HS turn-off [counts] */
    float        ratio;        /* M biased toward early turn-off */
    float        vratio;       /* raw V_out/V_in */
} c;

/* helpers -------------------------------------------------------------------*/

/* Writes the pair the ISR will take at the next overflow, with interrupts masked so
      the ISR never sees a half-written pair. */
static void publish(uint16_t hs, uint16_t ls)
{
    const uint32_t primask = __get_PRIMASK();
    __disable_irq();
    s_pub.hs = hs;
    s_pub.ls = ls;
    if (!primask) __enable_irq();
}

static int32_t clamp_i32(int32_t v, int32_t lo, int32_t hi)
{
    return v < lo ? lo : (v > hi ? hi : v);
}

/* ISR --------------------------------------------------------------------------*/

/* TMR1 overflow = start of a switching period. */
void TMR1_OVF_TMR10_IRQHandler(void)
{
    if (tmr_flag_get(TMR1, TMR_OVF_FLAG) != SET)
        return;
    tmr_flag_clear(TMR1, TMR_OVF_FLAG);

    /* TMR2 is reset at the previous period's CH2 edge and has counted (P - ch2_prev) ticks by
          this overflow. LS is on while TMR2 < CH3, so CH3 must not exceed that count, or LS
          turns on at the wrap. CH3 is not buffered, so the write takes effect immediately. */
    uint16_t ls = s_ls_latched;
    const uint16_t cap = (uint16_t) (BUCK_PERIOD_COUNTS - s_ch2_prev - 1u);
    if (ls > cap)
        ls = cap;
    tmr_channel_value_set(TMR2, TMR_SELECT_CHANNEL_3, ls);

    /* HS and CH2 for the next period go into the preload; they latch at the next overflow.
          The LS that pairs with them is applied by the ISR at that overflow. */
    const uint16_t hs = s_pub.hs;
    s_ls_latched = s_pub.ls;
    s_ch2_prev = s_ch2_cur;
    s_ch2_cur = (uint16_t) (hs + DT);
    tmr_channel_value_set(TMR1, TMR_SELECT_CHANNEL_1, hs);
    tmr_channel_value_set(TMR1, TMR_SELECT_CHANNEL_2, s_ch2_cur);
}

/* public API ------------------------------------------------------------------*/

void buck_init(const buck_cfg_t *cfg)
{
    float refresh_ns = cfg->boot_refresh_ns > 0.f ? cfg->boot_refresh_ns : 0.f;
    int32_t refresh = (int32_t) lroundf(refresh_ns * COUNTS_PER_NS);

    c.ls_min = refresh + DT;
    c.hs_max = PERIOD - DT - c.ls_min - 1;   /* widest HS that still leaves LS its minimum span */

    int32_t late_ticks = (int32_t) lroundf(LATE_DRAIN_NS * COUNTS_PER_NS);
    int32_t late_frac  = (int32_t) lroundf(LATE_BUDGET_FRAC * (float) PERIOD);
    c.late = late_ticks > late_frac ? late_ticks : late_frac;

    c.offset = clamp_i32((int32_t) lroundf(cfg->rect_offset_ns * COUNTS_PER_NS), -PERIOD / 4, PERIOD / 4);

    c.fL = cfg->coil_l0_h > 0.f ? (float) BUCK_SW_FREQ_HZ * cfg->coil_l0_h * DC_BIAS_FACTOR : 0.f;

    c.running = false;
    c.dcm = true;
    c.fault = BUCK_FAULT_NONE;
    c.hs_target = 0;
    c.hs_applied = 0;
    c.ls_span = c.ls_min;
    c.vratio = NAN;

    s_pub.hs = 0;
    s_pub.ls = 0;
    s_ls_latched = 0;
    s_ch2_cur = 0;
    s_ch2_prev = 0;

    /* TMR2 must never wrap between two resets. Consecutive CH2 edges are up to 2 periods
          apart, so PR = 0xFFFF guarantees no wrap. TMR2 is reset at every CH2 edge. */
    tmr_base_init(TMR2, 0xFFFFu, 0);

    tmr_output_channel_buffer_enable(TMR1, TMR_SELECT_CHANNEL_1, TRUE);
    tmr_output_channel_buffer_enable(TMR1, TMR_SELECT_CHANNEL_2, TRUE);
    tmr_channel_value_set(TMR1, TMR_SELECT_CHANNEL_1, 0);
    tmr_channel_value_set(TMR1, TMR_SELECT_CHANNEL_2, 0);
    tmr_channel_value_set(TMR2, TMR_SELECT_CHANNEL_3, 0);

    tmr_flag_clear(TMR1, TMR_OVF_FLAG);
    tmr_interrupt_enable(TMR1, TMR_OVF_INT, TRUE);
    nvic_irq_enable(TMR1_OVF_TMR10_IRQn, 1, 0);
}

bool buck_start(float vin, float vout)
{
    if (!(vin > vout + START_MIN_DV))
        return false;

    /* start ratio: M_stop - margin, with M_stop from the minimum pulse (writer's minPulseRatioMax) */
    const float mstop = WCEF * (31.f / 32.f - (float) c.ls_min / (float) PERIOD);
    if (!(vout < vin * (mstop - START_MARGIN)))
        return false;

    c.running = true;
    c.dcm = true;
    c.sync_off = false;
    c.stop_cnt = 0;
    c.fault = BUCK_FAULT_NONE;
    c.ls_span = c.ls_min;
    c.hs_applied = 0;
    return true;
}

void buck_stop(void)
{
    c.running = false;
    c.hs_applied = 0;
    publish(0, 0);
}

void buck_set_duty(float duty)
{
    int32_t hs = 0;
    if (duty > 0.f) {                        /* also rejects NaN */
        if (duty > 1.f) duty = 1.f;
        hs = (int32_t) lroundf(duty * (float) PERIOD);
        hs = clamp_i32(hs, HS_MIN_COUNTS, c.hs_max);
    }
    c.hs_target = hs;
}

void buck_update(float vin, float vout, float iout)
{
    const bool valid = (vin > MIN_RATIO_V) && (vout > 0.f) && (vin > vout);
    const bool cur_known = !isnan(iout);
    const float m_raw = valid ? vout / vin : NAN;

    /* M for the window: clamp, then divide by WCEF so M is biased up, i.e. toward early
          turn-off. Without a usable reading the clamp value 0.99 gives the shortest window. */
    float mb = valid ? fminf(fmaxf(m_raw, M_FLOOR), M_UNITY_CLAMP) / WCEF : 1.f;
    mb = fminf(mb, M_UNITY_CLAMP);
    c.ratio = mb;
    c.vratio = m_raw;

    /* CCM/DCM decision: DCM when dI/2 > Io, with hysteresis. Unknown current or L -> DCM. */
    if (!valid || !(c.fL > 0.f) || !cur_known) {
        c.dcm = true;
    } else {
        const float ripple = vout / c.fL * (1.f - vout / vin);
        c.dcm = (ripple > iout * (c.dcm ? DCM_EXIT_RATIO : DCM_ENTER_RATIO)) || (iout < DCM_FORCE_A);
    }

    /* low-current cut-off (DCM only, as in the writer) */
    if (c.dcm) {
        if (cur_known) {
            c.sync_off = c.sync_off ? (iout < SYNC_ON_A || vout < SYNC_OFF_V)
                                                            : (iout <= SYNC_OFF_A || vout < SYNC_OFF_V);
        } else {
            c.sync_off = vout < SYNC_OFF_V;
        }
    }

    /* minimum-pulse protection: in DCM the LS minimum pulse pumps energy back into V_in
          once V_out/V_in reaches M_stop. Stop after STOP_SAMPLES consecutive samples. */
    if (c.running && c.dcm && valid) {
        const float mstop = WCEF * (31.f / 32.f - (float) c.ls_min / (float) PERIOD);
        if (m_raw >= mstop) {
            if (++c.stop_cnt >= STOP_SAMPLES) {
                c.fault = BUCK_FAULT_MIN_PULSE;
                c.running = false;
            }
        } else {
            c.stop_cnt = 0;
        }
    } else {
        c.stop_cnt = 0;
    }

    const int32_t hs = c.hs_target;
    if (!c.running || hs == 0) {
        c.hs_applied = 0;
        c.ls_span = c.ls_min;
        publish(0, 0);
        return;
    }

    /* LS limit, counts after HS turn-off */
    const int32_t comp = PERIOD - DT - hs - 1;   /* complementary limit: LS off DT before HS turn-on */
    float limit;
    if (!c.dcm) {
        limit = (float) comp;
    } else if (c.sync_off) {
        limit = (float) c.ls_min;
    } else {
        /* t_LS = t_HS * (1/M - 1), the diode-emulation on-time */
        const float r = 1.f / mb - 1.f;
        const float base = (float) hs * r;
        float ideal = base + (float) c.offset;
        if (c.offset > 0)
            ideal = (r < 0.25f) ? base
                                                    : fminf(ideal, fmaxf(base, (float) comp - (float) (PERIOD >> 5) - (float) c.offset / r));
        /* end the window early enough that the late-conduction drain finishes before the next HS */
        if (r > 0.f && r * ((float) comp - ideal) < (float) c.late)
            ideal = (float) comp - (float) c.late / r;
        limit = ideal;
    }
    int32_t target = (int32_t) lroundf(limit);
    target = target > comp ? comp : target;
    target = target < c.ls_min ? c.ls_min : target;

    /* a large duty decrease drops LS to its minimum, then it fades back in */
    if (hs < c.hs_applied && (c.hs_applied - hs) > PERIOD / 50)
        c.ls_span = c.ls_min;

    if (target < c.ls_span) {
        c.ls_span = target;                    /* follow the limit down immediately */
    } else {
        int32_t step = 1 + ((c.ls_span > c.ls_min + PERIOD / 64) ? (target - c.ls_span) / 64 : 0);
        c.ls_span = c.ls_span + step < target ? c.ls_span + step : target;
    }

    c.hs_applied = hs;
    /* TMR2 CH3 counts from the HS-off + DT edge, so it is the span minus DT */
    publish((uint16_t) hs, (uint16_t) (c.ls_span - DT));
}

bool buck_is_dcm(void) { return c.dcm; }

buck_fault_t buck_fault(void) { return c.fault; }

uint16_t buck_hs_counts(void) { return (uint16_t) c.hs_applied; }

uint16_t buck_ls_span_counts(void) { return (uint16_t) c.ls_span; }

float buck_voltage_ratio(void) { return c.vratio; }
