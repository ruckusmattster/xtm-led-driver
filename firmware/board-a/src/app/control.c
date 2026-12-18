#include "control.h"
#include "config.h"
#include "fade.h"
#include <math.h>
#include <string.h>

#define DT                (1.0f / (float)TICK_HZ)
#define TAIL_FRACTION     0.15f
#define TAIL_MIN_S        0.10f
#define TAIL_MAX_S        3.0f
#define PROBE_MAX_A       1e-3f
#define VOUT_SETTLE_TICKS 8u        /* 2 ms for V_out to rise before a sink moves */
#define COMP_MASK_TICKS   12u       /* 3 ms: the cathode tap's RC plus margin */
#define CLAMP_DELAY_TICKS 2u        /* op-amps wind down before the clamps engage */
#define SAVE_MAX_A        10e-3f
/* start-up probe: a small current pulls the cathode down through C60; a cathode that stays high means
 * the table is too high for this LED (V_out steps down to find it) or a short (it never comes down) */
#define PROBE_SETTLE_TICKS 8u       /* 2 ms before the cathode reading counts */
#define PROBE_WAIT_MIN_S  0.02f
#define PROBE_WAIT_MAX_S  2.0f
#define PROBE_STEP_TICKS  4u        /* then V_out steps down 0.5 V every millisecond */
#define PROBE_STEP_V      0.5f
#define PROBE_UP_V        0.25f     /* a starving probe: V_out steps up 0.25 V at a time ... */
#define PROBE_UP_DWELL_S  0.003f    /* ... and waits 3 ms (three tap time constants) plus twice the time the
                                     * probe takes to pull the step back out of C60 before the next one */
#define HIGH_TAP_MS       50u       /* the tap clamped high this long while lit is a short, mask or not */
#define NTC_BAD_MS        1000u     /* an NTC reading open or shorted this long is an over-temperature fault */
#define AUTOSAVE_MS       3600000u  /* a changed confirmed table is saved at most once an hour, light off */
#define AUTOSAVE_DV       0.1f      /* ... when a bin has moved this far from what flash holds */
#define PROBE_STILL_V     0.03f     /* a cathode reading counts once it moves less than this in 1 ms */
#define PROBE_SHIFT_MIN_V 0.3f      /* the probe moves the table when it finds the LED further away */
#define CMDQ_LEN          8u        /* commands from the main loop to the tick */
#define RETRY_FADE_RATE   0.15f     /* curve per second: slow enough for the V_f table to learn on the way */
#define RETRY_RESET_MS    60000u    /* this long without a fault and the three retries are back */

/* CMD_CLEAR is the user's: the fault goes and the light stays off. CMD_RETRY is the fault policy's:
 * the light comes back to the level it had when the fault struck (or was given since). */
enum { CMD_NONE, CMD_LEVEL, CMD_RAW, CMD_RAW_EXIT, CMD_CLEAR, CMD_RETRY };

typedef struct {
    uint8_t kind;
    int8_t ch;
    uint16_t level;
    uint16_t code;
    float fade_s;
} cmd_t;

typedef struct {
    params_t *p;
    curve_t curve;
    channels_t ch;
    ledmodel_t led;
    analog_t an;
    float temp[4];

    /* command queue, main loop -> tick: one writer (q_head), one reader (q_tail) */
    cmd_t q[CMDQ_LEN];
    volatile uint32_t q_head, q_tail;

    /* requests from the tick to the background, which owns every write to the LED model */
    volatile uint8_t led_revert_req, led_shift_req;
    volatile float led_shift_i, led_shift_dv;

    /* flags into the tick */
    volatile uint8_t fault_req;
    volatile uint8_t fault_isr;
    volatile float derate;

    /* tick-owned */
    volatile ctl_state_t state;
    volatile uint8_t fault;
    fade_t fade;
    volatile uint16_t level_target;
    volatile uint16_t fault_level;      /* what a retry returns to */
    float b_target, fade_s;
    int off_after_fade;
    float tail_s, tail_v0;
    volatile float i_applied;
    float i_start, i_probe;
    float vcmd, vmodel;
    uint16_t codes[NCH], written[NCH];
    int force_write;
    uint32_t phase_ticks, pause_ticks, probe_wait_ticks;
    float probe_v0;                     /* V_out the probe started at */
    uint32_t probe_up_ticks, probe_last_up;
    float vc_hist[4];                   /* the last millisecond of cathode readings, one per tick */
    int phase;
    int raw_ch;
    uint16_t raw_code, raw_next;
    uint32_t raw_pending;
    uint32_t comp_mask;
    int comp_irq_on;
    int clamps_on;
    uint32_t clamp_delay;
    uint32_t rb_index;
    volatile uint32_t rb_errors;
    uint32_t ticks;
    volatile float b_now;
    float total_last;                   /* modelled total at the last applied codes, for monotonic fades */

    /* background */
    uint32_t last_ms, t_fault_ms, t_last_fault_ms, retries, uv_ms, pg_ms, open_ms, short_ms, high_ms, ntc_bad_ms;
    uint32_t t_autosave_ms;
    uint8_t temp_ok[4];
    uint32_t rb_seen, rb_window_ms, rb_window_errs;
    uint32_t last_learn_ms;
    int save_pending;
    struct {
        int active, step, blinks;
        uint32_t t_next;
        uint16_t l_orig, l_dim, l_final;
        uint32_t final_ms;
        int from_off;
    } seq;
} ctl_t;

