/* SPDX-License-Identifier: GPL-3.0-only
 * Unit tests for deckjump.c: captured deck objects, the jump call and the self-check, against a
 * fake call function. */
#include <math.h>
#include <pthread.h>
#include <stdatomic.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <time.h>

#include "deckjump.h"
#include "hotcue.h"
#include "tunables.h"

static int fails;
#define CHECK(c)                                                                  \
    do {                                                                          \
        if (!(c)) {                                                               \
            fprintf(stderr, "%s:%d: CHECK(%s) failed\n", __FILE__, __LINE__, #c); \
            fails++;                                                              \
        }                                                                         \
    } while (0)

typedef struct {
    uintptr_t vt; /* first word: FW_FACADE_VT for a valid facade */
    int pad;
} facade_t;

static facade_t fac[4];

typedef struct {
    void *self;
    uint32_t beat;
    int dir, pause;
} rec_t;
static rec_t rec[16];
static int nrec;

static void fake_call(void *self, uint32_t beat, int dir, int pause)
{
    if (nrec < 16)
        rec[nrec] = (rec_t){ self, beat, dir, pause };
    nrec++;
}

/* the deck world the worker sees */
static double pos[PJ_DECKS], bpm[PJ_DECKS];
static int playing[PJ_DECKS];
static uint32_t cid[PJ_DECKS];

/* F1: dj_request stamps a request with its own clock; the tests drive that clock from the request's time argument. */
static uint32_t g_clk;
static uint32_t fake_clock(void)
{
    return g_clk;
}
static int rq(int deck, const jump_req *r, uint32_t now_ms)
{
    g_clk = now_ms;
    return dj_request(deck, r, now_ms);
}

static void setup(void)
{
    nrec = 0;
    dj_init(fake_call);
    dj_set_clock(fake_clock);
    for (int i = 0; i < 4; i++) {
        fac[i].vt = FW_FACADE_VT;
        dj_captured(i, &fac[i]);
    }
    for (int i = 0; i < PJ_DECKS; i++) {
        pos[i] = 100.0;
        bpm[i] = 120.0;
        playing[i] = 0;
        cid[i] = 7;
    }
}

static int evs[PJ_DECKS]; /* the verdicts of the last work() */
static int work(uint32_t now)
{
    return dj_work(pos, bpm, playing, cid, now, evs);
}
/* F1: a timed call needs the playing deck's position to be moving. work_mv is work() for a deck the test has put at its
 * position by assignment: a look 1 ms of track earlier comes first, so the look at the position itself is a playback
 * step. (A test that wants a standing or a jumping deck uses work().) */
static int work_mv(uint32_t now)
{
    double keep[PJ_DECKS];
    int evk[PJ_DECKS];
    for (int d = 0; d < PJ_DECKS; d++) {
        keep[d] = pos[d];
        if (playing[d]) pos[d] -= 0.001;
    }
    dj_work(pos, bpm, playing, cid, now, evk);
    memcpy(pos, keep, sizeof pos);
    return work(now);
}

/* A request on a grid of grid_bpm beats a minute at playback rate 1: what do_jump fills from the PQTZ. */
static jump_req reqg(double delta, int n, double grid_bpm)
{
    jump_req r = { 0 };
    r.n = n;
    r.dir = delta < 0 ? JUMP_REV : JUMP_FWD;
    r.beat[0] = jump_beat(22, 1);
    r.beat[1] = n == 2 ? jump_beat(400, 1000) : 0;
    r.delta_beats = delta;
    r.spb_s = 60.0 / grid_bpm;
    r.delta_s = delta * r.spb_s;
    r.rate = 1.0;
    for (int i = 0; i < PJ_DECKS; i++) {
        r.other_rate[i] = NAN; /* not known */
        r.other_spb_s[i] = NAN;
    }
    return r;
}

static jump_req req2(double delta, int n)
{
    return reqg(delta, n, 120.0);
}

/* A Kaarving request: 480 ms beats (125 BPM grid), live tempo bpm_live, so rate = bpm_live / 125. */
static jump_req reqk(double beats, double bpm_live)
{
    jump_req r = reqg(beats, 1, 125.0);
    r.beat[0] = jump_beat((unsigned)fabs(beats), 1);
    r.rate = bpm_live / 125.0;
    return r;
}

static void test_not_captured(void)
{
    nrec = 0;
    dj_init(fake_call);
    dj_set_clock(fake_clock);
    jump_req r = req2(22.0, 1);
    CHECK(dj_state(0) == DJ_OFF_NOT_CAPTURED);
    CHECK(dj_state(1) == DJ_OFF_NOT_CAPTURED);
    CHECK(rq(0, &r, 1000) == 0);
    double p[PJ_DECKS] = { 100, 100, 100, 100 }, b[PJ_DECKS] = { 120, 120, 120, 120 };
    int pl[PJ_DECKS] = { 0, 0, 0, 0 };
    uint32_t c[PJ_DECKS] = { 1, 1, 1, 1 };
    CHECK(dj_work(p, b, pl, c, 1001, NULL) == 0);
    CHECK(nrec == 0);
    dj_captured(0, &fac[0]);
    CHECK(dj_state(0) == DJ_OFF_NOT_CAPTURED); /* F6: an object that is not a facade (the zeroed fac[0]) is not ready */
    fac[0].vt = FW_FACADE_VT;
    CHECK(dj_state(0) == DJ_OFF_NONE);
    CHECK(dj_state(1) == DJ_OFF_NOT_CAPTURED);
    dj_captured(0, NULL);
    CHECK(dj_state(0) == DJ_OFF_NOT_CAPTURED);
    dj_captured(7, &fac[0]); /* out of range: ignored */
    dj_captured(-1, &fac[0]);
    dj_captured(4, &fac[0]);
    CHECK(dj_state(0) == DJ_OFF_NOT_CAPTURED);
    CHECK(dj_state(1) == DJ_OFF_NOT_CAPTURED);
    /* ids 2 and 3 are decks 3 and 4: they jump like the others, once captured */
    CHECK(dj_state(2) == DJ_OFF_NOT_CAPTURED && dj_state(3) == DJ_OFF_NOT_CAPTURED);
    CHECK(dj_state(4) == DJ_OFF_NOT_CAPTURED && dj_state(-1) == DJ_OFF_NOT_CAPTURED); /* not decks */
    fac[2].vt = fac[3].vt = FW_FACADE_VT;
    dj_captured(2, &fac[2]);
    dj_captured(3, &fac[3]);
    CHECK(dj_state(2) == DJ_OFF_NONE && dj_state(3) == DJ_OFF_NONE);
    CHECK(dj_state(0) == DJ_OFF_NOT_CAPTURED);
    CHECK(rq(4, &r, 1000) == 0 && rq(-1, &r, 1000) == 0);
    CHECK(rq(3, &r, 1000) > 0);
    for (int i = 0; i < PJ_DECKS; i++) {
        pos[i] = 100.0;
        bpm[i] = 120.0;
        cid[i] = 1; /* as the dj_work call above saw them */
    }
    work(1001);
    CHECK(nrec == 1 && rec[0].self == &fac[3]);
}

static void test_misses(void)
{
    jump_req r = req2(22.0, 1); /* 11 s at 120 BPM */
    /* paused, nothing moved after the window: 2 once, jumping stays on, a later request works */
    setup();
    CHECK(rq(0, &r, 1000) > 0);
    work(1000);
    CHECK(work(1499) == 0);
    CHECK(work(1500) == 2);
    CHECK(work(1501) == 0);
    CHECK(dj_state(0) == DJ_OFF_NONE && dj_state(1) == DJ_OFF_NONE);
    CHECK(nrec == 1); /* no corrective call for a miss */
    CHECK(rq(0, &r, 1600) > 0);

    /* playing: the deck only advanced normally */
    setup();
    playing[0] = playing[1] = 1;
    CHECK(rq(0, &r, 1000) > 0);
    work(1000);
    pos[0] = pos[1] = 101.0;
    CHECK(work(2000) == 2);
    CHECK(dj_state(0) == DJ_OFF_NONE);

    /* three in a row: the third is a failure */
    setup();
    uint32_t t = 1000;
    for (int i = 0; i < 3; i++) {
        CHECK(rq(i % 2, &r, t) > 0);
        work(t);
        CHECK(work(t + 500) == (i < 2 ? 2 : 1));
        t += 1000;
    }
    CHECK(dj_state(0) == DJ_OFF_FAILED && dj_state(1) == DJ_OFF_FAILED);
    CHECK(rq(0, &r, t) == 0);
    dj_rearm();
    CHECK(rq(0, &r, t) > 0);
    work(t);
    CHECK(work(t + 500) == 2); /* the counter was reset by dj_rearm */

    /* miss, pass, miss, miss: still on */
    setup();
    t = 1000;
    CHECK(rq(0, &r, t) > 0);
    work(t);
    CHECK(work(t + 500) == 2);
    t += 1000;
    CHECK(rq(0, &r, t) > 0);
    work(t);
    pos[0] += 11.0;
    CHECK(work(t + 10) == 0); /* pass */
    t += 1000;
    for (int i = 0; i < 2; i++) {
        CHECK(rq(0, &r, t) > 0);
        work(t);
        CHECK(work(t + 500) == 2);
        t += 1000;
    }
    CHECK(dj_state(0) == DJ_OFF_NONE);
    CHECK(rq(0, &r, t) > 0);
    work(t);
    CHECK(work(t + 500) == 1); /* the third in a row since the pass */

    /* a wrong-size move while playing is a failure at once at the end of the window */
    setup();
    playing[0] = playing[1] = 1;
    CHECK(rq(0, &r, 1000) > 0);
    work(1000);
    pos[0] = pos[1] = 100.0 + 5.5 + 1.0;
    pos[1] = 101.0;
    CHECK(work(1500) == 0);
    CHECK(work(2000) == 1);
    CHECK(dj_state(0) == DJ_OFF_FAILED);

    /* the other deck jumped: failure, not a miss, before the window ends */
    setup();
    CHECK(rq(0, &r, 1000) > 0);
    work(1000);
    pos[1] = 100.0 + 11.0;
    CHECK(work(1100) == 1);
}

static void test_other_deck_pitch(void)
{
    /* paused jump of 0.1 beat = 0.05 s at 120 BPM; the other deck plays at +8 %: it advances
       0.432 s in 400 ms, 0.032 s more than its normal advance, more than half the jump (0.025 s) */
    setup();
    playing[0] = 0;
    playing[1] = 1;
    jump_req r = req2(0.1, 1);
    CHECK(rq(0, &r, 1000) > 0);
    work(1000);
    pos[1] = 100.0 + 0.432;
    CHECK(work(1400) == 0);
    CHECK(dj_state(0) == DJ_OFF_NONE);
    pos[0] = 100.05;
    pos[1] = 100.0 + 0.486;
    CHECK(work(1450) == 0);
    CHECK(rq(0, &r, 1500) > 0); /* passed */
}

static void test_calls(void)
{
    setup();
    jump_req r = req2(22.4, 2);
    CHECK(rq(1, &r, 5000) > 0);
    CHECK(nrec == 0); /* nothing happens until the worker runs */
    CHECK(work(5001) == 0);
    CHECK(nrec == 2);
    CHECK(rec[0].self == &fac[1] && rec[0].beat == jump_beat(22, 1) && rec[0].dir == 0 && rec[0].pause == 0);
    CHECK(rec[1].self == &fac[1] && rec[1].beat == 0x03E80190u && rec[1].dir == 0 && rec[1].pause == 0);
    CHECK(work(5002) == 0);
    CHECK(nrec == 2); /* made once */

    setup();
    jump_req b = req2(-22.0, 1);
    CHECK(b.dir == JUMP_REV);
    CHECK(rq(0, &b, 10) > 0);
    work(11);
    CHECK(nrec == 1 && rec[0].self == &fac[0] && rec[0].dir == 1 && rec[0].pause == 0);

    /* every capture replaces the slot */
    setup();
    facade_t other = { FW_FACADE_VT, 0 };
    dj_captured(0, &other);
    CHECK(rq(0, &r, 10) > 0);
    work(11);
    CHECK(nrec == 2 && rec[0].self == &other);
}

static void test_bad_args(void)
{
    setup();
    jump_req r = req2(22.0, 1);
    CHECK(rq(4, &r, 1000) == 0);
    CHECK(rq(-1, &r, 1000) == 0);
    CHECK(rq(0, NULL, 1000) == 0);
    jump_req z = r;
    z.n = 0;
    CHECK(rq(0, &z, 1000) == 0);
    z.n = 3;
    CHECK(rq(0, &z, 1000) == 0);
    z = r;
    z.dir = 2;
    CHECK(rq(0, &z, 1000) == 0);
    work(1001);
    CHECK(nrec == 0);
    CHECK(rq(0, &r, 1000) > 0); /* refused ones did not start the gap */
}

static void test_vtable(void)
{
    setup();
    jump_req r = req2(22.0, 1);
    fac[0].vt = 0x1234;
    CHECK(rq(0, &r, 1000) == 0);
    work(1001);
    CHECK(nrec == 0);
    fac[0].vt = FW_FACADE_VT;
    CHECK(rq(0, &r, 1000) > 0);
    /* changed between the request and the worker: no call, the request is dropped */
    fac[0].vt = 0;
    CHECK(work(1001) == 0);
    CHECK(nrec == 0);
    fac[0].vt = FW_FACADE_VT;
    CHECK(work(1002) == 0);
    CHECK(nrec == 0);
    CHECK(rq(0, &r, 1400) > 0); /* the slot is free again */
}

static void test_gap_and_pending(void)
{
    setup();
    jump_req r = req2(0.2, 1);
    r.delta_beats = 0.0; /* a check that passes at once with an unchanged position */
    r.delta_s = 0.0;
    CHECK(rq(0, &r, 1000) > 0);
    CHECK(rq(0, &r, 1100) == 0); /* 100 ms later, and still pending */
    work(1020); /* (F1: the worker reaches it within REQ_MAX_AGE_MS of the request) */
    CHECK(nrec == 1);
    CHECK(rq(0, &r, 1100) == 0); /* being checked */
    work(1021);                            /* passes */
    CHECK(rq(0, &r, 1200) == 0);  /* idle, but 200 ms since the last */
    CHECK(rq(0, &r, 1299) == 0);
    CHECK(rq(0, &r, 1300) > 0);   /* 300 ms */
    /* the other deck has its own gap and slot */
    CHECK(rq(1, &r, 1300) > 0);
    work(1301);
    CHECK(nrec == 3);
}

static void test_gap_wrap(void)
{
    setup();
    jump_req r = req2(0.0, 1);
    uint32_t t0 = 0xFFFFFF00u;
    CHECK(rq(0, &r, t0) > 0);
    work(t0 + 1);
    work(t0 + 2);
    CHECK(rq(0, &r, t0 + 100) == 0); /* 0x...FF64, no wrap yet */
    CHECK(rq(0, &r, 0x00000020u) == 0); /* wrapped: 288 ms */
    CHECK(rq(0, &r, 0x00000030u) > 0);  /* 304 ms */
}

static void test_playing_pass_fail(void)
{
    /* 120 BPM, 22 beats = 11.0 s; window = 2 beats = 1000 ms */
    setup();
    playing[0] = playing[1] = 1;
    jump_req r = req2(22.0, 1);
    CHECK(rq(0, &r, 1000) > 0);
    CHECK(work(1000) == 0); /* the call; base 100.0 */
    pos[0] = 100.0 + 11.0 + 0.3;
    pos[1] = 100.0 + 0.3;
    CHECK(work(1300) == 0);
    CHECK(dj_state(0) == DJ_OFF_NONE);
    CHECK(rq(0, &r, 1400) > 0); /* the check passed, the slot is free */

    /* the jump happened and the time that passed is within one beat of tolerance */
    setup();
    playing[0] = playing[1] = 1;
    CHECK(rq(0, &r, 1000) > 0);
    work(1000);
    pos[0] = 100.0 + 11.0 + 1.0; /* 1.0 s of elapsed, observed at 1000 ms */
    pos[1] = 101.0;
    CHECK(work(1000 + 1000) == 0);
    CHECK(dj_state(0) == DJ_OFF_NONE && dj_state(1) == DJ_OFF_NONE);

    /* the position did not move: not a failure before the window ends, a failure at its end */
    setup();
    playing[0] = playing[1] = 1;
    CHECK(rq(0, &r, 1000) > 0);
    work(1000);
    for (uint32_t t = 1100; t < 2000; t += 100) {
        pos[0] = 100.0 + (t - 1000) / 1000.0;
        pos[1] = pos[0];
        CHECK(work(t) == 0);
    }
    pos[0] = 100.0 + 5.5 + 1.0; /* half the distance */
    pos[1] = 101.0;
    CHECK(work(2000) == 1);
    CHECK(dj_state(0) == DJ_OFF_FAILED && dj_state(1) == DJ_OFF_FAILED);
    CHECK(work(2001) == 0); /* once per failure */
    CHECK(rq(0, &r, 5000) == 0);
    CHECK(rq(1, &r, 5000) == 0);
    dj_rearm();
    CHECK(dj_state(0) == DJ_OFF_NONE && dj_state(1) == DJ_OFF_NONE);
    CHECK(rq(0, &r, 5000) > 0);
}

static void test_playing_window_100bpm(void)
{
    /* 100 BPM: 2 beats = 1200 ms. No failure before it, even past 500 ms. */
    setup();
    bpm[0] = bpm[1] = 100.0;
    playing[0] = playing[1] = 1;
    jump_req r = reqg(22.0, 1, 100.0);
    CHECK(rq(0, &r, 1000) > 0);
    work(1000);
    /* 22 beats at 100 BPM = 13.2 s; the deck did not move, 0.6 s of time passed: off by far
       more than a beat (0.6 s), but the window is open */
    CHECK(work(1500) == 0);
    CHECK(work(1600) == 0);
    CHECK(work(2199) == 0);
    pos[0] = pos[1] = 100.0;
    CHECK(work(2200) == 1);
    CHECK(dj_state(0) == DJ_OFF_FAILED);

    /* the jump lands late, inside the window: passes */
    setup();
    bpm[0] = bpm[1] = 100.0;
    playing[0] = playing[1] = 1;
    CHECK(rq(0, &r, 1000) > 0);
    work(1000);
    CHECK(work(1700) == 0);
    pos[0] = 100.0 + 13.2 + 0.9;
    pos[1] = 100.9;
    CHECK(work(1900) == 0);
    CHECK(dj_state(0) == DJ_OFF_NONE);
    CHECK(rq(0, &r, 1900) > 0);
}

static void test_other_deck(void)
{
    setup();
    playing[0] = playing[1] = 1;
    jump_req r = req2(22.0, 1);
    CHECK(rq(0, &r, 1000) > 0);
    work(1000);
    /* the other deck jumped (11 s) and this one stayed */
    pos[0] = 100.2;
    pos[1] = 100.2 + 11.0;
    CHECK(work(1200) == 1);
    CHECK(dj_state(0) == DJ_OFF_FAILED && dj_state(1) == DJ_OFF_FAILED);

    /* the other deck playing normally is not a failure */
    setup();
    playing[0] = 0;
    playing[1] = 1;
    jump_req p = req2(22.4, 2);
    CHECK(rq(0, &p, 1000) > 0);
    work(1000);
    pos[0] = 100.0;
    pos[1] = 100.0 + 0.4;
    CHECK(work(1400) == 0);
    CHECK(dj_state(0) == DJ_OFF_NONE);

    /* a pass wins over the other deck's movement: both moved, this one as expected */
    setup();
    playing[0] = playing[1] = 0;
    bpm[0] = bpm[1] = 125.0;
    p = reqg(22.4, 2, 125.0); /* the grid's 125 BPM, not 120: the distance never comes from the live tempo */
    CHECK(rq(0, &p, 1000) > 0);
    work(1000);
    pos[0] = 100.0 + 10.752;
    pos[1] = 100.0 + 8.0;
    CHECK(work(1100) == 0);
}

static void test_content_change(void)
{
    /* a pending check is dropped, jumping stays on */
    setup();
    playing[0] = playing[1] = 1;
    jump_req r = req2(22.0, 1);
    CHECK(rq(0, &r, 1000) > 0);
    work(1000);
    cid[0] = 99;
    pos[0] = 50.0; /* a new track: the position is elsewhere */
    pos[1] = 100.3;
    CHECK(work(1300) == 0);
    CHECK(work(2500) == 0);
    CHECK(dj_state(0) == DJ_OFF_NONE && dj_state(1) == DJ_OFF_NONE);
    CHECK(rq(0, &r, 2500) > 0); /* the slot is free */

    /* a queued request is dropped too: the track it was meant for is gone */
    setup();
    work(900); /* the worker has seen the id */
    CHECK(rq(0, &r, 1000) > 0);
    cid[0] = 8;
    CHECK(work(1001) == 0);
    CHECK(nrec == 0);
    CHECK(work(1002) == 0);
    CHECK(nrec == 0);

    /* the other deck's track change does not drop this deck's check */
    setup();
    playing[0] = playing[1] = 1;
    CHECK(rq(0, &r, 1000) > 0);
    work(1000);
    cid[1] = 5;
    pos[0] = 100.0 + 0.3; /* not there yet */
    pos[1] = 100.3;
    CHECK(work(1300) == 0);
    CHECK(rq(0, &r, 1300) == 0); /* still being checked */
    pos[0] = 100.0 + 5.5 + 1.0;
    pos[1] = 101.0;
    CHECK(work(2000) == 1); /* and it fails at the end of its window */
}

static void test_paused_pass_at_once(void)
{
    setup();
    bpm[0] = bpm[1] = 125.0;
    jump_req r = reqg(22.4, 2, 125.0);
    CHECK(rq(0, &r, 1000) > 0);
    work(1000);
    pos[0] = 100.0 + 10.752 + 0.004;
    CHECK(work(1010) == 0);
    CHECK(nrec == 2); /* no corrective call */
    CHECK(dj_state(0) == DJ_OFF_NONE);
    CHECK(rq(0, &r, 1400) > 0); /* check finished */

    setup();
    bpm[0] = bpm[1] = 125.0;
    CHECK(rq(0, &r, 1000) > 0);
    work(1000);
    pos[0] = 100.0 + 10.752 - 0.004;
    CHECK(work(1010) == 0);
    CHECK(nrec == 2);
    CHECK(rq(0, &r, 1400) > 0);
}

static void test_paused_corrective(void)
{
    /* 22.4 beats at 125 BPM = 10.752 s. Landed at 10.700: one fractional call, then it passes */
    setup();
    bpm[0] = bpm[1] = 125.0;
    jump_req r = reqg(22.4, 2, 125.0);
    CHECK(rq(0, &r, 1000) > 0);
    work(1000);
    CHECK(nrec == 2);
    pos[0] = 100.0 + 10.700;
    CHECK(work(1100) == 0);
    CHECK(work(1499) == 0);
    CHECK(nrec == 2); /* the window is still open */
    CHECK(work(1500) == 0);
    CHECK(nrec == 3);
    CHECK(rec[2].self == &fac[0] && rec[2].beat == 0x03E8006Cu && rec[2].dir == 0 && rec[2].pause == 0);
    CHECK(rq(0, &r, 1600) == 0); /* still being checked */
    pos[0] = 100.0 + 10.752;
    CHECK(work(1600) == 0);
    CHECK(nrec == 3);
    CHECK(dj_state(0) == DJ_OFF_NONE);
    CHECK(rq(0, &r, 1600) > 0);

    /* still 10.700 after the second window: failure */
    setup();
    bpm[0] = bpm[1] = 125.0;
    CHECK(rq(0, &r, 1000) > 0);
    work(1000);
    pos[0] = 100.0 + 10.700;
    CHECK(work(1500) == 0);
    CHECK(nrec == 3);
    CHECK(work(1999) == 0);
    CHECK(nrec == 3); /* only one corrective call */
    CHECK(work(2000) == 1);
    CHECK(nrec == 3);
    CHECK(dj_state(0) == DJ_OFF_FAILED && dj_state(1) == DJ_OFF_FAILED);
    CHECK(work(2001) == 0);

    /* landed past the target: a backward fraction */
    setup();
    bpm[0] = bpm[1] = 125.0;
    CHECK(rq(0, &r, 1000) > 0);
    work(1000);
    pos[0] = 100.0 + 10.752 + 0.1; /* 0.2083 beat too far */
    CHECK(work(1500) == 0);
    CHECK(nrec == 3);
    CHECK(rec[2].beat == jump_beat(208, 1000) && rec[2].dir == 1 && rec[2].pause == 0);

    /* off by half a beat or more: no correction, a failure at the end of the window */
    setup();
    bpm[0] = bpm[1] = 120.0;
    jump_req h = req2(22.0, 1); /* 11 s */
    CHECK(rq(0, &h, 1000) > 0);
    work(1000);
    pos[0] = 100.0 + 10.7; /* 0.6 beat short */
    CHECK(work(1500) == 1);
    CHECK(nrec == 1);

    /* a jump that did nothing at all: a miss, no correction, jumping stays on */
    setup();
    CHECK(rq(0, &h, 1000) > 0);
    work(1000);
    CHECK(work(1500) == 2);
    CHECK(nrec == 1);
    CHECK(dj_state(0) == DJ_OFF_NONE);
}

static void test_bpm_zero(void)
{
    setup();
    bpm[0] = 0.0;
    jump_req r = req2(22.0, 1);
    CHECK(rq(0, &r, 1000) > 0);
    CHECK(work(1001) == 0);
    CHECK(nrec == 0);
    CHECK(work(2000) == 0);
    CHECK(dj_state(0) == DJ_OFF_NONE);
    bpm[0] = -3.0;
    CHECK(rq(0, &r, 2000) > 0);
    CHECK(work(2001) == 0);
    CHECK(nrec == 0);
    bpm[0] = NAN;
    CHECK(rq(0, &r, 3000) > 0);
    CHECK(work(3001) == 0);
    CHECK(nrec == 0);
    bpm[0] = 120.0;
    CHECK(rq(0, &r, 4000) > 0);
    work(4001);
    CHECK(nrec == 1);
}

static void test_state_change_drops(void)
{
    /* the deck starts playing during a paused check, after the playing-flag hold: no basis to judge, a drop,
       no failure */
    setup();
    jump_req r = req2(22.0, 1);
    CHECK(rq(0, &r, 1000) > 0);
    work(1000);
    playing[0] = 1;
    pos[0] = 100.0 + 11.0 + 0.45;
    CHECK(work(1450) == 0);
    CHECK(evs[0] == DJ_EV_DROP);
    pos[0] = 130.0;
    CHECK(work(1700) == 0);
    CHECK(dj_state(0) == DJ_OFF_NONE);
}

static void test_time_wrap_check(void)
{
    setup();
    playing[0] = playing[1] = 1;
    jump_req r = req2(22.0, 1);
    uint32_t t0 = 0xFFFFFE00u;
    CHECK(rq(0, &r, t0) > 0);
    work(t0);
    pos[0] = 100.0 + 11.0 + 0.6;
    pos[1] = 100.6;
    CHECK(work(t0 + 600) == 0); /* wrapped past zero */
    CHECK(dj_state(0) == DJ_OFF_NONE);

    setup();
    playing[0] = playing[1] = 1;
    CHECK(rq(0, &r, t0) > 0);
    work(t0);
    pos[0] = 100.3;
    pos[1] = 100.3;
    CHECK(work(t0 + 600) == 0);
    CHECK(work(t0 + 1000) == 1);
}

static void test_other_deck_events(void)
{
    jump_req r = req2(22.0, 1); /* 11 s at 120 BPM */
    /* the other deck loads a track during the window: its position moves 100 s, no failure;
       this deck is still judged on its own movement (a miss here) */
    setup();
    CHECK(rq(0, &r, 1000) > 0);
    work(1000);
    cid[1] = 55;
    pos[1] = 200.0;
    CHECK(work(1100) == 0);
    CHECK(work(1500) == 2);
    CHECK(dj_state(0) == DJ_OFF_NONE);

    /* same, and this deck moved by a wrong amount: a failure of its own */
    setup();
    CHECK(rq(0, &r, 1000) > 0);
    work(1000);
    cid[1] = 55;
    pos[1] = 200.0;
    pos[0] = 100.0 + 5.5;
    CHECK(work(1500) == 1);

    /* the other deck starts playing mid-window and the jump is short: no failure */
    setup();
    jump_req sh = req2(0.1, 1); /* 0.05 s */
    CHECK(rq(0, &sh, 1000) > 0);
    work(1000);
    playing[1] = 1;
    pos[1] = 100.0 + 0.4; /* 400 ms of playback it was not expected to make */
    CHECK(work(1400) == 0);
    pos[0] = 100.05;
    CHECK(work(1450) == 0);
    CHECK(rq(0, &sh, 1500) > 0); /* passed */

    /* the other deck stops mid-window while this deck misses: reported as a miss */
    setup();
    playing[1] = 1;
    CHECK(rq(0, &r, 1000) > 0);
    work(1000);
    playing[1] = 0;
    pos[1] = 100.0 + 0.2;
    CHECK(work(1500) == 2);
}

static void test_corrective_after_failure(void)
{
    /* deck 0 fails (it moved half the distance) in the same pass in which deck 1's check reaches its corrective
       call: that call must not go out. (With the F2 rule deck 1's own request in flight keeps deck 0 from being
       failed as "wrong deck", so deck 0 fails on its own movement.) */
    setup();
    jump_req a = req2(22.0, 1); /* 11 s */
    jump_req b = req2(0.4, 1);  /* 0.2 s */
    CHECK(rq(0, &a, 1000) > 0);
    CHECK(rq(1, &b, 1000) > 0);
    work(1000);
    CHECK(nrec == 2);
    pos[0] = 100.0 + 5.5;
    pos[1] = 100.0 + 0.1;
    CHECK(work(1500) == 1);
    CHECK(nrec == 2);
    CHECK(dj_state(0) == DJ_OFF_FAILED && dj_state(1) == DJ_OFF_FAILED);
}

static void test_nan_position(void)
{
    /* a NaN at the window end is not a pass: it does not reset the miss counter */
    setup();
    jump_req r = req2(22.0, 1);
    uint32_t t = 1000;
    for (int i = 0; i < 2; i++, t += 1000) {
        CHECK(rq(0, &r, t) > 0);
        work(t);
        CHECK(work(t + 500) == 2);
    }
    CHECK(rq(0, &r, t) > 0);
    work(t);
    pos[0] = NAN;
    CHECK(work(t + 500) == 0);
    CHECK(dj_state(0) == DJ_OFF_NONE);
    pos[0] = 100.0;
    t += 1000;
    CHECK(rq(0, &r, t) > 0);
    work(t);
    CHECK(work(t + 500) == 1); /* the third miss */
}

static void corrupting_call(void *self, uint32_t beat, int dir, int pause)
{
    fake_call(self, beat, dir, pause);
    ((facade_t *)self)->vt = 0x1234; /* the object stops being a facade after the first call */
}

static void test_facade_changes_between_calls(void)
{
    setup();
    dj_init(corrupting_call);
    dj_set_clock(fake_clock);
    for (int i = 0; i < 4; i++)
        dj_captured(i, &fac[i]);
    jump_req r = req2(22.4, 2);
    CHECK(rq(0, &r, 1000) > 0);
    CHECK(work(1001) == 1);
    CHECK(nrec == 1);
    CHECK(dj_state(0) == DJ_OFF_FAILED && dj_state(1) == DJ_OFF_FAILED);
    CHECK(work(1002) == 0);
}

/* ---- D2 (diagnosis 2026-11-30): the check is in track seconds; the numbers are from the emulator run ---- */

/* Kaarving: 480 ms beats. A paused landing at the target of a request, for the deck world after work(). */
static void kaarving_setup(double base0, double bpm_live)
{
    setup();
    pos[0] = base0;
    pos[1] = 100.0;
    bpm[0] = bpm_live;
    bpm[1] = 125.0;
}

static void test_d2_paused_pitch(void)
{
    /* 1. paused back 48 beats at +0.95 %: exact landing passes at once, no corrective call */
    jump_req r = reqk(-48.0, 126.1875);
    CHECK(fabs(r.delta_s + 23.04) < 1e-9 && fabs(r.spb_s - 0.48) < 1e-12 && fabs(r.rate - 1.0095) < 1e-9);
    kaarving_setup(31.0101, 126.1875);
    CHECK(rq(0, &r, 1000) > 0);
    work(1000);
    pos[0] = 7.9701;
    CHECK(work(1001) == 0);
    CHECK(evs[0] == DJ_EV_PASS); /* a pass, not a drop */
    CHECK(work(1500) == 0);
    CHECK(nrec == 1); /* no corrective call (0.1.0 made 456/1000 forward here) */
    CHECK(dj_state(0) == DJ_OFF_NONE);
    CHECK(rq(0, &r, 1600) > 0); /* the check passed: the slot is free */

    /* 2. paused back 16 at +6 %: moved -7.680, a pass (0.1.0 expected 7.2453 and failed at 1500) */
    r = reqk(-16.0, 132.5);
    kaarving_setup(31.0101, 132.5);
    CHECK(rq(0, &r, 1000) > 0);
    work(1000);
    pos[0] = 31.0101 - 7.680;
    CHECK(work(1001) == 0);
    CHECK(evs[0] == DJ_EV_PASS);
    CHECK(work(1500) == 0);
    CHECK(nrec == 1);
    CHECK(dj_state(0) == DJ_OFF_NONE && dj_state(1) == DJ_OFF_NONE);
    CHECK(rq(0, &r, 1600) > 0);

    /* 3. the corrective call counts grid beats: 10 mm short at +6 % is 0.010 / 0.48 = 0.0208 beat */
    kaarving_setup(31.0101, 132.5);
    r = reqk(-16.0, 132.5);
    CHECK(rq(0, &r, 1000) > 0);
    work(1000);
    pos[0] = 31.0101 - 7.670;
    CHECK(work(1001) == 0);
    CHECK(work(1499) == 0);
    CHECK(nrec == 1);
    CHECK(work(1500) == 0);
    CHECK(nrec == 2);
    CHECK(rec[1].beat == jump_beat(21, 1000) && rec[1].dir == JUMP_REV && rec[1].pause == 0);
    pos[0] -= 0.01008;
    CHECK(work(1600) == 0);
    CHECK(evs[0] == DJ_EV_PASS); /* PASS at stage 1 */
    CHECK(nrec == 2);
    CHECK(dj_state(0) == DJ_OFF_NONE);
    CHECK(rq(0, &r, 1600) > 0); /* passed at stage 1 */
}

static void test_d2_playing_pitch(void)
{
    /* 4. playing forward 38 at +6 %: 18.24 s plus 1.06 s per s; window 906 ms; passes at 1400 */
    jump_req r = reqk(38.0, 132.5);
    CHECK(fabs(r.delta_s - 18.24) < 1e-9 && fabs(r.rate - 1.06) < 1e-12);
    kaarving_setup(12.4508, 132.5);
    playing[0] = playing[1] = 1;
    CHECK(rq(0, &r, 1000) > 0);
    work(1000);
    pos[0] = 12.4508 + 1.06 * 0.4 + 18.24;
    pos[1] = 100.0 + 0.4;
    CHECK(work(1400) == 0);
    CHECK(evs[0] == DJ_EV_PASS);
    CHECK(rq(0, &r, 1400) > 0); /* passed (0.1.0: err +1.0864 > 0.4528, open until the window end) */
    CHECK(dj_state(0) == DJ_OFF_NONE);

    /* 5. playing back 48 at -5.95 %: window 1021 ms */
    r = reqk(-48.0, 117.5625);
    CHECK(fabs(r.rate - 0.9405) < 1e-12);
    kaarving_setup(31.0101, 117.5625);
    playing[0] = playing[1] = 1;
    CHECK(rq(0, &r, 1000) > 0);
    work(1000);
    pos[0] = 31.0101 + 0.9405 * 0.3 - 23.04;
    pos[1] = 100.3;
    CHECK(work(1300) == 0);
    CHECK(evs[0] == DJ_EV_PASS);
    CHECK(rq(0, &r, 1300) > 0); /* PASS */
    /* two beats short (0.96 s): open until the window ends at 1021 ms, then FAIL */
    kaarving_setup(31.0101, 117.5625);
    playing[0] = playing[1] = 1;
    r = reqk(-48.0, 117.5625);
    CHECK(rq(0, &r, 1000) > 0);
    work(1000);
    pos[0] = 31.0101 + 0.9405 * 0.5 - 23.04 + 0.96;
    pos[1] = 100.5;
    CHECK(work(1500) == 0);
    pos[0] = 31.0101 + 0.9405 * 1.02 - 23.04 + 0.96;
    pos[1] = 101.02;
    CHECK(work(2020) == 0);
    pos[0] = 31.0101 + 0.9405 * 1.021 - 23.04 + 0.96;
    pos[1] = 101.021;
    CHECK(work(2021) == 1);
    CHECK(dj_state(0) == DJ_OFF_FAILED);
    /* no jump at all: a MISS at the end of the window */
    kaarving_setup(31.0101, 117.5625);
    playing[0] = playing[1] = 1;
    r = reqk(-48.0, 117.5625);
    CHECK(rq(0, &r, 1000) > 0);
    work(1000);
    pos[0] = 31.0101 + 0.9405 * 0.5;
    pos[1] = 100.5;
    CHECK(work(1500) == 0);
    pos[0] = 31.0101 + 0.9405 * 1.021;
    pos[1] = 101.021;
    CHECK(work(2021) == 2);
    CHECK(dj_state(0) == DJ_OFF_NONE);

    /* 6. the playing tolerance is one grid beat in track seconds (0.48 s), not 60 / live BPM (0.4528 s) */
    r = reqk(16.0, 132.5);
    kaarving_setup(7.9701, 132.5);
    playing[0] = playing[1] = 1;
    CHECK(rq(0, &r, 1000) > 0);
    work(1000);
    pos[0] = 7.9701 + 1.06 * 0.4 + 7.68 + 0.47;
    pos[1] = 100.4;
    CHECK(work(1400) == 0);
    CHECK(evs[0] == DJ_EV_PASS);
    CHECK(rq(0, &r, 1400) > 0); /* 0.47 < 0.48: passes */
    kaarving_setup(7.9701, 132.5);
    playing[0] = playing[1] = 1;
    r = reqk(16.0, 132.5);
    CHECK(rq(0, &r, 1000) > 0);
    work(1000);
    pos[0] = 7.9701 + 1.06 * 0.4 + 7.68 + 0.49;
    pos[1] = 100.4;
    CHECK(work(1400) == 0);
    CHECK(rq(0, &r, 1400) == 0); /* 0.49 > 0.48: still open */
    pos[0] = 7.9701 + 1.06 * 0.906 + 7.68 + 0.49;
    pos[1] = 100.906;
    CHECK(work(1906) == 1);
}

static void test_d2_playflag_hold(void)
{
    /* 7. paused forward 16, 10 ms short; the playing flag reads 1 from 1002 to 1300: no drop */
    jump_req r = reqk(16.0, 125.0);
    kaarving_setup(7.9701, 125.0);
    int sq7 = rq(0, &r, 1000);
    CHECK(sq7 > 0);
    work(1000);
    pos[0] = 7.9701 + 7.67;
    CHECK(work(1001) == 0);
    playing[0] = 1;
    for (uint32_t t = 1002; t < 1300; t += 10)
        CHECK(work(t) == 0);
    playing[0] = 0;
    CHECK(work(1300) == 0);
    CHECK(nrec == 1);
    CHECK(work(1500) == 0);
    CHECK(nrec == 2);
    CHECK(rec[1].beat == jump_beat(21, 1000) && rec[1].dir == JUMP_FWD);
    /* the flag of the corrective call's own 400 ms hold */
    playing[0] = 1;
    pos[0] += 0.01008;
    CHECK(work(1600) == 0);
    CHECK(evs[0] == DJ_EV_PASS && dj_ev_seq(0) == (uint32_t)sq7); /* PASS at stage 1, not a DROP by the flag */
    CHECK(nrec == 2);
    playing[0] = 0;
    CHECK(rq(0, &r, 1600) > 0); /* passed at stage 1, not dropped by the flag (and not failed) */
    CHECK(dj_state(0) == DJ_OFF_NONE);

    /* 8. wrong deck, both paused: deck 1 moves and its flag flips: a failure at 1001, not a miss at 1500 */
    r = reqk(16.0, 125.0);
    kaarving_setup(7.9701, 125.0);
    pos[1] = 7.9701;
    CHECK(rq(0, &r, 1000) > 0);
    work(1000);
    pos[1] += 7.68;
    playing[1] = 1;
    CHECK(work(1001) == 0 && work(1000 + OTHER_JUDGE_MS - 1) == 0); /* 1.0.2 (F2): judged from the landing + OTHER_JUDGE_MS */
    CHECK(work(1000 + OTHER_JUDGE_MS) == 1);
    CHECK(dj_state(0) == DJ_OFF_FAILED && dj_state(1) == DJ_OFF_FAILED);

    /* 10. a deck that starts or stops 450 ms after the call (after the hold) is dropped, no failure */
    kaarving_setup(7.9701, 125.0);
    playing[0] = playing[1] = 1;
    r = reqk(16.0, 125.0);
    CHECK(rq(0, &r, 1000) > 0);
    work(1000);
    pos[0] = 7.9701 + 0.45;
    pos[1] = 100.45;
    playing[0] = 0;
    CHECK(work(1450) == 0);
    CHECK(rq(0, &r, 1450) > 0); /* dropped: the slot is free */
    CHECK(work(2500) == 0);
    CHECK(dj_state(0) == DJ_OFF_NONE);
    kaarving_setup(7.9701, 125.0);
    r = reqk(16.0, 125.0);
    CHECK(rq(0, &r, 1000) > 0);
    work(1000);
    playing[0] = 1;
    pos[0] = 7.9701 + 0.45;
    CHECK(work(1450) == 0);
    CHECK(rq(0, &r, 1450) > 0);
    CHECK(dj_state(0) == DJ_OFF_NONE);
}

/* M2: the other deck's PLAY press within the hold after a small paused jump is its own business */
static void test_d2_other_deck_starts_in_hold(void)
{
    setup();
    bpm[0] = bpm[1] = 125.0;
    jump_req r = reqg(0.3, 1, 125.0); /* 0.144 s */
    r.beat[0] = jump_beat(300, 1000);
    CHECK(rq(0, &r, 1000) > 0);
    work(1000);
    pos[0] = 100.0 + 0.144 - 0.02; /* 20 ms short: the corrective call goes out at 1500 */
    CHECK(work(1001) == 0);
    playing[1] = 1; /* PLAY pressed on the other deck 100 ms after the call */
    for (uint32_t t = 1100; t < 1400; t += 20) {
        pos[1] = 100.0 + (t - 1100) / 1000.0;
        CHECK(work(t) == 0);
    }
    CHECK(dj_state(0) == DJ_OFF_NONE && dj_state(1) == DJ_OFF_NONE);
    /* after the hold the changed flag skips the other-deck test as before */
    pos[1] = 101.5;
    CHECK(work(1450) == 0);
    CHECK(dj_state(0) == DJ_OFF_NONE);
    /* a wrong-deck jump inside the hold is still a failure (diagnosis test 8) */
    setup();
    bpm[0] = bpm[1] = 125.0;
    r = reqk(16.0, 125.0);
    CHECK(rq(0, &r, 1000) > 0);
    work(1000);
    pos[1] += 7.68;
    playing[1] = 1;
    CHECK(work(1001) == 0 && work(1000 + OTHER_JUDGE_MS - 1) == 0); /* 1.0.2 (F2): judged from the landing + OTHER_JUDGE_MS */
    CHECK(work(1000 + OTHER_JUDGE_MS) == 1);
}

static void test_d2_other_rate(void)
{
    /* 9. the other deck plays at +16 % (other_rate 1.16) while deck 0's 0.1 beat jump (0.048 s) lands
       20 ms off and its corrective call goes out at 1500; the check stays open until 1950 */
    jump_req r = reqg(0.1, 1, 125.0);
    r.beat[0] = jump_beat(100, 1000);
    r.other_rate[1] = 1.16;
    CHECK(fabs(r.delta_s - 0.048) < 1e-12);
    setup();
    bpm[0] = bpm[1] = 125.0;
    playing[1] = 1;
    CHECK(rq(0, &r, 1000) > 0);
    work(1000);
    pos[0] = 100.0 + 0.028;
    for (uint32_t t = 1001; t < 1950; t += 7) {
        pos[1] = 100.0 + 1.16 * (t - 1000) / 1000.0;
        CHECK(work(t) == 0);
    }
    CHECK(nrec == 2); /* the corrective call went out at the end of the first window */
    CHECK(rec[1].beat == jump_beat(42, 1000) && rec[1].dir == JUMP_FWD);
    CHECK(dj_state(0) == DJ_OFF_NONE);
    pos[1] = 100.0 + 1.16 * 0.95;
    pos[0] = 100.048;
    CHECK(work(1950) == 0);
    CHECK(evs[0] == DJ_EV_PASS);
    CHECK(rq(0, &r, 1950) > 0); /* passed */

    /* the other deck jumping by 0.2 s on top of its playback: a failure */
    setup();
    bpm[0] = bpm[1] = 125.0;
    playing[1] = 1;
    CHECK(rq(0, &r, 1000) > 0);
    work(1000);
    pos[1] = 100.0 + 1.16 * 0.1 + 0.2;
    CHECK(work(1100) == 1);
}

/* ---- D3: per-deck verdicts, tagged with the request number ---- */
static void test_d3_verdicts(void)
{
    /* a deck 0 paused jump that lands exactly: PASS in exactly one call, nothing for deck 1 */
    setup();
    jump_req r = req2(22.0, 1);
    int s0 = rq(0, &r, 1000);
    CHECK(s0 > 0);
    CHECK(work(1000) == 0 && evs[0] == DJ_EV_NONE && evs[1] == DJ_EV_NONE);
    pos[0] += 11.0;
    CHECK(work(1001) == 0);
    CHECK(evs[0] == DJ_EV_PASS && evs[1] == DJ_EV_NONE && dj_ev_seq(0) == (uint32_t)s0);
    CHECK(work(1002) == 0 && evs[0] == DJ_EV_NONE && evs[1] == DJ_EV_NONE); /* exactly one call */
    CHECK(work(1600) == 0 && evs[0] == DJ_EV_NONE);
    /* each deck numbers its own requests, starting at 1, one more each time; a refusal is 0 */
    CHECK(rq(0, &r, 1200) == 0);
    int s0b = rq(0, &r, 1400);
    CHECK(s0b == s0 + 1);
    int s1 = rq(1, &r, 1400);
    CHECK(s1 == 1);
    work(1401);

    /* deck 1's check fails while deck 0's is still open: FAIL for deck 1, DROP for deck 0, same call */
    setup();
    jump_req a = req2(22.0, 1), b = req2(22.0, 1);
    int sb = rq(1, &b, 1000);
    work(1000);
    pos[1] = 105.0; /* five seconds of eleven */
    CHECK(work(1100) == 0 && evs[1] == DJ_EV_NONE);
    int sa = rq(0, &a, 1300);
    work(1300);
    CHECK(evs[0] == DJ_EV_NONE);
    CHECK(work(1499) == 0);
    CHECK(work(1500) == 1);
    CHECK(evs[1] == DJ_EV_FAIL && dj_ev_seq(1) == (uint32_t)sb);
    CHECK(evs[0] == DJ_EV_DROP && dj_ev_seq(0) == (uint32_t)sa);
    CHECK(work(1501) == 0 && evs[0] == DJ_EV_NONE && evs[1] == DJ_EV_NONE);

    /* a miss on deck 1: MISS for deck 1, nothing for deck 0 */
    setup();
    b = req2(22.0, 1);
    sb = rq(1, &b, 1000);
    work(1000);
    CHECK(work(1500) == 2);
    CHECK(evs[1] == DJ_EV_MISS && evs[0] == DJ_EV_NONE && dj_ev_seq(1) == (uint32_t)sb);

    /* dropped without a verdict: a track load on the deck (checked and queued), the deck starting after the
       hold, a bad tempo, the facade gone before the first call */
    setup();
    a = req2(22.0, 1);
    sa = rq(0, &a, 1000);
    work(1000);
    cid[0] = 99;
    CHECK(work(1100) == 0 && evs[0] == DJ_EV_DROP && dj_ev_seq(0) == (uint32_t)sa && evs[1] == DJ_EV_NONE);
    setup();
    sa = rq(0, &a, 1000);
    work(1000);
    playing[0] = 1;
    CHECK(work(1450) == 0 && evs[0] == DJ_EV_DROP);
    setup();
    bpm[0] = 0.0;
    sa = rq(0, &a, 1000);
    CHECK(work(1001) == 0 && evs[0] == DJ_EV_DROP && dj_ev_seq(0) == (uint32_t)sa);
    setup();
    sa = rq(0, &a, 1000);
    fac[0].vt = 0;
    CHECK(work(1001) == 0 && evs[0] == DJ_EV_DROP);
    fac[0].vt = FW_FACADE_VT;
    /* a facade that stops validating between two calls is a failure of that request */
    setup();
    dj_init(corrupting_call);
    dj_set_clock(fake_clock);
    for (int i = 0; i < 4; i++)
        dj_captured(i, &fac[i]);
    a = req2(22.4, 2);
    sa = rq(0, &a, 1000);
    CHECK(work(1001) == 1 && evs[0] == DJ_EV_FAIL && dj_ev_seq(0) == (uint32_t)sa);
}

/* ---- F2: the other-deck rule (final review I1) and F3: the tolerance of short jumps (M1) ---- */

/* Plays both decks for steps of dt ms from t0 to t1 (their normal advance, rate 1), calling work() each
   time; extra(t) lets the caller add the moves; returns the first non-zero work() result or 0. */
static void adv_both(uint32_t t_from, uint32_t t_to)
{
    double dt = (t_to - t_from) / 1000.0;
    if (playing[0]) pos[0] += dt;
    if (playing[1]) pos[1] += dt;
}

static void test_f2_other_deck_rule(void)
{
    /* 1. a 7-beat quantized jump (3.5 s at 120 BPM) waits for the beat while the other deck's 4-beat loop wraps
       (-2 s): our jump lands later and passes; no failure at the wrap */
    setup();
    playing[0] = playing[1] = 1;
    jump_req r = req2(7.0, 1);
    CHECK(rq(0, &r, 1000) > 0);
    CHECK(work(1000) == 0);
    int bad = 0;
    for (uint32_t t = 1100; t <= 1300; t += 100) {
        adv_both(t - 100, t);
        if (t == 1200) pos[1] -= 2.0; /* the loop wraps */
        if (work(t) != 0) bad++;
    }
    CHECK(bad == 0);
    CHECK(dj_state(0) == DJ_OFF_NONE);
    adv_both(1300, 1400);
    pos[0] += 3.5; /* the quantized jump runs at the next beat */
    CHECK(work(1400) == 0);
    CHECK(evs[0] == DJ_EV_PASS);
    CHECK(dj_state(0) == DJ_OFF_NONE && dj_state(1) == DJ_OFF_NONE);

    /* 2. 13 beats (6.5 s), the other deck's 8-beat loop wraps (-4 s) in the wait */
    setup();
    playing[0] = playing[1] = 1;
    r = req2(13.0, 1);
    CHECK(rq(0, &r, 1000) > 0);
    work(1000);
    adv_both(1000, 1200);
    pos[1] -= 4.0;
    CHECK(work(1200) == 0);
    adv_both(1200, 1400);
    pos[0] += 6.5;
    CHECK(work(1400) == 0);
    CHECK(evs[0] == DJ_EV_PASS);

    /* 3. 31 beats (15.5 s); the other deck jumps 16 beats (8 s) in the wait */
    setup();
    playing[0] = playing[1] = 1;
    r = req2(31.0, 1);
    CHECK(rq(0, &r, 1000) > 0);
    work(1000);
    adv_both(1000, 1200);
    pos[1] += 8.0;
    CHECK(work(1200) == 0);
    adv_both(1200, 1400);
    pos[0] += 15.5;
    CHECK(work(1400) == 0);
    CHECK(evs[0] == DJ_EV_PASS);

    /* 4. both decks requested together (the same 32-beat jump), landing 1 ms and 50 ms apart: both pass */
    static const uint32_t gaps[2] = { 1, 50 };
    for (int g = 0; g < 2; g++) {
        setup();
        playing[0] = playing[1] = 1;
        r = req2(32.0, 1);
        CHECK(rq(0, &r, 1000) > 0);
        CHECK(rq(1, &r, 1000) > 0);
        CHECK(work(1000) == 0);
        int ok0 = 0, ok1 = 0, fail = 0;
        for (uint32_t t = 1001; t <= 1300; t++) {
            adv_both(t - 1, t);
            if (t == 1100) pos[0] += 16.0;
            if (t == 1100 + gaps[g]) pos[1] += 16.0;
            if (work(t) != 0) fail++;
            if (evs[0] == DJ_EV_PASS) ok0++;
            if (evs[1] == DJ_EV_PASS) ok1++;
        }
        CHECK(fail == 0 && ok0 == 1 && ok1 == 1);
        CHECK(dj_state(0) == DJ_OFF_NONE && dj_state(1) == DJ_OFF_NONE);
    }

    /* 5. the other deck moves by exactly our delta (on ITS grid: 0.4 s a beat) and ours does not: immediate FAIL;
       a move that is the same time on our grid but 20 beats on its own is not */
    setup();
    playing[0] = playing[1] = 1;
    r = req2(16.0, 1);
    r.other_spb_s[1] = 0.4;
    CHECK(rq(0, &r, 1000) > 0);
    work(1000);
    adv_both(1000, 1100);
    pos[1] += 8.0; /* 20 of its beats */
    CHECK(work(1100) == 0);
    adv_both(1100, 1200);
    pos[1] += 6.4 - 8.0; /* back to a 16-beat move overall */
    CHECK(work(1200) == 1);
    CHECK(dj_state(0) == DJ_OFF_FAILED);

    /* 6. our deck does not move and the other deck does something unrelated: a miss at the window's end, no failure */
    setup();
    playing[0] = playing[1] = 1;
    r = req2(22.0, 1);
    CHECK(rq(0, &r, 1000) > 0);
    work(1000);
    adv_both(1000, 1200);
    pos[1] -= 2.0;
    CHECK(work(1200) == 0);
    CHECK(dj_state(0) == DJ_OFF_NONE);
    adv_both(1200, 1500);
    CHECK(work(1500) == 0);
    adv_both(1500, 2000);
    CHECK(work(2000) == 2);
    CHECK(evs[0] == DJ_EV_MISS);
    CHECK(dj_state(0) == DJ_OFF_NONE);

    /* 7. the other deck's own request in flight when ours was made: its move is not a wrong-deck jump (paused) */
    setup();
    r = req2(22.0, 1);
    CHECK(rq(0, &r, 1000) > 0);
    CHECK(rq(1, &r, 1000) > 0);
    work(1000);
    pos[1] += 11.0; /* its own landing */
    CHECK(work(1001) == 0);
    CHECK(evs[1] == DJ_EV_PASS);
    CHECK(work(1100) == 0); /* it is idle now, and still no wrong-deck verdict on deck 0 */
    CHECK(dj_state(0) == DJ_OFF_NONE);
    pos[0] += 11.0;
    CHECK(work(1200) == 0);
    CHECK(evs[0] == DJ_EV_PASS);

    /* 8. the other deck made a request AFTER ours was called (queued, then landing by our delta) */
    setup();
    r = req2(22.0, 1);
    CHECK(rq(0, &r, 1000) > 0);
    work(1000);
    CHECK(rq(1, &r, 1100) > 0);
    work(1100);
    pos[1] += 11.0;
    CHECK(work(1101) == 0);
    CHECK(work(1200) == 0);
    CHECK(dj_state(0) == DJ_OFF_NONE);
}

static void test_f3_short_jump_tolerance(void)
{
    /* a playing 1-beat jump (0.5 s at 120 BPM) is not judged until it has moved: no pass at 1 ms */
    setup();
    playing[0] = playing[1] = 1;
    jump_req r = req2(1.0, 1);
    CHECK(rq(0, &r, 1000) > 0);
    work(1000);
    adv_both(1000, 1001);
    CHECK(work(1001) == 0);
    CHECK(evs[0] == DJ_EV_NONE);
    adv_both(1001, 1100);
    CHECK(work(1100) == 0);
    CHECK(evs[0] == DJ_EV_NONE);
    adv_both(1100, 1150);
    pos[0] += 0.5; /* it ran */
    CHECK(work(1150) == 0);
    CHECK(evs[0] == DJ_EV_PASS);

    /* landing 0.2 s late (0.4 beat) passes; 0.3 s late (0.6 beat) does not */
    setup();
    playing[0] = playing[1] = 1;
    CHECK(rq(0, &r, 1000) > 0);
    work(1000);
    adv_both(1000, 1100);
    pos[0] += 0.5 + 0.2;
    CHECK(work(1100) == 0);
    CHECK(evs[0] == DJ_EV_PASS);
    setup();
    playing[0] = playing[1] = 1;
    CHECK(rq(0, &r, 1000) > 0);
    work(1000);
    adv_both(1000, 1100);
    pos[0] += 0.5 + 0.3;
    CHECK(work(1100) == 0);
    CHECK(evs[0] == DJ_EV_NONE);

    /* longer jumps keep the one-beat tolerance (0.48 s off passes a 16-beat jump at 125 BPM) */
    jump_req k = reqk(16.0, 125.0);
    kaarving_setup(7.9701, 125.0);
    playing[0] = playing[1] = 1;
    CHECK(rq(0, &k, 1000) > 0);
    work(1000);
    pos[0] = 7.9701 + 0.001 + 7.68 + 0.47;
    pos[1] = 100.001;
    CHECK(work(1001) == 0);
    CHECK(evs[0] == DJ_EV_PASS);
}

/* F6: dj_state reads "ready" only for a facade that validates (the vtable word), as the request path does */
static void test_f6_state_checks_facade(void)
{
    setup();
    CHECK(dj_state(0) == DJ_OFF_NONE && dj_state(1) == DJ_OFF_NONE);
    fac[0].vt = 0x1234; /* the object stopped being a facade */
    CHECK(dj_state(0) == DJ_OFF_NOT_CAPTURED);
    CHECK(dj_state(1) == DJ_OFF_NONE);
    fac[0].vt = FW_FACADE_VT;
    CHECK(dj_state(0) == DJ_OFF_NONE);
    /* a failure still reads as failed, whatever the facade is */
    fac[1].vt = 0;
    jump_req r = req2(22.0, 1);
    CHECK(rq(1, &r, 1000) == 0);
    CHECK(dj_state(1) == DJ_OFF_NOT_CAPTURED);
    fac[1].vt = FW_FACADE_VT;
    CHECK(rq(1, &r, 1000) > 0);
    work(1000);
    CHECK(work(1500) == 2);
    CHECK(dj_state(1) == DJ_OFF_NONE);
}

/* ---- F1: a request older than REQ_MAX_AGE_MS is dropped without a call ---- */
static void test_f1_request_age(void)
{
    jump_req r = req2(22.0, 1);
    /* 31 ms after it was made: no firmware call, DROP, no failure, no miss; the slot is free again */
    setup();
    int sq = rq(0, &r, 1000);
    CHECK(sq > 0);
    CHECK(work(1031) == 0);
    CHECK(nrec == 0);
    CHECK(evs[0] == DJ_EV_DROP && dj_ev_seq(0) == (uint32_t)sq && evs[1] == DJ_EV_NONE);
    CHECK(dj_state(0) == DJ_OFF_NONE && dj_state(1) == DJ_OFF_NONE);
    CHECK(rq(0, &r, 1400) > 0);
    CHECK(work(1400) == 0 && nrec == 1); /* and nothing was counted as a miss */
    CHECK(work(1900) == 2);
    CHECK(work(1901) == 0);

    /* 29 ms and exactly 30 ms: it runs */
    setup();
    CHECK(rq(0, &r, 1000) > 0);
    CHECK(work(1029) == 0);
    CHECK(nrec == 1);
    setup();
    CHECK(rq(0, &r, 1000) > 0);
    CHECK(work(1030) == 0);
    CHECK(nrec == 1);

    /* the stamp is the time of the request, wherever the worker got to: a clock that wrapped */
    setup();
    CHECK(rq(1, &r, 0xFFFFFFF0u) > 0);
    CHECK(work(0x0000000Au) == 0); /* 26 ms later, across the wrap */
    CHECK(nrec == 1);
    setup();
    CHECK(rq(1, &r, 0xFFFFFFF0u) > 0);
    CHECK(work(0x00000010u) == 0); /* 32 ms later */
    CHECK(nrec == 0 && evs[1] == DJ_EV_DROP);

    /* a stamp a ms after the worker's own clock sample (the UI thread got in between) is not old */
    setup();
    CHECK(rq(0, &r, 1002) > 0);
    CHECK(work(1000) == 0);
    CHECK(nrec == 1);

    /* a request made again (the held-back press path re-issues on each retry) is stamped again */
    setup();
    CHECK(rq(0, &r, 1000) > 0);
    CHECK(work(1010) == 0 && nrec == 1);
}

/* ---- the three threads of the real mod, under TSan ---- */
static facade_t tfac[3];
static atomic_int t_stop, t_calls, t_bad;
static atomic_uint t_clk; /* one clock for the stamp of a request and the worker's time */
static uint32_t t_clock(void)
{
    return atomic_load(&t_clk);
}

static void t_call(void *self, uint32_t beat, int dir, int pause)
{
    (void)beat; (void)dir; (void)pause;
    atomic_fetch_add(&t_calls, 1);
    int ok = 0;
    for (int i = 0; i < 3; i++)
        if (self == &tfac[i] && tfac[i].vt == FW_FACADE_VT)
            ok = 1;
    if (!ok)
        atomic_fetch_add(&t_bad, 1);
}

static void *t_hook(void *arg)
{
    (void)arg;
    unsigned i = 0;
    while (!atomic_load(&t_stop)) {
        dj_captured(i % 2, (i % 7 == 0) ? NULL : &tfac[i % 3]);
        dj_captured(2 + i % 2, &tfac[2]);
        i++;
    }
    return NULL;
}

static void *t_ui(void *arg)
{
    (void)arg;
    uint32_t now = 1000;
    unsigned i = 0;
    jump_req r = req2(0.5, 1);
    while (!atomic_load(&t_stop)) {
        dj_request(i & 3, &r, now);
        (void)dj_state(i & 3);
        if (i % 50 == 0)
            dj_rearm();
        now += 7;
        i++;
    }
    return NULL;
}

static void *t_worker(void *arg)
{
    (void)arg;
    double p[PJ_DECKS] = { 100, 100, 100, 100 }, b[PJ_DECKS] = { 120, 120, 120, 120 };
    int pl[PJ_DECKS] = { 0, 1, 0, 1 };
    uint32_t c[PJ_DECKS] = { 1, 1, 1, 1 };
    uint32_t now = 1000;
    unsigned i = 0;
    while (!atomic_load(&t_stop)) {
        atomic_store(&t_clk, now);
        dj_work(p, b, pl, c, now, NULL);
        now += 3;
        if (++i % 400 == 0)
            c[0]++;
        if (i % 3 == 0)
            p[0] += 0.01;
    }
    return NULL;
}

static void test_threads(void)
{
    for (int i = 0; i < 3; i++)
        tfac[i].vt = FW_FACADE_VT;
    dj_init(t_call);
    dj_set_clock(t_clock);
    atomic_store(&t_clk, 1000);
    atomic_store(&t_stop, 0);
    pthread_t h, u, w;
    pthread_create(&h, NULL, t_hook, NULL);
    pthread_create(&u, NULL, t_ui, NULL);
    pthread_create(&w, NULL, t_worker, NULL);
    struct timespec ts = { 0, 200 * 1000 * 1000 };
    nanosleep(&ts, NULL);
    atomic_store(&t_stop, 1);
    pthread_join(h, NULL);
    pthread_join(u, NULL);
    pthread_join(w, NULL);
    CHECK(atomic_load(&t_calls) > 0);
    CHECK(atomic_load(&t_bad) == 0);
}

/* ---- 1.0: four decks ---- */
static void test_four_decks_own_verdicts(void)
{
    setup();
    jump_req r = req2(22.0, 1); /* 11 s at 120 BPM */
    int s2 = rq(2, &r, 1000), s3 = rq(3, &r, 1000);
    CHECK(s2 > 0 && s3 > 0);
    CHECK(work(1000) == 0);
    CHECK(nrec == 2 && rec[0].self == &fac[2] && rec[1].self == &fac[3]); /* each call goes to its own object */
    pos[2] += 11.0; /* the fake moves each deck exactly */
    pos[3] += 11.0;
    CHECK(work(1001) == 0);
    CHECK(evs[2] == DJ_EV_PASS && evs[3] == DJ_EV_PASS);
    CHECK(evs[0] == DJ_EV_NONE && evs[1] == DJ_EV_NONE);
    CHECK(dj_ev_seq(2) == (uint32_t)s2 && dj_ev_seq(3) == (uint32_t)s3);
    CHECK(work(1100) == 0 && evs[2] == DJ_EV_NONE && evs[3] == DJ_EV_NONE);
    for (int d = 0; d < PJ_DECKS; d++)
        CHECK(dj_state(d) == DJ_OFF_NONE);
    /* decks 3 and 4 have their own gap and their own request numbers */
    CHECK(rq(2, &r, 1100) == 0); /* JUMP_GAP_MS: too soon after its last */
    CHECK(rq(2, &r, 1400) == s2 + 1);
    CHECK(rq(3, &r, 1400) == s3 + 1);
}

static void test_other_deck_copy_any_of_three(void)
{
    for (int other = 1; other < PJ_DECKS; other++) {
        setup();
        jump_req r = req2(22.0, 1);
        int sq = rq(0, &r, 1000);
        CHECK(sq > 0);
        CHECK(work(1000) == 0);
        CHECK(nrec == 1 && rec[0].self == &fac[0]);
        pos[other] += 11.0; /* the call went to the wrong deck: it moved instead of deck 0 */
        CHECK(work(1001) == 0 && work(1000 + OTHER_JUDGE_MS - 1) == 0); /* 1.0.2 (F2): judged from the landing + OTHER_JUDGE_MS */
        CHECK(work(1000 + OTHER_JUDGE_MS) == 1);
        CHECK(evs[0] == DJ_EV_FAIL && dj_ev_seq(0) == (uint32_t)sq);
        for (int d = 0; d < PJ_DECKS; d++)
            CHECK(dj_state(d) == DJ_OFF_FAILED);
    }
    /* a deck of the other three that has a request of its own in flight is not a wrong-deck jump */
    setup();
    jump_req r = req2(22.0, 1);
    CHECK(rq(0, &r, 1000) > 0 && rq(3, &r, 1000) > 0);
    work(1000);
    pos[3] += 11.0;
    CHECK(work(1001) == 0 && evs[3] == DJ_EV_PASS && evs[0] == DJ_EV_NONE);
    /* a track change on one of the other three explains its move */
    setup();
    CHECK(rq(1, &r, 1000) > 0);
    work(1000);
    cid[2]++;
    pos[2] += 11.0;
    CHECK(work(1001) == 0 && evs[1] == DJ_EV_NONE && dj_state(1) == DJ_OFF_NONE);
    /* and each other deck's own rate counts: deck 2 plays at 1.5 times, which is not a jump */
    setup();
    r = req2(22.0, 1);
    r.other_rate[2] = 1.5;
    playing[2] = 1;
    CHECK(rq(0, &r, 1000) > 0);
    work(1000);
    pos[2] += 1.5 * 0.1;
    CHECK(work(1100) == 0 && dj_state(0) == DJ_OFF_NONE);
}

/* ---- timed requests (Task 4): called by the worker inside a window of the deck's track seconds ---- */

/* A 20-beat forward jump on a 120 BPM grid (0.5 s a beat), to be called with the position in [at, last]. rate is
 * left at a wrong value on purpose: a timed request takes its rates from the live bpm at the call. */
static jump_req reqt(double at, double last)
{
    jump_req r = reqg(20.0, 1, 120.0);
    r.beat[0] = jump_beat(20, 1);
    r.timed = 1;
    r.at_s = at;
    r.last_s = last;
    r.spb0_s = 0.5;
    r.rate = 0.0;
    return r;
}

static void timed_setup(void)
{
    setup();
    playing[0] = 1;
    pos[0] = 9.9;
}

/* D20: the time of a deck's last call is published to the UI thread, for every deck on its own */
static void test_last_call_published(void)
{
    timed_setup();
    uint32_t ms = 77;
    CHECK(dj_last_call(0, &ms) == 0 && ms == 77 && dj_last_call(1, &ms) == 0 && dj_last_call(-1, &ms) == 0);
    jump_req rt = reqt(10.0, 10.4);
    CHECK(rq(0, &rt, 1000) > 0);
    pos[0] = 10.05;
    CHECK(work_mv(1700) == 0 && nrec == 1);
    CHECK(dj_last_call(0, &ms) == 1 && ms == 1700);
    CHECK(dj_last_call(1, &ms) == 0 && dj_last_call(PJ_DECKS, &ms) == 0);
    CHECK(dj_last_call(0, NULL) == 1);
}

static void test_timed_waits_then_fires(void)
{
    timed_setup();
    jump_req rt = reqt(10.0, 10.4);
    int sq = rq(0, &rt, 1000);
    CHECK(sq > 0);
    CHECK(dj_fired_seq(0) == 0);
    CHECK(work(1000) == 0 && nrec == 0 && evs[0] == DJ_EV_NONE); /* before the window */
    CHECK(work(1500) == 0 && nrec == 0);                         /* a late worker is no reason to call */
    CHECK(rq(0, &rt, 1600) == 0);                                /* refused while it is queued */
    pos[0] = 10.05;
    CHECK(work_mv(1700) == 0);
    CHECK(nrec == 1 && rec[0].beat == jump_beat(20, 1) && rec[0].dir == JUMP_FWD && rec[0].self == &fac[0]);
    CHECK(dj_fired_seq(0) == (uint32_t)sq && dj_fired_seq(1) == 0);
    CHECK(rq(0, &rt, 1700) == 0);                                /* refused while it is being checked */
    /* a Q-on call takes effect on the next beat: here 0.47 s later the deck is 10 s ahead of where it would have been
       (a real Q-on call is made QBAR_LEAD_MS before the bar, so the wait is shorter; the check only needs the jump) */
    pos[0] = 10.05 + 0.47 + 10.0;
    CHECK(work(1700 + 470) == 0);
    CHECK(evs[0] == DJ_EV_PASS && dj_ev_seq(0) == (uint32_t)sq);
    CHECK(nrec == 1 && dj_state(0) == DJ_OFF_NONE);
    /* the window edges are inclusive */
    timed_setup();
    pos[0] = 10.0;
    CHECK(rq(0, &rt, 3000) > 0);
    CHECK(work_mv(3000) == 0 && nrec == 1);
    timed_setup();
    pos[0] = 10.4;
    CHECK(rq(0, &rt, 3000) > 0);
    CHECK(work_mv(3000) == 0 && nrec == 1 && evs[0] == DJ_EV_NONE);
}

/* F1: the flag says "moved in the last 250 ms": a deck that stands still reads 1 for a while. A timed request must not
 * fire for a deck whose position is not moving, whatever the flag says. */
static void test_f1_timed_needs_motion(void)
{
    timed_setup();
    jump_req rt = reqt(10.0, 10.4);
    CHECK(rq(0, &rt, 1000) > 0);
    pos[0] = 10.05; /* standing inside the window, flag 1 */
    for (uint32_t t = 1000; t < 1300; t += 5) CHECK(work(t) == 0 && nrec == 0 && evs[0] == DJ_EV_NONE);
    pos[0] = 10.052; /* it moves one playback step: now it fires */
    CHECK(work(1301) == 0 && nrec == 1);
    /* a deck that moved, then stood still for longer than WORKER_MOVE_MS: no call */
    timed_setup();
    CHECK(rq(0, &rt, 2000) > 0);
    pos[0] = 9.9;
    CHECK(work(2000) == 0 && nrec == 0);
    pos[0] = 9.902;
    CHECK(work(2001) == 0 && nrec == 0);
    pos[0] = 10.3; /* a jump into the window: the observed change is a jump, no call */
    CHECK(work(2002) == 0 && nrec == 0);
    pos[0] = 10.302; /* playback again, in the window */
    CHECK(work(2003) == 0 && nrec == 1);
    /* the step must be playback-like: just over MOVE_MAX_S is a jump */
    timed_setup();
    CHECK(rq(0, &rt, 3000) > 0);
    pos[0] = 9.9;
    CHECK(work(3000) == 0);
    pos[0] = 9.9 + MOVE_MAX_S + 0.001;
    CHECK(work(3001) == 0 && nrec == 0 && pos[0] > 10.0);
    /* and a backward step is no playback either */
    timed_setup();
    CHECK(rq(0, &rt, 4000) > 0);
    pos[0] = 10.2;
    CHECK(work(4000) == 0);
    pos[0] = 10.19;
    CHECK(work(4001) == 0 && nrec == 0);
    /* standing: the movement was WORKER_MOVE_MS ago and is not repeated */
    timed_setup();
    CHECK(rq(0, &rt, 5000) > 0);
    pos[0] = 10.05;
    CHECK(work(5000) == 0 && nrec == 0);
    pos[0] = 10.052;
    uint32_t t0 = 5000;
    /* one look at the step, then it stops: a call is made only while the step is fresh */
    CHECK(WORKER_MOVE_MS >= 1);
    CHECK(work(t0 + 1) == 0 && nrec == 1);
    /* a paused (immediate) request never needed motion */
    setup();
    playing[0] = 0;
    jump_req r = req2(22.0, 1);
    CHECK(rq(0, &r, 6000) > 0);
    CHECK(work(6001) == 0 && nrec == 1);
}

static void test_f1_timed_stale_motion(void)
{
    timed_setup();
    jump_req rt = reqt(10.0, 10.4);
    CHECK(rq(0, &rt, 1000) > 0);
    pos[0] = 9.99;
    CHECK(work(1000) == 0 && nrec == 0);
    pos[0] = 9.992; /* a playback step, outside the window */
    CHECK(work(1001) == 0 && nrec == 0);
    pos[0] = 10.0; /* ... the deck is at the window start but the last step is 8 ms away: still fresh */
    CHECK(work(1002) == 0 && nrec == 1);
    timed_setup();
    CHECK(rq(0, &rt, 2000) > 0);
    pos[0] = 9.99;
    CHECK(work(2000) == 0 && nrec == 0);
    pos[0] = 9.992;
    CHECK(work(2001) == 0 && nrec == 0);
    pos[0] = 9.992; /* stands from here on; the window is entered by a jump after the step went stale: no call */
    CHECK(work(2001 + WORKER_MOVE_MS + 5) == 0 && nrec == 0);
    pos[0] = 10.2; /* a jump into the window: not playback */
    CHECK(work(2001 + WORKER_MOVE_MS + 6) == 0 && nrec == 0);
    for (uint32_t t = 2001 + WORKER_MOVE_MS + 7; t < 2001 + 3 * WORKER_MOVE_MS; t++) CHECK(work(t) == 0 && nrec == 0);
}

/* 1.0.2 (review F1): a jump of more than PA_DEV_BEATS beats while a timed request waits (a hot cue, a memory cue, a
 * BEAT JUMP) ends it without a call, even when it lands inside the window and the deck plays on from there: the deck is
 * no longer where the request was made for. The UI's own deviation rule would cancel it only at its next tick. */
static void test_f1_cue_into_window_drops(void)
{
    /* QUANTIZE off: the window is [bar - 3 ms, bar + 12 ms]; the deck plays 13 s before it, then a cue onto the bar */
    timed_setup();
    jump_req rt = reqt(23.0 - 0.003, 23.0 + 0.012);
    int sq = rq(0, &rt, 1000);
    CHECK(sq > 0);
    pos[0] = 10.0;
    CHECK(work_mv(1000) == 0 && nrec == 0 && evs[0] == DJ_EV_NONE);
    pos[0] = 23.0;
    CHECK(work(1001) == 0 && nrec == 0);
    CHECK(evs[0] == DJ_EV_DROP && dj_ev_seq(0) == (uint32_t)sq);
    pos[0] = 23.003; /* it plays on from the cue, inside the window */
    CHECK(work(1004) == 0 && nrec == 0 && evs[0] == DJ_EV_NONE);
    CHECK(dj_fired_seq(0) == 0 && dj_cancel(0, (uint32_t)sq) == DJ_CXL_GONE);
    /* a cue back by more than a beat, before the window: the same */
    timed_setup();
    rt = reqt(10.0, 10.4);
    sq = rq(0, &rt, 2000);
    CHECK(sq > 0);
    pos[0] = 9.95;
    CHECK(work_mv(2000) == 0 && nrec == 0);
    pos[0] = 5.0;
    CHECK(work(2001) == 0 && nrec == 0 && evs[0] == DJ_EV_DROP && dj_ev_seq(0) == (uint32_t)sq);
    /* a jump of at most PA_DEV_BEATS beats is left to the UI's rule: the request stays and fires on playback */
    timed_setup();
    sq = rq(0, &rt, 3000);
    CHECK(sq > 0);
    pos[0] = 9.6;
    CHECK(work_mv(3000) == 0);
    pos[0] = 10.05; /* 0.45 s = 0.9 beat ahead */
    CHECK(work(3001) == 0 && nrec == 0 && evs[0] == DJ_EV_NONE);
    pos[0] = 10.052;
    CHECK(work(3002) == 0 && nrec == 1);
}

/* M1 (1.0.2 review): a worker pass delayed by more than a beat of track time saw the deck play, not a cue: a forward
 * change of up to MAX_RATE times the time between the two looks (the widest tempo range) does not end the request */
static void test_m1_stalled_pass_is_no_cue(void)
{
    timed_setup();
    jump_req rt = reqt(9.7015, 10.1);
    int sq = rq(0, &rt, 4000);
    CHECK(sq > 0);
    pos[0] = 9.0;
    CHECK(work_mv(4000) == 0);
    pos[0] = 9.7; /* 400 ms later (a stalled pass): 1.4 beats on, as at +75 % */
    CHECK(work(4400) == 0 && nrec == 0 && evs[0] == DJ_EV_NONE);
    pos[0] = 9.701;
    CHECK(work(4401) == 0 && nrec == 0 && evs[0] == DJ_EV_NONE);
    pos[0] = 9.702;
    CHECK(work(4402) == 0 && nrec == 1);
    /* a forward change of more than that is still a cue */
    timed_setup();
    sq = rq(0, &rt, 5000);
    CHECK(sq > 0);
    pos[0] = 8.0;
    CHECK(work_mv(5000) == 0);
    pos[0] = 9.7; /* 1.7 s of track in 400 ms */
    CHECK(work(5400) == 0 && nrec == 0 && evs[0] == DJ_EV_DROP && dj_ev_seq(0) == (uint32_t)sq);
}

/* 1.0.2 (review F2): with QUANTIZE on the call goes out QBAR_LEAD_MS before the bar and the deck plays on until it lands
 * there. Another deck that wraps a loop of the jump's length in that time is not "our jump made on the wrong deck": the
 * other-deck rule judges only from the bar + OTHER_JUDGE_MS on, when the target had its chance to land. */
static jump_req req_repeat16(void)
{
    jump_req r = reqg(-16.0, 1, 120.0); /* a Repeat of 16 beats on a 0.5 s grid: -8 s */
    r.beat[0] = jump_beat(16, 1);
    r.timed = 1;
    r.bar_s = 20.0;
    r.at_s = 20.0 - QBAR_LEAD_MS / 1000.0;
    r.last_s = 20.0 - QBAR_LAST_MS / 1000.0;
    r.spb0_s = 0.5;
    r.rate = 0.0;
    r.other_spb_s[1] = 0.5; /* deck 1: the same grid */
    return r;
}
static void test_f2_loop_wrap_before_the_bar(void)
{
    for (int late = 0; late < 2; late++) { /* deck 1 wraps at bar - 40 ms, or at bar - 3 ms */
        timed_setup();
        playing[1] = 1;
        pos[1] = 50.0;
        jump_req rt = req_repeat16();
        int sq = rq(0, &rt, 1000);
        CHECK(sq > 0);
        pos[0] = 19.93;
        CHECK(work_mv(1000) == 0 && nrec == 1); /* the call, 70 ms before the bar */
        uint32_t wrap = late ? 1067 : 1030;
        for (uint32_t t = 1001; t < 1070; t++) {
            pos[0] = 19.93 + (t - 1000) / 1000.0;
            pos[1] = 50.0 + (t - 1000) / 1000.0 - (t >= wrap ? 8.0 : 0.0); /* a 16-beat loop wraps back 8 s */
            CHECK(work(t) == 0 && evs[0] == DJ_EV_NONE);
        }
        pos[0] = 20.0 - 8.0; /* the target lands on the bar */
        pos[1] = 50.07 - 8.0;
        CHECK(work(1070) == 0 && evs[0] == DJ_EV_PASS && dj_ev_seq(0) == (uint32_t)sq);
        CHECK(dj_state(0) == DJ_OFF_NONE && dj_state(1) == DJ_OFF_NONE);
    }
    /* control: the target never lands while deck 1 made exactly our jump: a failure once the bar + OTHER_JUDGE_MS passed */
    timed_setup();
    playing[1] = 1;
    pos[1] = 50.0;
    jump_req rt = req_repeat16();
    CHECK(rq(0, &rt, 1000) > 0);
    pos[0] = 19.93;
    CHECK(work_mv(1000) == 0 && nrec == 1);
    int failed_at = 0;
    for (uint32_t t = 1001; t < 1200 && !failed_at; t++) {
        pos[0] = 19.93 + (t - 1000) / 1000.0;
        pos[1] = 50.0 + (t - 1000) / 1000.0 - (t >= 1030 ? 8.0 : 0.0);
        if (work(t) == 1) failed_at = (int)t;
    }
    CHECK(failed_at == 1070 + OTHER_JUDGE_MS && evs[0] == DJ_EV_FAIL && dj_state(0) == DJ_OFF_FAILED);
}

/* 1.0.2 (review F5): a paused jump (PR_NOW) on a deck that stopped a moment ago: its flag still reads 1 ("moved in the
 * last 250 ms"), but the UI found it standing. The check runs as for a paused deck: exact to CHECK_TOL_MS with the
 * corrective call, not the playing deck's one-beat tolerance. */
static void test_f5_paused_request_checked_as_paused(void)
{
    setup();
    bpm[0] = bpm[1] = 125.0;
    playing[0] = 1; /* the stale flag */
    jump_req r = reqg(22.4, 2, 125.0);
    r.paused = 1;
    CHECK(rq(0, &r, 1000) > 0);
    CHECK(work(1000) == 0 && nrec == 2);
    pos[0] = 100.0 + 10.700; /* 52 ms short: within a beat, but not exact */
    CHECK(work(1100) == 0 && evs[0] == DJ_EV_NONE);
    playing[0] = 0; /* the flag clears */
    CHECK(work(1499) == 0 && nrec == 2);
    CHECK(work(1500) == 0 && nrec == 3); /* the corrective call */
    CHECK(rec[2].beat == 0x03E8006Cu && rec[2].dir == JUMP_FWD);
    pos[0] = 100.0 + 10.752;
    CHECK(work(1600) == 0 && evs[0] == DJ_EV_PASS);
    /* a timed request is a playing deck's: paused is 0 there (as jump_at_bar leaves it; reqt here), the check is a playing one */
    setup();
    playing[0] = 1;
    pos[0] = 9.9;
    jump_req rt = reqt(10.0, 10.4);
    CHECK(rt.paused == 0 && rq(0, &rt, 1000) > 0);
    pos[0] = 10.05;
    CHECK(work_mv(1100) == 0 && nrec == 1);
    pos[0] = 10.05 + 0.1 + 10.0 - 0.2; /* 0.4 beat off: a playing deck passes within its tolerance */
    CHECK(work(1200) == 0 && evs[0] == DJ_EV_PASS);
}

static void test_timed_bad_args(void)
{
    timed_setup();
    jump_req rt = reqt(10.0, 10.4);
    rt.at_s = NAN;
    CHECK(rq(0, &rt, 1000) == 0);
    rt = reqt(10.0, 10.4);
    rt.last_s = 9.9; /* the window ends before it starts */
    CHECK(rq(0, &rt, 1000) == 0);
    rt = reqt(10.0, 10.4);
    rt.spb0_s = 0.0;
    CHECK(rq(0, &rt, 1000) == 0);
    rt = reqt(10.0, 10.4);
    rt.spb0_s = NAN;
    CHECK(rq(0, &rt, 1000) == 0);
    rt = reqt(10.0, 10.4);
    CHECK(rq(0, &rt, 1000) > 0); /* and the good one still goes */
}

static void test_timed_late(void)
{
    timed_setup();
    jump_req rt = reqt(10.0, 10.04);
    int sq = rq(0, &rt, 1000);
    CHECK(sq > 0);
    CHECK(work(1000) == 0 && nrec == 0);
    pos[0] = 10.05; /* a late worker: just over MOVE_MAX_S (a jump smaller than a beat) past the whole window */
    CHECK(work(1100) == 0); /* a late request is no failure and no miss */
    CHECK(nrec == 0 && evs[0] == DJ_EV_LATE && dj_ev_seq(0) == (uint32_t)sq);
    CHECK(dj_fired_seq(0) == 0);
    CHECK(work(1101) == 0 && evs[0] == DJ_EV_NONE); /* once */
    CHECK(rq(0, &rt, 1200) > 0);                    /* the slot is free */
    CHECK(dj_state(0) == DJ_OFF_NONE);
    /* a jump of more than a beat over the whole window is a cue (1.0.2, review F1): dropped, not late */
    timed_setup();
    rt = reqt(10.0, 10.4);
    pos[0] = 9.0;
    CHECK(rq(0, &rt, 2000) > 0);
    CHECK(work(2000) == 0 && nrec == 0);
    pos[0] = 11.0;
    CHECK(work(2001) == 0 && nrec == 0 && evs[0] == DJ_EV_DROP);
}

static void test_timed_cancel(void)
{
    timed_setup();
    jump_req rt = reqt(10.0, 10.4);
    int sq = rq(0, &rt, 1000);
    CHECK(sq > 0);
    CHECK(dj_cancel(0, (uint32_t)sq + 1) == DJ_CXL_GONE); /* not that request */
    CHECK(dj_cancel(1, (uint32_t)sq) == DJ_CXL_GONE);     /* not that deck */
    CHECK(dj_cancel(0, 0) == DJ_CXL_GONE);
    CHECK(dj_cancel(-1, (uint32_t)sq) == DJ_CXL_GONE && dj_cancel(PJ_DECKS, (uint32_t)sq) == DJ_CXL_GONE);
    CHECK(dj_cancel(0, (uint32_t)sq) == DJ_CXL_WITHDRAWN);
    CHECK(dj_cancel(0, (uint32_t)sq) == DJ_CXL_GONE);     /* a second time: nothing in flight */
    pos[0] = 10.05;
    CHECK(work(1100) == 0);
    CHECK(nrec == 0 && evs[0] == DJ_EV_NONE && dj_fired_seq(0) == 0); /* no call, no verdict */
    int sq2 = rq(0, &rt, 1200);                 /* the slot is free at once, no gap */
    CHECK(sq2 > 0 && sq2 != sq);
    CHECK(dj_cancel(0, (uint32_t)sq) == DJ_CXL_GONE); /* the old number does not withdraw the new request */
    CHECK(work_mv(1300) == 0 && nrec == 1 && dj_fired_seq(0) == (uint32_t)sq2);
}

/* the three answers of dj_cancel, from the request's state */
static int ac_answer = 99;
static uint32_t ac_seq;
static void hook_cancel_in_firing(int deck)
{
    if (deck == 0) ac_answer = dj_cancel(0, ac_seq); /* the worker has claimed the request: it is FIRING, g_fired not stored yet */
}
static void test_cancel_tri_state(void)
{
    jump_req rt = reqt(10.0, 10.4);
    /* WITHDRAWN: queued */
    timed_setup();
    int sq = rq(0, &rt, 1000);
    CHECK(dj_cancel(0, (uint32_t)sq) == DJ_CXL_WITHDRAWN && DJ_CXL_WITHDRAWN == 1);
    /* CLAIMED while FIRING: the worker claimed it and has not stored dj_fired_seq or called yet */
    timed_setup();
    sq = rq(0, &rt, 1000);
    ac_seq = (uint32_t)sq;
    ac_answer = 99;
    dj_test_after_claim = hook_cancel_in_firing;
    pos[0] = 10.05;
    CHECK(work_mv(1100) == 0);
    dj_test_after_claim = NULL;
    CHECK(ac_answer == DJ_CXL_CLAIMED && DJ_CXL_CLAIMED == 0);
    CHECK(nrec == 1 && dj_fired_seq(0) == (uint32_t)sq); /* the call was made all the same */
    /* GONE: it ended with no call (late), and one that never was */
    timed_setup();
    sq = rq(0, &rt, 1000);
    pos[0] = 11.0;
    CHECK(work(1100) == 0 && evs[0] == DJ_EV_LATE && nrec == 0);
    CHECK(dj_cancel(0, (uint32_t)sq) == DJ_CXL_GONE && DJ_CXL_GONE == -1);
    CHECK(dj_cancel(0, (uint32_t)sq + 7) == DJ_CXL_GONE);
}

static void test_cancel_after_fire(void)
{
    timed_setup();
    jump_req rt = reqt(10.0, 10.4);
    int sq = rq(0, &rt, 1000);
    CHECK(sq > 0);
    pos[0] = 10.05;
    CHECK(work_mv(1100) == 0 && nrec == 1);
    CHECK(dj_cancel(0, (uint32_t)sq) == DJ_CXL_CLAIMED); /* too late: the call is out */
    CHECK(rq(0, &rt, 1200) == 0);           /* and the check still holds the slot */
    pos[0] = 10.05 + 0.47 + 10.0;
    CHECK(work(1100 + 470) == 0);
    CHECK(evs[0] == DJ_EV_PASS && dj_ev_seq(0) == (uint32_t)sq);
    CHECK(dj_cancel(0, (uint32_t)sq) == DJ_CXL_CLAIMED); /* and after the verdict: its call was made */
    /* the check also runs to a miss: the deck did not move */
    timed_setup();
    int sq3 = rq(0, &rt, 3000);
    CHECK(sq3 > 0);
    pos[0] = 10.05;
    CHECK(work_mv(3100) == 0 && nrec == 1);
    CHECK(dj_cancel(0, (uint32_t)sq3) == DJ_CXL_CLAIMED);
    pos[0] += 1.0; /* one second of normal playback in the 1 s window */
    CHECK(work(4100) == 2);
    CHECK(evs[0] == DJ_EV_MISS && dj_ev_seq(0) == (uint32_t)sq3);
}

static void test_timed_ignores_gap_and_age(void)
{
    setup();
    jump_req r = req2(22.0, 1);
    CHECK(rq(0, &r, 1000) > 0);
    CHECK(work(1000) == 0 && nrec == 1);
    pos[0] += 11.0;
    CHECK(work(1010) == 0 && evs[0] == DJ_EV_PASS);
    CHECK(rq(0, &r, 1050) == 0); /* an immediate request is held back by JUMP_GAP_MS ... */
    playing[0] = 1;
    pos[0] = 9.9;
    CHECK(work(1050) == 0); /* the worker sees the deck there before the request (a jump while one waits ends it) */
    jump_req rt = reqt(10.0, 10.4);
    int sq = rq(0, &rt, 1100); /* ... a timed one 100 ms after it is not */
    CHECK(sq > 0);
    /* queued 5 s before its window it still fires: no REQ_MAX_AGE_MS */
    CHECK(work(1100 + 4000) == 0 && nrec == 1);
    pos[0] = 10.05;
    CHECK(work_mv(1100 + 5000) == 0);
    CHECK(nrec == 2 && dj_fired_seq(0) == (uint32_t)sq);
    /* and the timed request did not start a JUMP_GAP_MS for the immediate ones */
    setup();
    playing[0] = 1;
    pos[0] = 9.9;
    CHECK(rq(0, &rt, 1000) > 0);
    CHECK(dj_cancel(0, 1) == 1);
    r = req2(22.0, 1);
    playing[0] = 0;
    CHECK(rq(0, &r, 1010) > 0);
}

static void test_timed_drop_on_stop_or_load(void)
{
    jump_req rt = reqt(10.0, 10.4);
    /* not playing */
    timed_setup();
    int sq = rq(0, &rt, 1000);
    CHECK(sq > 0);
    playing[0] = 0;
    pos[0] = 10.05;
    CHECK(work(1100) == 0);
    CHECK(nrec == 0 && evs[0] == DJ_EV_DROP && dj_ev_seq(0) == (uint32_t)sq);
    CHECK(rq(0, &rt, 1200) > 0); /* the slot is free */
    /* a track load */
    timed_setup();
    sq = rq(0, &rt, 1000);
    CHECK(sq > 0);
    CHECK(work(1000) == 0 && evs[0] == DJ_EV_NONE);
    cid[0] = 8;
    pos[0] = 10.05;
    CHECK(work(1100) == 0);
    CHECK(nrec == 0 && evs[0] == DJ_EV_DROP && dj_ev_seq(0) == (uint32_t)sq);
    CHECK(rq(0, &rt, 1200) > 0);
    /* another deck's load or stop is not ours */
    timed_setup();
    CHECK(rq(0, &rt, 1000) > 0);
    cid[1] = 9;
    playing[1] = 0;
    pos[0] = 10.05;
    CHECK(work_mv(1100) == 0 && nrec == 1 && evs[0] == DJ_EV_NONE);
}

/* D20: the playing flag reads wrong for a while after a call of this deck */
static void test_timed_playflag_hold(void)
{
    setup();
    jump_req r = req2(22.0, 1);
    CHECK(rq(0, &r, 1000) > 0); /* an immediate jump, called at 1000 */
    CHECK(work(1000) == 0 && nrec == 1);
    pos[0] += 11.0;
    CHECK(work(1010) == 0 && evs[0] == DJ_EV_PASS);
    pos[0] = 9.9; /* the deck reads "paused" for 400 ms after its call */
    CHECK(work(1050) == 0); /* the worker sees the deck there before the request (a jump while one waits ends it) */
    jump_req rt = reqt(10.0, 10.4);
    int sq = rq(0, &rt, 1100);
    CHECK(sq > 0);
    CHECK(work(1399) == 0 && evs[0] == DJ_EV_NONE); /* inside the hold: not a stop */
    CHECK(dj_cancel(0, (uint32_t)sq + 100) == DJ_CXL_GONE && rq(0, &rt, 1399) == 0); /* still queued */
    CHECK(work(1400) == 0);
    CHECK(nrec == 1 && evs[0] == DJ_EV_DROP && dj_ev_seq(0) == (uint32_t)sq); /* after it: a stop */
    /* a deck that never had a call has no hold */
    setup();
    pos[0] = 9.9;
    CHECK(rq(0, &rt, 100) > 0);
    CHECK(work(100) == 0 && evs[0] == DJ_EV_DROP);
    /* the timed call itself starts a hold */
    timed_setup();
    CHECK(rq(0, &rt, 5000) > 0);
    pos[0] = 10.05;
    CHECK(work_mv(5100) == 0 && nrec == 1);
    pos[0] = 10.05 + 0.2 + 10.0;
    CHECK(work(5300) == 0 && evs[0] == DJ_EV_PASS);
    playing[0] = 0;
    pos[0] = 9.9;
    CHECK(work(5300) == 0 && evs[0] == DJ_EV_NONE); /* the worker sees the deck there before the request */
    CHECK(rq(0, &rt, 5300) > 0);
    CHECK(work(5499) == 0 && evs[0] == DJ_EV_NONE); /* 399 ms after the call at 5100: inside the hold */
    CHECK(work(5500) == 0 && evs[0] == DJ_EV_DROP); /* 400 ms after it: a stop */
}

static void test_timed_rate_from_live_bpm(void)
{
    /* queued at 120 BPM, called at 180: the check expects the move at rate 180 * 0.5 / 60 = 1.5. A 1-beat jump
       passes within 0.25 s, and at rate 1.0 the position below would be 0.3 s off. */
    timed_setup();
    jump_req rt = reqt(10.0, 10.4);
    rt.n = 1;
    rt.beat[0] = jump_beat(1, 1);
    rt.delta_beats = 1.0;
    rt.delta_s = 0.5;
    rt.rate = 1.0; /* the request-time rate is not used */
    int sq = rq(0, &rt, 1000);
    CHECK(sq > 0);
    bpm[0] = 180.0;
    pos[0] = 10.05;
    CHECK(work_mv(1100) == 0 && nrec == 1);
    pos[0] = 10.05 + 0.5 + 1.5 * 0.6;
    CHECK(work(1700) == 0);
    CHECK(evs[0] == DJ_EV_PASS && dj_ev_seq(0) == (uint32_t)sq);
    /* the same position with the tempo unchanged is not a pass at that time */
    timed_setup();
    CHECK(rq(0, &rt, 3000) > 0);
    pos[0] = 10.05;
    CHECK(work_mv(3100) == 0 && nrec == 1);
    pos[0] = 10.05 + 0.5 + 1.5 * 0.6;
    CHECK(work(3700) == 0 && evs[0] == DJ_EV_NONE);
    /* a bad live tempo at the call: dropped, no call */
    timed_setup();
    CHECK(rq(0, &rt, 5000) > 0);
    bpm[0] = 0.0;
    pos[0] = 10.05;
    CHECK(work_mv(5100) == 0 && nrec == 0 && evs[0] == DJ_EV_DROP);
}

/* ---- fix round 1: the worker's claim is bound to the request it looked at ---- */

static int hook_runs, hook_stage;
static jump_req hook_next;
static int hook_cancel_seq, hook_new_seq;
static void hook_swap(int deck)
{
    if (deck != 0 || hook_runs++) /* once */
        return;
    hook_cancel_seq = dj_cancel(0, 1);   /* the UI withdraws request 1 ... */
    hook_new_seq = rq(0, &hook_next, 1001); /* ... and queues request 2 in its slot */
    hook_stage = 1;
}

static void test_claim_bound_to_looked_at_request(void)
{
    /* (a) the worker decides LATE from request 1's window; request 1 is withdrawn and request 2 queued before
       it claims: request 2 must not be ended on request 1's data */
    timed_setup();
    jump_req a = reqt(10.0, 10.4);
    hook_next = reqt(20.0, 20.4);
    hook_runs = hook_stage = 0;
    dj_test_before_claim = hook_swap;
    CHECK(rq(0, &a, 1000) == 1);
    pos[0] = 10.5;
    CHECK(work(1002) == 0);
    dj_test_before_claim = NULL;
    CHECK(hook_stage == 1 && hook_cancel_seq == 1 && hook_new_seq == 2);
    CHECK(nrec == 0 && evs[0] == DJ_EV_NONE); /* request 2 was not dropped as late */
    CHECK(dj_cancel(0, 2) == 1);              /* and it is still queued, so it can be withdrawn */

    /* (b) the same for a stop: DROP is decided from the flag, the claim must still be for request 1 */
    timed_setup();
    hook_runs = hook_stage = 0;
    dj_test_before_claim = hook_swap;
    CHECK(rq(0, &a, 1000) == 1);
    playing[0] = 0;
    CHECK(work(1002) == 0);
    dj_test_before_claim = NULL;
    CHECK(nrec == 0 && evs[0] == DJ_EV_NONE && hook_new_seq == 2);
    CHECK(dj_cancel(0, 2) == 1);

    /* (c) a call decided on request 1's window is not made for request 2; request 2 fires on its own look */
    timed_setup();
    hook_next = reqt(10.0, 10.4);
    hook_runs = hook_stage = 0;
    dj_test_before_claim = hook_swap;
    CHECK(rq(0, &a, 1000) == 1);
    pos[0] = 10.05;
    CHECK(work_mv(1002) == 0);
    dj_test_before_claim = NULL;
    CHECK(nrec == 0 && dj_fired_seq(0) == 0 && hook_new_seq == 2);
    CHECK(work_mv(1003) == 0 && nrec == 1 && dj_fired_seq(0) == 2);

    /* (d) an immediate request is claimed the same way */
    setup();
    jump_req im = req2(22.0, 1);
    hook_next = req2(22.0, 1);
    hook_runs = hook_stage = 0;
    dj_test_before_claim = hook_swap;
    CHECK(rq(0, &im, 1000) == 1);
    CHECK(work(1001) == 0);
    dj_test_before_claim = NULL;
    CHECK(nrec == 0 && hook_cancel_seq == 1);
}

/* cancel and requeue on one thread against a running worker: a request whose cancel won never makes a call, and
 * a call is only ever made for a request that was not cancelled */
enum { T2_N = 1 << 16 };
static atomic_uchar t2_cancelled[T2_N], t2_called[T2_N];
static atomic_int t2_stop;
static atomic_uint t2_bad;
static facade_t t2fac[4];
static void t2_call(void *self, uint32_t beat, int dir, int pause)
{
    (void)self; (void)beat; (void)dir; (void)pause;
    uint32_t s = dj_fired_seq(0);
    if (s == 0) atomic_fetch_add(&t2_bad, 1);
    atomic_store(&t2_called[s & (T2_N - 1)], 1);
}
static void *t2_worker(void *arg)
{
    (void)arg;
    double p[PJ_DECKS] = { 5, 100, 100, 100 }, b[PJ_DECKS] = { 120, 120, 120, 120 };
    int pl[PJ_DECKS] = { 1, 0, 0, 0 };
    uint32_t c[PJ_DECKS] = { 1, 1, 1, 1 }, now = 1000;
    while (!atomic_load(&t2_stop)) {
        dj_work(p, b, pl, c, now, NULL);
        now += 40; /* a check window ends quickly */
    }
    return NULL;
}
static void test_timed_cancel_stress(void)
{
    for (int i = 0; i < 4; i++) t2fac[i].vt = FW_FACADE_VT;
    dj_init(t2_call);
    for (int i = 0; i < 4; i++) dj_captured(i, &t2fac[i]);
    atomic_store(&t2_stop, 0);
    pthread_t w;
    pthread_create(&w, NULL, t2_worker, NULL);
    jump_req r = reqt(0.0, 1e9);
    struct timespec t0, t1;
    clock_gettime(CLOCK_MONOTONIC, &t0);
    unsigned cancelled = 0, issued = 0;
    for (;;) {
        clock_gettime(CLOCK_MONOTONIC, &t1);
        if (issued >= T2_N - 2 || (t1.tv_sec - t0.tv_sec) * 1000 + (t1.tv_nsec - t0.tv_nsec) / 1000000 > 400)
            break;
        dj_rearm();
        int sq = dj_request(0, &r, 1000);
        if (sq <= 0)
            continue;
        issued++;
        for (volatile int k = 0; k < (int)(issued % 200); k++) {}
        if (dj_cancel(0, (uint32_t)sq) == DJ_CXL_WITHDRAWN) {
            atomic_store(&t2_cancelled[(uint32_t)sq & (T2_N - 1)], 1);
            cancelled++;
        }
    }
    atomic_store(&t2_stop, 1);
    pthread_join(w, NULL);
    for (int i = 0; i < T2_N; i++)
        if (atomic_load(&t2_cancelled[i]) && atomic_load(&t2_called[i]))
            atomic_fetch_add(&t2_bad, 1);
    CHECK(atomic_load(&t2_bad) == 0);
    CHECK(issued > 0);
    (void)cancelled;
}

/* ---- the armed cue's pad call (design 3.11): a timed request with hot = kind makes one pad call, no beat jump ---- */

typedef struct { uintptr_t vt; int pad; } cfacade_t;
static cfacade_t cfac[4];
typedef struct { void *self; uint32_t kind, beh, slip; } hrec_t;
static hrec_t hrec[16];
static int nhrec;
static void fake_hc(void *self, uint32_t kind, uint32_t beh, uint32_t slip)
{
    if (nhrec < 16) hrec[nhrec] = (hrec_t){ self, kind, beh, slip };
    nhrec++;
}
static uintptr_t fake_word(uintptr_t addr)
{
    if (addr == (uintptr_t)FW_CUECTL_VT + 8u * FW_CUE_JUMP_SLOT) return FW_CUE_JUMP;
    return *(const uintptr_t *)addr;
}
static void hot_setup(void)
{
    timed_setup();
    nhrec = 0;
    hc_init(fake_hc, fake_word);
    for (int i = 0; i < 4; i++) {
        cfac[i].vt = FW_CUECTL_VT;
        hc_captured(i, &cfac[i]);
    }
}
/* the cue 10 s after the bar at 10.4 (the window [10.0, 10.4] stands for [bar - 18 ms, bar - 2 ms]) */
static jump_req reqh(int kind, double delta_s)
{
    jump_req r = reqt(10.0, 10.4);
    r.hot = kind;
    r.beat[0] = 0;
    r.delta_s = delta_s;
    r.delta_beats = delta_s / 0.5;
    r.bar_s = 10.42;
    return r;
}

static void test_hot_calls_the_pad(void)
{
    hot_setup();
    jump_req r = reqh(3, 10.0);
    int sq = rq(0, &r, 1000);
    CHECK(sq > 0);
    CHECK(work(1000) == 0 && nhrec == 0 && nrec == 0); /* before the window */
    pos[0] = 10.05;
    CHECK(work_mv(1100) == 0);
    CHECK(nhrec == 1 && nrec == 0);
    CHECK(hrec[0].self == &cfac[0] && hrec[0].kind == 3 && hrec[0].beh == 0 && hrec[0].slip == 0);
    CHECK(dj_fired_seq(0) == (uint32_t)sq);
    uint32_t ms = 0;
    CHECK(dj_last_call(0, &ms) == 1 && ms == 1100);
    /* the firmware moves the deck at the bar: 0.37 s of play to it, then 10 s further */
    pos[0] = 10.05 + 0.47 + 10.0;
    CHECK(work(1100 + 470) == 0);
    CHECK(evs[0] == DJ_EV_PASS && dj_ev_seq(0) == (uint32_t)sq && dj_state(0) == DJ_OFF_NONE);
    CHECK(nhrec == 1);
}

/* a pad request needs the cue facade (not the beat-jump one), a timed window and a kind 1..8 */
static void test_hot_request_rules(void)
{
    hot_setup();
    jump_req r = reqh(2, 10.0);
    cfac[0].vt = FW_FACADE_VT; /* not the cue facade */
    CHECK(rq(0, &r, 1000) == 0);
    cfac[0].vt = FW_CUECTL_VT;
    fac[0].vt = 0; /* the beat-jump facade is not needed */
    CHECK(rq(0, &r, 1000) > 0);
    hot_setup();
    r = reqh(9, 10.0);
    CHECK(rq(0, &r, 1000) == 0);
    r = reqh(0, 10.0);
    r.hot = -1;
    CHECK(rq(0, &r, 1000) == 0);
    r = reqh(1, 10.0);
    r.timed = 0;
    CHECK(rq(0, &r, 1000) == 0);
    CHECK(nhrec == 0 && nrec == 0);
}

/* the firmware lands on its own cue: a landing other than the one expected (an imprecise learned cue) or none is a miss,
 * never a failure (jumping stays on), and no corrective call follows */
static void test_hot_wrong_landing_is_a_miss(void)
{
    hot_setup();
    jump_req r = reqh(4, 10.0);
    int sq = rq(0, &r, 1000);
    pos[0] = 10.05;
    CHECK(work_mv(1100) == 0 && nhrec == 1);
    pos[0] = 10.05 + 0.47 + 3.0; /* somewhere else */
    CHECK(work(1570) == 0 && evs[0] == DJ_EV_NONE);
    pos[0] = 10.05 + 1.0 + 3.0;
    CHECK(work(1100 + 1000) == 2); /* a jump that did not happen (jumping stays on) */
    CHECK(evs[0] == DJ_EV_MISS && dj_ev_seq(0) == (uint32_t)sq);
    CHECK(dj_state(0) == DJ_OFF_NONE && nhrec == 1 && nrec == 0);
    /* nothing happened at all */
    hot_setup();
    r = reqh(4, 10.0);
    sq = rq(0, &r, 1000);
    pos[0] = 10.05;
    CHECK(work_mv(1100) == 0 && nhrec == 1);
    pos[0] = 10.05 + 1.0;
    CHECK(work(1100 + 1000) == 2);
    CHECK(evs[0] == DJ_EV_MISS && dj_state(0) == DJ_OFF_NONE && nrec == 0);
}

/* the cue on the deck's own beat at the event: the call still goes (a stored loop starts), and the deck that just plays
 * on passes */
static void test_hot_zero_change_passes(void)
{
    hot_setup();
    jump_req r = reqh(5, 0.0);
    int sq = rq(0, &r, 1000);
    CHECK(sq > 0);
    pos[0] = 10.05;
    CHECK(work_mv(1100) == 0 && nhrec == 1 && hrec[0].kind == 5);
    pos[0] = 10.05 + 0.47;
    CHECK(work(1570) == 0 && evs[0] == DJ_EV_PASS && dj_ev_seq(0) == (uint32_t)sq);
}

/* review C1: a landing elsewhere never turns jumping off, however often: a pad miss is not counted toward DJ_MISS_LIMIT,
 * neither alone nor after beat-jump misses */
static void hot_miss_at(uint32_t t, double b)
{
    jump_req r = reqh(4, 10.0);
    r.at_s += b;
    r.last_s += b;
    r.bar_s += b;
    pos[0] = 9.9 + b;
    work_mv(t);
    work_mv(t + 1);
    CHECK(rq(0, &r, t + 1) > 0);
    pos[0] = 10.05 + b;
    CHECK(work_mv(t + 100) == 0);
    pos[0] = 10.05 + 1.0 + 3.0 + b; /* landed elsewhere */
    CHECK(work(t + 100 + 1000) == 2 && evs[0] == DJ_EV_MISS);
}
static void test_hot_misses_never_turn_off(void)
{
    hot_setup();
    for (int k = 0; k < 4; k++) hot_miss_at(1000 + 5000u * (uint32_t)k, 100.0 * k);
    CHECK(dj_state(0) == DJ_OFF_NONE && dj_state(1) == DJ_OFF_NONE);
    /* two beat-jump misses, then a pad miss: still on (a third beat-jump miss would be the failure) */
    hot_setup();
    jump_req b = req2(22.0, 1);
    uint32_t t = 1000;
    for (int i = 0; i < 2; i++) {
        for (int d = 0; d < PJ_DECKS; d++) { pos[d] = 100.0; playing[d] = 0; }
        CHECK(rq(1, &b, t) > 0);
        work(t);
        CHECK(work(t + 500) == 2);
        t += 1000;
    }
    playing[0] = 1;
    hot_miss_at(t, 0.0);
    CHECK(dj_state(0) == DJ_OFF_NONE && dj_state(1) == DJ_OFF_NONE);
}

/* review M2: rules 2 to 4 (another deck made OUR jump) say nothing about a pad call: another deck would land on its own
 * cue. A pad call the firmware dropped while another deck wraps a loop of our change is a miss, not a failure */
static void test_hot_other_deck_rule_skipped(void)
{
    hot_setup();
    playing[1] = 1;
    pos[1] = 50.0;
    jump_req r = reqh(4, -2.0); /* the cue 4 beats back */
    r.other_spb_s[1] = 0.5;
    CHECK(rq(0, &r, 1000) > 0);
    pos[0] = 10.05;
    pos[1] = 50.0;
    CHECK(work_mv(1100) == 0 && nhrec == 1);
    pos[0] = 10.05 + 0.4; /* ours plays on: no jump */
    pos[1] = 50.0 + 0.4 - 2.0; /* deck 2 wraps a 4-beat loop: -2 s, our change */
    CHECK(work(1500) == 0 && evs[0] != DJ_EV_FAIL);
    pos[0] = 10.05 + 1.0;
    pos[1] = 50.0 + 1.0 - 2.0;
    CHECK(work(2100) == 2 && evs[0] == DJ_EV_MISS && dj_state(0) == DJ_OFF_NONE);
}

/* review M3: the facade is checked once, before the fired number; the call then goes out through that same checked
 * pointer. A facade that stops validating between two looks can no longer turn into "announced, then refused" */
static int g_valid_reads = -1; /* -1: always valid; else the facade reads that still validate */
static uintptr_t limited_word(uintptr_t addr)
{
    if (addr == (uintptr_t)FW_CUECTL_VT + 8u * FW_CUE_JUMP_SLOT) return FW_CUE_JUMP;
    if (g_valid_reads == 0) return 0x1234; /* not the vtable any more */
    if (g_valid_reads > 0) g_valid_reads--;
    return *(const uintptr_t *)addr;
}
static void test_hot_checked_once_then_called(void)
{
    hot_setup();
    hc_init(fake_hc, limited_word);
    for (int i = 0; i < 4; i++) hc_captured(i, &cfac[i]);
    jump_req r = reqh(6, 10.0);
    int sq = rq(0, &r, 1000);
    CHECK(sq > 0);
    pos[0] = 10.05;
    g_valid_reads = 1; /* one look validates, every later one fails */
    work_mv(1100);
    g_valid_reads = -1;
    CHECK(dj_state(0) == DJ_OFF_NONE); /* never a failure */
    CHECK((nhrec == 1 && dj_fired_seq(0) == (uint32_t)sq) || (nhrec == 0 && dj_fired_seq(0) == 0));
    CHECK(nhrec == 1); /* the look that validated is the one the call goes through */
    /* no look validates: dropped before the fired number, no call */
    hot_setup();
    hc_init(fake_hc, limited_word);
    for (int i = 0; i < 4; i++) hc_captured(i, &cfac[i]);
    sq = rq(0, &r, 1000);
    CHECK(sq > 0);
    pos[0] = 10.05;
    g_valid_reads = 0;
    work_mv(1100);
    g_valid_reads = -1;
    CHECK(nhrec == 0 && evs[0] == DJ_EV_DROP && dj_fired_seq(0) == 0 && dj_state(0) == DJ_OFF_NONE);
}

/* the cue facade that stopped validating before the call: no call, dropped */
static void test_hot_facade_gone_at_call(void)
{
    hot_setup();
    jump_req r = reqh(6, 10.0);
    int sq = rq(0, &r, 1000);
    CHECK(sq > 0);
    hc_captured(0, NULL);
    pos[0] = 10.05;
    CHECK(work_mv(1100) == 0);
    CHECK(nhrec == 0 && evs[0] == DJ_EV_DROP && dj_ev_seq(0) == (uint32_t)sq && dj_fired_seq(0) == 0);
    CHECK(dj_state(0) == DJ_OFF_NONE);
}

int main(void)
{
    test_not_captured();
    test_misses();
    test_other_deck_pitch();
    test_calls();
    test_bad_args();
    test_vtable();
    test_gap_and_pending();
    test_gap_wrap();
    test_playing_pass_fail();
    test_playing_window_100bpm();
    test_other_deck();
    test_content_change();
    test_paused_pass_at_once();
    test_paused_corrective();
    test_bpm_zero();
    test_state_change_drops();
    test_time_wrap_check();
    test_other_deck_events();
    test_corrective_after_failure();
    test_nan_position();
    test_facade_changes_between_calls();
    test_d2_paused_pitch();
    test_d2_playing_pitch();
    test_d2_playflag_hold();
    test_d2_other_deck_starts_in_hold();
    test_d2_other_rate();
    test_d3_verdicts();
    test_f2_other_deck_rule();
    test_f3_short_jump_tolerance();
    test_f1_request_age();
    test_f6_state_checks_facade();
    test_four_decks_own_verdicts();
    test_other_deck_copy_any_of_three();
    test_f1_timed_needs_motion();
    test_f1_timed_stale_motion();
    test_f1_cue_into_window_drops();
    test_m1_stalled_pass_is_no_cue();
    test_f2_loop_wrap_before_the_bar();
    test_f5_paused_request_checked_as_paused();
    test_timed_waits_then_fires();
    test_timed_bad_args();
    test_timed_late();
    test_timed_cancel();
    test_cancel_after_fire();
    test_timed_ignores_gap_and_age();
    test_timed_drop_on_stop_or_load();
    test_timed_playflag_hold();
    test_timed_rate_from_live_bpm();
    test_threads();
    test_claim_bound_to_looked_at_request();
    test_timed_cancel_stress();
    test_last_call_published();
    test_cancel_tri_state();
    test_hot_calls_the_pad();
    test_hot_request_rules();
    test_hot_wrong_landing_is_a_miss();
    test_hot_zero_change_passes();
    test_hot_facade_gone_at_call();
    test_hot_misses_never_turn_off();
    test_hot_other_deck_rule_skipped();
    test_hot_checked_once_then_called();
    if (fails) {
        fprintf(stderr, "test_deckjump: %d check(s) failed\n", fails);
        return 1;
    }
    printf("test_deckjump: ok\n");
    return 0;
}
