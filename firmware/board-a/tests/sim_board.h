/*
 * A simulated Board A for host tests of src/app/control.c: every hw.h function the controller
 * calls, on top of a physical model of what hangs off the pins.
 *
 *   V_out      follows the buck DAC with a 250 us time constant.
 *   LED        V_f(I) = (VF0 + off) + slope * ln(I / 1.4) + RS * (I - 1.4); `off` and `slope` are
 *              the module under test, so they need not match the firmware's own model.
 *   C60        22 nF (plus 1 nF of LED and leads) across the LED. The LED's exponential current and
 *              the sinks charge and discharge it; solved with implicit Euler, since the LED makes
 *              the node stiff.
 *   sinks      draw the current their DAC codes ask for while the cathode is above the little
 *              they need, less in proportion below it, nothing with the gate clamps on. The FETs'
 *              body diodes hold the cathode above -0.6 V.
 *   tap        1 M / 1 nF from the cathode, clamped by D3 to 3.3 V plus a diode; the ADC and COMP1
 *              (3.0 V) read it. Once a scan (784 us) the ADC's 5 pF sampling capacitor arrives charged to
 *              the previous channel's voltage (VREFINT, 1.21 V) and shares it with the tap's 1 nF.
 */
#ifndef SIM_BOARD_H
#define SIM_BOARD_H

#include <math.h>
#include <string.h>
#include "config.h"
#include "control.h"

#define SIM_ADC_SCAN_S 784e-6
#define SIM_ADC_SHARE  (5e-12 / (1e-9 + 5e-12))
#define SIM_TAP_TAU 1e-3
#define SIM_SUBSTEPS 4

typedef struct {
    /* the module and the world: set by the tests */
    double off, slope;            /* LED: volts above the typical V_f, low-current slope */
    int open, shorted;            /* LED disconnected / shorted */
    double v48;
    int pg_bad;                   /* buck power-good forced low */
    int dac_dead;                 /* the DAC80504 fails its start-up check and its read-back */
    double temp_c;
    double c60;                   /* C60 plus the LED's own capacitance, farads (23 nF unless a test says) */
    double adc_prev_v;            /* the ADC channel converted before the tap */
    int ntc_bad;                  /* an NTC reads open */

    /* plant state */
    double vout, vcmd, vled, tap, i_led, i_sink;
    uint16_t reg[16], active[NCH];
    int clamps, comp_irq;
    uint32_t ms, ticks;
    double t_scan;

    /* what the tests look at */
    int faults, saves, dac_inits;
    uint8_t last_fault;
    params_t saved;
    double i_peak;                /* largest LED current since the test last zeroed it */
    double i_peak_ms, i_ms_sum;   /* the same for the average over each millisecond */
    ctl_state_t prev_state;
} sim_t;

static sim_t S;

/* ---------------------------------------------------------------- the LED and the sinks */
static double sim_vf(double i)
{
    return ((double)VF0_DEFAULT_V + S.off) + S.slope * log(i / (double)VF_REF_I_A) + (double)VF_RS_OHM * (i - (double)VF_REF_I_A);
}

static double sim_i_set(void)
{
    double t = 0.0;
    if (S.clamps)
        return 0.0;
    for (int k = 0; k < NCH; k++)
        t += (double)channel_amps(control_channels(), k, S.active[k]);
    return t;
}

static double sim_v_need(void)
{
    double v = 0.05;
    for (int k = 0; k < NCH; k++)
        v += 1.5 * (double)channel_amps(control_channels(), k, S.active[k]) * (double)CH_RS[k];
    return v;
}

static double sim_sink(double i_set, double v_need, double v_cath)
{
    if (v_cath >= v_need)
        return i_set;
    return v_cath > 0.0 ? i_set * v_cath / v_need : 0.0;
}