static ctl_t C;
static const float VMODEL_K = 0.6321206f;   /* 1 - exp(-DT / VOUT_TAU_S), DT = tau = 250 us */
static const float NTC_DERATE_C[4] = NTC_DERATE;
static const float NTC_TRIP_C[4] = NTC_TRIP;

static float clampf(float x, float lo, float hi) { return x < lo ? lo : (x > hi ? hi : x); }
static void request_fault(uint8_t f);
static float vout_target(float i) { return clampf(led_vout_target(&C.led, i), VOUT_FLOOR_V, VOUT_MAX_V); }

/* ================================================================== tick helpers */

static void codes_zero(void)
{
    for (int k = 0; k < NCH; k++)
        C.codes[k] = 0;
}

static void codes_for(float i)
{
    float s[NCH];
    channels_split(&C.ch, i, s);
    for (int k = 0; k < NCH; k++)
        C.codes[k] = channel_code(&C.ch, k, s[k]);
}

static float codes_total(const uint16_t *codes)
{
    float t = 0.0f;
    for (int k = 0; k < NCH; k++)
        t += channel_amps(&C.ch, k, codes[k]);
    return t;
}

/* Two channels with different step sizes can make the quantised sum dip by one step of the
 * finer channel inside a blend band. Along a fade, refuse any code set that would move the
 * total against the fade's direction: the output is then monotonic step by step. */
static void codes_for_monotonic(float i, float rate)
{
    uint16_t prev[NCH];
    for (int k = 0; k < NCH; k++)
        prev[k] = C.codes[k];
    codes_for(i);
    float t = codes_total(C.codes);
    if ((rate > 0.0f && t < C.total_last) || (rate < 0.0f && t > C.total_last)) {
        for (int k = 0; k < NCH; k++)
            C.codes[k] = prev[k];
        return;
    }
    C.total_last = t;
}

static void clamps(int on)
{
    if (on != C.clamps_on) {
        hw_clamps(on);
        C.clamps_on = on;
    }
}

static void enter_fault(uint8_t f)
{
    /* a retry returns to the level the light was going to; a light already off or fading to off stays off */
    C.fault_level = (C.state == CTL_ON || C.state == CTL_STARTING) ? C.level_target : 0u;
    C.led_revert_req = 1;                           /* nothing learned since the last confirmation counts */
    C.fault = f;
    C.phase = 0;
    C.state = CTL_FAULT;
    codes_zero();
    C.force_write = 1;
    C.vcmd = VOUT_FLOOR_V;
    C.i_applied = 0.0f;
    channels_disarm_all(&C.ch);
    fade_init(&C.fade, 0.0f);
    C.off_after_fade = 0;
    clamps(1);
}

static void go_off_now(void)
{
    if (C.state != CTL_OFF)
        C.led_revert_req = 1;
    codes_zero();
    C.vcmd = VOUT_FLOOR_V;
    C.state = CTL_OFF;
    C.i_applied = 0.0f;
    channels_disarm_all(&C.ch);
    fade_init(&C.fade, 0.0f);
    C.off_after_fade = 0;
    C.clamp_delay = CLAMP_DELAY_TICKS;
}

static float cap_current(float i)
{
    float cap = C.curve.i_max * C.derate;
    if (cap > I_ABS_MAX_A)
        cap = I_ABS_MAX_A;
    return i > cap ? cap : i;
}

static void start_on(float b, float fade_s)
{
    C.b_target = b;
    C.fade_s = fade_s;
    C.i_start = cap_current(curve_current(&C.curve, fade_s > 0.0f ? 0.0f : b));
    C.i_probe = C.i_start < PROBE_MAX_A ? C.i_start : PROBE_MAX_A;
    C.state = CTL_STARTING;
    C.phase = 0;
    C.phase_ticks = 0;
    codes_zero();
    channels_disarm_all(&C.ch);
    C.vcmd = vout_target(C.i_probe);                 /* the probe's V_out; tick_on raises it ahead of the current */
    C.probe_v0 = C.vcmd;
    C.comp_mask = COMP_MASK_TICKS;
    float ip = C.i_probe > 1e-9f ? C.i_probe : 1e-9f;
    /* time for the probe to pull C60 (charged to about V_out when V_out rose) down to the headroom
     * target, twice over */
    float wait = clampf(2.0f * CATH_C_F * C.vcmd / ip, PROBE_WAIT_MIN_S, PROBE_WAIT_MAX_S);
    C.probe_wait_ticks = (uint32_t)(wait * (float)TICK_HZ);
    float dwell = PROBE_UP_DWELL_S + 2.0f * CATH_C_F * PROBE_UP_V / ip;
    C.probe_up_ticks = (uint32_t)(clampf(dwell, 0.001f, 0.1f) * (float)TICK_HZ);
    C.probe_last_up = 0;
}

static void go_on(void)
{
    C.total_last = codes_total(C.codes);
    fade_init(&C.fade, C.fade_s > 0.0f ? 0.0f : C.b_target);
    fade_start(&C.fade, C.b_target, C.fade_s);
    C.off_after_fade = 0;
    C.state = CTL_ON;
    C.comp_mask = COMP_MASK_TICKS;
}

