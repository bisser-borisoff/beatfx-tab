/* SPDX-License-Identifier: GPL-3.0-only
 * loopsm: the loop state machine of one deck. See loopsm.h and design 4.6 / 6.6.
 *
 * The press decides: a loop button or pad starts, changes or ends the loop at once. The playhead
 * confirms and corrects it (first wrap) and catches the loops no press announced (the loop
 * light, the Active Loop crossing, two equal wraps). Beat jumps move the loop. Time is in ms;
 * lengths are in beats and may be fractional.
 */
#include "loopsm.h"

#include <math.h>
#include <string.h>

#include "jump.h"
#include "phrase.h"
#include "tunables.h"

#define LEN_MIN 0.25
#define LEN_MAX 64.0
#define JUMP_WINDOW_MS 300  /* a beat jump button or pad moves the loop within this time (+1 beat with quantize) */
#define LED_START_GRACE_MS 400 /* the light follows a press by 36-150 ms: no verdict before this */
#define WRAP_MIN_BEATS 0.24    /* the playhead-only fallback needs a loop of at least 1/4 beat */
#define WRAP_NEEDED 3          /* ... and this many consistent wraps when no light is available */
#define LED_BLOCK_MS 1000   /* after an exit the lagging light is not a new loop */
#define PEND_MS 300         /* a parked halving: any wrap to the start applies it; later, one of the new length */
#define EXIT_AFTER_END_BEATS 0.25
#define EXIT_OUTSIDE_BEATS 1.0
#define MAX_ELAPSED_MS 250.0

static const double PAD_PAGE1[8] = { 0.25, 0.5, 1, 2, 4, 8, 16, 32 };
static const double PAD_PAGE2[8] = { 0.75, 1, 1.5, 3, 5, 6, 7, 9 };

static int grid_ok(const track_data *t) { return t && t->nbeats >= 2; }

static int32_t tdiff(uint32_t a, uint32_t b) { return (int32_t)(a - b); }

static double bp(const track_data *t, double ms) { return beat_pos(t->ms, t->nbeats, ms); }

/* The inverse of beat_pos: the time of the 1-based fractional beat p, extrapolated with the
 * first and last interval outside the grid. */
static double b2ms(const track_data *t, double p)
{
    return beat_to_ms(t->ms, t->nbeats, p); /* 1.0.2 (review F10): one copy, with its NaN guard */
}

static double beat_ms_at(const track_data *t, double ms)
{
    double p = bp(t, ms);
    return b2ms(t, p + 1.0) - b2ms(t, p);
}

/* The loop start for a press at pos: the nearest grid beat, or pos itself when quantize is off. */
static double quant_pos(const track_data *t, double pos, int quantize)
{
    if (!quantize) return pos;
    return b2ms(t, floor(bp(t, pos) + 0.5));
}

/* beats rounded to the nearest quarter beat when within 0.08 of it */
static double snap_len(double beats)
{
    double r = floor(beats * 4.0 + 0.5) / 4.0;
    return fabs(beats - r) <= 0.08 ? r : beats;
}

static double loop_end(const loop_sm *s, const track_data *t)
{
    if (s->end_fixed) return s->end_ms;
    return b2ms(t, bp(t, s->start_ms) + s->len_beats);
}

static void remember(loop_sm *s)
{
    if (s->slip) return; /* a slip loop is never the RELOOP loop */
    s->mem_ok = 1;
    s->mem_start = s->start_ms;
    s->mem_len = s->len_beats;
    s->mem_end_fixed = s->end_fixed;
    s->mem_end = s->end_ms;
}

static void start_loop(loop_sm *s, double start, double len, int end_fixed, double end, int confirmed,
                       uint32_t now)
{
    s->active = 1;
    s->slip = 0;
    s->confirmed = confirmed;
    s->start_ms = start;
    s->len_beats = len;
    s->end_fixed = end_fixed;
    s->end_ms = end;
    s->lit_pad = 0;
    s->w_ok = 0;
    s->w_count = 0;
    s->reloop_wait = 0;
    s->jump_armed = 0;
    s->pend_ok = 0;
    s->led_last = now;
    s->led_block = 0;
    remember(s);
}

