/*
 * Host tests for src/app/control.c on a simulated board (sim_board.h): start-up, the learned V_f
 * table, open and shorted LEDs, the fault policy and the command queue.
 *
 *   make -C tests test_control && tests/test_control [name...]
 */
#include <stdio.h>
#include <stdlib.h>
#include "sim_board.h"

static int fails, checks;
#define CHECK(cond, ...) do { checks++; if (!(cond)) { fails++; printf("FAIL %s:%d: ", __FILE__, __LINE__); printf(__VA_ARGS__); printf("\n"); } } while (0)

static double target_i;
static int lit(void) { return control_state() == CTL_ON && S.i_led > 0.5 * target_i; }
static int in_fault(void) { return control_state() == CTL_FAULT; }
static int is_off(void) { return control_state() == CTL_OFF; }

static double amps(double b) { return (double)curve_current(control_curve(), (float)b); }

static double table_max(const float *t)
{
    double m = -1e9;
    for (int k = 0; k < LED_NBINS; k++)
        if ((double)t[k] > m)
            m = (double)t[k];
    return m;
}

static double table_min(const float *t)
{
    double m = 1e9;
    for (int k = 0; k < LED_NBINS; k++)
        if ((double)t[k] < m)
            m = (double)t[k];
    return m;
}

/* snap on from off to b; returns ms until lit, or -1 */
static int snap_on(double b, uint32_t limit)
{
    target_i = amps(b);
    control_level(lvl(b), 0);
    return run_until(lit, limit);
}

/* ------------------------------------------------------------------ */
static void test_starts(void)
{
    const double bs[] = { 0.0, 0.1, 0.3, 0.6, 1.0 };
    for (unsigned n = 0; n < sizeof(bs) / sizeof(bs[0]); n++) {
        sim_reset(0.0);
        int t = snap_on(bs[n], 1000);
        CHECK(t >= 0 && t < 200, "b %.1f lit after %d ms", bs[n], t);
        if (bs[n] >= 0.3) {
            CHECK(t < 20, "b %.1f lit within 20 ms (%d)", bs[n], t);
            CHECK(table_min(control_led()->corr) > -0.3, "b %.1f the start leaves the table alone (%.2f)", bs[n],
                  table_min(control_led()->corr));
        }
        run_ms(300);
        CHECK(S.faults == 0, "b %.1f no fault (%d)", bs[n], S.last_fault);
        double rel = fabs(S.i_led - amps(bs[n])) / amps(bs[n]);
        CHECK(rel < 0.05, "b %.1f current %.3g vs %.3g", bs[n], S.i_led, amps(bs[n]));
        double vc = sim_cath(), h = (double)led_headroom(control_led(), (float)amps(bs[n]));
        CHECK(vc > 0.3 && vc < h + 0.6, "b %.1f cathode %.2f V (target %.2f)", bs[n], vc, h);
        /* off: back to the floor with nothing left over */
        control_level(0, 0);
        run_ms(50);
        CHECK(is_off() && S.vout < (double)VOUT_FLOOR_V + 0.1, "b %.1f off", bs[n]);
    }
    /* a snap overshoots neither current nor the 1 ms average */
    sim_reset(0.0);
    S.i_peak = S.i_peak_ms = 0.0;
    snap_on(0.5, 500);
    run_ms(200);
    CHECK(S.i_peak_ms < 1.1 * amps(0.5), "snap 1 ms peak %.3g vs %.3g", S.i_peak_ms, amps(0.5));
    /* fade in from black */
    sim_reset(0.0);
    target_i = amps(0.0);
    control_level(lvl(0.6), 2000);
    int t = run_until(lit, 500);
    CHECK(t >= 0 && t < 300, "fade-in starts after %d ms", t);
    run_ms(2500);
    CHECK(S.faults == 0 && fabs(S.i_led - amps(0.6)) / amps(0.6) < 0.05, "fade-in ends at %.3g", S.i_led);
}