static void level_cmd(uint16_t level, float t)
{
    float b = curve_b_from_level(level);
    C.level_target = level;
    switch (C.state) {
    case CTL_OFF:
        if (level > 0)
            start_on(b, t);
        break;
    case CTL_STARTING:
        if (level == 0)
            go_off_now();
        else {
            C.b_target = b;
            C.fade_s = t;
        }
        break;
    case CTL_ON:
        if (level == 0) {
            if (t <= 0.0f)
                go_off_now();
            else {
                /* the fade, then the voltage-mode tail, take t between them */
                C.tail_s = clampf(t * TAIL_FRACTION, TAIL_MIN_S, TAIL_MAX_S);
                if (C.tail_s > 0.5f * t)
                    C.tail_s = 0.5f * t;
                fade_start(&C.fade, 0.0f, t - C.tail_s);
                C.off_after_fade = 1;
            }
        } else {
            fade_start(&C.fade, b, t);
            C.off_after_fade = 0;
        }
        C.total_last = codes_total(C.codes);
        break;
    case CTL_TAIL:
        if (level == 0 && t <= 0.0f)
            go_off_now();                            /* off now means now, tail or not */
        else if (level > 0) {
            /* let the saturated sink unwind before V_out comes back up */
            codes_zero();
            C.b_target = b;
            C.fade_s = t;
            C.state = CTL_STARTING;
            C.phase = -1;
            C.phase_ticks = 0;
            C.pause_ticks = TICK_HZ / 50u;      /* 20 ms */
        }
        break;
    case CTL_FAULT:
        C.fault_level = level;                       /* a level sent during a fault is where a retry goes */
        break;
    default:
        break;                                       /* RAW ignores levels */
    }
}

static void handle_cmd(const cmd_t *c)
{
    switch (c->kind) {
    case CMD_LEVEL:
        level_cmd(c->level, c->fade_s);
        break;
    case CMD_RAW:
        if (C.state == CTL_FAULT)
            break;
        if (C.state != CTL_RAW) {
            if (C.state != CTL_OFF)
                C.led_revert_req = 1;
            C.i_applied = 0.0f;
            codes_zero();
            channels_disarm_all(&C.ch);
            fade_init(&C.fade, 0.0f);
            C.state = CTL_RAW;
            C.raw_ch = -1;
            C.raw_code = 0;
            clamps(0);
        }
        C.raw_next = c->code;
        if (c->ch != C.raw_ch) {                     /* new channel: zero the old one first */
            codes_zero();
            C.raw_code = 0;
            C.raw_ch = c->ch;
        }
        C.raw_pending = VOUT_SETTLE_TICKS;           /* V_out first, then the code */
        break;
    case CMD_RAW_EXIT:
        if (C.state == CTL_RAW)
            go_off_now();
        break;
    case CMD_CLEAR:                                  /* the user's clear: off, and it stays off */
        if (C.state == CTL_FAULT) {
            C.fault = LFAULT_NONE;
            C.state = CTL_OFF;
            C.level_target = 0;
            C.fault_level = 0;
        }
        break;
    case CMD_RETRY:                                  /* the fault policy's: back to fault_level */
        if (C.state == CTL_FAULT) {
            uint8_t was = C.fault;
            C.fault = LFAULT_NONE;
            C.state = CTL_OFF;
            C.level_target = 0;
            if (C.fault_level) {
                /* after a short, fade up slowly from black so the table learns on the way */
                float t = c->fade_s;
                float b = curve_b_from_level(C.fault_level);
                if (was == LFAULT_SHORT && b / RETRY_FADE_RATE > t)
                    t = b / RETRY_FADE_RATE;
                level_cmd(C.fault_level, t);
            }
        }
        break;
    default:
        break;
    }
}

static void tick_starting(void)
{
    C.phase_ticks++;
    if (C.phase < 0) {                               /* pause after aborting a tail */
        C.vcmd = VOUT_FLOOR_V > C.vcmd ? VOUT_FLOOR_V : C.vcmd;
        if (C.phase_ticks >= C.pause_ticks)
            start_on(C.b_target, C.fade_s);
        return;
    }
    if (C.phase == 0) {                              /* V_out rises with every sink in its dead zone */
        if (C.phase_ticks >= VOUT_SETTLE_TICKS) {
            clamps(0);
            channels_arm(&C.ch, C.i_probe, C.i_probe);
            codes_for(C.i_probe);
            C.i_applied = C.i_probe;
            C.phase = 1;
            C.phase_ticks = 0;
        }
        return;
    }
    if (C.phase == 2) {                              /* waiting for the background to shift the table */
        if (!C.led_shift_req)
            go_on();
        return;
    }
    /* phase 1: the probe pulls the cathode down through C60. A shorted LED can't be pulled down; a
     * table set too high for this LED leaves the cathode high too, until V_out comes down to it. A
     * table set too low starves the probe: V_out steps up until the cathode comes off the floor.
     * Each V_out step moves the cathode with it at once (C60 holds the LED's voltage), and a small
     * probe takes a while to pull it back, so a reading only counts once it has stopped moving. */
    float vc = hw_adc_cath_fast();
    float h = led_headroom(&C.led, C.i_probe);
    float vc_1ms = C.vc_hist[C.phase_ticks & 3u];      /* the reading 4 ticks ago */
    C.vc_hist[C.phase_ticks & 3u] = vc;
    if (C.phase_ticks < PROBE_SETTLE_TICKS)
        return;
    int still = fabsf(vc - vc_1ms) <= PROBE_STILL_V;
    if (C.probe_last_up && C.phase_ticks - C.probe_last_up < C.probe_up_ticks)
        return;                                      /* after a step up: let C60 and the tap settle */
    if (vc < LEARN_VC_LOW_V) {                       /* starving */
        if (!still)
            return;
        if (C.vcmd + PROBE_UP_V <= fminf(C.probe_v0 + LED_OPEN_CORR_V, VOUT_MAX_V)) {
            C.vcmd += PROBE_UP_V;
            C.probe_last_up = C.phase_ticks;
        }
        else {
            C.vcmd = C.probe_v0;                     /* nothing conducts: most likely an open LED, which */
            go_on();                                 /* the open-LED check will report; nothing learned */
        }
        return;
    }
    if (vc < h + 1.0f) {
        if (!still)
            return;
        /* where the LED is: what V_out moved by, less what the cathode is still off its target */
        float dv = (C.vcmd - C.probe_v0) - (vc - h);
        if (fabsf(dv) > PROBE_SHIFT_MIN_V) {
            C.led_shift_i = C.i_probe;
            C.led_shift_dv = dv;
            C.led_shift_req = 1;
            C.phase = 2;
        } else
            go_on();
        return;
    }
    if (C.phase_ticks < C.probe_wait_ticks || (C.phase_ticks - C.probe_wait_ticks) % PROBE_STEP_TICKS)
        return;
    C.vcmd -= PROBE_STEP_V;
    if (C.vcmd < SHORT_VF_MIN_V + h)
        enter_fault(LFAULT_SHORT);
}

