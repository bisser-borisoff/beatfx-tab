/* SPDX-License-Identifier: GPL-3.0-only
 * Unit tests for loopsm.c: the loop state machine with synthetic events and playhead traces.
 * Grid: 120 bpm, beat k (1-based) at 1000 + 500 (k - 1) ms. A tick is 33 ms (30 Hz). */
#include <math.h>
#include <stdio.h>
#include <string.h>

#include "loopsm.h"
#include "tunables.h"

static int fails;
#define CHECK(c)                                                                  \
    do {                                                                          \
        if (!(c)) {                                                               \
            fprintf(stderr, "%s:%d: CHECK(%s) failed\n", __FILE__, __LINE__, #c); \
            fails++;                                                              \
        }                                                                         \
    } while (0)
#define NEAR(a, b, tol) (fabs((a) - (b)) <= (tol))

static track_data T;

typedef struct {
    loop_sm sm;
    double pos;
    uint32_t now;
    int playing, led;
    int emu; /* the emulated deck wraps its loop [es, ee) */
    double es, ee;
} sim;

static void sim_init(sim *s, double pos)
{
    memset(s, 0, sizeof *s);
    s->pos = pos;
    s->now = 1000;
    s->playing = 1;
    memset(&T, 0, sizeof T);
    T.nbeats = 1400;
    for (int i = 0; i < T.nbeats; i++) T.ms[i] = 1000 + 500 * (uint32_t)i;
}

static void tick(sim *s)
{
    s->now += 33;
    if (s->playing) {
        s->pos += 33;
        if (s->emu && s->pos >= s->ee) s->pos -= s->ee - s->es;
    }
    loop_observe(&s->sm, s->pos, s->playing, s->led, s->now, &T);
}

static void run(sim *s, int ms)
{
    for (int i = 0; i < ms / 33; i++) tick(s);
}

/* run while asserting the loop stays active every tick */
static int run_active(sim *s, int ms)
{
    double a, b;
    int ok = 1;
    for (int i = 0; i < ms / 33; i++) {
        tick(s);
        if (!loop_get(&s->sm, &a, &b)) ok = 0;
    }
    return ok;
}

static void press(sim *s, int ev, int page2, int q)
{
    loop_event(&s->sm, ev, page2, q, s->pos, s->now, &T);
}

static int get(sim *s, double *st, double *len) { return loop_get(&s->sm, st, len); }

static void add_cue(int list, int hot, int status, double a, double b)
{
    cue_entry *c = &T.cue[T.ncue++];
    c->list = (uint8_t)list;
    c->hot = (uint8_t)hot;
    c->type = 2;
    c->status = (uint32_t)status;
    c->start_ms = (uint32_t)a;
    c->end_ms = (uint32_t)b;
}

static void test_loop_buttons(void)
{
    sim s;
    double st, len;
    sim_init(&s, 5100); /* beat 9.2: the nearest beat is 9 = 5000 ms */
    CHECK(!get(&s, &st, &len));
    press(&s, EV_LOOP4, -1, 1);
    CHECK(get(&s, &st, &len) && NEAR(st, 5000, 0.5) && len == 4.0);

    sim_init(&s, 5100); /* quantize off: the press position */
    press(&s, EV_LOOP4, -1, 0);
    CHECK(get(&s, &st, &len) && NEAR(st, 5100, 0.5) && len == 4.0);

    sim_init(&s, 5300); /* beat 9.6: nearest is 10 = 5500, ahead of the head */
    press(&s, EV_LOOP8, -1, 1);
    CHECK(get(&s, &st, &len) && NEAR(st, 5500, 0.5) && len == 8.0);

    /* halve 8 -> 4 -> 2 -> 1 -> 1/2 -> 1/4, floor 1/4; the start stays */
    sim_init(&s, 5000);
    press(&s, EV_LOOP8, -1, 1);
    static const double half[] = { 4, 2, 1, 0.5, 0.25, 0.25 };
    for (int i = 0; i < 6; i++) {
        press(&s, EV_LOOP4, -1, 1);
        CHECK(get(&s, &st, &len) && len == half[i] && NEAR(st, 5000, 0.5));
    }
    /* double 1/4 -> ... -> 64, ceiling 64 */
    double d = 0.25;
    for (int i = 0; i < 10; i++) {
        press(&s, EV_LOOP8, -1, 1);
        if (d < 64) d *= 2;
        CHECK(get(&s, &st, &len) && len == d && NEAR(st, 5000, 0.5));
    }
    CHECK(len == 64.0);

    /* RELOOP: active -> inactive and remembered; inactive -> active at the remembered start */
    sim_init(&s, 5100);
    press(&s, EV_LOOP4, -1, 1);
    press(&s, EV_RELOOP, -1, 1);
    CHECK(!get(&s, &st, &len));
    s.pos = 20000;
    press(&s, EV_RELOOP, -1, 1);
    CHECK(get(&s, &st, &len) && NEAR(st, 5000, 0.5) && len == 4.0);
    /* RELOOP with nothing remembered does nothing */
    sim_init(&s, 5100);
    press(&s, EV_RELOOP, -1, 1);
    CHECK(!get(&s, &st, &len));

    /* IN at 10000 then OUT at 13750: start 10000, the length from the grid (7.5 beats) */
    sim_init(&s, 10000);
    press(&s, EV_IN, -1, 0);
    CHECK(!get(&s, &st, &len));
    s.pos = 13750;
    press(&s, EV_OUT, -1, 0);
    CHECK(get(&s, &st, &len) && NEAR(st, 10000, 0.5) && NEAR(len, 7.5, 0.001));
    /* OUT without IN does nothing; with quantize both ends snap to the grid */
    sim_init(&s, 13750);
    press(&s, EV_OUT, -1, 0);
    CHECK(!get(&s, &st, &len));
    s.pos = 10100;
    press(&s, EV_IN, -1, 1);
    s.pos = 13600;
    press(&s, EV_OUT, -1, 1);
    CHECK(get(&s, &st, &len) && NEAR(st, 10000, 0.5) && NEAR(len, 7.0, 0.001));
    /* OUT at or before IN does nothing */
    sim_init(&s, 10000);
    press(&s, EV_IN, -1, 0);
    s.pos = 9000;
    press(&s, EV_OUT, -1, 0);
    CHECK(!get(&s, &st, &len));
    /* without a usable grid nothing starts */
    sim_init(&s, 5100);
    T.nbeats = 1;
    press(&s, EV_LOOP4, -1, 1);
    CHECK(!get(&s, &st, &len));
}

static const double PAGE1[8] = { 0.25, 0.5, 1, 2, 4, 8, 16, 32 };
static const double PAGE2[8] = { 0.75, 1, 1.5, 3, 5, 6, 7, 9 };

static void test_loop_pads(void)
{
    sim s;
    double st, len;
    sim_init(&s, 5000);
    press(&s, EV_MODE_BEATLOOP, 0, 1);
    for (int k = 0; k < 8; k++) {
        press(&s, EV_PAD1 + k, 0, 1);
        CHECK(get(&s, &st, &len) && len == PAGE1[k] && NEAR(st, 5000, 0.5));
        press(&s, EV_PAD1 + k, 0, 1); /* the lit pad again exits */
        CHECK(!get(&s, &st, &len));
    }
    for (int k = 0; k < 8; k++) {
        press(&s, EV_PAD1 + k, 1, 1);
        CHECK(get(&s, &st, &len) && len == PAGE2[k]);
        press(&s, EV_PAD1 + k, 1, 1);
        CHECK(!get(&s, &st, &len));
    }
    /* a different pad in a loop makes that pad's loop */
    press(&s, EV_PAD3, 0, 1);
    press(&s, EV_PAD5, 0, 1);
    CHECK(get(&s, &st, &len) && len == 4.0);
    /* the same pad number on the other page is not the lit pad */
    press(&s, EV_PAD5, 1, 1);
    CHECK(get(&s, &st, &len) && len == 5.0);
    press(&s, EV_PAD5, 1, 1);
    CHECK(!get(&s, &st, &len));
    /* shift of the start by a press at an off-beat position, quantize on */
    s.pos = 5100;
    press(&s, EV_PAD6, 0, 1);
    CHECK(get(&s, &st, &len) && NEAR(st, 5000, 0.5) && len == 8.0);
    /* a loop made by 4 BEAT is not exited by the lit-pad rule: pad of the same size starts anew */
    press(&s, EV_PAD6, 0, 1);
    CHECK(!get(&s, &st, &len));
    press(&s, EV_LOOP4, 0, 1);
    press(&s, EV_PAD5, 0, 1);
    CHECK(get(&s, &st, &len) && len == 4.0);

    /* HOT CUE mode: a stored list-1 loop in that slot starts from the file; none: nothing */
    sim_init(&s, 5000);
    add_cue(1, 3, 0, 20000, 22000); /* 4 beats */
    add_cue(0, 0, 0, 30000, 31000); /* a memory loop is not a hot cue */
    press(&s, EV_MODE_HOTCUE, 0, 1);
    press(&s, EV_PAD4, 0, 1);
    CHECK(!get(&s, &st, &len));
    press(&s, EV_PAD3, 0, 1);
    CHECK(get(&s, &st, &len) && st == 20000 && len == 4.0);
    /* unknown mode counts as HOT CUE */
    sim_init(&s, 5000);
    add_cue(1, 2, 0, 20000, 21750); /* 3.5 beats: the grid length, quarter beats */
    press(&s, EV_PAD2, 0, 1);
    CHECK(get(&s, &st, &len) && st == 20000 && len == 3.5);
    /* the file's end stays authoritative for counting: head at 21800 is still inside */
    s.pos = 21700;
    s.emu = 1;
    s.es = 20000;
    s.ee = 21750;
    CHECK(run_active(&s, 600));
    /* SLIP LOOP pads start a slip loop (test_loop_slip_press_release) */
    sim_init(&s, 5000);
    press(&s, EV_MODE_SLIPLOOP, 0, 1);
    press(&s, EV_PAD4, 0, 1);
    CHECK(get(&s, &st, &len) && loop_kind(&s.sm) == LOOP_SLIP);
}

static void test_loop_active_loop(void)
{
    sim s;
    double st, len;
    sim_init(&s, 29400);
    add_cue(0, 0, 4, 30000, 32000);
    tick(&s); /* first sample: no previous position yet */
    run(&s, 500);
    CHECK(!get(&s, &st, &len));
    run(&s, 200); /* crosses 30000 while playing */
    CHECK(get(&s, &st, &len) && st == 30000 && len == 4.0);
    /* not on a jump over the start */
    sim_init(&s, 29000);
    add_cue(0, 0, 4, 30000, 32000);
    tick(&s);
    s.pos = 31000;
    loop_observe(&s.sm, s.pos, 1, 0, s.now + 33, &T);
    CHECK(!get(&s, &st, &len));
    /* a loop with another status is not an Active Loop */
    sim_init(&s, 29400);
    add_cue(0, 0, 0, 30000, 32000);
    tick(&s);
    run(&s, 800);
    CHECK(!get(&s, &st, &len));
    /* not while paused */
    sim_init(&s, 29900);
    add_cue(0, 0, 4, 30000, 32000);
    tick(&s);
    s.playing = 0;
    s.pos = 30010;
    tick(&s);
    CHECK(!get(&s, &st, &len));
}

static void test_loop_led_confirms(void)
{
    sim s;
    double st, len;
    /* a stored hot cue loop, no press seen */
    sim_init(&s, 21000);
    add_cue(1, 2, 0, 20000, 24000);
    s.led = 1;
    tick(&s);
    tick(&s);
    CHECK(get(&s, &st, &len) && st == 20000 && len == 8.0);

    /* no stored loop: the first observed wrap gives the length */
    sim_init(&s, 40500);
    s.led = 1;
    s.emu = 1;
    s.es = 40000;
    s.ee = 41000; /* 2 beats */
    tick(&s);
    run(&s, 400);
    CHECK(!get(&s, &st, &len));
    run(&s, 300);
    CHECK(get(&s, &st, &len) && NEAR(st, 40000, 40) && NEAR(len, 2.0, 0.001));
    CHECK(run_active(&s, 3000));

    /* the reader holds the light 600 ms already: when erp_led_loop_active drops, the loop ends
     * at once, so the total is about 600 ms after the last blink, not 1.2 s */
    sim_init(&s, 8100);
    press(&s, EV_LOOP4, -1, 1);
    s.led = 1;
    run(&s, 990); /* the light blinks; the loop is past its start grace */
    CHECK(get(&s, &st, &len));
    s.led = 0; /* the reader's 600 ms hold is over */
    tick(&s);
    tick(&s);
    CHECK(!get(&s, &st, &len));
    /* the exit is not undone by the LED's own lag */
    s.led = 1;
    run(&s, 330);
    CHECK(!get(&s, &st, &len));

    /* a loop made by a press while no LED was ever seen is not ended for lack of it */
    sim_init(&s, 8100);
    press(&s, EV_LOOP4, -1, 1);
    s.emu = 1;
    s.es = 8000;
    s.ee = 10000;
    CHECK(run_active(&s, 3000));
}

static void test_loop_wrap_fallback(void)
{
    sim s;
    double st, len;
    sim_init(&s, 8500);
    s.emu = 1;
    s.es = 8000;
    s.ee = 9000; /* 2 beats */
    tick(&s);
    int wraps_seen = 0;
    double prev = s.pos;
    for (int i = 0; i < 120 && !get(&s, &st, &len); i++) {
        tick(&s);
        if (s.pos < prev) wraps_seen++;
        prev = s.pos;
    }
    CHECK(wraps_seen == 3 && get(&s, &st, &len)); /* no light: three consistent wraps */
    CHECK(NEAR(st, 8000, 40) && NEAR(len, 2.0, 0.001));
    CHECK(run_active(&s, 4000));

    /* two jumps with different lengths are not a loop (hot cue pressed twice) */
    sim_init(&s, 8500);
    tick(&s);
    s.pos = 5000;
    loop_observe(&s.sm, s.pos, 1, 0, s.now += 33, &T);
    s.pos = 5400;
    loop_observe(&s.sm, s.pos, 1, 0, s.now += 33, &T);
    s.pos = 5000 + 20;
    loop_observe(&s.sm, s.pos, 1, 0, s.now += 33, &T);
    CHECK(!get(&s, &st, &len));
    /* a jump forward in between breaks the pair */
    sim_init(&s, 8500);
    s.emu = 1;
    s.es = 8000;
    s.ee = 9000;
    tick(&s);
    run(&s, 600);
    CHECK(!get(&s, &st, &len)); /* one wrap seen */
    s.emu = 0;
    s.pos += 5000;
    loop_observe(&s.sm, s.pos, 1, 0, s.now += 33, &T);
    s.pos = 8000;
    loop_observe(&s.sm, s.pos, 1, 0, s.now += 33, &T);
    CHECK(!get(&s, &st, &len));
}

static void test_loop_exit_fallback(void)
{
    sim s;
    double st, len;
    sim_init(&s, 8000);
    press(&s, EV_LOOP4, -1, 1); /* 8000..10000 */
    tick(&s);
    s.pos = 10100; /* 100 ms past the end: within 1/4 beat (125 ms) */
    loop_observe(&s.sm, s.pos, 1, 0, s.now += 33, &T);
    CHECK(get(&s, &st, &len));
    s.pos = 10200; /* 200 ms past: exit */
    loop_observe(&s.sm, s.pos, 1, 0, s.now += 33, &T);
    CHECK(!get(&s, &st, &len));

    /* before the start by less than a beat stays, by a beat or more exits */
    sim_init(&s, 7700);
    press(&s, EV_LOOP4, -1, 1); /* 7500? nearest beat of 7700 is 7500 */
    CHECK(get(&s, &st, &len) && NEAR(st, 7500, 0.5));
    sim_init(&s, 8000);
    press(&s, EV_LOOP4, -1, 1);
    tick(&s);
    s.pos = 7600;
    loop_observe(&s.sm, s.pos, 1, 0, s.now += 33, &T);
    CHECK(get(&s, &st, &len));
    s.pos = 7400; /* 600 ms before the start: at least 1 beat */
    loop_observe(&s.sm, s.pos, 1, 0, s.now += 33, &T);
    CHECK(!get(&s, &st, &len));
    /* the exit leaves the remembered loop for RELOOP */
    press(&s, EV_RELOOP, -1, 1);
    CHECK(get(&s, &st, &len) && NEAR(st, 8000, 0.5) && len == 4.0);
}

static void test_loop_scratch_not_loop(void)
{
    sim s;
    double st, len;
    sim_init(&s, 20000);
    tick(&s);
    for (int i = 0; i < 80; i++) { /* backward steps of 8..19 ms, repeated */
        s.now += 33;
        s.pos -= 8 + (i % 12);
        loop_observe(&s.sm, s.pos, 1, 0, s.now, &T);
        CHECK(!get(&s, &st, &len));
    }
    /* and the same inside a loop keeps it */
    press(&s, EV_LOOP8, -1, 0);
    for (int i = 0; i < 12; i++) { /* about 120 ms back in all: inside the 1 beat tolerance */
        s.now += 33;
        s.pos -= 8 + (i % 12);
        loop_observe(&s.sm, s.pos, 1, 0, s.now, &T);
        CHECK(get(&s, &st, &len));
    }
}

static void test_loop_hotcue_jump_out_exits(void)
{
    sim s;
    double st, len;
    sim_init(&s, 8100);
    press(&s, EV_LOOP4, -1, 1);
    tick(&s);
    s.pos = 30000;
    loop_observe(&s.sm, s.pos, 1, 0, s.now += 33, &T);
    CHECK(!get(&s, &st, &len));
    sim_init(&s, 8100);
    press(&s, EV_LOOP4, -1, 1);
    tick(&s);
    s.pos = 1000;
    loop_observe(&s.sm, s.pos, 1, 0, s.now += 33, &T);
    CHECK(!get(&s, &st, &len));
}

static void test_loop_pause_keeps(void)
{
    sim s;
    double st, len;
    sim_init(&s, 8500);
    press(&s, EV_LOOP4, -1, 1);
    tick(&s);
    s.playing = 0;
    CHECK(run_active(&s, 5000));
    s.pos = 15000; /* moved while paused (jog): no exit check without playback */
    CHECK(run_active(&s, 500));
    CHECK(get(&s, &st, &len) && NEAR(st, 8500, 0.5));
    /* paused with the jog crossing the loop start backward: head to the end, loop stays */
    sim_init(&s, 8010);
    press(&s, EV_LOOP4, -1, 1);
    tick(&s);
    s.playing = 0;
    tick(&s);
    s.pos = 9990;
    CHECK(run_active(&s, 200));
}

static void test_loop_beatjump_moves_loop(void)
{
    sim s;
    double st, len;
    /* BEAT JUMP + button, quantize off: the jump comes at once */
    sim_init(&s, 8200);
    press(&s, EV_LOOP4, -1, 0); /* start 8200 */
    s.emu = 1;
    s.es = 8200;
    s.ee = 10200;
    tick(&s);
    press(&s, EV_JUMP_PLUS, -1, 0);
    s.pos += 7680;
    s.es += 7680;
    s.ee += 7680;
    tick(&s);
    CHECK(get(&s, &st, &len) && NEAR(st, 8200 + 7680, 2) && len == 4.0);
    CHECK(run_active(&s, 3000)); /* keeps wrapping at the new place */
    CHECK(get(&s, &st, &len) && NEAR(st, 8200 + 7680, 2));
    /* BEAT JUMP -: back */
    press(&s, EV_JUMP_MINUS, -1, 0);
    s.pos -= 7680;
    s.es -= 7680;
    s.ee -= 7680;
    tick(&s);
    CHECK(get(&s, &st, &len) && NEAR(st, 8200, 2));
    CHECK(run_active(&s, 3000));

    /* quantize on: the jump comes up to a beat after the press (here 447 ms), pad 8 = +4 beats */
    sim_init(&s, 8000);
    press(&s, EV_LOOP8, -1, 1);
    s.emu = 1;
    s.es = 8000;
    s.ee = 12000;
    tick(&s);
    press(&s, EV_MODE_BEATJUMP, -1, 1);
    press(&s, EV_PAD8, -1, 1);
    run(&s, 400);
    s.pos += 2000;
    s.es += 2000;
    s.ee += 2000;
    tick(&s);
    CHECK(get(&s, &st, &len) && NEAR(st, 10000, 2) && len == 8.0);
    CHECK(run_active(&s, 2000));
    /* the head can also land beyond the old end: it is the loop that moved */
    press(&s, EV_PAD1, -1, 0); /* -1/2 beat */
    s.pos -= 250;
    s.es -= 250;
    s.ee -= 250;
    tick(&s);
    CHECK(get(&s, &st, &len) && NEAR(st, 9750, 3));

    /* a jump after the window is not a loop move: the exit fallback ends the loop */
    sim_init(&s, 8000);
    press(&s, EV_LOOP4, -1, 0);
    tick(&s);
    press(&s, EV_JUMP_PLUS, -1, 0);
    run(&s, 330); /* 300 ms window over */
    s.pos += 7680;
    loop_observe(&s.sm, s.pos, 1, 0, s.now += 33, &T);
    CHECK(!get(&s, &st, &len));
}

static void test_beatjump_no_loop(void)
{
    sim s;
    double st, len;
    sim_init(&s, 8200);
    tick(&s);
    press(&s, EV_JUMP_PLUS, -1, 1);
    s.pos += 7680;
    tick(&s);
    CHECK(!get(&s, &st, &len));
    run(&s, 3000);
    CHECK(!get(&s, &st, &len));
    press(&s, EV_MODE_BEATJUMP, -1, 1);
    press(&s, EV_PAD3, -1, 1);
    s.pos -= 481;
    tick(&s);
    run(&s, 1000);
    CHECK(!get(&s, &st, &len));
    /* an old press does not move a loop that starts later */
    press(&s, EV_JUMP_MINUS, -1, 0);
    run(&s, 1000);
    press(&s, EV_LOOP4, -1, 0);
    s.pos += 5000;
    loop_observe(&s.sm, s.pos, 1, 0, s.now += 33, &T);
    CHECK(!get(&s, &st, &len));
}

static void test_jog_nudge_no_effect(void)
{
    sim s;
    double st, len;
    sim_init(&s, 20000);
    tick(&s);
    static const double steps[] = { -40, 25, -30, 45, -49, 10, 49, -20 };
    for (int i = 0; i < 40; i++) {
        s.now += 33;
        s.pos += steps[i % 8];
        loop_observe(&s.sm, s.pos, 1, 0, s.now, &T);
        CHECK(!get(&s, &st, &len));
    }
    press(&s, EV_LOOP8, -1, 0); /* start at the current position */
    double a = s.pos;
    for (int i = 0; i < 40; i++) {
        s.now += 33;
        s.pos += steps[i % 8];
        if (s.pos < a) s.pos = a + 5;
        loop_observe(&s.sm, s.pos, 1, 0, s.now, &T);
        CHECK(get(&s, &st, &len));
    }
    /* jog touch (playing 0) in a loop: backward steps of ~50 ms, wrap to the loop end */
    sim_init(&s, 20000);
    press(&s, EV_LOOP4, -1, 0);
    s.playing = 0;
    tick(&s);
    for (int i = 0; i < 30; i++) {
        s.now += 41;
        s.pos -= 50;
        if (s.pos < 20000) s.pos += 2000;
        loop_observe(&s.sm, s.pos, 0, 0, s.now, &T);
        CHECK(get(&s, &st, &len) && NEAR(st, 20000, 0.5));
    }
}

static void test_loop_halve_double_no_flicker(void)
{
    sim s;
    double st, len;
    sim_init(&s, 8000);
    press(&s, EV_LOOP8, -1, 1);
    s.emu = 1;
    s.es = 8000;
    s.ee = 12000;
    tick(&s);
    CHECK(run_active(&s, 1000));
    /* halve with the head in the first half: the deck's loop is now 2 s */
    press(&s, EV_LOOP4, -1, 1);
    CHECK(get(&s, &st, &len) && len == 4.0);
    s.ee = 10000;
    CHECK(run_active(&s, 3000));
    press(&s, EV_LOOP4, -1, 1);
    s.ee = 9000;
    CHECK(run_active(&s, 3000));
    press(&s, EV_LOOP8, -1, 1);
    s.ee = 10000;
    CHECK(run_active(&s, 3000));
    CHECK(get(&s, &st, &len) && len == 4.0 && NEAR(st, 8000, 0.5));

    /* halve with the head in the second half: the deck wraps to the start at once; our loop
     * changes when we see that wrap, never ends */
    sim_init(&s, 8000);
    press(&s, EV_LOOP8, -1, 1);
    s.emu = 1;
    s.es = 8000;
    s.ee = 12000;
    tick(&s);
    run(&s, 2640); /* head at ~11 s */
    press(&s, EV_LOOP4, -1, 1);
    CHECK(get(&s, &st, &len) && len == 8.0); /* not yet: the deck may ignore it */
    s.ee = 10000;
    s.pos = 8000 + 20; /* the deck wrapped at once */
    loop_observe(&s.sm, s.pos, 1, 0, s.now += 33, &T);
    CHECK(get(&s, &st, &len) && len == 4.0);
    s.pos += 33;
    loop_observe(&s.sm, s.pos, 1, 0, s.now += 33, &T);
    CHECK(get(&s, &st, &len) && len == 4.0);

    /* the deck ignored it: the loop keeps its length (the pending halving lapses) */
    sim_init(&s, 8000);
    press(&s, EV_LOOP8, -1, 1);
    s.emu = 1;
    s.es = 8000;
    s.ee = 12000;
    tick(&s);
    run(&s, 2640);
    press(&s, EV_LOOP4, -1, 1);
    CHECK(run_active(&s, 4000));
    CHECK(get(&s, &st, &len) && len == 8.0);
}

static void test_loop_short_stays(void)
{
    sim s;
    double st, len;
    sim_init(&s, 5100);
    press(&s, EV_MODE_BEATLOOP, 0, 1);
    press(&s, EV_PAD1, 0, 1); /* 1/4 beat = 125 ms */
    CHECK(get(&s, &st, &len) && len == 0.25 && NEAR(st, 5000, 0.5));
    s.emu = 1;
    s.es = 5000;
    s.ee = 5125;
    tick(&s);
    CHECK(run_active(&s, 5000));
    CHECK(get(&s, &st, &len) && len == 0.25 && NEAR(st, 5000, 0.5));
}

/* ---- fix round 1 ---- */

static void reloop_setup(sim *s, int quantize)
{
    sim_init(s, 8000);
    press(s, EV_LOOP4, -1, quantize); /* 8000..10000 */
    s->emu = 1;
    s->es = 8000;
    s->ee = 10000;
    tick(s);
    press(s, EV_RELOOP, -1, quantize); /* exit */
    s->emu = 0;
    run(s, 2500); /* the head plays on, well past the end */
}

static void test_loop_reloop_from_outside(void)
{
    sim s;
    double st, len;
    /* quantize on: the deck re-enters at the next beat, up to ~500 ms after the press */
    reloop_setup(&s, 1);
    CHECK(!get(&s, &st, &len));
    press(&s, EV_RELOOP, -1, 1);
    CHECK(get(&s, &st, &len));
    int ok = 1;
    for (int i = 0; i < 18; i++) { /* 600 ms with the head still past the end */
        tick(&s);
        if (!get(&s, &st, &len)) ok = 0;
    }
    CHECK(ok);
    s.pos = 8000; /* the jump back to the start */
    s.es = 8000;
    s.ee = 10000;
    s.emu = 1;
    loop_observe(&s.sm, s.pos, 1, 0, s.now += 33, &T);
    CHECK(get(&s, &st, &len) && NEAR(st, 8000, 0.5) && len == 4.0);
    CHECK(run_active(&s, 5000)); /* and it keeps looping, start and length unchanged */
    CHECK(get(&s, &st, &len) && NEAR(st, 8000, 0.5) && len == 4.0);

    /* quantize off: the jump comes at once */
    reloop_setup(&s, 0);
    press(&s, EV_RELOOP, -1, 0);
    s.pos = 8000;
    s.emu = 1;
    loop_observe(&s.sm, s.pos, 1, 0, s.now += 33, &T);
    CHECK(get(&s, &st, &len) && NEAR(st, 8000, 0.5) && len == 4.0);
    CHECK(run_active(&s, 5000));
    CHECK(get(&s, &st, &len) && NEAR(st, 8000, 0.5) && len == 4.0);

    /* if the deck never re-enters, the fallback ends the loop after the wait */
    reloop_setup(&s, 0);
    press(&s, EV_RELOOP, -1, 0);
    run(&s, 330);
    run(&s, 330);
    CHECK(!get(&s, &st, &len));
}

static void test_loop_stored_lengths(void)
{
    sim s;
    double st, len;
    static const double beats[3] = { 3, 0.75, 1.5 };
    for (int i = 0; i < 3; i++) {
        sim_init(&s, 5000);
        add_cue(1, 1, 0, 20000, 20000 + 500.0 * beats[i]);
        press(&s, EV_PAD1, 0, 1);
        CHECK(get(&s, &st, &len) && st == 20000 && len == beats[i]);
        /* a later halve/double starts from the right length */
        s.pos = 20000;
        press(&s, EV_LOOP8, -1, 1);
        CHECK(get(&s, &st, &len) && len == beats[i] * 2);
        press(&s, EV_LOOP4, -1, 1);
        press(&s, EV_LOOP4, -1, 1);
        CHECK(get(&s, &st, &len) && len == beats[i] / 2);
    }
    /* the LED-confirmed stored loop and an Active Loop too */
    sim_init(&s, 21000);
    add_cue(1, 2, 0, 20000, 21500); /* 3 beats */
    s.led = 1;
    tick(&s);
    tick(&s);
    CHECK(get(&s, &st, &len) && len == 3.0);
    sim_init(&s, 29900);
    add_cue(0, 0, 4, 30000, 30750); /* 1.5 beats */
    tick(&s);
    run(&s, 200);
    CHECK(get(&s, &st, &len) && len == 1.5);
}

static void test_loop_scratch_stroke_not_loop(void)
{
    sim s;
    double st, len;
    /* positions 20000, 20040, 20080, 20000, ... at 30 Hz, playing */
    sim_init(&s, 20000);
    tick(&s);
    for (int i = 0; i < 300; i++) {
        s.now += 33;
        s.pos = 20000 + 40.0 * (i % 3);
        loop_observe(&s.sm, s.pos, 1, 0, s.now, &T);
        CHECK(!get(&s, &st, &len));
    }
    /* with a working light (seen earlier, now not active) the playhead alone never starts one */
    sim_init(&s, 20000);
    s.led = 1;
    tick(&s);
    s.led = 0;
    for (int i = 0; i < 300; i++) {
        s.now += 33;
        s.pos = 20000 + 40.0 * (i % 3);
        loop_observe(&s.sm, s.pos, 1, 0, s.now, &T);
        CHECK(!get(&s, &st, &len));
    }
    /* a longer stroke with equal wraps and no light: still needs three wraps */
    sim_init(&s, 20000);
    s.emu = 1;
    s.es = 20000;
    s.ee = 20400; /* 0.8 beat */
    tick(&s);
    run(&s, 700);
    CHECK(!get(&s, &st, &len));
}

static void test_loop_real_loops_caught(void)
{
    sim s;
    double st, len;
    /* with the light: the first wrap decides (1/4 beat and 4 beats) */
    sim_init(&s, 40050);
    s.led = 1;
    s.emu = 1;
    s.es = 40000;
    s.ee = 40125;
    tick(&s);
    run(&s, 400);
    CHECK(get(&s, &st, &len) && NEAR(len, 0.25, 0.001) && NEAR(st, 40000, 40));
    sim_init(&s, 40500);
    s.led = 1;
    s.emu = 1;
    s.es = 40000;
    s.ee = 42000;
    tick(&s);
    run(&s, 2500);
    CHECK(get(&s, &st, &len) && NEAR(len, 4.0, 0.001) && NEAR(st, 40000, 40));
    /* without the light (never seen): after three equal wraps */
    sim_init(&s, 40050);
    s.emu = 1;
    s.es = 40000;
    s.ee = 40125;
    tick(&s);
    run(&s, 700);
    CHECK(get(&s, &st, &len) && NEAR(len, 0.25, 0.001));
    sim_init(&s, 40500);
    s.emu = 1;
    s.es = 40000;
    s.ee = 42000;
    tick(&s);
    run(&s, 2000 * 2 + 1000);
    CHECK(!get(&s, &st, &len)); /* two wraps only */
    run(&s, 2000);
    CHECK(get(&s, &st, &len) && NEAR(len, 4.0, 0.001) && NEAR(st, 40000, 40));
}

static void test_loop_led_exit_latency(void)
{
    sim s;
    double st, len;
    sim_init(&s, 8100);
    press(&s, EV_LOOP4, -1, 1);
    s.led = 1;
    run(&s, 700);
    s.led = 0;
    int ticks = 0;
    while (get(&s, &st, &len) && ticks < 100) {
        tick(&s);
        ticks++;
    }
    CHECK(ticks <= 3); /* the reader's own 600 ms is the only delay */
}

/* ---- Task 6b: slip loops and loop kinds ---- */

static void test_loop_normal_kind(void)
{
    sim s;
    double st, len;
    sim_init(&s, 5000);
    CHECK(loop_kind(&s.sm) == LOOP_NONE);
    press(&s, EV_LOOP4, -1, 1);
    CHECK(loop_kind(&s.sm) == LOOP_NORMAL && get(&s, &st, &len));
    double p0;
    uint32_t t0;
    CHECK(!loop_slip_origin(&s.sm, &p0, &t0));
    press(&s, EV_PAD1, -1, 1); /* HOT CUE mode: no stored loop, nothing */
    press(&s, EV_MODE_BEATLOOP, 0, 1);
    press(&s, EV_RELOOP, -1, 1);
    CHECK(loop_kind(&s.sm) == LOOP_NONE);
    press(&s, EV_PAD3, 0, 1);
    CHECK(loop_kind(&s.sm) == LOOP_NORMAL);
}

static void slip_down(sim *s, int pad)
{
    press(s, EV_MODE_SLIPLOOP, -1, 1);
    press(s, EV_PAD1 + pad - 1, -1, 1);
}

static void test_loop_slip_press_release(void)
{
    sim s;
    double st, len, p0 = 0;
    uint32_t t0 = 0;
    sim_init(&s, 10000);
    tick(&s);
    double press_pos = s.pos;
    uint32_t press_now = s.now;
    slip_down(&s, 4);
    CHECK(loop_kind(&s.sm) == LOOP_SLIP && get(&s, &st, &len) && NEAR(st, 10000, 0.5));
    CHECK(loop_slip_origin(&s.sm, &p0, &t0) && p0 == press_pos && t0 == press_now);
    /* no wrap yet: the playhead running on does not end it */
    CHECK(run_active(&s, 600));
    CHECK(loop_kind(&s.sm) == LOOP_SLIP);
    /* another pad's release does not end it */
    press(&s, EV_PAD_UP1, -1, 1);
    CHECK(loop_kind(&s.sm) == LOOP_SLIP);
    press(&s, EV_PAD_UP4, -1, 1);
    CHECK(loop_kind(&s.sm) == LOOP_NONE && !get(&s, &st, &len));
    CHECK(!loop_slip_origin(&s.sm, &p0, &t0));

    /* the length comes from the first observed wrap (here 3/4 beat) */
    sim_init(&s, 10000);
    tick(&s);
    press_pos = s.pos;
    slip_down(&s, 4);
    s.emu = 1;
    s.es = 10000;
    s.ee = 10375;
    run(&s, 500);
    CHECK(loop_kind(&s.sm) == LOOP_SLIP && get(&s, &st, &len) && NEAR(len, 0.75, 0.001) && NEAR(st, 10000, 1));
    CHECK(run_active(&s, 3000));
    CHECK(loop_slip_origin(&s.sm, &p0, &t0) && p0 == press_pos); /* the origin stays the press */
    press(&s, EV_PAD_UP4, -1, 1);
    CHECK(loop_kind(&s.sm) == LOOP_NONE);
}

static void test_loop_slip_shadow_jump(void)
{
    sim s;
    double st, len;
    /* release, then the forward jump to the shadow: no new loop */
    sim_init(&s, 10000);
    tick(&s);
    slip_down(&s, 4);
    s.emu = 1;
    s.es = 10000;
    s.ee = 10250;
    run(&s, 3000);
    press(&s, EV_PAD_UP4, -1, 1);
    CHECK(!get(&s, &st, &len));
    s.emu = 0;
    s.pos += 2881;
    loop_observe(&s.sm, s.pos, 1, 0, s.now += 33, &T);
    CHECK(!get(&s, &st, &len));
    CHECK(loop_kind(&s.sm) == LOOP_NONE);
    run(&s, 3000);
    CHECK(!get(&s, &st, &len));
    /* the jump seen before the release event: the slip loop ends on it, the release is a no-op */
    sim_init(&s, 10000);
    tick(&s);
    slip_down(&s, 4);
    s.emu = 1;
    s.es = 10000;
    s.ee = 10250;
    run(&s, 3000);
    s.emu = 0;
    s.pos += 2881;
    loop_observe(&s.sm, s.pos, 1, 0, s.now += 33, &T);
    CHECK(!get(&s, &st, &len));
    press(&s, EV_PAD_UP4, -1, 1);
    CHECK(!get(&s, &st, &len));
    run(&s, 1000);
    CHECK(!get(&s, &st, &len));
    /* the jump before the first wrap (loop never seen to wrap) also ends it */
    sim_init(&s, 10000);
    tick(&s);
    slip_down(&s, 2);
    s.pos += 2881;
    loop_observe(&s.sm, s.pos, 1, 0, s.now += 33, &T);
    CHECK(!get(&s, &st, &len));
    /* the loop light dropping ends a slip loop as well */
    sim_init(&s, 10000);
    s.led = 1;
    tick(&s);
    slip_down(&s, 4);
    s.emu = 1;
    s.es = 10000;
    s.ee = 10250;
    run(&s, 990);
    CHECK(loop_kind(&s.sm) == LOOP_SLIP);
    s.led = 0;
    run(&s, 66);
    CHECK(loop_kind(&s.sm) == LOOP_NONE);
}

static void test_loop_slip_keeps_reloop_memory(void)
{
    sim s;
    double st, len;
    /* a normal 4-beat loop, then a slip press and release (with a first wrap): RELOOP gives the
     * normal loop back */
    sim_init(&s, 10000);
    press(&s, EV_LOOP4, -1, 1); /* 10000, 4 beats */
    tick(&s);
    press(&s, EV_RELOOP, -1, 1); /* exit; remembered */
    s.pos = 10500;
    tick(&s);
    slip_down(&s, 4);
    s.emu = 1;
    s.es = 10500;
    s.ee = 10750;
    run(&s, 600); /* the first wrap sets the slip length */
    CHECK(loop_kind(&s.sm) == LOOP_SLIP);
    press(&s, EV_PAD_UP4, -1, 1);
    CHECK(loop_kind(&s.sm) == LOOP_NONE);
    s.emu = 0;
    press(&s, EV_RELOOP, -1, 1);
    CHECK(loop_kind(&s.sm) == LOOP_NORMAL && get(&s, &st, &len) && NEAR(st, 10000, 0.5) && len == 4.0);
}

/* ---- Task 12 anomaly: 4 BEAT with the head behind the new end ---- */

/* The deck after a 4 BEAT that halves a 4-beat loop (8000..10000) while the head is past the new
 * end (9000). The emulator was measured once (probe-capture.txt 2496952, a 2-beat loop halved
 * with the head 1.5 beats in): no jump at the press, the head plays on to the OLD end, wraps by
 * the OLD length, then loops at the new length. A press far behind the head was ignored (probe
 * Q4, 64 beats); the jumps at the press are unmeasured for 4 BEAT. */
enum { DK_OLD_END, DK_IGNORES, DK_TO_START, DK_BACK_NEW_LEN, DK_COUNT };

/* 1 when loopsm ends with the deck's length: 2 beats from the deck's first wrap at the new
 * length on (the halving is seen by then), 4 beats when the deck ignored the press */
static int halve_past_new_end(int model, double phase)
{
    sim s;
    double st, len;
    int ok = 1;
    sim_init(&s, 8000);
    press(&s, EV_LOOP4, -1, 1); /* 8000..10000 */
    s.emu = 1;
    s.es = 8000;
    s.ee = 10000;
    tick(&s);
    run(&s, 2000); /* one wrap: confirmed */
    double target = 8000 + phase * 500;
    while (s.pos + 33 < target) tick(&s);
    s.pos = target; /* a short forward step: no jump */
    loop_observe(&s.sm, s.pos, 1, 0, s.now += 33, &T);
    press(&s, EV_LOOP4, -1, 1);
    if (!(get(&s, &st, &len) && len == 4.0)) ok = 0; /* not yet: the deck may ignore it */
    if (model == DK_TO_START || model == DK_BACK_NEW_LEN) { /* the deck acts 39 ms after the press */
        s.ee = 9000;
        s.pos = model == DK_TO_START ? 8000 : s.pos + 33 - 1000;
        loop_observe(&s.sm, s.pos, 1, 0, s.now += 33, &T);
    }
    if (model == DK_IGNORES) {
        if (!run_active(&s, 6000)) ok = 0;
        return ok && get(&s, &st, &len) && len == 4.0;
    }
    int new_wraps = 0;
    for (int i = 0; i < 200 && new_wraps < 1; i++) {
        double before = s.pos;
        int at_new = s.ee == 9000;
        tick(&s);
        if (s.pos < before) {
            if (at_new) new_wraps++;
            else s.ee = 9000; /* the wrap at the old end: the new length from here */
        }
        if (!get(&s, &st, &len)) ok = 0;
    }
    if (!(new_wraps == 1 && get(&s, &st, &len) && len == 2.0 && NEAR(st, 8000, 0.5))) ok = 0;
    if (!run_active(&s, 3000)) ok = 0;
    return ok && get(&s, &st, &len) && len == 2.0;
}

static void test_loop_halve_past_new_end(void)
{
    static const char *const name[DK_COUNT] = { "plays on to the old end", "ignores it", "jumps to the start",
                                                "jumps back by the new length" };
    for (int m = 0; m < DK_COUNT; m++) {
        int bad = 0, runs = 0;
        double lo = 0, hi = 0;
        for (double ph = 2.01; ph < 4.0; ph += 0.02) {
            runs++;
            if (!halve_past_new_end(m, ph)) {
                if (!bad) lo = ph;
                hi = ph;
                bad++;
            }
        }
        if (bad)
            fprintf(stderr, "  halving behind the head, deck %s: %d of %d phases wrong (%.2f..%.2f)\n",
                    name[m], bad, runs, lo, hi);
        CHECK(bad == 0);
    }
}

/* A 4-beat loop (8000..10000), confirmed, with a halving parked at phase 2.5 (head past the
 * new end 9000). The emulated deck keeps looping 4 beats: it ignored the press. */
static void parked_ignored_setup(sim *s)
{
    sim_init(s, 8000);
    press(s, EV_LOOP4, -1, 1);
    s->emu = 1;
    s->es = 8000;
    s->ee = 10000;
    tick(s);
    run(s, 2000);
    while (s->pos + 33 < 9250) tick(s);
    s->pos = 9250;
    loop_observe(&s->sm, s->pos, 1, 0, s->now += 33, &T);
    press(s, EV_LOOP4, -1, 1);
}

/* Task 12c review: the deck ignored the halving, two 4-beat wraps prove it; a later hot cue at
 * the loop start pressed with the head at the new end (a jump of exactly the parked length)
 * must not apply the old halving, and the loop must not end. */
static void test_loop_parked_ignored_then_hotcue(void)
{
    sim s;
    double st, len;
    parked_ignored_setup(&s);
    CHECK(run_active(&s, 4100)); /* two wraps at the old length */
    while (!(s.pos >= 8990 && s.pos < 9023)) tick(&s);
    s.pos = 8000; /* hot cue at the loop start */
    loop_observe(&s.sm, s.pos, 1, 0, s.now += 33, &T);
    CHECK(get(&s, &st, &len) && len == 4.0);
    CHECK(run_active(&s, 3000));
    CHECK(get(&s, &st, &len) && len == 4.0 && NEAR(st, 8000, 0.5));
}

/* After PEND_MS a parked halving applies only on a wrap of the parked length: a jump to the
 * start of any other length leaves the loop as it is. */
static void test_loop_parked_other_length_jump(void)
{
    sim s;
    double st, len;
    parked_ignored_setup(&s);
    run(&s, 400); /* past PEND_MS, head at about phase 3.3, before the old end */
    CHECK(s.pos < 9990);
    s.pos = 8000; /* hot cue at the loop start: a jump of about 3.3 beats */
    loop_observe(&s.sm, s.pos, 1, 0, s.now += 33, &T);
    CHECK(get(&s, &st, &len) && len == 4.0);
    CHECK(run_active(&s, 3000));
    CHECK(get(&s, &st, &len) && len == 4.0);
}

/* A re-park starts its own count: the first park (ignored) saw one old wrap, the DJ presses
 * 4 BEAT again past the new end, this time the deck plays on to the old end and then loops
 * 2 beats. The old-end wrap must not clear the new park. */
static void test_loop_repark_resets_count(void)
{
    sim s;
    double st, len;
    parked_ignored_setup(&s);
    double before;
    do { /* one wrap at the old length: the deck ignored the first press */
        before = s.pos;
        tick(&s);
    } while (s.pos >= before);
    while (s.pos + 33 < 9250) tick(&s);
    s.pos = 9250;
    loop_observe(&s.sm, s.pos, 1, 0, s.now += 33, &T);
    press(&s, EV_LOOP4, -1, 1); /* parked again */
    int new_wraps = 0;
    for (int i = 0; i < 200 && new_wraps < 1; i++) {
        before = s.pos;
        int at_new = s.ee == 9000;
        tick(&s);
        if (s.pos < before) {
            if (at_new) new_wraps++;
            else s.ee = 9000; /* the old-end wrap, then 2 beats */
        }
    }
    CHECK(new_wraps == 1 && get(&s, &st, &len) && len == 2.0 && NEAR(st, 8000, 0.5));
}

int main(void)
{
    test_loop_repark_resets_count();
    test_loop_parked_ignored_then_hotcue();
    test_loop_parked_other_length_jump();
    test_loop_buttons();
    test_loop_pads();
    test_loop_active_loop();
    test_loop_led_confirms();
    test_loop_wrap_fallback();
    test_loop_exit_fallback();
    test_loop_scratch_not_loop();
    test_loop_hotcue_jump_out_exits();
    test_loop_pause_keeps();
    test_loop_beatjump_moves_loop();
    test_beatjump_no_loop();
    test_jog_nudge_no_effect();
    test_loop_halve_double_no_flicker();
    test_loop_short_stays();
    test_loop_reloop_from_outside();
    test_loop_stored_lengths();
    test_loop_scratch_stroke_not_loop();
    test_loop_real_loops_caught();
    test_loop_led_exit_latency();
    test_loop_normal_kind();
    test_loop_slip_press_release();
    test_loop_slip_shadow_jump();
    test_loop_slip_keeps_reloop_memory();
    test_loop_halve_past_new_end();
    if (fails) {
        fprintf(stderr, "test_loopsm: %d failures\n", fails);
        return 1;
    }
    printf("test_loopsm: ok\n");
    return 0;
}