static void stop_loop(loop_sm *s, uint32_t now)
{
    s->active = 0;
    s->slip = 0;
    s->lit_pad = 0;
    s->w_ok = 0;
    s->w_count = 0;
    s->reloop_wait = 0;
    s->jump_armed = 0;
    s->pend_ok = 0;
    s->led_block = 1;
    s->led_block_until = now + LED_BLOCK_MS;
}

void loop_reset(loop_sm *s)
{
    int mode = s->mode, page = s->page_cnt;
    memset(s, 0, sizeof *s);
    s->mode = mode;
    s->page_cnt = page;
}

int loop_kind(const loop_sm *s)
{
    return !s->active ? LOOP_NONE : s->slip ? LOOP_SLIP : LOOP_NORMAL;
}

int loop_slip_origin(const loop_sm *s, double *p0_ms, uint32_t *t0_ms)
{
    if (!s->active || !s->slip) return 0;
    if (p0_ms) *p0_ms = s->slip_p0;
    if (t0_ms) *t0_ms = s->slip_t0;
    return 1;
}

int loop_get(const loop_sm *s, double *start_ms, double *len_beats)
{
    if (!s->active) return 0;
    if (start_ms) *start_ms = s->start_ms;
    if (len_beats) *len_beats = s->len_beats;
    return 1;
}

static void arm_jump(loop_sm *s, int quantize, double pos, uint32_t now, const track_data *t)
{
    if (!s->active) return;
    uint32_t w = JUMP_WINDOW_MS;
    if (quantize && grid_ok(t)) w += (uint32_t)beat_ms_at(t, pos); /* the deck jumps at the next beat */
    s->jump_armed = 1;
    s->jump_deadline = now + w;
}

/* A stored loop (type 2) of the track: the hot cue loop of a slot (list 1). */
static const cue_entry *hot_loop(const track_data *t, int slot)
{
    for (int i = 0; i < t->ncue; i++) {
        const cue_entry *c = &t->cue[i];
        if (c->list == 1 && c->hot == slot && c->type == 2 && c->end_ms > c->start_ms) return c;
    }
    return NULL;
}

/* The grid length of a stored loop, to quarter beats; start and end ms stay the file's. */
static double cue_len_beats(const track_data *t, const cue_entry *c)
{
    return snap_len(bp(t, c->end_ms) - bp(t, c->start_ms));
}

static void start_from_cue(loop_sm *s, const track_data *t, const cue_entry *c, int confirmed, uint32_t now)
{
    start_loop(s, c->start_ms, cue_len_beats(t, c), 1, c->end_ms, confirmed, now);
}

static void change_len(loop_sm *s, int halve, double pos, uint32_t now, const track_data *t)
{
    double cur = s->len_beats;
    double nl = halve ? cur / 2.0 : cur * 2.0;
    if (nl < LEN_MIN) nl = LEN_MIN;
    if (nl > LEN_MAX) nl = LEN_MAX;
    if (nl == cur) return;
    s->lit_pad = 0;
    if (halve && pos > b2ms(t, bp(t, s->start_ms) + nl)) {
        /* the head is behind the new end: the deck may ignore this press, wrap at once, or play
         * on to the old end, wrap by the old length and loop at the new one from there
         * (probe-capture.txt 2496952): park it until a wrap shows which */
        s->pend_ok = 1;
        s->pend_len = nl;
        s->pend_deadline = now + PEND_MS;
        s->pend_old_wraps = 0;
        return;
    }
    s->len_beats = nl;
    s->end_fixed = 0;
    s->pend_ok = 0;
    remember(s);
}