static void tick_on(void)
{
    float b = fade_step(&C.fade);
    C.b_now = b;
    if (C.off_after_fade && !C.fade.active && b <= 0.0f) {
        C.state = CTL_TAIL;
        C.phase_ticks = 0;
        C.tail_v0 = C.vcmd;
        for (int k = 0; k < NCH - 1; k++)
            C.ch.armed[k] = 0;
        return;
    }
    float i_des = cap_current(curve_current(&C.curve, b));
    float rate = fade_rate(&C.fade);
    float i_lead = i_des;
    float i_arm = i_des;
    if (rate > 0.0f) {
        float il = cap_current(curve_current(&C.curve, fade_ahead(&C.fade, 0.002f)));
        if (il > i_lead)
            i_lead = il;
        i_arm = cap_current(curve_current(&C.curve, fade_ahead(&C.fade, ARM_LOOKAHEAD_S)));
    }
    /* V_out leads rising current and follows falling current one tick later */
    float i_prev = C.i_applied;
    C.vcmd = vout_target(i_lead > i_prev ? i_lead : i_prev);
    float i_app = i_des;
    if (i_des > i_prev) {
        float v_req = led_vout_target(&C.led, i_des);
        if (v_req > C.vmodel + 0.05f && C.vmodel < VOUT_MAX_V - 0.1f) {
            float i_ok = led_current_allowed(&C.led, C.vmodel + 0.05f);
            if (i_ok < i_prev)
                i_ok = i_prev;
            if (i_ok < i_app)
                i_app = i_ok;
        }
    }
    C.i_applied = i_app;
    channels_arm(&C.ch, i_app, i_arm);
    codes_for_monotonic(i_app, rate);
}

static void tick_tail(void)
{
    C.phase_ticks++;
    float t = (float)C.phase_ticks * DT;
    float frac = t / C.tail_s;
    if (frac > 1.0f)
        frac = 1.0f;
    C.vcmd = fmaxf(C.tail_v0 - TAIL_DROP_V * frac, VOUT_FLOOR_V);
    float i_min = C.curve.i_min;
    codes_zero();
    C.codes[3] = channel_code(&C.ch, 3, i_min);
    float excess = (C.tail_v0 - C.vcmd) - led_headroom(&C.led, i_min);
    C.i_applied = excess > 0.0f ? i_min * expf(-excess / C.led.nnvt) : i_min;
    C.b_now = 0.0f;
    if (frac >= 1.0f)
        go_off_now();
}

static void tick_raw(void)
{
    if (C.raw_pending) {
        C.raw_pending--;
        float i_now = C.raw_ch >= 0 ? channel_amps(&C.ch, C.raw_ch, C.raw_code) : 0.0f;
        float i_next = C.raw_ch >= 0 ? channel_amps(&C.ch, C.raw_ch, C.raw_next) : 0.0f;
        C.vcmd = vout_target(fmaxf(fmaxf(i_now, i_next), 1e-6f));
        if (i_next <= i_now || C.raw_pending == 0) {
            C.raw_code = C.raw_next;
            C.raw_pending = 0;
        }
    } else {
        float i = C.raw_ch >= 0 ? channel_amps(&C.ch, C.raw_ch, C.raw_code) : 0.0f;
        C.vcmd = vout_target(fmaxf(i, 1e-6f));
    }
    codes_zero();
    if (C.raw_ch >= 0 && C.raw_ch < NCH)
        C.codes[C.raw_ch] = C.raw_code;
    C.i_applied = C.raw_ch >= 0 ? channel_amps(&C.ch, C.raw_ch, C.raw_code) : 0.0f;
}

static void comp_update(void)
{
    int mask = 1;
    if (C.state == CTL_ON || C.state == CTL_RAW) {
        float i = C.i_applied > 1e-9f ? C.i_applied : 1e-9f;
        /* the cathode we expect. While the LED was starving at the last reading (perhaps disconnected),
         * a rise still pending can't be counted on: a lead coming back would trip a false short. That
         * window closes at the next reading (10 ms): a cathode that has jumped high reverts the rise and
         * the comparator is armed again; and the background's clamped-tap check covers it regardless. */
        float expect = C.vmodel - led_vf(&C.led, i);
        if (C.led.starved)
            expect += led_pending_at(&C.led, i);
        mask = expect > CATH_TRIP_MAX_V - 0.4f;
    }
    if (mask)
        C.comp_mask = COMP_MASK_TICKS;
    if (C.comp_mask) {
        C.comp_mask--;
        if (C.comp_irq_on) {
            hw_comp_enable_irq(0);
            C.comp_irq_on = 0;
        }
        return;
    }
    if (!C.comp_irq_on) {
        if (hw_comp_output()) {                     /* already above the trip level when it should not be */
            enter_fault(LFAULT_SHORT);
            return;
        }
        hw_comp_enable_irq(1);
        C.comp_irq_on = 1;
    }
}

