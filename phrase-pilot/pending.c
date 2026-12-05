/* SPDX-License-Identifier: GPL-3.0-only
 *
 * pending: see pending.h. Pure functions of (state, press, world); no globals, no core calls.
 */
#include "pending.h"

#include <math.h>
#include <stdio.h>
#include <string.h>

#include "cueplan.h"
#include "hotcue.h"
#include "deckjump.h"
#include "startplan.h"
#include "tunables.h"

static void set_label(pj_label *l, int state, int icon, uint32_t chip, const char *words, const char *suffix, int count)
{
    memset(l, 0, sizeof *l);
    l->state = state;
    l->icon = icon;
    l->chip = chip;
    snprintf(l->words, sizeof l->words, "%s", words);
    snprintf(l->suffix, sizeof l->suffix, "%s", suffix);
    l->count = count;
}

static void say(pa_out *out, int state, const char *words, int hold_ms)
{
    set_label(&out->lab, state, LI_NONE, PHRASE_BAD_RGB, words, "", -1);
    out->label = 1;
    out->hold_ms = hold_ms;
}
static void refuse(pa_out *out, const char *words) { say(out, LB_REFUSED, words, LABEL_HOLD_MS); }

void pa_init(pa_state *s)
{
    memset(s, 0, sizeof *s);
    s->latency_s = START_LATENCY_MS / 1000.0;
    s->hot_latency_s = HC_START_LATENCY_MS / 1000.0;
}

void pa_set_latency(pa_state *s, double latency_s)
{
    if (isfinite(latency_s) && latency_s >= 0.0 && latency_s < 1.0) s->latency_s = latency_s;
}

void pa_set_hot_latency(pa_state *s, double latency_s)
{
    if (isfinite(latency_s) && latency_s >= 0.0 && latency_s < 1.0) s->hot_latency_s = latency_s;
}

static int is_search(int kind) { return kind == PA_REPEAT || kind == PA_SKIP || kind == PA_START; }
/* the slot's request is a deckstart one (cancelled with ds_cancel, answered by pa_start_*) */
static int slot_is_start(const pa_slot *sl) { return sl->kind == PA_START || (sl->kind == PA_CUE && sl->cue_paused); }

/* The slot's pending action is over: ask for its request to be withdrawn, show Cancelled. */
static void cancel_slot(pa_slot *sl, pa_out *out)
{
    out->cancel_seq = sl->seq;
    out->cancel_ds = slot_is_start(sl);
    say(out, LB_CANCELLED, LBT_CANCELLED, LABEL_HOLD_MS);
    memset(sl, 0, sizeof *sl);
}

/* Starts the slot's timed request from its at/target and the world's QUANTIZE. 0 = not possible. */
static int build_at(pa_slot *sl, const pa_deck *d, const pa_world *w, pa_out *out)
{
    if (!jump_at_bar(d->td->ms, d->td->nbeats, sl->at, sl->target, w->quantize, &out->r)) return 0;
    out->req = PR_AT;
    sl->q = w->quantize;
    sl->seq = 0;
    return 1;
}

static int run_of(const pa_deck *d)
{ /* the last run with start <= p, -1 before the first */
    int r = -1;
    for (int i = 0; i < d->nruns; i++)
        if (d->runs[i].start <= d->p) r = i;
    return r;
}

static double run_end(const pa_deck *d, int idx)
{ /* the first beat after run idx; the last run ends at end_beat, which is exclusive */
    return idx + 1 < d->nruns ? d->runs[idx + 1].start : d->td->end_beat;
}

/* The landing of a playing jump from the whole beat `at` into run idx: the first beat t >= the run's start with
 * (t - at) % 4 == 0, so the jump moves whole bars. 0 = it is not inside the run or not inside the grid. */
static int land(const pa_deck *d, int idx, double at, double *t)
{
    double t0 = d->runs[idx].start;
    double m = fmod(at - t0, 4.0);
    if (m < 0) m += 4.0;
    double t1 = t0 + m;
    if (t1 >= run_end(d, idx) || t1 > d->td->nbeats || t1 < 1.0) return 0;
    *t = t1;
    return 1;
}

static void start_slot(pa_slot *sl, int kind, const pa_deck *d, const pa_world *w, double at, double target)
{
    memset(sl, 0, sizeof *sl);
    sl->kind = kind;
    sl->at = at;
    sl->target = target;
    sl->q = w->quantize;
    sl->p_last = d->p;
    sl->t_last = w->now_ms;
    sl->cid = d->cid;
    sl->playing = d->playing;
}

static void ts_label(pa_slot *sl, const pa_deck *d, int idx)
{
    char suffix[16] = "";
    int k = sl->dir0 == PB_TS_NEXT ? 1 + sl->step : 1 - sl->step;
    if (k >= 2) snprintf(suffix, sizeof suffix, "%d phrases", k);
    const phrase_run *r = &d->runs[idx];
    set_label(&sl->lab, LB_WAITS, sl->dir0 == PB_TS_NEXT ? LI_TS_NEXT : LI_TS_PREV, r->rgb, phrase_name(r->fam), suffix,
              count_beats(sl->at - d->p));
}

