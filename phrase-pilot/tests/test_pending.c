/* SPDX-License-Identifier: GPL-3.0-only
 * Unit tests for pending.c: the per-deck pending-action engine (what a press requests, what it cancels, what the
 * label says). The track is built by hand: 136 beats at 40 ms + 500 ms per beat, runs Intro 1, Break 33, Drop 65 and
 * Outro 97 (end_beat 129, exclusive: the Outro is 97..128), bar[i] = i % 4 + 1. */
#include <math.h>
#include <stdio.h>
#include <string.h>

#include "deckjump.h"
#include "deckstart.h"
#include "pending.h"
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

static track_data T;
static phrase_run R[4] = { { 1, 0x111111, FAM_INTRO }, { 33, 0x222222, FAM_DOWN }, { 65, 0x333333, FAM_CHORUS },
                           { 97, 0x444444, FAM_OUTRO } };
static pa_state S;
static pa_world W;
static pa_out o;

#define T0 100000u

static void setup(void)
{
    memset(&T, 0, sizeof T);
    T.end_beat = 129;
    T.nbeats = 136;
    for (int i = 0; i < T.nbeats; i++) {
        T.ms[i] = 40u + 500u * (unsigned)i;
        T.bar[i] = (uint8_t)(i % 4 + 1);
    }
    memset(&S, 0, sizeof S);
    pa_init(&S);
    memset(&W, 0, sizeof W);
    memset(&o, 0, sizeof o);
}
/* deck 0 at p, playing, quantize q; the other decks empty */
static void world(double p, int playing, int q)
{
    memset(&W, 0, sizeof W);
    for (int i = 0; i < PJ_DECKS; i++) W.d[i].data = PD_EMPTY;
    pa_deck *d = &W.d[0];
    d->data = PD_OK;
    d->td = &T;
    d->runs = R;
    d->nruns = 4;
    d->p = p;
    d->bpm = 120.0;
    d->playing = playing;
    d->cid = 77;
    W.quantize = q;
    W.now_ms = T0;
}
static int is_label(const pj_label *l, int state, const char *words)
{
    return l->state == state && strcmp(l->words, words) == 0;
}
static int refused(const char *words)
{
    return o.req == PR_NONE && o.cancel_seq == 0 && o.label && o.hold_ms == LABEL_HOLD_MS &&
           is_label(&o.lab, LB_REFUSED, words);
}
static int out_zero(void)
{
    pa_out z;
    memset(&z, 0, sizeof z);
    return memcmp(&z, &o, sizeof z) == 0;
}
static void press(int b)
{
    pa_press(&S, 0, b, &W, &o);
    if (o.req == PR_AT) { /* every playing jump moves a whole number of bars */
        double d = S.s[0].target - S.s[0].at;
        CHECK(fmod(d, 4.0) == 0.0 && S.s[0].at == floor(S.s[0].at) && S.s[0].target == floor(S.s[0].target));
    }
}

/* a grid whose phrases start off the downbeat: beat_number = (i + 1) % 4 + 1 for beat i + 1, so beat 1 is number 2 and
 * the downbeats are 4, 8, ... */
static phrase_run RO[4] = { { 1, 0xA1A1A1, FAM_INTRO }, { 36, 0xB2B2B2, FAM_DOWN }, { 68, 0xC3C3C3, FAM_CHORUS }, { 0, 0, 0 } };
static void world_off(double p, int nruns)
{
    world(p, 1, 1);
    for (int i = 0; i < T.nbeats; i++) T.bar[i] = (uint8_t)((i + 1) % 4 + 1);
    W.d[0].runs = RO;
    W.d[0].nruns = nruns;
}
static void test_pa_off_downbeat(void)
{
    RO[1].start = 36;
    RO[2].start = 68;
    world_off(40.5, 3); /* b = 44; the Break (36) is a downbeat: no snap */
    press(PB_TS_PREV);
    CHECK(o.req == PR_AT && S.s[0].at == 44.0 && S.s[0].target == 36.0 && o.r.dir == JUMP_REV && o.r.beat[0] == jump_beat(8, 1));
    setup();
    world_off(38.0, 3); /* within 4 beats of the Break: the Intro, which starts on beat 1 (number 2): lands on 4 */
    press(PB_TS_PREV);
    CHECK(o.req == PR_AT && S.s[0].at == 40.0 && S.s[0].target == 4.0 && o.r.dir == JUMP_REV && o.r.beat[0] == jump_beat(36, 1));
    CHECK(strcmp(o.lab.words, "Intro") == 0 && o.lab.chip == RO[0].rgb);
    setup();
    RO[1].start = 38; /* a Break starting 2 beats after a downbeat */
    world_off(42.5, 3);
    press(PB_TS_PREV); /* b = 44: 38 snaps forward to 40 */
    CHECK(o.req == PR_AT && S.s[0].at == 44.0 && S.s[0].target == 40.0 && o.r.beat[0] == jump_beat(4, 1) && o.r.dir == JUMP_REV);
    CHECK(strcmp(o.lab.words, "Break") == 0 && o.lab.chip == RO[1].rgb);
    pa_sent(&S, 0, 3);
    press(PB_TS_PREV); /* a step: the Intro, 44 -> 4 */
    CHECK(o.cancel_seq == 3 && S.s[0].target == 4.0 && o.r.beat[0] == jump_beat(40, 1));
    setup();
    world_off(42.5, 3);
    press(PB_TS_NEXT); /* b = 44: Drop at 68 (a downbeat) */
    CHECK(o.req == PR_AT && S.s[0].at == 44.0 && S.s[0].target == 68.0 && o.r.dir == JUMP_FWD);
    RO[1].start = 36;
}
static void test_pa_off_downbeat_search(void)
{
    RO[1].start = 36;
    RO[2].start = 68;
    world_off(10.0, 3); /* Repeat the Intro: its end is 36, it starts on 1: lands on 4, not 1 */
    press(PB_S_BACK);
    CHECK(o.req == PR_AT && S.s[0].at == 36.0 && S.s[0].target == 4.0 && o.r.dir == JUMP_REV && o.r.beat[0] == jump_beat(32, 1));
    CHECK(strcmp(o.lab.words, "Repeat Intro") == 0 && o.lab.chip == RO[0].rgb);
    setup();
    world_off(10.0, 3); /* Skip the Break: lands on the Drop at 68 */
    press(PB_S_FWD);
    CHECK(o.req == PR_AT && S.s[0].at == 36.0 && S.s[0].target == 68.0 && o.r.dir == JUMP_FWD && o.r.beat[0] == jump_beat(32, 1));
    CHECK(strcmp(o.lab.words, "Skip Break") == 0);
    setup();
    RO[1].start = 38;
    world_off(50.0, 3);
    press(PB_S_BACK); /* the Break ends at 68, starts at 38: 68 - 38 = 30, snaps forward to 40 */
    CHECK(o.req == PR_AT && S.s[0].at == 68.0 && S.s[0].target == 40.0 && o.r.beat[0] == jump_beat(28, 1));
    /* a run shorter than 4 beats cannot hold a whole-bar landing */
    setup();
    RO[1].start = 36;
    RO[2].start = 38;
    RO[3].start = 68;
    RO[3].rgb = 0xD4D4D4;
    RO[3].fam = FAM_OUTRO;
    world_off(36.2, 4); /* the Break is 36..37 */
    press(PB_S_BACK); /* e = 38, t' = 38 is not inside the run */
    CHECK(refused(LBT_NOANALYSIS));
    CHECK(S.s[0].kind == PA_NONE);
    setup();
    world_off(30.0, 4);
    press(PB_S_FWD); /* skip the Intro (ends 36): the run after the Break starts at 38, snapped to 40 */
    CHECK(o.req == PR_AT && S.s[0].at == 36.0 && S.s[0].target == 40.0 && o.r.beat[0] == jump_beat(4, 1) && o.r.dir == JUMP_FWD);
    RO[2].start = 68;
    RO[3].start = 0;
}
static void test_pa_ts_playing_next(void)
{
    world(42.6, 1, 1);
    press(PB_TS_NEXT);
    CHECK(o.req == PR_AT && o.r.timed && o.r.beat[0] == 0x00010014u && o.r.dir == JUMP_FWD); /* at 45 -> 65 */
    CHECK(o.label && o.lab.state == LB_WAITS && o.lab.icon == LI_TS_NEXT && strcmp(o.lab.words, "Drop") == 0);
    CHECK(o.lab.count == 3 && o.lab.chip == R[2].rgb && o.lab.suffix[0] == 0 && o.hold_ms == 0);
    CHECK(o.cancel_seq == 0);
    CHECK(fabs(o.r.at_s - (beat_to_ms(T.ms, T.nbeats, 45.0) / 1000.0 - QBAR_LEAD_MS / 1000.0)) < 1e-9); /* the Q-on window */
    CHECK(S.s[0].kind == PA_TS && S.s[0].at == 45.0 && S.s[0].target == 65.0);
}
static void test_pa_ts_playing_prev_and_first_bar(void)
{
    world(42.6, 1, 1);
    press(PB_TS_PREV); /* at 45 -> 33 */
    CHECK(o.req == PR_AT && o.r.dir == JUMP_REV && o.r.beat[0] == jump_beat(12, 1));
    CHECK(o.lab.icon == LI_TS_PREV && strcmp(o.lab.words, "Break") == 0 && o.lab.chip == R[1].rgb);
    setup();
    world(34.0, 1, 1); /* within 4 beats of the Break's start: the first bar is measured at the press (D23) */
    press(PB_TS_PREV); /* at 37 -> 1 */
    CHECK(o.req == PR_AT && o.r.dir == JUMP_REV && o.r.beat[0] == jump_beat(36, 1));
    CHECK(strcmp(o.lab.words, "Intro") == 0 && o.lab.chip == R[0].rgb);
}
static void test_pa_ts_last_bar(void)
{
    world(62.5, 1, 1); /* b = 65, which is a run start; the default is the run after it */
    press(PB_TS_NEXT);
    CHECK(o.req == PR_AT && o.r.dir == JUMP_FWD && o.r.beat[0] == jump_beat(32, 1) && S.s[0].at == 65.0);
    CHECK(strcmp(o.lab.words, "Outro") == 0);
}
static void test_pa_ts_min_lead(void)
{
    world(44.9, 1, 1); /* 50 ms before beat 45: too close */
    press(PB_TS_NEXT);
    CHECK(o.req == PR_AT && S.s[0].at == 49.0 && o.r.beat[0] == jump_beat(16, 1));
    setup();
    world(44.8, 1, 1); /* 100 ms before: far enough */
    press(PB_TS_NEXT);
    CHECK(S.s[0].at == 45.0);
}
static void test_pa_ts_paused(void)
{
    world(10.0, 0, 1);
    press(PB_TS_NEXT);
    CHECK(o.req == PR_NOW && o.r.timed == 0 && fabs(o.r.delta_beats - 23.0) < 1e-9);
    CHECK(o.label && o.hold_ms == LABEL_HOLD_MS && o.lab.state == LB_DONE && strcmp(o.lab.words, "Break") == 0);
    CHECK(S.s[0].kind == PA_NONE);
    setup();
    world(33.0, 0, 1);
    press(PB_TS_PREV);
    CHECK(o.req == PR_NOW && o.r.dir == JUMP_REV && fabs(o.r.delta_beats + 32.0) < 1e-9);
    CHECK(o.lab.state == LB_DONE && strcmp(o.lab.words, "Intro") == 0 && o.lab.icon == LI_TS_PREV);
}
/* a stopped deck's phrase is that of the beat the display shows (0.2.2): at 32.9 the display shows beat 33, the Break,
 * so forward goes to the Drop (32.1 beats), not to the Break 0.1 beat ahead; back goes to the Intro */
