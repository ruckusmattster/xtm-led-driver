#include "ledmodel.h"
#include "config.h"
#include <math.h>

#define LN_I_LO (-13.815511f)   /* ln(1e-6) */
#define LN_I_HI (0.405465f)     /* ln(1.5) */

static float clampf(float x, float lo, float hi) { return x < lo ? lo : (x > hi ? hi : x); }

void led_defaults(ledmodel_t *m)
{
    m->vf0 = VF0_DEFAULT_V;
    m->nnvt = VF_NNVT_V;
    m->rs = VF_RS_OHM;
    m->h_hi = HEADROOM_HI_V;
    m->h_lo = HEADROOM_LO_V;
    led_reset_corr(m);
}

void led_reset_corr(ledmodel_t *m)
{
    for (int b = 0; b < LED_NBINS; b++) {
        m->corr[b] = 0.0f;
        m->good[b] = 0.0f;
        m->rise_x[b] = -100.0f;
    }
    m->starved = 0;
}

void led_load(ledmodel_t *m, const float table[LED_NBINS])
{
    led_reset_corr(m);
    for (int b = 0; b < LED_NBINS; b++) {
        float v = table[b];
        if (!(v == v))                                  /* NaN */
            v = 0.0f;
        m->good[b] = m->corr[b] = clampf(v, -LED_CORR_LIMIT, LED_CORR_LIMIT);
    }
}

float led_headroom(const ledmodel_t *m, float i)
{
    if (i <= 0.05f)
        return m->h_lo;
    if (i >= 0.10f)
        return m->h_hi;
    return m->h_lo + (m->h_hi - m->h_lo) * (i - 0.05f) / 0.05f;
}

/* bin coordinate of current i: 0 at 1 uA, LED_NBINS - 1 at 1.5 A */
static float bin_x(float i)
{
    if (i < 1e-9f)
        i = 1e-9f;
    return clampf((logf(i) - LN_I_LO) / ((LN_I_HI - LN_I_LO) / (float)(LED_NBINS - 1)), 0.0f, (float)(LED_NBINS - 1));
}

static void bin_of(float x, int *b0, float *w)
{
    if (x >= (float)(LED_NBINS - 1)) {
        *b0 = LED_NBINS - 2;
        *w = 1.0f;
    } else {
        *b0 = (int)x;
        *w = x - (float)*b0;
    }
}

float led_corr_at(const ledmodel_t *m, float i)
{
    int b;
    float w;
    bin_of(bin_x(i), &b, &w);
    return m->corr[b] * (1.0f - w) + m->corr[b + 1] * w;
}

float led_pending_at(const ledmodel_t *m, float i)
{
    int b;
    float w;
    bin_of(bin_x(i), &b, &w);
    float d = (m->corr[b] - m->good[b]) * (1.0f - w) + (m->corr[b + 1] - m->good[b + 1]) * w;
    return d > 0.0f ? d : 0.0f;
}

float led_vf(const ledmodel_t *m, float i)
{
    if (i < 1e-9f)
        i = 1e-9f;
    return m->vf0 + m->nnvt * logf(i / VF_REF_I_A) + m->rs * (i - VF_REF_I_A) + led_corr_at(m, i);
}

float led_vout_target(const ledmodel_t *m, float i)
{
    return led_vf(m, i) + led_headroom(m, i);
}

float led_current_allowed(const ledmodel_t *m, float vout)
{
    float lo = logf(1e-8f), hi = logf(I_ABS_MAX_A);
    if (led_vout_target(m, expf(hi)) <= vout)
        return I_ABS_MAX_A;
    if (led_vout_target(m, expf(lo)) > vout)
        return 0.0f;
    for (int n = 0; n < 24; n++) {
        float mid = 0.5f * (lo + hi);
        if (led_vout_target(m, expf(mid)) <= vout)
            lo = mid;
        else
            hi = mid;
    }
    return expf(lo);
}

/* add dv at bin coordinate x; a fall below the confirmed value is confirmed with it */
static void nudge(ledmodel_t *m, float x, float dv)
{
    int b;
    float w;
    bin_of(x, &b, &w);
    for (int k = b; k <= b + 1; k++) {
        float wk = k == b ? 1.0f - w : w;
        if (wk <= 0.0f)
            continue;
        m->corr[k] = clampf(m->corr[k] + dv * wk, -LED_CORR_LIMIT, LED_CORR_LIMIT);
        if (m->corr[k] < m->good[k])
            m->good[k] = m->corr[k];
        if (dv > 0.0f)
            m->rise_x[k] = x;
    }
}

