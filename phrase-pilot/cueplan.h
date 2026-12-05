/* SPDX-License-Identifier: GPL-3.0-only
 *
 * cueplan: the maths of the armed hot cue (design §3). Pure: no state, no core calls. The reference deck, its event (a
 * phrase change or the end of its loop), the cue's beat, the waiting deck's own beat at the event, and the start request.
 */
#ifndef PJ_CUEPLAN_H
#define PJ_CUEPLAN_H

#include <stdint.h>

#include "deckstart.h"
#include "pending.h"
#include "startplan.h"

/* the CP_* values equal the SP_* ones; CP_MOVED is cp_event_keep's own */
enum { CP_OK, CP_NO_PLAYING, CP_NO_MASTER, CP_REF_LOOP, CP_REF_NODATA, CP_LAST, CP_MOVED };
enum { CE_PHRASE, CE_LOOP_END };
typedef struct {
    int ref, kind;
    double ref_beat;            /* the ref's event beat: a phrase change's first downbeat, or its loop end */
    int turns;                  /* CE_LOOP_END: wraps before it (0 = the coming loop end) */
    double wall_s;              /* wall seconds from now to the event */
    double ref_at_s, ref_spb_s; /* the event in the ref's track seconds, and grid s/beat there */
    int count;                  /* the ref's beats to the event, count_beats */
} cp_event;

/* sp_pick_ref; a playing (not standing) deck without one is its own ref. Else -CP_NO_PLAYING / -CP_NO_MASTER. */
int cp_pick_ref(const pa_world *w, int deck);
/* The ref's event (CP_*): its next phrase change whose first downbeat is at or after min_beat and at least need_s wall
 * seconds ahead (CE_PHRASE), or, while it loops, the loop end that is at least need_s ahead (CE_LOOP_END; min_beat is
 * ignored). CP_REF_LOOP: the loop is not known or needs more than CP_LOOP_MAX_TURNS wraps. CP_REF_NODATA: the ref has no
 * usable data or the change has no downbeat. CP_LAST: no change is far enough ahead. */
int cp_event_make(const pa_world *w, int ref, double min_beat, double need_s, cp_event *out);
/* The event planned before as (kind, beat), due in about due_s wall seconds (the last plan's wall_s less the time since), as
 * it stands now: CE_PHRASE the same beat, CE_LOOP_END the wrap of the same loop nearest due_s (turns -1: the one just
 * passed). wall_s < 0 once it has passed. CP_MOVED: the ref entered or left a loop, its loop end changed, or the event
 * passed while it was still more than PA_DEV_BEATS of the ref's beats away (the ref jumped over it). Else as cp_event_make. */
int cp_event_keep(const pa_world *w, int ref, int kind, double beat, double due_s, cp_event *out);
double cp_cue_beat(const track_data *td, double cue_ms);  /* the nearest whole beat, clamped to [1, nbeats]; 0 = not finite */
double cp_own_beat(const pa_deck *d, double wall_s, double prev); /* the deck's nearest whole beat at now + wall_s */
int cp_make_ds(const pa_world *w, int deck, const cp_event *ev, double tgt_beat, ds_req *out); /* 1 = filled */

#endif