static void test_open(void)
{
    const double bs[] = { 0.2, 0.3, 0.6, 1.0 };
    for (unsigned n = 0; n < sizeof(bs) / sizeof(bs[0]); n++) {
        sim_reset(0.0);
        S.open = 1;
        control_level(lvl(bs[n]), 0);
        int t = run_until(in_fault, 5000);
        CHECK(t >= 0 && S.last_fault == LFAULT_OPEN, "open at b %.1f: fault %d after %d ms", bs[n], S.last_fault, t);
        run_ms(20);
        CHECK(table_max(control_led()->corr) < 0.01, "open at b %.1f: learned rise reverted (%.2f)", bs[n],
              table_max(control_led()->corr));
        CHECK(S.vout < (double)VOUT_FLOOR_V + 0.2, "open at b %.1f: V_out at the floor", bs[n]);
    }
    /* three retries 5 s apart, then latched; the saved table never learned the open output */
    sim_reset(0.0);
    S.open = 1;
    control_level(lvl(1.0), 0);
    run_ms(30000);
    CHECK(S.faults == 4 && in_fault(), "open: %d faults, then latched", S.faults);
    CHECK(S.vout < (double)VOUT_FLOOR_V + 0.2, "open, latched: V_out at the floor");
    control_request_save();
    run_ms(5);
    CHECK(S.saves == 1 && table_max(S.saved.vf_corr) < 0.01, "open: saved table %.2f", table_max(S.saved.vf_corr));
    /* reconnect and clear: the next start is normal, not a short */
    S.open = 0;
    control_clear_fault();
    run_ms(5);
    CHECK(is_off(), "clear leaves the light off");
    int t = snap_on(0.6, 1000);
    run_ms(300);
    CHECK(t >= 0 && S.faults == 4, "after reconnecting: lit after %d ms, faults %d", t, S.faults);
}

static void test_intermittent(void)
{
    /* below 50 uA an open LED isn't reported: nothing happens, and reconnecting is normal */
    sim_reset(0.0);
    S.open = 1;
    control_level(lvl(0.1), 0);
    run_ms(3000);
    CHECK(S.faults == 0 && control_state() == CTL_ON, "open at b 0.1: no fault, stays on");
    S.open = 0;
    target_i = amps(0.1);
    int t0 = run_until(lit, 500);
    run_ms(500);
    CHECK(t0 >= 0 && S.faults == 0 && fabs(S.i_led - amps(0.1)) / amps(0.1) < 0.05, "reconnect at b 0.1: lit after %d ms", t0);

    sim_reset(0.0);
    snap_on(0.5, 500);
    run_ms(2000);
    S.open = 1;                                        /* a lead lets go for 300 ms */
    run_ms(300);
    CHECK(table_max(control_led()->corr) > 0.5, "while open the table rises (%.2f)", table_max(control_led()->corr));
    S.open = 0;
    S.i_peak = 0.0;
    run_ms(50);
    CHECK(table_max(control_led()->corr) < 0.5, "reconnect: rise thrown away at once (%.2f)", table_max(control_led()->corr));
    run_ms(450);
    CHECK(S.faults == 0, "reconnect: no fault (%d)", S.last_fault);
    CHECK(table_max(control_led()->corr) < 0.5, "reconnect: rise thrown away (%.2f)", table_max(control_led()->corr));
    CHECK(fabs(S.i_led - amps(0.5)) / amps(0.5) < 0.05, "reconnect: current back (%.3g)", S.i_led);
}

static void test_short(void)
{
    const double bs[] = { 0.0, 0.5, 1.0 };
    for (unsigned n = 0; n < sizeof(bs) / sizeof(bs[0]); n++) {
        sim_reset(0.0);
        S.shorted = 1;
        control_level(lvl(bs[n]), 0);
        int t = run_until(in_fault, 3000);
        CHECK(t >= 0 && t < 500 && S.last_fault == LFAULT_SHORT, "start into a short at b %.1f: fault %d after %d ms",
              bs[n], S.last_fault, t);
        CHECK(table_max(control_led()->corr) < 0.01 && table_min(control_led()->corr) > -0.01,
              "start into a short at b %.1f: table untouched", bs[n]);
    }
    /* a short while lit: the comparator, at once */
    sim_reset(0.0);
    snap_on(0.4, 500);
    run_ms(500);
    S.shorted = 1;
    int t = run_until(in_fault, 100);
    CHECK(t >= 0 && t <= 2 && S.last_fault == LFAULT_SHORT, "short while lit: fault %d after %d ms", S.last_fault, t);
    S.shorted = 0;
    /* the retry fades up slowly from black and ends at the level */
    S.i_peak = 0.0;
    run_ms(5100);
    CHECK(control_state() == CTL_ON || control_state() == CTL_STARTING, "retry after a short");
    run_ms(1200);
    CHECK(S.i_led < 0.5 * amps(0.4), "the retry after a short fades up slowly (%.3g at 1.2 s)", S.i_led);
    run_ms(2800);
    CHECK(S.faults == 1 && fabs(S.i_led - amps(0.4)) / amps(0.4) < 0.05, "retry reaches the level (%.3g, faults %d)",
          S.i_led, S.faults);
}

