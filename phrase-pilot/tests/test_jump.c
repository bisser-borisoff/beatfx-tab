/* SPDX-License-Identifier: GPL-3.0-only
 * Unit tests for jump.c: the beat-jump maths for next and previous phrase. */
#include <math.h>
#include <stdio.h>
#include <string.h>

#include "jump.h"
#include "tunables.h"

static int fails;
#define CHECK(c)                                                                  \
    do {                                                                          \
        if (!(c)) {                                                               \
            fprintf(stderr, "%s:%d: CHECK(%s) failed\n", __FILE__, __LINE__, #c); \
            fails++;                                                              \
        }                                                                         \
    } while (0)

static phrase_view view(void)
{
    phrase_view v = { 1, 2, 33.0, 65.0, 1.0, 1 };
    return v;
}

static void test_beat(void)
{
    CHECK(jump_beat(22, 1) == 0x00010016u);
    CHECK(jump_beat(400, 1000) == 0x03E80190u);
    CHECK(jump_beat(0x12345, 0x10001) == 0x00012345u);
}

static void test_next(void)
{
    phrase_view v = view();
    jump_req r;
    CHECK(jump_next(&v, 42.6, &r) == 1);
    CHECK(r.n == 2 && r.dir == JUMP_FWD && r.beat[0] == 0x00010016u && r.beat[1] == 0x03E80190u);
    CHECK(r.paused == 1 && r.timed == 0); /* 1.0.2 (review F5): a paused deck's jump says so */
    CHECK(fabs(r.delta_beats - 22.4) < 1e-9);
    CHECK(jump_next(&v, 43.0, &r) == 1);
    CHECK(r.n == 1 && r.beat[0] == 0x00010016u && r.beat[1] == 0);
    /* paused, less than one beat to go: the fraction alone */
    CHECK(jump_next(&v, 64.5, &r) == 1);
    CHECK(r.n == 1 && r.beat[0] == 0x03E801F4u);
    /* a fraction that rounds up to a whole beat */
    CHECK(jump_next(&v, 64.0004, &r) == 1);
    CHECK(r.n == 1 && r.beat[0] == 0x00010001u);
    /* a fraction that rounds to 0 leaves nothing: unavailable */
    CHECK(jump_next(&v, 64.99999, &r) == 0);
    CHECK(jump_next(&v, 65.0, &r) == 0);
}

static void test_prev(void)
{
    phrase_view v = view();
    jump_req r;
    CHECK(jump_prev(&v, 40.3, &r) == 1);
    CHECK(r.n == 2 && r.dir == JUMP_REV && r.beat[0] == 0x00010007u && r.beat[1] == 0x03E8012Cu);
    CHECK(fabs(r.delta_beats + 7.3) < 1e-9);
    /* first beat of the phrase: the target is the previous phrase */
    CHECK(jump_prev(&v, 33.5, &r) == 1);
    CHECK(r.n == 2 && r.beat[0] == 0x00010020u && r.beat[1] == 0x03E801F4u);
    CHECK(fabs(r.delta_beats + 32.5) < 1e-9);
    /* no previous run: back to the start of this one */
    v.prev_start = v.cur_start;
    CHECK(jump_prev(&v, 33.5, &r) == 1);
    CHECK(r.n == 1 && r.beat[0] == 0x03E801F4u && r.beat[1] == 0);
    /* already exactly on the target with nothing earlier */
    CHECK(jump_prev(&v, 33.0, &r) == 0);
}

/* F4 (final review M3): the first-beat test of "back" uses the position the paused display shows (snapped to a
 * whole beat within SNAP_BEATS), so a deck paused at the phrase start + 0.85 .. 1.0 beat, whose counter shows
 * beat 2, goes back to the start of THIS phrase, not the previous one. */
static void test_prev_snapped_first_beat(void)
{
    phrase_view v = view(); /* current phrase starts at beat 33, the one before at beat 1 */
    jump_req r;
    /* paused at +0.84: not snapped (0.16 from beat 34), still the first beat: the previous phrase */
    CHECK(jump_prev(&v, 33.84, &r) == 1);
    CHECK(fabs(r.delta_beats + 32.84) < 1e-9 && r.n == 2);
    /* paused at +0.86 (within SNAP_BEATS of beat 34, so the display shows beat 2): this phrase's start */
    CHECK(jump_prev(&v, 33.86, &r) == 1);
    CHECK(r.n == 1 && r.beat[0] == jump_beat(860, 1000) && fabs(r.delta_beats + 0.86) < 1e-9);
    CHECK(jump_prev(&v, 33.99, &r) == 1);
    CHECK(r.n == 1 && r.beat[0] == jump_beat(990, 1000));
    /* the other side of the display: just before the start snaps to the start (still the first beat) */
    CHECK(jump_prev(&v, 32.95, &r) == 1);
    CHECK(fabs(r.delta_beats + 31.95) < 1e-9);
    /* from beat 34.0 on: this phrase's start (1 beat) */
    CHECK(jump_prev(&v, 34.0, &r) == 1);
    CHECK(r.n == 1 && r.beat[0] == jump_beat(1, 1));
}

static void test_unavailable(void)
{
    phrase_view v = view();
    jump_req r;
    v.cur = -1;
    CHECK(jump_prev(&v, 1.5, &r) == 0);
    v = view();
    v.next = -1;
    CHECK(jump_next(&v, 70.0, &r) == 0);
    v = view();
    v.in_range = 0;
    CHECK(jump_next(&v, 42.6, &r) == 0);
    CHECK(jump_prev(&v, 42.6, &r) == 0);
}

static void test_limits(void)
{
    phrase_view v = { 1, 2, 1.0, 70000.0, 1.0, 1 };
    jump_req r;
    CHECK(jump_next(&v, 1.0, &r) == 0);              /* 69999 whole beats */
    CHECK(jump_next(&v, 4465.0, &r) == 1);           /* 65535 */
    CHECK(r.beat[0] == 0xFFFFu + 0x10000u * 1u);
    CHECK(jump_next(&v, 4464.0, &r) == 0);           /* 65536 */
    phrase_view w = { 1, 2, 70000.0, 70100.0, 1.0, 1 };
    CHECK(jump_prev(&w, 70050.0, &r) == 1);
    CHECK(jump_prev(&w, 70000.5 + 65536, &r) == 0);
}

static void test_epsilon(void)
{
    phrase_view v = { 1, 2, 33.0, 65.0, 1.0, 1 };
    jump_req r;
    /* 22.0000000001 and 21.9999999999 beats to go both count as 22 */
    CHECK(jump_next(&v, 43.0 + 1e-10, &r) == 1 && r.n == 1 && r.beat[0] == 0x00010016u);
    CHECK(jump_next(&v, 43.0 - 1e-10, &r) == 1 && r.n == 1 && r.beat[0] == 0x00010016u);
    /* back: 22.0000000001 and 21.9999999999 beats from the target, both 22 */
    CHECK(jump_prev(&v, 55.0 + 1e-10, &r) == 1 && r.n == 1 && r.beat[0] == 0x00010016u);
    CHECK(jump_prev(&v, 55.0 - 1e-10, &r) == 1 && r.n == 1 && r.beat[0] == 0x00010016u);
}

/* beat_to_ms is the inverse of beat_pos (it lives in jump.c: phrase.c is not touched by this task) */
static void test_beat_to_ms(void)
{
    enum { N = 705 };
    static uint32_t ms[N];
    for (int k = 0; k < N; k++) ms[k] = 290 + 480u * (unsigned)k;
    CHECK(fabs(beat_to_ms(ms, N, 1.0) - 290.0) < 1e-9);
    CHECK(fabs(beat_to_ms(ms, N, 17.0) - 7970.0) < 1e-9);
    CHECK(fabs(beat_to_ms(ms, N, 17.5) - 8210.0) < 1e-9);
    CHECK(fabs(beat_to_ms(ms, N, 0.5) - 50.0) < 1e-9); /* before the first beat */
    CHECK(fabs(beat_to_ms(ms, N, N + 1) - (290.0 + 480.0 * N)) < 1e-9); /* after the last */
    for (double p = 0.5; p <= N + 2; p += 0.37)
        CHECK(fabs(beat_pos(ms, N, beat_to_ms(ms, N, p)) - p) < 1e-9);
    /* a grid that changes tempo: the inverse still holds */
    static uint32_t dyn[6] = { 100, 600, 1200, 1900, 2700, 3600 };
    for (double p = 0.25; p <= 8.0; p += 0.1)
        CHECK(fabs(beat_pos(dyn, 6, beat_to_ms(dyn, 6, p)) - p) < 1e-9);
    CHECK(isnan(beat_to_ms(ms, 1, 2.0)));
    CHECK(isnan(beat_to_ms(dyn, 6, NAN)) && isnan(beat_to_ms(dyn, 6, INFINITY))); /* F10: never ms[-1] */
}

/* the bar jump: a timed request on a grid of 40 ms + 500 ms per beat */
static uint32_t G[100];
static void make_grid(void)
{
    for (int k = 0; k < 100; k++) G[k] = 40 + 500u * (unsigned)k;
}

static void test_jump_at_bar_q_on(void)
{
    jump_req r;
    CHECK(jump_at_bar(G, 100, 45, 65, 1, &r) == 1);
    CHECK(r.timed == 1 && r.n == 1 && r.beat[0] == 0x00010014u && r.beat[1] == 0 && r.dir == JUMP_FWD &&
          r.delta_beats == 20.0);
    CHECK(fabs(r.delta_s - 10.0) < 1e-9 && fabs(r.spb_s - 0.5) < 1e-9 && fabs(r.spb0_s - 0.5) < 1e-9);
    CHECK(fabs(r.at_s - ((40 + 500 * 44.0) / 1000.0 - QBAR_LEAD_MS / 1000.0)) < 1e-9);
    CHECK(fabs(r.last_s - ((40 + 500 * 44.0) / 1000.0 - 0.020)) < 1e-9);
    CHECK(r.at_s < r.last_s);
    CHECK(fabs(r.bar_s - (40 + 500 * 44.0) / 1000.0) < 1e-9); /* F2: the bar the call is timed to */
}

/* F2: with QUANTIZE on the call is made QBAR_LEAD_MS before the bar, never earlier (a cancel stays possible until
 * then), and never within QWIN_BEATS after the start of the last beat */
static void test_jump_at_bar_q_on_lead(void)
{
    jump_req r;
    CHECK(jump_at_bar(G, 100, 45, 65, 1, &r) == 1);
    double bar_s = (40 + 500 * 44.0) / 1000.0;
    CHECK(fabs(r.at_s - (bar_s - QBAR_LEAD_MS / 1000.0)) < 1e-9);
    CHECK(r.at_s >= bar_s - QBAR_LEAD_MS / 1000.0 - 1e-12);
    CHECK(fabs(r.last_s - (bar_s - 0.020)) < 1e-9 && r.last_s - r.at_s > 0.05);
    /* the same after a tempo change in front of the bar */
    static uint32_t T[40];
    for (int k = 0; k < 40; k++) T[k] = k < 10 ? 500u * (unsigned)k : 4500u + 400u * (unsigned)(k - 9);
    CHECK(jump_at_bar(T, 40, 21, 5, 1, &r) == 1);
    double bs = beat_to_ms(T, 40, 21) / 1000.0;
    CHECK(fabs(r.at_s - (bs - QBAR_LEAD_MS / 1000.0)) < 1e-9);
    /* a very fast grid (60 ms a beat): 80 ms is more than the last beat, the QWIN_BEATS guard wins */
    static uint32_t F[100];
    for (int k = 0; k < 100; k++) F[k] = 40 + 60u * (unsigned)k;
    CHECK(jump_at_bar(F, 100, 45, 65, 1, &r) == 1);
    double fbar = (40 + 60 * 44.0) / 1000.0, guard = beat_to_ms(F, 100, 44.0 + QWIN_BEATS) / 1000.0;
    CHECK(fabs(r.at_s - guard) < 1e-9 && r.at_s > fbar - QBAR_LEAD_MS / 1000.0 && r.at_s < r.last_s);
    /* Q off is unchanged */
    CHECK(jump_at_bar(G, 100, 45, 33, 0, &r) == 1);
    CHECK(fabs(r.at_s - (bar_s - BAR_OFF_LEAD_MS / 1000.0)) < 1e-9);
    CHECK(fabs(r.bar_s - bar_s) < 1e-9);
}

/* F13: on a grid whose beat is shorter than QBAR_LAST_MS / (1 - QWIN_BEATS) (about 21 ms: corrupt data) the QWIN_BEATS
 * guard lies after the latest call, so no call point fits: the jump is refused at the press (it used to wait and end as
 * "Cancelled"). A beat just long enough still has a window. */
static void test_jump_at_bar_tiny_grid(void)
{
    static uint32_t S[100];
    for (int k = 0; k < 100; k++) S[k] = 40 + 20u * (unsigned)k;
    jump_req r;
    CHECK(jump_at_bar(S, 100, 45, 65, 1, &r) == 0 && r.timed == 0);
    CHECK(jump_at_bar(S, 100, 45, 65, 0, &r) == 1); /* QUANTIZE off has no guard */
    for (int k = 0; k < 100; k++) S[k] = 40 + 22u * (unsigned)k;
    CHECK(jump_at_bar(S, 100, 45, 65, 1, &r) == 1 && r.at_s < r.last_s);
}

static void test_jump_at_bar_q_off(void)
{
    jump_req r;
    CHECK(jump_at_bar(G, 100, 45, 33, 0, &r) == 1 && r.dir == JUMP_REV && r.beat[0] == 0x0001000cu);
    CHECK(r.timed == 1 && r.n == 1 && r.delta_beats == -12.0 && fabs(r.delta_s + 6.0) < 1e-9);
    CHECK(fabs(r.at_s - ((40 + 500 * 44.0) / 1000.0 - BAR_OFF_LEAD_MS / 1000.0)) < 1e-9);
    CHECK(fabs(r.last_s - r.at_s - 0.015) < 1e-9);
}

static void test_jump_at_bar_tempo_change(void)
{
    /* the grid at from-1 and at to differ: 500 ms per beat up to beat 10, then 400 ms */
    static uint32_t T[40];
    for (int k = 0; k < 40; k++) T[k] = k < 10 ? 500u * (unsigned)k : 4500u + 400u * (unsigned)(k - 9);
    jump_req r;
    CHECK(jump_at_bar(T, 40, 5, 21, 1, &r) == 1);
    CHECK(fabs(r.spb0_s - 0.5) < 1e-9 && fabs(r.spb_s - 0.4) < 1e-9);
    CHECK(fabs(r.delta_s - (beat_to_ms(T, 40, 21) - beat_to_ms(T, 40, 5)) / 1000.0) < 1e-9);
}

static void test_jump_at_bar_bad(void)
{
    jump_req r;
    for (int q = 0; q <= 1; q++) {
        CHECK(jump_at_bar(G, 100, 45, 45, q, &r) == 0);    /* from == to */
        CHECK(jump_at_bar(G, 100, 0, 5, q, &r) == 0);      /* from outside the grid */
        CHECK(jump_at_bar(G, 100, 5, 0, q, &r) == 0);      /* to outside the grid */
        CHECK(jump_at_bar(G, 100, 5, 101, q, &r) == 0);    /* to beyond the grid */
        CHECK(jump_at_bar(G, 100, 101, 5, q, &r) == 0);    /* from beyond the grid */
        CHECK(jump_at_bar(G, 100, 44.5, 65, q, &r) == 0);  /* from not whole */
        CHECK(jump_at_bar(G, 100, 45, 64.5, q, &r) == 0);  /* to not whole */
        CHECK(jump_at_bar(G, 1, 1, 1, q, &r) == 0);
        CHECK(jump_at_bar(G, 100, NAN, 5, q, &r) == 0);
        CHECK(jump_at_bar(NULL, 100, 45, 65, q, &r) == 0);
    }
    CHECK(r.n == 0 && r.timed == 0);                       /* a refusal leaves *out zeroed */
    /* the last beat of the grid is allowed as a target and as a start */
    CHECK(jump_at_bar(G, 100, 5, 100, 1, &r) == 1 && r.delta_beats == 95.0);
    CHECK(jump_at_bar(G, 100, 100, 5, 0, &r) == 1 && r.delta_beats == -95.0);
    CHECK(jump_at_bar(G, 100, 1, 5, 1, &r) == 1 && r.timed == 1);
}

/* design 3.11: the armed cue's pad call on a playing deck. Q on: 18 to 2 ms before the deck's own beat; the change the
 * check expects is from that beat to the cue itself (not a whole beat: the firmware jumps to the cue) */
static void test_jump_hot_at_q_on(void)
{
    jump_req r;
    double bar_s = (40 + 500 * 44.0) / 1000.0, cue_s = (40 + 500 * 64.0 + 120) / 1000.0; /* the cue 120 ms after beat 65 */
    CHECK(jump_hot_at(G, 100, 45, cue_s, 1, 3, &r) == 1);
    CHECK(r.timed == 1 && r.hot == 3 && r.n == 1 && r.dir == JUMP_FWD);
    CHECK(fabs(r.at_s - (bar_s - HC_QON_EARLY_MS / 1000.0)) < 1e-9);
    CHECK(fabs(r.last_s - (bar_s - HC_QON_LATE_MS / 1000.0)) < 1e-9);
    CHECK(fabs(r.bar_s - bar_s) < 1e-9);
    CHECK(fabs(r.delta_s - (cue_s - bar_s)) < 1e-9);
    CHECK(fabs(r.delta_beats - 20.24) < 1e-9);
    CHECK(fabs(r.spb_s - 0.5) < 1e-9 && fabs(r.spb0_s - 0.5) < 1e-9);
    /* backwards, and a cue before the first beat (an intro without grid) */
    CHECK(jump_hot_at(G, 100, 45, 0.010, 1, 8, &r) == 1);
    CHECK(r.dir == JUMP_REV && r.hot == 8 && fabs(r.delta_s - (0.010 - bar_s)) < 1e-9 && r.delta_beats < -44.0);
}

/* Q off: the jump happens at the call, so the call is at the beat, up to BAR_OFF_LATE_MS after */
static void test_jump_hot_at_q_off(void)
{
    jump_req r;
    double bar_s = (40 + 500 * 44.0) / 1000.0;
    CHECK(jump_hot_at(G, 100, 45, 5.04, 0, 1, &r) == 1);
    CHECK(fabs(r.at_s - bar_s) < 1e-9 && fabs(r.last_s - (bar_s + BAR_OFF_LATE_MS / 1000.0)) < 1e-9);
    CHECK(fabs(r.delta_s - (5.04 - bar_s)) < 1e-9 && r.dir == JUMP_REV);
}

/* the cue's own beat at the event: still a call (it starts a stored loop), with no change to expect */
static void test_jump_hot_at_same_beat(void)
{
    jump_req r;
    double bar_s = (40 + 500 * 44.0) / 1000.0;
    CHECK(jump_hot_at(G, 100, 45, bar_s, 1, 2, &r) == 1);
    CHECK(r.timed == 1 && r.hot == 2 && fabs(r.delta_s) < 1e-12 && fabs(r.delta_beats) < 1e-9);
}

static void test_jump_hot_at_bad(void)
{
    jump_req r;
    double cue_s = 20.0;
    for (int q = 0; q <= 1; q++) {
        CHECK(jump_hot_at(G, 100, 45, cue_s, q, 0, &r) == 0);    /* kind 0 is the main CUE */
        CHECK(jump_hot_at(G, 100, 45, cue_s, q, 9, &r) == 0);
        CHECK(jump_hot_at(G, 100, 44.5, cue_s, q, 1, &r) == 0);  /* from not whole */
        CHECK(jump_hot_at(G, 100, 0, cue_s, q, 1, &r) == 0);     /* from outside the grid */
        CHECK(jump_hot_at(G, 100, 101, cue_s, q, 1, &r) == 0);
        CHECK(jump_hot_at(G, 100, 45, NAN, q, 1, &r) == 0);
        CHECK(jump_hot_at(G, 100, 45, -0.5, q, 1, &r) == 0);     /* before the track */
        CHECK(jump_hot_at(G, 1, 1, cue_s, q, 1, &r) == 0);
        CHECK(jump_hot_at(NULL, 100, 45, cue_s, q, 1, &r) == 0);
    }
    CHECK(r.n == 0 && r.timed == 0 && r.hot == 0); /* a refusal leaves *out zeroed */
    /* Q on: a beat before the line shorter than HC_MIN_BEAT_MS (corrupt data) leaves no window; Q off has none to need */
    static uint32_t S[100];
    for (int k = 0; k < 100; k++) S[k] = 40 + 30u * (unsigned)k;
    CHECK(jump_hot_at(S, 100, 45, 1.0, 1, 1, &r) == 0);
    CHECK(jump_hot_at(S, 100, 45, 1.0, 0, 1, &r) == 1);
}

static void test_jump_paused_to(void)
{
    jump_req r;
    CHECK(jump_paused_to(33.0, 13.0, &r) == 1 && r.dir == JUMP_REV && r.n == 1 && r.beat[0] == jump_beat(20, 1) &&
          r.delta_beats == -20.0 && r.paused == 1);
    CHECK(jump_paused_to(12.75, 13.0, &r) == 1 && r.dir == JUMP_FWD && r.beat[0] == jump_beat(250, 1000));
    CHECK(jump_paused_to(13.0, 13.0, &r) == 0);
}

int main(void)
{
    make_grid();
    test_beat();
    test_beat_to_ms();
    test_next();
    test_prev();
    test_prev_snapped_first_beat();
    test_unavailable();
    test_limits();
    test_epsilon();
    test_jump_at_bar_q_on();
    test_jump_at_bar_q_on_lead();
    test_jump_at_bar_tiny_grid();
    test_jump_at_bar_q_off();
    test_jump_at_bar_tempo_change();
    test_jump_at_bar_bad();
    test_jump_hot_at_q_on();
    test_jump_hot_at_q_off();
    test_jump_hot_at_same_beat();
    test_jump_hot_at_bad();
    test_jump_paused_to();
    if (fails) {
        fprintf(stderr, "test_jump: %d check(s) failed\n", fails);
        return 1;
    }
    puts("test_jump: ok");
    return 0;
}
