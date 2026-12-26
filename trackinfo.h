/* SPDX-License-Identifier: GPL-3.0-only
 *
 * trackinfo: is the deck program's TRACK INFO panel (the "i" at the top right of the WAVEFORM screen) up?
 * A mod hides what it draws over the waveform screen while it is, because the panel opens under the mod's
 * surfaces. Firmware 2.00 and 2.01 only (one EP147, tag TI_FW_TAG); on any other firmware the caller does not
 * use it and draws as before.
 *
 * Read-only. Every read goes through the caller's read function: pread on /proc/self/mem in the real thing,
 * so an address that went bad reads as an error, never a fault. It never writes memory and calls no code of
 * the deck program. The reads run on a thread of the mod's own (ti_watch_run, started with thread_start): the
 * SDK keeps file reads, this pread too, off the UI thread. tick reads the answer, one word (ti_watch_get).
 *
 * What EP147 does (seen in the emulator, 2026-12-06): it keeps the panel as one gui::LinkInfoWidget, a child
 * of the waveform view, for the whole run, in 2 DECK and 4 DECK alike, and opens and closes it by its visible
 * flag (the core's Phase Meter reads the same flag). Leaving WAVEFORM closes it and detaches the waveform view.
 * The path to it: juce::Desktop::instance > desktopComponents[0] (the main window, the only one with a peer)
 * > the view manager > the current view (the waveform view on WAVEFORM) > the widget, its 14th child.
 */
#ifndef PJ_TRACKINFO_H
#define PJ_TRACKINFO_H

#include <stddef.h>
#include <stdint.h>

#define TI_FW_TAG        "ep147-9e9454e357389ece" /* firmware 2.00 and 2.01 (EP147 md5 8daa1de5...) */
#define TI_DESKTOP_PTR   0x4044c48u /* juce::Desktop::instance (getInstance at 0x25da9f0) */
#define TI_DESK_COMPS    0x68       /* Desktop: Array<Component*> desktopComponents: elements; count at +0x10 */
#define TI_LINKINFO_VT   0x3084a68u /* gui::LinkInfoWidget's vtable (the core's EP_2cd4b28 on this build) */
#define TI_C_PARENT      0x18       /* juce::Component: parentComponent */
#define TI_C_KIDS        0x40       /* childComponentList: elements; count at TI_C_NKIDS */
#define TI_C_NKIDS       0x50
#define TI_C_FLAGS       0xc0       /* bit 0: has a peer (on the desktop), bit 1: visible */
#define TI_F_PEER        1u
#define TI_F_VISIBLE     2u
#define TI_FIND_DEPTH    3          /* a top window's descendants this deep (the widget is at 3) */
#define TI_FIND_NODES    256        /* the most components one find reads */
#define TI_FIND_KIDS     64         /* the most children of one component it looks at */
#define TI_FIND_TOPS     8          /* the most top windows */
#define TI_FIND_EVERY_MS 1000       /* a find that came back empty waits this long before the next */
#define TI_WATCH_MS      50         /* the watcher asks this often: the label steps aside within about 50 ms */

enum { TI_UNKNOWN = -1, TI_CLOSED = 0, TI_OPEN = 1 };

/* reads n bytes at addr; 0 = ok, -1 = unreadable. Tests pass a fake. */
typedef int (*ti_read_fn)(void *ctx, uintptr_t addr, void *buf, size_t n);

typedef struct {
    ti_read_fn rd;
    void *ctx;
    uintptr_t w;       /* the panel's widget once found, checked at every use */
    long next_find;    /* the earliest time of the next find */
    int finds;         /* finds made (for the log and the tests) */
} ti_state;

/* 1 when tag is the firmware these addresses are for. NULL = 0. */
int ti_fw_ok(const char *tag);
/* rd may be NULL: then ti_poll always says TI_UNKNOWN. */
void ti_init(ti_state *s, ti_read_fn rd, void *ctx);
/* TI_OPEN: the panel is on screen. TI_CLOSED: it is not (hidden, or its view is not showing). TI_UNKNOWN: the widget
 * was not found or did not read back as one; the caller then draws as it would without this module. Finds the
 * widget when it has none (a bounded read of at most TI_FIND_NODES components, at most once per TI_FIND_EVERY_MS
 * unless the one it had stopped being the widget); otherwise about 10 small reads. */
int ti_poll(ti_state *s, long now_ms);

/* The real reader: ti_open_mem opens /proc/self/mem read-only (-1 where there is none); ti_mem_read reads through
 * the descriptor that ctx points at (an int *). */
int ti_open_mem(void);
int ti_mem_read(void *ctx, uintptr_t addr, void *buf, size_t n);

/* The watcher. Its thread alone touches s; state, finds and stop are words read and written with __atomic. */
typedef struct {
    ti_state s;
    int fd;     /* /proc/self/mem (ti_watch_open), or -1 */
    int state;  /* TI_*: the last answer, TI_UNKNOWN before the first */
    int finds;  /* s.finds as of the last answer (for the log, which only tick writes) */
    int stop;   /* 1: the thread ends at its next turn (tests; on the deck it runs for the life of EP147) */
    long last;  /* when it last looked */
    long since; /* when it last looked and still saw the panel as before its last opening or closing */
    unsigned changes; /* openings and closings seen so far */
} ti_watch;

/* rd may be NULL (always TI_UNKNOWN). fd is set to -1. */
void ti_watch_init(ti_watch *w, ti_read_fn rd, void *ctx);
/* Opens /proc/self/mem and reads through it: 0, or -1 when it cannot be opened (then every answer is TI_UNKNOWN). */
int ti_watch_open(ti_watch *w);
/* One turn on the watcher's thread: ti_poll, and the answer published. Returns the answer. */
int ti_watch_step(ti_watch *w, long now_ms);
/* The thread (arg: the ti_watch): a turn every TI_WATCH_MS until ti_watch_stop. */
void *ti_watch_run(void *arg);
void ti_watch_stop(ti_watch *w);
/* Any thread: the last answer, and the finds made by then. */
int ti_watch_get(const ti_watch *w);
/* Any thread: the time (now_ms of ti_watch_step) of the last turn that still saw the panel as it
 * was before it last opened or closed: it changed after that, so a tap landing after it may have
 * met either. 0 before any change. Published before the answer, read after it. */
long ti_watch_since(const ti_watch *w);
/* Any thread: the openings and closings seen so far (a reader that missed one sees it jump by
 * two or more), and when the watcher last looked. A change's since and answer are published
 * before the count, and the count before the look's time. */
unsigned ti_watch_changes(const ti_watch *w);
long ti_watch_last(const ti_watch *w);
int ti_watch_finds(const ti_watch *w);

#endif
