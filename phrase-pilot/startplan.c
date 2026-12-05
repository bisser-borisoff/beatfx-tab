/* SPDX-License-Identifier: GPL-3.0-only
 *
 * startplan: see startplan.h. The start maths re-derived from relation.c's REL_PLAY (git show 3ba4c1e:relation.c):
 *   - the paused deck sits on beat_snap(p); its target is its first phrase start at or after that position (the one it
 *     is parked on counts); its lead is the time from the exact position to the target at its live tempo;
 *   - the playing deck's change is the first phrase start after its position whose time still lies ahead of the lead
 *     (here with the latency and a margin on top: the call has to be made, and the firmware takes about START_LATENCY_MS
 *     to start the deck);
 *   - the count is the playing deck's beats until the call.
 * What differs from REL_PLAY: both decks' beats are snapped forward to their first grid downbeat inside the phrase, so a
 * phrase that starts on a pickup (its first beat has the number 2..4) is aligned on its first full bar.
 */
#include "startplan.h"

#include <math.h>
#include <string.h>

#include "tunables.h"

#define EPS 1e-9

int sp_usable_deck(const pa_deck *d)
{
    return d->data == PD_OK && d->td && d->runs && d->nruns > 0 && d->td->nbeats >= 2 && isfinite(d->p) &&
           isfinite(d->bpm) && d->bpm > 0.0;
}

static int run_end(const pa_deck *d, int i)
{ /* the first beat after run i; the last run ends at end_beat, which is exclusive */
    return i + 1 < d->nruns ? d->runs[i + 1].start : d->td->end_beat;
}

/* The first grid downbeat (bar[b - 1] == 1) of run i, 0 when it has none. */
int sp_first_downbeat(const pa_deck *d, int i)
{
    int hi = run_end(d, i);
    if (hi > d->td->nbeats + 1) hi = d->td->nbeats + 1;
    for (int b = d->runs[i].start < 1 ? 1 : d->runs[i].start; b < hi; b++)
        if (d->td->bar[b - 1] == 1) return b;
    return 0;
}

double sp_spb_at(const pa_deck *d, double beat)
{ /* grid seconds per beat at the beat */
    return (beat_to_ms(d->td->ms, d->td->nbeats, beat + 1.0) - beat_to_ms(d->td->ms, d->td->nbeats, beat)) / 1000.0;
}

/* wall seconds from the deck's position p to the beat, at its live tempo */
double sp_wall_to(const pa_deck *d, double beat, double spb)
{
    double t = (beat_to_ms(d->td->ms, d->td->nbeats, beat) - beat_to_ms(d->td->ms, d->td->nbeats, d->p)) / 1000.0;
    return t / (d->bpm * spb / 60.0);
}

int sp_pick_ref(const pa_world *w, int deck)
{
    if (deck < 0 || deck >= PJ_DECKS) return -SP_NO_PLAYING;
    int n = 0, only = -1, master = -1;
    for (int i = 0; i < PJ_DECKS; i++) {
        if (i == deck || !w->d[i].playing || w->d[i].standing || w->d[i].data == PD_EMPTY) continue;
        n++;
        if (only < 0) only = i;
        if (master < 0 && w->master[i]) master = i;
    }
    if (n == 0) return -SP_NO_PLAYING;
    if (n == 1) return only;
    return master >= 0 ? master : -SP_NO_MASTER;
}

int sp_count(const pa_world *w, int deck, const sp_plan *pl, double latency_s)
{
    if (deck < 0 || deck >= PJ_DECKS || pl->ref < 0 || pl->ref >= PJ_DECKS) return 0;
    const pa_deck *D = &w->d[deck], *R = &w->d[pl->ref];
    if (!sp_usable_deck(D) || !sp_usable_deck(R)) return 0;
    double spb = sp_spb_at(D, pl->tgt_beat);
    if (!(spb > 0.0) || !isfinite(spb)) return 0;
    double lead = sp_wall_to(D, pl->tgt_beat, spb);
    return count_beats(pl->change_beat - R->p - (lead + latency_s) * R->bpm / 60.0);
}

int sp_plan_make(const pa_world *w, int deck, double latency_s, sp_plan *out)
{
    memset(out, 0, sizeof *out);
    int ref = sp_pick_ref(w, deck);
    if (ref < 0) return -ref;
    const pa_deck *D = &w->d[deck], *R = &w->d[ref];
    if (R->looping) return SP_REF_LOOP;
    if (!sp_usable_deck(R) || !sp_usable_deck(D)) return SP_REF_NODATA;

    /* the paused deck's target */
    const double pS = beat_snap(D->p);
    int ti = -1, tb = 0;
    for (int i = 0; i < D->nruns; i++) {
        if ((double)D->runs[i].start < pS - EPS) continue;
        tb = sp_first_downbeat(D, i);
        if (tb) { ti = i; break; }
    }
    if (ti < 0) return SP_LAST;
    double spb_t = sp_spb_at(D, tb);
    if (!(spb_t > 0.0) || !isfinite(spb_t)) return SP_REF_NODATA;
    const double lead = sp_wall_to(D, tb, spb_t);
    if (!isfinite(lead)) return SP_REF_NODATA;

    /* the playing deck's change: the first run start after its position that is far enough ahead, on its first downbeat */
    const double need = lead + latency_s + START_MARGIN_MS / 1000.0;
    for (int j = 0; j < R->nruns; j++) {
        if ((double)R->runs[j].start <= R->p + EPS) continue;
        int cb = sp_first_downbeat(R, j);
        double c = cb ? (double)cb : (double)R->runs[j].start;
        double spb_c = sp_spb_at(R, c);
        if (!(spb_c > 0.0) || !isfinite(spb_c)) return SP_REF_NODATA;
        if (sp_wall_to(R, c, spb_c) < need) continue;
        if (!cb) return SP_REF_NODATA;
        out->ref = ref;
        out->tgt_beat = tb;
        out->lead_s = lead;
        out->change_beat = cb;
        out->chip = D->runs[ti].rgb;
        out->fam = D->runs[ti].fam;
        out->count = sp_count(w, deck, out, latency_s);
        return out->count >= 1 ? SP_OK : SP_REF_NODATA;
    }
    return SP_LAST;
}

int sp_make_req(const pa_world *w, int deck, const sp_plan *pl, ds_req *out)
{
    memset(out, 0, sizeof *out);
    if (deck < 0 || deck >= PJ_DECKS || pl->ref < 0 || pl->ref >= PJ_DECKS || pl->ref == deck) return 0;
    const pa_deck *D = &w->d[deck], *R = &w->d[pl->ref];
    if (!sp_usable_deck(D) || !sp_usable_deck(R)) return 0;
    out->ref = pl->ref;
    out->ref_at_s = beat_to_ms(R->td->ms, R->td->nbeats, pl->change_beat) / 1000.0;
    out->ref_spb_s = sp_spb_at(R, pl->change_beat);
    out->tgt_at_s = beat_to_ms(D->td->ms, D->td->nbeats, pl->tgt_beat) / 1000.0;
    out->tgt_spb_s = sp_spb_at(D, pl->tgt_beat);
    return isfinite(out->ref_at_s) && out->ref_spb_s > 0.0 && isfinite(out->ref_spb_s) && isfinite(out->tgt_at_s) &&
           out->tgt_spb_s > 0.0 && isfinite(out->tgt_spb_s);
}