static void outputs_write(void)
{
    /* a comparator trip since this tick began has already sent V_out to its floor: keep it there */
    hw_buckdac_set(C.fault_isr ? VDAC_MAX_V : (BUCK_V0 - C.vcmd) / BUCK_K);
    int changed = 0;
    for (int k = 0; k < NCH; k++) {
        if (C.codes[k] != C.written[k] || C.force_write) {
            dac8_write((uint8_t)(DAC8_REG_DAC0 + k), C.codes[k]);
            C.written[k] = C.codes[k];
            changed = 1;
        }
    }
    C.force_write = 0;
    if (changed)
        dac8_load();
    if ((C.ticks & 15u) != 0u)
        return;
    /* every 4 ms, fading or not: read one register back and compare with what it should hold; STATUS must show no
     * reference alarm (the DAC shuts its outputs off while one is present) */
    static const uint8_t regs[8] = { DAC8_REG_DAC0, DAC8_REG_DAC0 + 1, DAC8_REG_DAC0 + 2, DAC8_REG_DAC0 + 3,
                                     DAC8_REG_SYNC, DAC8_REG_GAIN, DAC8_REG_CONFIG, DAC8_REG_STATUS };
    uint8_t r = regs[C.rb_index++ % 8u];
    uint16_t v = dac8_read(r);
    int bad;
    if (r >= DAC8_REG_DAC0)
        bad = v != C.written[r - DAC8_REG_DAC0];
    else if (r == DAC8_REG_STATUS)
        bad = (v & DAC8_STATUS_REFALM) != 0u;
    else
        bad = v != (r == DAC8_REG_SYNC ? DAC8_SYNC_VAL : r == DAC8_REG_GAIN ? DAC8_GAIN_VAL : DAC8_CONFIG_VAL);
    if (bad) {
        C.rb_errors++;
        dac8_write(DAC8_REG_CONFIG, DAC8_CONFIG_VAL);
        dac8_write(DAC8_REG_GAIN, DAC8_GAIN_VAL);
        dac8_write(DAC8_REG_SYNC, DAC8_SYNC_VAL);
        C.force_write = 1;
    }
}

void control_tick(void)
{
    C.ticks++;
    /* commands first, so a clear already queued can't clear a fault that arrives with it */
    while (C.q_tail != C.q_head) {
        cmd_t c = C.q[C.q_tail % CMDQ_LEN];
        __asm volatile("" ::: "memory");
        C.q_tail++;
        handle_cmd(&c);
    }
    if (C.fault_isr) {
        C.fault_isr = 0;
        if (C.state != CTL_FAULT)
            enter_fault(LFAULT_SHORT);
    }
    if (C.fault_req) {
        if (C.state != CTL_FAULT)
            enter_fault(C.fault_req);
        C.fault_req = 0;
    }
    switch (C.state) {
    case CTL_STARTING: tick_starting(); break;
    case CTL_ON: tick_on(); break;
    case CTL_TAIL: tick_tail(); break;
    case CTL_RAW: tick_raw(); break;
    case CTL_OFF:
    case CTL_FAULT:
    default:
        codes_zero();
        C.vcmd = VOUT_FLOOR_V;
        C.i_applied = 0.0f;
        C.b_now = 0.0f;
        if (C.clamp_delay)
            C.clamp_delay--;
        else
            clamps(1);
        break;
    }
    C.vmodel += (C.vcmd - C.vmodel) * VMODEL_K;
    comp_update();
    outputs_write();
}

void control_fault_isr(void)
{
    C.fault_isr = 1;
    hw_buckdac_set(VDAC_MAX_V);                     /* V_out to its floor straight away */
}

/* ================================================================== commands (main loop) */

/* Only the main loop posts. When the queue is full the newest entry is replaced: the tick takes
 * commands every 250 us, so that only happens if something floods it, and the last word wins. */
static void post(uint8_t kind, int ch, uint16_t level, uint16_t code, float fade_s)
{
    hw_tick_lock(1);
    uint32_t h = C.q_head;
    if (h - C.q_tail >= CMDQ_LEN)
        h--;                                         /* full: overwrite the newest */
    cmd_t *c = &C.q[h % CMDQ_LEN];
    c->kind = kind;
    c->ch = (int8_t)ch;
    c->level = level;
    c->code = code;
    c->fade_s = fade_s;
    __asm volatile("" ::: "memory");
    C.q_head = h + 1u;
    hw_tick_lock(0);
}

static void seq_cancel(void) { C.seq.active = 0; }

static void level_raw(uint16_t level, uint32_t fade_ms)
{
    post(CMD_LEVEL, 0, level, 0, (float)fade_ms / 1000.0f);
}

void control_level(uint16_t level, uint32_t fade_ms)
{
    seq_cancel();
    level_raw(level, fade_ms);
}

void control_raw(int ch, uint16_t code)
{
    seq_cancel();
    post(CMD_RAW, ch, 0, code, 0.0f);
}

void control_raw_exit(void) { post(CMD_RAW_EXIT, 0, 0, 0, 0.0f); }

void control_force_fault(uint8_t fault)
{
    request_fault(fault);
}

void control_clear_fault(void)
{
    C.retries = 0;
    post(CMD_CLEAR, 0, 0, 0, 0.0f);
}

