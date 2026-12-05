/* SPDX-License-Identifier: GPL-3.0-only
 *
 * startplan: the maths of "Start with the phrase" (design §5; decisions D8, D9, D13). Pure: no state, no core calls.
 * A paused deck starts so that its first grid downbeat from its next phrase start lands on the grid downbeat of the
 * playing deck's next phrase change. The paused deck's lead is the wall time from its parked position to that target
 * at its live tempo; the call is made that long plus the measured latency before the change. The start maths of the
 * old relation.c (REL_PLAY, git 3ba4c1e) with the two decks' downbeats snapped forward (a phrase that starts on a
 * pickup is aligned on its first full bar).
 */
#ifndef PJ_STARTPLAN_H
#define PJ_STARTPLAN_H

#include <stdint.h>

#include "deckstart.h"
#include "pending.h"

enum { SP_OK, SP_NO_PLAYING, SP_NO_MASTER, SP_REF_LOOP, SP_REF_NODATA, SP_LAST };
typedef struct {
    int ref;           /* the playing deck */
    double tgt_beat;   /* the paused deck's target: a grid downbeat inside its first run that starts at or after beat_snap(p) */
    double lead_s;     /* wall seconds from its position to the target, at its live tempo */
    double change_beat;/* the playing deck's phrase change: a grid downbeat inside its run */
    int count;         /* the playing deck's beats until the PLAY call */
    uint32_t chip;     /* the colour of the paused deck's target run */
    int fam;           /* its family */
} sp_plan;

/* The playing deck for a start on `deck`: the single other playing deck, else the playing deck with master[i]. Otherwise
 * -SP_NO_PLAYING (no other deck plays) or -SP_NO_MASTER (several play and none, or no playing one, is the master). */
int sp_pick_ref(const pa_world *w, int deck);
/* The plan for a start on the paused `deck` (SP_*): SP_OK, or the reason there is none. Refusals:
 *   SP_NO_PLAYING, SP_NO_MASTER: from sp_pick_ref;
 *   SP_REF_LOOP: the playing deck is in a loop;
 *   SP_REF_NODATA: the playing deck has no usable phrase data or grid, or the change has no grid downbeat in its run;
 *   SP_LAST: the paused deck has no phrase start at or after its position (with a downbeat), or the playing deck no
 *            change that is far enough ahead. */
int sp_plan_make(const pa_world *w, int deck, double latency_s, sp_plan *out);
/* The playing deck's beats until the call, from the world as it is now: change - p - (lead + latency) * bpm / 60 in the
 * playing deck's beats, rounded up (count_beats). 0 when it cannot be worked out. */
int sp_count(const pa_world *w, int deck, const sp_plan *pl, double latency_s);
/* The worker's request for the plan (ds_req without seq). 1 = filled, 0 = the grid does not give the numbers. */
int sp_make_req(const pa_world *w, int deck, const sp_plan *pl, ds_req *out);

/* The helpers cueplan.c shares (they were static first_downbeat, spb_at, wall_to and usable_deck). */
int sp_usable_deck(const pa_deck *d);                         /* phrase data, grid and a live tempo are there */
int sp_first_downbeat(const pa_deck *d, int run);             /* the first grid downbeat of the run, 0 when it has none */
double sp_spb_at(const pa_deck *d, double beat);              /* grid seconds per beat at the beat */
double sp_wall_to(const pa_deck *d, double beat, double spb); /* wall seconds from the deck's position to the beat, at its live tempo */

#endif