static int bar_ahead(const pa_deck *d, double *b)
{ /* D23: the first bar start at least BAR_MIN_LEAD_MS after the press position */
    const track_data *t = d->td;
    double p0 = beat_to_ms(t->ms, t->nbeats, d->p);
    int i = (int)floor(d->p) + 1;
    if (i < 1) i = 1;
    for (; i <= t->nbeats; i++)
        if (t->bar[i - 1] == 1 && beat_to_ms(t->ms, t->nbeats, i) - p0 >= BAR_MIN_LEAD_MS) {
            *b = i;
            return 1;
        }
    return 0;
}

/* TRACK SEARCH on a playing deck, nothing pending (or the pending action is being replaced). */
static void ts_playing_new(pa_slot *sl, int deck_press, const pa_deck *d, const pa_world *w, pa_out *out)
{
    double b;
    if (!bar_ahead(d, &b)) { refuse(out, LBT_NOANALYSIS); return; }
    int ri = run_of(d), idx;
    if (deck_press == PB_TS_NEXT) {
        idx = -1;
        for (int i = 0; i < d->nruns; i++)
            if (d->runs[i].start > b) { idx = i; break; }
        if (idx < 0) { refuse(out, LBT_LAST); return; }
    } else {
        idx = ri;
        if (ri >= 0 && d->p < d->runs[ri].start + 4) idx = ri - 1;
        if (idx < 0) { refuse(out, LBT_FIRST); return; }
    }
    double target;
    if (!land(d, idx, b, &target)) { refuse(out, LBT_NOANALYSIS); return; }
    pa_slot n;
    start_slot(&n, PA_TS, d, w, b, target);
    n.dir0 = deck_press;
    n.ix0 = idx;
    if (!build_at(&n, d, w, out)) { refuse(out, LBT_NOANALYSIS); return; }
    ts_label(&n, d, idx);
    out->lab = n.lab;
    out->label = 1;
    out->hold_ms = 0;
    *sl = n;
}

static void ts_step(pa_slot *sl, int deck_press, const pa_deck *d, const pa_world *w, pa_out *out)
{
    int fwd = deck_press == PB_TS_NEXT;
    int step = sl->step + (fwd ? 1 : -1);
    /* the line: ... X-1, X | no jump | X+1, X+2 ...; stepping back to "no jump" cancels */
    if ((sl->dir0 == PB_TS_NEXT && step < 0) || (sl->dir0 == PB_TS_PREV && step > 0)) {
        cancel_slot(sl, out);
        return;
    }
    int idx = sl->ix0 + step;
    if (idx < 0) { refuse(out, LBT_FIRST); return; }
    if (idx >= d->nruns) { refuse(out, LBT_LAST); return; }
    pa_slot n = *sl;
    n.step = step;
    if (!land(d, idx, n.at, &n.target)) { refuse(out, LBT_NOANALYSIS); return; }
    pa_out tmp;
    memset(&tmp, 0, sizeof tmp);
    if (!build_at(&n, d, w, &tmp)) { refuse(out, LBT_NOANALYSIS); return; }
    out->r = tmp.r;
    out->req = PR_AT;
    out->cancel_seq = sl->seq;
    n.p_last = d->p;
    n.t_last = w->now_ms;
    ts_label(&n, d, idx);
    out->lab = n.lab;
    out->label = 1;
    out->hold_ms = 0;
    *sl = n;
}

static void ts_paused(int deck_press, const pa_deck *d, pa_out *out)
{
    phrase_view v; /* the phrase of the position the display shows (a stopped deck snaps to its beat); the distance is exact */
    phrase_at(d->runs, d->nruns, d->td->end_beat, beat_snap(d->p), &v);
    int next = deck_press == PB_TS_NEXT;
    int ok = next ? jump_next(&v, d->p, &out->r) : jump_prev(&v, d->p, &out->r);
    if (!ok || out->r.n == 0) {
        memset(&out->r, 0, sizeof out->r);
        refuse(out, next ? LBT_LAST : LBT_FIRST);
        return;
    }
    int idx = v.next;
    if (!next) {
        double shown = beat_snap(d->p);
        idx = (shown - v.cur_start < 1.0) ? v.cur - 1 : v.cur;
    }
    out->req = PR_NOW;
    if (idx >= 0 && idx < d->nruns)
        set_label(&out->lab, LB_DONE, next ? LI_TS_NEXT : LI_TS_PREV, d->runs[idx].rgb, phrase_name(d->runs[idx].fam), "", -1);
    else
        set_label(&out->lab, LB_DONE, next ? LI_TS_NEXT : LI_TS_PREV, PHRASE_BAD_RGB, "", "", -1);
    out->label = 1;
    out->hold_ms = LABEL_HOLD_MS;
}