static void test_pa_ts_paused_snaps(void)
{
    world(32.9, 0, 1);
    press(PB_TS_NEXT);
    CHECK(o.req == PR_NOW && fabs(o.r.delta_beats - 32.1) < 1e-9 && strcmp(o.lab.words, "Drop") == 0);
    setup();
    world(32.9, 0, 1);
    press(PB_TS_PREV);
    CHECK(o.req == PR_NOW && fabs(o.r.delta_beats + 31.9) < 1e-9 && strcmp(o.lab.words, "Intro") == 0);
    setup();
    world(33.3, 0, 1); /* in the first beat of the Break: back goes to the previous phrase, and the label says so */
    press(PB_TS_PREV);
    CHECK(o.req == PR_NOW && fabs(o.r.delta_beats + 32.3) < 1e-9 && strcmp(o.lab.words, "Intro") == 0);
}
/* 1.0.1: a deck parked on the track's first beat can read a hair before beat 1 of the grid (b.sr's deck test: "it only
 * fails on the track's first beat"). The stretch before beat 1 is a real position, not "Not ready". T: beat 1 at 40 ms,
 * 500 ms per beat, so time 0 is beat 0.92 and 39.5 ms is beat 0.999. */
static void world_start(double p0, double p1);
static int is_start_out(void);
static void test_pa_first_beat(void)
{
    world(0.999, 0, 1); /* paused: the display shows beat 1, the Intro; forward goes to the Break */
    press(PB_TS_NEXT);
    CHECK(o.req == PR_NOW && o.r.dir == JUMP_FWD && fabs(o.r.delta_beats - 32.001) < 1e-9);
    CHECK(o.lab.state == LB_DONE && strcmp(o.lab.words, "Break") == 0);
    setup();
    world(0.92, 0, 1); /* paused at time 0: beat 1 on the display too */
    press(PB_TS_NEXT);
    CHECK(o.req == PR_NOW && fabs(o.r.delta_beats - 32.08) < 1e-9 && strcmp(o.lab.words, "Break") == 0);
    setup();
    world(0.999, 0, 1); /* nothing before the first phrase */
    press(PB_TS_PREV);
    CHECK(refused(LBT_FIRST));
    setup();
    world_start(0.999, 53.0); /* ▶▶: the paused deck starts with its Intro (beat 1) on deck 2's next phrase change */
    press(PB_S_FWD);
    CHECK(is_start_out() && S.s[0].target == 1.0 && fabs(o.ds.tgt_at_s - 0.040) < 1e-9 && o.lab.chip == R[0].rgb);
    setup();
    world(0.95, 1, 1); /* playing before beat 1: the first bar far enough ahead is beat 5, the Break lands on 33 */
    press(PB_TS_NEXT);
    CHECK(o.req == PR_AT && S.s[0].at == 5.0 && S.s[0].target == 33.0);
}
/* a grid whose beat 1 is 300 ms in: time 0 is beat 0.4, too far from beat 1 to snap; forward goes to the first phrase */
static void lead_in_grid(void)
{
    for (int i = 0; i < T.nbeats; i++) T.ms[i] = 300u + 500u * (unsigned)i;
}
static void test_pa_lead_in(void)
{
    lead_in_grid();
    world(0.4, 0, 1);
    press(PB_TS_NEXT);
    CHECK(o.req == PR_NOW && o.r.dir == JUMP_FWD && fabs(o.r.delta_beats - 0.6) < 1e-9 && strcmp(o.lab.words, "Intro") == 0);
    setup();
    lead_in_grid();
    world(0.4, 0, 1);
    press(PB_TS_PREV);
    CHECK(refused(LBT_FIRST));
    setup();
    lead_in_grid();
    world(0.3, 0, 1); /* before time 0: not a position a deck can have */
    press(PB_TS_NEXT);
    CHECK(refused(LBT_NOTREADY));
}
static void test_pa_ts_steps(void)
{
    world(10.0, 1, 1);
    press(PB_TS_NEXT);
    pa_sent(&S, 0, 7); /* at 13 -> 33 */
    CHECK(o.req == PR_AT && S.s[0].seq == 7);
    press(PB_TS_NEXT);
    CHECK(o.cancel_seq == 7 && o.req == PR_AT && o.r.beat[0] == jump_beat(52, 1) && strcmp(o.lab.suffix, "2 phrases") == 0);
    CHECK(strcmp(o.lab.words, "Drop") == 0 && S.s[0].at == 13.0);
    pa_sent(&S, 0, 8);
    press(PB_TS_NEXT);
    CHECK(o.cancel_seq == 8 && o.r.beat[0] == jump_beat(84, 1) && strcmp(o.lab.suffix, "3 phrases") == 0);
    pa_sent(&S, 0, 9);
    press(PB_TS_PREV);
    CHECK(o.cancel_seq == 9 && o.r.beat[0] == jump_beat(52, 1) && strcmp(o.lab.suffix, "2 phrases") == 0);
    pa_sent(&S, 0, 10);
    press(PB_TS_PREV);
    CHECK(o.cancel_seq == 10 && o.r.beat[0] == jump_beat(20, 1) && o.lab.suffix[0] == 0);
    pa_sent(&S, 0, 11);
    press(PB_TS_PREV); /* crosses "no jump" */
    CHECK(o.cancel_seq == 11 && o.req == PR_NONE && o.lab.state == LB_CANCELLED && strcmp(o.lab.words, "Cancelled") == 0);
    CHECK(o.label && S.s[0].kind == PA_NONE);
    /* the other side of the line: a first press of ◀ steps back through earlier phrases, ▶ then cancels at the default */
    setup();
    world(70.0, 1, 1); /* b = 73, default ◀ = Drop (65) */
    press(PB_TS_PREV);
    pa_sent(&S, 0, 3);
    CHECK(o.req == PR_AT && o.r.beat[0] == jump_beat(8, 1) && strcmp(o.lab.words, "Drop") == 0);
    press(PB_TS_PREV);
    CHECK(o.cancel_seq == 3 && o.r.beat[0] == jump_beat(40, 1) && strcmp(o.lab.suffix, "2 phrases") == 0);
    pa_sent(&S, 0, 4);
    press(PB_TS_NEXT);
    CHECK(o.cancel_seq == 4 && o.r.beat[0] == jump_beat(8, 1) && o.lab.suffix[0] == 0);
    pa_sent(&S, 0, 5);
    press(PB_TS_NEXT);
    CHECK(o.cancel_seq == 5 && o.req == PR_NONE && o.lab.state == LB_CANCELLED);
}
static void test_pa_ts_step_past_last(void)
{
    world(70.0, 1, 1);
    press(PB_TS_NEXT); /* -> 97 */
    pa_sent(&S, 0, 7);
    CHECK(o.req == PR_AT && strcmp(o.lab.words, "Outro") == 0);
    press(PB_TS_NEXT);
    CHECK(refused(LBT_LAST));
    CHECK(S.s[0].kind == PA_TS && S.s[0].seq == 7 && S.s[0].step == 0);
    /* past the first phrase */
    setup();
    world(34.0, 1, 1); /* ◀ -> Intro */
    press(PB_TS_PREV);
    pa_sent(&S, 0, 8);
    press(PB_TS_PREV);
    CHECK(refused(LBT_FIRST));
    CHECK(S.s[0].kind == PA_TS && S.s[0].seq == 8);
}
static void test_pa_refusals(void)
{
    world(10.0, 1, 1);
    W.d[0].data = PD_EMPTY;
    press(PB_TS_NEXT);
    CHECK(refused(LBT_NOTRACK));
    world(10.0, 1, 1);
    W.d[0].jump_state = DJ_OFF_FAILED;
    press(PB_TS_NEXT);
    CHECK(refused(LBT_OFF));
    world(10.0, 1, 1);
    W.d[0].jump_state = DJ_OFF_NOT_CAPTURED;
    press(PB_TS_NEXT);
    CHECK(refused(LBT_NOTREADY));
    world(10.0, 1, 1);
    W.d[0].data = PD_WAIT;
    press(PB_TS_NEXT);
    CHECK(refused(LBT_NOTREADY));
    world(10.0, 1, 1);
    W.d[0].data = PD_NOANALYSIS;
    press(PB_TS_NEXT);
    CHECK(refused(LBT_NOANALYSIS));
    world(10.0, 1, 1);
    W.d[0].looping = 1;
    press(PB_TS_NEXT);
    CHECK(refused(LBT_LOOP));
    world(10.0, 1, 1); /* the order: no track beats jumping off, off beats not ready, not ready beats no analysis */
    W.d[0].data = PD_EMPTY;
    W.d[0].jump_state = DJ_OFF_FAILED;
    press(PB_S_BACK);
    CHECK(refused(LBT_NOTRACK));
    world(10.0, 1, 1);
    W.d[0].jump_state = DJ_OFF_FAILED;
    W.d[0].data = PD_WAIT;
    press(PB_S_BACK);
    CHECK(refused(LBT_OFF));
    world(10.0, 1, 1);
    W.d[0].data = PD_NOANALYSIS;
    W.d[0].looping = 1;
    press(PB_S_FWD);
    CHECK(refused(LBT_NOANALYSIS));
    world(10.0, 1, 1); /* SEARCH during a loop (D7) */
    W.d[0].looping = 1;
    press(PB_S_BACK);
    CHECK(refused(LBT_LOOP));
    world(2.0, 1, 1);
    press(PB_TS_PREV);
    CHECK(refused(LBT_FIRST));
    world(100.0, 1, 1);
    press(PB_TS_NEXT);
    CHECK(refused(LBT_LAST));
    CHECK(S.s[0].kind == PA_NONE);
    world(135.0, 1, 1); /* no bar start ahead in the grid */
    press(PB_TS_NEXT);
    CHECK(refused(LBT_NOANALYSIS));
}
static void test_pa_repeat_skip(void)
{
    world(10.0, 1, 1);
    press(PB_S_BACK); /* at 33 -> 1 */
    CHECK(o.req == PR_AT && o.r.timed && o.r.dir == JUMP_REV && o.r.beat[0] == jump_beat(32, 1) && S.s[0].kind == PA_REPEAT);
    CHECK(o.label && o.lab.state == LB_WAITS && strcmp(o.lab.words, "Repeat Intro") == 0 && o.lab.chip == R[0].rgb);
    CHECK(o.lab.icon == LI_S_BACK && o.lab.count == 23 && S.s[0].at == 33.0 && S.s[0].target == 1.0);
    setup();
    world(10.0, 1, 1);
    press(PB_S_FWD); /* at 33 -> 65 */
    CHECK(o.req == PR_AT && o.r.dir == JUMP_FWD && o.r.beat[0] == jump_beat(32, 1) && S.s[0].kind == PA_SKIP);
    CHECK(strcmp(o.lab.words, "Skip Break") == 0 && o.lab.chip == R[1].rgb && o.lab.icon == LI_S_FWD);
    setup();
    world(32.2, 1, 1); /* the last beat of the Intro: the Break is the phrase */
    press(PB_S_BACK);
    CHECK(S.s[0].at == 65.0 && S.s[0].target == 33.0 && strcmp(o.lab.words, "Repeat Break") == 0);
    setup();
    world(70.0, 1, 1); /* P = Drop, P+1 = Outro, no P+2 */
    press(PB_S_FWD);
    CHECK(refused(LBT_LAST));
    CHECK(S.s[0].kind == PA_NONE);
    press(PB_S_BACK); /* the Drop ends at 97 */
    CHECK(S.s[0].at == 97.0 && S.s[0].target == 65.0 && strcmp(o.lab.words, "Repeat Drop") == 0);
    setup();
    world(100.0, 1, 1); /* the last phrase ends at end_beat, which is exclusive: 129 -> 97 is 32 beats */
    press(PB_S_BACK);
    CHECK(o.req == PR_AT && o.r.dir == JUMP_REV && o.r.beat[0] == jump_beat(32, 1));
    CHECK(S.s[0].at == 129.0 && S.s[0].target == 97.0 && strcmp(o.lab.words, "Repeat Outro") == 0 && o.lab.chip == R[3].rgb);
    setup();
    world(100.0, 1, 1);
    press(PB_S_FWD); /* nothing after the Outro to skip to */
    CHECK(refused(LBT_LAST));
    /* end_beat beyond the grid: Last phrase */
    setup();
    T.nbeats = 128;
    world(100.0, 1, 1);
    press(PB_S_BACK);
    CHECK(refused(LBT_LAST));
    /* the Outro's last beat: nothing follows it */
    setup();
    world(128.2, 1, 1);
    press(PB_S_BACK);
    CHECK(refused(LBT_LAST));
}
static void test_pa_search_second_press_cancels(void)
{
    world(10.0, 1, 1);
    press(PB_S_BACK);
    pa_sent(&S, 0, 5);
    press(PB_S_FWD);
    CHECK(o.cancel_seq == 5 && o.req == PR_NONE && o.label && o.lab.state == LB_CANCELLED && strcmp(o.lab.words, "Cancelled") == 0);
    CHECK(S.s[0].kind == PA_NONE);
    press(PB_S_BACK); /* free again: a fresh Repeat */
    CHECK(o.req == PR_AT && S.s[0].kind == PA_REPEAT);
    pa_sent(&S, 0, 6);
    press(PB_S_BACK);
    CHECK(o.cancel_seq == 6 && o.req == PR_NONE && o.lab.state == LB_CANCELLED);
}
static void test_pa_groups_replace(void)
{
    world(10.0, 1, 1);
    press(PB_S_BACK);
    pa_sent(&S, 0, 5);
    press(PB_TS_NEXT);
    CHECK(o.cancel_seq == 5 && o.req == PR_AT && S.s[0].kind == PA_TS && S.s[0].at == 13.0 && S.s[0].target == 33.0);
    CHECK(o.r.beat[0] == jump_beat(20, 1) && o.lab.state == LB_WAITS && o.lab.suffix[0] == 0);
    pa_sent(&S, 0, 6);
    press(PB_S_BACK);
    CHECK(o.cancel_seq == 6 && o.req == PR_AT && S.s[0].kind == PA_REPEAT && strcmp(o.lab.words, "Repeat Intro") == 0);
}
/* Start with the phrase: deck 0 is the paused deck (at p0), deck 1 plays (at p1) on the same 120-BPM track */
static void world_start(double p0, double p1)
{
    world(p0, 0, 1);
    pa_deck *r = &W.d[1];
    r->data = PD_OK;
    r->td = &T;
    r->runs = R;
    r->nruns = 4;
    r->p = p1;
    r->bpm = 120.0;
    r->playing = 1;
    r->cid = 78;
}
static int is_start_out(void)
{
    return o.req == PR_START && o.label && o.hold_ms == 0 && o.lab.state == LB_WAITS && o.lab.icon == LI_PLAY;
}
static void test_pa_paused_search(void)
{
    world(10.0, 0, 1);
    press(PB_S_BACK);
    CHECK(out_zero()); /* D6: nothing pending, nothing happens */
    press(PB_S_FWD); /* nothing plays: the start has no deck to follow */
    CHECK(refused(LBT_NOPLAYING));
    CHECK(S.s[0].kind == PA_NONE);
    /* the jump facade not being there or failed does not touch a start or a paused SEARCH press */
    world_start(33.0, 53.0);
    W.d[0].jump_state = DJ_OFF_FAILED;
    press(PB_S_BACK);
    CHECK(out_zero());
    press(PB_S_FWD);
    CHECK(is_start_out());
    setup();
    world_start(33.0, 53.0);
    W.d[0].jump_state = DJ_OFF_NOT_CAPTURED;
    press(PB_S_FWD);
    CHECK(is_start_out());
}
/* F1: a deck whose flag reads 1 but which stands still (it was just paused, or its jump just landed) takes the PAUSED
 * branch at the press: a paused jump at once, never a timed request, and ▶▶ is a start, not a Skip */