int control_vf_reset(void)
{
    hw_tick_lock(1);
    int ok = C.state == CTL_OFF || C.state == CTL_FAULT;
    if (ok)
        led_reset_corr(&C.led);
    hw_tick_lock(0);
    if (!ok)
        return -1;
    C.save_pending = 1;
    return 0;
}

static void seq_begin(int blinks, uint16_t l_final, uint32_t final_ms)
{
    uint16_t l = C.state == CTL_STARTING ? C.level_target : control_level_now();
    C.seq.from_off = (C.state == CTL_OFF);
    if (C.seq.from_off)
        l = curve_level_from_b(0.35f);
    float b = curve_b_from_level(l);
    float ratio = logf(C.curve.i_max / C.curve.i_min);
    float db = logf(8.0f) / ratio;                     /* one eighth of the current */
    C.seq.l_orig = l;
    C.seq.l_dim = C.seq.from_off ? 0 : curve_level_from_b(b - db > 0.0f ? b - db : 0.0f);
    C.seq.l_final = l_final;
    C.seq.final_ms = final_ms;
    C.seq.blinks = blinks;
    C.seq.step = 0;
    C.seq.t_next = hw_millis();
    C.seq.active = 1;
}

void control_identify(int blinks)
{
    if (C.state == CTL_FAULT)
        return;
    uint16_t back = C.state == CTL_OFF ? 0 : C.state == CTL_STARTING ? C.level_target : control_level_now();
    seq_begin(blinks < 1 ? 1 : blinks, back, 300);
}

void control_link_lost(void)
{
    uint16_t fb = curve_level_from_b(C.p->fallback_b);
    if (C.state == CTL_FAULT) {
        hw_tick_lock(1);
        if (C.fault_level > fb)
            C.fault_level = fb;                        /* a retry comes back no brighter than the fallback */
        hw_tick_lock(0);
        return;
    }
    if (C.state != CTL_ON && C.state != CTL_STARTING)
        return;                                        /* a dark fixture stays dark */
    uint16_t now = C.level_target;
    seq_begin(2, now < fb ? now : fb, 2000);
}

static void seq_run(uint32_t now)
{
    if (!C.seq.active || (int32_t)(now - C.seq.t_next) < 0)
        return;
    int step = C.seq.step++;
    if (step < 2 * C.seq.blinks) {
        if (C.seq.from_off)
            level_raw((step & 1) ? 0 : C.seq.l_orig, 0);
        else
            level_raw((step & 1) ? C.seq.l_orig : C.seq.l_dim, 0);
        C.seq.t_next = now + 200u;
    } else {
        level_raw(C.seq.l_final, C.seq.final_ms);
        C.seq.active = 0;
    }
}

/* ================================================================== background */

/* -99 for an NTC reading open or shorted: monitors() turns that into a fault */
static float ntc_c(float v, float vdda)
{
    if (v <= 0.01f || v >= vdda - 0.01f)
        return -99.0f;
    float r = NTC_RPULL * v / (vdda - v);
    float inv = 1.0f / 298.15f + logf(r / NTC_R25) / NTC_B;
    return 1.0f / inv - 273.15f;
}

static void request_fault(uint8_t f)
{
    if (C.state != CTL_FAULT && !C.fault_req)
        C.fault_req = f;
}

static void headroom_learn(void)
{
    if (!(C.state == CTL_ON || C.state == CTL_RAW))
        return;
    float i = C.i_applied;
    /* a masked comparator means V_out is leading a change and the cathode reading is misleading,
     * unless the mask is there only because of a pending rise: then the reading is what we need */
    if (C.comp_mask && led_pending_at(&C.led, i) < 0.05f)
        return;
    /* the channel carrying the current at its rail: short of headroom whatever the tap says */
    int m = 0;
    if (C.state == CTL_RAW)
        m = C.raw_ch >= 0 && C.raw_ch < NCH ? C.raw_ch : 0;
    else {
        float sh[NCH];
        channels_split(&C.ch, i, sh);
        for (int k = 1; k < NCH; k++)
            if (sh[k] > sh[m])
                m = k;
    }
    int at_rail = C.an.gmon[m] > 4.3f;
    float rate = fade_rate(&C.fade);
    hw_tick_lock(1);                                   /* the tick reads the table: no half-written bins */
    led_learn_step(&C.led, i, C.an.v_cath, at_rail, rate);
    hw_tick_lock(0);
}

/* the tick asks, the background changes the model: it is the only writer */
static void led_requests(void)
{
    if (!C.led_revert_req && !C.led_shift_req)
        return;
    hw_tick_lock(1);
    /* a shift first: if a fault or turn-off came after it, the revert that follows takes back what it
     * raised (a fall it found is a measurement, and stays) */
    if (C.led_shift_req) {
        led_shift_at(&C.led, C.led_shift_i, C.led_shift_dv);
        C.led_shift_req = 0;
    }
    if (C.led_revert_req) {
        C.led_revert_req = 0;
        led_revert(&C.led);
    }
    hw_tick_lock(0);
}