static void pad_press(loop_sm *s, int n, int page2, int quantize, double pos, uint32_t now,
                      const track_data *t)
{
    switch (s->mode) {
    case EV_MODE_BEATLOOP: {
        int page = page2 >= 0 ? page2 : s->page_cnt;
        if (page2 >= 0) s->page_cnt = page2;
        if (s->active && s->lit_pad == n && s->lit_page == page) {
            stop_loop(s, now);
            return;
        }
        double len = page ? PAD_PAGE2[n - 1] : PAD_PAGE1[n - 1];
        start_loop(s, quant_pos(t, pos, quantize), len, 0, 0, 0, now);
        s->lit_pad = n;
        s->lit_page = page;
        return;
    }
    case EV_MODE_BEATJUMP:
        arm_jump(s, quantize, pos, now, t);
        return;
    case EV_MODE_SLIPLOOP:
        /* a slip loop lasts while the pad is held; its pad lengths are unmeasured on the AZ
         * (the emulator gave 1/2 beat for pad 4), so start with 1/2 and take the length from
         * the first wrap */
        {
        loop_sm keep = *s; /* start_loop would overwrite the RELOOP memory */
        start_loop(s, quant_pos(t, pos, quantize), 0.5, 0, 0, 0, now);
        s->mem_ok = keep.mem_ok;
        s->mem_start = keep.mem_start;
        s->mem_len = keep.mem_len;
        s->mem_end_fixed = keep.mem_end_fixed;
        s->mem_end = keep.mem_end;
        s->slip = 1;
        s->slip_pad = n;
        s->slip_p0 = pos;
        s->slip_t0 = now;
        }
        return;
    default: { /* HOT CUE, or the mode is not known yet */
        const cue_entry *c = hot_loop(t, n);
        if (c && !(s->active && s->end_fixed && s->start_ms == c->start_ms))
            start_from_cue(s, t, c, 1, now);
        return;
    }
    }
}

void loop_event(loop_sm *s, int ev, int page2, int quantize, double pos_ms, uint32_t now_ms,
                const track_data *t)
{
    switch (ev) {
    case EV_MODE_HOTCUE:
    case EV_MODE_BEATLOOP:
    case EV_MODE_SLIPLOOP:
    case EV_MODE_BEATJUMP:
        if (ev == EV_MODE_BEATLOOP) {
            if (s->mode == EV_MODE_BEATLOOP) s->page_cnt ^= 1;
            else s->page_cnt = 0;
        }
        s->mode = ev;
        return;
    default:
        break;
    }
    if (!grid_ok(t)) return;
    int q = quantize != 0; /* -1 (unknown) counts as on, the default */
    switch (ev) {
    case EV_JUMP_PLUS:
    case EV_JUMP_MINUS:
        arm_jump(s, q, pos_ms, now_ms, t);
        break;
    case EV_LOOP4:
    case EV_LOOP8:
        if (s->active) change_len(s, ev == EV_LOOP4, pos_ms, now_ms, t);
        else start_loop(s, quant_pos(t, pos_ms, q), ev == EV_LOOP4 ? 4.0 : 8.0, 0, 0, 0, now_ms);
        break;
    case EV_IN:
        s->in_ok = 1;
        s->in_ms = quant_pos(t, pos_ms, q);
        break;
    case EV_OUT:
        if (s->in_ok) {
            double e = quant_pos(t, pos_ms, q);
            if (e > s->in_ms + 1.0) {
                double len = bp(t, e) - bp(t, s->in_ms);
                if (len >= LEN_MIN) start_loop(s, s->in_ms, len, 0, 0, 0, now_ms);
            }
        }
        break;
    case EV_RELOOP:
        if (s->active) stop_loop(s, now_ms);
        else if (s->mem_ok) {
            start_loop(s, s->mem_start, s->mem_len, s->mem_end_fixed, s->mem_end, 1, now_ms);
            /* the deck jumps back to the start at once, or with quantize at the next beat */
            s->reloop_wait = 1;
            s->reloop_deadline = now_ms + JUMP_WINDOW_MS + (q ? (uint32_t)beat_ms_at(t, pos_ms) : 0u);
        }
        break;
    case EV_PAD_UP1: case EV_PAD_UP2: case EV_PAD_UP3: case EV_PAD_UP4:
    case EV_PAD_UP5: case EV_PAD_UP6: case EV_PAD_UP7: case EV_PAD_UP8:
        if (s->active && s->slip && s->slip_pad == ev - EV_PAD_UP1 + 1) stop_loop(s, now_ms);
        break;
    default:
        if (ev >= EV_PAD1 && ev <= EV_PAD8) pad_press(s, ev - EV_PAD1 + 1, page2, q, pos_ms, now_ms, t);
        break;
    }
}

/* A stored loop that contains pos (a loop the presses did not announce). */
static const cue_entry *stored_around(const track_data *t, double pos)
{
    for (int i = 0; i < t->ncue; i++) {
        const cue_entry *c = &t->cue[i];
        if (c->type == 2 && c->end_ms > c->start_ms && pos >= c->start_ms - WRAP_TOL_MS &&
            pos <= c->end_ms + WRAP_TOL_MS)
            return c;
    }
    return NULL;
}