static void test_pa_standing_takes_paused_branch(void)
{
    world(10.0, 1, 1);
    W.d[0].standing = 1;
    press(PB_TS_NEXT);
    CHECK(o.req == PR_NOW && o.r.timed == 0 && fabs(o.r.delta_beats - 23.0) < 1e-9 && S.s[0].kind == PA_NONE);
    CHECK(o.lab.state == LB_DONE && strcmp(o.lab.words, "Break") == 0);
    setup();
    world(33.0, 1, 1);
    W.d[0].standing = 1;
    press(PB_TS_PREV);
    CHECK(o.req == PR_NOW && o.r.timed == 0 && o.r.dir == JUMP_REV && fabs(o.r.delta_beats + 32.0) < 1e-9);
    /* inside the Q-on window of the next bar: still paused, still at once */
    setup();
    world(44.97, 1, 1);
    W.d[0].standing = 1;
    press(PB_TS_NEXT);
    CHECK(o.req == PR_NOW && o.r.timed == 0 && S.s[0].kind == PA_NONE);
    /* SEARCH: ◀◀ is nothing (D6), ▶▶ is a start, with the other deck as the reference */
    setup();
    world_start(33.0, 53.0);
    W.d[0].playing = 1;
    W.d[0].standing = 1;
    press(PB_S_BACK);
    CHECK(out_zero() && S.s[0].kind == PA_NONE);
    press(PB_S_FWD);
    CHECK(is_start_out() && strcmp(o.lab.words, "Start with deck 2") == 0 && S.s[0].kind == PA_START);
    /* a standing deck is no reference for another deck's start */
    setup();
    world_start(33.0, 53.0);
    W.d[1].standing = 1;
    press(PB_S_FWD);
    CHECK(refused(LBT_NOPLAYING));
    /* the same deck, moving (standing 0): the playing branch, a timed request */
    setup();
    world(10.0, 1, 1);
    press(PB_TS_NEXT);
    CHECK(o.req == PR_AT && S.s[0].kind == PA_TS);
}
/* F1: a start made on a deck whose flag reads 1 but which stands (it was just paused): the flag falling to 0, as it
 * does within 250 ms, is no reason to cancel; the deck truly starting (flag 1 and moving) is */