static void monitors(uint32_t now)
{
    /* temperatures and derating */
    float f = 1.0f;
    int ot = 0, bad = 0;
    for (int n = 0; n < 4; n++) {
        C.temp[n] = ntc_c(C.an.ntc_v[n], C.an.vdda);
        C.temp_ok[n] = C.temp[n] > -90.0f;
        bad |= !C.temp_ok[n];
        if (C.temp[n] > NTC_DERATE_C[n]) {
            float x = 1.0f - 0.75f * (C.temp[n] - NTC_DERATE_C[n]) / (NTC_TRIP_C[n] - NTC_DERATE_C[n]);
            if (x < f)
                f = x;
        }
        if (C.temp[n] >= NTC_TRIP_C[n])
            ot = 1;
    }
    C.derate = clampf(f, 0.25f, 1.0f);
    /* an NTC open or shorted can't see the heat it is there for: treat it as too hot */
    C.ntc_bad_ms = bad ? C.ntc_bad_ms + 1u : 0u;
    if (ot || C.ntc_bad_ms > NTC_BAD_MS)
        request_fault(LFAULT_OVERTEMP);
    /* input undervoltage, 20 ms persistence */
    if (C.an.v_48 < V48_UV_V) {
        if (++C.uv_ms > 20u)
            request_fault(LFAULT_UNDERVOLT);
    } else
        C.uv_ms = 0;
    /* buck power-good */
    if (!hw_buck_pg()) {
        if (++C.pg_ms > 20u)
            request_fault(LFAULT_BUCK);
    } else
        C.pg_ms = 0;
    /* open LED: the cathode starving although V_out is at its ceiling or the learned correction is near
     * its limit (no real LED needs that much more than the model) */
    if (C.state == CTL_ON && led_open_suspected(&C.led, C.i_applied, C.an.v_cath, C.vcmd)) {
        if (++C.open_ms > 200u)
            request_fault(LFAULT_OPEN);
    } else
        C.open_ms = 0;
    /* shorted LED with the tap in range: V_out - V_cath far below any real V_f */
    if (C.state == CTL_ON && C.i_applied > 100e-6f && !C.comp_mask && C.an.v_cath < 3.0f &&
        (C.an.v_out - C.an.v_cath) < SHORT_VF_MIN_V) {
        if (++C.short_ms > 20u)
            request_fault(LFAULT_SHORT);
    } else
        C.short_ms = 0;
    /* backstop for a dead short, whose cathode clamps the tap: the comparator catches it in microseconds
     * unless masked, and no mask lasts this long in normal running */
    if (C.state == CTL_ON && C.i_applied > 1e-6f && C.an.v_cath >= CATH_TRIP_MAX_V) {
        if (++C.high_ms > HIGH_TAP_MS)
            request_fault(LFAULT_SHORT);
    } else
        C.high_ms = 0;
    /* DAC80504 read-back mismatches: more than 3 in a second is a fault */
    if (now - C.rb_window_ms >= 1000u) {
        C.rb_window_ms = now;
        C.rb_window_errs = 0;
    }
    uint32_t e = C.rb_errors;
    if (e != C.rb_seen) {
        C.rb_window_errs += e - C.rb_seen;
        C.rb_seen = e;
        if (C.rb_window_errs > 3u)
            request_fault(LFAULT_DAC);
    }
}

static void fault_policy(uint32_t now)
{
    if (C.state != CTL_FAULT) {
        if (C.retries && now - C.t_last_fault_ms > RETRY_RESET_MS)
            C.retries = 0;
        C.t_fault_ms = now;
        return;
    }
    C.t_last_fault_ms = now;
    uint32_t in_fault = now - C.t_fault_ms;
    int clear = 0;
    switch (C.fault) {
    case LFAULT_UNDERVOLT:
        clear = C.an.v_48 > V48_ON_V && in_fault > 500u;
        break;
    case LFAULT_OVERTEMP: {
        clear = 1;
        for (int n = 0; n < 4; n++)
            if (!C.temp_ok[n] || C.temp[n] > NTC_DERATE_C[n] - 10.0f)
                clear = 0;
        break;
    }
    case LFAULT_BUCK:
        clear = hw_buck_pg() && in_fault > 1000u && C.retries < 3u;
        break;
    case LFAULT_DAC:
        if (in_fault > 1000u && C.retries < 3u) {
            C.t_fault_ms = now;                        /* a DAC still dead is asked again in a second */
            clear = dac8_init() == 0;
        }
        break;
    default:                                           /* SHORT, OPEN: three tries, 5 s apart, then latch */
        clear = in_fault > 5000u && C.retries < 3u;
        break;
    }
    if (clear) {
        /* undervoltage and over-temperature end by themselves, as often as they like; only the
         * faults that can latch count against the three retries */
        if (C.fault != LFAULT_UNDERVOLT && C.fault != LFAULT_OVERTEMP)
            C.retries++;
        post(CMD_RETRY, 0, 0, 0, 1.0f);
        C.t_fault_ms = now;
    }
}

/* the confirmed table goes to flash by itself: light off, at most once an hour, and only when it has
 * moved from what flash holds */
static void autosave(uint32_t now)
{
    if (C.save_pending || C.state != CTL_OFF || now - C.t_autosave_ms < AUTOSAVE_MS)
        return;
    for (int b = 0; b < LED_NBINS; b++)
        if (fabsf(C.led.good[b] - C.p->vf_corr[b]) > AUTOSAVE_DV) {
            C.save_pending = 1;
            C.t_autosave_ms = now;
            return;
        }
}

static void deferred_save(void)
{
    if (!C.save_pending)
        return;
    int quiet = C.state == CTL_OFF || C.state == CTL_FAULT ||
                ((C.state == CTL_ON || C.state == CTL_RAW) && C.i_applied < SAVE_MAX_A && !C.fade.active);
    if (!quiet)
        return;
    memcpy(C.p->cal, C.ch.cal, sizeof(C.p->cal));
    memcpy(C.p->vf_corr, C.led.good, sizeof(C.p->vf_corr));   /* only what the LED has confirmed */
    params_seal(C.p);
    hw_iwdg_kick();
    hw_flash_store(C.p, sizeof(*C.p));
    C.save_pending = 0;
}