static void test_bad_table(void)
{
    /* the table thinks the LED is 3 V higher than it is (the board moved from another module):
     * the probe finds it and lowers the table before the light goes on */
    for (int k = 0; k < LED_NBINS; k++)
        sim_params.vf_corr[k] = 0.0f;
    sim_reset(0.0);
    for (int k = 0; k < LED_NBINS; k++)
        sim_params.vf_corr[k] = 3.0f;
    control_init(&sim_params);
    run_ms(10);
    int t = snap_on(0.5, 2000);
    run_ms(500);
    CHECK(t >= 0 && S.faults == 0, "table 3 V high: lit after %d ms, faults %d", t, S.faults);
    CHECK(fabs(S.i_led - amps(0.5)) / amps(0.5) < 0.05, "table 3 V high: current %.3g", S.i_led);
    CHECK((double)led_corr_at(control_led(), (float)amps(0.5)) < 1.0, "table 3 V high: corrected to %.2f",
          (double)led_corr_at(control_led(), (float)amps(0.5)));
    control_level(0, 0);
    run_ms(20);
    CHECK((double)led_corr_at(control_led(), (float)amps(0.5)) < 1.0, "table 3 V high: the correction is kept at turn-off");

    /* a table 4 V high, then a fast fade through currents the probe never visited */
    sim_reset(0.0);
    for (int k = 0; k < LED_NBINS; k++)
        sim_params.vf_corr[k] = 4.0f;
    control_init(&sim_params);
    run_ms(10);
    snap_on(0.2, 2000);
    run_ms(300);
    control_level(lvl(1.0), 300);
    run_ms(600);
    CHECK(S.faults == 0 && fabs(S.i_led - amps(1.0)) / amps(1.0) < 0.05, "table 4 V high: fast fade up without a fault (%d)",
          S.last_fault);

    /* the table thinks the LED is 3 V lower than it is: it learns up, confirms, and saves that */
    for (int k = 0; k < LED_NBINS; k++)
        sim_params.vf_corr[k] = 0.0f;
    sim_reset(3.0);
    t = snap_on(0.5, 2000);
    run_ms(3000);
    CHECK(t >= 0 && S.faults == 0, "LED 3 V high: lit after %d ms, faults %d", t, S.faults);
    double c = (double)led_corr_at(control_led(), (float)amps(0.5));
    CHECK(c > 2.5 && c < 3.5, "LED 3 V high: learned %.2f", c);
    control_level(0, 0);
    run_ms(20);
    control_request_save();
    run_ms(5);
    double g = 0.0;
    {
        ledmodel_t m = *control_led();
        led_load(&m, S.saved.vf_corr);
        g = (double)led_corr_at(&m, (float)amps(0.5));
    }
    CHECK(S.saves >= 1 && g > 2.5, "LED 3 V high: confirmed and saved (%.2f)", g);
}

static void test_fault_levels(void)
{
    /* a retry returns to the level; a level sent during the fault replaces it */
    sim_reset(0.0);
    snap_on(0.6, 500);
    run_ms(500);
    control_force_fault(LFAULT_BUCK);
    run_ms(5);
    CHECK(in_fault(), "forced fault");
    control_level(lvl(0.3), 0);
    run_ms(1100);
    run_ms(1500);
    CHECK(control_state() == CTL_ON && fabs(S.i_led - amps(0.3)) / amps(0.3) < 0.05, "retry goes to the new level (%.3g)",
          S.i_led);
    /* the user's clear: off, and it stays off */
    control_force_fault(LFAULT_BUCK);
    run_ms(5);
    control_clear_fault();
    run_ms(3000);
    CHECK(is_off() && control_level_target() == 0, "clear: stays off");
    /* off when the fault struck: a retry stays off */
    control_force_fault(LFAULT_BUCK);
    run_ms(1500);
    CHECK(is_off(), "retry of a fault that struck while off stays off");
    /* clear and a level in the same millisecond: both happen, in order */
    control_force_fault(LFAULT_BUCK);
    run_ms(5);
    control_clear_fault();
    control_level(lvl(0.5), 0);
    target_i = amps(0.5);
    int t = run_until(lit, 500);
    CHECK(t >= 0, "clear then level in one millisecond: lit after %d ms", t);
    /* link loss during a fault caps the retry at the fallback level */
    control_force_fault(LFAULT_BUCK);
    run_ms(5);
    control_link_lost();
    run_ms(2500);
    CHECK(control_level_target() <= lvl((double)sim_params.fallback_b), "link loss in a fault: retry at %u",
          control_level_target());
    /* raw calibration while lit faults to off */
    control_raw(1, 1000);
    run_ms(20);
    control_force_fault(LFAULT_BUCK);
    run_ms(1500);
    CHECK(!lit() && control_state() != CTL_RAW, "a fault in calibration mode doesn't come back on");
    control_clear_fault();
    run_ms(5);
}

