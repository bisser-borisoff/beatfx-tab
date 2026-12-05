/* SPDX-License-Identifier: GPL-3.0-only
 *
 * jump: the beat-jump maths for the next and previous phrase (see jump.h).
 */
#include <math.h>
#include <string.h>

#include "jump.h"
#include "tunables.h"

#define JUMP_EPS 1e-6      /* positions are measured: 21.9999999999 counts as 22 */
#define JUMP_MAX_WHOLE 65535

uint32_t jump_beat(unsigned num, unsigned den)
{
    return (uint32_t)(num & 0xFFFFu) | ((uint32_t)(den & 0xFFFFu) << 16);
}

double beat_to_ms(const uint32_t *ms, int n, double p)
{
    if (n < 2 || !ms || !isfinite(p)) return NAN; /* 1.0.2 (review F10): no position, no index (never ms[-1]) */
    if (p < 1.0) return ms[0] + (p - 1.0) * ((double)ms[1] - ms[0]);
    if (p >= n) return ms[n - 1] + (p - n) * ((double)ms[n - 1] - ms[n - 2]);
    int i = (int)floor(p) - 1; /* 0..n-2 */
    if (i > n - 2) i = n - 2;
    return ms[i] + (p - (i + 1)) * ((double)ms[i + 1] - ms[i]);
}

/* Fills out for a paused deck's jump of d beats (d > 0) in direction dir: d exactly, as whole beats and then a
 * fraction. */
static int fill_paused(jump_req *out, int dir, double d)
{
    if (!(d > 0.0) || !isfinite(d)) return 0;
    double fw = floor(d + JUMP_EPS);
    if (fw > JUMP_MAX_WHOLE) return 0;
    double frac = d - fw;
    if (frac < 0.0) frac = 0.0;
    unsigned whole = (unsigned)fw;
    unsigned fnum = (unsigned)lround(frac * FRAC_DEN);
    if (fnum >= FRAC_DEN) {
        whole++;
        fnum = 0;
        if (whole > JUMP_MAX_WHOLE) return 0;
    }
    int n = 0;
    if (whole) out->beat[n++] = jump_beat(whole, 1);
    if (fnum) out->beat[n++] = jump_beat(fnum, FRAC_DEN);
    if (!n) return 0;
    out->n = n;
    out->dir = dir;
    out->delta_beats = dir == JUMP_FWD ? d : -d;
    out->paused = 1; /* 1.0.2 (review F5): checked as a paused deck's jump */
    return 1;
}

int jump_next(const phrase_view *v, double p, jump_req *out)
{
    memset(out, 0, sizeof *out);
    if (!v->in_range || v->next < 0) return 0;
    return fill_paused(out, JUMP_FWD, v->next_start - p);
}

int jump_prev(const phrase_view *v, double p, jump_req *out)
{
    memset(out, 0, sizeof *out);
    if (!v->in_range || v->cur < 0) return 0;
    /* "on the first beat" is judged on the position the display shows: a paused deck is snapped to its beat
       (phrase-jump.c calc_deck), so +0.9 beat into the phrase reads beat 2 there. The distance
       below is from the exact position. */
    double target = (beat_snap(p) - v->cur_start < 1.0) ? v->prev_start : v->cur_start;
    return fill_paused(out, JUMP_REV, p - target);
}

int jump_paused_to(double p, double target, jump_req *out)
{
    memset(out, 0, sizeof *out);
    if (!isfinite(p) || !isfinite(target) || fabs(target - p) < 1e-6) return 0;
    return fill_paused(out, target > p ? JUMP_FWD : JUMP_REV, fabs(target - p));
}

static int whole_beat(double b, int nbeats)
{
    return isfinite(b) && fabs(b - floor(b + 0.5)) < JUMP_EPS && b >= 1.0 - JUMP_EPS && b <= nbeats + JUMP_EPS;
}

static double spb_at(const uint32_t *ms, int n, double p)
{
    return (beat_to_ms(ms, n, p + 1.0) - beat_to_ms(ms, n, p)) / 1000.0;
}