/* Repeat / Skip of the phrase the deck is in (playing, Phrase mode). */
static void search_new(pa_slot *sl, int deck_press, const pa_deck *d, const pa_world *w, pa_out *out)
{
    int P = run_of(d);
    if (P < 0) { refuse(out, LBT_NOANALYSIS); return; }
    int repeat = deck_press == PB_S_BACK;
    /* a phrase ends where the next one starts, the last one at end_beat (exclusive) */
    double e = run_end(d, P);
    if (d->p >= e - 1) { /* in the phrase's last beat: the next phrase is the one acted on */
        if (++P >= d->nruns) { refuse(out, LBT_LAST); return; }
        e = run_end(d, P);
    }
    if (e > d->td->nbeats) { refuse(out, LBT_LAST); return; }
    int idx, kind;
    double target;
    char words[40];
    if (repeat) {
        kind = PA_REPEAT;
        idx = P;
        if (!land(d, P, e, &target)) { refuse(out, LBT_NOANALYSIS); return; }
        snprintf(words, sizeof words, "Repeat %s", phrase_name(d->runs[P].fam));
    } else {
        kind = PA_SKIP;
        if (P + 2 >= d->nruns) { refuse(out, LBT_LAST); return; } /* D7 */
        idx = P + 1;
        if (!land(d, P + 2, e, &target)) { refuse(out, LBT_NOANALYSIS); return; }
        snprintf(words, sizeof words, "Skip %s", phrase_name(d->runs[P + 1].fam));
    }
    pa_slot n;
    start_slot(&n, kind, d, w, e, target);
    if (!build_at(&n, d, w, out)) { refuse(out, LBT_NOANALYSIS); return; }
    set_label(&n.lab, LB_WAITS, repeat ? LI_S_BACK : LI_S_FWD, d->runs[idx].rgb, words, "", count_beats(e - d->p));
    out->lab = n.lab;
    out->label = 1;
    out->hold_ms = 0;
    *sl = n;
}

/* Start with the phrase: ▶▶ on a paused deck, nothing pending. The playing deck is picked, the start planned from both
 * decks' grids and phrases (startplan.c), the request goes to deckstart. */
static void start_new(pa_slot *sl, int deck, const pa_state *s, const pa_deck *d, const pa_world *w, pa_out *out)
{
    if (d->start_state == DS_OFF_FAILED) { refuse(out, LBT_NA); return; }
    if (d->start_state == DS_OFF_NOT_CAPTURED) { refuse(out, LBT_NOTREADY); return; }
    sp_plan pl;
    switch (sp_plan_make(w, deck, s->latency_s, &pl)) {
    case SP_OK: break;
    case SP_NO_PLAYING: refuse(out, LBT_NOPLAYING); return;
    case SP_NO_MASTER: refuse(out, LBT_NOMASTER); return;
    case SP_REF_LOOP: refuse(out, LBT_LOOP); return;
    case SP_LAST: refuse(out, LBT_LAST); return;
    default: refuse(out, LBT_NOANALYSIS); return;
    }
    ds_req req;
    if (!sp_make_req(w, deck, &pl, &req)) { refuse(out, LBT_NOANALYSIS); return; }
    pa_slot n;
    start_slot(&n, PA_START, d, w, pl.change_beat, pl.tgt_beat);
    if (d->standing) { /* the deck's flag still reads 1 from a stop or a jump: it is a paused deck, and the flag will fall */
        n.playing = 0;
        n.settle = 1;
    }
    n.ref = pl.ref;
    n.ref_cid = w->d[pl.ref].cid;
    n.ref_p_last = w->d[pl.ref].p;
    n.ref_t_last = w->now_ms;
    char words[40];
    snprintf(words, sizeof words, "Start with deck %d", pl.ref + 1);
    set_label(&n.lab, LB_WAITS, LI_PLAY, pl.chip, words, "", pl.count);
    out->req = PR_START;
    out->ds = req;
    out->lab = n.lab;
    out->label = 1;
    out->hold_ms = 0;
    *sl = n;
}

/* 1 when the playing deck of a pending start is no longer where it should be (stopped, jumped, looping, another track,
 * its data gone). Updates the deviation baseline when it is fine. The stop is not trusted within the hold after a call
 * of that deck (D20). */
static int start_ref_bad(pa_slot *sl, const pa_world *w)
{
    const pa_deck *r = &w->d[sl->ref];
    if (r->data != PD_OK || !r->td || !r->runs || r->nruns < 1) return 1;
    double elapsed = (double)(int32_t)(w->now_ms - sl->ref_t_last) / 1000.0;
    double expect = sl->ref_p_last + elapsed * r->bpm / 60.0;
    int hold = r->has_call && (int32_t)(w->now_ms - r->last_call_ms) < PLAYFLAG_HOLD_MS;
    if (!isfinite(r->p) || !isfinite(expect) || fabs(r->p - expect) > PA_DEV_BEATS || r->looping || (!r->playing && !hold) ||
        r->cid != sl->ref_cid)
        return 1;
    sl->ref_p_last = r->p;
    sl->ref_t_last = w->now_ms;
    return 0;
}

