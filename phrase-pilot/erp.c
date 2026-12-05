/* SPDX-License-Identifier: GPL-3.0-only
 * erp: ERP_IN edge detection, ERP_LED readers and the event ring. See erp.h. */
#include "erp.h"
#include "tunables.h"

#include <stdatomic.h>
#include <string.h>

#define IN_FIRST 0x08
#define IN_LAST 0x0e /* the pad byte; side B is 8 bytes later */

int erp_edges(erp_side *s, const uint8_t *frame, int len, int side, int *events, int cap)
{
    if (!s || !frame || (side != 0 && side != 1)) return 0;
    int o = side ? 8 : 0;
    if (len < o + IN_LAST + 1) return 0;
    uint8_t cur[32] = { 0 };
    for (int i = IN_FIRST; i <= IN_LAST; i++) cur[i] = frame[o + i];
    int n = 0;
    if (s->primed) {
        uint8_t *p = s->last;
        int shift = (cur[0x09] & 0x80) != 0;
#define EDGE(byte, bit, ev)                                                     \
    do {                                                                        \
        if (!shift && (cur[byte] & (1u << (bit))) && !(p[byte] & (1u << (bit))) && n < cap) \
            events[n++] = (ev);                                                 \
    } while (0)
        EDGE(0x08, 6, EV_IN);
        EDGE(0x08, 5, EV_OUT);
        EDGE(0x09, 3, EV_RELOOP);
        EDGE(0x09, 5, EV_JUMP_PLUS);
        EDGE(0x09, 6, EV_JUMP_MINUS);
        EDGE(0x0c, 2, EV_LOOP4);
        EDGE(0x0c, 3, EV_LOOP8);
        EDGE(0x0d, 0, EV_MODE_HOTCUE);
        EDGE(0x0d, 1, EV_MODE_BEATLOOP);
        EDGE(0x0d, 2, EV_MODE_SLIPLOOP);
        EDGE(0x0d, 3, EV_MODE_BEATJUMP);
        for (int k = 0; k < 8; k++) EDGE(0x0e, k, EV_PAD1 + k);
#undef EDGE
        for (int k = 0; k < 8; k++)
            if (!(cur[0x0e] & (1u << k)) && (p[0x0e] & (1u << k)) && n < cap) events[n++] = EV_PAD_UP1 + k;
    }
    memcpy(s->last, cur, sizeof cur);
    s->primed = 1;
    return n;
}

static int led_base(int side) { return side ? 0x38 : 0; }

int erp_led_page2(const uint8_t *led, int len, int side)
{
    if (!led || (side != 0 && side != 1)) return -1;
    int b = led_base(side);
    for (int k = 0; k < 8; k++) {
        int o = b + 0x1e + 4 * k;
        if (o >= len) break;
        if (led[o] == 0xb3) return 1;
        if (led[o] == 0xc1) return 0;
    }
    if (b + 0x10 < len) {
        if (led[b + 0x10] == 0x00) return 1;
        if (led[b + 0x10] == 0x07) return 0;
    }
    return -1;
}

int erp_led_quantize(const uint8_t *led, int len)
{
    if (!led || len <= 0x0a) return -1;
    return (led[0x0a] >> 3) & 1;
}

int erp_led_side_alt(const uint8_t *led, int len, int side)
{
    if (!led || (side != 0 && side != 1)) return -1;
    int o = led_base(side) + 0x0c;
    if (o >= len) return -1;
    int primary = led[o] & 3, secondary = (led[o] >> 2) & 3; /* the two deck-select lights' levels */
    if (primary == 2 && secondary == 1) return 0; /* the side shows deck 1 (A) / deck 2 (B) */
    if (primary == 1 && secondary == 2) return 1; /* deck 3 / deck 4 */
    return -1;                                    /* anything else (also an all-zero frame): not known */
}

int erp_led_master(const uint8_t *led, int len, int side)
{
    if (!led || (side != 0 && side != 1)) return 0;
    int o = led_base(side) + 0x08;
    if (o >= len) return 0;
    return ((led[o] >> 4) & 3) == 2;
}

int erp_led_cue_mode(const uint8_t *led, int len, int side)
{
    if (!led || (side != 0 && side != 1)) return PADM_UNKNOWN;
    int b = led_base(side);
    if (b + LED_CUEPADS_BYTE >= len) return PADM_UNKNOWN;
    if (led[b + LED_CUEPADS_BYTE] != LED_CUEPADS_ON) return PADM_OTHER;
    return led[b + LED_CELL_HOTCUE] == LED_GATECUE_ON ? PADM_GATECUE : PADM_HOTCUE;
}

static int pad_cell(int len, int side, int pad)
{
    if (side != 0 && side != 1) return -1;
    if (pad < 0 || pad > 7) return -1;
    int o = led_base(side) + LED_CELL_PAD0 + 4 * pad;
    return o + 3 <= len ? o : -1;
}

uint32_t erp_led_pad_rgb(const uint8_t *led, int len, int side, int pad)
{
    int o = led ? pad_cell(len, side, pad) : -1;
    if (o < 0) return 0;
    return (uint32_t)led[o] << 16 | (uint32_t)led[o + 1] << 8 | led[o + 2];
}

int erp_led_pad_lit(const uint8_t *led, int len, int side, int pad)
{
    int o = led ? pad_cell(len, side, pad) : -1;
    if (o < 0) return -1;
    int m = led[o] > led[o + 1] ? led[o] : led[o + 1];
    if (led[o + 2] > m) m = led[o + 2];
    return m > LED_PAD_DARK_MAX;
}

void erp_led_pad_dark(uint8_t *led, int len, int side, int pad)
{
    int o = led ? pad_cell(len, side, pad) : -1;
    if (o < 0) return;
    led[o] = led[o + 1] = led[o + 2] = 0;
}

void erp_led_loop_feed(erp_led_loop *s, const uint8_t *led, int len, int side, uint32_t now_ms)
{
    if (!s || !led || (side != 0 && side != 1)) return;
    int o = led_base(side) + 0x0a;
    if (o >= len) return;
    if (!(led[o] & 0x80)) {
        s->seen = 1;
        s->low_ms = now_ms;
    }
}

int erp_led_loop_active(const erp_led_loop *s, uint32_t now_ms)
{
    if (!s || !s->seen) return 0;
    return (int32_t)(now_ms - s->low_ms) <= 600;
}

#define RING_N 256 /* power of two */
static struct {
    _Atomic uint32_t head, tail; /* head: next write (producer), tail: next read (consumer) */
    _Atomic int v[RING_N];
} g_ring[2];

void ev_push(int side, int ev)
{
    if (side != 0 && side != 1) return;
    uint32_t h = atomic_load_explicit(&g_ring[side].head, memory_order_relaxed);
    uint32_t t = atomic_load_explicit(&g_ring[side].tail, memory_order_acquire);
    if (h - t >= RING_N) return;
    atomic_store_explicit(&g_ring[side].v[h & (RING_N - 1)], ev, memory_order_relaxed);
    atomic_store_explicit(&g_ring[side].head, h + 1, memory_order_release);
}

int ev_pop(int side)
{
    if (side != 0 && side != 1) return 0;
    uint32_t t = atomic_load_explicit(&g_ring[side].tail, memory_order_relaxed);
    uint32_t h = atomic_load_explicit(&g_ring[side].head, memory_order_acquire);
    if (t == h) return 0;
    int ev = atomic_load_explicit(&g_ring[side].v[t & (RING_N - 1)], memory_order_relaxed);
    atomic_store_explicit(&g_ring[side].tail, t + 1, memory_order_release);
    return ev;
}
