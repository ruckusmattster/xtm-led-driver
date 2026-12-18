/*
 * Host tests for src/app/link.c against a stubbed board: link-loss detection, HOLD, and the STATUS
 * flags, run at several uptimes, including past the 24.9 days where a 32-bit millisecond clock's
 * signed difference wraps.
 *
 *   make -C tests test_link && tests/test_link
 */
#include <stdio.h>
#include <string.h>
#include "frame.h"
#include "link.h"
#include "link_protocol.h"
#include "params.h"
#include "control.h"
#include "settings.h"

static int fails, checks;
#define CHECK(cond, ...) do { checks++; if (!(cond)) { fails++; printf("FAIL %s:%d: ", __FILE__, __LINE__); printf(__VA_ARGS__); printf("\n"); } } while (0)

/* ------------------------------------------------------------------ stubs */
static uint32_t now_ms;
static uint8_t rxbuf[512];
static size_t rx_head, rx_tail;
static int lost_calls, level_calls, clear_calls;
static uint16_t last_status_flags;
static frame_rx_t tx_rx;
static params_t prm;

uint32_t hw_millis(void) { return now_ms; }
int hw_link_getc(void) { return rx_tail < rx_head ? rxbuf[rx_tail++] : -1; }
size_t hw_link_write(const uint8_t *p, size_t n)
{
    uint8_t f[LINK_MAX_FRAME];
    for (size_t i = 0; i < n; i++) {
        size_t m = frame_rx_byte(&tx_rx, p[i], f, sizeof(f));
        if (m >= 2 && f[0] == MSG_STATUS) {
            msg_status_t s;
            memcpy(&s, f + 2, sizeof(s));
            last_status_flags = s.flags;
        }
    }
    return n;
}
void control_status(msg_status_t *s) { memset(s, 0, sizeof(*s)); }
void control_level(uint16_t level, uint32_t fade_ms) { (void)level; (void)fade_ms; level_calls++; }
void control_clear_fault(void) { clear_calls++; }
void control_apply_params(void) {}
void control_request_save(void) {}
void control_identify(int blinks) { (void)blinks; }
void control_link_lost(void) { lost_calls++; }
int settings_set(params_t *p, uint8_t id, float v) { (void)p; (void)id; (void)v; return 0; }
int settings_get(const params_t *p, uint8_t id, float *v) { (void)p; (void)id; *v = 0.0f; return 0; }
params_t *app_params(void) { return &prm; }

static uint8_t seq;
static void send_from_b(uint8_t type, const void *pl, size_t len)
{
    uint8_t out[LINK_MAX_ENCODED + 4];
    size_t n = frame_build(type, seq++, pl, len, out, sizeof(out));
    if (rx_head + n > sizeof(rxbuf))
        rx_head = rx_tail = 0;
    memcpy(rxbuf + rx_head, out, n);
    rx_head += n;
}

static void run(uint32_t ms)
{
    while (ms--) {
        now_ms++;
        link_poll();
    }
}

static void ping_for(uint32_t ms)
{
    for (uint32_t t = 0; t < ms; t += 200) {
        send_from_b(MSG_PING, NULL, 0);
        run(200);
    }
}

/* ------------------------------------------------------------------ */
static void scenario(uint32_t start_ms)
{
    now_ms = start_ms;
    rx_head = rx_tail = 0;
    lost_calls = 0;
    memset(&tx_rx, 0, sizeof(tx_rx));
    link_init();
    run(5000);
    CHECK(lost_calls == 0 && !link_is_lost(), "@%u: silence before Board B ever spoke is not a loss", start_ms);
    ping_for(2000);
    CHECK(!link_is_lost(), "@%u: pings keep the link", start_ms);
    CHECK(!(last_status_flags & LFLAG_HOLD), "@%u: no hold flag before any HOLD (flags %04x)", start_ms, last_status_flags);
    run(1200);                                         /* 200 ms since the last ping already */
    CHECK(lost_calls == 0, "@%u: 1.4 s of silence is fine", start_ms);
    run(200);
    CHECK(lost_calls == 1 && link_is_lost(), "@%u: 1.6 s of silence is a loss", start_ms);
    run(5000);
    CHECK(last_status_flags & LFLAG_LINK_LOST, "@%u: status says lost", start_ms);
    CHECK(lost_calls == 1, "@%u: reported once", start_ms);
    ping_for(400);
    CHECK(!link_is_lost(), "@%u: back", start_ms);
    /* a planned restart: HOLD 10 s */
    msg_hold_t h = { 10 };
    send_from_b(MSG_HOLD, &h, sizeof(h));
    run(9010);
    CHECK(lost_calls == 1, "@%u: silence during a hold is not a loss", start_ms);
    send_from_b(MSG_PING, NULL, 0);
    run(10);
    CHECK(last_status_flags & LFLAG_HOLD, "@%u: status shows the hold", start_ms);
    run(1100);
    send_from_b(MSG_PING, NULL, 0);
    run(10);
    CHECK(!(last_status_flags & LFLAG_HOLD), "@%u: hold over", start_ms);
    run(1400);
    CHECK(lost_calls == 1, "@%u: not yet", start_ms);
    run(200);
    CHECK(lost_calls == 2, "@%u: after the hold, silence is a loss again", start_ms);
    ping_for(400);
    /* a hold that ended long ago must not come back: 25 days later the link still guards */
    prm.link_timeout_s = 300.0f;                       /* pings 200 s apart for this part */
    for (uint32_t d = 0; d < 26; d++) {
        for (int n = 0; n < 432; n++) {                /* a day in 200 s pings, without running every ms */
            now_ms += 199800u;
            send_from_b(MSG_PING, NULL, 0);
            run(200);
        }
    }
    CHECK(!link_is_lost(), "@%u: 26 days of pings", start_ms);
    prm.link_timeout_s = 1.5f;
    send_from_b(MSG_PING, NULL, 0);
    run(10);
    CHECK(!(last_status_flags & LFLAG_HOLD), "@%u + 26 days: no stale hold flag", start_ms);
    int before = lost_calls;
    run(1600);
    CHECK(lost_calls == before + 1, "@%u + 26 days: silence is still a loss", start_ms);
    ping_for(400);
    /* HOLD 0 holds nothing */
    msg_hold_t z = { 0 };
    send_from_b(MSG_HOLD, &z, sizeof(z));
    before = lost_calls;
    run(1600);
    CHECK(lost_calls == before + 1, "@%u: HOLD 0 doesn't hold", start_ms);
}

int main(void)
{
    params_defaults(&prm);
    const uint32_t starts[] = { 0u, 1000000u, 0x7FFF0000u, 0x80001000u, 0xFFFF0000u };
    for (unsigned n = 0; n < sizeof(starts) / sizeof(starts[0]); n++) {
        prm.link_timeout_s = 1.5f;
        scenario(starts[n]);
    }
    printf("%d checks, %d failures\n", checks, fails);
    return fails ? 1 : 0;
}
