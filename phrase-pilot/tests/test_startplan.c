/* SPDX-License-Identifier: GPL-3.0-only
 * Unit tests for startplan.c. Two decks on 120-BPM grids (40 ms + 500 ms per beat, 136 beats, end_beat 129), phrase
 * starts 1, 33, 65, 97. Deck 0 is the paused deck, deck 1 the playing one. */
#include <math.h>
#include <stdio.h>
#include <string.h>

#include "startplan.h"

static int fails, checks;
#define CHECK(c)                                                                  \
    do {                                                                          \
        checks++;                                                                 \
        if (!(c)) {                                                               \
            fprintf(stderr, "%s:%d: CHECK(%s) failed\n", __FILE__, __LINE__, #c); \
            fails++;                                                              \
        }                                                                         \
    } while (0)

static track_data T[2];
static phrase_run R[4] = { { 1, 0x111111, FAM_INTRO }, { 33, 0x222222, FAM_DOWN }, { 65, 0x333333, FAM_CHORUS },
                           { 97, 0x444444, FAM_OUTRO } };
static phrase_run R1[4];
static pa_world W;

static void grid(track_data *t, int shift)
{ /* beat i + 1 has the number (i + shift) % 4 + 1: shift 0 = beat 1 is a downbeat */
    memset(t, 0, sizeof *t);
    t->end_beat = 129;
    t->nbeats = 136;
    for (int i = 0; i < t->nbeats; i++) {
        t->ms[i] = 40u + 500u * (unsigned)i;
        t->bar[i] = (uint8_t)((i + shift) % 4 + 1);
    }
}
static void deck(int i, int playing, double p, track_data *t, phrase_run *runs, int nruns)
{
    pa_deck *d = &W.d[i];
    memset(d, 0, sizeof *d);
    d->data = PD_OK;
    d->td = t;
    d->runs = runs;
    d->nruns = nruns;
    d->p = p;
    d->bpm = 120.0;
    d->playing = playing;
    d->cid = 100u + (unsigned)i;
}
static void world(double p_paused, double p_ref)
{
    memset(&W, 0, sizeof W);
    for (int i = 0; i < PJ_DECKS; i++) W.d[i].data = PD_EMPTY;
    grid(&T[0], 0);
    grid(&T[1], 0);
    memcpy(R1, R, sizeof R1);
    deck(0, 0, p_paused, &T[0], R, 4);
    deck(1, 1, p_ref, &T[1], R1, 4);
}
static int near(double a, double b) { return fabs(a - b) < 1e-9; }

static void test_sp_pick_ref(void)
{
    world(33.0, 53.0);
    CHECK(sp_pick_ref(&W, 0) == 1);
    W.d[1].playing = 0; /* no other deck plays */
    CHECK(sp_pick_ref(&W, 0) == -SP_NO_PLAYING);
    /* decks 1 and 2 play */
    world(33.0, 53.0);
    deck(2, 1, 20.0, &T[1], R1, 4);
    CHECK(sp_pick_ref(&W, 0) == -SP_NO_MASTER);
    W.master[2] = 1;
    CHECK(sp_pick_ref(&W, 0) == 2);
    W.master[2] = 0;
    W.master[1] = 1;
    CHECK(sp_pick_ref(&W, 0) == 1);
    /* a MASTER mark on a deck that does not play, or on the paused deck itself, is ignored */
    W.master[1] = 0;
    W.master[3] = 1; /* deck 3 is empty */
    CHECK(sp_pick_ref(&W, 0) == -SP_NO_MASTER);
    W.master[0] = 1;
    CHECK(sp_pick_ref(&W, 0) == -SP_NO_MASTER);
    /* a playing deck that is not the one asked about, with the paused deck playing too: only others count */
    world(33.0, 53.0);
    W.d[0].playing = 1;
    CHECK(sp_pick_ref(&W, 0) == 1);
    CHECK(sp_pick_ref(&W, 7) == -SP_NO_PLAYING);
}

static void test_sp_target_parked_counts(void)
{
    sp_plan pl;
    world(33.0, 53.0);
    CHECK(sp_plan_make(&W, 0, 0.010, &pl) == SP_OK && near(pl.tgt_beat, 33.0) && near(pl.lead_s, 0.0));
    CHECK(pl.chip == R[1].rgb && pl.fam == FAM_DOWN);
    world(32.97, 53.0); /* the display snaps to 33: the target is the phrase it shows */
    CHECK(sp_plan_make(&W, 0, 0.010, &pl) == SP_OK && near(pl.tgt_beat, 33.0));
    CHECK(fabs(pl.lead_s - 0.015) < 1e-9); /* the lead is from the exact position */
    world(34.0, 53.0);
    CHECK(sp_plan_make(&W, 0, 0.010, &pl) == SP_OK && near(pl.tgt_beat, 65.0) && pl.chip == R[2].rgb);
    CHECK(fabs(pl.lead_s - 15.5) < 1e-9);
    world(100.0, 53.0); /* past the last phrase start */
    CHECK(sp_plan_make(&W, 0, 0.010, &pl) == SP_LAST);
}

static void test_sp_change_and_count(void)
{
    sp_plan pl;
    world(33.0, 53.0);
    CHECK(sp_plan_make(&W, 0, 0.010, &pl) == SP_OK);
    CHECK(pl.ref == 1 && near(pl.change_beat, 65.0) && pl.count == 12);
    CHECK(sp_count(&W, 0, &pl, 0.010) == 12);
    /* the paused deck 8 beats before its target (lead 4 s), the playing one 4 beats (2 s) before 65: 65 is too close */
    world(25.0, 61.0);
    CHECK(sp_plan_make(&W, 0, 0.010, &pl) == SP_OK);
    CHECK(near(pl.tgt_beat, 33.0) && near(pl.lead_s, 4.0) && near(pl.change_beat, 97.0));
    /* the margin: a change just inside lead + latency + margin is skipped, just outside is taken */
    world(33.0, 64.9); /* 0.1 beat = 50 ms to 65: more than 10 ms + 20 ms */
    CHECK(sp_plan_make(&W, 0, 0.010, &pl) == SP_OK && near(pl.change_beat, 65.0));
    world(33.0, 64.95); /* 25 ms: less than 30 ms */
    CHECK(sp_plan_make(&W, 0, 0.010, &pl) == SP_OK && near(pl.change_beat, 97.0));
    /* the playing deck on a phrase start itself: that change has just passed */
    world(33.0, 65.0);
    CHECK(sp_plan_make(&W, 0, 0.010, &pl) == SP_OK && near(pl.change_beat, 97.0));
    /* nothing ahead on the playing deck */
    world(33.0, 100.0);
    CHECK(sp_plan_make(&W, 0, 0.010, &pl) == SP_LAST);
}

/* the paused deck at +6 %: its lead is the beats at its live tempo */
static void test_sp_pitch(void)
{
    sp_plan pl;
    world(25.0, 20.0);
    W.d[0].bpm = 127.2;
    CHECK(sp_plan_make(&W, 0, 0.010, &pl) == SP_OK);
    CHECK(near(pl.tgt_beat, 33.0) && fabs(pl.lead_s - 8.0 * 60.0 / 127.2) < 1e-9);
    /* the playing deck's pitch shortens its wall time to the change */
    world(25.0, 61.0);
    W.d[1].bpm = 132.0; /* 4 beats in 4 * 60 / 132 = 1.82 s: less than the lead (4 s) */
    CHECK(sp_plan_make(&W, 0, 0.010, &pl) == SP_OK && near(pl.change_beat, 97.0));
    /* the count is in the playing deck's beats at its own tempo */
    world(33.0, 53.0);
    W.d[1].bpm = 132.0;
    CHECK(sp_plan_make(&W, 0, 0.100, &pl) == SP_OK && pl.count == 12 && sp_count(&W, 0, &pl, 0.100) == 12);
    CHECK(sp_count(&W, 0, &pl, 1.0) == 10); /* a second of latency is 2.2 beats */
}

/* the paused deck parked on a pickup: beat 1 has the number 2, so the downbeats are 4, 8, ... The target snaps to 4 and
 * the lead is 3 beats; the first phrase start >= beat_snap(p) is still the one the chip shows. */
static void test_sp_pickup_target(void)
{
    sp_plan pl;
    world(1.0, 53.0);
    grid(&T[0], 1);
    CHECK(T[0].bar[0] == 2 && T[0].bar[3] == 1);
    CHECK(sp_plan_make(&W, 0, 0.010, &pl) == SP_OK);
    CHECK(near(pl.tgt_beat, 4.0) && near(pl.lead_s, 1.5) && pl.chip == R[0].rgb && pl.fam == FAM_INTRO);
    /* a run with no downbeat at all is skipped: the next run is the target */
    world(1.0, 53.0);
    grid(&T[0], 1);
    phrase_run r0[4] = { { 1, 0x1, FAM_INTRO }, { 2, 0x2, FAM_UP }, { 33, 0x3, FAM_DOWN }, { 65, 0x4, FAM_CHORUS } };
    W.d[0].runs = r0; /* the Intro is beat 1 only (number 2): no downbeat; the Up is 2..32 and has beat 4 */
    CHECK(sp_plan_make(&W, 0, 0.010, &pl) == SP_OK && near(pl.tgt_beat, 4.0) && pl.chip == 0x2u && pl.fam == FAM_UP);
    /* a deck whose every remaining run lacks a downbeat has no target */
    world(60.0, 53.0);
    grid(&T[0], 1);
    phrase_run r1[2] = { { 59, 0x1, FAM_INTRO }, { 61, 0x2, FAM_UP } };
    T[0].end_beat = 63;
    W.d[0].runs = r1;
    W.d[0].nruns = 2; /* the downbeats are 4, 8, ...: 60 is one, but the run from 59 starts before beat_snap(60) */
    CHECK(sp_plan_make(&W, 0, 0.010, &pl) == SP_LAST); /* the run from 61 holds beats 61 and 62: no downbeat */
}

/* the playing deck's next phrase start is off the downbeat: the change snaps forward to its first downbeat */
static void test_sp_change_snaps(void)
{
    sp_plan pl;
    world(33.0, 53.0);
    grid(&T[1], 1); /* downbeats at 4, 8, ...: 65 is beat number 2 */
    CHECK(sp_plan_make(&W, 0, 0.010, &pl) == SP_OK);
    CHECK(near(pl.change_beat, 68.0) && pl.ref == 1);
    CHECK(pl.count == 15); /* 68 - 53, less a few ms */
    CHECK(sp_count(&W, 0, &pl, 0.010) == 15);
    /* the lead rule runs on the snapped time: the paused deck's lead is 7.5 s; 65 is 2 s away and its snapped beat 68
     * is 3.5 s away: both too close, so the next change, 97, snapped to 100 */
    world(18.0, 61.0);
    grid(&T[1], 1);
    CHECK(sp_plan_make(&W, 0, 0.010, &pl) == SP_OK && near(pl.tgt_beat, 33.0) && near(pl.lead_s, 7.5));
    CHECK(near(pl.change_beat, 100.0));
    /* a lead that 65 misses but its snapped beat 68 meets: 4 s lead, the playing deck 4.2 s before 68 */
    world(25.0, 59.6);
    grid(&T[1], 1);
    CHECK(sp_plan_make(&W, 0, 0.010, &pl) == SP_OK && near(pl.lead_s, 4.0) && near(pl.change_beat, 68.0));
    /* a change whose run has no downbeat is refused */
    world(33.0, 61.0);
    grid(&T[1], 1);
    phrase_run rr[3] = { { 1, 0x1, FAM_INTRO }, { 65, 0x2, FAM_UP }, { 67, 0x3, FAM_DOWN } };
    W.d[1].runs = rr; /* 65 and 66 only: beat numbers 2, 3 */
    CHECK(sp_plan_make(&W, 0, 0.010, &pl) == SP_REF_NODATA);
}

static void test_sp_refusals(void)
{
    sp_plan pl;
    world(33.0, 53.0);
    W.d[1].looping = 1;
    CHECK(sp_plan_make(&W, 0, 0.010, &pl) == SP_REF_LOOP);
    world(33.0, 53.0);
    W.d[1].data = PD_NOANALYSIS;
    CHECK(sp_plan_make(&W, 0, 0.010, &pl) == SP_REF_NODATA);
    world(33.0, 53.0);
    W.d[1].playing = 0;
    CHECK(sp_plan_make(&W, 0, 0.010, &pl) == SP_NO_PLAYING);
    world(33.0, 53.0);
    deck(2, 1, 5.0, &T[1], R1, 4);
    CHECK(sp_plan_make(&W, 0, 0.010, &pl) == SP_NO_MASTER);
    W.master[2] = 1; /* deck 3 (index 2) is the reference */
    CHECK(sp_plan_make(&W, 0, 0.010, &pl) == SP_OK && pl.ref == 2 && near(pl.change_beat, 33.0));
    world(33.0, 53.0);
    W.d[1].bpm = 0.0;
    CHECK(sp_plan_make(&W, 0, 0.010, &pl) == SP_REF_NODATA);
}

static void test_sp_make_req(void)
{
    sp_plan pl;
    ds_req r;
    world(25.0, 61.0);
    CHECK(sp_plan_make(&W, 0, 0.010, &pl) == SP_OK);
    CHECK(sp_make_req(&W, 0, &pl, &r) == 1);
    CHECK(r.ref == 1 && near(r.ref_at_s, 0.040 + 0.5 * 96.0) && near(r.ref_spb_s, 0.5));
    CHECK(near(r.tgt_at_s, 0.040 + 0.5 * 32.0) && near(r.tgt_spb_s, 0.5) && r.seq == 0);
}

typedef void (*test_fn)(void);
int main(int argc, char **argv)
{
    static const struct { const char *name; test_fn fn; } tests[] = {
        { "test_sp_pick_ref", test_sp_pick_ref },
        { "test_sp_target_parked_counts", test_sp_target_parked_counts },
        { "test_sp_change_and_count", test_sp_change_and_count },
        { "test_sp_pitch", test_sp_pitch },
        { "test_sp_pickup_target", test_sp_pickup_target },
        { "test_sp_change_snaps", test_sp_change_snaps },
        { "test_sp_refusals", test_sp_refusals },
        { "test_sp_make_req", test_sp_make_req },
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
    printf("test_startplan: %d tests, %d checks, %d failed\n", n, checks, bad);
    return bad ? 1 : 0;
}
