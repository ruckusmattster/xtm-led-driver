/*
 * LED forward-voltage model and the V_out it needs.
 *
 * V_f(I) = vf0 + nnvt * ln(I / 1.4 A) + rs * (I - 1.4 A) + corr(ln I)
 * V_out target = V_f(I) + headroom(I).
 *
 * corr is a 12-bin table learned in operation from the cathode (headroom) reading, so the
 * feed-forward V_out becomes right for this module, at each current, over time. Two copies:
 *
 *   corr   the table in use.
 *   good   the confirmed table: what flash holds. A bin is confirmed when the cathode settles
 *          at its headroom target there, which can only happen with a real LED conducting.
 *
 * Lowering a correction is always safe (the cathode read high, so the LED conducts below the
 * model) and goes into both. Raising one (the cathode starving) stays pending in corr until a
 * settled reading confirms it: a disconnected LED starves for ever, so whatever it raises is
 * never confirmed, and led_revert() throws it away.
 */
#ifndef LEDMODEL_H
#define LEDMODEL_H

#define LED_NBINS 12

#define LED_CORR_LIMIT     10.0f   /* volts either way */
#define LED_OPEN_CORR_V     9.0f   /* a correction this high with the cathode still starving: open LED */

/* led_learn_step() */
#define LEARN_RATE_MAX     1.0f    /* curve per second (a 1 s full-range fade); faster ones only learn downwards */
#define LEARN_RATE_SLOW    0.05f   /* above this, half gain near the target */
#define LEARN_I_MIN        1e-7f
#define LEARN_VC_HIGH_V    3.0f    /* cathode tap clamped: far too much headroom */
#define LEARN_VC_LOW_V     0.08f   /* starving */
#define LEARN_STEP_V       0.2f    /* fixed step when clamped or starving */
#define LEARN_GAIN         0.1f    /* of the headroom error, otherwise */
#define LEARN_JUMP_V       1.0f    /* above headroom by this, right after starving: the LED came back */
#define LEARN_CONFIRM_BINS 0.25f   /* a pending rise is confirmed by a settled reading this close to it */
#define LEARN_SETTLED_V    0.3f    /* settled: cathode within this of its headroom target */
#define LEARN_FAST_HIGH_V  1.0f    /* fast fades learn only with the cathode this far above target */

typedef enum { LED_READ_SKIP, LED_READ_OK, LED_READ_STARVING, LED_READ_HIGH, LED_READ_JUMP } led_read_t;

typedef struct {
    float vf0, nnvt, rs;
    float h_hi, h_lo;             /* headroom at >= 100 mA and <= 50 mA */
    float corr[LED_NBINS];        /* learned correction in use, volts */
    float good[LED_NBINS];        /* confirmed correction: what is saved */
    float rise_x[LED_NBINS];      /* bin coordinate of the last pending rise in each bin */
    int starved;                  /* the last reading starved */
} ledmodel_t;

void led_defaults(ledmodel_t *m);
/* take a stored table (flash); out-of-range or NaN entries become 0 */
void led_load(ledmodel_t *m, const float table[LED_NBINS]);
float led_headroom(const ledmodel_t *m, float i);
float led_corr_at(const ledmodel_t *m, float i);
/* how far the table in use is above the confirmed one at current i: rises not yet confirmed */
float led_pending_at(const ledmodel_t *m, float i);
float led_vf(const ledmodel_t *m, float i);
float led_vout_target(const ledmodel_t *m, float i);
/* largest current whose V_out target is <= vout (bisection in log I); 0 if none */
float led_current_allowed(const ledmodel_t *m, float vout);
/* nudge the correction at current i by dv (spread over the two nearest bins); no confirmation */
void led_learn(ledmodel_t *m, float i, float dv);
/* the start-up probe found the LED dv away from the table at current i: move the table there by dv
 * (a fall is confirmed at once), and the rest of the table in use at least as far */
void led_shift_at(ledmodel_t *m, float i, float dv);
/* one headroom reading: current i, cathode v_cath, the sink at its rail or not, fade rate (curve/s) */
led_read_t led_learn_step(ledmodel_t *m, float i, float v_cath, int at_rail, float rate);
/* the cathode starving although V_out is at its ceiling or the correction near its limit */
int led_open_suspected(const ledmodel_t *m, float i, float v_cath, float vcmd);
void led_revert(ledmodel_t *m);       /* back to the confirmed table */
void led_reset_corr(ledmodel_t *m);   /* forget everything learned */
float led_corr_mean(const ledmodel_t *m);

#endif