void pa_press(pa_state *s, int deck, int press, const pa_world *w, pa_out *out)
{
    memset(out, 0, sizeof *out);
    if (deck < 0 || deck >= PJ_DECKS) return;
    pa_slot *sl = &s->s[deck];
    const pa_deck *d = &w->d[deck];
    if (sl->kind != PA_NONE && sl->fired) return; /* D22: the self-check is running; nothing starts */
    int ts = press == PB_TS_NEXT || press == PB_TS_PREV;
    int playing = d->playing && !d->standing; /* F1: the press-time choice goes by the motion state, not by the 250 ms flag alone */
    int start = !playing && !ts; /* a SEARCH press on a paused deck is the start's, not a jump's: the jump facade does not matter */
    if (d->data == PD_EMPTY) { refuse(out, LBT_NOTRACK); return; }
    if (!start && d->jump_state == DJ_OFF_FAILED) { refuse(out, LBT_OFF); return; }
    if ((!start && d->jump_state == DJ_OFF_NOT_CAPTURED) || d->data == PD_WAIT) { refuse(out, LBT_NOTREADY); return; }
    if (d->data == PD_NOANALYSIS || !d->td || !d->runs || d->nruns < 1) { refuse(out, LBT_NOANALYSIS); return; }
    /* 1.0.1: the stretch before beat 1 is a real position (a deck parked on the first beat can read a hair before it);
       only a position before the track's start (time 0) is not */
    if (!isfinite(d->p) || !isfinite(d->bpm) || d->p < beat_pos(d->td->ms, d->td->nbeats, 0.0) - 1e-9 ||
        d->p > d->td->nbeats) {
        refuse(out, LBT_NOTREADY);
        return;
    }
    if (d->looping) { refuse(out, LBT_LOOP); return; }

    if (!playing) {
        if (ts) {
            uint32_t old = sl->seq;
            int old_ds = slot_is_start(sl);
            ts_paused(press, d, out);
            if (out->req == PR_NOW && sl->kind != PA_NONE) { /* a stale pending action (or a start): replaced */
                out->cancel_seq = old;
                out->cancel_ds = old_ds;
                memset(sl, 0, sizeof *sl);
            }
        } else if (sl->kind == PA_CUE && press == PB_S_FWD) { /* the cue is replaced by a start (refused: the cue stays) */
            pa_slot old = *sl, n;
            memset(&n, 0, sizeof n);
            start_new(&n, deck, s, d, w, out);
            if (n.kind != PA_NONE) {
                out->cancel_seq = old.seq;
                out->cancel_ds = slot_is_start(&old);
                *sl = n;
            }
        } else if (sl->kind != PA_NONE) {
            cancel_slot(sl, out); /* a second SEARCH press, either way */
        } else if (press == PB_S_FWD) {
            start_new(sl, deck, s, d, w, out);
        } /* else: D6, nothing */
        return;
    }

    if (sl->kind == PA_NONE) {
        if (ts) ts_playing_new(sl, press, d, w, out);
        else search_new(sl, press, d, w, out);
        return;
    }
    if (ts && sl->kind == PA_TS) { ts_step(sl, press, d, w, out); return; }
    if (!ts && is_search(sl->kind)) { cancel_slot(sl, out); return; }
    /* a press from the other group replaces the pending action */
    pa_slot old = *sl;
    pa_slot n;
    memset(&n, 0, sizeof n);
    pa_out tmp;
    memset(&tmp, 0, sizeof tmp);
    if (ts) ts_playing_new(&n, press, d, w, &tmp);
    else search_new(&n, press, d, w, &tmp);
    if (n.kind == PA_NONE) { /* the new action was refused: the old one stays */
        *out = tmp;
        return;
    }
    *out = tmp;
    out->cancel_seq = old.seq;
    out->cancel_ds = slot_is_start(&old);
    *sl = n;
}

/* 1 when the deck itself is no longer where its pending action expects it (off its position, looping, flipped between playing and
 * paused, another track). */
static int own_moved(const pa_slot *sl, const pa_deck *d, const pa_world *w)
{
    double elapsed = (double)(int32_t)(w->now_ms - sl->t_last) / 1000.0;
    double expect = sl->p_last + elapsed * d->bpm / 60.0 * (sl->playing ? 1.0 : 0.0);
    int hold = d->has_call && (int32_t)(w->now_ms - d->last_call_ms) < PLAYFLAG_HOLD_MS; /* D20 */
    /* a start made on a standing deck: only the deck truly moving (flag 1 and a playback step) is a flip; the flag falling or
     * staying is not. A false "still" can only hide a start from this rule (the worker drops a start of a moving deck too) */
    int flipped = sl->settle ? d->playing && !d->standing && !hold : d->playing != sl->playing && !hold;
    return !isfinite(d->p) || !isfinite(expect) || fabs(d->p - expect) > PA_DEV_BEATS || d->looping || flipped || d->cid != sl->cid;
}

/* ---- PA_CUE ---- */
static double cue_need_s(const pa_state *s, const pa_slot *sl, const pa_deck *d)
{
    if (sl->cue_paused) { /* the pad start (design §3.11) */
        /* review I1: deckstart times the call from the cue itself, (target - cue) / rate earlier than from the beat */
        double lead = 0.0;
        if (d->td && isfinite(sl->target) && isfinite(sl->cue_s)) {
            double spb = sp_spb_at(d, sl->target);
            double rate = d->bpm * spb / 60.0;
            double tgt_s = beat_to_ms(d->td->ms, d->td->nbeats, sl->target) / 1000.0;
            if (rate > 0.0 && isfinite(rate) && isfinite(tgt_s)) lead = fmax(0.0, (tgt_s - sl->cue_s) / rate);
        }
        return s->hot_latency_s + START_MARGIN_MS / 1000.0 + lead;
    }
    double spb = sp_spb_at(d, d->p);
    return BAR_MIN_LEAD_MS / 1000.0 + 0.5 * (isfinite(spb) && spb > 0.0 ? spb : 0.5);
}

static void cue_words(char *w, size_t n, int pad, int ref, int deck)
{
    if (ref == deck) snprintf(w, n, "Cue %c", 'A' + pad);
    else snprintf(w, n, "Cue %c with deck %d", 'A' + pad, ref + 1);
}