static void test_pa_start_on_standing_deck(void)
{
    world_start(33.0, 53.0);
    W.d[0].playing = 1;
    W.d[0].standing = 1;
    press(PB_S_FWD);
    CHECK(is_start_out());
    pa_sent(&S, 0, 1);
    for (int i = 1; i <= 12; i++) { /* the flag falls after a few ticks; the other deck plays on */
        W.now_ms += 33;
        W.d[1].p += 0.066;
        W.d[0].playing = i < 5 ? 1 : 0;
        W.d[0].standing = i < 5;
        pa_tick(&S, 0, &W, &o);
        CHECK(o.cancel_seq == 0 && o.req == PR_NONE && S.s[0].kind == PA_START);
    }
    W.now_ms += 33;
    W.d[1].p += 0.066;
    W.d[0].playing = 1; /* somebody pressed PLAY: flag 1 and moving */
    W.d[0].standing = 0;
    pa_tick(&S, 0, &W, &o);
    CHECK(o.cancel_seq == 1 && o.cancel_ds == 1 && S.s[0].kind == PA_NONE && o.lab.state == LB_CANCELLED);
    /* a start made on a deck whose flag is 0 keeps its old rule: the flag flipping to 1 cancels, moving or not */
    setup();
    world_start(33.0, 53.0);
    press(PB_S_FWD);
    pa_sent(&S, 0, 1);
    W.now_ms += 33;
    W.d[1].p += 0.066;
    W.d[0].playing = 1;
    W.d[0].standing = 1;
    pa_tick(&S, 0, &W, &o);
    CHECK(o.cancel_seq == 1 && S.s[0].kind == PA_NONE);
}
static void test_pa_start(void)
{
    world_start(33.0, 53.0);
    press(PB_S_FWD);
    CHECK(is_start_out() && strcmp(o.lab.words, "Start with deck 2") == 0 && o.lab.chip == R[1].rgb && o.lab.count == 12);
    CHECK(o.cancel_seq == 0 && o.lab.suffix[0] == 0);
    CHECK(o.ds.ref == 1 && fabs(o.ds.ref_at_s - (0.040 + 0.5 * 64.0)) < 1e-9 && fabs(o.ds.tgt_at_s - (0.040 + 0.5 * 32.0)) < 1e-9);
    CHECK(fabs(o.ds.ref_spb_s - 0.5) < 1e-9 && fabs(o.ds.tgt_spb_s - 0.5) < 1e-9);
    CHECK(S.s[0].kind == PA_START && S.s[0].ref == 1 && S.s[0].at == 65.0 && S.s[0].target == 33.0 && S.s[0].seq == 0);
    pa_sent(&S, 0, 4);
    CHECK(S.s[0].seq == 4);
    /* a second ▶▶ cancels: the start's request is the one to withdraw */
    press(PB_S_FWD);
    CHECK(o.cancel_seq == 4 && o.cancel_ds == 1 && o.req == PR_NONE && o.label && o.lab.state == LB_CANCELLED);
    CHECK(strcmp(o.lab.words, "Cancelled") == 0 && o.hold_ms == LABEL_HOLD_MS && S.s[0].kind == PA_NONE);
    /* ◀◀ with a start pending cancels it too */
    world_start(33.0, 53.0);
    press(PB_S_FWD);
    pa_sent(&S, 0, 5);
    press(PB_S_BACK);
    CHECK(o.cancel_seq == 5 && o.cancel_ds == 1 && strcmp(o.lab.words, "Cancelled") == 0 && S.s[0].kind == PA_NONE);
    /* a jump's pending number is not a start's */
    world(42.6, 1, 1);
    press(PB_TS_NEXT);
    CHECK(o.req == PR_AT);
    pa_sent(&S, 0, 6);
    press(PB_S_BACK);
    CHECK(o.cancel_seq == 6 && o.cancel_ds == 0);
}
static void test_pa_start_refusals(void)
{
    setup();
    world_start(33.0, 53.0);
    W.d[1].playing = 0;
    press(PB_S_FWD);
    CHECK(refused(LBT_NOPLAYING) && S.s[0].kind == PA_NONE);
    setup();
    world_start(33.0, 53.0);
    W.d[2] = W.d[1];
    W.d[2].cid = 79;
    press(PB_S_FWD);
    CHECK(refused(LBT_NOMASTER));
    W.master[2] = 1;
    press(PB_S_FWD);
    CHECK(is_start_out() && strcmp(o.lab.words, "Start with deck 3") == 0 && S.s[0].ref == 2);
    setup();
    world_start(33.0, 53.0);
    W.d[1].looping = 1;
    press(PB_S_FWD);
    CHECK(refused(LBT_LOOP));
    setup();
    world_start(33.0, 53.0);
    W.d[1].data = PD_NOANALYSIS;
    press(PB_S_FWD);
    CHECK(refused(LBT_NOANALYSIS));
    setup();
    world_start(100.0, 53.0);
    press(PB_S_FWD);
    CHECK(refused(LBT_LAST));
    setup();
    world_start(33.0, 53.0);
    W.d[0].start_state = DS_OFF_FAILED;
    press(PB_S_FWD);
    CHECK(refused(LBT_NA) && S.s[0].kind == PA_NONE);
    setup();
    world_start(33.0, 53.0);
    W.d[0].start_state = DS_OFF_NOT_CAPTURED;
    press(PB_S_FWD);
    CHECK(refused(LBT_NOTREADY));
    setup();
    world_start(33.0, 53.0);
    W.d[0].looping = 1; /* the paused deck itself in a loop */
    press(PB_S_FWD);
    CHECK(refused(LBT_LOOP));
    setup();
    world_start(33.0, 53.0);
    W.d[0].data = PD_EMPTY;
    press(PB_S_FWD);
    CHECK(refused(LBT_NOTRACK));
}
static void start_pending(void)
{
    setup();
    world_start(33.0, 53.0);
    press(PB_S_FWD);
    pa_sent(&S, 0, 7);
}
static void tick_to(unsigned dt_ms, double p0, double p1)
{
    W.now_ms = T0 + dt_ms;
    W.d[0].p = p0;
    W.d[1].p = p1;
    pa_tick(&S, 0, &W, &o);
}
static void test_pa_start_cancel_rules(void)
{
    start_pending();
    tick_to(33, 33.0, 53.0 + 0.066); /* the playing deck advances 2 beats a second: no cancel */
    CHECK(o.cancel_seq == 0 && S.s[0].kind == PA_START && o.req == PR_NONE);
    /* the playing deck stops */
    start_pending();
    W.d[1].playing = 0;
    tick_to(33, 33.0, 53.0);
    CHECK(o.cancel_seq == 7 && o.cancel_ds == 1 && o.label && o.lab.state == LB_CANCELLED && S.s[0].kind == PA_NONE);
    /* ... and a stop within the hold after a call of that deck (its own jump) does not */
    start_pending();
    W.d[1].playing = 0;
    W.d[1].has_call = 1;
    W.d[1].last_call_ms = T0;
    tick_to(33, 33.0, 53.066);
    CHECK(o.cancel_seq == 0 && S.s[0].kind == PA_START);
    /* the playing deck jumps (more than a beat from where it should be), forward and back */
    start_pending();
    tick_to(33, 33.0, 20.0);
    CHECK(o.cancel_seq == 7 && o.cancel_ds == 1 && S.s[0].kind == PA_NONE);
    start_pending();
    tick_to(33, 33.0, 57.0);
    CHECK(o.cancel_seq == 7 && S.s[0].kind == PA_NONE);
    /* the deviation is against the moving position, not the press position: 40 ticks, 2.6 beats on the playing deck */
    start_pending();
    for (int i = 1; i <= 40; i++) {
        tick_to(33u * (unsigned)i, 33.0, 53.0 + 0.033 * i * 2.0);
        CHECK(o.cancel_seq == 0 && S.s[0].kind == PA_START);
    }
    /* the playing deck loops */
    start_pending();
    W.d[1].looping = 1;
    tick_to(33, 33.0, 53.066);
    CHECK(o.cancel_seq == 7 && S.s[0].kind == PA_NONE);
    /* a track load on the playing deck */
    start_pending();
    W.d[1].cid = 99;
    tick_to(33, 33.0, 53.066);
    CHECK(o.cancel_seq == 7 && S.s[0].kind == PA_NONE);
    /* its data goes away */
    start_pending();
    W.d[1].data = PD_WAIT;
    tick_to(33, 33.0, 53.066);
    CHECK(o.cancel_seq == 7 && S.s[0].kind == PA_NONE);
    /* the paused deck: moved by something else, started, loaded, looped */
    start_pending();
    tick_to(33, 36.0, 53.066);
    CHECK(o.cancel_seq == 7 && o.cancel_ds == 1 && S.s[0].kind == PA_NONE);
    start_pending();
    W.d[0].playing = 1;
    tick_to(33, 33.0, 53.066);
    CHECK(o.cancel_seq == 7 && S.s[0].kind == PA_NONE);
    start_pending();
    W.d[0].cid = 5;
    tick_to(33, 33.0, 53.066);
    CHECK(o.cancel_seq == 7 && S.s[0].kind == PA_NONE);
    start_pending();
    W.d[0].looping = 1;
    tick_to(33, 33.0, 53.066);
    CHECK(o.cancel_seq == 7 && S.s[0].kind == PA_NONE);
    /* the paused deck's playing flag within the hold after the start's call: not a cancel (D20) */
    start_pending();
    W.d[0].playing = 1;
    W.d[0].has_call = 1;
    W.d[0].last_call_ms = T0;
    tick_to(33, 33.0 + 0.002, 53.066);
    CHECK(o.cancel_seq == 0 && S.s[0].kind == PA_START);
}
static void test_pa_start_count_and_quantize(void)
{
    start_pending();
    CHECK(S.s[0].lab.count == 12);
    tick_to(1000, 33.0, 55.0); /* two beats on: the count follows (QUANTIZE is no part of it) */
    CHECK(o.label && o.lab.count == 10 && o.hold_ms == 0 && o.req == PR_NONE && o.cancel_seq == 0);
    W.quantize = 0; /* a QUANTIZE change re-times nothing */
    tick_to(1033, 33.0, 55.066);
    CHECK(o.req == PR_NONE && o.cancel_seq == 0 && S.s[0].kind == PA_START);
    pa_set_latency(&S, 0.5); /* a longer latency brings the call earlier: a second (2 beats) at 120 BPM */
    tick_to(1066, 33.0, 55.132);
    CHECK(o.label && o.lab.count == 9);
    pa_set_latency(&S, 5.0); /* not a latency: ignored */
    tick_to(1099, 33.0, 55.198);
    CHECK(!o.label);
}
static void test_pa_start_latency_in_plan(void)
{
    world_start(33.0, 64.95); /* 25 ms to 65: not enough for the default latency (6 ms) and the margin (20 ms) */
    press(PB_S_FWD);
    CHECK(is_start_out() && S.s[0].at == 97.0);
    setup();
    pa_set_latency(&S, 0.001);
    world_start(33.0, 64.95);
    press(PB_S_FWD); /* 1 ms + 20 ms < 25 ms */
    CHECK(is_start_out() && S.s[0].at == 65.0);
}
static void test_pa_start_verdicts(void)
{
    /* the numbers of jumps and starts of one deck are separate: pa_fired and pa_verdict leave a start alone */
    start_pending();
    pa_fired(&S, 0, 7, T0, &o);
    CHECK(!o.label && !S.s[0].fired);
    pa_verdict(&S, 0, 7, DJ_EV_MISS, 1, &o);
    CHECK(!o.label && S.s[0].kind == PA_START);
    pa_start_fired(&S, 0, 8, T0, &o); /* another number */
    CHECK(!o.label && !S.s[0].fired);
    pa_start_fired(&S, 0, 7, T0 + 5, &o);
    CHECK(o.label && o.lab.state == LB_DONE && o.lab.count == -1 && o.hold_ms == LABEL_HOLD_MS && S.s[0].fired == 1);
    CHECK(S.s[0].lab.icon == LI_PLAY && strcmp(o.lab.words, "Start with deck 2") == 0);
    /* D22: a press during the check starts nothing */
    press(PB_S_FWD);
    CHECK(out_zero() && S.s[0].kind == PA_START);
    press(PB_S_BACK);
    CHECK(out_zero());
    /* a fired start is not touched by the tick */
    tick_to(500, 36.0, 80.0);
    CHECK(out_zero() && S.s[0].kind == PA_START);
    pa_start_verdict(&S, 0, 7, DS_EV_PASS, 1, &o);
    CHECK(!o.label && o.req == PR_NONE && S.s[0].kind == PA_NONE);
    /* every verdict frees the slot; the label per the rulings */
    struct { int ev, fired; const char *words; int state; } c[] = {
        { DS_EV_PASS, 1, NULL, 0 },
        { DS_EV_MISS, 1, LBT_STARTMISSED, LB_REFUSED },
        { DS_EV_WRONG, 1, LBT_NA, LB_REFUSED },
        { DS_EV_LATE, 0, LBT_CANCELLED, LB_CANCELLED },
        { DS_EV_DROP, 0, LBT_CANCELLED, LB_CANCELLED },
        { DS_EV_DROP, 1, NULL, 0 },
        { DS_EV_NONE, 1, NULL, 0 },
    };
    for (unsigned i = 0; i < sizeof c / sizeof c[0]; i++) {
        start_pending();
        if (c[i].fired) pa_start_fired(&S, 0, 7, T0, &o);
        pa_start_verdict(&S, 0, 7, c[i].ev, c[i].fired, &o);
        CHECK(S.s[0].kind == PA_NONE);
        if (c[i].words) {
            CHECK(o.label && o.lab.state == c[i].state && strcmp(o.lab.words, c[i].words) == 0 && o.hold_ms == LABEL_HOLD_MS);
        } else {
            CHECK(!o.label);
        }
        CHECK(o.req == PR_NONE && o.cancel_seq == 0);
    }
    /* 1.0.2 (review F11): a slot marked fired (a cancel that found the request claimed) whose request the worker then
       dropped with no call says Cancelled: the call is what counts, not the slot's mark */
    start_pending();
    pa_start_fired(&S, 0, 7, T0, &o);
    pa_start_verdict(&S, 0, 7, DS_EV_DROP, 0, &o);
    CHECK(o.label && o.lab.state == LB_CANCELLED && strcmp(o.lab.words, LBT_CANCELLED) == 0 && S.s[0].kind == PA_NONE);
    /* a verdict for another number is ignored */
    start_pending();
    pa_start_verdict(&S, 0, 9, DS_EV_MISS, 1, &o);
    CHECK(!o.label && S.s[0].kind == PA_START);
    pa_start_verdict(&S, 0, 0, DS_EV_MISS, 1, &o);
    CHECK(!o.label && S.s[0].kind == PA_START);
}
static void test_pa_start_sent_refused_and_cancel(void)
{
    world_start(33.0, 53.0);
    press(PB_S_FWD);
    pa_sent(&S, 0, 0); /* the request was refused: nothing waits */
    CHECK(S.s[0].kind == PA_NONE);
    /* a side switch / the mod off */
    start_pending();
    pa_cancel(&S, 0, &o);
    CHECK(o.cancel_seq == 7 && o.cancel_ds == 1 && o.label && o.lab.state == LB_CANCELLED && S.s[0].kind == PA_NONE);
    start_pending();
    pa_start_fired(&S, 0, 7, T0, &o);
    pa_cancel(&S, 0, &o); /* the call is made: the check goes on with no label */
    CHECK(out_zero() && S.s[0].kind == PA_NONE);
    /* a TRACK SEARCH press on the paused deck replaces the start */
    start_pending();
    press(PB_TS_NEXT);
    CHECK(o.req == PR_NOW && o.cancel_seq == 7 && o.cancel_ds == 1 && S.s[0].kind == PA_NONE);
    /* the data of the paused deck goes away */
    start_pending();
    W.d[0].data = PD_WAIT;
    tick_to(33, 33.0, 53.066);
    CHECK(o.cancel_seq == 7 && o.cancel_ds == 1 && S.s[0].kind == PA_NONE);
    /* another press group replaces a jump's slot: a start there is a start's number */
    start_pending();
    W.d[0].playing = 1; /* the deck was started by someone and the tick has not yet cancelled */
    press(PB_TS_NEXT);
    CHECK(o.cancel_seq == 7 && o.cancel_ds == 1);
}
static void pend_424(void)
{
    world(42.6, 1, 1);
    press(PB_TS_NEXT);
    pa_sent(&S, 0, 5);
}
static void test_pa_cancel_rules(void)
{
    pend_424();
    W.now_ms = T0 + 33;
    W.d[0].p = 42.66;
    pa_tick(&S, 0, &W, &o);
    CHECK(o.cancel_seq == 0 && o.req == PR_NONE && S.s[0].kind == PA_TS);
    /* a jump of more than a beat */
    pend_424();
    W.now_ms = T0 + 33;
    W.d[0].p = 20.0;
    pa_tick(&S, 0, &W, &o);
    CHECK(o.cancel_seq == 5 && o.label && o.lab.state == LB_CANCELLED && strcmp(o.lab.words, "Cancelled") == 0 && S.s[0].kind == PA_NONE);
    /* a jump forward, and the deviation is against the moving position, not the press position */
    pend_424();
    W.now_ms = T0 + 33;
    W.d[0].p = 45.0;
    pa_tick(&S, 0, &W, &o);
    CHECK(o.cancel_seq == 5);
    setup();
    pend_424();
    for (int i = 1; i <= 40; i++) { /* 40 ticks of 33 ms: moves 1.3 beats in all, no cancel */
        W.now_ms = T0 + 33u * (unsigned)i;
        W.d[0].p = 42.6 + 0.033 * i * 2.0;
        pa_tick(&S, 0, &W, &o);
        CHECK(o.cancel_seq == 0 && S.s[0].kind == PA_TS);
    }
    pend_424();
    W.d[0].looping = 1;
    pa_tick(&S, 0, &W, &o);
    CHECK(o.cancel_seq == 5 && o.lab.state == LB_CANCELLED);
    pend_424();
    W.d[0].playing = 0;
    pa_tick(&S, 0, &W, &o);
    CHECK(o.cancel_seq == 5 && o.lab.state == LB_CANCELLED);
    pend_424();
    W.d[0].cid = 78;
    pa_tick(&S, 0, &W, &o);
    CHECK(o.cancel_seq == 5 && o.lab.state == LB_CANCELLED);
}
static void test_pa_tick_no_data(void)
{
    /* same cid, but the deck has no usable data now (a re-analysis): cancelled, and nothing is dereferenced */
    pend_424();
    W.d[0].td = NULL;
    W.quantize = 0; /* would take the retime path */
    pa_tick(&S, 0, &W, &o);
    CHECK(o.cancel_seq == 5 && o.req == PR_NONE && o.label && o.lab.state == LB_CANCELLED && S.s[0].kind == PA_NONE);
    pend_424();
    W.d[0].data = PD_WAIT;
    W.quantize = 0;
    pa_tick(&S, 0, &W, &o);
    CHECK(o.cancel_seq == 5 && o.req == PR_NONE && o.lab.state == LB_CANCELLED && S.s[0].kind == PA_NONE);
    pend_424();
    W.d[0].runs = NULL;
    pa_tick(&S, 0, &W, &o);
    CHECK(o.cancel_seq == 5 && o.lab.state == LB_CANCELLED);
    pend_424();
    W.d[0].nruns = 0;
    pa_tick(&S, 0, &W, &o);
    CHECK(o.cancel_seq == 5 && o.lab.state == LB_CANCELLED);
    pend_424();
    W.d[0].bpm = NAN;
    pa_tick(&S, 0, &W, &o);
    CHECK(o.cancel_seq == 5 && o.lab.state == LB_CANCELLED);
}
static void test_pa_press_bad_position(void)
{
    double bad[] = { NAN, 1e12, -5.0, INFINITY, 0.5, 137.0 };
    for (unsigned i = 0; i < sizeof bad / sizeof bad[0]; i++) {
        int presses[] = { PB_TS_NEXT, PB_TS_PREV, PB_S_FWD, PB_S_BACK };
        for (int k = 0; k < 4; k++) {
            world(bad[i], 1, 1);
            press(presses[k]);
            CHECK(refused(LBT_NOTREADY));
            CHECK(S.s[0].kind == PA_NONE);
        }
    }
    world(10.0, 1, 1);
    W.d[0].bpm = NAN;
    press(PB_TS_NEXT);
    CHECK(refused(LBT_NOTREADY));
    world(NAN, 0, 1); /* paused too */
    press(PB_TS_NEXT);
    CHECK(refused(LBT_NOTREADY));
    world(1e12, 1, 1); /* a fired slot still wins (D22): nothing at all */
    S.s[0].kind = PA_TS;
    S.s[0].fired = 1;
    press(PB_TS_NEXT);
    CHECK(out_zero());
}
static void test_pa_playflag_hold(void)
{
    /* D20: the playing flag is not trusted for PLAYFLAG_HOLD_MS after the deck's last call (any request) */
    pend_424();
    W.d[0].has_call = 1;
    W.d[0].last_call_ms = T0 - 1; /* the call was at T0 - 1 */
    W.d[0].playing = 0;
    W.now_ms = T0 - 1 + PLAYFLAG_HOLD_MS - 1; /* +399 ms */
    pa_tick(&S, 0, &W, &o);
    CHECK(o.cancel_seq == 0 && S.s[0].kind == PA_TS);
    W.now_ms = T0 - 1 + PLAYFLAG_HOLD_MS; /* +400 ms */
    pa_tick(&S, 0, &W, &o);
    CHECK(o.cancel_seq == 5 && o.lab.state == LB_CANCELLED && S.s[0].kind == PA_NONE);
    /* without a recorded call the change cancels at once */
    pend_424();
    W.d[0].has_call = 0;
    W.d[0].playing = 0;
    pa_tick(&S, 0, &W, &o);
    CHECK(o.cancel_seq == 5);
    /* a call long ago holds nothing */
    pend_424();
    W.d[0].has_call = 1;
    W.d[0].last_call_ms = T0 - 5000;
    W.d[0].playing = 0;
    pa_tick(&S, 0, &W, &o);
    CHECK(o.cancel_seq == 5);
}
static void test_pa_q_change_retimes(void)
{
    pend_424();
    double at_on = o.r.at_s;
    W.quantize = 0;
    W.now_ms = T0 + 33;
    W.d[0].p = 42.66;
    pa_tick(&S, 0, &W, &o);
    CHECK(o.cancel_seq == 5 && o.req == PR_AT && o.r.timed);
    CHECK(fabs(o.r.at_s - (beat_to_ms(T.ms, T.nbeats, 45.0) / 1000.0 - BAR_OFF_LEAD_MS / 1000.0)) < 1e-9);
    CHECK(fabs(o.r.last_s - (o.r.at_s + BAR_OFF_LATE_MS / 1000.0)) < 1e-9 && o.r.at_s > at_on);
    CHECK(o.r.dir == JUMP_FWD && o.r.beat[0] == jump_beat(20, 1) && S.s[0].at == 45.0 && S.s[0].target == 65.0 && S.s[0].q == 0);
    /* the retimed request is not yet sent: a second tick makes no second one */
    W.now_ms = T0 + 66;
    W.d[0].p = 42.72;
    pa_tick(&S, 0, &W, &o);
    CHECK(o.req == PR_NONE && o.cancel_seq == 0);
    pa_sent(&S, 0, 6);
    /* and back on */
    W.quantize = 1;
    W.now_ms = T0 + 99;
    W.d[0].p = 42.78;
    pa_tick(&S, 0, &W, &o);
    CHECK(o.cancel_seq == 6 && o.req == PR_AT);
    CHECK(fabs(o.r.at_s - (beat_to_ms(T.ms, T.nbeats, 45.0) / 1000.0 - QBAR_LEAD_MS / 1000.0)) < 1e-9);
}
static void test_pa_count_updates(void)
{
    pend_424();
    CHECK(S.s[0].lab.count == 3);
    W.now_ms = T0 + 450;
    W.d[0].p = 43.5;
    pa_tick(&S, 0, &W, &o);
    CHECK(o.label && o.lab.count == 2 && o.hold_ms == 0 && o.lab.state == LB_WAITS && strcmp(o.lab.words, "Drop") == 0);
    W.now_ms = T0 + 470;
    W.d[0].p = 43.54;
    pa_tick(&S, 0, &W, &o);
    CHECK(o.label == 0);
}
static void test_pa_fired_and_verdicts(void)
{
    pend_424();
    pa_fired(&S, 0, 5, T0 + 800, &o);
    CHECK(o.label && o.lab.state == LB_DONE && strcmp(o.lab.words, "Drop") == 0 && o.lab.icon == LI_TS_NEXT);
    CHECK(o.lab.count == -1 && o.hold_ms == LABEL_HOLD_MS && o.lab.chip == R[2].rgb && S.s[0].fired && S.s[0].fired_ms == T0 + 800);
    pa_verdict(&S, 0, 5, DJ_EV_MISS, 1, &o);
    CHECK(refused(LBT_MISSED) && S.s[0].kind == PA_NONE);
    pend_424();
    pa_fired(&S, 0, 5, T0 + 800, &o);
    pa_verdict(&S, 0, 5, DJ_EV_FAIL, 1, &o);
    CHECK(refused(LBT_OFF) && S.s[0].kind == PA_NONE);
    pend_424();
    pa_verdict(&S, 0, 5, DJ_EV_LATE, 0, &o);
    CHECK(o.label && o.lab.state == LB_CANCELLED && strcmp(o.lab.words, "Cancelled") == 0 && o.hold_ms == LABEL_HOLD_MS && S.s[0].kind == PA_NONE);
    pend_424();
    pa_fired(&S, 0, 5, T0 + 800, &o);
    pa_verdict(&S, 0, 5, DJ_EV_PASS, 1, &o);
    CHECK(o.label == 0 && o.cancel_seq == 0 && S.s[0].kind == PA_NONE);
    pend_424();
    pa_verdict(&S, 0, 5, DJ_EV_DROP, 0, &o); /* dropped before the call */
    CHECK(o.label && o.lab.state == LB_CANCELLED && S.s[0].kind == PA_NONE);
    pend_424();
    pa_fired(&S, 0, 5, T0 + 800, &o);
    pa_verdict(&S, 0, 5, DJ_EV_DROP, 1, &o); /* after the call: nothing to say */
    CHECK(o.label == 0 && S.s[0].kind == PA_NONE);
    /* 1.0.2 (review F11): marked fired (a cancel found the request claimed) but dropped with no call: Cancelled */
    pend_424();
    pa_fired(&S, 0, 5, T0 + 800, &o);
    pa_verdict(&S, 0, 5, DJ_EV_DROP, 0, &o);
    CHECK(o.label && o.lab.state == LB_CANCELLED && strcmp(o.lab.words, LBT_CANCELLED) == 0 && S.s[0].kind == PA_NONE);
    /* a verdict for another request does not touch the slot */
    pend_424();
    pa_verdict(&S, 0, 99, DJ_EV_MISS, 1, &o);
    CHECK(o.label == 0 && S.s[0].kind == PA_TS);
    pa_fired(&S, 0, 99, T0, &o);
    CHECK(o.label == 0 && S.s[0].fired == 0);
}
static void test_pa_sent_refused(void)
{
    world(10.0, 1, 1);
    press(PB_TS_NEXT);
    pa_sent(&S, 0, 0); /* the request was refused */
    CHECK(S.s[0].kind == PA_NONE);
    press(PB_TS_NEXT); /* a fresh press starts over, not a step */
    CHECK(o.req == PR_AT && o.cancel_seq == 0 && o.r.beat[0] == jump_beat(20, 1));
}
static void test_pa_press_during_check(void)
{
    pend_424();
    pa_fired(&S, 0, 5, T0 + 800, &o);
    W.now_ms = T0 + 900;
    W.d[0].p = 44.0;
    press(PB_TS_NEXT);
    CHECK(out_zero() && S.s[0].fired && S.s[0].seq == 5);
    press(PB_S_BACK);
    CHECK(out_zero());
    press(PB_TS_PREV);
    CHECK(out_zero());
    W.d[0].jump_state = DJ_OFF_FAILED; /* even a refusal is not shown: the label keeps showing the jump */
    press(PB_TS_NEXT);
    CHECK(out_zero());
}
static void test_pa_side_cancel(void)
{
    pend_424();
    pa_cancel(&S, 0, &o);
    CHECK(o.cancel_seq == 5 && o.label && o.lab.state == LB_CANCELLED && strcmp(o.lab.words, "Cancelled") == 0);
    CHECK(S.s[0].kind == PA_NONE);
    pa_cancel(&S, 0, &o);
    CHECK(out_zero());
    /* decks are independent */
    world(42.6, 1, 1);
    W.d[2] = W.d[0];
    pa_press(&S, 2, PB_TS_NEXT, &W, &o);
    pa_sent(&S, 2, 9);
    pa_cancel(&S, 0, &o);
    CHECK(out_zero() && S.s[2].kind == PA_TS);
    pa_cancel(&S, 2, &o);
    CHECK(o.cancel_seq == 9);
}