static void test_retries(void)
{
    sim_reset(0.0);
    snap_on(0.5, 500);
    run_ms(200);
    for (int n = 0; n < 4; n++) {
        control_force_fault(LFAULT_SHORT);
        run_ms(5);
        run_ms(n < 3 ? 12000 : 6000);
    }
    CHECK(in_fault() && S.faults == 4, "four shorts: latched (%d faults)", S.faults);
    control_clear_fault();
    run_ms(5);
    snap_on(0.5, 500);
    for (int n = 0; n < 5; n++) {
        run_ms(61000);                                 /* a minute apart: never latches */
        control_force_fault(LFAULT_SHORT);
        run_ms(12000);
    }
    CHECK(control_state() == CTL_ON, "faults a minute apart don't latch");
    /* undervoltage clears by itself as often as it happens */
    for (int n = 0; n < 5; n++) {
        S.v48 = 30.0;
        run_ms(100);
        S.v48 = 48.0;
        run_ms(3000);
    }
    CHECK(control_state() == CTL_ON, "undervoltage doesn't count against the retries");
    /* a dead DAC is asked again every second */
    control_level(0, 0);
    run_ms(20);
    S.dac_dead = 1;
    control_force_fault(LFAULT_DAC);
    S.dac_inits = 0;
    run_ms(3500);
    CHECK(in_fault(), "dead DAC: still in fault");
    CHECK(S.dac_inits >= 2 && S.dac_inits <= 4, "dead DAC: asked once a second (%d times in 3.5 s)", S.dac_inits);
    S.dac_dead = 0;
    run_ms(1500);
    CHECK(!in_fault(), "DAC back: fault clears");
}

static void test_shapes(void)
{
    const double offs[] = { -2.0, 3.0, 6.0 };
    for (unsigned n = 0; n < sizeof(offs) / sizeof(offs[0]); n++) {
        sim_reset(offs[n]);
        int t = snap_on(0.5, 2000);
        CHECK(t >= 0 && t < 100, "module %+.0f V: lit after %d ms", offs[n], t);
        run_ms(2000);
        control_level(lvl(1.0), 2000);
        run_ms(2500);
        control_level(lvl(0.1), 3000);
        run_ms(3500);
        control_level(0, 2000);
        run_ms(2500);
        CHECK(S.faults == 0 && is_off(), "module %+.0f V: fades without a fault (%d)", offs[n], S.last_fault);
    }
    /* a fade-in from black on a module well above the model: the probe finds it at the bottom and
     * the sink hardly ever starves on the way up */
    const double ups[] = { 3.0, 6.0 };
    for (unsigned n = 0; n < 2; n++) {
        sim_reset(ups[n]);
        control_level(lvl(0.8), 3000);
        int starve = 0;
        for (int ms = 0; ms < 3300; ms++) {
            run_ms(1);
            if (control_state() == CTL_ON && sim_cath() < 0.08)
                starve++;
        }
        CHECK(starve < 60 && S.faults == 0, "module %+.0f V: fade-in from black starves %d ms", ups[n], starve);
    }
    /* a steeper low-current slope (more dies, or a different module) */
    sim_reset_shape(0.0, 0.9);
    snap_on(0.1, 2000);
    run_ms(3000);
    control_level(lvl(0.9), 4000);
    run_ms(4500);
    CHECK(S.faults == 0 && fabs(S.i_led - amps(0.9)) / amps(0.9) < 0.05, "steep slope: fade up without a fault");
}