void control_background(void)
{
    uint32_t now = hw_millis();
    if (now == C.last_ms)
        return;
    C.last_ms = now;
    hw_adc_read(&C.an);
    monitors(now);
    fault_policy(now);
    led_requests();
    if (now - C.last_learn_ms >= 10u) {
        C.last_learn_ms = now;
        headroom_learn();
    }
    seq_run(now);
    autosave(now);
    deferred_save();
}

/* ================================================================== init and accessors */

void control_apply_params(void)
{
    params_t *p = C.p;
    /* build the new curve and calibration aside, then swap them in with the tick held off */
    curve_t cv;
    curve_defaults(&cv);
    cv.i_min = clampf(p->i_tail_end, 0.5e-6f, 100e-6f);
    cv.i_max = clampf(p->i_max, 0.1f, I_MAX_A);
    cv.lux_i[0] = p->lux_i[0];
    cv.lux_i[1] = p->lux_i[1];
    cv.lux_v[0] = p->lux_v[0];
    cv.lux_v[1] = p->lux_v[1];
    cv.lux_ref = p->lux_ref;
    float h_hi = clampf(p->h_hi, 0.5f, 2.0f);
    float h_lo = clampf(p->h_lo, 0.5f, 2.0f);         /* 0.5 V: the settled window (0.3 V) stays clear of starving */
    if (h_lo > h_hi)
        h_lo = h_hi;
    hw_tick_lock(1);
    C.curve = cv;
    uint8_t armed[NCH];
    memcpy(armed, C.ch.armed, sizeof(armed));
    memcpy(C.ch.cal, p->cal, sizeof(C.ch.cal));
    channels_update_ka(&C.ch);
    memcpy(C.ch.armed, armed, sizeof(armed));
    C.led.h_hi = h_hi;
    C.led.h_lo = h_lo;
    hw_tick_lock(0);
}

void control_init(params_t *p)
{
    memset(&C, 0, sizeof(C));
    C.p = p;
    led_defaults(&C.led);
    led_load(&C.led, p->vf_corr);
    channels_nominal(&C.ch);
    control_apply_params();
    fade_init(&C.fade, 0.0f);
    C.derate = 1.0f;
    C.state = CTL_OFF;
    C.vcmd = C.vmodel = VOUT_FLOOR_V;
    C.clamps_on = 1;
    C.force_write = 1;
    C.last_ms = hw_millis();
    C.rb_window_ms = C.last_ms;
    C.t_autosave_ms = C.last_ms - AUTOSAVE_MS;        /* the first one may come at once */
    hw_adc_read(&C.an);
}

ctl_state_t control_state(void) { return C.state; }
uint8_t control_fault(void) { return C.fault; }
uint16_t control_level_target(void) { return C.level_target; }
uint16_t control_level_now(void)
{
    if (C.state == CTL_ON || C.state == CTL_TAIL)
        return C.state == CTL_TAIL ? 1u : curve_level_from_b(C.b_now);
    return 0;
}
float control_current(void) { return C.i_applied; }
void control_codes(uint16_t out[NCH]) { memcpy(out, C.written, sizeof(C.written)); }
const analog_t *control_analog(void) { return &C.an; }
float control_temp(int i) { return C.temp[i & 3]; }
channels_t *control_channels(void) { return &C.ch; }
ledmodel_t *control_led(void) { return &C.led; }
curve_t *control_curve(void) { return &C.curve; }
int control_save_pending(void) { return C.save_pending; }
void control_request_save(void) { C.save_pending = 1; }
uint32_t control_dac_errors(void) { return C.rb_errors; }

void control_status(msg_status_t *s)
{
    memset(s, 0, sizeof(*s));
    s->level_target = C.level_target;
    s->level_now = control_level_now();
    s->state = (uint8_t)(C.state == CTL_RAW ? LSTATE_ON : C.state == CTL_BOOT ? LSTATE_BOOT :
                         C.state == CTL_OFF ? LSTATE_OFF : C.state == CTL_STARTING ? LSTATE_STARTING :
                         C.state == CTL_ON ? LSTATE_ON : C.state == CTL_TAIL ? LSTATE_TAIL : LSTATE_FAULT);
    s->fault = C.fault;
    uint16_t fl = 0;
    if (C.fade.active)
        fl |= LFLAG_FADING;
    if (C.derate < 0.999f)
        fl |= LFLAG_DERATING;
    if (curve_lux_enabled(&C.curve))
        fl |= LFLAG_LUX_MATCH;
    if (C.p->calibrated)
        fl |= LFLAG_CALIBRATED;
    if (C.seq.active)
        fl |= LFLAG_SEQUENCE;
    for (int k = 0; k < NCH; k++)
        if (C.ch.armed[k])
            fl |= (uint16_t)(1u << (LFLAG_ARMED_SHIFT + k));
    s->flags = fl;
    s->i_led = C.i_applied;
    s->v_out = C.an.v_out;
    s->v_led = (C.an.v_cath < 3.0f && C.i_applied > 0.0f) ? C.an.v_out - C.an.v_cath : 0.0f;
    s->v_in = C.an.v_48;
    for (int n = 0; n < 4; n++)
        s->temp_c10[n] = (int16_t)lroundf(C.temp[n] * 10.0f);
    s->fw_version = FW_VERSION;
    s->uptime_s = hw_millis() / 1000u;
}