typedef void (*test_fn)(void);
/* a request that has no slot (a paused jump): a miss and a failure have their label, nothing else says anything */
static void test_pa_immediate_verdict(void)
{
    pa_immediate_verdict(DJ_EV_MISS, &o);
    CHECK(o.label == 1 && o.lab.state == LB_REFUSED && strcmp(o.lab.words, LBT_MISSED) == 0 && o.hold_ms == LABEL_HOLD_MS);
    pa_immediate_verdict(DJ_EV_FAIL, &o);
    CHECK(o.label == 1 && o.lab.state == LB_REFUSED && strcmp(o.lab.words, LBT_OFF) == 0 && o.hold_ms == LABEL_HOLD_MS);
    int quiet[] = { DJ_EV_NONE, DJ_EV_PASS, DJ_EV_DROP, DJ_EV_LATE };
    for (int i = 0; i < 4; i++) {
        pa_immediate_verdict(quiet[i], &o);
        CHECK(o.label == 0 && o.req == PR_NONE && o.cancel_seq == 0);
    }
}

/* ---- PA_CUE (armed hot cue) ---- */
#define B13 6040.0 /* the ms of beat 13 */
static void arm(int pad, int known, double ms) { pa_arm(&S, 0, pad, known, ms, 0x10ff00, &W, &o); }
static void tick0(void) { pa_tick(&S, 0, &W, &o); }
static int cancelled_text(void) { return o.label && o.lab.state == LB_CANCELLED; }
static void two_others_no_master(void)
{
    W.d[2] = W.d[1];
    W.d[2].cid = 79;
    W.d[2].p = 30.0;
}
static void step_both(unsigned ms)
{
    W.now_ms += ms;
    W.d[0].p += W.d[0].playing ? ms / 1000.0 * W.d[0].bpm / 60.0 : 0.0;
    W.d[1].p += W.d[1].playing ? ms / 1000.0 * W.d[1].bpm / 60.0 : 0.0;
}
/* the paused deck 0 parked on beat 13, deck 1 playing at 53, the start queued as request seq */
static void parked_and_queued(uint32_t seq)
{
    world_start(13.0, 53.0);
    arm(2, 1, B13);
    tick0();
    pa_sent(&S, 0, seq);
}