static void sim_substep(double dt)
{
    S.vout += (S.vcmd - S.vout) * (1.0 - exp(-dt / (double)VOUT_TAU_S));
    double i_set = sim_i_set(), v_need = sim_v_need();
    double v_old = S.vled, v_new, i_led = 0.0;
    if (S.shorted) {
        v_new = 0.0;
        i_led = sim_sink(i_set, v_need, S.vout);
    } else if (S.open) {
        /* C dv/dt = i_sink(vout - v): the left side rises with v, the right side falls */
        double lo = v_old, hi = S.vout + 0.6 > v_old ? S.vout + 0.6 : v_old;
        for (int n = 0; n < 50; n++) {
            double mid = 0.5 * (lo + hi);
            if (S.c60 * (mid - v_old) / dt - sim_sink(i_set, v_need, S.vout - mid) < 0.0)
                lo = mid;
            else
                hi = mid;
        }
        v_new = 0.5 * (lo + hi);
    } else {
        /* unknown: the LED's current. g(i) = C (V_f(i) - v_old) / dt + i - i_sink rises with i */
        double lo = -80.0, hi = log(5.0);
        for (int n = 0; n < 60; n++) {
            double mid = 0.5 * (lo + hi), i = exp(mid), v = sim_vf(i);
            if (S.c60 * (v - v_old) / dt + i - sim_sink(i_set, v_need, S.vout - v) < 0.0)
                lo = mid;
            else
                hi = mid;
        }
        i_led = exp(0.5 * (lo + hi));
        v_new = sim_vf(i_led);
    }
    if (S.vout - v_new < -0.6)                         /* body diodes */
        v_new = S.vout + 0.6;
    S.vled = v_new;
    S.i_led = i_led;
    S.i_sink = sim_sink(i_set, v_need, S.vout - v_new);
    if (i_led > S.i_peak)
        S.i_peak = i_led;
    S.i_ms_sum += i_led;
    double vc = S.vout - v_new;
    double drive = vc > 3.8 ? 3.8 : (vc < -0.6 ? -0.6 : vc);
    S.tap += (drive - S.tap) * (1.0 - exp(-dt / SIM_TAP_TAU));
    S.t_scan += dt;
    if (S.t_scan >= SIM_ADC_SCAN_S) {
        S.t_scan -= SIM_ADC_SCAN_S;
        S.tap += (S.adc_prev_v - S.tap) * SIM_ADC_SHARE;
    }
}

static double sim_cath(void) { return S.vout - S.vled; }
static double sim_tap_adc(void) { return S.tap < 0.0 ? 0.0 : (S.tap > 3.3 ? 3.3 : S.tap); }

/* ---------------------------------------------------------------- hw.h */
uint32_t hw_millis(void) { return S.ms; }
void hw_delay_us(uint32_t us) { (void)us; }
void hw_iwdg_kick(void) {}
void hw_tick_lock(int lock) { (void)lock; }
void hw_clamps(int on) { S.clamps = on; }
int hw_buck_pg(void) { return !S.pg_bad; }
float hw_adc_cath_fast(void) { return (float)sim_tap_adc(); }
float hw_adc_vout_fast(void) { return (float)S.vout; }
void hw_comp_enable_irq(int en) { S.comp_irq = en; }
int hw_comp_output(void) { return S.tap > (double)CATH_TRIP_MAX_V; }

void hw_buckdac_set(float v_dac)
{
    double v = (double)(v_dac < VDAC_MIN_V ? VDAC_MIN_V : (v_dac > VDAC_MAX_V ? VDAC_MAX_V : v_dac));
    double vo = (double)BUCK_V0 - (double)BUCK_K * v;
    S.vcmd = vo < S.v48 - 1.0 ? vo : (S.v48 > 1.0 ? S.v48 - 1.0 : 0.0);
}

void hw_adc_read(analog_t *a)
{
    memset(a, 0, sizeof(*a));
    a->vdda = 3.3f;
    a->v_out = (float)S.vout;
    a->v_cath = (float)sim_tap_adc();
    a->v_48 = (float)S.v48;
    double r = (double)NTC_R25 * exp((double)NTC_B * (1.0 / (S.temp_c + 273.15) - 1.0 / 298.15));
    for (int n = 0; n < 4; n++)
        a->ntc_v[n] = (float)(3.3 * r / (r + (double)NTC_RPULL));
    if (S.ntc_bad)
        a->ntc_v[1] = 3.3f;
    /* the op-amp of the channel carrying the current goes to its rail when the sink is starved */
    int m = 0;
    for (int k = 1; k < NCH; k++)
        if (channel_amps(control_channels(), k, S.active[k]) > channel_amps(control_channels(), m, S.active[m]))
            m = k;
    for (int k = 0; k < NCH; k++)
        a->gmon[k] = S.clamps || S.active[k] == 0 ? 0.0f : 2.5f;
    if (!S.clamps && sim_i_set() > 0.0 && sim_cath() < sim_v_need())
        a->gmon[m] = 4.8f;
}