static int cp_refusal(int rc, pa_out *out)
{
    switch (rc) {
    case CP_OK: return 0;
    case CP_REF_LOOP: refuse(out, LBT_LOOP); break;
    case CP_LAST: refuse(out, LBT_LAST); break;
    default: refuse(out, LBT_NOANALYSIS); break;
    }
    return 1;
}

/* A playing deck's timed pad call for the event ev: its own beat at the event, then the call (design §3.11: also when that
 * beat is the cue's own, as it starts a stored loop). force: the event changed, so the old own beat is not a reference for
 * the hysteresis. 0 = not possible. */
static int cue_playing_apply(pa_slot *sl, const pa_deck *d, const pa_world *w, const cp_event *ev, int force, pa_out *out)
{
    double at = cp_own_beat(d, ev->wall_s, force ? 0.0 : sl->at);
    if (!(at >= 1.0)) return 0;
    sl->ev_kind = ev->kind;
    sl->ev_beat = ev->ref_beat;
    if (!force && at == sl->at && w->quantize == sl->q) return 1;
    if (sl->seq) {
        out->cancel_seq = sl->seq;
        out->cancel_ds = 0;
    }
    sl->at = at;
    sl->q = w->quantize;
    if (!jump_hot_at(d->td->ms, d->td->nbeats, at, sl->cue_s, w->quantize, sl->pad + 1, &out->r)) return 0;
    out->req = PR_AT;
    sl->seq = 0;
    return 1;
}

/* 1 when the reference deck of a pending cue is no longer where it should be. A call of its own (a cue swap partner's jump) and a
 * loop wrap are not deviations. *hold: the ref has a call within the hold. Updates the baseline when fine. */
static int cue_ref_bad(pa_slot *sl, const pa_world *w, int *hold)
{
    const pa_deck *r = &w->d[sl->ref];
    *hold = r->has_call && (int32_t)(w->now_ms - r->last_call_ms) < PLAYFLAG_HOLD_MS;
    if (r->data != PD_OK || !r->td || !r->runs || r->nruns < 1 || r->cid != sl->ref_cid || (!r->playing && !*hold)) return 1;
    double elapsed = (double)(int32_t)(w->now_ms - sl->ref_t_last) / 1000.0;
    double expect = sl->ref_p_last + elapsed * r->bpm / 60.0;
    if (!isfinite(r->p) || !isfinite(expect)) return 1;
    int wrap = r->looping && r->p >= r->loop_start - PA_DEV_BEATS && r->p <= r->loop_start + r->loop_len + PA_DEV_BEATS;
    if (fabs(r->p - expect) > PA_DEV_BEATS && !*hold && !wrap) return 1;
    sl->ref_p_last = r->p;
    sl->ref_t_last = w->now_ms;
    return 0;
}

static void cue_cancel(pa_slot *sl, pa_out *out)
{
    memset(&out->r, 0, sizeof out->r);
    memset(&out->ds, 0, sizeof out->ds);
    out->req = PR_NONE;
    cancel_slot(sl, out);
}

static void cue_due(pa_slot *sl, const pa_world *w, const cp_event *ev)
{
    double ms = ev->wall_s * 1000.0;
    ms = ms > 1e9 ? 1e9 : ms < -1e9 ? -1e9 : ms;
    sl->ev_due_ms = w->now_ms + (uint32_t)(int32_t)lround(ms);
}

static void cue_set_count(pa_slot *sl, int count, pa_out *out)
{
    if (count == sl->lab.count) return;
    sl->lab.count = count;
    out->lab = sl->lab;
    out->label = 1;
    out->hold_ms = 0;
}