static void test_pa_arm_refusals(void)
{
    world(20.0, 1, 1); W.d[0].data = PD_EMPTY; arm(2, 1, B13); CHECK(refused(LBT_NOTRACK));
    world(20.0, 1, 1); W.d[0].data = PD_WAIT; arm(2, 1, B13); CHECK(refused(LBT_NOTREADY));
    world(20.0, 1, 1); arm(2, 0, NAN); CHECK(refused(LBT_CUEUNKNOWN));
    world(20.0, 1, 1); W.d[0].data = PD_NOANALYSIS; arm(2, 1, B13); CHECK(refused(LBT_NOANALYSIS));
    world(20.0, 1, 1); W.d[0].jump_state = DJ_OFF_FAILED; arm(2, 1, B13); CHECK(refused(LBT_OFF));
    world(20.0, 1, 1); W.d[0].looping = 1; arm(2, 1, B13); CHECK(refused(LBT_LOOP));
    world_start(33.0, 53.0); W.d[0].start_state = DS_OFF_FAILED; arm(2, 1, B13); CHECK(refused(LBT_NA));
    world_start(33.0, 53.0); W.d[0].hot_state = HC_OFF_NOT_CAPTURED; arm(2, 1, B13); CHECK(refused(LBT_NOTREADY));
    world(20.0, 1, 1); W.d[0].hot_state = HC_OFF_NOT_CAPTURED; arm(2, 1, B13); CHECK(refused(LBT_NOTREADY));
    world_start(33.0, 53.0); W.d[0].jump_state = DJ_OFF_NOT_CAPTURED; arm(2, 1, B13); CHECK(refused(LBT_NOTREADY)); /* the park */
    world_start(33.0, 53.0); W.d[1].playing = 0; arm(2, 1, B13); CHECK(refused(LBT_NOPLAYING));
    world_start(33.0, 53.0); two_others_no_master(); arm(2, 1, B13); CHECK(refused(LBT_NOMASTER));
    world_start(33.0, 53.0); W.d[1].looping = 1; W.d[1].loop_len = 0.0; arm(2, 1, B13); CHECK(refused(LBT_LOOP));
    world(100.0, 1, 1); arm(2, 1, B13); CHECK(refused(LBT_LAST));         /* its own ref, in the last phrase */
}
static void test_pa_arm_paused_parks_then_starts(void)
{
    world_start(33.0, 53.0); arm(2, 1, B13);
    CHECK(o.req == PR_PARK && o.r.dir == JUMP_REV && o.r.delta_beats == -20.0 && o.r.paused == 1);
    CHECK(o.label && o.lab.state == LB_WAITS && o.lab.icon == LI_PLAY && strcmp(o.lab.words, "Cue C with deck 2") == 0);
    CHECK(o.lab.count == 12 && o.lab.chip == 0x10ff00 && o.hold_ms == 0);
    pa_park_sent(&S, 0, 9); W.d[0].p = 13.0; W.now_ms += 33; tick0();
    /* final review D: on its target but no verdict yet: the worker may not have seen the jump, and deckstart drops a start
     * queued before it has (a jump of more than a beat) */
    CHECK(o.req == PR_NONE && S.s[0].park == CUE_PARKING);
    pa_park_verdict(&S, 0, 9, DJ_EV_PASS, 1, &o); W.now_ms += 33; tick0();
    CHECK(o.req == PR_START && o.ds.ref == 1 && fabs(o.ds.ref_at_s - 32.04) < 1e-9 && fabs(o.ds.tgt_at_s - 6.04) < 1e-9);
    CHECK(o.ds.hot == 3 && fabs(o.ds.from_s - 6.04) < 1e-9); /* design 3.11: the pad call of pad C, from the cue */
}
/* design 3.11: a paused cue needs the cue facade and the beat-jump one (its park), not the play/pause one; the start is
 * timed from the cue itself (here 30 ms after its beat) */
static void test_pa_cue_paused_pad_call(void)
{
    world_start(33.0, 53.0); W.d[0].start_state = DS_OFF_NOT_CAPTURED; arm(2, 1, B13 + 30.0);
    CHECK(o.req == PR_PARK && S.s[0].target == 13.0);
    pa_park_sent(&S, 0, 9); W.d[0].p = 13.0; pa_park_verdict(&S, 0, 9, DJ_EV_PASS, 1, &o); W.now_ms += 33; tick0();
    CHECK(o.req == PR_START && o.ds.hot == 3 && fabs(o.ds.from_s - 6.07) < 1e-9 && fabs(o.ds.tgt_at_s - 6.04) < 1e-9);
}
/* the paused cue's lead is the pad's start latency (pa_set_hot_latency), not PLAY's */
static void test_pa_cue_paused_uses_pad_latency(void)
{
    world_start(13.0, 61.2); pa_set_latency(&S, 0.5); pa_set_hot_latency(&S, 0.08); /* need: 0.1 s */
    W.d[1].looping = 1; W.d[1].loop_start = 61.0; W.d[1].loop_len = 0.25;
    arm(2, 1, B13); CHECK(o.req == PR_NONE);
    W.now_ms += 33; W.d[1].p = 61.016; tick0();
    CHECK(o.req == PR_START && fabs(o.ds.ref_at_s - 30.165) < 1e-9);
}
/* review I1: the paused need includes the cue's own lead (deckstart calls (tgt_at - cue)/rate earlier): a cue 200 ms
 * before its beat does not take a loop end 167 ms away (deckstart would refuse it as late and the arming would be
 * cancelled) but the wrap after it, and deckstart then takes that start */
static uintptr_t i1_cf[4][2];
static void i1_hc(void *self, uint32_t kind, uint32_t beh, uint32_t slip) { (void)self; (void)kind; (void)beh; (void)slip; }
static uintptr_t i1_word(uintptr_t addr)
{
    if (addr == (uintptr_t)FW_CUECTL_VT + 8u * FW_CUE_JUMP_SLOT) return FW_CUE_JUMP;
    return *(const uintptr_t *)addr;
}
static void test_pa_cue_paused_need_has_cue_lead(void)
{
    world_start(13.0, 61.6);
    W.d[1].looping = 1; W.d[1].loop_start = 61.0; W.d[1].loop_len = 1.0;
    arm(2, 1, B13 - 200.0);
    W.now_ms += 33; W.d[1].p = 61.666; tick0();
    CHECK(o.req != PR_START && !cancelled_text()); /* 167 ms < 200 + latency + margin: the next wrap */
    W.now_ms += 200; W.d[1].p = 61.066; tick0();     /* wrapped */
    W.now_ms += 33; W.d[1].p = 61.132; tick0();
    CHECK(o.req == PR_START && o.ds.hot == 3 && !cancelled_text());
    ds_init(NULL); dj_init(NULL); hc_init(i1_hc, i1_word);
    for (int i = 0; i < 4; i++) { i1_cf[i][0] = FW_CUECTL_VT; hc_captured(i, i1_cf[i]); }
    ds_req r = o.ds;
    CHECK(ds_request(0, &r) > 0);
    double pos[PJ_DECKS] = { 6.04, beat_to_ms(T.ms, T.nbeats, 61.132) / 1000.0, 0, 0 }, bpm[PJ_DECKS] = { 120, 120, 0, 0 };
    int pl[PJ_DECKS] = { 0, 1, 0, 0 }, ev[PJ_DECKS];
    uint32_t cid[PJ_DECKS] = { 1, 2, 3, 4 };
    ds_work(pos, bpm, pl, cid, 1000, ev);
    CHECK(ev[0] != DS_EV_LATE);
    pos[1] += 0.001;
    ds_work(pos, bpm, pl, cid, 1001, ev);
    CHECK(ev[0] != DS_EV_LATE && ev[0] != DS_EV_DROP);
}
/* Gemini F4: the ref leaves its loop before the loop end, and a phrase change lies between: the start goes there (beat 65),
 * not to the first change after the old loop end (97) */