/* The loop moved by delta (a beat jump during the window): start and the file end shift with it. */
static void shift_loop(loop_sm *s, double delta)
{
    s->start_ms += delta;
    if (s->end_fixed) s->end_ms += delta;
    s->jump_armed = 0;
    s->w_ok = 0;
    remember(s);
}

static void observe_active(loop_sm *s, double pos, int playing, uint32_t now, double d, double expect,
                           int bwd, int fwd, int moving, const track_data *t)
{
    double end = loop_end(s, t);
    double l_ms = end - s->start_ms;

    if (s->reloop_wait) {
        /* RELOOP from outside: nothing to judge until the head is back in the loop or the wait ends */
        if (tdiff(now, s->reloop_deadline) > 0 || (pos >= s->start_ms - WRAP_TOL_MS && pos <= end + WRAP_TOL_MS))
            s->reloop_wait = 0;
        else
            return;
    }

    if (s->slip) {
        /* the head jumps forward to the shadow when the pad is released */
        if (moving && fwd) {
            stop_loop(s, now);
            return;
        }
        if (!s->confirmed) { /* the length is not known yet: the first wrap gives it */
            if (bwd && moving && pos >= s->start_ms - WRAP_TOL_MS && pos <= s->start_ms + WRAP_TOL_MS + MAX_ELAPSED_MS) {
                double len_obs = expect - d;
                double len = snap_len(bp(t, pos + len_obs) - bp(t, pos));
                if (len >= LEN_MIN) s->len_beats = len;
                s->end_fixed = 0;
                s->confirmed = 1;
                remember(s);
            }
            return;
        }
    }

    /* a beat jump moves the loop: shift it, never exit through the region rule */
    if (s->jump_armed && (bwd || fwd)) {
        int is_wrap = bwd && fabs((expect - d) - l_ms) <= WRAP_TOL_MS && fabs(pos - s->start_ms) <= WRAP_TOL_MS * 2;
        if (!is_wrap) {
            shift_loop(s, d - expect);
            return;
        }
    }

    if (bwd && moving) {
        double len_obs = expect - d; /* from - to: the loop length if this is a wrap */
        double from = pos + len_obs;
        int near_start = pos >= s->start_ms - WRAP_TOL_MS && pos <= s->start_ms + WRAP_TOL_MS + MAX_ELAPSED_MS;
        int consistent = fabs(len_obs - l_ms) <= WRAP_TOL_MS;
        if (near_start || !s->confirmed) {
            if (s->pend_ok && near_start && !consistent &&
                (tdiff(now, s->pend_deadline) <= 0 ||
                 fabs(len_obs - (b2ms(t, bp(t, s->start_ms) + s->pend_len) - s->start_ms)) <= WRAP_TOL_MS)) {
                s->len_beats = s->pend_len; /* the deck did halve it */
                s->end_fixed = 0;
                s->pend_ok = 0;
                s->confirmed = 1;
                remember(s);
                return;
            }
            if (near_start && consistent) {
                s->confirmed = 1;
                /* a parked halving survives one wrap at the old length (the deck's wrap at the old
                 * end); a second one proves the deck ignored the press */
                if (s->pend_ok && ++s->pend_old_wraps >= 2) s->pend_ok = 0;
                return;
            }
            int near_end = from >= end - WRAP_TOL_MS && from <= end + WRAP_TOL_MS + MAX_ELAPSED_MS;
            if (!s->confirmed && near_end) {
                /* the first wrap corrects start and length: it left from the end, so it is the
                 * deck's own loop, not a jump */
                s->start_ms = pos;
                s->len_beats = snap_len(bp(t, pos + len_obs) - bp(t, pos));
                s->end_fixed = 0;
                s->confirmed = 1;
                remember(s);
                return;
            }
        }
    }

    if (playing) { /* the exit fallback (the press was missed) */
        double beat = beat_ms_at(t, s->start_ms);
        if (pos > end + EXIT_AFTER_END_BEATS * beat || pos < s->start_ms - EXIT_OUTSIDE_BEATS * beat ||
            pos > end + EXIT_OUTSIDE_BEATS * beat)
            stop_loop(s, now);
    }
}