static void cue_tick(pa_state *s, int deck, pa_slot *sl, const pa_deck *d, const pa_world *w, pa_out *out)
{
    if (d->data != PD_OK || !d->td || !d->runs || d->nruns < 1 || d->cid != sl->cid) { cue_cancel(sl, out); return; }
    const int hold_own = d->has_call && (int32_t)(w->now_ms - d->last_call_ms) < PLAYFLAG_HOLD_MS; /* D20 */
    if (sl->cue_paused) {
        double off = fabs(d->p - sl->target);
        if (!isfinite(d->p) || (d->playing && !d->standing && !hold_own)) { cue_cancel(sl, out); return; } /* a start by hand */
        /* final review D: parked only by the park's verdict (pa_park_verdict), never by the position the UI reads: the UI can
         * see the deck on its target before the worker's motion tracker has, and deckstart drops a start queued before then */
        if (sl->park == CUE_PARKED && off > CUE_PARK_TOL_BEATS) { cue_cancel(sl, out); return; }
    } else {
        if (own_moved(sl, d, w)) { cue_cancel(sl, out); return; }
        sl->p_last = d->p;
        sl->t_last = w->now_ms;
    }
    int hold = 0;
    const double ref_prev = sl->ref_p_last; /* the ref where the last tick saw it (cue_ref_bad moves it on) */
    if (sl->ref != deck && cue_ref_bad(sl, w, &hold)) { cue_cancel(sl, out); return; }
    if (sl->cue_paused && sl->park != CUE_PARKED) return; /* still parking: nothing to plan yet */

    const int queued = sl->cue_paused ? sl->seq != 0 : 1; /* a playing cue always has its call */
    const double due = (double)(int32_t)(sl->ev_due_ms - w->now_ms) / 1000.0;
    cp_event ev;
    if (hold) { /* a call of the ref's own: only the count follows (ev_due_ms stays: the first look after judges the jump) */
        if (cp_event_keep(w, sl->ref, sl->ev_kind, sl->ev_beat, due, &ev) == CP_OK) cue_set_count(sl, ev.count, out);
        return;
    }
    const double need = cue_need_s(s, sl, d);
    /* Gemini F4: after a loop end the next phrase change may lie inside the old loop (the ref left it early): look from the
     * ref itself, not from the old loop end */
    const double from_beat = sl->ev_kind == CE_LOOP_END ? 0.0 : sl->ev_beat;
    int changed = 0; /* the event is new: the request has to be made (again) */
    if (queued) { /* final review A-C: the planned event is followed (cp_event_keep), not looked for again. Once it has passed
                   * (wall_s < 0) it stays: a paused deck's start waits for its verdict, and a playing deck behind the ref's phase
                   * keeps its own beat at it (cp_own_beat looks back by the negative wall), which it reaches after the event */
        int rc = cp_event_keep(w, sl->ref, sl->ev_kind, sl->ev_beat, due, &ev);
        if (rc == CP_MOVED) { /* the event moved: withdraw, plan again */
            out->cancel_seq = sl->seq;
            out->cancel_ds = sl->cue_paused;
            changed = 1;
            if (cp_event_make(w, sl->ref, from_beat, need, &ev) != CP_OK) { cue_cancel(sl, out); return; }
        } else if (rc != CP_OK) {
            cue_cancel(sl, out);
            return;
        }
    } else { /* a paused slot's first start (a phrase event armed before the park) or a loop's wrap still to come */
        changed = 1;
        int kept = sl->ev_kind == CE_PHRASE && cp_event_keep(w, sl->ref, CE_PHRASE, sl->ev_beat, due, &ev) == CP_OK &&
                   ev.wall_s >= need;
        if (!kept && cp_event_make(w, sl->ref, from_beat, need, &ev) != CP_OK) { cue_cancel(sl, out); return; }
    }
    if (sl->cue_paused) {
        if (changed) {
            sl->ev_kind = ev.kind;
            sl->ev_beat = ev.ref_beat;
            /* deckstart drops a queued start on a ref jump over a beat, and a wrap is one: none for a wrap still to come, nor in
             * the tick that first sees a wrap while the next tick still has the lead (CUE_WRAP_WAIT_MS, final review G) */
            const int wrapped = ev.kind == CE_LOOP_END && w->d[sl->ref].p < ref_prev &&
                                ev.wall_s - CUE_WRAP_WAIT_MS / 1000.0 >= need;
            if (!(ev.kind == CE_LOOP_END && ev.turns > 0) && !wrapped) {
                if (!cp_make_ds(w, deck, &ev, sl->target, &out->ds)) { cue_cancel(sl, out); return; }
                out->ds.hot = sl->pad + 1; /* the pad call, timed from the cue itself (design §3.11) */
                out->ds.from_s = sl->cue_s;
                out->req = PR_START;
            }
            sl->seq = 0;
        }
    } else if (!cue_playing_apply(sl, d, w, &ev, changed, out)) {
        cue_cancel(sl, out);
        return;
    }
    cue_due(sl, w, &ev);
    cue_set_count(sl, ev.count, out);
}

void pa_tick(pa_state *s, int deck, const pa_world *w, pa_out *out)
{
    memset(out, 0, sizeof *out);
    if (deck < 0 || deck >= PJ_DECKS) return;
    pa_slot *sl = &s->s[deck];
    const pa_deck *d = &w->d[deck];
    if (sl->kind == PA_NONE || sl->fired) return;
    if (d->data != PD_OK || !d->td || !d->runs || d->nruns < 1) { /* the data went away (a re-analysis, a load) */
        cancel_slot(sl, out);
        return;
    }
    if (sl->kind == PA_CUE) {
        cue_tick(s, deck, sl, d, w, out);
        return;
    }
    if (own_moved(sl, d, w) || (sl->kind == PA_START && start_ref_bad(sl, w))) {
        cancel_slot(sl, out);
        return;
    }
    sl->p_last = d->p;
    sl->t_last = w->now_ms;
    if (sl->kind != PA_START && w->quantize != sl->q) { /* re-time the call for the new QUANTIZE mode */
        uint32_t old = sl->seq;
        if (!build_at(sl, d, w, out)) {
            memset(&out->r, 0, sizeof out->r);
            out->req = PR_NONE;
            cancel_slot(sl, out);
            return;
        }
        out->cancel_seq = old;
    }
    int c;
    if (sl->kind == PA_START) {
        sp_plan pl = { sl->ref, sl->target, 0.0, sl->at, 0, 0, 0 };
        c = sp_count(w, deck, &pl, s->latency_s);
    } else {
        c = count_beats(sl->at - d->p);
    }
    if (c != sl->lab.count) {
        sl->lab.count = c;
        out->lab = sl->lab;
        out->label = 1;
        out->hold_ms = 0;
    }
}

