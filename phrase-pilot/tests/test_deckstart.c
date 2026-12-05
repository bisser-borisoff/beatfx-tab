/* SPDX-License-Identifier: GPL-3.0-only
 * Unit tests for deckstart.c: captured play/pause facades, the timed PLAY call, its check and the measured latency,
 * against a fake call function. All tests run in one process (so under TSan too). Deck 0 is the paused deck, deck 1 the
 * playing one; both at 120 BPM on a 0.5 s/beat grid, so a rate is 1.0. */
#include <math.h>
#include <pthread.h>
#include <stdatomic.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>

#include "deckjump.h"
#include "deckstart.h"
#include "hotcue.h"
#include "tunables.h"

static int fails, checks;
#define CHECK(c)                                                                  \
    do {                                                                          \
        checks++;                                                                 \
        if (!(c)) {                                                               \
            fprintf(stderr, "%s:%d: CHECK(%s) failed\n", __FILE__, __LINE__, #c); \
            fails++;                                                              \
        }                                                                         \
    } while (0)

typedef struct {
    uintptr_t vt; /* first word: FW_PLAYPAUSE_VT for a valid facade */
    int pad;
} facade_t;
static facade_t fac[4];

typedef struct { void *self; uint32_t a1, a2; } rec_t;
static rec_t rec[16];
static atomic_int nrec;
static void fake_call(void *self, uint32_t a1, uint32_t a2)
{
    int n = atomic_fetch_add(&nrec, 1);
    if (n < 16) rec[n] = (rec_t){ self, a1, a2 };
}

static double pos[PJ_DECKS], bpm[PJ_DECKS];
static int playing[PJ_DECKS];
static uint32_t cid[PJ_DECKS];
static int evs[PJ_DECKS];

#define TGT_AT 10.0 /* the paused deck's target (track s); it is parked on it, so its lead is 0 */
#define REF_AT 20.0 /* the playing deck's phrase change */

static void setup(void)
{
    atomic_store(&nrec, 0);
    ds_init(fake_call);
    dj_init(NULL); /* ds_work looks at dj_last_call: a clean slate */
    for (int i = 0; i < 4; i++) {
        fac[i].vt = FW_PLAYPAUSE_VT;
        ds_captured(i, &fac[i]);
        pos[i] = 5.0;
        bpm[i] = 120.0;
        playing[i] = 0;
        cid[i] = 7;
    }
    pos[0] = TGT_AT;
    pos[1] = 15.0;
    playing[1] = 1;
}
static ds_req mkreq(void)
{
    ds_req r;
    memset(&r, 0, sizeof r);
    r.ref = 1;
    r.ref_at_s = REF_AT;
    r.ref_spb_s = 0.5;
    r.tgt_at_s = TGT_AT;
    r.tgt_spb_s = 0.5;
    return r;
}
static int work(uint32_t now) { return ds_work(pos, bpm, playing, cid, now, evs); }
/* F1: a start needs the reference deck's position to be moving. work_mv is work() for a reference the test has put at its
 * position by assignment: a look 0.1 ms of track earlier comes first, so the look at the position itself is a playback
 * step. (A test that wants a standing or a jumping reference uses work().) */
static int work_mv(uint32_t now)
{
    double keep[PJ_DECKS];
    int evk[PJ_DECKS];
    for (int d = 0; d < PJ_DECKS; d++) {
        keep[d] = pos[d];
        if (playing[d]) pos[d] -= 0.0001;
    }
    ds_work(pos, bpm, playing, cid, now, evk);
    memcpy(pos, keep, sizeof pos);
    return work(now);
}
/* the playing deck's position at which x == -dx (dx seconds late), with the current latency */
static double ref_pos(double late_s) { return REF_AT - ds_latency_ms() / 1000.0 + late_s; }

static void test_ds_fires_on_time(void)
{
    setup();
    ds_req r = mkreq();
    int sq = ds_request(0, &r);
    CHECK(sq == 1 && ds_fired_seq(0) == 0);
    pos[1] = ref_pos(-0.004); /* x = +4 ms: not yet */
    CHECK(work(1000) == 0 && atomic_load(&nrec) == 0 && evs[0] == DS_EV_NONE);
    pos[1] = ref_pos(0.0005); /* x = -0.5 ms: in the window */
    CHECK(work(1004) == 0 && atomic_load(&nrec) == 1);
    CHECK(rec[0].self == &fac[0] && rec[0].a1 == PLAY_ARG1 && rec[0].a2 == PLAY_ARG2);
    CHECK(PLAY_ARG1 == 1 && PLAY_ARG2 == 0);
    CHECK(ds_fired_seq(0) == (uint32_t)sq);
    uint32_t ms = 0;
    CHECK(ds_last_call(0, &ms) == 1 && ms == 1004 && ds_last_call(1, &ms) == 0);
    pos[1] = ref_pos(0.0006);
    CHECK(work(1005) == 0 && atomic_load(&nrec) == 1); /* checking: no second call */
    /* the edges of the window: exactly START_LATE_MS late still fires */
    setup();
    r = mkreq();
    CHECK(ds_request(0, &r) == 1);
    pos[1] = ref_pos((double)START_LATE_MS / 1000.0 - 1e-6);
    CHECK(work_mv(2000) == 0 && atomic_load(&nrec) == 1);
}

/* F1: the playing (reference) deck must be moving by the worker's rule. A reference that stands still with its flag at 1
 * (just paused) inside the trigger zone never fires a start; one that jumped into the zone is not fired on at the
 * look that sees the jump. */
static void test_ds_ref_needs_motion(void)
{
    setup();
    ds_req r = mkreq();
    CHECK(ds_request(0, &r) == 1);
    pos[1] = ref_pos(0.0005); /* the reference stands inside the zone, flag 1 */
    for (uint32_t t = 1000; t < 1200; t += 5) CHECK(work(t) == 0 && atomic_load(&nrec) == 0 && evs[0] == DS_EV_NONE);
    pos[1] += 0.0004; /* it moves one playback step, still in the zone: now it starts */
    CHECK(work(1201) == 0 && atomic_load(&nrec) == 1);
    /* a reference that jumps into the zone: the look that sees the jump does not fire */
    setup();
    r = mkreq();
    CHECK(ds_request(0, &r) == 1);
    pos[1] = 15.0;
    CHECK(work(2000) == 0);
    pos[1] = 15.002;
    CHECK(work(2001) == 0 && atomic_load(&nrec) == 0);
    pos[1] = ref_pos(0.0005); /* hot cue into the zone: no call (and since 1.0.2 the start ends, test_ds_jump_drops) */
    CHECK(work(2002) == 0 && atomic_load(&nrec) == 0 && evs[0] == DS_EV_DROP);
    /* a reference whose last step is older than WORKER_MOVE_MS does not fire either: it reached the zone, nothing was
     * queued yet, it stands there */
    setup();
    pos[1] = ref_pos(-0.0195);
    CHECK(work(3000) == 0);
    pos[1] = ref_pos(0.0005); /* a playback step into the zone, no request yet */
    CHECK(work(3001) == 0 && atomic_load(&nrec) == 0);
    r = mkreq();
    CHECK(ds_request(0, &r) == 1);
    CHECK(work(3001 + WORKER_MOVE_MS - 1) == 0 && atomic_load(&nrec) == 1 && evs[0] == DS_EV_NONE); /* the step is still fresh */
    setup();
    pos[1] = ref_pos(-0.0195);
    CHECK(work(4000) == 0);
    pos[1] = ref_pos(0.0005);
    CHECK(work(4001) == 0 && atomic_load(&nrec) == 0);
    r = mkreq();
    CHECK(ds_request(0, &r) == 1);
    CHECK(work(4001 + WORKER_MOVE_MS + 1) == 0 && atomic_load(&nrec) == 0 && evs[0] == DS_EV_NONE); /* stale: no call */
    pos[1] += 0.0004;
    CHECK(work(4001 + WORKER_MOVE_MS + 2) == 0 && atomic_load(&nrec) == 1);
}

/* 1.0.2 (review F1): a jump of more than PA_DEV_BEATS beats on either deck while a start waits ends it without a call: a
 * cue on the paused deck (the DJ moved it), or on the playing deck (its change is no longer where it was). Without this the
 * call went out at the next look with the start due, before the UI's tick saw the move. */
static void test_ds_jump_drops(void)
{
    /* the paused deck is cued back by about the reference's lead: the start would be due at once */
    setup();
    ds_req r = mkreq();
    int sq = ds_request(0, &r);
    CHECK(sq == 1);
    CHECK(work_mv(1000) == 0 && atomic_load(&nrec) == 0 && evs[0] == DS_EV_NONE); /* the reference 5 s before its change */
    pos[1] = 15.001;
    pos[0] = TGT_AT - (REF_AT - pos[1]) + ds_latency_ms() / 1000.0 - 0.0005; /* x = -0.5 ms */
    CHECK(work(1001) == 0 && atomic_load(&nrec) == 0);
    CHECK(evs[0] == DS_EV_DROP && ds_ev_seq(0) == (uint32_t)sq);
    pos[1] += 0.001;
    CHECK(work(1002) == 0 && atomic_load(&nrec) == 0 && evs[0] == DS_EV_NONE && ds_fired_seq(0) == 0);
    /* the playing deck is cued to just before its change: it plays on from there, but the start is gone */
    setup();
    r = mkreq();
    sq = ds_request(0, &r);
    CHECK(sq == 1);
    pos[1] = 10.0;
    CHECK(work_mv(2000) == 0 && atomic_load(&nrec) == 0);
    pos[1] = ref_pos(0.0005);
    CHECK(work(2001) == 0 && atomic_load(&nrec) == 0 && evs[0] == DS_EV_DROP && ds_ev_seq(0) == (uint32_t)sq);
    pos[1] += 0.001;
    CHECK(work(2002) == 0 && atomic_load(&nrec) == 0);
    /* a move of at most a beat is left to the UI: the start still waits */
    setup();
    r = mkreq();
    CHECK(ds_request(0, &r) == 1);
    CHECK(work_mv(3000) == 0);
    pos[0] = TGT_AT - 0.4;
    pos[1] += 0.001;
    CHECK(work(3001) == 0 && atomic_load(&nrec) == 0 && evs[0] == DS_EV_NONE);
}

/* F1: the paused deck's flag may read 1 for a while after it stopped: it stands, so the start is not "started by
 * something else"; a deck that really moves is */
static void test_ds_target_flag_without_motion(void)
{
    setup();
    ds_req r = mkreq();
    CHECK(ds_request(0, &r) == 1);
    playing[0] = 1; /* flag 1, position unchanged (it just stopped) */
    pos[1] = ref_pos(-0.004);
    CHECK(work(1000) == 0 && evs[0] == DS_EV_NONE);
    pos[1] = ref_pos(0.0005);
    CHECK(work(1004) == 0 && evs[0] == DS_EV_NONE && atomic_load(&nrec) == 1); /* the start is made */
    /* the deck really started on its own: it moves with the flag at 1 */
    setup();
    CHECK(ds_request(0, &r) == 1);
    playing[0] = 1;
    pos[0] = TGT_AT;
    CHECK(work(2000) == 0);
    pos[0] = TGT_AT + 0.002;
    pos[1] = ref_pos(-0.004);
    CHECK(work(2001) == 0 && evs[0] == DS_EV_DROP && atomic_load(&nrec) == 0);
}

static void test_ds_late(void)
{
    setup();
    ds_req r = mkreq();
    int sq = ds_request(0, &r);
    pos[1] = ref_pos((double)START_LATE_MS / 1000.0 + 0.001); /* the first pass: already 11 ms late */
    CHECK(work(1000) == 0);
    CHECK(evs[0] == DS_EV_LATE && ds_ev_seq(0) == (uint32_t)sq && atomic_load(&nrec) == 0 && ds_fired_seq(0) == 0);
    CHECK(ds_request(0, &r) == sq + 1); /* the slot is free */
}

static int moved_at(uint32_t t_call, uint32_t after_ms, double rate_s)
{ /* the deck moves after_ms after the call; returns work()'s verdict for deck 0 */
    pos[0] = TGT_AT + rate_s;
    playing[0] = 1;
    work(t_call + after_ms);
    return evs[0];
}
/* one start whose first move comes lat ms after the call */
static int one_start(uint32_t t0, uint32_t lat)
{
    ds_req r = mkreq();
    pos[0] = TGT_AT;
    playing[0] = 0;
    CHECK(ds_request(0, &r) > 0);
    pos[1] = ref_pos(0.0005);
    work_mv(t0);
    return moved_at(t0, lat, 0.001);
}
static void test_ds_check_and_latency(void)
{
    setup();
    CHECK(ds_last_latency_ms() < 0 && fabs(ds_latency_ms() - START_LATENCY_MS) < 1e-9);
    CHECK(one_start(1000, 7) == DS_EV_PASS && ds_ev_seq(0) == 1);
    /* F3: one or two starts keep the prior and show "not measured yet" */
    CHECK(ds_last_latency_ms() < 0 && fabs(ds_latency_ms() - START_LATENCY_MS) < 1e-9);
    CHECK(one_start(2000, 10) == DS_EV_PASS);
    CHECK(ds_last_latency_ms() < 0 && fabs(ds_latency_ms() - START_LATENCY_MS) < 1e-9);
    CHECK(START_LAT_MIN_N == 3 && START_RAMP_MS == 3);
    /* the third: the median of the samples plus the ramp: 7 10 2 -> 10 13 5 -> 10 */
    CHECK(one_start(3000, 2) == DS_EV_PASS);
    CHECK(fabs(ds_last_latency_ms() - 5.0) < 1e-9 && fabs(ds_latency_ms() - 10.0) < 1e-9);
    /* the median over the last START_LAT_N: 7 10 2 8 4 6 12 (+3) -> 5 7 9 10 11 13 15 = 10; an 8th (1 -> 4) drops the oldest */
    static const uint32_t lat[] = { 8, 4, 6, 12 };
    uint32_t t = 4000;
    for (unsigned i = 0; i < sizeof lat / sizeof lat[0]; i++, t += 1000) CHECK(one_start(t, lat[i]) == DS_EV_PASS);
    CHECK(START_LAT_N == 7);
    CHECK(fabs(ds_latency_ms() - 10.0) < 1e-9 && fabs(ds_last_latency_ms() - 15.0) < 1e-9);
    CHECK(one_start(t, 1) == DS_EV_PASS);
    CHECK(fabs(ds_last_latency_ms() - 4.0) < 1e-9 && fabs(ds_latency_ms() - 9.0) < 1e-9); /* 13 5 11 7 9 15 4 -> 4 5 7 9 11 13 15 */
    /* the next start is timed with the median: window opens at REF_AT - 9 ms */
    ds_req r = mkreq();
    pos[0] = TGT_AT;
    playing[0] = 0;
    CHECK(ds_request(0, &r) > 0);
    int before = atomic_load(&nrec);
    pos[1] = REF_AT - 0.0095; /* x = +0.5 ms with 9 ms */
    work(t + 5000);
    CHECK(atomic_load(&nrec) == before);
    pos[1] = REF_AT - 0.0085;
    work(t + 5001);
    CHECK(atomic_load(&nrec) == before + 1);
}

/* F3: a measured start outside [START_LAT_MIN_MS, START_LAT_MAX_MS] is not a sample (the deck still passed) */
static void test_ds_latency_plausibility(void)
{
    setup();
    CHECK(START_LAT_MIN_MS == 1 && START_LAT_MAX_MS == 20);
    CHECK(one_start(1000, 300) == DS_EV_PASS); /* a 300 ms hiccup */
    CHECK(one_start(2000, 21) == DS_EV_PASS);
    CHECK(one_start(3000, 0) == DS_EV_PASS);
    CHECK(one_start(4000, 5) == DS_EV_PASS);
    CHECK(one_start(5000, 6) == DS_EV_PASS);
    CHECK(ds_last_latency_ms() < 0 && fabs(ds_latency_ms() - START_LATENCY_MS) < 1e-9); /* two good ones, no more */
    CHECK(one_start(6000, 300) == DS_EV_PASS);
    CHECK(ds_last_latency_ms() < 0 && fabs(ds_latency_ms() - START_LATENCY_MS) < 1e-9); /* still two */
    CHECK(one_start(7000, START_LAT_MIN_MS) == DS_EV_PASS); /* the edges are in */
    CHECK(fabs(ds_last_latency_ms() - (START_LAT_MIN_MS + START_RAMP_MS)) < 1e-9);
    CHECK(fabs(ds_latency_ms() - 8.0) < 1e-9); /* 5 6 1 (+3) -> 8 9 4 -> 8 */
    CHECK(one_start(8000, START_LAT_MAX_MS) == DS_EV_PASS);
    CHECK(fabs(ds_last_latency_ms() - (START_LAT_MAX_MS + START_RAMP_MS)) < 1e-9);
    CHECK(fabs(ds_latency_ms() - 8.5) < 1e-9); /* 4 8 9 23 -> (8 + 9) / 2 */
    CHECK(one_start(9000, 300) == DS_EV_PASS);
    CHECK(fabs(ds_latency_ms() - 8.5) < 1e-9);
}

static void test_ds_missed(void)
{
    setup();
    ds_req r = mkreq();
    int sq = ds_request(0, &r);
    pos[1] = ref_pos(0.0005);
    work_mv(1000);
    CHECK(atomic_load(&nrec) == 1);
    pos[1] += 0.2;
    CHECK(work(1000 + START_CHECK_MS - 1) == 0 && evs[0] == DS_EV_NONE);
    CHECK(ds_request(0, &r) == 0); /* still being checked */
    CHECK(work(1000 + START_CHECK_MS) == 0 && evs[0] == DS_EV_MISS && ds_ev_seq(0) == (uint32_t)sq);
    CHECK(ds_state(0) == DS_OFF_NONE);
    CHECK(ds_last_latency_ms() < 0); /* a miss is no sample */
    CHECK(ds_request(0, &r) == sq + 1);
}

/* 1.0.2 (review F2): another deck whose flag goes 0 -> 1 while our start is still on its way (a nudge of a paused deck 3
 * a few ms after our call) is no wrong-deck start: the rule judges only from START_LAT_MAX_MS after the call, when ours
 * had its chance to move */
static void test_ds_other_start_in_latency(void)
{
    setup();
    ds_req r = mkreq();
    int sq = ds_request(0, &r);
    pos[1] = ref_pos(0.0005);
    CHECK(work_mv(1000) == 0 && atomic_load(&nrec) == 1);
    playing[2] = 1; /* deck 3 nudged 3 ms after our call */
    pos[2] = 5.01;
    CHECK(work(1003) == 0 && evs[0] == DS_EV_NONE);
    pos[0] = TGT_AT + 0.001; /* ours starts at 7 ms */
    CHECK(work(1007) == 0 && evs[0] == DS_EV_PASS && ds_ev_seq(0) == (uint32_t)sq);
    for (int d = 0; d < 4; d++) CHECK(ds_state(d) == DS_OFF_NONE);
}

static void test_ds_wrong_deck(void)
{
    setup();
    ds_req r = mkreq();
    int sq = ds_request(0, &r);
    pos[1] = ref_pos(0.0005);
    work_mv(1000);
    playing[2] = 1; /* deck 3 started instead */
    pos[2] = 5.01;
    CHECK(work(1003) == 0 && work(1000 + START_LAT_MAX_MS - 1) == 0); /* 1.0.2 (F2): judged from START_LAT_MAX_MS on */
    CHECK(work(1000 + START_LAT_MAX_MS) == 1);
    CHECK(evs[0] == DS_EV_WRONG && ds_ev_seq(0) == (uint32_t)sq);
    for (int d = 0; d < 4; d++) CHECK(ds_state(d) == DS_OFF_FAILED);
    CHECK(ds_request(0, &r) == 0);
    ds_rearm();
    for (int d = 0; d < 4; d++) CHECK(ds_state(d) == DS_OFF_NONE);
    CHECK(ds_request(0, &r) > 0);
    /* a queued request on another deck ends with DROP when starting goes off */
    setup();
    r = mkreq();
    ds_req r2 = mkreq();
    r2.ref = 1;
    CHECK(ds_request(0, &r) > 0 && ds_request(3, &r2) > 0);
    pos[1] = ref_pos(0.0005);
    pos[3] = TGT_AT;
    /* deck 0 fires and deck 3 would fire too (same numbers: it is parked on the same target): both calls, then deck 2 */
    work_mv(1000);
    CHECK(atomic_load(&nrec) == 2);
    playing[2] = 1;
    CHECK(work(1002) == 0);
    CHECK(work(1000 + START_LAT_MAX_MS) == 1);
    CHECK(evs[0] == DS_EV_WRONG && evs[3] == DS_EV_WRONG);
}

/* another deck that is flipping because of its own request, that started before our call, or that got a beat jump is
 * not blamed */
static void dj_fake(void *self, uint32_t beat, int dir, int pause)
{
    (void)self;
    (void)beat;
    (void)dir;
    (void)pause;
}
static uint32_t dj_clock_now(void) { return 5000; }
static void test_ds_wrong_not_blamed(void)
{
    setup();
    ds_req r = mkreq();
    playing[2] = 1; /* it was playing already when we called */
    CHECK(ds_request(0, &r) > 0);
    pos[1] = ref_pos(0.0005);
    work(1000);
    pos[2] = 6.0;
    CHECK(work(1100) == 0 && evs[0] == DS_EV_NONE);
    /* deck 3 (index 2) has a request of its own in flight, queued far ahead: its flag flips for its own reasons */
    setup();
    r = mkreq();
    ds_req r2 = mkreq();
    r2.ref_at_s = 1000.0; /* it waits */
    pos[2] = TGT_AT;
    CHECK(ds_request(2, &r2) > 0 && ds_request(0, &r) > 0);
    pos[1] = ref_pos(0.0005);
    work_mv(1000);
    CHECK(atomic_load(&nrec) == 1 && rec[0].self == &fac[0]);
    playing[2] = 1;
    CHECK(work(1003) == 0 && evs[0] == DS_EV_NONE); /* deck 3 has a request: not blamed */
    playing[3] = 1;
    CHECK(work(1004) == 0 && work(1000 + START_LAT_MAX_MS) == 1 && evs[0] == DS_EV_WRONG); /* deck 4 has none: blamed */
    /* a beat jump on deck 4 (its playing flag flips for a while after it): not blamed */
    setup();
    static facade_t jf;
    jf.vt = FW_FACADE_VT;
    dj_init(dj_fake);
    dj_set_clock(dj_clock_now);
    dj_captured(3, &jf);
    r = mkreq();
    CHECK(ds_request(0, &r) > 0);
    pos[1] = ref_pos(0.0005);
    work_mv(5000);
    CHECK(atomic_load(&nrec) == 1);
    jump_req jr;
    memset(&jr, 0, sizeof jr);
    jr.n = 1;
    jr.dir = JUMP_FWD;
    jr.beat[0] = jump_beat(8, 1);
    jr.delta_beats = 8.0;
    jr.delta_s = 4.0;
    jr.spb_s = 0.5;
    jr.rate = 1.0;
    for (int i = 0; i < PJ_DECKS; i++) jr.other_rate[i] = jr.other_spb_s[i] = NAN;
    CHECK(dj_request(3, &jr, 5000) > 0);
    int djev[PJ_DECKS];
    dj_work(pos, bpm, playing, cid, 5001, djev); /* the jump's call: dj_last_call(3) = 5001 */
    playing[3] = 1;
    CHECK(work(5003) == 0 && evs[0] == DS_EV_NONE);
    dj_init(NULL);
}

static void test_ds_vtable(void)
{
    setup();
    ds_req r = mkreq();
    fac[0].vt = 0x1234;
    CHECK(ds_state(0) == DS_OFF_NOT_CAPTURED && ds_state(1) == DS_OFF_NONE);
    CHECK(ds_request(0, &r) == 0);
    fac[0].vt = FW_PLAYPAUSE_VT;
    CHECK(ds_state(0) == DS_OFF_NONE && ds_request(0, &r) > 0);
    /* never captured / bad decks / bad requests */
    ds_init(fake_call);
    CHECK(ds_state(0) == DS_OFF_NOT_CAPTURED && ds_state(-1) == DS_OFF_NOT_CAPTURED && ds_state(4) == DS_OFF_NOT_CAPTURED);
    CHECK(ds_request(0, &r) == 0);
    ds_captured(5, &fac[0]);
    ds_captured(0, &fac[0]);
    CHECK(ds_request(0, &r) > 0);
    ds_req bad = mkreq();
    bad.ref = 0; /* itself */
    CHECK(ds_request(0, &bad) == 0);
    bad = mkreq();
    bad.ref = 9;
    CHECK(ds_request(0, &bad) == 0);
    bad = mkreq();
    bad.ref_spb_s = 0.0;
    CHECK(ds_request(0, &bad) == 0);
    bad = mkreq();
    bad.tgt_at_s = NAN;
    CHECK(ds_request(0, &bad) == 0);
    CHECK(ds_request(-1, &r) == 0 && ds_request(4, &r) == 0 && ds_request(0, NULL) == 0);
    /* a facade that stops validating before the call: no call, DROP */
    setup();
    r = mkreq();
    CHECK(ds_request(0, &r) > 0);
    fac[0].vt = 0;
    pos[1] = ref_pos(0.0005);
    CHECK(work_mv(1000) == 0 && evs[0] == DS_EV_DROP && atomic_load(&nrec) == 0);
}

static void test_ds_drops(void)
{
    ds_req r;
    /* the paused deck was started by something else */
    setup();
    r = mkreq();
    CHECK(ds_request(0, &r) == 1);
    CHECK(work(999) == 0);
    playing[0] = 1;
    pos[0] = TGT_AT + 0.002; /* F1: it moves (a flag at 1 on a deck that stands is no start) */
    CHECK(work(1000) == 0 && evs[0] == DS_EV_DROP && atomic_load(&nrec) == 0);
    /* the playing deck stopped */
    setup();
    CHECK(ds_request(0, &r) == 1);
    playing[1] = 0;
    CHECK(work(1000) == 0 && evs[0] == DS_EV_DROP && atomic_load(&nrec) == 0);
    /* a track load on either deck (the content id changes) */
    setup();
    CHECK(ds_request(0, &r) == 1);
    work(1000);
    cid[0] = 8;
    CHECK(work(1001) == 0 && evs[0] == DS_EV_DROP);
    setup();
    CHECK(ds_request(0, &r) == 1);
    work(1000);
    cid[1] = 8;
    CHECK(work(1001) == 0 && evs[0] == DS_EV_DROP && atomic_load(&nrec) == 0);
    /* a bad tempo or position */
    setup();
    CHECK(ds_request(0, &r) == 1);
    bpm[1] = 0.0;
    pos[1] = ref_pos(0.0);
    CHECK(work(1000) == 0 && evs[0] == DS_EV_DROP && atomic_load(&nrec) == 0);
    setup();
    CHECK(ds_request(0, &r) == 1);
    pos[1] = NAN;
    CHECK(work(1000) == 0 && evs[0] == DS_EV_DROP && atomic_load(&nrec) == 0);
    /* the deck loaded, then changed content while it is being checked */
    setup();
    CHECK(ds_request(0, &r) == 1);
    pos[1] = ref_pos(0.0005);
    work(1000);
    cid[0] = 9;
    CHECK(work(1001) == 0 && evs[0] == DS_EV_DROP);
    CHECK(ds_request(0, &r) == 2);
}

/* a request with the paused deck 1 s ahead of its target: the window follows the lead */
static void test_ds_lead_and_pitch(void)
{
    setup();
    ds_req r = mkreq();
    pos[0] = TGT_AT - 2.0; /* lead 2 s at rate 1 */
    CHECK(ds_request(0, &r) == 1);
    pos[1] = REF_AT - 2.0 - ds_latency_ms() / 1000.0 - 0.004;
    CHECK(work(1000) == 0 && atomic_load(&nrec) == 0);
    pos[1] = REF_AT - 2.0 - ds_latency_ms() / 1000.0 + 0.0005;
    CHECK(work(1001) == 0 && atomic_load(&nrec) == 1);
    /* the live tempo of the paused deck: +10 % makes its 2 s of track pass in 1.818 s */
    setup();
    r = mkreq();
    pos[0] = TGT_AT - 2.0;
    bpm[0] = 132.0;
    CHECK(ds_request(0, &r) == 1);
    double lead = 2.0 / 1.1;
    pos[1] = REF_AT - lead - ds_latency_ms() / 1000.0 - 0.004;
    CHECK(work(1000) == 0 && atomic_load(&nrec) == 0);
    pos[1] = REF_AT - lead - ds_latency_ms() / 1000.0 + 0.0005;
    CHECK(work(1001) == 0 && atomic_load(&nrec) == 1);
    /* the playing deck's pitch: its seconds of track pass faster */
    setup();
    r = mkreq();
    bpm[1] = 132.0;
    CHECK(ds_request(0, &r) == 1);
    pos[1] = REF_AT - 1.1 * (ds_latency_ms() / 1000.0) + 0.0005 * 1.1; /* x = -0.5 ms */
    CHECK(work_mv(1000) == 0 && atomic_load(&nrec) == 1);
}

/* ---- cancel: the three answers ---- */
static int ac_answer = 99;
static uint32_t ac_seq;
static int hook_runs;
static void hook_cancel_after_claim(int deck)
{
    if (deck == 0) ac_answer = ds_cancel(0, ac_seq); /* the worker holds the request: FIRING, the fired number not stored yet */
}
static void test_ds_cancel_tri_state(void)
{
    ds_req r = mkreq();
    /* WITHDRAWN: queued; no call and no verdict ever */
    setup();
    int sq = ds_request(0, &r);
    CHECK(ds_cancel(0, (uint32_t)sq) == DS_CXL_WITHDRAWN && DS_CXL_WITHDRAWN == 1);
    pos[1] = ref_pos(0.0);
    CHECK(work(1000) == 0 && atomic_load(&nrec) == 0 && evs[0] == DS_EV_NONE);
    CHECK(ds_cancel(0, (uint32_t)sq) == DS_CXL_GONE); /* a second time: nothing in flight */
    int sq2 = ds_request(0, &r);
    CHECK(sq2 == sq + 1 && ds_cancel(0, (uint32_t)sq) == DS_CXL_GONE); /* the old number does not withdraw the new one */
    /* CLAIMED while FIRING: the call is made all the same */
    setup();
    sq = ds_request(0, &r);
    ac_seq = (uint32_t)sq;
    ac_answer = 99;
    ds_test_after_claim = hook_cancel_after_claim;
    pos[1] = ref_pos(0.0005);
    CHECK(work_mv(1000) == 0);
    ds_test_after_claim = NULL;
    CHECK(ac_answer == DS_CXL_CLAIMED && DS_CXL_CLAIMED == 0);
    CHECK(atomic_load(&nrec) == 1 && ds_fired_seq(0) == (uint32_t)sq);
    /* CLAIMED while CHECKING, and after the check ended with a call made (IDLE with the fired number) */
    CHECK(ds_cancel(0, (uint32_t)sq) == DS_CXL_CLAIMED);
    pos[0] = TGT_AT + 0.001;
    playing[0] = 1;
    work(1004);
    CHECK(evs[0] == DS_EV_PASS);
    CHECK(ds_cancel(0, (uint32_t)sq) == DS_CXL_CLAIMED); /* the call was made: a verdict was given, not a withdrawal */
    /* GONE: it ended with no call (late), and one that never was */
    setup();
    sq = ds_request(0, &r);
    pos[1] = ref_pos(0.05);
    CHECK(work(1000) == 0 && evs[0] == DS_EV_LATE && atomic_load(&nrec) == 0);
    CHECK(ds_cancel(0, (uint32_t)sq) == DS_CXL_GONE && DS_CXL_GONE == -1);
    CHECK(ds_cancel(0, (uint32_t)sq + 7) == DS_CXL_GONE);
    CHECK(ds_cancel(-1, 1) == DS_CXL_GONE && ds_cancel(4, 1) == DS_CXL_GONE && ds_cancel(0, 0) == DS_CXL_GONE);
}

/* the UI cancels while the worker is held after its claim and before its call (the deterministic race of Task 8): the
 * answer is CLAIMED, the call is made, and the verdict still comes so the slot is freed */
static atomic_int g_hold_go, g_hold_in;
static void hook_hold(int deck)
{
    if (deck != 0) return;
    atomic_store(&g_hold_in, 1);
    while (!atomic_load(&g_hold_go)) usleep(100);
}
static void *worker_once(void *arg)
{
    uint32_t t = *(uint32_t *)arg;
    work_mv(t);
    return NULL;
}
static void test_ds_cancel_races_the_claim(void)
{
    setup();
    ds_req r = mkreq();
    int sq = ds_request(0, &r);
    pos[1] = ref_pos(0.0005);
    atomic_store(&g_hold_go, 0);
    atomic_store(&g_hold_in, 0);
    ds_test_after_claim = hook_hold;
    pthread_t th;
    uint32_t t = 1000;
    CHECK(pthread_create(&th, NULL, worker_once, &t) == 0);
    while (!atomic_load(&g_hold_in)) usleep(100); /* the worker holds the claim; the call is not made yet */
    CHECK(atomic_load(&nrec) == 0 && ds_fired_seq(0) == 0);
    CHECK(ds_cancel(0, (uint32_t)sq) == DS_CXL_CLAIMED); /* it was FIRING: not withdrawn */
    CHECK(ds_request(0, &r) == 0); /* the slot is busy until the verdict */
    atomic_store(&g_hold_go, 1);
    pthread_join(th, NULL);
    ds_test_after_claim = NULL;
    CHECK(atomic_load(&nrec) == 1 && ds_fired_seq(0) == (uint32_t)sq); /* the call went out */
    pos[0] = TGT_AT + 0.003;
    playing[0] = 1;
    work(1003);
    CHECK(evs[0] == DS_EV_PASS && ds_ev_seq(0) == (uint32_t)sq); /* the verdict that frees the engine's slot */
    CHECK(ds_cancel(0, (uint32_t)sq) == DS_CXL_CLAIMED);
}

/* the claim is bound to the request the worker looked at */
static void hook_swap(int deck)
{
    if (deck != 0 || hook_runs++) return;
    CHECK(ds_cancel(0, 1) == DS_CXL_WITHDRAWN); /* the UI withdraws request 1 ... */
    ds_req n = mkreq();
    n.tgt_at_s = 99.0;
    CHECK(ds_request(0, &n) == 2); /* ... and queues request 2 in its slot */
}
static void test_ds_claim_bound_to_seq(void)
{
    setup();
    ds_req r = mkreq();
    hook_runs = 0;
    ds_test_before_claim = hook_swap;
    CHECK(ds_request(0, &r) == 1);
    pos[1] = ref_pos(0.05); /* LATE by request 1's numbers */
    CHECK(work(1000) == 0);
    ds_test_before_claim = NULL;
    CHECK(hook_runs == 1 && atomic_load(&nrec) == 0 && evs[0] == DS_EV_NONE); /* request 2 was not ended on request 1's data */
    CHECK(ds_cancel(0, 2) == DS_CXL_WITHDRAWN);
    /* the same for a call: the worker decided to fire request 1, request 2 is queued before the claim: no call */
    setup();
    hook_runs = 0;
    ds_test_before_claim = hook_swap;
    CHECK(ds_request(0, &r) == 1);
    pos[1] = ref_pos(0.0005);
    CHECK(work_mv(1000) == 0);
    ds_test_before_claim = NULL;
    CHECK(atomic_load(&nrec) == 0 && ds_fired_seq(0) == 0 && ds_cancel(0, 2) == DS_CXL_WITHDRAWN);
}

/* every request ends exactly one way: withdrawn (no call, no verdict) or claimed (a call and a verdict) */
static atomic_int g_run, g_moved, g_verd, g_bad, g_pass;
static void *worker_loop(void *arg)
{
    (void)arg;
    uint32_t t = 100000;
    double p[PJ_DECKS], b[PJ_DECKS];
    int pl[PJ_DECKS];
    uint32_t c[PJ_DECKS];
    int e[PJ_DECKS];
    for (int i = 0; i < PJ_DECKS; i++) { p[i] = 5.0; b[i] = 120.0; pl[i] = 0; c[i] = 7; }
    pl[1] = 1;
    unsigned k = 0;
    while (atomic_load(&g_run)) {
        int mv = atomic_load(&g_moved);
        p[0] = TGT_AT + (mv ? 0.01 : 0.0);
        pl[0] = mv;
        p[1] = REF_AT - ds_latency_ms() / 1000.0 + 0.0005 + 0.00001 * (double)(k++ % 400); /* always inside the window, and moving (F1) */
        ds_work(p, b, pl, c, t++, e);
        if (e[0] != DS_EV_NONE) {
            if (e[0] != DS_EV_PASS) atomic_store(&g_bad, 1);
            atomic_fetch_add(&g_verd, 1);
        }
        atomic_fetch_add(&g_pass, 1);
        usleep(50);
    }
    return NULL;
}
static void test_ds_threads(void)
{
    setup();
    atomic_store(&g_run, 1);
    atomic_store(&g_moved, 0);
    atomic_store(&g_verd, 0);
    atomic_store(&g_bad, 0);
    pthread_t th;
    CHECK(pthread_create(&th, NULL, worker_loop, NULL) == 0);
    int withdrawn = 0, claimed = 0;
    for (int i = 0; i < 400; i++) {
        ds_req r = mkreq();
        int sq = 0;
        for (int k = 0; k < 20000 && !(sq = ds_request(0, &r)); k++) usleep(100);
        CHECK(sq > 0);
        if (sq <= 0) break;
        usleep((unsigned)(i % 7) * 40);
        int a = ds_cancel(0, (uint32_t)sq);
        if (a == DS_CXL_WITHDRAWN) {
            withdrawn++;
            usleep(200);
            CHECK(ds_fired_seq(0) != (uint32_t)sq); /* no call was started for it, and none will be */
        } else {
            CHECK(a == DS_CXL_CLAIMED); /* the window is open: the worker calls whatever it has queued, never GONE */
            claimed++;
            atomic_store(&g_moved, 1);
            for (int k = 0; k < 20000 && atomic_load(&g_verd) < claimed; k++) usleep(100);
            CHECK(ds_fired_seq(0) == (uint32_t)sq && atomic_load(&g_verd) == claimed); /* its verdict came: the slot is free */
            atomic_store(&g_moved, 0);
            int p0 = atomic_load(&g_pass); /* a pass that began with moved == 1 may still be running: wait for two clean ones */
            for (int k = 0; k < 20000 && atomic_load(&g_pass) < p0 + 2; k++) usleep(100);
        }
    }
    atomic_store(&g_run, 0);
    pthread_join(th, NULL);
    CHECK(withdrawn + claimed == 400);
    CHECK(claimed > 0 && atomic_load(&nrec) == claimed && atomic_load(&g_bad) == 0);
}

typedef void (*test_fn)(void);
/* ---- the armed cue's pad call on a paused deck (design 3.11): hot = kind, from_s = the cue ---- */

typedef struct { uintptr_t vt; int pad; } cfacade_t;
static cfacade_t cfac[4];
typedef struct { void *self; uint32_t kind, beh, slip; } hrec_t;
static hrec_t hrec[16];
static atomic_int nhrec;
static void fake_hc(void *self, uint32_t kind, uint32_t beh, uint32_t slip)
{
    int n = atomic_fetch_add(&nhrec, 1);
    if (n < 16) hrec[n] = (hrec_t){ self, kind, beh, slip };
}
static uintptr_t fake_word(uintptr_t addr)
{
    if (addr == (uintptr_t)FW_CUECTL_VT + 8u * FW_CUE_JUMP_SLOT) return FW_CUE_JUMP;
    return *(const uintptr_t *)addr;
}
static void hot_setup(void)
{
    setup();
    atomic_store(&nhrec, 0);
    hc_init(fake_hc, fake_word);
    for (int i = 0; i < 4; i++) {
        cfac[i].vt = FW_CUECTL_VT;
        hc_captured(i, &cfac[i]);
    }
}
static ds_req mkhot(int kind, double from_s)
{
    ds_req r = mkreq();
    r.hot = kind;
    r.from_s = from_s;
    return r;
}
/* the playing deck's position at which a pad start is -late_s late, for a deck that starts from from_s */
static double ref_pos_hot(double late_s, double from_s)
{
    return REF_AT - (TGT_AT - from_s) - ds_hot_latency_ms() / 1000.0 + late_s;
}

static void test_ds_hot_calls_the_pad(void)
{
    hot_setup();
    CHECK(fabs(ds_hot_latency_ms() - HC_START_LATENCY_MS) < 1e-9 && ds_hot_last_latency_ms() < 0);
    ds_req r = mkhot(2, TGT_AT);
    int sq = ds_request(0, &r);
    CHECK(sq > 0);
    pos[1] = ref_pos_hot(-0.0005, TGT_AT); /* 0.5 ms early: the PLAY latency would have fired here, the pad's not yet */
    CHECK(work_mv(1000) == 0 && atomic_load(&nhrec) == 0 && atomic_load(&nrec) == 0);
    pos[1] = ref_pos_hot(0.0005, TGT_AT);
    CHECK(work_mv(1001) == 0 && atomic_load(&nhrec) == 1 && atomic_load(&nrec) == 0);
    CHECK(hrec[0].self == &cfac[0] && hrec[0].kind == 2 && hrec[0].beh == 0 && hrec[0].slip == 0);
    CHECK(ds_fired_seq(0) == (uint32_t)sq);
    uint32_t ms = 0;
    CHECK(ds_last_call(0, &ms) == 1 && ms == 1001);
}

/* the start is timed from the cue itself: a cue 0.1 s before the target beat starts 0.1 s earlier, so the beat still
 * meets the phrase change */
static void test_ds_hot_from_the_cue(void)
{
    hot_setup();
    ds_req r = mkhot(1, TGT_AT - 0.1);
    CHECK(ds_request(0, &r) > 0);
    pos[1] = ref_pos_hot(-0.0005, TGT_AT - 0.1);
    CHECK(work_mv(1000) == 0 && atomic_load(&nhrec) == 0);
    pos[1] = ref_pos_hot(0.0005, TGT_AT - 0.1);
    CHECK(work_mv(1001) == 0 && atomic_load(&nhrec) == 1);
    /* a cue after the beat starts later */
    hot_setup();
    r = mkhot(1, TGT_AT + 0.05);
    CHECK(ds_request(0, &r) > 0);
    pos[1] = ref_pos_hot(-0.0005, TGT_AT + 0.05);
    CHECK(work_mv(1000) == 0 && atomic_load(&nhrec) == 0);
    pos[1] = ref_pos_hot(0.0005, TGT_AT + 0.05);
    CHECK(work_mv(1001) == 0 && atomic_load(&nhrec) == 1);
}

/* the check: the deck parked on the grid beat first lands on the cue (no pass), then moves on from it (pass); the time to
 * that move is a sample of the pad's own latency, not of PLAY's */
static int hot_start(uint32_t t0, double from_s, uint32_t lat)
{
    ds_req r = mkhot(3, from_s);
    pos[0] = TGT_AT;
    playing[0] = 0;
    CHECK(ds_request(0, &r) > 0);
    pos[1] = ref_pos_hot(0.0005, from_s);
    work_mv(t0);
    pos[0] = from_s; /* landed on the cue, not moving yet */
    work(t0 + 1);
    if (evs[0] != DS_EV_NONE) return -evs[0];
    pos[0] = from_s + 0.001;
    playing[0] = 1;
    work(t0 + lat);
    return evs[0];
}
static void test_ds_hot_pass_and_latency(void)
{
    hot_setup();
    CHECK(hot_start(1000, TGT_AT - 0.02, 9) == DS_EV_PASS);  /* the cue before the beat */
    CHECK(hot_start(2000, TGT_AT + 0.02, 11) == DS_EV_PASS); /* after it */
    CHECK(hot_start(3000, TGT_AT, 10) == DS_EV_PASS);        /* on it */
    CHECK(fabs(ds_hot_last_latency_ms() - (10 + HC_START_RAMP_MS)) < 1e-9);
    CHECK(fabs(ds_hot_latency_ms() - (10 + HC_START_RAMP_MS)) < 1e-9);
    CHECK(fabs(ds_latency_ms() - START_LATENCY_MS) < 1e-9 && ds_last_latency_ms() < 0); /* PLAY's ring is untouched */
    /* a sample under HC_LAT_MIN_MS or over START_LAT_MAX_MS still passes, but is no sample */
    CHECK(hot_start(4000, TGT_AT, HC_LAT_MIN_MS - 1) == DS_EV_PASS);
    CHECK(hot_start(5000, TGT_AT, START_LAT_MAX_MS + 1) == DS_EV_PASS);
    CHECK(fabs(ds_hot_last_latency_ms() - (10 + HC_START_RAMP_MS)) < 1e-9);
}

/* a deck parked ahead of the cue (the cue before the beat) does not pass by standing there */
static void test_ds_hot_parked_ahead_is_no_pass(void)
{
    hot_setup();
    ds_req r = mkhot(4, TGT_AT - 0.02);
    pos[0] = TGT_AT;
    CHECK(ds_request(0, &r) > 0);
    pos[1] = ref_pos_hot(0.0005, TGT_AT - 0.02);
    CHECK(work_mv(1000) == 0 && atomic_load(&nhrec) == 1);
    CHECK(work(1005) == 0 && evs[0] == DS_EV_NONE); /* still at TGT_AT, 20 ms past the cue: no move */
    CHECK(work(1000 + START_CHECK_MS) == 0 && evs[0] == DS_EV_MISS);
}

static void test_ds_hot_request_rules(void)
{
    hot_setup();
    ds_req r = mkhot(2, TGT_AT);
    cfac[0].vt = FW_PLAYPAUSE_VT; /* not the cue facade */
    CHECK(ds_request(0, &r) == 0);
    cfac[0].vt = FW_CUECTL_VT;
    fac[0].vt = 0; /* the play/pause facade is not needed */
    CHECK(ds_request(0, &r) > 0);
    hot_setup();
    r = mkhot(9, TGT_AT);
    CHECK(ds_request(0, &r) == 0);
    r = mkhot(-1, TGT_AT);
    CHECK(ds_request(0, &r) == 0);
    r = mkhot(1, NAN);
    CHECK(ds_request(0, &r) == 0);
    r = mkhot(1, -0.1);
    CHECK(ds_request(0, &r) == 0);
    /* the cue facade gone before the call: no call, dropped */
    r = mkhot(1, TGT_AT);
    int sq = ds_request(0, &r);
    CHECK(sq > 0);
    hc_captured(0, NULL);
    pos[1] = ref_pos_hot(0.0005, TGT_AT);
    CHECK(work_mv(1000) == 0 && evs[0] == DS_EV_DROP && ds_ev_seq(0) == (uint32_t)sq && ds_fired_seq(0) == 0);
    CHECK(atomic_load(&nhrec) == 0 && atomic_load(&nrec) == 0);
}

/* review I2: the deck lands on the firmware's cue, which may lie a little after the mod's (a cue learned live): standing
 * there is no pass and no latency sample; the forward move from that landing is */
static void test_ds_hot_landing_ahead_is_no_pass(void)
{
    hot_setup();
    for (int k = 0; k < START_LAT_MIN_N; k++) CHECK(hot_start(1000 + 1000u * (uint32_t)k, TGT_AT, 10) == DS_EV_PASS);
    CHECK(fabs(ds_hot_last_latency_ms() - (10 + HC_START_RAMP_MS)) < 1e-9);
    ds_req r = mkhot(3, TGT_AT - 0.02);
    pos[0] = TGT_AT;
    playing[0] = 0;
    CHECK(ds_request(0, &r) > 0);
    pos[1] = ref_pos_hot(0.0005, TGT_AT - 0.02);
    CHECK(work_mv(9000) == 0 && atomic_load(&nhrec) == START_LAT_MIN_N + 1);
    pos[0] = TGT_AT - 0.02 + 0.001; /* landed 1 ms after the mod's cue, not moving yet */
    CHECK(work(9003) == 0 && evs[0] == DS_EV_NONE);
    CHECK(fabs(ds_hot_last_latency_ms() - (10 + HC_START_RAMP_MS)) < 1e-9); /* no sample of 3 ms */
    pos[0] = TGT_AT - 0.02 + 0.002; /* now it plays */
    playing[0] = 1;
    CHECK(work(9012) == 0 && evs[0] == DS_EV_PASS);
    CHECK(fabs(ds_hot_last_latency_ms() - (12 + HC_START_RAMP_MS)) < 1e-9);
    /* the firmware's cue is where the deck was parked (the mod's cue off the grid): the first move is taken as the
       landing, the next forward one passes */
    hot_setup();
    r = mkhot(3, TGT_AT - 0.02);
    pos[0] = TGT_AT;
    playing[0] = 0;
    CHECK(ds_request(0, &r) > 0);
    pos[1] = ref_pos_hot(0.0005, TGT_AT - 0.02);
    work_mv(1000);
    pos[0] = TGT_AT + 0.001;
    playing[0] = 1;
    CHECK(work(1009) == 0 && evs[0] == DS_EV_NONE);
    pos[0] = TGT_AT + 0.004;
    CHECK(work(1012) == 0 && evs[0] == DS_EV_PASS);
}

/* review M1: a pad start that moved, if not where the mod expected, is never a wrong deck: another deck started by hand
 * meanwhile does not turn starting off. The verdict is a miss */
static void test_ds_hot_moved_is_never_wrong(void)
{
    hot_setup();
    ds_req r = mkhot(3, TGT_AT - 0.02);
    pos[0] = TGT_AT;
    playing[0] = 0;
    pos[2] = 30.0;
    playing[2] = 0;
    CHECK(ds_request(0, &r) > 0);
    pos[1] = ref_pos_hot(0.0005, TGT_AT - 0.02);
    work_mv(1000);
    CHECK(atomic_load(&nhrec) == 1);
    pos[0] = TGT_AT + 1.0; /* the firmware's cue is 1 s after the mod's */
    work(1003);
    pos[0] = TGT_AT + 1.01;
    playing[0] = 1;
    work(1013);
    playing[2] = 1; /* deck 3 started by hand */
    pos[2] = 30.1;
    CHECK(work(1100) == 0 && evs[0] != DS_EV_WRONG);
    pos[0] = TGT_AT + 1.4;
    work(1000 + START_CHECK_MS);
    CHECK(ds_state(0) == DS_OFF_NONE);
}

/* review M3: one look at the cue facade, before the fired number; the call goes through that same pointer. A facade
 * that stops validating between two looks can no longer give "announced, no call" */
static int g_valid_reads = -1; /* -1: always valid; else how many facade reads still validate */
static uintptr_t limited_word(uintptr_t addr)
{
    if (addr == (uintptr_t)FW_CUECTL_VT + 8u * FW_CUE_JUMP_SLOT) return FW_CUE_JUMP;
    if (g_valid_reads == 0) return 0x1234;
    if (g_valid_reads > 0) g_valid_reads--;
    return *(const uintptr_t *)addr;
}
static void test_ds_hot_checked_once_then_called(void)
{
    hot_setup();
    hc_init(fake_hc, limited_word);
    for (int i = 0; i < 4; i++) hc_captured(i, &cfac[i]);
    ds_req r = mkhot(5, TGT_AT);
    int sq = ds_request(0, &r);
    CHECK(sq > 0);
    pos[1] = ref_pos_hot(0.0005, TGT_AT);
    g_valid_reads = 1;
    work_mv(1000);
    g_valid_reads = -1;
    CHECK(atomic_load(&nhrec) == 1 && hrec[0].self == &cfac[0] && hrec[0].kind == 5 && ds_fired_seq(0) == (uint32_t)sq);
    /* no look validates: dropped before the fired number, no call */
    hot_setup();
    hc_init(fake_hc, limited_word);
    for (int i = 0; i < 4; i++) hc_captured(i, &cfac[i]);
    sq = ds_request(0, &r);
    CHECK(sq > 0);
    pos[1] = ref_pos_hot(0.0005, TGT_AT);
    g_valid_reads = 0;
    work_mv(1000);
    g_valid_reads = -1;
    CHECK(atomic_load(&nhrec) == 0 && evs[0] == DS_EV_DROP && ds_fired_seq(0) == 0);
}

int main(int argc, char **argv)
{
    static const struct { const char *name; test_fn fn; } tests[] = {
        { "test_ds_ref_needs_motion", test_ds_ref_needs_motion },
        { "test_ds_jump_drops", test_ds_jump_drops },
        { "test_ds_fires_on_time", test_ds_fires_on_time },
        { "test_ds_target_flag_without_motion", test_ds_target_flag_without_motion },
        { "test_ds_late", test_ds_late },
        { "test_ds_check_and_latency", test_ds_check_and_latency },
        { "test_ds_latency_plausibility", test_ds_latency_plausibility },
        { "test_ds_missed", test_ds_missed },
        { "test_ds_wrong_deck", test_ds_wrong_deck },
        { "test_ds_other_start_in_latency", test_ds_other_start_in_latency },
        { "test_ds_wrong_not_blamed", test_ds_wrong_not_blamed },
        { "test_ds_vtable", test_ds_vtable },
        { "test_ds_drops", test_ds_drops },
        { "test_ds_lead_and_pitch", test_ds_lead_and_pitch },
        { "test_ds_cancel_tri_state", test_ds_cancel_tri_state },
        { "test_ds_cancel_races_the_claim", test_ds_cancel_races_the_claim },
        { "test_ds_claim_bound_to_seq", test_ds_claim_bound_to_seq },
        { "test_ds_threads", test_ds_threads },
        { "test_ds_hot_calls_the_pad", test_ds_hot_calls_the_pad },
        { "test_ds_hot_from_the_cue", test_ds_hot_from_the_cue },
        { "test_ds_hot_pass_and_latency", test_ds_hot_pass_and_latency },
        { "test_ds_hot_parked_ahead_is_no_pass", test_ds_hot_parked_ahead_is_no_pass },
        { "test_ds_hot_request_rules", test_ds_hot_request_rules },
        { "test_ds_hot_landing_ahead_is_no_pass", test_ds_hot_landing_ahead_is_no_pass },
        { "test_ds_hot_moved_is_never_wrong", test_ds_hot_moved_is_never_wrong },
        { "test_ds_hot_checked_once_then_called", test_ds_hot_checked_once_then_called },
    };
    const int n = (int)(sizeof tests / sizeof tests[0]);
    int bad = 0;
    for (int i = 0; i < n; i++) {
        if (argc > 1 && strcmp(argv[1], tests[i].name) != 0) continue;
        int before = fails;
        tests[i].fn();
        if (fails != before) {
            fprintf(stderr, "FAIL: %s\n", tests[i].name);
            bad++;
        }
    }
    printf("test_deckstart: %d tests, %d checks, %d failed\n", n, checks, bad);
    return bad ? 1 : 0;
}