void led_learn(ledmodel_t *m, float i, float dv)
{
    nudge(m, bin_x(i), dv);
}

void led_shift_at(ledmodel_t *m, float i, float dv)
{
    float x = bin_x(i);
    int b;
    float w;
    bin_of(x, &b, &w);
    /* both bins around i move by dv, so the correction at i moves by exactly dv */
    for (int k = b; k <= b + 1; k++) {
        m->corr[k] = clampf(m->corr[k] + dv, -LED_CORR_LIMIT, LED_CORR_LIMIT);
        if (m->corr[k] < m->good[k])
            m->good[k] = m->corr[k];
        if (dv > 0.0f)
            m->rise_x[k] = x;
    }
    /* A module's forward voltage is mostly offset from the model by the same amount at every
     * current, so the rest of the table moves to at least (or at most) what was found here: in use
     * only, to be confirmed bin by bin as the light visits them. */
    float c = led_corr_at(m, i);
    for (int k = 0; k < LED_NBINS; k++) {
        if (k == b || k == b + 1)
            continue;
        if (dv > 0.0f && m->corr[k] < c)
            m->corr[k] = c;
        if (dv < 0.0f && m->corr[k] > c)
            m->corr[k] = c;
    }
}

/* a settled reading at x: the table in use is right here, so it becomes the confirmed one in the
 * bin that dominates x, and in a bin whose pending rise was learned right here */
static void confirm(ledmodel_t *m, float x)
{
    int b;
    float w;
    bin_of(x, &b, &w);
    for (int k = b; k <= b + 1; k++) {
        float wk = k == b ? 1.0f - w : w;
        if (wk >= 0.5f || fabsf(m->rise_x[k] - x) <= LEARN_CONFIRM_BINS) {
            m->good[k] = m->corr[k];
            m->rise_x[k] = -100.0f;
        }
    }
}

led_read_t led_learn_step(ledmodel_t *m, float i, float v_cath, int at_rail, float rate)
{
    if (i < LEARN_I_MIN)
        return LED_READ_SKIP;
    rate = fabsf(rate);
    float x = bin_x(i);
    float h = led_headroom(m, i);
    if (m->starved && !at_rail && v_cath > h + LEARN_JUMP_V) {
        /* starving a moment ago and now well above target: the LED is back (it was disconnected,
         * or never conducted at the pending value). Nothing raised since is evidence. */
        led_revert(m);
        return LED_READ_JUMP;
    }
    if (rate > LEARN_RATE_MAX) {
        /* fast fades only take clear evidence that the table is high */
        if (at_rail || v_cath < h + LEARN_FAST_HIGH_V || v_cath >= LEARN_VC_HIGH_V)
            return LED_READ_SKIP;
        m->starved = 0;
        nudge(m, x, -LEARN_GAIN * (v_cath - h));
        return LED_READ_HIGH;
    }
    if (v_cath >= LEARN_VC_HIGH_V) {
        m->starved = 0;
        nudge(m, x, -LEARN_STEP_V);
        return LED_READ_HIGH;
    }
    if (at_rail || v_cath < LEARN_VC_LOW_V) {
        m->starved = 1;
        nudge(m, x, LEARN_STEP_V);
        return LED_READ_STARVING;
    }
    m->starved = 0;
    float dv = -LEARN_GAIN * (v_cath - h);
    if (rate > LEARN_RATE_SLOW && v_cath < h + LEARN_FAST_HIGH_V)
        dv *= 0.5f;
    nudge(m, x, dv);
    if (fabsf(v_cath - h) <= LEARN_SETTLED_V)
        confirm(m, x);
    return LED_READ_OK;
}

int led_open_suspected(const ledmodel_t *m, float i, float v_cath, float vcmd)
{
    if (i <= 50e-6f || v_cath >= OPEN_VCATH_V)
        return 0;
    return vcmd >= VOUT_MAX_V - 0.05f || led_corr_at(m, i) >= LED_OPEN_CORR_V;
}

void led_revert(ledmodel_t *m)
{
    for (int b = 0; b < LED_NBINS; b++) {
        m->corr[b] = m->good[b];
        m->rise_x[b] = -100.0f;
    }
    m->starved = 0;
}

float led_corr_mean(const ledmodel_t *m)
{
    float s = 0.0f;
    for (int b = 0; b < LED_NBINS; b++)
        s += m->corr[b];
    return s / (float)LED_NBINS;
}
