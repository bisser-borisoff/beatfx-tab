/* SPDX-License-Identifier: GPL-3.0-only
 *
 * hotcue: holds each deck's CueLoopControlFacade captured by the hook (or the scan) and makes the pad call, the one a
 * hot cue pad press ends in: jump(this, kind, behaviour, slip) (armed-cue/hotcue-call/report.md, H1). An armed hot cue
 * fires through it, so a hot cue that stores a loop starts its loop (design §3.11). deckjump and deckstart call hc_take
 * and then hc_call.
 *
 * Threads: hc_captured runs on the deck program's own thread (inside the hook) or the mod's scanner thread (the scan),
 * hc_state on any thread (an atomic and read-only looks at EP147's memory), hc_take / hc_call / hc_fire on the worker
 * only (the call posts a task to the deck's audio thread: report H5 "Thread").
 */
#ifndef PJ_HOTCUE_H
#define PJ_HOTCUE_H

#include <stdint.h>

#define FW_SET_CUECTL    0x40        /* [set + 0x40] = dj_player::CueLoopControlFacade (report H1) */
#define FW_CUECTL_VT     0x2bc8128u  /* its vtable */
#define FW_CUE_JUMP      0x14261d0u  /* jump(this, CueKind, HotCueBehavior, SlipBehavior) */
#define FW_CUE_JUMP_SLOT 6           /* its slot in the vtable */
#define HC_KIND_MIN      1           /* pad A (report H5: the firmware does not bound the kind; 0 is the main CUE) */
#define HC_KIND_MAX      8           /* pad H */
#define HC_BEHAVIOUR     0           /* HOT: the deck keeps playing, also when the pads show GATE CUE (report H4) */
#define HC_SLIP          0

/* the same values as DJ_OFF_NONE / DJ_OFF_NOT_CAPTURED */
enum { HC_OFF_NONE = 0, HC_OFF_NOT_CAPTURED = 1 };

typedef void (*hc_call_fn)(void *self, uint32_t kind, uint32_t behaviour, uint32_t slip);
typedef uintptr_t (*hc_word_fn)(uintptr_t addr); /* reads one machine word of EP147's memory */

/* Resets all state. The real call is (hc_call_fn)FW_CUE_JUMP and read_word NULL (a direct read); tests pass fakes. */
void hc_init(hc_call_fn call, hc_word_fn read_word);
/* deck 0..3; anything else is ignored. Every capture replaces that deck's facade. */
void hc_captured(int deck, void *facade);
/* HC_OFF_*: NONE while the deck's facade starts with FW_CUECTL_VT and that vtable's slot FW_CUE_JUMP_SLOT holds
 * FW_CUE_JUMP. */
int hc_state(int deck);
/* Looks at deck's facade once, as hc_state does: the pointer to call through, or NULL (not valid, no call function).
 * The caller announces its call only after this, and calls through exactly this pointer (review M3). Worker thread. */
void *hc_take(int deck);
/* The pad call through a pointer hc_take returned, kind 1..8 = pad A..H, behaviour HOT, no slip. 1 = called; 0 = not
 * (kind out of range, NULL, no call function). Worker thread. */
int hc_call(void *facade, int kind);
/* hc_take then hc_call. */
int hc_fire(int deck, int kind);

#endif