static void test_pa_cue_loop_exit_takes_change_inside(void)
{
    world_start(13.0, 57.0);
    W.d[1].looping = 1; W.d[1].loop_start = 56.0; W.d[1].loop_len = 16.0;
    arm(2, 1, B13); tick0();
    CHECK(o.req == PR_START && fabs(o.ds.ref_at_s - 35.54) < 1e-9); /* the loop end, beat 72 */
    pa_sent(&S, 0, 5);
    W.d[1].looping = 0; W.d[1].p = 57.066; W.now_ms += 33; tick0();
    CHECK(o.cancel_seq == 5 && o.req == PR_START && fabs(o.ds.ref_at_s - 32.04) < 1e-9 && !cancelled_text()); /* beat 65 */
}
static void test_pa_arm_paused_last_beat_takes_next_change(void)
{
    world_start(13.0, 64.2); arm(2, 1, B13); CHECK(o.req == PR_NONE && o.lab.count == 33);  /* parked already; 97 - 64.2 */
}
static void test_pa_cue_paused_cancels(void)
{
    parked_and_queued(5);
    W.d[0].p = 14.0; W.now_ms += 33; tick0();
    CHECK(o.cancel_seq == 5 && o.cancel_ds == 1 && is_label(&o.lab, LB_CANCELLED, LBT_CANCELLED));
    parked_and_queued(5); W.d[1].playing = 0; W.now_ms += 500; tick0(); CHECK(o.cancel_seq == 5);  /* the ref stopped */
    parked_and_queued(5); W.d[1].p += 8.0; W.now_ms += 33; tick0(); CHECK(o.cancel_seq == 5);      /* the ref jumped */
}
static void test_pa_cue_ref_loop_on_late(void)          /* Review Focus 3 */
{
    world_start(13.0, 62.4); arm(2, 1, B13); tick0(); pa_sent(&S, 0, 5);
    W.d[1].p = 62.47; W.d[1].looping = 1; W.d[1].loop_start = 62.0; W.d[1].loop_len = 1.0; W.now_ms += 33; tick0();
    CHECK(o.cancel_seq == 5 && o.cancel_ds == 1 && o.req == PR_START && fabs(o.ds.ref_at_s - 31.04) < 1e-9 && !cancelled_text());
}
static void test_pa_cue_loop_waits_for_last_pass(void)  /* Review Focus 3 */
{
    world_start(13.0, 61.98); W.d[1].looping = 1; W.d[1].loop_start = 60.0; W.d[1].loop_len = 2.0;
    arm(2, 1, B13); CHECK(o.req == PR_NONE && o.lab.count == 3);
    W.now_ms += 33; W.d[1].p = 61.99 + 0.0; tick0(); CHECK(o.req == PR_NONE);       /* still turns 1 */
    W.now_ms += 40; W.d[1].p = 60.06; tick0();                                     /* wrapped: not a jump */
    /* final review G: not in the tick that first sees the wrap: the worker may not have looked yet, and deckstart drops a
     * start queued before it has (the ref jumped 2 beats back) */
    CHECK(o.req == PR_NONE && o.cancel_seq == 0 && !cancelled_text());
    W.now_ms += 33; W.d[1].p = 60.126; tick0();
    CHECK(o.req == PR_START && fabs(o.ds.ref_at_s - 30.54) < 1e-9 && o.cancel_seq == 0);
}
/* ... but a loop too short for that tick's wait is started at the wrap, as before (it would never have the lead again) */
static void test_pa_cue_short_loop_starts_at_wrap(void)
{
    world_start(13.0, 61.2); pa_set_hot_latency(&S, 0.08);                         /* need: 0.1 s */
    W.d[1].looping = 1; W.d[1].loop_start = 61.0; W.d[1].loop_len = 0.25;          /* a wrap every 125 ms */
    arm(2, 1, B13); CHECK(o.req == PR_NONE);
    W.now_ms += 33; W.d[1].p = 61.016; tick0();                                    /* wrapped: 117 ms to the end */
    CHECK(o.req == PR_START && fabs(o.ds.ref_at_s - 30.165) < 1e-9);
}
static void test_pa_cue_playing_own_phrase(void)
{
    world(20.0, 1, 1); arm(2, 1, B13);
    CHECK(o.req == PR_AT && o.r.timed && o.r.delta_beats == -20.0 && strcmp(o.lab.words, "Cue C") == 0 && o.lab.count == 13);
    /* design 3.11: one pad call of pad C, 18 to 2 ms before the deck's beat 33, expecting the cue itself */
    double bar_s = beat_to_ms(T.ms, T.nbeats, 33.0) / 1000.0;
    CHECK(o.r.hot == 3 && o.r.n == 1 && fabs(o.r.bar_s - bar_s) < 1e-9 && fabs(o.r.delta_s - (6.04 - bar_s)) < 1e-9);
    CHECK(fabs(o.r.at_s - (bar_s - HC_QON_EARLY_MS / 1000.0)) < 1e-9 && fabs(o.r.last_s - (bar_s - HC_QON_LATE_MS / 1000.0)) < 1e-9);
    /* a cue off the grid: the call expects the cue, the label and the beat stay */
    world(20.0, 1, 0); arm(4, 1, B13 + 30.0);
    CHECK(o.req == PR_AT && o.r.hot == 5 && fabs(o.r.delta_s - (6.07 - bar_s)) < 1e-9 && fabs(o.r.at_s - bar_s) < 1e-9);
    /* the beat-jump facade is not needed by a playing cue */
    world(20.0, 1, 1); W.d[0].jump_state = DJ_OFF_NOT_CAPTURED; arm(2, 1, B13); CHECK(o.req == PR_AT && o.r.hot == 3);
}
static void test_pa_cue_playing_follows_ref_tempo(void) /* Review Focus 2 */
{
    world_start(20.0, 50.25); W.d[0].playing = 1; arm(2, 1, B13);
    CHECK(o.req == PR_AT && S.s[0].at == 35.0 && strcmp(o.lab.words, "Cue C with deck 2") == 0 && o.lab.count == 15);
    pa_sent(&S, 0, 4);
    W.d[1].bpm = 121.0; step_both(33); tick0(); CHECK(o.req == PR_NONE && o.cancel_seq == 0 && S.s[0].at == 35.0);
    W.d[1].bpm = 126.0; step_both(33); tick0(); CHECK(o.req == PR_AT && o.cancel_seq == 4 && S.s[0].at == 34.0);
}
/* design 3.11: the cue on the deck's own beat at the event still gets its pad call (it starts a stored loop) */
static void test_pa_cue_on_its_beat_still_calls(void)
{
    world(20.0, 1, 1); arm(2, 1, 40.0 + 500.0 * 32);       /* the cue is beat 33 = the event */
    CHECK(o.req == PR_AT && o.r.hot == 3 && fabs(o.r.delta_s) < 1e-9 && S.s[0].noop == 0 && o.lab.state == LB_WAITS);
    pa_sent(&S, 0, 4);
    W.d[0].p = 32.9; W.now_ms += 6000; tick0(); CHECK(S.s[0].kind == PA_CUE && o.cancel_seq == 0); /* it waits for its call */
}
static void test_pa_cue_replace_both_ways(void)
{
    world(42.6, 1, 1); press(PB_TS_NEXT); pa_sent(&S, 0, 3);
    arm(2, 1, B13); CHECK(o.cancel_seq == 3 && o.cancel_ds == 0 && o.req == PR_AT && S.s[0].kind == PA_CUE);
    pa_sent(&S, 0, 6); press(PB_TS_NEXT); CHECK(o.cancel_seq == 6 && S.s[0].kind == PA_TS);
    parked_and_queued(5); press(PB_S_FWD); CHECK(o.cancel_seq == 5 && o.cancel_ds == 1 && o.req == PR_START && S.s[0].kind == PA_START);
    parked_and_queued(5); press(PB_S_BACK); CHECK(o.cancel_seq == 5 && is_label(&o.lab, LB_CANCELLED, LBT_CANCELLED));
}
static void test_pa_cue_same_pad_disarms_other_pad_replaces(void)
{
    world(20.0, 1, 1); arm(2, 1, B13); pa_sent(&S, 0, 4);
    arm(3, 1, B13 + 500.0); CHECK(o.cancel_seq == 4 && strcmp(o.lab.words, "Cue D") == 0);
    pa_sent(&S, 0, 5); arm(3, 1, B13 + 500.0); CHECK(o.cancel_seq == 5 && is_label(&o.lab, LB_CANCELLED, LBT_CANCELLED));
}
static void test_pa_cue_press_after_fire_ignored(void)  /* Review Focus 1 */
{
    world(20.0, 1, 1); arm(2, 1, B13); pa_sent(&S, 0, 4);
    pa_fired(&S, 0, 4, W.now_ms, &o); CHECK(is_label(&o.lab, LB_DONE, "Cue C"));
    arm(2, 1, B13); CHECK(out_zero());
    pa_cancel(&S, 0, &o); CHECK(!o.label && o.cancel_seq == 0);
}
static void test_pa_cue_ref_own_call_keeps_event(void)  /* the cue swap race */
{
    world_start(20.0, 50.25); W.d[0].playing = 1; arm(2, 1, B13); pa_sent(&S, 0, 4);
    W.d[1].p = 13.0; W.d[1].has_call = 1; W.d[1].last_call_ms = W.now_ms + 20; W.now_ms += 33; tick0();
    CHECK(o.cancel_seq == 0 && o.req == PR_NONE && !cancelled_text() && S.s[0].at == 35.0);
}
/* deck 1 (the ref) carried in 33 ms ticks, wrapping in its loop as the deck does */
static void step_loop(unsigned ms)
{
    step_both(ms);
    pa_deck *r = &W.d[1];
    if (r->looping && r->p >= r->loop_start + r->loop_len) r->p -= r->loop_len;
}
/* final review A: the ref's next phrase starts off its downbeat (run 38, downbeat 40). Once the ref is past the run's start
 * the planned event must stay the same: it was withdrawn and planned again for the phrase after (68). */
static void ref_off_downbeat(void)
{
    for (int i = 0; i < T.nbeats; i++) T.bar[i] = (uint8_t)((i + 1) % 4 + 1); /* downbeats 4, 8, ... 40 */
    RO[1].start = 38;
    RO[2].start = 68;
    W.d[1].runs = RO;
    W.d[1].nruns = 3;
}
static void test_pa_cue_ref_off_downbeat_playing(void)
{
    world_start(20.9, 30.9); W.d[0].playing = 1; ref_off_downbeat();
    arm(2, 1, B13); CHECK(o.req == PR_AT && S.s[0].ev_beat == 40.0 && S.s[0].at == 30.0 && o.lab.count == 10);
    pa_sent(&S, 0, 4);
    int moved = 0, n = 0;
    while (W.d[1].p < 39.95 && n++ < 400) { step_loop(33); tick0(); moved |= o.cancel_seq != 0 || o.req != PR_NONE || cancelled_text(); }
    CHECK(!moved && S.s[0].kind == PA_CUE && S.s[0].seq == 4 && S.s[0].ev_beat == 40.0 && S.s[0].at == 30.0 && S.s[0].lab.count == 1);
    RO[1].start = 36;
}
static void test_pa_cue_ref_off_downbeat_paused(void)
{
    world_start(13.0, 30.9); ref_off_downbeat();
    arm(2, 1, B13); CHECK(o.req == PR_NONE && S.s[0].park == CUE_PARKED);
    W.now_ms += 33; tick0(); CHECK(o.req == PR_START && fabs(o.ds.ref_at_s - 19.54) < 1e-9); pa_sent(&S, 0, 5);
    int moved = 0, n = 0;
    while (W.d[1].p < 40.3 && n++ < 400) { step_loop(33); tick0(); moved |= o.cancel_seq != 0 || o.req != PR_NONE || cancelled_text(); }
    CHECK(!moved && S.s[0].kind == PA_CUE && S.s[0].seq == 5 && S.s[0].ev_beat == 40.0);
    RO[1].start = 36;
}
/* ... and the paused deck's first start plan, made once the park's verdict is in: the ref crossed the run's start meanwhile */
static void test_pa_cue_ref_off_downbeat_after_park(void)
{
    world_start(33.0, 37.8); ref_off_downbeat();
    arm(2, 1, B13); CHECK(o.req == PR_PARK && S.s[0].ev_beat == 40.0); pa_park_sent(&S, 0, 9);
    W.d[0].p = 13.0;
    for (int i = 0; i < 5; i++) { step_loop(33); tick0(); CHECK(o.req == PR_NONE && !cancelled_text()); }
    CHECK(W.d[1].p > 38.0);
    pa_park_verdict(&S, 0, 9, DJ_EV_PASS, 1, &o); step_loop(33); tick0();
    CHECK(o.req == PR_START && fabs(o.ds.ref_at_s - 19.54) < 1e-9 && S.s[0].ev_beat == 40.0);
    RO[1].start = 36;
}
/* final review B: a playing deck against a ref in a 2-beat loop whose end is too near at the press: the jump is planned for
 * the wrap after (turns 1). The next tick must keep that wrap: it went back to the coming one, too late for the call. */
