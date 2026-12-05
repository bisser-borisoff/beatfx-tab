/* SPDX-License-Identifier: GPL-3.0-only
 * Unit tests for tsearch.c: the TRACK SEARCH takeover filter. */
#include <stdio.h>
#include <string.h>

#include "tsearch.h"

static int fails;
#define CHECK(c)                                                                  \
    do {                                                                          \
        if (!(c)) {                                                               \
            fprintf(stderr, "%s:%d: CHECK(%s) failed\n", __FILE__, __LINE__, #c); \
            fails++;                                                              \
        }                                                                         \
    } while (0)

#define FLEN 30
#define FWD 0x04
#define BACK 0x08

static const int ON[2] = {1, 1};
static const int OFF[2] = {0, 0};

static void test_next_prev(void)
{
    ts_state s;
    ts_init(&s, TS_FWD_BIT, TS_BACK_BIT);
    uint8_t f[FLEN];
    int ev[2];
    memset(f, 0, sizeof f);
    ts_filter(&s, f, FLEN, ON, ev);
    CHECK(ev[0] == TS_NONE && ev[1] == TS_NONE);

    f[0x0b] = 0x41 | FWD; /* other bits stay */
    ts_filter(&s, f, FLEN, ON, ev);
    CHECK(ev[0] == TS_NEXT && ev[1] == TS_NONE);
    CHECK(f[0x0b] == 0x41);

    f[0x0b] = 0x41 | FWD; /* held */
    ts_filter(&s, f, FLEN, ON, ev);
    CHECK(ev[0] == TS_NONE && f[0x0b] == 0x41);

    f[0x0b] = 0x41; /* release, then back */
    ts_filter(&s, f, FLEN, ON, ev);
    CHECK(ev[0] == TS_NONE && f[0x0b] == 0x41);
    f[0x0b] = BACK;
    ts_filter(&s, f, FLEN, ON, ev);
    CHECK(ev[0] == TS_PREV && f[0x0b] == 0);

    /* forward to back without a release: back rises */
    f[0x0b] = FWD;
    ts_filter(&s, f, FLEN, ON, ev);
    CHECK(ev[0] == TS_NEXT);
    f[0x0b] = BACK;
    ts_filter(&s, f, FLEN, ON, ev);
    CHECK(ev[0] == TS_PREV && f[0x0b] == 0);
}

static void test_side_b(void)
{
    ts_state s;
    ts_init(&s, TS_FWD_BIT, TS_BACK_BIT);
    uint8_t f[FLEN];
    int ev[2];
    memset(f, 0, sizeof f);
    f[0x0b] = 0x30;
    f[0x13] = FWD;
    ts_filter(&s, f, FLEN, ON, ev);
    CHECK(ev[0] == TS_NONE && ev[1] == TS_NEXT);
    CHECK(f[0x13] == 0 && f[0x0b] == 0x30);
    f[0x13] = BACK;
    ts_filter(&s, f, FLEN, ON, ev);
    CHECK(ev[1] == TS_PREV && f[0x13] == 0);

    /* only side B active: side A untouched, no event */
    const int onlyb[2] = {0, 1};
    f[0x0b] = FWD;
    f[0x13] = 0;
    ts_filter(&s, f, FLEN, onlyb, ev);
    CHECK(ev[0] == TS_NONE && f[0x0b] == FWD);
}

static void test_shift(void)
{
    ts_state s;
    ts_init(&s, TS_FWD_BIT, TS_BACK_BIT);
    uint8_t f[FLEN], g[FLEN];
    int ev[2];
    memset(f, 0, sizeof f);
    f[0x09] = 0x80;
    f[0x0b] = FWD;
    f[0x11] = 0x80;
    f[0x13] = BACK;
    memcpy(g, f, sizeof f);
    ts_filter(&s, f, FLEN, ON, ev);
    CHECK(ev[0] == TS_NONE && ev[1] == TS_NONE);
    CHECK(memcmp(f, g, sizeof f) == 0);

    /* releasing SHIFT while the button is held gives no edge */
    f[0x09] = 0;
    f[0x11] = 0;
    ts_filter(&s, f, FLEN, ON, ev);
    CHECK(ev[0] == TS_NONE && ev[1] == TS_NONE);
    CHECK(f[0x0b] == 0 && f[0x13] == 0);
}

static void test_inactive(void)
{
    ts_state s;
    ts_init(&s, TS_FWD_BIT, TS_BACK_BIT);
    uint8_t f[FLEN], g[FLEN];
    int ev[2];
    memset(f, 0, sizeof f);
    f[0x0b] = FWD | 0x01;
    f[0x13] = BACK;
    memcpy(g, f, sizeof f);
    ts_filter(&s, f, FLEN, OFF, ev);
    CHECK(ev[0] == TS_NONE && ev[1] == TS_NONE);
    CHECK(memcmp(f, g, sizeof f) == 0);

    /* turns active while held: no edge, bits cleared; release and press again: an edge */
    ts_filter(&s, f, FLEN, ON, ev);
    CHECK(ev[0] == TS_NONE && ev[1] == TS_NONE);
    CHECK(f[0x0b] == 0x01 && f[0x13] == 0);
    f[0x0b] = 0;
    ts_filter(&s, f, FLEN, ON, ev);
    f[0x0b] = FWD;
    ts_filter(&s, f, FLEN, ON, ev);
    CHECK(ev[0] == TS_NEXT && f[0x0b] == 0);
}

static void test_short(void)
{
    ts_state s;
    ts_init(&s, TS_FWD_BIT, TS_BACK_BIT);
    uint8_t f[FLEN], g[FLEN];
    int ev[2] = {7, 7};
    memset(f, 0, sizeof f);
    f[0x0b] = FWD;
    f[0x13] = FWD;
    memcpy(g, f, sizeof f);
    ts_filter(&s, f, 0x13, ON, ev);
    CHECK(ev[0] == TS_NONE && ev[1] == TS_NONE);
    CHECK(memcmp(f, g, sizeof f) == 0);
    CHECK(s.last[0] == 0 && s.last[1] == 0); /* state untouched */
    ts_filter(&s, f, -1, ON, ev);
    CHECK(ev[0] == TS_NONE && ev[1] == TS_NONE && memcmp(f, g, sizeof f) == 0);
    /* so the first full frame is still an edge */
    ts_filter(&s, f, 0x14, ON, ev);
    CHECK(ev[0] == TS_NEXT && ev[1] == TS_NEXT);
    CHECK(f[0x0b] == 0 && f[0x13] == 0);
}

static void test_both(void)
{
    ts_state s;
    ts_init(&s, TS_FWD_BIT, TS_BACK_BIT);
    uint8_t f[FLEN];
    int ev[2];
    memset(f, 0, sizeof f);
    f[0x0b] = FWD | BACK | 0x01;
    ts_filter(&s, f, FLEN, ON, ev);
    CHECK(ev[0] == TS_NONE && f[0x0b] == 0x01);
    /* held both: still nothing */
    f[0x0b] = FWD | BACK;
    ts_filter(&s, f, FLEN, ON, ev);
    CHECK(ev[0] == TS_NONE && f[0x0b] == 0);
}

/* F5 (final review M6): a press the mod took stays taken until that button is released, whatever SHIFT, the view,
 * the side or the option do meanwhile: otherwise EP147 sees a press it never saw begin (stock next track / track
 * start, on air). */
static void test_taken_until_release(void)
{
    ts_state s;
    ts_init(&s, TS_FWD_BIT, TS_BACK_BIT);
    uint8_t f[FLEN];
    int ev[2];
    memset(f, 0, sizeof f);
    f[0x0b] = FWD | 0x01;
    ts_filter(&s, f, FLEN, ON, ev);
    CHECK(ev[0] == TS_NEXT && f[0x0b] == 0x01);
    /* SHIFT goes down while the button is held */
    memset(f, 0, sizeof f);
    f[0x09] = 0x80;
    f[0x0b] = FWD | 0x01;
    ts_filter(&s, f, FLEN, ON, ev);
    CHECK(ev[0] == TS_NONE && f[0x0b] == 0x01 && f[0x09] == 0x80);
    /* the side or the view stops being ours while it is held */
    memset(f, 0, sizeof f);
    f[0x0b] = FWD | 0x01;
    ts_filter(&s, f, FLEN, OFF, ev);
    CHECK(ev[0] == TS_NONE && f[0x0b] == 0x01);
    /* released, then pressed again with SHIFT: passes through (a stock SHIFT + TRACK SEARCH) */
    memset(f, 0, sizeof f);
    f[0x0b] = 0x01;
    ts_filter(&s, f, FLEN, ON, ev);
    CHECK(f[0x0b] == 0x01);
    memset(f, 0, sizeof f);
    f[0x09] = 0x80;
    f[0x0b] = FWD | 0x01;
    ts_filter(&s, f, FLEN, ON, ev);
    CHECK(ev[0] == TS_NONE && f[0x0b] == (FWD | 0x01));
    /* and again with the side inactive: passes through */
    memset(f, 0, sizeof f);
    ts_filter(&s, f, FLEN, ON, ev);
    f[0x0b] = BACK;
    ts_filter(&s, f, FLEN, OFF, ev);
    CHECK(ev[0] == TS_NONE && f[0x0b] == BACK);

    /* only the taken button is held back: back pressed with SHIFT while forward is taken passes; side B alone */
    ts_init(&s, TS_FWD_BIT, TS_BACK_BIT);
    memset(f, 0, sizeof f);
    f[0x0b] = FWD;
    f[0x13] = BACK;
    ts_filter(&s, f, FLEN, ON, ev);
    CHECK(ev[0] == TS_NEXT && ev[1] == TS_PREV && f[0x0b] == 0 && f[0x13] == 0);
    memset(f, 0, sizeof f);
    f[0x09] = 0x80;
    f[0x0b] = FWD | BACK;
    f[0x13] = BACK;
    ts_filter(&s, f, FLEN, ON, ev);
    CHECK(ev[0] == TS_NONE && ev[1] == TS_NONE);
    CHECK(f[0x0b] == BACK); /* forward still taken, back (new, with SHIFT) passes */
    CHECK(f[0x13] == 0);    /* side B's press is still taken: it has no SHIFT on its own byte */
}

/* the SEARCH buttons are a second instance of the same filter, on bits 0x01 (forward) and 0x02 (back) */
static void test_search_bits_instance(void)
{
    ts_state s;
    ts_init(&s, SR_FWD_BIT, SR_REV_BIT);
    uint8_t f[FLEN];
    int ev[2];
    memset(f, 0, sizeof f);
    f[0x0b] = 0x01 | 0x04; /* SEARCH forward and a TRACK SEARCH forward bit */
    f[0x13] = 0x02;
    ts_filter(&s, f, FLEN, ON, ev);
    CHECK(f[0x0b] == 0x04); /* the 0x01 bit is cleared, the 0x04 bit is left */
    CHECK(ev[0] == TS_NEXT);
    CHECK(f[0x13] == 0 && ev[1] == TS_PREV);
    /* held: still cleared, no new event; SHIFT passes a new press */
    ts_filter(&s, f, FLEN, ON, ev);
    CHECK(ev[0] == TS_NONE && ev[1] == TS_NONE);
    memset(f, 0, sizeof f);
    ts_filter(&s, f, FLEN, ON, ev);
    f[0x09] = 0x80;
    f[0x0b] = 0x01;
    ts_filter(&s, f, FLEN, ON, ev);
    CHECK(ev[0] == TS_NONE && f[0x0b] == 0x01);
    /* the TRACK SEARCH bits alone give this instance nothing */
    memset(f, 0, sizeof f);
    ts_filter(&s, f, FLEN, ON, ev);
    f[0x0b] = 0x04 | 0x08;
    ts_filter(&s, f, FLEN, ON, ev);
    CHECK(ev[0] == TS_NONE && f[0x0b] == (0x04 | 0x08));
}

int main(void)
{
    test_next_prev();
    test_side_b();
    test_shift();
    test_inactive();
    test_short();
    test_both();
    test_taken_until_release();
    test_search_bits_instance();
    if (fails) {
        fprintf(stderr, "test_tsearch: %d failure(s)\n", fails);
        return 1;
    }
    printf("test_tsearch: all passed\n");
    return 0;
}
