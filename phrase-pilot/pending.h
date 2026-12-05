/* SPDX-License-Identifier: GPL-3.0-only
 *
 * pending: the per-deck pending-action engine. Pure: no globals and no core calls. From a press, the world and the
 * clock it decides what to request, what to cancel and what the deck's label says. phrase-jump.c owns the state, makes
 * the dj_request / dj_cancel calls and shows the label (design §5, §7; decisions D5-D7, D13, D16, D20, D22, D23).
 */
#ifndef PJ_PENDING_H
#define PJ_PENDING_H

#include <stdint.h>

#include "deckstart.h"
#include "jump.h"
#include "label.h"
#include "phrase.h"
#include "track.h"

enum { PA_NONE, PA_TS, PA_REPEAT, PA_SKIP, PA_START, PA_CUE };
enum { PB_TS_NEXT, PB_TS_PREV, PB_S_FWD, PB_S_BACK };
enum { PR_NONE, PR_NOW, PR_AT, PR_START, PR_PARK }; /* PR_PARK: out.r is the paused parking jump, sent at once */
enum { CUE_PARKING = 1, CUE_PARKED };
enum { PD_EMPTY, PD_WAIT, PD_NOANALYSIS, PD_OK };

typedef struct {
    int data;                         /* PD_* */
    const track_data *td; const phrase_run *runs; int nruns;
    double p;                         /* 1-based beat position now */
    double bpm;                       /* live */
    int playing, looping, jump_state; /* jump_state: DJ_OFF_*; playing = the deck's flag (moved in the last 250 ms) */
    int standing;                     /* F1: the flag reads 1 but the deck stands still (the UI's motion state). Only a press looks at it:
                                       * a standing deck takes the paused branch. The cancel rules keep using the flag. */
    int start_state;                  /* DS_OFF_*: why a start with the phrase is unavailable */
    int hot_state;                    /* HC_OFF_*: the cue facade the armed cue's pad call needs (design §3.11); 0 = there */
    double loop_start, loop_len;      /* the loop in beats while looping and known; loop_len 0 = not known */
    uint32_t cid;
    uint32_t last_call_ms; int has_call; /* the deck's last firmware call, from any request (D20) */
} pa_deck;
typedef struct {
    pa_deck d[PJ_DECKS];
    int master[PJ_DECKS];             /* D13 */
    int quantize;
    uint32_t now_ms;                  /* UI clock */
} pa_world;
typedef struct {
    int kind;                         /* PA_* */
    double at, target;                /* the bar or phrase-end beat the jump happens at; the landing beat */
    int step;                         /* PA_TS: signed phrase steps from the default target (D5); 0 = the default */
    int dir0;                         /* PA_TS: the direction of the first press (PB_TS_NEXT / PB_TS_PREV) */
    int ix0;                          /* PA_TS: the run index of the default target; the target run is ix0 + step */
    int q;                            /* the QUANTIZE state the request was timed for */
    uint32_t seq;                     /* deckjump request, 0 = none */
    int fired;                        /* the call was started (pa_fired), the verdict not in yet */
    uint32_t fired_ms;
    double p_last; uint32_t t_last;   /* the deviation check */
    uint32_t cid; int playing;
    /* PA_START: at = the playing deck's phrase change, target = the paused deck's target (beats). seq is the deckstart
     * request number. The playing deck is watched like the paused one: it must keep playing where it plays. */
    int settle;                       /* PA_START made on a standing deck (flag 1, no motion): the flag falls to 0 by itself within 250 ms */
    int ref; uint32_t ref_cid;
    double ref_p_last; uint32_t ref_t_last;
    /* PA_CUE (at = the deck's own beat at the event, target = the cue's beat; ref, ref_cid, ref_p_last, ref_t_last as for PA_START) */
    int pad;                          /* 0..7 (A..H) */
    int cue_paused;                   /* 1: park, then start (seq = deckstart's); 0: a timed jump (seq = deckjump's) */
    double cue_s;                     /* the cue itself (track s): the pad call lands there (design §3.11) */
    int park; uint32_t park_seq;      /* CUE_PARKING / CUE_PARKED; the parking jump's request number */
    int ev_kind; double ev_beat;      /* the event the slot is planned for (CE_*, the ref's beat) */
    uint32_t ev_due_ms;               /* when that event is due (UI clock), as last planned: which wrap of a loop, and whether it passed on time */
    int noop;                         /* unused since 3.11 (a playing cue on its own beat still gets its pad call); always 0 */
    pj_label lab;                     /* what the label shows while pending */
} pa_slot;
typedef struct { pa_slot s[PJ_DECKS]; double latency_s, hot_latency_s; } pa_state;
typedef struct {
    uint32_t cancel_seq;              /* nonzero: dj_cancel(deck, cancel_seq) before anything else ... */
    int cancel_ds;                    /* ... or ds_cancel, when the request being withdrawn is a start's */
    int req;                          /* PR_* */
    jump_req r;                       /* PR_NOW / PR_AT: built here; the glue adds the expect fields */
    ds_req ds;                        /* PR_START: the request for deckstart */
    int label;                        /* 1: set the deck's label to lab with hold_ms */
    pj_label lab; int hold_ms;        /* hold_ms 0 = while pending */
} pa_out;

