/* SPDX-License-Identifier: GPL-3.0-only
 * Unit tests for erp.c: ERP_IN edges, ERP_LED readers and the SPSC event ring. */
#include <pthread.h>
#include <sched.h>
#include <stdatomic.h>
#include <stdio.h>
#include <string.h>

#include "erp.h"
#include "loopsm.h"

static int fails;
#define CHECK(c)                                                                  \
    do {                                                                          \
        if (!(c)) {                                                               \
            fprintf(stderr, "%s:%d: CHECK(%s) failed\n", __FILE__, __LINE__, #c); \
            fails++;                                                              \
        }                                                                         \
    } while (0)

#define FLEN 120

static void test_erp_edges(void)
{
    erp_side a, b;
    memset(&a, 0, sizeof a);
    memset(&b, 0, sizeof b);
    uint8_t f[FLEN];
    int ev[8];
    memset(f, 0, sizeof f);
    CHECK(erp_edges(&a, f, FLEN, 0, ev, 8) == 0); /* baseline */

    f[0x0c] = 0x04; /* a held bit gives one event */
    CHECK(erp_edges(&a, f, FLEN, 0, ev, 8) == 1 && ev[0] == EV_LOOP4);
    CHECK(erp_edges(&a, f, FLEN, 0, ev, 8) == 0);
    CHECK(erp_edges(&a, f, FLEN, 0, ev, 8) == 0);
    f[0x0c] = 0x00;
    CHECK(erp_edges(&a, f, FLEN, 0, ev, 8) == 0);
    f[0x0c] = 0x04; /* two presses give two events */
    CHECK(erp_edges(&a, f, FLEN, 0, ev, 8) == 1 && ev[0] == EV_LOOP4);

    f[0x0c] = 0x08;
    CHECK(erp_edges(&a, f, FLEN, 0, ev, 8) == 1 && ev[0] == EV_LOOP8);
    f[0x0c] = 0;
    erp_edges(&a, f, FLEN, 0, ev, 8);

    /* side B at +8 */
    memset(f, 0, sizeof f);
    erp_edges(&b, f, FLEN, 1, ev, 8);
    f[0x14] = 0x04;
    CHECK(erp_edges(&a, f, FLEN, 0, ev, 8) == 0);
    CHECK(erp_edges(&b, f, FLEN, 1, ev, 8) == 1 && ev[0] == EV_LOOP4);
    f[0x14] = 0;
    erp_edges(&b, f, FLEN, 1, ev, 8);
    erp_edges(&a, f, FLEN, 0, ev, 8);

    /* SHIFT held drops the press; releasing SHIFT while the button is held gives nothing */
    f[0x09] = 0x80;
    erp_edges(&a, f, FLEN, 0, ev, 8);
    f[0x0c] = 0x04;
    CHECK(erp_edges(&a, f, FLEN, 0, ev, 8) == 0);
    f[0x09] = 0x00;
    CHECK(erp_edges(&a, f, FLEN, 0, ev, 8) == 0);
    f[0x0c] = 0;
    erp_edges(&a, f, FLEN, 0, ev, 8);
    f[0x11] = 0x80; /* side B SHIFT is byte 0x11 */
    erp_edges(&b, f, FLEN, 1, ev, 8);
    f[0x14] = 0x04;
    CHECK(erp_edges(&b, f, FLEN, 1, ev, 8) == 0);
    f[0x11] = 0;
    f[0x14] = 0;
    erp_edges(&b, f, FLEN, 1, ev, 8);

    /* the other buttons */
    f[0x08] = 0x60; /* IN bit 6, OUT bit 5 */
    CHECK(erp_edges(&a, f, FLEN, 0, ev, 8) == 2 && ev[0] == EV_IN && ev[1] == EV_OUT);
    f[0x08] = 0;
    f[0x09] = 0x08 | 0x20 | 0x40; /* RELOOP, JUMP +, JUMP - */
    CHECK(erp_edges(&a, f, FLEN, 0, ev, 8) == 3 && ev[0] == EV_RELOOP && ev[1] == EV_JUMP_PLUS &&
          ev[2] == EV_JUMP_MINUS);
    f[0x09] = 0;
    f[0x0d] = 0x0f;
    CHECK(erp_edges(&a, f, FLEN, 0, ev, 8) == 4 && ev[0] == EV_MODE_HOTCUE && ev[1] == EV_MODE_BEATLOOP &&
          ev[2] == EV_MODE_SLIPLOOP && ev[3] == EV_MODE_BEATJUMP);
    f[0x0d] = 0;
    f[0x0e] = 0x81;
    CHECK(erp_edges(&a, f, FLEN, 0, ev, 8) == 2 && ev[0] == EV_PAD1 && ev[1] == EV_PAD8);
    f[0x0e] = 0xff; /* pad 1 and 8 still held; 2..7 are new; cap 3 */
    CHECK(erp_edges(&a, f, FLEN, 0, ev, 3) == 3);
    f[0x0e] = 0;

    /* a short frame gives 0 and does not touch the baseline */
    CHECK(erp_edges(&a, f, 0x0e, 0, ev, 8) == 0);
    CHECK(erp_edges(&b, f, 0x16, 1, ev, 8) == 0);
    erp_edges(&a, f, FLEN, 0, ev, 8);
    memset(f, 0, sizeof f);
    f[0x0e] = 0x01;
    CHECK(erp_edges(&a, f, 0x0f, 0, ev, 8) == 1 && ev[0] == EV_PAD1); /* exactly long enough for A */
}

static void test_erp_pad_release(void)
{
    erp_side a;
    memset(&a, 0, sizeof a);
    uint8_t f[FLEN];
    int ev[16];
    memset(f, 0, sizeof f);
    erp_edges(&a, f, FLEN, 0, ev, 16);
    f[0x0e] = 0x08; /* pad 4 down: one event; held: none; up: one */
    CHECK(erp_edges(&a, f, FLEN, 0, ev, 16) == 1 && ev[0] == EV_PAD4);
    CHECK(erp_edges(&a, f, FLEN, 0, ev, 16) == 0);
    CHECK(erp_edges(&a, f, FLEN, 0, ev, 16) == 0);
    f[0x0e] = 0x00;
    CHECK(erp_edges(&a, f, FLEN, 0, ev, 16) == 1 && ev[0] == EV_PAD_UP4);
    CHECK(erp_edges(&a, f, FLEN, 0, ev, 16) == 0);
    f[0x0e] = 0x81;
    CHECK(erp_edges(&a, f, FLEN, 0, ev, 16) == 2);
    f[0x0e] = 0x00;
    CHECK(erp_edges(&a, f, FLEN, 0, ev, 16) == 2 && ev[0] == EV_PAD_UP1 && ev[1] == EV_PAD_UP8);
    CHECK(EV_PAD_UP8 - EV_PAD_UP1 == 7);
    /* a press under SHIFT is dropped, but a release is always reported (the pad may have been
     * pressed before SHIFT) */
    f[0x0e] = 0x08;
    erp_edges(&a, f, FLEN, 0, ev, 16);
    f[0x09] = 0x80;
    f[0x0e] = 0x00;
    CHECK(erp_edges(&a, f, FLEN, 0, ev, 16) == 1 && ev[0] == EV_PAD_UP4);
    f[0x0e] = 0x10;
    CHECK(erp_edges(&a, f, FLEN, 0, ev, 16) == 0);
    /* side B */
    erp_side b;
    memset(&b, 0, sizeof b);
    memset(f, 0, sizeof f);
    erp_edges(&b, f, FLEN, 1, ev, 16);
    f[0x16] = 0x02;
    CHECK(erp_edges(&b, f, FLEN, 1, ev, 16) == 1 && ev[0] == EV_PAD2);
    f[0x16] = 0;
    CHECK(erp_edges(&b, f, FLEN, 1, ev, 16) == 1 && ev[0] == EV_PAD_UP2);
}

static void pad_cell(uint8_t *led, int side, int k, uint8_t r)
{
    led[(side ? 0x38 : 0) + 0x1e + 4 * k] = r;
}

static void test_erp_page2(void)
{
    uint8_t led[FLEN];
    memset(led, 0, sizeof led);
    for (int k = 0; k < 8; k++) pad_cell(led, 0, k, 0xc1);
    CHECK(erp_led_page2(led, FLEN, 0) == 0);
    for (int k = 0; k < 8; k++) pad_cell(led, 0, k, 0xb3);
    CHECK(erp_led_page2(led, FLEN, 0) == 1);
    /* a blinking (all-zero) pad is skipped */
    pad_cell(led, 0, 0, 0x00);
    pad_cell(led, 0, 1, 0x00);
    CHECK(erp_led_page2(led, FLEN, 0) == 1);
    for (int k = 0; k < 8; k++) pad_cell(led, 0, k, 0xc1);
    pad_cell(led, 0, 0, 0x00);
    CHECK(erp_led_page2(led, FLEN, 0) == 0);
    /* byte 0x10 fallback when no pad tells */
    memset(led, 0, sizeof led);
    led[0x10] = 0x07;
    CHECK(erp_led_page2(led, FLEN, 0) == 0);
    led[0x10] = 0x00;
    CHECK(erp_led_page2(led, FLEN, 0) == 1);
    led[0x10] = 0x55;
    CHECK(erp_led_page2(led, FLEN, 0) == -1);
    /* side 2 at +0x38 */
    memset(led, 0, sizeof led);
    for (int k = 0; k < 8; k++) pad_cell(led, 1, k, 0xb3);
    CHECK(erp_led_page2(led, FLEN, 1) == 1);
    for (int k = 0; k < 8; k++) pad_cell(led, 0, k, 0xc1);
    CHECK(erp_led_page2(led, FLEN, 1) == 1 && erp_led_page2(led, FLEN, 0) == 0);
    memset(led, 0, sizeof led);
    led[0x38 + 0x10] = 0x07;
    CHECK(erp_led_page2(led, FLEN, 1) == 0);
    /* a short frame cannot tell; the frame length is never assumed */
    memset(led, 0xc1, sizeof led);
    CHECK(erp_led_page2(led, 0x10, 0) == -1);
    CHECK(erp_led_page2(led, 0x11, 0) == -1);
    CHECK(erp_led_page2(led, 0x1e, 0) == -1);
    CHECK(erp_led_page2(led, 0x1f, 0) == 0);
    CHECK(erp_led_page2(led, 0x50, 1) == -1);
}

static void test_erp_quantize(void)
{
    uint8_t led[FLEN];
    memset(led, 0, sizeof led);
    led[0x0a] = 0xa8;
    CHECK(erp_led_quantize(led, FLEN) == 1);
    led[0x0a] = 0xa0;
    CHECK(erp_led_quantize(led, FLEN) == 0);
    led[0x0a] = 0x08;
    CHECK(erp_led_quantize(led, FLEN) == 1);
    CHECK(erp_led_quantize(led, 0x0a) == -1);
}

/* D1: the deck a side shows is the low nibble of byte 0x0c (side A) / 0x44 (side B): 0x6 = deck 1 / 2, 0x9 =
 * deck 3 / 4, anything else unknown (= not ours). Bytes 0x09 / 0x41 are the KEY SYNC light and are not read. */
static void test_erp_side_alt(void)
{
    uint8_t led[FLEN];
    memset(led, 0, sizeof led);
    CHECK(erp_led_side_alt(led, FLEN, 0) == -1 && erp_led_side_alt(led, FLEN, 1) == -1); /* an all-zero frame */
    led[0x0c] = 0x26;
    CHECK(erp_led_side_alt(led, FLEN, 0) == 0 && erp_led_side_alt(led, FLEN, 1) == -1);
    led[0x0c] = 0x29;
    CHECK(erp_led_side_alt(led, FLEN, 0) == 1);
    led[0x0c] = 0x00;
    CHECK(erp_led_side_alt(led, FLEN, 0) == -1);
    led[0x0c] = 0x2a; /* both lit */
    CHECK(erp_led_side_alt(led, FLEN, 0) == -1);
    led[0x0c] = 0x25; /* both dim */
    CHECK(erp_led_side_alt(led, FLEN, 0) == -1);
    led[0x0c] = 0xd6; /* the upper nibble (JOG MODE / VINYL) is ignored */
    CHECK(erp_led_side_alt(led, FLEN, 0) == 0);
    led[0x0c] = 0x19;
    CHECK(erp_led_side_alt(led, FLEN, 0) == 1);

    /* independent of the KEY SYNC light */
    memset(led, 0, sizeof led);
    led[0x09] = 0x04;
    led[0x0c] = 0x26; /* deck 2 is master and the keys differ: deck 1 is still shown (D1) */
    CHECK(erp_led_side_alt(led, FLEN, 0) == 0);
    led[0x09] = 0x00;
    led[0x0c] = 0x29; /* deck 3 shown and master: the KEY SYNC byte reads like deck 1, the side is deck 3 */
    CHECK(erp_led_side_alt(led, FLEN, 0) == 1);
    led[0x09] = 0x08;
    CHECK(erp_led_side_alt(led, FLEN, 0) == 1);
    led[0x09] = 0x04;
    led[0x0c] = 0x00;
    CHECK(erp_led_side_alt(led, FLEN, 0) == -1); /* nothing in 0x0c: the KEY SYNC byte does not decide */

    /* side B reads 0x44 */
    memset(led, 0, sizeof led);
    led[0x44] = 0x29;
    led[0x0c] = 0x26;
    CHECK(erp_led_side_alt(led, FLEN, 1) == 1 && erp_led_side_alt(led, FLEN, 0) == 0);
    led[0x44] = 0x26;
    CHECK(erp_led_side_alt(led, FLEN, 1) == 0);
    led[0x41] = 0x04;
    CHECK(erp_led_side_alt(led, FLEN, 1) == 0);

    /* no frame, too short for the side's byte, bad side: unknown */
    led[0x44] = 0x29;
    CHECK(erp_led_side_alt(NULL, FLEN, 0) == -1 && erp_led_side_alt(led, 0, 0) == -1);
    CHECK(erp_led_side_alt(led, 0x0c, 0) == -1 && erp_led_side_alt(led, 0x0d, 0) == 0);
    CHECK(erp_led_side_alt(led, 0x44, 1) == -1 && erp_led_side_alt(led, 0x45, 1) == 1);
    CHECK(erp_led_side_alt(led, 0x44, 0) == 0); /* a frame of length 0x44: side 1 unknown, side 0 still read */
    CHECK(erp_led_side_alt(led, FLEN, 2) == -1 && erp_led_side_alt(led, FLEN, -1) == -1);
}

static void test_erp_led_loop(void)
{
    uint8_t led[FLEN];
    erp_led_loop s;
    memset(&s, 0, sizeof s);
    memset(led, 0, sizeof led);
    CHECK(!erp_led_loop_active(&s, 0));
    led[0x0a] = 0xa8; /* steady: inactive */
    erp_led_loop_feed(&s, led, FLEN, 0, 100);
    CHECK(!erp_led_loop_active(&s, 100) && !erp_led_loop_active(&s, 5000));
    led[0x0a] = 0x08; /* bit 7 low */
    erp_led_loop_feed(&s, led, FLEN, 0, 0);
    CHECK(erp_led_loop_active(&s, 0) && erp_led_loop_active(&s, 300) && erp_led_loop_active(&s, 600));
    CHECK(!erp_led_loop_active(&s, 601));
    led[0x0a] = 0xa8;
    erp_led_loop_feed(&s, led, FLEN, 0, 400);
    CHECK(!erp_led_loop_active(&s, 601)); /* a high sample does not extend it */
    /* side 2 at +0x38; a short frame is ignored */
    erp_led_loop s2;
    memset(&s2, 0, sizeof s2);
    memset(led, 0xa8, sizeof led);
    led[0x38 + 0x0a] = 0x08;
    erp_led_loop_feed(&s2, led, FLEN, 1, 50);
    CHECK(erp_led_loop_active(&s2, 50));
    erp_led_loop s3;
    memset(&s3, 0, sizeof s3);
    erp_led_loop_feed(&s3, led, 0x38 + 0x0a, 1, 50);
    CHECK(!erp_led_loop_active(&s3, 50));
    erp_led_loop_feed(&s3, led, 0x38 + 0x0b, 1, 50);
    CHECK(erp_led_loop_active(&s3, 50));
}

static void test_erp_mode_page_fallback(void)
{
    static track_data t;
    memset(&t, 0, sizeof t);
    t.nbeats = 1400;
    for (int i = 0; i < t.nbeats; i++) t.ms[i] = 1000 + 500 * (uint32_t)i;
    loop_sm s;
    memset(&s, 0, sizeof s);
    double st, len;
    /* from another mode: page 1; each further BEAT LOOP press toggles (LED reading -1) */
    loop_event(&s, EV_MODE_HOTCUE, -1, 1, 5000, 0, &t);
    loop_event(&s, EV_MODE_BEATLOOP, -1, 1, 5000, 10, &t);
    loop_event(&s, EV_PAD1, -1, 1, 5000, 20, &t);
    CHECK(loop_get(&s, &st, &len) && len == 0.25);
    loop_event(&s, EV_PAD1, -1, 1, 5000, 30, &t); /* lit pad again: exit */
    CHECK(!loop_get(&s, &st, &len));
    loop_event(&s, EV_MODE_BEATLOOP, -1, 1, 5000, 40, &t);
    loop_event(&s, EV_PAD1, -1, 1, 5000, 50, &t);
    CHECK(loop_get(&s, &st, &len) && len == 0.75);
    loop_event(&s, EV_PAD1, -1, 1, 5000, 60, &t);
    loop_event(&s, EV_MODE_BEATLOOP, -1, 1, 5000, 70, &t); /* toggles back to page 1 */
    loop_event(&s, EV_PAD2, -1, 1, 5000, 80, &t);
    CHECK(loop_get(&s, &st, &len) && len == 0.5);
    loop_event(&s, EV_PAD2, -1, 1, 5000, 90, &t);
    loop_event(&s, EV_MODE_SLIPLOOP, -1, 1, 5000, 100, &t);
    loop_event(&s, EV_MODE_BEATLOOP, -1, 1, 5000, 110, &t); /* from another mode: page 1 again */
    loop_event(&s, EV_PAD3, -1, 1, 5000, 120, &t);
    CHECK(loop_get(&s, &st, &len) && len == 1.0);
    loop_event(&s, EV_PAD3, -1, 1, 5000, 130, &t);
    /* the LED reading wins when it is known */
    loop_event(&s, EV_PAD8, 1, 1, 5000, 140, &t);
    CHECK(loop_get(&s, &st, &len) && len == 9.0);
}

static _Atomic int g_consumed;
static void *producer(void *arg)
{
    (void)arg;
    for (int i = 1; i <= 10000; i++) {
        while (i - atomic_load(&g_consumed) > 128) sched_yield(); /* stay under the ring size */
        ev_push(0, i);
    }
    return NULL;
}

static void test_ring_spsc(void)
{
    CHECK(ev_pop(0) == 0 && ev_pop(1) == 0);
    ev_push(1, 77);
    CHECK(ev_pop(0) == 0 && ev_pop(1) == 77 && ev_pop(1) == 0);
    pthread_t th;
    pthread_create(&th, NULL, producer, NULL);
    int next = 1;
    while (next <= 10000) {
        int e = ev_pop(0);
        if (e == 0) {
            sched_yield();
            continue;
        }
        if (e != next) {
            CHECK(e == next);
            break;
        }
        next++;
        atomic_store(&g_consumed, next - 1);
    }
    pthread_join(th, NULL);
    CHECK(next == 10001 && ev_pop(0) == 0);
    /* a full ring drops the new event, keeps the old ones */
    for (int i = 1; i <= 300; i++) ev_push(0, i);
    int n = 0, first = ev_pop(0);
    CHECK(first == 1);
    for (n = 1; ev_pop(0) != 0; n++) {}
    CHECK(n == 256);
}

/* MASTER: bits 4..5 of LED byte 0x08 (side A) / 0x40 (side B) read 2 on the master deck, 1 on the others (measured
 * in the emulator: A 0x50 / 0x60, B 0x58 / 0x68); every other value, a short frame or a bad side is not master. */
static void test_erp_master(void)
{
    uint8_t led[FLEN];
    memset(led, 0, sizeof led);
    CHECK(erp_led_master(led, FLEN, 0) == 0 && erp_led_master(led, FLEN, 1) == 0); /* all zero: level 0 */
    led[0x08] = 0x60;
    CHECK(erp_led_master(led, FLEN, 0) == 1 && erp_led_master(led, FLEN, 1) == 0);
    led[0x08] = 0x50;
    CHECK(erp_led_master(led, FLEN, 0) == 0);
    led[0x08] = 0x70; /* level 3 */
    CHECK(erp_led_master(led, FLEN, 0) == 0);
    led[0x08] = 0x2f; /* the other bits do not matter: bits 4..5 are 2 */
    CHECK(erp_led_master(led, FLEN, 0) == 1);
    led[0x08] = 0xef; /* bit 7 and 6 set, bits 4..5 = 2 */
    CHECK(erp_led_master(led, FLEN, 0) == 1);
    led[0x08] = 0xdf; /* bits 4..5 = 1 */
    CHECK(erp_led_master(led, FLEN, 0) == 0);
    memset(led, 0, sizeof led);
    led[0x08 + 0x38] = 0x68; /* side B master, A not */
    led[0x08] = 0x50;
    CHECK(erp_led_master(led, FLEN, 1) == 1 && erp_led_master(led, FLEN, 0) == 0);
    led[0x08 + 0x38] = 0x58;
    CHECK(erp_led_master(led, FLEN, 1) == 0);
    /* short frames and bad arguments */
    led[0x08] = 0x60;
    CHECK(erp_led_master(led, 0x08, 0) == 0);
    CHECK(erp_led_master(led, 0x09, 0) == 1);
    led[0x08 + 0x38] = 0x60;
    CHECK(erp_led_master(led, 0x08 + 0x38, 1) == 0 && erp_led_master(led, 0x08 + 0x39, 1) == 1);
    CHECK(erp_led_master(NULL, FLEN, 0) == 0 && erp_led_master(led, FLEN, 2) == 0 && erp_led_master(led, FLEN, -1) == 0);
}

static void test_erp_cue_mode(void) {
    uint8_t f[120] = { 0 };
    CHECK(erp_led_cue_mode(NULL, 0, 0) == PADM_UNKNOWN && erp_led_cue_mode(f, 0x0f, 0) == PADM_UNKNOWN);
    f[0x0e] = 0x98; f[0x0f] = 0xff; CHECK(erp_led_cue_mode(f, 120, 0) == PADM_HOTCUE);
    f[0x0e] = 0x9b; CHECK(erp_led_cue_mode(f, 120, 0) == PADM_GATECUE);
    f[0x0e] = 0x07; f[0x0f] = 0x0c; CHECK(erp_led_cue_mode(f, 120, 0) == PADM_OTHER);
    f[0x46] = 0x98; f[0x47] = 0xff; CHECK(erp_led_cue_mode(f, 120, 1) == PADM_HOTCUE && erp_led_cue_mode(f, 0x47, 1) == PADM_UNKNOWN);
}
static void test_erp_pad_cells(void) {
    uint8_t f[120] = { 0 };
    f[0x1e + 4*2] = 0x08; f[0x1f + 4*2] = 0x0b; f[0x20 + 4*2] = 0x04;      /* pad 3 empty (dim) */
    f[0x1e + 4*5] = 0x10; f[0x1f + 4*5] = 0xff;                             /* pad 6 a cue */
    f[0x56 + 4*0] = 0x11;                                                   /* side B pad 1: 0x11 > 0x10 */
    CHECK(erp_led_pad_lit(f, 120, 0, 2) == 0 && erp_led_pad_lit(f, 120, 0, 5) == 1 && erp_led_pad_lit(f, 120, 1, 0) == 1);
    CHECK(erp_led_pad_rgb(f, 120, 0, 5) == 0x10ff00u && erp_led_pad_lit(f, 0x30, 0, 5) == -1 && erp_led_pad_lit(f, 120, 0, 8) == -1);
    uint8_t g[120]; memcpy(g, f, 120); erp_led_pad_dark(g, 120, 0, 5);
    CHECK(g[0x1e + 20] == 0 && g[0x1f + 20] == 0 && g[0x20 + 20] == 0);
    g[0x1e + 20] = f[0x1e + 20]; g[0x1f + 20] = f[0x1f + 20]; CHECK(memcmp(f, g, 120) == 0); /* nothing else changed */
}

int main(void)
{
    test_erp_edges();
    test_erp_pad_release();
    test_erp_page2();
    test_erp_quantize();
    test_erp_side_alt();
    test_erp_master();
    test_erp_led_loop();
    test_erp_mode_page_fallback();
    test_erp_cue_mode();
    test_erp_pad_cells();
    test_ring_spsc();
    if (fails) {
        fprintf(stderr, "test_erp: %d failures\n", fails);
        return 1;
    }
    printf("test_erp: ok\n");
    return 0;
}
