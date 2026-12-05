/* SPDX-License-Identifier: GPL-3.0-only
 *
 * status_page: paints the Status page (Mod Menu > Phrase Jump > Status) from a snapshot phrase-jump.c
 * fills. The page is text only: the index and the libraries, then per deck what the reader found, what the
 * phrase math sees (live) and what the jump is doing. UI thread (it is a screen's on_draw).
 */
#ifndef PJ_STATUS_PAGE_H
#define PJ_STATUS_PAGE_H

#include <stdint.h>

#include "azmod-mod.h"
#include "deck_view.h"
#include "jump.h"

/* the reader's answer for a deck, and how it found the track */
enum { ST_NONE, ST_WAIT, ST_OK, ST_NOFILE, ST_SAME_NAME, ST_BADGRID, ST_NOPHRASE };
enum { VIA_NONE, VIA_LIBRARY, VIA_FILE_NAME };
/* the check of a deck's last jump: the worker's verdict on that very request */
enum { LJ_CHECKING, LJ_OK, LJ_MISSED, LJ_FAILED, LJ_UNCHECKED }; /* UNCHECKED: it ended without a verdict */

/* the label's layout line: what the deck view shows labels in, or why it shows none */
enum { SL_TWO, SL_FOUR, SL_OFF_TAP, SL_OFF_THEME, SL_OFF_ROW };

typedef struct {
    int label_mode;                  /* SL_* */
    int scanning, roots, files, entries, unreadable, index_ms;
    int lib_n[2], lib_ms[2]; /* -2 not read yet, -1 no library, else tracks */
    int start_off;                   /* starting with the phrase is off: a start moved another deck */
    double start_last_ms;            /* the last measured start latency, -1 = none yet */
    double start_med_ms;             /* the median the next start is timed with (the default until one is measured) */
    int cue_on;                      /* the armed cue is on: the line of the pad starts is shown (design §3.11) */
    double cue_last_ms, cue_med_ms;  /* the same for the pad starts: the last measured one (-1 none yet) and the median */
} status_index;

typedef struct {
    int state, via, ms, nbeats, nphr; /* the reader's answer for the track now loaded (ST_*, VIA_*) */
    unsigned cid;                     /* what the reader was asked for */
    char file[128];
    int have;                         /* its data are in use */
    deck_view view;
    int is_end;                       /* the count is to the track's end */
    int slip;                         /* the loop is a slip loop (view.looping without view.loop_mod) */
    double bpm;                       /* deck_info, also for a deck without track data */
    int playing;
    int jump_state;                   /* DJ_OFF_*: why jumping is unavailable, or DJ_OFF_NONE */
    int lj_valid, lj_next;            /* the last jump: it is one; 1 = to the next phrase, 0 = to the phrase start */
    int lj_result;                    /* LJ_* */
    double lj_delta;                  /* beats, signed */
    long lj_age_ms;
    int lj_cue;                       /* the last jump was an armed cue's (the line says "cue") */
    int cue_pad, cue_ref, cue_loop, cue_count; /* an armed cue (waiting): its pad (-1 = none), the ref deck, the event is a loop end, the beats to it */
    char cue_last[40];                /* the last cue result in words ("" = none) */
    long cue_last_age_ms;
} status_deck;

void status_paint(const az_core_v1 *C, az_draw *d, az_rect a, const status_index *ix,
                  const status_deck dk[PJ_DECKS]);

#endif