void pa_sent(pa_state *s, int deck, uint32_t seq)
{
    if (deck < 0 || deck >= PJ_DECKS) return;
    pa_slot *sl = &s->s[deck];
    if (sl->kind == PA_NONE) return;
    if (seq == 0) memset(sl, 0, sizeof *sl); /* refused: nothing is waiting */
    else sl->seq = seq;
}

static void cue_done_words(pa_slot *sl)
{
    if (sl->kind == PA_CUE) snprintf(sl->lab.words, sizeof sl->lab.words, "Cue %c", 'A' + sl->pad);
}

void pa_fired(pa_state *s, int deck, uint32_t seq, uint32_t now_ms, pa_out *out)
{
    memset(out, 0, sizeof *out);
    if (deck < 0 || deck >= PJ_DECKS) return;
    pa_slot *sl = &s->s[deck];
    if (sl->kind == PA_NONE || slot_is_start(sl) || seq == 0 || sl->seq != seq) return;
    sl->fired = 1;
    sl->fired_ms = now_ms;
    cue_done_words(sl);
    sl->lab.state = LB_DONE;
    sl->lab.count = -1;
    out->lab = sl->lab;
    out->label = 1;
    out->hold_ms = LABEL_HOLD_MS;
}

void pa_verdict(pa_state *s, int deck, uint32_t seq, int ev, int called, pa_out *out)
{
    memset(out, 0, sizeof *out);
    if (deck < 0 || deck >= PJ_DECKS) return;
    pa_slot *sl = &s->s[deck];
    if (sl->kind == PA_NONE || slot_is_start(sl) || seq == 0 || sl->seq != seq) return;
    memset(sl, 0, sizeof *sl);
    switch (ev) {
    case DJ_EV_MISS: refuse(out, LBT_MISSED); break;
    case DJ_EV_FAIL: refuse(out, LBT_OFF); break;
    case DJ_EV_LATE: say(out, LB_CANCELLED, LBT_CANCELLED, LABEL_HOLD_MS); break;
    case DJ_EV_DROP:
        if (!called) say(out, LB_CANCELLED, LBT_CANCELLED, LABEL_HOLD_MS); /* the call, not the slot's mark (F11) */
        break;
    default: break; /* PASS */
    }
}

void pa_start_fired(pa_state *s, int deck, uint32_t seq, uint32_t now_ms, pa_out *out)
{
    memset(out, 0, sizeof *out);
    if (deck < 0 || deck >= PJ_DECKS) return;
    pa_slot *sl = &s->s[deck];
    if (!slot_is_start(sl) || seq == 0 || sl->seq != seq) return;
    sl->fired = 1;
    sl->fired_ms = now_ms;
    cue_done_words(sl);
    sl->lab.state = LB_DONE;
    sl->lab.count = -1;
    out->lab = sl->lab;
    out->label = 1;
    out->hold_ms = LABEL_HOLD_MS;
}

void pa_start_verdict(pa_state *s, int deck, uint32_t seq, int ev, int called, pa_out *out)
{
    memset(out, 0, sizeof *out);
    if (deck < 0 || deck >= PJ_DECKS) return;
    pa_slot *sl = &s->s[deck];
    if (!slot_is_start(sl) || seq == 0 || sl->seq != seq) return;
    memset(sl, 0, sizeof *sl);
    switch (ev) {
    case DS_EV_MISS: refuse(out, LBT_STARTMISSED); break;
    case DS_EV_WRONG: refuse(out, LBT_NA); break; /* the banner and the switch-off are the worker's and the glue's */
    case DS_EV_LATE: say(out, LB_CANCELLED, LBT_CANCELLED, LABEL_HOLD_MS); break;
    case DS_EV_DROP:
        if (!called) say(out, LB_CANCELLED, LBT_CANCELLED, LABEL_HOLD_MS); /* the call, not the slot's mark (F11) */
        break;
    default: break; /* PASS: the label was DONE at the fire */
    }
}

void pa_immediate_verdict(int ev, pa_out *out)
{
    memset(out, 0, sizeof *out);
    if (ev == DJ_EV_MISS) refuse(out, LBT_MISSED);
    else if (ev == DJ_EV_FAIL) refuse(out, LBT_OFF);
}

void pa_park_sent(pa_state *s, int deck, uint32_t seq)
{
    if (deck < 0 || deck >= PJ_DECKS) return;
    pa_slot *sl = &s->s[deck];
    if (sl->kind != PA_CUE || !sl->cue_paused) return;
    if (seq == 0) memset(sl, 0, sizeof *sl); /* refused: nothing is waiting */
    else sl->park_seq = seq;
}

void pa_park_verdict(pa_state *s, int deck, uint32_t seq, int ev, int called, pa_out *out)
{
    memset(out, 0, sizeof *out);
    if (deck < 0 || deck >= PJ_DECKS) return;
    pa_slot *sl = &s->s[deck];
    if (sl->kind != PA_CUE || !sl->cue_paused || seq == 0 || sl->park_seq != seq) return;
    switch (ev) {
    case DJ_EV_PASS: sl->park = CUE_PARKED; return;
    case DJ_EV_DROP:
        if (called) { sl->park = CUE_PARKED; return; } /* the next tick judges it by position */
        say(out, LB_CANCELLED, LBT_CANCELLED, LABEL_HOLD_MS);
        break;
    case DJ_EV_MISS: refuse(out, LBT_MISSED); break;
    case DJ_EV_FAIL: refuse(out, LBT_OFF); break;
    case DJ_EV_LATE: say(out, LB_CANCELLED, LBT_CANCELLED, LABEL_HOLD_MS); break;
    default: return; /* NONE */
    }
    memset(sl, 0, sizeof *sl);
}