static void test_fast_fades(void)
{
    sim_reset(0.0);
    snap_on(0.2, 500);
    run_ms(500);
    for (int n = 0; n < 10; n++) {
        control_level(lvl(n & 1 ? 0.2 : 1.0), 300);
        run_ms(400);
    }
    CHECK(S.faults == 0, "fast fades: no fault (%d)", S.last_fault);
    control_level(lvl(1.0), 0);
    control_level(lvl(0.05), 0);
    control_level(lvl(0.8), 0);
    run_ms(300);
    CHECK(S.faults == 0 && fabs(S.i_led - amps(0.8)) / amps(0.8) < 0.05, "three snaps in a millisecond: last one wins");
    /* off and on again during the tail */
    control_level(0, 2000);
    run_ms(1900);
    CHECK(control_state() == CTL_TAIL, "in the tail");
    target_i = amps(0.4);
    control_level(lvl(0.4), 0);
    int t = run_until(lit, 1000);
    CHECK(t >= 0 && S.faults == 0, "back on from the tail after %d ms", t);
}

/* the December 2026 external review's findings */
static void test_review(void)
{
    /* the probe at 5 uA with C60 off its nominal value (X7R under bias, or a different part): it must
     * still find a module well above the model, and not stop early */
    const double cs[] = { 15e-9, 23e-9, 33e-9 }, offs[] = { 3.0, 6.0 };
    for (unsigned a = 0; a < 3; a++)
        for (unsigned b = 0; b < 2; b++) {
            sim_reset(offs[b]);
            S.c60 = cs[a];
            control_level(lvl(0.6), 3000);
            int starve = 0;
            for (int ms = 0; ms < 3300; ms++) {
                run_ms(1);
                if (control_state() == CTL_ON && sim_cath() < 0.08)
                    starve++;
            }
            CHECK(S.faults == 0 && starve < 150, "C60 %.0f nF, module %+.0f V: fade-in from black starves %d ms",
                  cs[a] * 1e9, offs[b], starve);
            CHECK(fabs(S.i_led - amps(0.6)) / amps(0.6) < 0.05, "C60 %.0f nF, module %+.0f V: ends at the level",
                  cs[a] * 1e9, offs[b]);
        }
    /* a dead short while rises are pending: a lead that let go a moment ago, or the start-up probe's
     * finding spread across the table on a module above the model. Caught, not left burning */
    sim_reset(0.0);
    snap_on(0.6, 500);
    run_ms(1000);
    S.open = 1;
    run_ms(150);
    S.open = 0;
    S.shorted = 1;
    int t = run_until(in_fault, 500);
    CHECK(t >= 0 && t <= 60 && S.last_fault == LFAULT_SHORT, "short after a lead came back: fault after %d ms", t);
    S.shorted = 0;
    sim_reset(3.0);
    control_level(lvl(0.8), 3000);
    run_ms(1500);
    S.shorted = 1;
    t = run_until(in_fault, 500);
    CHECK(t >= 0 && t <= 5 && S.last_fault == LFAULT_SHORT, "short during a fade-in on a module above the model: fault after %d ms", t);
    S.shorted = 0;
    /* an NTC reading open is an over-temperature fault that stays until it reads again */
    sim_reset(0.0);
    snap_on(0.5, 500);
    S.ntc_bad = 1;
    run_ms(1500);
    CHECK(in_fault() && S.last_fault == LFAULT_OVERTEMP, "NTC open: fault %d", S.last_fault);
    run_ms(5000);
    CHECK(in_fault(), "NTC open: stays in fault");
    S.ntc_bad = 0;
    run_ms(2000);
    CHECK(!in_fault(), "NTC back: fault clears");
    /* off now during the tail means off now */
    sim_reset(0.0);
    snap_on(0.5, 500);
    run_ms(200);
    control_level(0, 3000);
    run_ms(2800);
    CHECK(control_state() == CTL_TAIL, "in the tail");
    control_level(0, 0);
    run_ms(2);
    CHECK(is_off(), "off during the tail: off at once");
    /* a fade to off takes the time asked for, tail included */
    sim_reset(0.0);
    snap_on(0.5, 500);
    run_ms(200);
    control_level(0, 400);
    int t_off = run_until(is_off, 2000);
    CHECK(t_off >= 380 && t_off <= 420, "400 ms fade to off took %d ms", t_off);
    /* a clear already queued doesn't clear a fault that arrives in the same millisecond */
    sim_reset(0.0);
    snap_on(0.5, 500);
    run_ms(100);
    control_clear_fault();
    control_force_fault(LFAULT_BUCK);
    run_ms(5);
    CHECK(in_fault(), "a queued clear doesn't swallow a new fault");
    control_clear_fault();
    run_ms(5);
    /* the confirmed table is saved by itself once the light is off */
    sim_reset(3.0);
    snap_on(0.5, 500);
    run_ms(3000);
    control_level(0, 0);
    run_ms(50);
    CHECK(S.saves >= 1 && table_max(S.saved.vf_corr) > 2.0, "learned table saved at turn-off (%d saves, %.2f)", S.saves,
          table_max(S.saved.vf_corr));
    int saves = S.saves;
    snap_on(0.5, 500);
    run_ms(500);
    control_level(0, 0);
    run_ms(50);
    CHECK(S.saves == saves, "not again within the hour");
    /* the DAC is read back during a long fade too */
    sim_reset(0.0);
    snap_on(0.2, 500);
    control_level(lvl(0.9), 10000);
    run_ms(1000);
    uint32_t e0 = control_dac_errors();
    S.reg[DAC8_REG_GAIN] = 0x1234;
    run_ms(100);
    CHECK(control_dac_errors() > e0, "DAC read-back runs while fading");
    /* link loss while still starting: the blinks are at the level it was going to, not dark */
    sim_reset(0.0);
    control_level(lvl(0.6), 0);
    run_ms(1);
    control_link_lost();
    run_ms(150);
    CHECK(control_level_target() > lvl(0.3), "link loss while starting: blinks at the level (%u)", control_level_target());
    run_ms(3000);
    CHECK(control_level_target() == lvl((double)sim_params.fallback_b), "then the fallback");
    /* calibration mode entered from a lit fixture: nothing learned before it is kept */
    sim_reset(0.0);
    snap_on(0.3, 500);
    S.open = 1;
    run_ms(200);
    S.open = 0;
    control_raw(2, 1000);
    run_ms(20);
    CHECK(table_max(control_led()->corr) < 0.01, "calibration from lit: pending rise dropped (%.2f)",
          table_max(control_led()->corr));
    control_raw_exit();
    run_ms(5);
}