int dac8_init(void)
{
    S.dac_inits++;
    if (S.dac_dead)
        return 8;
    memset(S.reg, 0, sizeof(S.reg));
    memset(S.active, 0, sizeof(S.active));
    S.reg[DAC8_REG_SYNC] = DAC8_SYNC_VAL;
    S.reg[DAC8_REG_GAIN] = DAC8_GAIN_VAL;
    S.reg[DAC8_REG_CONFIG] = DAC8_CONFIG_VAL;
    return 0;
}
void dac8_write(uint8_t reg, uint16_t val) { S.reg[reg & 15u] = val; }
uint16_t dac8_read(uint8_t reg) { return S.dac_dead ? 0xFFFFu : S.reg[reg & 15u]; }
void dac8_load(void)
{
    for (int k = 0; k < NCH; k++)
        S.active[k] = S.reg[DAC8_REG_DAC0 + k];
}

int hw_flash_store(const void *src, size_t n)
{
    memcpy(&S.saved, src, n < sizeof(S.saved) ? n : sizeof(S.saved));
    S.saves++;
    return 0;
}

/* ---------------------------------------------------------------- running it */
static params_t sim_params;

static void sim_tick(void)
{
    control_tick();
    for (int n = 0; n < SIM_SUBSTEPS; n++) {
        sim_substep(1.0 / (double)TICK_HZ / SIM_SUBSTEPS);
        if (S.comp_irq && S.tap > (double)CATH_TRIP_MAX_V) {   /* COMP1's interrupt, as hw_analog.c has it */
            S.clamps = 1;
            S.comp_irq = 0;
            control_fault_isr();
        }
    }
    ctl_state_t st = control_state();
    if (st == CTL_FAULT && S.prev_state != CTL_FAULT) {
        S.faults++;
        S.last_fault = control_fault();
    }
    S.prev_state = st;
}

static void run_ms(uint32_t ms)
{
    while (ms--) {
        for (unsigned n = 0; n < TICK_HZ / 1000u; n++)
            sim_tick();
        S.ms++;
        double avg = S.i_ms_sum / (double)(TICK_HZ / 1000u * SIM_SUBSTEPS);
        if (avg > S.i_peak_ms)
            S.i_peak_ms = avg;
        S.i_ms_sum = 0.0;
        control_background();
    }
}

/* run until cond(), at most ms; returns the milliseconds it took, or -1 */
static int run_until(int (*cond)(void), uint32_t ms)
{
    for (uint32_t t = 0; t < ms; t++) {
        if (cond())
            return (int)t;
        run_ms(1);
    }
    return cond() ? (int)ms : -1;
}

/* a board just powered up with a module `off` volts above typical and the given low-current slope */
static void sim_reset_shape(double off, double slope)
{
    uint32_t ms = S.ms;
    memset(&S, 0, sizeof(S));
    S.ms = ms + 1000u;                                 /* time keeps going between tests */
    S.off = off;
    S.slope = slope;
    S.v48 = 48.0;
    S.temp_c = 25.0;
    S.c60 = 23e-9;
    S.adc_prev_v = 1.21;
    S.clamps = 1;
    S.vout = S.vcmd = (double)VOUT_FLOOR_V;
    S.vled = (double)VOUT_FLOOR_V + 0.6;                       /* C60 as a turn-off leaves it */
    S.prev_state = CTL_OFF;
    dac8_init();
    params_defaults(&sim_params);
    control_init(&sim_params);
    run_ms(50);
}

static void sim_reset(double off) { sim_reset_shape(off, (double)VF_NNVT_V); }
static uint16_t lvl(double b) { return curve_level_from_b((float)b); }

#endif