void pa_init(pa_state *s);
/* The start latency the next start is planned with (seconds; ds_latency_ms() / 1000). */
void pa_set_latency(pa_state *s, double latency_s);
/* The pad start latency an armed cue on a paused deck is planned with (seconds; ds_hot_latency_ms() / 1000). */
void pa_set_hot_latency(pa_state *s, double latency_s);
void pa_press(pa_state *s, int deck, int press, const pa_world *w, pa_out *out);
void pa_tick(pa_state *s, int deck, const pa_world *w, pa_out *out);
void pa_sent(pa_state *s, int deck, uint32_t seq);               /* dj_request's answer for out.r; 0 = refused */
void pa_fired(pa_state *s, int deck, uint32_t seq, uint32_t now_ms, pa_out *out);
/* The worker's verdict ev (DJ_EV_*) on request seq. called says whether the worker made that request's call
 * (dj_fired_seq == seq when the verdict was taken): a DROP without a call says Cancelled even when the slot was marked
 * fired (1.0.2, review F11: a cancel can find the request claimed by a worker that then drops it). */
void pa_verdict(pa_state *s, int deck, uint32_t seq, int ev, int called, pa_out *out);
/* The same for a start (PA_START slots only; pa_fired and pa_verdict leave those alone, so a jump's number and a
 * start's number of one deck can never be mistaken for each other). ev is DS_EV_*: PASS says nothing; MISS "Start
 * missed"; WRONG "Not available"; LATE and a DROP with no call "Cancelled". The slot is freed by any verdict. */
void pa_start_fired(pa_state *s, int deck, uint32_t seq, uint32_t now_ms, pa_out *out);
void pa_start_verdict(pa_state *s, int deck, uint32_t seq, int ev, int called, pa_out *out); /* called: ds_fired_seq == seq */
/* The worker's verdict on a request that has no slot (a paused jump goes out at once, PR_NOW): a miss or a failure
 * has its label, any other verdict says nothing. */
void pa_immediate_verdict(int ev, pa_out *out);
/* SHIFT + pad `pad` on a deck: arm the hot cue (design 3). cue_known / cue_ms: the pad's position (cuemap). Refuses with a
 * label, replaces another pending action, disarms the same pad armed already; a fired slot is left alone (D22). */
void pa_arm(pa_state *s, int deck, int pad, int cue_known, double cue_ms, uint32_t chip, const pa_world *w, pa_out *out);
void pa_park_sent(pa_state *s, int deck, uint32_t seq);   /* the parking jump's request number (> 0) */
void pa_park_verdict(pa_state *s, int deck, uint32_t seq, int ev, int called, pa_out *out);
void pa_cancel(pa_state *s, int deck, pa_out *out);              /* side switch, mod off */

#endif