static void observe_idle(loop_sm *s, double pos, int led_active, uint32_t now, double d, double expect,
                         int bwd, int fwd, int moving, const track_data *t)
{
    if (moving && !bwd && !fwd) {
        /* an Active Loop starts when the head plays across its start */
        for (int i = 0; i < t->ncue; i++) {
            const cue_entry *c = &t->cue[i];
            if (c->list == 0 && c->type == 2 && c->status == 4 && c->end_ms > c->start_ms &&
                s->prev_pos < c->start_ms && c->start_ms <= pos) {
                start_from_cue(s, t, c, 1, now);
                return;
            }
        }
    }
    if (moving && bwd) {
        double len_obs = expect - d;
        int led_ok = led_active && !(s->led_block && tdiff(now, s->led_block_until) < 0);
        double r = s->rate > 0 ? s->rate : 1.0;
        int pair = s->w_ok && fabs(pos - s->w_to) <= WRAP_TOL_MS && fabs(len_obs - s->w_len) <= WRAP_TOL_MS &&
                   fabs((double)tdiff(now, s->w_now) * r - len_obs) <= WRAP_TOL_MS;
        s->w_count = pair ? s->w_count + 1 : 1;
        s->w_ok = 1;
        s->w_to = pos;
        s->w_len = len_obs;
        s->w_now = now;
        /* with a working loop light only the light decides; without one, several equal wraps */
        int enough = s->led_ever ? led_ok : s->w_count >= WRAP_NEEDED;
        if (enough && bp(t, pos + len_obs) - bp(t, pos) >= WRAP_MIN_BEATS) {
            double len = snap_len(bp(t, pos + len_obs) - bp(t, pos));
            start_loop(s, pos, len, 0, 0, 1, now);
        }
        return;
    }
    if (fwd || bwd) s->w_ok = 0;
}

void loop_observe(loop_sm *s, double pos_ms, int playing, int led_active, uint32_t now_ms,
                  const track_data *t)
{
    if (led_active) s->led_ever = 1;
    if (s->jump_armed && tdiff(now_ms, s->jump_deadline) > 0) s->jump_armed = 0;

    if (grid_ok(t) && s->have_prev) {
        double elapsed = tdiff(now_ms, s->prev_now);
        if (elapsed < 0) elapsed = 0;
        if (elapsed > MAX_ELAPSED_MS) elapsed = MAX_ELAPSED_MS;
        int moving = playing && s->prev_playing;
        double expect = moving ? elapsed : 0.0;
        double d = pos_ms - s->prev_pos;
        int bwd = d < -(double)JUMP_MS;
        int fwd = (d - expect) > (double)JUMP_MS;
        if (moving && !bwd && !fwd && elapsed > 0) {
            double r = d / elapsed;
            if (r < 0) r = 0;
            if (r > 3) r = 3;
            s->rate = 0.9 * (s->rate > 0 ? s->rate : 1.0) + 0.1 * r;
        }
        if (s->active) {
            observe_active(s, pos_ms, playing, now_ms, d, expect, bwd, fwd, moving, t);
        } else {
            observe_idle(s, pos_ms, led_active, now_ms, d, expect, bwd, fwd, moving, t);
        }
    }

    if (grid_ok(t)) {
        if (s->active) {
            /* led_active is already held 600 ms by the reader: when it drops (and the light had
             * time to follow the press) the loop ended without us seeing the press */
            if (s->led_ever && !led_active && tdiff(now_ms, s->led_last) > LED_START_GRACE_MS)
                stop_loop(s, now_ms);
        } else if (led_active && !(s->led_block && tdiff(now_ms, s->led_block_until) < 0)) {
            /* the light says a loop runs but no press was seen: a stored or remembered loop */
            const cue_entry *c = stored_around(t, pos_ms);
            if (c) {
                start_from_cue(s, t, c, 1, now_ms);
            } else if (s->mem_ok) {
                double e = s->mem_end_fixed ? s->mem_end : b2ms(t, bp(t, s->mem_start) + s->mem_len);
                if (pos_ms >= s->mem_start - WRAP_TOL_MS && pos_ms <= e + WRAP_TOL_MS)
                    start_loop(s, s->mem_start, s->mem_len, s->mem_end_fixed, s->mem_end, 0, now_ms);
            }
        }
    }

    s->prev_pos = pos_ms;
    s->prev_now = now_ms;
    s->prev_playing = playing;
    s->have_prev = 1;
}