void pa_arm(pa_state *s, int deck, int pad, int cue_known, double cue_ms, uint32_t chip, const pa_world *w, pa_out *out)
{
    memset(out, 0, sizeof *out);
    if (deck < 0 || deck >= PJ_DECKS || pad < 0 || pad > 7) return;
    pa_slot *sl = &s->s[deck];
    const pa_deck *d = &w->d[deck];
    if (sl->kind != PA_NONE && sl->fired) return; /* D22: the call is made; the blinking pad pressed again is nothing */
    if (sl->kind == PA_CUE && sl->pad == pad) { cancel_slot(sl, out); return; }
    if (d->data == PD_EMPTY) { refuse(out, LBT_NOTRACK); return; }
    if (d->data == PD_WAIT || !isfinite(d->p) || !isfinite(d->bpm) ||
        (d->td && (d->td->nbeats < 2 || d->p < beat_pos(d->td->ms, d->td->nbeats, 0.0) - 1e-9 || d->p > d->td->nbeats))) {
        refuse(out, LBT_NOTREADY);
        return;
    }
    double target = 0.0;
    if (cue_known && d->td) target = cp_cue_beat(d->td, cue_ms);
    if (!cue_known || (d->td && target == 0.0)) { refuse(out, LBT_CUEUNKNOWN); return; }
    if (d->data == PD_NOANALYSIS || !d->td || !d->runs || d->nruns < 1) { refuse(out, LBT_NOANALYSIS); return; }
    const int playing = d->playing && !d->standing;
    if (d->jump_state == DJ_OFF_FAILED) { refuse(out, LBT_OFF); return; }
    /* design §3.11: the pad call needs the cue facade; a paused deck also its beat-jump one (the park), not the play/pause one */
    if (playing) {
        if (d->hot_state != HC_OFF_NONE) { refuse(out, LBT_NOTREADY); return; }
        if (d->looping) { refuse(out, LBT_LOOP); return; }
    } else {
        if (d->start_state == DS_OFF_FAILED) { refuse(out, LBT_NA); return; }
        if (d->jump_state == DJ_OFF_NOT_CAPTURED || d->hot_state != HC_OFF_NONE) { refuse(out, LBT_NOTREADY); return; }
    }
    int ref = cp_pick_ref(w, deck);
    if (ref < 0) { refuse(out, ref == -CP_NO_PLAYING ? LBT_NOPLAYING : LBT_NOMASTER); return; }
    cp_event ev;
    pa_slot n;
    start_slot(&n, PA_CUE, d, w, target, target);
    n.pad = pad;
    n.cue_paused = !playing;
    n.cue_s = cue_ms / 1000.0;
    if (cp_refusal(cp_event_make(w, ref, w->d[ref].p + 1.0, cue_need_s(s, &n, d), &ev), out)) return;
    pa_out tmp;
    memset(&tmp, 0, sizeof tmp);
    n.playing = playing;
    n.ref = ref;
    n.ref_cid = w->d[ref].cid;
    n.ref_p_last = w->d[ref].p;
    n.ref_t_last = w->now_ms;
    n.ev_kind = ev.kind;
    n.ev_beat = ev.ref_beat;
    cue_due(&n, w, &ev);
    if (!playing) {
        if (fabs(d->p - target) < CUE_PARK_TOL_BEATS) {
            n.park = CUE_PARKED;
        } else {
            if (!jump_paused_to(d->p, target, &tmp.r)) { refuse(out, LBT_NOANALYSIS); return; }
            tmp.req = PR_PARK;
            n.park = CUE_PARKING;
        }
    } else {
        n.at = cp_own_beat(d, ev.wall_s, 0.0);
        if (!(n.at >= 1.0)) { refuse(out, LBT_NOANALYSIS); return; }
        if (!jump_hot_at(d->td->ms, d->td->nbeats, n.at, n.cue_s, w->quantize, pad + 1, &tmp.r)) {
            refuse(out, LBT_NOANALYSIS);
            return;
        }
        tmp.req = PR_AT;
    }
    char words[40];
    cue_words(words, sizeof words, pad, ref, deck);
    set_label(&n.lab, LB_WAITS, LI_PLAY, chip, words, "", ev.count);
    *out = tmp;
    out->lab = n.lab;
    out->label = 1;
    out->hold_ms = 0;
    if (sl->kind != PA_NONE) { /* another pending action (or another pad) is replaced */
        out->cancel_seq = sl->seq;
        out->cancel_ds = slot_is_start(sl);
    }
    *sl = n;
}

void pa_cancel(pa_state *s, int deck, pa_out *out)
{
    memset(out, 0, sizeof *out);
    if (deck < 0 || deck >= PJ_DECKS) return;
    pa_slot *sl = &s->s[deck];
    if (sl->kind == PA_NONE) return;
    if (sl->fired) { /* the call is made; the self-check goes on without a label */
        memset(sl, 0, sizeof *sl);
        return;
    }
    cancel_slot(sl, out);
}