static void test_pa_cue_playing_loop_keeps_turn(void)
{
    world_start(20.9, 61.9); W.d[0].playing = 1;
    W.d[1].looping = 1; W.d[1].loop_start = 60.0; W.d[1].loop_len = 2.0;
    arm(2, 1, B13); CHECK(o.req == PR_AT && S.s[0].at == 23.0 && o.lab.count == 3);
    pa_sent(&S, 0, 4);
    step_loop(33); tick0();
    int moved = o.cancel_seq != 0 || o.req != PR_NONE || cancelled_text();
    CHECK(S.s[0].lab.count == 3);                       /* 2.03 beats: still the wrap after the coming one */
    for (int i = 1; i < 28; i++) { step_loop(33); tick0(); moved |= o.cancel_seq != 0 || o.req != PR_NONE || cancelled_text(); }
    CHECK(W.d[1].p < 62.0 && W.d[0].p < 23.0);          /* wrapped once, the deck short of its beat */
    CHECK(!moved && S.s[0].seq == 4 && S.s[0].at == 23.0 && S.s[0].lab.count == 1);
}
/* final review C: a playing deck 0.3 beat behind the ref's phase reaches its own beat (35) 150 ms after the ref's phrase
 * change (65). The ticks after the change must leave its call alone: it was withdrawn and planned for the next phrase. */
static void test_pa_cue_playing_late_deck_keeps_jump(void)
{
    world_start(20.6, 50.9); W.d[0].playing = 1;
    arm(2, 1, B13); CHECK(o.req == PR_AT && S.s[0].at == 35.0 && S.s[0].ev_beat == 65.0);
    pa_sent(&S, 0, 4);
    int moved = 0, n = 0;
    while (W.d[0].p < 34.9 && n++ < 400) { step_loop(33); tick0(); moved |= o.cancel_seq != 0 || o.req != PR_NONE || cancelled_text(); }
    CHECK(W.d[1].p > 65.1);
    CHECK(!moved && S.s[0].kind == PA_CUE && S.s[0].seq == 4 && S.s[0].at == 35.0 && S.s[0].ev_beat == 65.0);
}
/* the ref speeds up a lot after the press (120 -> 140 BPM): its event comes a second before the first plan said. The deck is
 * re-timed as the ref goes, and the event must pass as itself, not read as jumped over (the due time follows every look) */
static void test_pa_cue_ref_tempo_change_keeps_event(void)
{
    world_start(20.25, 50.25); W.d[0].playing = 1;
    arm(2, 1, B13); CHECK(o.req == PR_AT && S.s[0].ev_beat == 65.0); pa_sent(&S, 0, 4);
    uint32_t seq = 4;
    int replanned = 0, n = 0;
    W.d[1].bpm = 140.0;
    while (W.d[1].p < 65.3 && n++ < 400) {
        step_loop(33); tick0();
        replanned |= cancelled_text() || S.s[0].ev_beat != 65.0;
        if (o.req == PR_AT) pa_sent(&S, 0, ++seq);
    }
    CHECK(seq > 4);                                     /* re-timed */
    CHECK(!replanned && S.s[0].kind == PA_CUE && S.s[0].ev_beat == 65.0);
}
/* the ref jumps over the event by a call of its own (within the hold): after the hold the cue is planned for the next
 * phrase, as before the final review */
static void test_pa_cue_ref_jumps_over_event_replans(void)
{
    world_start(20.25, 50.25); W.d[0].playing = 1;
    arm(2, 1, B13); CHECK(o.req == PR_AT && S.s[0].ev_beat == 65.0); pa_sent(&S, 0, 4);
    step_loop(33); tick0();
    W.d[1].p = 66.0; W.d[1].has_call = 1; W.d[1].last_call_ms = W.now_ms + 10; step_loop(33); tick0();
    CHECK(o.req == PR_NONE && o.cancel_seq == 0);       /* within the hold */
    for (int i = 0; i < 13 && o.req == PR_NONE; i++) { step_loop(33); tick0(); }
    CHECK(o.cancel_seq == 4 && o.req == PR_AT && S.s[0].ev_beat == 97.0 && !cancelled_text());
}
static void test_pa_park_verdicts(void)
{
    world_start(33.0, 53.0); arm(2, 1, B13); pa_park_sent(&S, 0, 9);
    pa_park_verdict(&S, 0, 9, DJ_EV_MISS, 1, &o); CHECK(refused(LBT_MISSED) && S.s[0].kind == PA_NONE);
    world_start(33.0, 53.0); arm(2, 1, B13); pa_park_sent(&S, 0, 9);
    pa_park_verdict(&S, 0, 9, DJ_EV_PASS, 1, &o); CHECK(S.s[0].park == CUE_PARKED && !o.label);
    pa_verdict(&S, 0, 9, DJ_EV_PASS, 1, &o); CHECK(S.s[0].kind == PA_CUE);   /* the park's number is not the slot's */
}
static void test_pa_cue_start_done_words(void)
{
    parked_and_queued(5); pa_start_fired(&S, 0, 5, W.now_ms, &o);
    CHECK(is_label(&o.lab, LB_DONE, "Cue C") && o.hold_ms == LABEL_HOLD_MS);
}

int main(int argc, char **argv)
{
    static const struct { const char *name; test_fn fn; } tests[] = {
        { "test_pa_off_downbeat", test_pa_off_downbeat },
        { "test_pa_off_downbeat_search", test_pa_off_downbeat_search },
        { "test_pa_ts_playing_next", test_pa_ts_playing_next },
        { "test_pa_ts_playing_prev_and_first_bar", test_pa_ts_playing_prev_and_first_bar },
        { "test_pa_ts_last_bar", test_pa_ts_last_bar },
        { "test_pa_ts_min_lead", test_pa_ts_min_lead },
        { "test_pa_ts_paused", test_pa_ts_paused },
        { "test_pa_ts_paused_snaps", test_pa_ts_paused_snaps },
        { "test_pa_first_beat", test_pa_first_beat },
        { "test_pa_lead_in", test_pa_lead_in },
        { "test_pa_ts_steps", test_pa_ts_steps },
        { "test_pa_ts_step_past_last", test_pa_ts_step_past_last },
        { "test_pa_refusals", test_pa_refusals },
        { "test_pa_repeat_skip", test_pa_repeat_skip },
        { "test_pa_search_second_press_cancels", test_pa_search_second_press_cancels },
        { "test_pa_groups_replace", test_pa_groups_replace },
        { "test_pa_paused_search", test_pa_paused_search },
        { "test_pa_standing_takes_paused_branch", test_pa_standing_takes_paused_branch },
        { "test_pa_start_on_standing_deck", test_pa_start_on_standing_deck },
        { "test_pa_start", test_pa_start },
        { "test_pa_start_refusals", test_pa_start_refusals },
        { "test_pa_start_cancel_rules", test_pa_start_cancel_rules },
        { "test_pa_start_count_and_quantize", test_pa_start_count_and_quantize },
        { "test_pa_start_latency_in_plan", test_pa_start_latency_in_plan },
        { "test_pa_start_verdicts", test_pa_start_verdicts },
        { "test_pa_start_sent_refused_and_cancel", test_pa_start_sent_refused_and_cancel },
        { "test_pa_cancel_rules", test_pa_cancel_rules },
        { "test_pa_tick_no_data", test_pa_tick_no_data },
        { "test_pa_press_bad_position", test_pa_press_bad_position },
        { "test_pa_playflag_hold", test_pa_playflag_hold },
        { "test_pa_q_change_retimes", test_pa_q_change_retimes },
        { "test_pa_count_updates", test_pa_count_updates },
        { "test_pa_fired_and_verdicts", test_pa_fired_and_verdicts },
        { "test_pa_sent_refused", test_pa_sent_refused },
        { "test_pa_press_during_check", test_pa_press_during_check },
        { "test_pa_side_cancel", test_pa_side_cancel },
        { "test_pa_immediate_verdict", test_pa_immediate_verdict },
        { "test_pa_arm_refusals", test_pa_arm_refusals },
        { "test_pa_arm_paused_parks_then_starts", test_pa_arm_paused_parks_then_starts },
        { "test_pa_cue_paused_pad_call", test_pa_cue_paused_pad_call },
        { "test_pa_cue_paused_uses_pad_latency", test_pa_cue_paused_uses_pad_latency },
        { "test_pa_cue_paused_need_has_cue_lead", test_pa_cue_paused_need_has_cue_lead },
        { "test_pa_cue_loop_exit_takes_change_inside", test_pa_cue_loop_exit_takes_change_inside },
        { "test_pa_arm_paused_last_beat_takes_next_change", test_pa_arm_paused_last_beat_takes_next_change },
        { "test_pa_cue_paused_cancels", test_pa_cue_paused_cancels },
        { "test_pa_cue_ref_loop_on_late", test_pa_cue_ref_loop_on_late },
        { "test_pa_cue_loop_waits_for_last_pass", test_pa_cue_loop_waits_for_last_pass },
        { "test_pa_cue_short_loop_starts_at_wrap", test_pa_cue_short_loop_starts_at_wrap },
        { "test_pa_cue_playing_own_phrase", test_pa_cue_playing_own_phrase },
        { "test_pa_cue_playing_follows_ref_tempo", test_pa_cue_playing_follows_ref_tempo },
        { "test_pa_cue_on_its_beat_still_calls", test_pa_cue_on_its_beat_still_calls },
        { "test_pa_cue_replace_both_ways", test_pa_cue_replace_both_ways },
        { "test_pa_cue_same_pad_disarms_other_pad_replaces", test_pa_cue_same_pad_disarms_other_pad_replaces },
        { "test_pa_cue_press_after_fire_ignored", test_pa_cue_press_after_fire_ignored },
        { "test_pa_cue_ref_own_call_keeps_event", test_pa_cue_ref_own_call_keeps_event },
        { "test_pa_cue_ref_off_downbeat_playing", test_pa_cue_ref_off_downbeat_playing },
        { "test_pa_cue_ref_off_downbeat_paused", test_pa_cue_ref_off_downbeat_paused },
        { "test_pa_cue_ref_off_downbeat_after_park", test_pa_cue_ref_off_downbeat_after_park },
        { "test_pa_cue_playing_loop_keeps_turn", test_pa_cue_playing_loop_keeps_turn },
        { "test_pa_cue_playing_late_deck_keeps_jump", test_pa_cue_playing_late_deck_keeps_jump },
        { "test_pa_cue_ref_tempo_change_keeps_event", test_pa_cue_ref_tempo_change_keeps_event },
        { "test_pa_cue_ref_jumps_over_event_replans", test_pa_cue_ref_jumps_over_event_replans },
        { "test_pa_park_verdicts", test_pa_park_verdicts },
        { "test_pa_cue_start_done_words", test_pa_cue_start_done_words },
    };
    const int n = (int)(sizeof tests / sizeof tests[0]);
    int bad = 0;
    for (int i = 0; i < n; i++) {
        if (argc > 1 && strcmp(argv[1], tests[i].name) != 0) continue;
        int before = fails;
        setup();
        tests[i].fn();
        if (fails != before) {
            fprintf(stderr, "FAIL: %s\n", tests[i].name);
            bad++;
        }
    }
    printf("test_pending: %d tests, %d checks, %d failed\n", n, checks, bad);
    return bad ? 1 : 0;
}