static void test_misc(void)
{
    sim_reset(0.0);
    snap_on(0.5, 500);
    CHECK(control_vf_reset() == -1, "vfreset refused while lit");
    control_level(0, 0);
    run_ms(10);
    control_led()->corr[3] = control_led()->good[3] = 1.0f;
    CHECK(control_vf_reset() == 0 && table_max(control_led()->good) == 0.0, "vfreset clears");
    run_ms(5);
    CHECK(S.saves == 1, "vfreset saves");
    /* a save while lit at a low level stores only the confirmed table */
    sim_reset(0.0);
    snap_on(0.3, 500);
    run_ms(200);
    S.open = 1;
    run_ms(200);
    control_request_save();
    run_ms(5);
    CHECK(S.saves == 1 && table_max(S.saved.vf_corr) < 0.01, "save while starving stores %.2f",
          table_max(S.saved.vf_corr));
    S.open = 0;
    /* a rise pending at one current isn't confirmed by a settled reading at another */
    sim_reset(0.0);
    snap_on(0.3, 500);
    run_ms(500);
    S.open = 1;
    run_ms(300);
    S.open = 0;
    control_level(lvl(0.95), 0);
    run_ms(1000);
    control_level(0, 0);
    run_ms(20);
    control_request_save();
    run_ms(5);
    CHECK(S.faults == 0 && table_max(S.saved.vf_corr) < 0.3, "a far-away settled reading confirms nothing here (%.2f)",
          table_max(S.saved.vf_corr));
    /* identify and link loss from a lit fixture */
    sim_reset(0.0);
    snap_on(0.8, 500);
    run_ms(200);
    control_link_lost();
    run_ms(3000);
    CHECK(control_level_target() <= lvl((double)sim_params.fallback_b) && S.faults == 0, "link loss settles at the fallback");
}

/* ------------------------------------------------------------------ */
static const struct { const char *name; void (*fn)(void); } TESTS[] = {
    { "starts", test_starts }, { "open", test_open }, { "intermittent", test_intermittent },
    { "short", test_short }, { "bad_table", test_bad_table }, { "fault_levels", test_fault_levels },
    { "retries", test_retries }, { "shapes", test_shapes }, { "fast_fades", test_fast_fades },
    { "misc", test_misc }, { "review", test_review },
};

int main(int argc, char **argv)
{
    for (unsigned n = 0; n < sizeof(TESTS) / sizeof(TESTS[0]); n++) {
        int run = argc < 2;
        for (int a = 1; a < argc; a++)
            run |= !strcmp(argv[a], TESTS[n].name);
        if (!run)
            continue;
        int f0 = fails;
        TESTS[n].fn();
        printf("%-13s %s\n", TESTS[n].name, fails == f0 ? "ok" : "FAILED");
    }
    printf("%d checks, %d failures\n", checks, fails);
    return fails ? 1 : 0;
}