int jump_at_bar(const uint32_t *ms, int nbeats, double from, double to, int quantize, jump_req *out)
{
    memset(out, 0, sizeof *out);
    if (!ms || nbeats < 2 || !whole_beat(from, nbeats) || !whole_beat(to, nbeats)) return 0;
    from = floor(from + 0.5);
    to = floor(to + 0.5);
    if (from == to) return 0;
    double d = fabs(to - from);
    if (d > JUMP_MAX_WHOLE) return 0;
    out->n = 1;
    out->dir = to > from ? JUMP_FWD : JUMP_REV;
    out->beat[0] = jump_beat((unsigned)d, 1);
    out->delta_beats = to - from;
    out->delta_s = (beat_to_ms(ms, nbeats, to) - beat_to_ms(ms, nbeats, from)) / 1000.0;
    out->spb_s = spb_at(ms, nbeats, to);
    out->spb0_s = spb_at(ms, nbeats, from - 1.0);
    out->timed = 1;
    double bar_s = beat_to_ms(ms, nbeats, from) / 1000.0;
    out->bar_s = bar_s;
    if (quantize) {
        /* QBAR_LEAD_MS before the bar, but not within QWIN_BEATS after the start of the last beat (a call there may run at once) */
        double guard_s = beat_to_ms(ms, nbeats, from - 1.0 + QWIN_BEATS) / 1000.0, lead_s = bar_s - QBAR_LEAD_MS / 1000.0;
        out->at_s = guard_s > lead_s ? guard_s : lead_s;
        out->last_s = bar_s - QBAR_LAST_MS / 1000.0;
        if (guard_s > out->last_s) { /* 1.0.2 (review F13): a beat under ~21 ms (corrupt data): no call point fits */
            memset(out, 0, sizeof *out);
            return 0;
        }
    } else {
        out->at_s = bar_s - BAR_OFF_LEAD_MS / 1000.0;
        out->last_s = out->at_s + BAR_OFF_LATE_MS / 1000.0;
    }
    for (int i = 0; i < PJ_DECKS; i++) {
        out->other_rate[i] = NAN;
        out->other_spb_s[i] = NAN;
    }
    return isfinite(out->delta_s) && out->spb_s > 0.0 && isfinite(out->spb_s) && out->spb0_s > 0.0 &&
           isfinite(out->spb0_s) && isfinite(out->at_s) && isfinite(out->last_s) ? 1 : (memset(out, 0, sizeof *out), 0);
}

int jump_hot_at(const uint32_t *ms, int nbeats, double from, double cue_s, int quantize, int kind, jump_req *out)
{
    memset(out, 0, sizeof *out);
    if (!ms || nbeats < 2 || kind < 1 || kind > 8 || !whole_beat(from, nbeats) || !isfinite(cue_s) || cue_s < 0.0) return 0;
    from = floor(from + 0.5);
    double bar_s = beat_to_ms(ms, nbeats, from) / 1000.0;
    double cue_p = beat_pos(ms, nbeats, cue_s * 1000.0);
    out->n = 1;
    out->hot = kind;
    out->delta_s = cue_s - bar_s;
    out->delta_beats = cue_p - from;
    out->dir = out->delta_s < 0.0 ? JUMP_REV : JUMP_FWD;
    out->spb_s = spb_at(ms, nbeats, cue_p);
    out->spb0_s = spb_at(ms, nbeats, from - 1.0);
    out->timed = 1;
    out->bar_s = bar_s;
    if (quantize) {
        if (out->spb0_s * 1000.0 < HC_MIN_BEAT_MS) { /* corrupt data: the window would reach back past the beat before */
            memset(out, 0, sizeof *out);
            return 0;
        }
        out->at_s = bar_s - HC_QON_EARLY_MS / 1000.0;
        out->last_s = bar_s - HC_QON_LATE_MS / 1000.0;
    } else {
        out->at_s = bar_s;
        out->last_s = bar_s + BAR_OFF_LATE_MS / 1000.0;
    }
    for (int i = 0; i < PJ_DECKS; i++) {
        out->other_rate[i] = NAN;
        out->other_spb_s[i] = NAN;
    }
    return isfinite(out->delta_s) && isfinite(out->delta_beats) && out->spb_s > 0.0 && isfinite(out->spb_s) &&
                   out->spb0_s > 0.0 && isfinite(out->spb0_s) && isfinite(out->at_s)
               ? 1
               : (memset(out, 0, sizeof *out), 0);
}
