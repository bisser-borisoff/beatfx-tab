/* SPDX-License-Identifier: GPL-3.0-only
 *
 * phrase-jump: with the option on, the TRACK SEARCH buttons jump (the main function): back = start of this phrase,
 * forward = start of the next one, on every screen. Each deck's own number of beats to the next phrase (rekordbox's PSSI
 * phrase analysis, one phrase per PSSI entry, and the PQTZ beat grid, read from the stick) is calculated whenever that
 * deck's own data is ready, also while it is stopped, and the jump decision needs it. The only thing the mod draws
 * outside its Mod Menu page is a small label on the deck's waveform (label.h). A jump is the deck program's own beat-jump
 * function, called with an object captured by one hook (deckjump.c). The Status page shows, live, what each
 * deck looks like to the phrase math and to the jump. This file joins the modules: anlz/anlz_index/track (the
 * files), phrase and jump (the numbers), erp/loopsm (the loop state from the buttons), tsearch (the TRACK
 * SEARCH takeover), deckjump (the deck objects and the calls) and unitscan (their fallback).
 *
 * Threads, and what they share:
 *   - the UI thread runs tick(): it notices a new track on any of the four decks and asks the reader for
 *     it, reads the decks, runs the loop state machines and the phrase math of each deck. Every jump
 *     request is built here (a TRACK SEARCH edge that tick takes from the filter goes to pending.c, whose answer
 *     apply_out carries out) and goes through dj_request; a playing deck's jump waits for its bar there. The Mod Menu page and the row callbacks run here too. Everything it owns is a plain
 *     static (s_*) that no other thread touches.
 *   - the bus threads run the two ERP_IN frame filters and on_frame (ERP_LED). They write only
 *     atomics: the RAW filter turns button edges into events in the lock-free ring of erp.c (its
 *     only consumer is tick) and keeps its own erp_side state; the TRACK SEARCH filter (the only one that edits
 *     a frame) calls ts_filter and stores the press edges; on_frame copies the LED frame into a seqlock of
 *     atomic words that tick reads. None of them blocks.
 *   - the overlay thread runs on_label_paint (four label surfaces, one per deck): it copies that deck's fitted label and
 *     row under g_mu and paints from the copy. The touch filter (any thread, pass-only) stores the last tap on the
 *     view buttons in an atomic; tick reads it (label.h, D1).
 *   - the mod's own reader thread does every read of the sticks: the index of .DAT files, the
 *     library (lib_tracks) and each track's PQTZ and PSSI (track_load).
 *   - the mod's own worker thread (every ms) reads the four decks' positions from deck_info, makes the queued beat-jump
 *     calls and the self-check (dj_work) and shows the jump banners. It never blocks for long: a queued call
 *     older than REQ_MAX_AGE_MS is dropped. It calls no UI service but banner.
 *   - the mod's own scan thread reads the deck program's memory for the deck objects the hook missed, when the
 *     worker raises a flag. It is a long job (one scan at a time). Its log lines go through the queue.
 *   (three of the four threads a mod may have)
 *   - EP147's own thread runs the hook of the facade-set builder: it calls the original, then dj_captured.
 * g_mu guards g_want, g_res (the reader's answers, with a full track_data each), g_stats and the queue of log lines. It is held only to copy, never across a
 * read of a stick or a draw. C->log is called by the UI thread only: the other threads queue their lines
 * (rlog) and tick writes them (flush_log).
 *
 * It reads the sticks (read-only) and the deck program's memory (read-only, the fallback scan), and writes
 * nothing: no file, no network, no EP147 memory. How a track finds its .DAT is in anlz_index.h.
 */
#include <dirent.h>
#include <math.h>
#include <pthread.h>
#include <stdarg.h>
#include <stdatomic.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>
#if defined(__linux__)
#include <sys/syscall.h>
#endif

#include "anlz.h"
#include "anlz_index.h"
#include "armpress.h"
#include "azmod-mod.h"
#include "cuemap.h"
#include "cueplan.h"
#include "deck_view.h"
#include "deckjump.h"
#include "deckstart.h"
#include "erp.h"
#include "hotcue.h"
#include "jump.h"
#include "label.h"
#include "loopsm.h"
#include "menupage.h"
#include "motion.h"
#include "pending.h"
#include "startplan.h"
#include "phrase.h"
#include "status_page.h"
#include "track.h"
#include "tsearch.h"
#include "tunables.h"
#include "unitscan.h"
#include "trackinfo.h"

#define MOD_ID "phrase-pilot" /* Phrase Pilot since 1.1.0 (was phrase-jump); the source file keeps its name */
#define SIDES 2             /* the left and the right side of the deck: the buttons and lights come per side */
#define DECKS PJ_DECKS      /* decks 1..4: everything about a track and a jump is per deck */
#define RETITLE_MS 2000     /* a miss by file name looks at the name again after this */
#define RETITLE_TRIES 5     /* ... this many times */
#define RESCAN_MS 30000     /* a stick whose export changed is read again at most this often */
#define PAGE_REFRESH_MS 250 /* the Status page repaints this often while open */
#define PAGE_ALIVE_MS 700   /* ... and is taken as closed when it has not drawn for this long */
#ifdef PC_TEST
extern char pc_test_media[]; /* tests only: the folder of the fake sticks, set before init */
#define MEDIA pc_test_media
#else
#ifndef PC_MEDIA
#define PC_MEDIA "/media/usb" /* where the deck mounts USB sticks (the core's SDK_LIB_MEDIA) */
#endif
#define MEDIA PC_MEDIA
#endif

static const az_core_v1 *C;

/* ---- what the threads share, under g_mu ---------------------------------------------------- */


struct want {             /* UI -> reader */
    int seq;
    int loaded;           /* 1 = a track is loaded */
    uint32_t cid;         /* deck_info's content id, 0 = unknown */
    char title[128];      /* deck_info's title */
    char file[128];       /* deck_title: the file name without extension when the core knows it */
};
struct result {           /* reader -> UI */
    int seq;              /* the want it answers */
    int gen;              /* counts the reader's writes: a second answer to the same want is new */
    int state;            /* ST_* */
    int via;              /* VIA_* */
    int ms;               /* from the request to the answer */
    int nruns;            /* phrase runs (ST_OK) */
    phrase_run runs[TRACK_MAX_PHRASES];
    track_data td;        /* the whole track (ST_OK) */
};
struct stats {
    int scanning, roots, files, entries, unreadable, index_ms;
    int lib_n[2], lib_ms[2]; /* -2 not read yet, -1 no library, else tracks */
};

static pthread_mutex_t g_mu = PTHREAD_MUTEX_INITIALIZER;
static struct want g_want[DECKS];
static struct result g_res[DECKS];
static struct stats g_stats = { 1, 0, 0, 0, 0, 0, { -2, -2 }, { 0, 0 } };
struct cue_res {          /* reader -> UI: the hot cues of a deck's track, read again (1.1.0) */
    int seq;              /* the want it answers */
    int gen;
    int ok;
    uint8_t hot;
    uint32_t hot_ms[8];
};
static struct cue_res g_cue_res[DECKS]; /* under g_mu */
static atomic_uint g_cue_ask[DECKS];    /* tick -> reader: counts the asks for a re-read of the deck's hot cues */
static atomic_int g_fresh;   /* reader -> tick: the page has something new, or log lines wait */
static atomic_int g_rescan;  /* page -> reader: index the sticks again */
static atomic_int g_hold;    /* tick -> reader: EP147 is loading a track, leave the stick to it */
static atomic_int g_stop;    /* init -> reader: init failed after the reader started; end now */
static atomic_int g_go;      /* init -> reader: init succeeded (set last); the reader reads no stick before it (1.0.2, review F12) */
static atomic_int g_load_gen[DECKS]; /* on_deck -> worker: counts loads and ejects, so dj_work sees a new track with the same id */

static long now_ms(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (long)ts.tv_sec * 1000 + ts.tv_nsec / 1000000;
}

/* ---- log lines from the reader, written by tick ----------------------------------------------
 * Only the UI thread calls C->log once the reader runs: the SDK's harness counts log lines
 * without a lock, so two threads logging at once is a race there. */

#define LOGQ 8
static char g_logq[LOGQ][160]; /* under g_mu */
static int g_logq_n, g_logq_dropped;

static void rlog(const char *fmt, ...) __attribute__((format(printf, 1, 2)));
static void rlog(const char *fmt, ...)
{
    char line[160];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(line, sizeof line, fmt, ap);
    va_end(ap);
    pthread_mutex_lock(&g_mu);
    if (g_logq_n < LOGQ) memcpy(g_logq[g_logq_n++], line, sizeof line);
    else g_logq_dropped++;
    pthread_mutex_unlock(&g_mu);
    atomic_store(&g_fresh, 1); /* tick writes it */
}

static void flush_log(void)
{
    char lines[LOGQ][160];
    int n, dropped;
    pthread_mutex_lock(&g_mu);
    n = g_logq_n;
    dropped = g_logq_dropped;
    memcpy(lines, g_logq, sizeof lines[0] * (size_t)n);
    g_logq_n = g_logq_dropped = 0;
    pthread_mutex_unlock(&g_mu);
    for (int i = 0; i < n; i++) C->log(MOD_ID, "%s", lines[i]);
    if (dropped) C->log(MOD_ID, "(%d more lines dropped)", dropped);
}

/* ---- the reader thread: every read of a stick happens here ---------------------------------- */

/* The reader's own clock, in ms, for its timings and rescan limits. It reads the kernel's clock
 * directly: the SDK's test harness replaces clock_gettime with a simulated clock that only the
 * UI thread may read, and on the deck both are the same monotonic clock. */
static long reader_ms(void)
{
#if defined(__linux__)
    struct timespec ts;
    if (syscall(SYS_clock_gettime, CLOCK_MONOTONIC, &ts) != 0) return 0;
    return (long)ts.tv_sec * 1000 + ts.tv_nsec / 1000000;
#elif defined(__APPLE__)
    return (long)(clock_gettime_nsec_np(CLOCK_UPTIME_RAW) / 1000000);
#else
#error "reader_ms: no clock for this system"
#endif
}

static anlz_index X;
struct lib_track {
    uint32_t cid;
    uint8_t root;         /* index slot of its stick */
    uint64_t path_hash;   /* of its path on the stick, "/Contents/..." */
    uint64_t title_key;   /* title_key() of its title */
};
static struct {
    struct lib_track *v;
    int n, cap;
    int state;            /* 0 not read, 1 read, -1 no library */
    long at;              /* when it was last tried */
} L[2];
static long g_last_scan = -RESCAN_MS; /* reader_ms() of the last rescan of a known stick */

/* A title compared by its first 120 bytes, cut at a whole character: deck_info holds 127 bytes
 * of it and the library all of it. 0 = no title. */
static uint64_t title_key(const char *s)
{
    size_t n = strlen(s);
    if (n > 120) {
        n = 120;
        while (n > 0 && ((unsigned char)s[n] & 0xC0) == 0x80) n--;
    }
    return n ? anlz_hash(s, n) : 0;
}

/* The file's name without extension is `file` (deck_title's, cut at 127 bytes). */
static int stem_is(const char *ppth, const char *file)
{
    const char *st;
    size_t sl, fl = strlen(file);
    anlz_stem(ppth, &st, &sl);
    if (fl >= sizeof g_want[0].file - 1) return sl >= fl && memcmp(st, file, fl) == 0;
    return sl == fl && memcmp(st, file, fl) == 0;
}

/* One cheap core call (deck_info is safe from any thread). The mod needs nothing from it: it lets
 * the SDK's harness end this thread at a simulated reload, as the restart of EP147 does on the
 * deck, which it does to a reader that makes no core call for 2 s. Never called with g_mu held. */
static void reader_probe(void)
{
    az_deck_info probe;
    memset(&probe, 0, sizeof probe);
    probe.size = sizeof probe;
    (void)C->deck_info(0, &probe);
}

/* While EP147 loads a track the reader leaves the stick to it: a scan pauses, and the new
 * track is read after. tick lowers g_hold LOAD_HOLD_MS after the load; the wait is capped at
 * 2 s in case it never does. */
static void yield_to_loads(void)
{
    const struct timespec nap = { 0, 20 * 1000 * 1000 };
    for (int i = 0; i < 100 && atomic_load(&g_hold); i++) {
        reader_probe(); /* a core call every 20 ms, so the harness sees this thread alive */
        nanosleep(&nap, NULL);
    }
}

static void pace(int files)
{
    yield_to_loads();
    if (files % 32) return;
    pthread_mutex_lock(&g_mu);
    g_stats.files = files;
    pthread_mutex_unlock(&g_mu);
    struct timespec nap = { 0, 2 * 1000 * 1000 }; /* leave the stick to the deck now and then */
    nanosleep(&nap, NULL);
}

/* Brings the index up to date with the sticks mounted under MEDIA: drops sticks taken out,
 * indexes sticks it has not seen, and indexes again a stick whose export changed (at most every
 * RESCAN_MS, or always with force). A few stat calls when nothing changed. 1 = changed. Every
 * idx_entry pointer taken before a call is invalid after it. */
static int scan_sticks(int force)
{
    long t0 = reader_ms();
    int changed = idx_prune(&X) > 0, scanned = 0, files = 0;
    char names[16][64];
    int nn = 0;
    DIR *d = opendir(MEDIA); /* names first, folder closed before any stick is read */
    if (d) {
        struct dirent *e;
        while ((e = readdir(d)) != NULL && nn < 16)
            if (e->d_name[0] != '.' && strlen(e->d_name) < sizeof names[0])
                memcpy(names[nn++], e->d_name, strlen(e->d_name) + 1);
        closedir(d);
    }
    for (int i = 0; i < nn; i++) {
        char root[IDX_ROOT_MAX];
        if (snprintf(root, sizeof root, "%s/%s", MEDIA, names[i]) >= (int)sizeof root) continue;
        int c = idx_changed(&X, root);
        if (c < 0 || (c == 0 && !force)) continue;
        if (c == 1 && !force && reader_ms() - g_last_scan < RESCAN_MS) continue; /* 2: a new stick, now */
        if (!scanned++) {
            pthread_mutex_lock(&g_mu);
            g_stats.scanning = 1;
            g_stats.files = 0;
            pthread_mutex_unlock(&g_mu);
            atomic_store(&g_fresh, 1);
        }
        if (c == 1) g_last_scan = reader_ms();
        if (idx_scan_root(&X, root, pace) >= 0) files += X.files;
        changed = 1;
    }
    if (!changed) return 0;
    for (int s = 0; s < 2; s++) L[s].state = 0; /* the library maps to index slots: read again */
    int ms = (int)(reader_ms() - t0);
    pthread_mutex_lock(&g_mu);
    g_stats.scanning = 0;
    g_stats.roots = idx_sticks(&X);
    g_stats.entries = X.n;
    g_stats.unreadable = X.unreadable;
    if (scanned) {
        g_stats.files = files;
        g_stats.index_ms = ms;
    }
    pthread_mutex_unlock(&g_mu);
    atomic_store(&g_fresh, 1);
    rlog("index: %d sticks, %d tracks (%d sticks read, %d files) in %d ms", idx_sticks(&X), X.n, scanned, files,
         ms);
    return 1;
}

static int on_lib_track(const az_track *t, void *user)
{
    int s = (int)(intptr_t)user;
    if (!t->path) return 0;
    int r = idx_root_of(&X, t->path); /* the sticks were indexed before: never scan in here */
    if (r < 0) return 0;
    if (L[s].n == L[s].cap) {
        int ncap = L[s].cap ? L[s].cap * 2 : 1024;
        struct lib_track *nv = realloc(L[s].v, (size_t)ncap * sizeof *nv);
        if (!nv) return 1;
        L[s].v = nv;
        L[s].cap = ncap;
    }
    const char *rel = t->path + strlen(X.root[r]);
    struct lib_track *e = &L[s].v[L[s].n++];
    e->cid = t->id;
    e->root = (uint8_t)r;
    e->path_hash = anlz_hash(rel, strlen(rel));
    e->title_key = t->title ? title_key(t->title) : 0;
    return 0;
}

/* The library of USB 1 (stick 0) or USB 2, read once (again after RESCAN_MS if it failed). A
 * core without lib_tracks counts as a library that is empty and never read again. */
static void ensure_lib(int s)
{
    long t = reader_ms();
    if (L[s].state == 1 || (L[s].state == -1 && t - L[s].at < RESCAN_MS)) return;
    L[s].n = 0;
    L[s].at = t;
    int rc = AZ_HAS(C, lib_tracks) ? C->lib_tracks(MOD_ID, s, 0, on_lib_track, (void *)(intptr_t)s) : -1;
    int none = rc < 0;
    L[s].state = AZ_HAS(C, lib_tracks) ? (none ? -1 : 1) : 1;
    int ms = (int)(reader_ms() - t);
    pthread_mutex_lock(&g_mu);
    g_stats.lib_n[s] = none ? -1 : L[s].n;
    g_stats.lib_ms[s] = ms;
    pthread_mutex_unlock(&g_mu);
    atomic_store(&g_fresh, 1);
    if (none && AZ_HAS(C, lib_tracks))
        rlog("USB %d: no library from the core; tracks are found by file name", s + 1);
    else if (!none)
        rlog("USB %d: library of %d tracks read in %d ms%s", s + 1, L[s].n, ms, rc == 1 ? " (cut)" : "");
}

/* The library entry for a content id whose title is the deck's: content ids are numbered per
 * stick, so an id alone can name a track on the other stick. NULL = none, or no title. */
static const struct lib_track *lib_find(uint32_t cid, const char *title)
{
    uint64_t tk = title_key(title);
    if (!tk) return NULL;
    for (int s = 0; s < 2; s++)
        for (int i = 0; i < L[s].n; i++)
            if (L[s].v[i].cid == cid && L[s].v[i].title_key == tk) return &L[s].v[i];
    return NULL;
}

static const idx_entry *find_by_library(const struct want *w)
{
    const idx_entry *e = NULL;
    ensure_lib(0);
    ensure_lib(1);
    const struct lib_track *lt = lib_find(w->cid, w->title);
    return lt && idx_find_hash(&X, lt->root, lt->path_hash, &e) > 0 ? e : NULL;
}

/* Finds the track of one deck and loads it. A streaming track, or one the sticks do not hold,
 * ends as ST_NOFILE; a track without a beat grid or phrase analysis as ST_BADGRID / ST_NOPHRASE:
 * all of them show nothing. */
static void resolve(const struct want *w, struct result *r)
{
    long t0 = reader_ms();
    const idx_entry *e = NULL;
    memset(r, 0, sizeof *r);
    r->seq = w->seq;
    r->state = ST_NOFILE;
    if (!w->cid && !w->file[0]) return; /* nothing known yet: tick asks again */
    yield_to_loads();
    t0 = reader_ms(); /* the page shows the lookup and the read, not the wait */

    if (w->cid) {
        e = find_by_library(w);
        if (!e && scan_sticks(0)) e = find_by_library(w); /* a stick that came in since */
        if (e) r->via = VIA_LIBRARY;
    }
    if (!e && w->file[0]) {
        int n = idx_find_stem(&X, w->file, strlen(w->file), &e);
        if (n == 0 && scan_sticks(0)) n = idx_find_stem(&X, w->file, strlen(w->file), &e);
        if (n == 1) {
            r->via = VIA_FILE_NAME;
        } else {
            if (n > 1) r->state = ST_SAME_NAME;
            e = NULL;
        }
    }
    if (e) { /* no scan between the find and the load: e is still valid */
        int rc = track_load(&X, e, &r->td);
        /* The file must be this track's: track_load checked its path against the entry's, and
         * its name is the deck's file name when the core knows one (when deck_title gave the
         * title, it says nothing). */
        int same = rc != -1;
        if (same && r->via == VIA_LIBRARY) {
            if (w->file[0] && strcmp(w->file, w->title) != 0) same = stem_is(r->td.ppth, w->file);
        } else if (same) {
            same = stem_is(r->td.ppth, w->file);
        }
        if (!same) {
            r->state = ST_NOFILE;
            r->via = VIA_NONE;
        } else if (rc == -2) {
            r->state = ST_BADGRID;
        } else if (rc == -3) {
            r->state = ST_NOPHRASE;
        } else {
            r->nruns = phrase_runs(r->td.mood, r->td.phr, r->td.nphr, r->runs, TRACK_MAX_PHRASES);
            r->state = r->nruns >= 1 ? ST_OK : ST_NOPHRASE;
        }
    }
    r->ms = (int)(reader_ms() - t0);
}

static void *reader(void *arg)
{
    (void)arg;
    static int done[DECKS], gen, cgen;
    static unsigned asked[DECKS];
    static struct result res, cres;
    const struct timespec nap = { 0, 100 * 1000 * 1000 };
    const struct timespec wait = { 0, 5 * 1000 * 1000 };
    while (!atomic_load(&g_go)) { /* init is still running: it may yet be refused */
        if (atomic_load(&g_stop)) return NULL;
        nanosleep(&wait, NULL);
    }
    scan_sticks(1); /* at start, so the first track loads without waiting for the index */
    for (;;) {
        if (atomic_load(&g_stop)) return NULL; /* init was refused after this thread started */
        reader_probe(); /* one core call a round, and one in every wait */
        if (atomic_exchange(&g_rescan, 0)) {
            scan_sticks(1);
            for (int d = 0; d < DECKS; d++) done[d] = -1; /* look the loaded tracks up again */
        }
        for (int side = 0; side < DECKS; side++) {
            struct want w;
            pthread_mutex_lock(&g_mu);
            w = g_want[side];
            pthread_mutex_unlock(&g_mu);
            if (w.seq == done[side]) {
                /* a pad's cell changed: the hot cues of the loaded track are read again, nothing else of it (res stays) */
                unsigned a = atomic_load(&g_cue_ask[side]);
                if (a != asked[side] && w.loaded) {
                    asked[side] = a;
                    resolve(&w, &cres);
                    pthread_mutex_lock(&g_mu);
                    g_cue_res[side].seq = w.seq;
                    g_cue_res[side].gen = ++cgen;
                    g_cue_res[side].ok = cres.state == ST_OK;
                    g_cue_res[side].hot = cres.td.hot;
                    memcpy(g_cue_res[side].hot_ms, cres.td.hot_ms, sizeof g_cue_res[side].hot_ms);
                    pthread_mutex_unlock(&g_mu);
                }
                continue;
            }
            done[side] = w.seq;
            if (!w.loaded) {
                memset(&res, 0, sizeof res);
                res.seq = w.seq;
                res.state = ST_NONE;
            } else {
                resolve(&w, &res);
                rlog("deck %d: state %d via %d, %d beats, %d ms", side + 1, res.state, res.via,
                     res.state == ST_OK ? res.td.nbeats : 0, res.ms);
            }
            pthread_mutex_lock(&g_mu);
            res.gen = ++gen; /* a rescan answers the same want again: tick must take it */
            if (g_want[side].seq == res.seq) g_res[side] = res; /* else a newer track is waiting */
            pthread_mutex_unlock(&g_mu);
            atomic_store(&g_fresh, 1);
        }
        nanosleep(&nap, NULL);
    }
    return NULL;
}

/* ---- the bus threads: button edges and the LED frame ---------------------------------------- */

static erp_side g_erp[SIDES]; /* the filter's own state: only on_erp_in touches it */
/* 1.1.0, SHIFT + pad (armpress.h). The bus threads write and read only these atomics and their own statics. */
static atomic_int g_cue_mode[SIDES] = { 0, 0 };      /* on_frame -> bus: the side's pads are cue pads (erp_led_cue_mode) */
static atomic_int g_side_alt[SIDES] = { -1, -1 };    /* on_frame -> bus: erp_led_side_alt of the side */
static atomic_uint g_pad_lit[SIDES];                 /* on_frame -> bus: the side's pad cells that show a cue */
static atomic_uint_least64_t g_arm_pub[SIDES];       /* tick -> bus: (t0 << 8) | (pad + 1) of the armed pad the side shows, 0 = none */
static atomic_uint_least64_t g_ap_hold[SIDES];       /* bus -> tick: ap_hold_pub of the side's timed press */
static atomic_uint g_pad_t[SIDES][8];                /* bus -> tick: when each pad's last press edge came (not a hidden one) */
static atomic_int g_hide_ok;                         /* init: the edit filter was accepted, so a press can be hidden */
static ap_side s_ap[SIDES];                          /* bus only: the classifier of each side */
static uint8_t s_ap_hide[SIDES];                     /* bus only: the pad bits on_ts_filter clears in the frame */
static uint8_t s_ap_force[SIDES];                    /* bus only: the pad bits it sets in this frame (a delete at the release) */
static int s_ap_init;
static int arm_on(void);
/* 1.0.2 (review F4): the DECK 1/3 (side A, ERP_IN 0x08 / 0x09 bit 0) and DECK 2/4 (side B, 0x10 / 0x11 bit 0) presses
 * (jump-probe-report.md section 6). The LED frame names the new deck about 40 ms after such a press: until then tick does
 * not know which deck a TRACK SEARCH press on that side is for. */
static uint8_t s_dsel_prev[SIDES][2];  /* on_erp_in only: the buttons' last level */
static atomic_int g_dsel_alt[SIDES];   /* bus -> tick: the deck the last press asked for (0 = deck 1 / 2, 1 = deck 3 / 4) */
static atomic_uint g_dsel_gen[SIDES];  /* bus -> tick: the presses, counted (stored after g_dsel_alt) */

/* AZ_BUS_ERP_IN, RAW: never edits the frame. Turns the buttons' rising edges into events for tick, and classifies SHIFT + pad
 * (armpress.h): the pad bits to hide from the deck are left in s_ap_hide for on_ts_filter, which clears them in the frame, and
 * the events of an arm, a delete, a void press or a plain press on the armed pad go to tick in the same ring. */
static int on_erp_in(int bus, unsigned char *frame, int len, void *user)
{
    (void)user;
    if (bus != AZ_BUS_ERP_IN || !frame || len <= 0) return AZ_FRAME_OK;
    int ev[32];
    uint32_t now = (uint32_t)now_ms();
    if (!s_ap_init) {
        s_ap_init = 1;
        for (int side = 0; side < SIDES; side++) ap_init(&s_ap[side]);
    }
    for (int side = 0; side < SIDES; side++) {
        const int po = 0x0e + 8 * side, so = 0x09 + 8 * side;
        if (po < len && so < len) {
            ap_ctx c;
            uint64_t pub = atomic_load(&g_arm_pub[side]);
            c.on = arm_on() && atomic_load(&g_hide_ok);
            c.cue_mode = atomic_load(&g_cue_mode[side]) > 0;
            c.alt = atomic_load(&g_side_alt[side]);
            c.lit = (uint8_t)atomic_load(&g_pad_lit[side]);
            c.armed_pad = pub ? (int)(pub & 0xff) - 1 : -1;
            ap_ev evs[4];
            const uint8_t prev = s_ap[side].last;
            const int primed = s_ap[side].primed;
            const int oo = 0x09 + 8 * (1 - side); /* either SHIFT arms (b.sr, 2026-12-05: the left SHIFT with a right pad) */
            const int sh = (frame[so] >> 7 & 1 ? AP_SHIFT_OWN : 0) | (oo < len && frame[oo] >> 7 & 1 ? AP_SHIFT_OTHER : 0);
            int n = ap_feed(&s_ap[side], frame[po], sh, &c, now, evs);
            for (int i = 0; i < n; i++) ev_push(side, ap_ev_pack(&evs[i]));
            s_ap_hide[side] = s_ap[side].hide;
            s_ap_force[side] = s_ap[side].force;
            atomic_store(&g_ap_hold[side], ap_hold_pub(&s_ap[side]));
            if (primed) /* a press that reaches the deck: tick learns a new cue's position from its time */
                for (int k = 0; k < 8; k++)
                    if ((frame[po] & ~prev & ~s_ap_hide[side]) >> k & 1) atomic_store(&g_pad_t[side][k], now);
        }
    }
    unsigned char seen[32]; /* the loop state machine never sees a press that is hidden from the deck */
    const int slen = len < 32 ? len : 32;
    memcpy(seen, frame, (size_t)slen);
    for (int side = 0; side < SIDES; side++)
        if (0x0e + 8 * side < slen) seen[0x0e + 8 * side] = (uint8_t)((seen[0x0e + 8 * side] & ~s_ap_hide[side]) | s_ap_force[side]);
    for (int side = 0; side < SIDES; side++) {
        int n = erp_edges(&g_erp[side], seen, slen, side, ev, 32);
        for (int i = 0; i < n; i++) ev_push(side, ev[i]);
        for (int k = 0; k < 2; k++) { /* F4: this filter runs before on_ts_filter on the same frame */
            int o = (side ? 0x10 : 0x08) + k;
            if (o >= len) continue;
            uint8_t b = frame[o] & 0x01;
            if (b && !s_dsel_prev[side][k]) {
                atomic_store(&g_dsel_alt[side], k);
                atomic_fetch_add(&g_dsel_gen[side], 1u);
            }
            s_dsel_prev[side][k] = b;
        }
    }
    return AZ_FRAME_OK;
}

/* AZ_BUS_ERP_IN, not RAW because it edits: the TRACK SEARCH takeover (design 5.8, amended 2026-11-30, and design 6
 * of 1.0). With the option and the mod's row on, a press without SHIFT is never left in the frame for EP147, on
 * any screen, view or theme, whichever deck the side shows and also before the first LED frame (the side is
 * unknown then). It calls ts_filter and leaves the press edges for tick in g_ts_ev; tick turns an edge into a jump
 * of the deck the side shows (s_alt) where jumping is allowed (the option and the mod's row on, the deck's
 * data) and drops it elsewhere (the press is taken and nothing else happens). The two rows are read here
 * (row_value is an atomic load), so the mod's row going off lets the frames through at once, before the next tick.
 * The same callback runs a second instance of the filter for the SEARCH buttons (the scan buttons: bits 0x01 / 0x02 of
 * the same bytes) when the SEARCH buttons row is Off or Phrase; its edges go to tick in g_sr_ev, and tick turns them
 * into the "SEARCH is off" label or, in Phrase, into the same pa_press / apply_out path as TRACK SEARCH. */
#define LED_MAX 128
static ts_state g_ts;             /* the filter's own state: only on_ts_filter touches it */
static ts_state g_sr;             /* the SEARCH buttons' (the scan buttons, same bytes, other bits), the same */
static atomic_int g_ts_ev[SIDES]; /* filter -> tick: TS_NEXT or TS_PREV, taken (exchange 0) by tick */
static atomic_int g_sr_ev[SIDES]; /* filter -> tick: TS_NEXT (forward) or TS_PREV (back) of the SEARCH buttons */
enum { SR_STOCK, SR_OFF, SR_PHRASE };
static int ts_option_on(void);
static int search_mode(void);
static int led_load(uint8_t *out, int *len, uint32_t *seq);

static int on_ts_filter(int bus, unsigned char *frame, int len, void *user)
{
    (void)user;
    if (bus != AZ_BUS_ERP_IN || !frame || len <= 0) return AZ_FRAME_OK;
    for (int side = 0; side < SIDES; side++) /* SHIFT + pad (on_erp_in ran first, on this thread): a press for the mod never reaches the deck */
        if (0x0e + 8 * side < len) frame[0x0e + 8 * side] = (uint8_t)((frame[0x0e + 8 * side] & ~s_ap_hide[side]) | s_ap_force[side]);
    int on = ts_option_on(), active[SIDES], ev[SIDES];
    for (int side = 0; side < SIDES; side++) active[side] = on;
    ts_filter(&g_ts, frame, len, active, ev);
    for (int side = 0; side < SIDES; side++)
        if (ev[side] != TS_NONE) atomic_store(&g_ts_ev[side], ev[side]);
    int sm = search_mode(); /* Off and Phrase take the SEARCH buttons; a button already taken stays taken until released */
    for (int side = 0; side < SIDES; side++) active[side] = sm != SR_STOCK;
    ts_filter(&g_sr, frame, len, active, ev);
    for (int side = 0; side < SIDES; side++)
        if (ev[side] != TS_NONE) atomic_store(&g_sr_ev[side], ev[side]);
    return AZ_FRAME_OK;
}

/* The ERP_LED frame as a seqlock of atomic words: one writer at a time (a second concurrent
 * call drops its frame), any reader. All operations are sequentially consistent. */
#define LED_WORDS (LED_MAX / 4)
static atomic_uint g_led_seq; /* odd while a write is in progress */
static atomic_uint g_led_w[LED_WORDS];
static atomic_int g_led_len;
static atomic_int g_led_low[DECKS]; /* the loop light's low phase was seen since tick last looked, for the deck its side showed then (F3) */

static void led_store(const unsigned char *f, int len)
{
    if (len > LED_MAX) len = LED_MAX;
    uint32_t s = atomic_load(&g_led_seq), w[LED_WORDS] = { 0 };
    if ((s & 1u) || !atomic_compare_exchange_strong(&g_led_seq, &s, s + 1u)) return;
    memcpy(w, f, (size_t)len);
    for (int i = 0; i < LED_WORDS; i++) atomic_store(&g_led_w[i], w[i]);
    atomic_store(&g_led_len, len);
    atomic_store(&g_led_seq, s + 2u);
    for (int side = 0; side < SIDES; side++) { /* a blink can fall between two ticks */
        erp_led_loop one = { 0, 0 };
        erp_led_loop_feed(&one, f, len, side, 0);
        int alt = erp_led_side_alt(f, len, side); /* 1.0.2 (review F3): the deck this frame's side shows owns the blink */
        if (one.seen) atomic_store(&g_led_low[alt < 0 ? side : side + 2 * alt], 1);
    }
}

/* 1 = a consistent copy in out/len, *seq its number. */
static int led_load(uint8_t *out, int *len, uint32_t *seq)
{
    for (int tries = 0; tries < 4; tries++) {
        uint32_t s1 = atomic_load(&g_led_seq), w[LED_WORDS];
        if (s1 & 1u) continue;
        for (int i = 0; i < LED_WORDS; i++) w[i] = atomic_load(&g_led_w[i]);
        int l = atomic_load(&g_led_len);
        if (atomic_load(&g_led_seq) != s1) continue;
        memcpy(out, w, LED_MAX);
        *len = l;
        *seq = s1;
        return 1;
    }
    return 0;
}

/* AZ_BUS_ERP_LED: the only bus on_frame gets. The frame is stored unedited first (tick reads that copy); then what the
 * bus threads need is published, and the armed pad blinks: its R, G, B go dark in the dark half (P5). Nothing else of the
 * frame is touched, and nothing reads the core's settings here (arm_on is two atomic loads). */
static int on_frame(int bus, unsigned char *frame, int len)
{
    if (bus != AZ_BUS_ERP_LED || !frame || len <= 0) return AZ_FRAME_OK;
    led_store(frame, len);
    for (int side = 0; side < SIDES; side++) {
        unsigned lit = 0;
        for (int k = 0; k < 8; k++)
            if (erp_led_pad_lit(frame, len, side, k) == 1) lit |= 1u << k;
        atomic_store(&g_cue_mode[side], erp_led_cue_mode(frame, len, side));
        atomic_store(&g_side_alt[side], erp_led_side_alt(frame, len, side));
        atomic_store(&g_pad_lit[side], lit);
    }
    if (arm_on()) {
        uint32_t now = (uint32_t)now_ms();
        for (int side = 0; side < SIDES; side++) {
            uint64_t pub = atomic_load(&g_arm_pub[side]);
            if (pub && erp_led_cue_mode(frame, len, side) > 0 && ap_blink_dark(now, (uint32_t)(pub >> 8)))
                erp_led_pad_dark(frame, len, side, (int)(pub & 0xff) - 1);
        }
    }
    return AZ_FRAME_OK;
}

/* ---- the Mod Menu rows ---------------------------------------------------------------------- */

/* The settings (menupage.h): loaded in init (the cfg, then the Mod Menu rows), changed by a row's on_change or, on a
 * core without rows, by the page (set_change), both on the UI thread; read by every thread. */
static atomic_int g_set[MS_N];
static int g_row[MS_N];  /* each setting's Mod Menu row (register_row), -1 = none */
static int g_rows_ok;    /* every setting is a row: the page is Status only (UI thread after init) */

static int enabled_now(void) { return atomic_load(&g_set[MS_ENABLED]) != 0; }

/* 1 while the TRACK SEARCH buttons are ours: the option and the mod's setting (any thread) */
static int ts_option_on(void) { return atomic_load(&g_set[MS_TRACK_SEARCH]) == 1 && enabled_now(); }

/* The SEARCH buttons' mode (any thread): SR_STOCK also while the mod is off */
static int search_mode(void)
{
    int v = atomic_load(&g_set[MS_SEARCH]);
    if (v != SR_OFF && v != SR_PHRASE) return SR_STOCK;
    return enabled_now() ? v : SR_STOCK;
}

/* SHIFT + pad arms a cue (the setting, and the mod on) */
static int arm_on(void) { return atomic_load(&g_set[MS_ARM_CUE]) == 1 && enabled_now(); }

static int g_row_pm = -1; /* the core's Phase Meter row (watched, never changed) */

/* ---- the label surfaces and the touch filter ---------------------------------------------------- */

static atomic_int g_vb;                 /* touch filter -> tick: the last tap on a view button (VB_*), VB_NONE before one */
static pj_label g_lb_pub[DECKS];        /* what on_label_paint draws: the fitted label and its row, under g_mu */
static label_row g_row_pub[DECKS];
static atomic_int g_lb_can[DECKS];      /* tick -> worker: a label can show for this deck's jump now (the miss banner yields) */
static az_surface *g_surf[DECKS];
static az_surface_v1 g_surf_desc[DECKS];

static void on_label_paint(az_draw *d, az_rect a, void *user)
{
    int deck = (int)(intptr_t)user;
    pj_label l;
    label_row r;
    if (deck < 0 || deck >= DECKS) return;
    pthread_mutex_lock(&g_mu);
    l = g_lb_pub[deck];
    r = g_row_pub[deck];
    pthread_mutex_unlock(&g_mu);
    if (l.state != LB_NONE) label_paint(C, d, a, &r, &l);
}

/* TRACK INFO (the "i" at the top right of WAVEFORM) opens under the labels' surfaces. While it is up the labels step aside,
 * as the core's Phase Meter does; their holds keep running. A thread of the mod's own (trackinfo's watcher) reads the
 * panel's visible flag every 50 ms (firmware 2.00 and 2.01, read-only through /proc/self/mem: the SDK keeps reads like
 * that off the UI thread); tick and the touch filter read its answer, one word. When it cannot tell, all is as before. */
static ti_watch g_tiw;
static atomic_int g_ti_on; /* init -> any thread: the watcher runs */
static int g_ti_said;      /* tick only: what was logged */
#ifdef PC_TEST
static int (*g_ti_test)(long now_ms);
void pj_test_set_trackinfo(int (*fn)(long now_ms)) { g_ti_test = fn; }
#endif
/* TI_*, from any thread */
static int trackinfo_state(long t)
{
#ifdef PC_TEST
    if (g_ti_test) return g_ti_test(t);
#endif
    (void)t;
    return atomic_load(&g_ti_on) ? ti_watch_get(&g_tiw) : TI_UNKNOWN;
}
/* tick: 1 while the panel is up; logs once whether the watcher found it */
static int trackinfo_open(long t)
{
    int r = trackinfo_state(t);
    if (atomic_load(&g_ti_on)) {
        int finds = ti_watch_finds(&g_tiw);
        if (r != TI_UNKNOWN && !(g_ti_said & 1)) {
            g_ti_said |= 1;
            C->log(MOD_ID, "TRACK INFO panel found (%d look%s): labels step aside while it is open", finds, finds == 1 ? "" : "s");
        } else if (r == TI_UNKNOWN && finds >= 30 && !(g_ti_said & 3)) {
            g_ti_said |= 2;
            C->log(MOD_ID, "TRACK INFO panel not found in 30 looks: labels stay on top of it");
        }
    }
    return r == TI_OPEN;
}

/* AZ_TOUCH filter: records a tap on the view buttons of the top bar, never takes a touch. view() is a plain read.
 * With TRACK INFO up those places are the panel's header: no view button. */
static int on_touch(const az_touch *t, void *user)
{
    (void)user;
    if (t && t->down && t->slot == 0 && C->view() == AZ_VIEW_DECK && trackinfo_state(0) != TI_OPEN) {
        int vb = vm_button_at(t->x, t->y);
        if (vb != VB_NONE) atomic_store(&g_vb, vb);
    }
    return AZ_TOUCH_PASS;
}

/* ---- tick (UI thread) ----------------------------------------------------------------------- */

static int s_seq;
static int s_loaded[DECKS], s_force[DECKS];
static uint32_t s_cid[DECKS];
static uint64_t s_title[DECKS];       /* title_key of the title last asked for */
static uint8_t s_hot_new[DECKS];      /* I1: the pads that stored a hot cue on the deck's track in this session */
static char s_file[DECKS][128];       /* deck_title as last read, not yet trusted until s_file_ok */
static long s_file_t[DECKS];          /* when it was read */
static int s_file_ok[DECKS];          /* two reads LOAD_HOLD_MS apart agreed: the reader may use it */
static char s_stem[DECKS][128];       /* the file name of the loaded track's data (its path's stem): a name we can trust */
static char s_last_file[DECKS][128];  /* the stem of the last track whose data we had, */
static uint64_t s_last_tk[DECKS];     /* and its title key */
static char s_sus[DECKS][128];        /* that name while the new track has another title: a read of it is the core's stale one */
static int s_seen_sus[DECKS];         /* a read gave the stale name */
static int s_tries[DECKS];
static long s_hold_until;
static int s_adopted[DECKS], s_adopted_gen[DECKS]; /* the result (seq, gen) s_td/s_runs hold, 0 = none */
static int s_have[DECKS];             /* s_td holds this deck's loaded track */
static track_data s_td[DECKS];
static cue_map s_cm[DECKS];           /* each deck's hot cue positions (cuemap.h): the files' part, reset with the track */
static phrase_run s_runs[DECKS][TRACK_MAX_PHRASES];
static int s_nruns[DECKS];
static loop_sm s_lsm[DECKS];
static deck_view s_view[DECKS];       /* each deck as the last tick saw it */
static int s_is_end[DECKS];           /* the count is to the track's end (the Status page) */
static double s_raw_bpm[DECKS];       /* deck_info.bpm, also for a deck without track data */
static int s_raw_playing[DECKS];      /* deck_info.playing == 1 */
static int s_loopkind[DECKS];         /* loop_kind of the deck's loop state (the page names a short loop and a slip loop) */
static long s_page_t;                 /* when the Status page last drew or was entered; 0 = never */
static long s_page_req;               /* when tick last asked for a repaint of it */
static erp_led_loop s_ledloop[DECKS];       /* the loop light of the deck, fed while a side shows it */
static uint8_t s_led[LED_MAX];
static int s_led_len;
static uint32_t s_led_seq;
static int s_alt[SIDES] = { -1, -1 };              /* erp_led_side_alt: 1 = the side shows deck 3 or 4, -1 = not known yet */

static void hold_for_load(void)
{
    atomic_store(&g_hold, 1);
    s_hold_until = now_ms() + LOAD_HOLD_MS;
}

/* file: the verified file name (see poll_decks) or NULL; the reader never gets an unverified one. */
static void ask(int deck, const az_deck_info *di, const char *file)
{
    pthread_mutex_lock(&g_mu);
    struct want *w = &g_want[deck];
    w->seq = ++s_seq;
    w->loaded = di != NULL;
    w->cid = di ? di->content_id : 0;
    snprintf(w->title, sizeof w->title, "%s", di ? di->title : "");
    snprintf(w->file, sizeof w->file, "%s", di && file ? file : "");
    pthread_mutex_unlock(&g_mu);
}

/* The core says a deck loaded, ejected, played or stopped (UI thread): look at it now, even
 * when the new track has the same content id as the last one (0 for a file browser track). */
static void on_deck(int deck, int what, void *user)
{
    (void)user;
    if (deck < 0 || deck >= DECKS || (what != AZ_DECK_LOADED && what != AZ_DECK_EJECTED)) return;
    if (what == AZ_DECK_LOADED) hold_for_load();
    atomic_fetch_add(&g_load_gen[deck], 1);
    s_force[deck] = 1;
}

/* Reads the four decks (into di/loaded), notices a new track (a new ask, a fresh loop state
 * machine, the old track's data dropped) and retries a name miss. */
static void poll_decks(long t, az_deck_info *di, int *loaded)
{
    for (int deck = 0; deck < DECKS; deck++) {
        memset(&di[deck], 0, sizeof di[deck]);
        di[deck].size = sizeof di[deck];
        loaded[deck] = C->deck_info(deck, &di[deck]) == 0 && di[deck].loaded == 1;
        di[deck].title[sizeof di[deck].title - 1] = 0;
        uint32_t cid = loaded[deck] ? di[deck].content_id : 0;
        uint64_t tk = loaded[deck] ? title_key(di[deck].title) : 0;
        if (s_force[deck] || loaded[deck] != s_loaded[deck] || cid != s_cid[deck] || tk != s_title[deck]) {
            /* 1.0.2 (review F8): a change the core sent no event for (another browser track, id 0 again) is a new track
             * to the worker as well; an event (s_force) has counted it already */
            if (!s_force[deck]) atomic_fetch_add(&g_load_gen[deck], 1);
            if (s_loaded[deck] && s_have[deck]) { /* what the old track really was called (from its path), for the next one */
                memcpy(s_last_file[deck], s_stem[deck], sizeof s_last_file[deck]);
                s_last_tk[deck] = s_title[deck];
            }
            s_force[deck] = 0;
            s_loaded[deck] = loaded[deck];
            s_cid[deck] = cid;
            s_title[deck] = tk;
            s_tries[deck] = 0;
            s_have[deck] = 0;     /* never the old track's count on the new track */
            s_hot_new[deck] = 0;  /* I1: the new track's own hot cues */
            cm_reset(&s_cm[deck]);
            s_adopted[deck] = 0;
            loop_reset(&s_lsm[deck]);
            memset(&s_ledloop[deck], 0, sizeof s_ledloop[deck]);
            s_file[deck][0] = 0;
            s_file_ok[deck] = 0;
            s_file_t[deck] = t;
            if (loaded[deck]) {
                hold_for_load();
                if (C->deck_title(deck, s_file[deck], (int)sizeof s_file[deck]) <= 0) s_file[deck][0] = 0;
            }
            /* another title than the last track's, but its file name: the core has not caught up */
            if (loaded[deck] && tk != s_last_tk[deck]) memcpy(s_sus[deck], s_last_file[deck], sizeof s_sus[deck]);
            else s_sus[deck][0] = 0;
            s_seen_sus[deck] = s_file[deck][0] && strcmp(s_file[deck], s_sus[deck]) == 0;
            ask(deck, loaded[deck] ? &di[deck] : NULL, NULL); /* by library only, for now */
            continue;
        }
        /* The file name is trusted only when two reads of deck_title, at least LOAD_HOLD_MS apart
         * (the first right after the load), agree: right after a load the core may still name the
         * previous track. Until then only the library can find the track. If nothing was found,
         * read again (every LOAD_HOLD_MS, RETITLE_TRIES times) and ask again
         * with the name once two reads agree. */
        if (loaded[deck] && !s_file_ok[deck] && s_tries[deck] < RETITLE_TRIES &&
            t - s_file_t[deck] >= LOAD_HOLD_MS) {
            int state;
            pthread_mutex_lock(&g_mu);
            state = g_res[deck].seq == g_want[deck].seq ? g_res[deck].state : ST_WAIT;
            pthread_mutex_unlock(&g_mu);
            if (state == ST_WAIT) continue;
            if (state != ST_NOFILE) { /* found, or no usable data: a name would not change it */
                s_file_ok[deck] = 1;
                continue;
            }
            s_tries[deck]++;
            char file[sizeof s_file[0]] = "";
            if (C->deck_title(deck, file, (int)sizeof file) <= 0) file[0] = 0;
            int sus = file[0] && s_sus[deck][0] && strcmp(file, s_sus[deck]) == 0;
            /* trusted: two reads agree, or the name changed away from the stale one (never the stale one) */
            if (file[0] && !sus && (strcmp(file, s_file[deck]) == 0 || s_seen_sus[deck])) {
                s_file_ok[deck] = 1;
                memcpy(s_file[deck], file, sizeof file);
                ask(deck, &di[deck], file);
            } else {
                if (sus) s_seen_sus[deck] = 1;
                memcpy(s_file[deck], file, sizeof file);
                s_file_t[deck] = t;
            }
        }
    }
}

/* Takes the reader's answer for the track now loaded (the want's own seq, never an older one). */
static void adopt_results(void)
{
    for (int deck = 0; deck < DECKS; deck++) {
        pthread_mutex_lock(&g_mu);
        int seq = g_res[deck].seq;
        int gen = g_res[deck].gen;
        if (seq != 0 && seq == g_want[deck].seq && (seq != s_adopted[deck] || gen != s_adopted_gen[deck])) {
            s_adopted[deck] = seq;
            s_adopted_gen[deck] = gen;
            s_have[deck] = g_res[deck].state == ST_OK;
            if (s_have[deck]) {
                s_td[deck] = g_res[deck].td;
                cm_load_file(&s_cm[deck], s_td[deck].hot, s_td[deck].hot_ms);
                memcpy(s_runs[deck], g_res[deck].runs, sizeof s_runs[deck]);
                const char *st;
                size_t sl;
                anlz_stem(g_res[deck].td.ppth, &st, &sl);
                if (sl >= sizeof s_stem[deck]) sl = sizeof s_stem[deck] - 1;
                memcpy(s_stem[deck], st, sl);
                s_stem[deck][sl] = 0;
                s_nruns[deck] = g_res[deck].nruns;
            }
        }
        pthread_mutex_unlock(&g_mu);
    }
}

/* The deck a side shows, from the LED frame state alt (erp_led_side_alt): 0..3, -1 = not known yet. */
static int deck_of_alt(int side, int alt)
{
    return alt < 0 ? -1 : side + 2 * alt;
}

/* The deck a loop button or light of a side belongs to: the shown deck; before the first LED frame the side's own
 * first deck. */
static int loop_deck(int side)
{
    int d = deck_of_alt(side, s_alt[side]);
    return d < 0 ? side : d;
}

/* The LED frame: the latest copy for the page and quantize readings, which deck each side shows, and the loop
 * lights (a side's loop light goes to the deck the side shows). */
static void read_leds(uint32_t t32)
{
    static const uint8_t LOW[LED_MAX]; /* a frame whose loop light is in its low phase */
    static int shown_before[DECKS] = { 1, 1, 0, 0 };
    uint8_t led[LED_MAX];
    int len = 0;
    uint32_t seq = 0;
    if (led_load(led, &len, &seq)) {
        memcpy(s_led, led, sizeof s_led);
        s_led_len = len;
        for (int side = 0; side < SIDES; side++) s_alt[side] = erp_led_side_alt(s_led, s_led_len, side);
        if (seq != s_led_seq) { /* a new frame since the last tick, not the same one again */
            s_led_seq = seq;
            for (int side = 0; side < SIDES; side++)
                erp_led_loop_feed(&s_ledloop[loop_deck(side)], s_led, len, side, t32);
        }
    }
    for (int d = 0; d < DECKS; d++) {
        if (atomic_exchange(&g_led_low[d], 0)) erp_led_loop_feed(&s_ledloop[d], LOW, LED_MAX, d & 1, t32);
        /* 1.0.2 (review F3): a deck in a loop that its side shows again had no light of its own while hidden: its light
           counts as just seen, so the loop is not ended for a light that could not be seen (the light rule judges
           again from here on). A deck with no loop is left alone: a fresh light would start one. */
        int shown = loop_deck(d & 1) == d;
        if (shown && !shown_before[d] && s_lsm[d].active) s_ledloop[d] = (erp_led_loop){ 1, t32 };
        shown_before[d] = shown;
    }
}

static double frac(double p) { return p - floor(p); }

/* One deck: its loop state, its own number, and its view. A state that is not known well enough
 * leaves v->valid 0. v->valid means "this deck has a number": the jump decision and the Status page use it. */
static void calc_deck(int deck, const az_deck_info *di, int loaded, uint32_t t32, deck_view *v)
{
    memset(v, 0, sizeof *v);
    s_raw_bpm[deck] = di->bpm;
    s_raw_playing[deck] = di->playing == 1;
    s_loopkind[deck] = LOOP_NONE;
    s_is_end[deck] = 0;
    if (!loaded || !s_have[deck] || !(di->pos_s >= 0.0) || !isfinite(di->pos_s)) return;
    const track_data *td = &s_td[deck];
    loop_sm *lsm = &s_lsm[deck];
    int playing = di->playing == 1;
    double pos_ms = di->pos_s * 1000.0;

    /* 1.0.2 (review F3): the loop light belongs to the deck its side shows. A deck its side does not show keeps its
       loop state as it is: the playhead rules still end the loop, the light rule does not (that light is another deck's) */
    int shown = loop_deck(deck & 1) == deck;
    loop_observe(lsm, pos_ms, playing, shown ? erp_led_loop_active(&s_ledloop[deck], t32) : lsm->active && lsm->led_ever,
                 t32, td); /* hidden: "on" only for a loop whose light was seen, so led_ever is never set by this */

    uint32_t rgb = 0;
    int is_end = 0, beats = 0;
    double p = beat_pos(td->ms, td->nbeats, pos_ms), f, ls_ms, len;
    if (!playing) p = beat_snap(p);
    v->playing = playing;
    v->phase = frac(p);
    int kind = loop_get(lsm, &ls_ms, &len) ? loop_kind(lsm) : LOOP_NONE;
    s_loopkind[deck] = kind;
    if (kind == LOOP_SLIP) {
        /* the shadow: the track runs on under the held loop, at the deck's tempo over the grid's */
        double p0 = 0;
        uint32_t t0 = 0;
        if (!loop_slip_origin(lsm, &p0, &t0)) return;
        double bp0 = beat_pos(td->ms, td->nbeats, p0);
        if (!(bp0 >= 0.0 && bp0 <= COUNT_MAX_BEATS)) return; /* never an out-of-range int below */
        int i = (int)floor(bp0) - 1;
        if (i < 0) i = 0;
        if (i > td->nbeats - 2) i = td->nbeats - 2;
        double interval = (double)td->ms[i + 1] - (double)td->ms[i];
        if (!(isfinite(di->bpm) && di->bpm > 0.0) || !(interval > 0.0)) return;
        double grid_bpm = 60000.0 / interval;
        double elapsed = (double)(int32_t)(t32 - t0);
        if (elapsed < 0) elapsed = 0;
        p = beat_pos(td->ms, td->nbeats, p0 + elapsed * di->bpm / grid_bpm);
        f = beats_to_target(s_runs[deck], s_nruns[deck], td->end_beat, p, &rgb, &is_end);
        if (!(f >= 0.0 && isfinite(f))) return; /* the shadow is past the last phrase */
        beats = count_beats(f);
        if (beats < 1) return;
        v->looping = 1;
        v->playing = playing; /* the shadow runs on while the deck plays; a paused deck is stopped */
        v->phase = frac(p);
        v->f = f;
    } else if (kind == LOOP_NORMAL && len >= 4.0 - 1e-6) {
        /* a loop of a bar or more: the beats to the end of this turn */
        double start_p = beat_pos(td->ms, td->nbeats, ls_ms);
        /* No upper clamp: with quantize the loop may start on a grid beat ahead of the head, and then g
         * runs past len (up to len + 0.5); a clamp to len would make a loop pressed a moment early
         * look off by that much (design 4.6). */
        double g = start_p + len - p;
        if (g < 0.0) g = 0.0;
        f = beats_to_target(s_runs[deck], s_nruns[deck], td->end_beat, p, &rgb, &is_end);
        if (!isfinite(f) || !isfinite(g)) return;
        beats = count_beats(g);
        if (beats < 1) return;
        v->looping = 1;
        v->loop_mod = 1;
        v->g = g;
        v->loop_len = len;
        v->f = f;
    } else if (kind == LOOP_NORMAL) {
        /* a short loop: the count to the next phrase, frozen at the loop's start; the deck is
         * taken as stopped */
        double sp = beat_pos(td->ms, td->nbeats, ls_ms);
        f = beats_to_target(s_runs[deck], s_nruns[deck], td->end_beat, sp, &rgb, &is_end);
        if (!(f >= 0.0 && isfinite(f))) return;
        beats = count_beats(f);
        if (beats < 1) return;
        p = sp;
        v->looping = 1;
        v->playing = 0;
        v->phase = frac(sp);
        v->f = f;
    } else {
        f = beats_to_target(s_runs[deck], s_nruns[deck], td->end_beat, p, &rgb, &is_end);
        if (!(f >= 0.0 && isfinite(f))) return; /* past the end of the last phrase: nothing to count to */
        beats = count_beats(f);
        if (beats < 1) return; /* f out of range: no number */
        v->f = f;
    }
    v->since = beats_since_start(s_runs[deck], s_nruns[deck], p); /* on the same p that gave f (or g) */
    v->p = p;
    v->valid = 1;
    s_is_end[deck] = is_end;
}

/* ---- the labels (UI thread) --------------------------------------------------------------------- */

static pj_label s_lb[DECKS];            /* each deck's label as set (not fitted) */
static int s_lb_has[DECKS];             /* the deck has a label, shown or not */
static long s_lb_until[DECKS];          /* UI clock; 0 = until replaced or cleared */
static int s_lv;                        /* the layout the last tick used (LV_*) */
static int s_lb_shown[DECKS], s_lb_ok[DECKS]; /* the surface is shown / what it paints is in place */
static pj_label s_lb_drawn[DECKS];      /* the fitted label last handed to paint */
static az_rect s_lb_rect[DECKS];        /* and where it was placed */

/* hold_ms 0: until replaced or cleared */
static void label_set(int deck, const pj_label *l, int hold_ms)
{
    if (deck < 0 || deck >= DECKS) return;
    s_lb[deck] = *l;
    s_lb_has[deck] = 1;
    s_lb_until[deck] = hold_ms > 0 ? now_ms() + hold_ms : 0;
}

static void label_clear(int deck)
{
    if (deck >= 0 && deck < DECKS) s_lb_has[deck] = 0;
}

/* Shows, places, hides and repaints each deck's surface, only on a change. A label shows when the Jump label row is
 * on, the layout is known (vm_layout: DECK view, theme 0, two decks or four with a tapped view button), TRACK INFO is
 * not up and the deck has a row in it; the hold is counted whether or not it shows. */
static void apply_labels(long t)
{
    int pm_on = g_row_pm >= 0 && AZ_HAS(C, row_value) && C->row_value(g_row_pm) == 1;
    int jl_on = atomic_load(&g_set[MS_LABEL]) != 0;
    s_lv = vm_layout(C->view(), C->deck_count(), C->ui_theme(), atomic_load(&g_vb));
    int info_up = s_lv != LV_NONE && trackinfo_open(t); /* the panel only exists on the DECK view */
    for (int d = 0; d < DECKS; d++) {
        if (s_lb_has[d] && s_lb_until[d] && t >= s_lb_until[d]) label_clear(d);
        label_row row = { 0, 0, 0, 0 };
        pj_label fit;
        az_rect rect = { 0, 0, 0, 0 };
        int can = jl_on && g_surf[d] && s_lv != LV_NONE && !info_up && label_row_of(s_lv, pm_on, d, s_alt, &row); /* no surface: no label */
        int show = can && s_lb_has[d], draw = 0;
        atomic_store(&g_lb_can[d], can);
        if (show) {
            rect = label_rect(&row, label_fit(C, &row, &s_lb[d], &fit));
            draw = !s_lb_ok[d] || !label_same(&fit, &s_lb_drawn[d]) || memcmp(&rect, &s_lb_rect[d], sizeof rect) != 0;
            if (draw) { /* what paint draws is in place before the surface shows or repaints */
                pthread_mutex_lock(&g_mu);
                g_lb_pub[d] = fit;
                g_row_pub[d] = row;
                pthread_mutex_unlock(&g_mu);
                if (!s_lb_ok[d] || memcmp(&rect, &s_lb_rect[d], sizeof rect) != 0) C->surface_place(g_surf[d], rect);
                s_lb_drawn[d] = fit;
                s_lb_rect[d] = rect;
                s_lb_ok[d] = 1;
            }
        }
        if (show != s_lb_shown[d]) {
            s_lb_shown[d] = show;
            C->surface_show(g_surf[d], show);
            if (!show) s_lb_ok[d] = 0; /* paint again when it comes back */
        }
        if (draw) C->surface_redraw(g_surf[d]);
    }
}

/* ---- the jump: what a TRACK SEARCH press may do (UI thread) ------------------------------------ */

enum { JK_PREV, JK_NEXT, JK_CUE };

static struct {                       /* each deck's last jump, for the Status page */
    int valid, kind, result;
    unsigned seq;                     /* its request number (dj_request) */
    long t;                           /* UI clock */
    double delta;                     /* beats, signed */
    double other_rate[DECKS];         /* what its request told the check about each other deck (NAN: unknown) */
    double other_spb[DECKS];          /* ... and that deck's grid seconds per beat (NAN: unknown) */
} s_lj[DECKS];
static atomic_uint g_verdict[DECKS];  /* worker -> tick: a deck's last verdict, request number << 3 | DJ_EV_* (0 = none) */
static atomic_int g_scan_req;         /* UI -> worker: look for the deck objects again (the row went on) */
static atomic_int g_scan_go;          /* worker -> scan thread: read the deck program's memory for the objects now */

static pa_state s_pa;                 /* the pending actions of the four decks (pending.c); only tick touches it */
static pa_world s_world;              /* the world the last tick built for them */
static mv_ui s_mv[DECKS];             /* F1: is each deck's position moving (the press-time paused / playing choice); build_world only */
static uint32_t s_mv_cid[DECKS];      /* the track id s_mv was kept for */
static int s_sd[SIDES] = { -1, -1 };  /* the deck each side showed at the last tick */
static unsigned s_vd_seen[DECKS];     /* the last g_verdict value tick took */
static uint32_t s_fired_seen[DECKS];  /* the last dj_fired_seq tick took */
static unsigned s_imm_seq[DECKS];     /* the request number of a paused jump (it has no slot) whose verdict is not in */
static atomic_uint g_ds_verdict[DECKS]; /* worker -> tick: a deck's last start verdict, request number << 3 | DS_EV_* (0 = none) */
static unsigned s_dv_seen[DECKS];     /* the last g_ds_verdict value tick took */
static unsigned s_park_seq[DECKS];    /* the request number of a cue's parking jump whose verdict is not in (0 = none) */
static struct {                       /* each deck's last cue result, for the Status page */
    char words[40];
    long t;                           /* UI clock; 0 = none */
} s_cue_last[DECKS];
static ap_ev s_aq[SIDES][8];          /* the SHIFT + pad events the ring gave tick, for cue_event */
static int s_aq_n[SIDES];
static uint32_t s_dfired_seen[DECKS]; /* the last ds_fired_seq tick took */

static void read_deck(int deck, az_deck_info *di)
{
    memset(di, 0, sizeof *di);
    di->size = sizeof *di;
    if (C->deck_info(deck, di) != 0) {
        memset(di, 0, sizeof *di);
        di->size = sizeof *di;
    }
    di->title[sizeof di->title - 1] = 0;
}

/* 1.0.2 (review F8): the deck holds the track poll_decks saw (its content id AND its title: browser tracks all have id 0) */
static int same_track(int deck, const az_deck_info *di)
{
    return di->content_id == s_cid[deck] && title_key(di->title) == s_title[deck];
}

/* The numbers the worker's self-check compares, in track seconds, from this deck's grid (UI thread: it owns the
 * track data). For both kinds of request: other_spb_s[o], the grid seconds per beat of each other deck o at its
 * position, NAN when its grid is not ready (and for the deck itself). For an immediate (paused) request also delta_s,
 * spb_s, rate and other_rate[o] (the live bpm against the grid). A timed request's rates are the worker's job: it
 * works them out from the live bpm at the call. 0 when they cannot be worked out (no request then). */
static int fill_expect(int deck, const pa_deck *pd, jump_req *r)
{
    const track_data *td = &s_td[deck];
    int ok = 1;
    if (!r->timed) {
        double p0 = pd->p;
        double t0 = beat_to_ms(td->ms, td->nbeats, p0), t1 = beat_to_ms(td->ms, td->nbeats, p0 + 1.0);
        double pt = p0 + r->delta_beats;
        double tt = beat_to_ms(td->ms, td->nbeats, pt), tt1 = beat_to_ms(td->ms, td->nbeats, pt + 1.0);
        r->delta_s = (tt - t0) / 1000.0;
        r->spb_s = (tt1 - tt) / 1000.0;
        r->rate = pd->bpm * ((t1 - t0) / 1000.0) / 60.0;
        ok = isfinite(r->delta_s) && r->spb_s > 0.0 && isfinite(r->spb_s) && r->rate > 0.0 && isfinite(r->rate);
    }
    for (int o = 0; o < DECKS; o++) {
        if (!r->timed) r->other_rate[o] = NAN;
        r->other_spb_s[o] = NAN;
        if (o == deck || !s_have[o] || !s_loaded[o] || s_force[o]) continue;
        az_deck_info od;
        read_deck(o, &od);
        /* the other deck's track data are for the track the reader found: not for one loaded since */
        if (od.loaded == 1 && same_track(o, &od) && isfinite(od.pos_s) && od.pos_s >= 0.0 && od.bpm > 0.0 && isfinite(od.bpm)) {
            const track_data *ot = &s_td[o];
            double op = beat_pos(ot->ms, ot->nbeats, od.pos_s * 1000.0);
            double spb = (beat_to_ms(ot->ms, ot->nbeats, op + 1.0) - beat_to_ms(ot->ms, ot->nbeats, op)) / 1000.0;
            double rr = od.bpm * spb / 60.0;
            if (!r->timed && isfinite(rr) && rr > 0.0) r->other_rate[o] = rr;
            if (isfinite(spb) && spb > 0.0) r->other_spb_s[o] = spb;
        }
    }
    return ok;
}

/* The reader's answer for the deck's track now loaded (ST_*), ST_WAIT while it has not answered the current ask. */
static int reader_state(int deck)
{
    pthread_mutex_lock(&g_mu);
    int st = g_res[deck].seq == g_want[deck].seq ? g_res[deck].state : ST_WAIT;
    pthread_mutex_unlock(&g_mu);
    return st;
}

/* The one label that is not the engine's: a press that finds its side's deck unknown (D12), and a request the deck
 * program refused after the engine had accepted it. */
static void note_label(int deck, int state, const char *words, int hold_ms)
{
    pj_label l;
    memset(&l, 0, sizeof l);
    l.state = state;
    l.icon = LI_NONE;
    l.chip = PHRASE_BAD_RGB;
    snprintf(l.words, sizeof l.words, "%s", words);
    l.count = -1;
    label_set(deck, &l, hold_ms);
}

/* 1 while the deck's label is a refusal or a verdict that is being held (the pending action's own label comes back
 * when the hold ends) */
static int label_held(int deck)
{
    return s_lb_has[deck] && s_lb_until[deck] && now_ms() < s_lb_until[deck];
}

/* Where an engine answer goes (UI thread). `before` is the deck's slot as it was before the engine call.
 * Order: withdraw the request being replaced or cancelled, ask for the new one, tell the engine what became of it,
 * then the label.
 *   - A withdrawal that finds the request claimed by the worker (DJ_CXL_CLAIMED) leaves the old action standing, as a jump on its
 *     way (D22): the slot is put back, marked fired, and nothing else of the answer is carried out.
 *   - A refused request frees the slot (pa_sent 0) and the label says Cancelled.
 * mode: AO_PRESS, AO_TICK (a count update never replaces a label that is being held) or AO_QUIET (no label: the mod
 * was switched off). */
enum { AO_PRESS, AO_TICK, AO_QUIET };
#ifdef PC_TEST
static void (*g_test_apply_hook)(int deck, const pa_out *o); /* tests: runs first in apply_out, to race the worker */
#endif

static void cue_last_set(int deck, const char *words)
{
    snprintf(s_cue_last[deck].words, sizeof s_cue_last[deck].words, "%s", words);
    s_cue_last[deck].t = now_ms();
}

static void apply_out(int deck, const pa_out *o, const pa_slot *before, int mode)
{
    if (deck < 0 || deck >= DECKS) return;
#ifdef PC_TEST
    if (g_test_apply_hook) g_test_apply_hook(deck, o);
#endif
    int cx = DJ_CXL_GONE;
    if (o->cancel_seq) cx = o->cancel_ds ? ds_cancel(deck, o->cancel_seq) : dj_cancel(deck, o->cancel_seq);
    if (o->cancel_seq && cx == DJ_CXL_CLAIMED) { /* DS_CXL_CLAIMED is the same value */
        /* the worker has the request (firing, being checked or called): the old action stands, as a jump or a start
         * on its way (D22). The slot is put back and marked fired; the verdict frees it. Nothing of the answer is
         * carried out. */
        s_pa.s[deck] = *before;
        pa_out fo;
        if (o->cancel_ds) pa_start_fired(&s_pa, deck, o->cancel_seq, (uint32_t)now_ms(), &fo);
        else pa_fired(&s_pa, deck, o->cancel_seq, (uint32_t)now_ms(), &fo);
        if (fo.label && mode != AO_QUIET) label_set(deck, &fo.lab, fo.hold_ms);
        if (fo.label && before->kind == PA_CUE) cue_last_set(deck, fo.lab.words);
        return;
    }
    /* withdrawn, or gone with no call: nothing is in flight, the engine's view stands (a later verdict for the old
     * request number is ignored by its seq match) */
    if (o->req == PR_START) {
        ds_req r = o->ds;
        int seq = ds_request(deck, &r);
        pa_sent(&s_pa, deck, seq > 0 ? (uint32_t)seq : 0);
        if (seq <= 0) { /* refused: nothing waits */
            if (mode != AO_QUIET) note_label(deck, LB_CANCELLED, LBT_CANCELLED, LABEL_HOLD_MS);
            if (before->kind == PA_CUE) cue_last_set(deck, LBT_CANCELLED);
            return;
        }
    }
    if (o->req == PR_NOW || o->req == PR_AT || o->req == PR_PARK) {
        jump_req r = o->r;
        long t = now_ms();
        int seq = 0;
        if (fill_expect(deck, &s_world.d[deck], &r)) seq = dj_request(deck, &r, (uint32_t)t);
        if (o->req == PR_AT) pa_sent(&s_pa, deck, seq > 0 ? (uint32_t)seq : 0);
        if (o->req == PR_PARK) {
            if (seq > 0) {
                s_park_seq[deck] = (unsigned)seq;
                pa_park_sent(&s_pa, deck, (uint32_t)seq);
            } else { /* refused: nothing waits */
                pa_sent(&s_pa, deck, 0);
                if (mode != AO_QUIET) note_label(deck, LB_REFUSED, LBT_NOTREADY, LABEL_HOLD_MS);
                cue_last_set(deck, LBT_NOTREADY);
                return;
            }
        }
        if (seq <= 0) {
            /* a timed request that is refused ends the pending action; a paused one is dropped with no label (D15) */
            if (o->req == PR_AT && mode != AO_QUIET) note_label(deck, LB_CANCELLED, LBT_CANCELLED, LABEL_HOLD_MS);
            return;
        }
        if (o->req == PR_NOW) s_imm_seq[deck] = (unsigned)seq;
        s_lj[deck].seq = (unsigned)seq;
        s_lj[deck].valid = 1;
        s_lj[deck].kind = s_pa.s[deck].kind == PA_CUE ? JK_CUE : r.dir == JUMP_FWD ? JK_NEXT : JK_PREV;
        s_lj[deck].result = LJ_CHECKING;
        s_lj[deck].t = t;
        s_lj[deck].delta = r.delta_beats;
        memcpy(s_lj[deck].other_rate, r.other_rate, sizeof s_lj[deck].other_rate);
        memcpy(s_lj[deck].other_spb, r.other_spb_s, sizeof s_lj[deck].other_spb);
    }
    if (o->label && mode != AO_QUIET && !(mode == AO_TICK && o->hold_ms == 0 && label_held(deck)))
        label_set(deck, &o->lab, o->hold_ms);
    if (before->kind == PA_CUE && o->label && o->lab.state != LB_WAITS) cue_last_set(deck, o->lab.words); /* a result of the cue */
}

/* The engine call wrappers: the slot is copied first, for apply_out */
static void do_press(int deck, int press)
{
    pa_slot before = s_pa.s[deck];
    pa_out o;
    pa_press(&s_pa, deck, press, &s_world, &o);
    apply_out(deck, &o, &before, AO_PRESS);
}

static void do_cancel(int deck, int mode)
{
    pa_slot before = s_pa.s[deck];
    pa_out o;
    pa_cancel(&s_pa, deck, &o);
    apply_out(deck, &o, &before, mode);
}

/* 1.0.2 (review I1): a press that moves the deck it is for: a BEAT JUMP pad or button, or a HOT CUE pad that holds a cue
 * (an empty one stores a cue where the deck is, and holds one from then on). With QUANTIZE on such a move runs at the
 * deck's next beat, maybe the very bar a waiting jump is timed to, where the worker sees no move before its call. Read
 * before loop_event (a pad press does not change the pad mode). */
static int moves_deck(int d, int ev)
{
    if (ev == EV_JUMP_PLUS || ev == EV_JUMP_MINUS) return 1;
    if (ev < EV_PAD1 || ev > EV_PAD8) return 0;
    int mode = s_lsm[d].mode;
    if (mode == EV_MODE_BEATJUMP) return 1;
    if (mode != 0 && mode != EV_MODE_HOTCUE) return 0; /* the loop pads: the loop rules see those */
    uint8_t bit = (uint8_t)(1u << (ev - EV_PAD1));
    int held = (((s_have[d] ? s_td[d].hot : 0) | s_hot_new[d]) & bit) != 0;
    s_hot_new[d] |= bit;
    return held;
}

/* ... and ends the deck's waiting action, and a waiting start that plays to that deck. A fired one stands. */
static void cancel_for_move(int d)
{
    for (int x = 0; x < DECKS; x++) {
        const pa_slot *sl = &s_pa.s[x];
        if (sl->kind == PA_NONE || sl->fired) continue;
        if (x == d || ((sl->kind == PA_START || sl->kind == PA_CUE) && sl->ref == d)) do_cancel(x, AO_PRESS);
    }
}

/* The world of the engine: each deck as it is now (a fresh reading, not the tick's first), with the data the
 * reader found for the track now loaded. */
static void build_world(void)
{
    pa_world *w = &s_world;
    memset(w, 0, sizeof *w);
    int q = erp_led_quantize(s_led, s_led_len) != 0; /* no frame yet (-1): on */
    w->quantize = q;
    uint32_t t32 = (uint32_t)now_ms();
    w->now_ms = t32;
    for (int side = 0; side < SIDES; side++) { /* D13: MASTER is known only for the decks the sides show */
        int sd = deck_of_alt(side, s_alt[side]);
        if (sd >= 0 && erp_led_master(s_led, s_led_len, side)) w->master[sd] = 1;
    }
    for (int d = 0; d < DECKS; d++) {
        pa_deck *pd = &w->d[d];
        az_deck_info di;
        read_deck(d, &di);
        pd->cid = di.loaded == 1 ? di.content_id * 31u + (uint32_t)atomic_load(&g_load_gen[d]) : 0;
        pd->playing = di.playing == 1;
        if (pd->cid != s_mv_cid[d]) { /* another track: no step to compare with */
            s_mv_cid[d] = pd->cid;
            s_mv[d].have = 0;
        }
        /* the flag means "moved in the last 250 ms": for that long after a pause or a jump it reads 1 on a deck that stands */
        pd->standing = pd->playing && !mv_ui_step(&s_mv[d], pd->playing, di.loaded == 1, di.pos_s);
        pd->bpm = di.bpm;
        pd->p = NAN;
        pd->jump_state = dj_state(d);
        pd->start_state = ds_state(d);
        pd->hot_state = hc_state(d);
        pd->looping = s_loopkind[d] != LOOP_NONE || s_view[d].looping;
        uint32_t cm, now_w = (uint32_t)reader_ms(), age = 0;
        if (dj_last_call(d, &cm)) { /* the worker's clock (reader_ms) to this one: the age is what counts */
            pd->has_call = 1;
            age = now_w - cm;
        }
        if (ds_last_call(d, &cm) && (!pd->has_call || now_w - cm < age)) { /* a start's call counts as well (D20) */
            pd->has_call = 1;
            age = now_w - cm;
        }
        if (pd->has_call) pd->last_call_ms = t32 - age;
        if (di.loaded != 1) {
            pd->data = PD_EMPTY;
        } else if (!s_loaded[d] || s_force[d] || !same_track(d, &di)) {
            pd->data = PD_WAIT;
        } else if (s_have[d]) {
            pd->data = s_nruns[d] >= 1 ? PD_OK : PD_NOANALYSIS;
            pd->td = &s_td[d];
            pd->runs = s_runs[d];
            pd->nruns = s_nruns[d];
            if (di.pos_s >= 0.0 && isfinite(di.pos_s)) pd->p = beat_pos(s_td[d].ms, s_td[d].nbeats, di.pos_s * 1000.0);
            double ls_ms, ll;
            if (pd->looping && loop_get(&s_lsm[d], &ls_ms, &ll) && ll > 0.0) { /* the loop in beats, for a cue's event */
                pd->loop_start = beat_pos(s_td[d].ms, s_td[d].nbeats, ls_ms);
                pd->loop_len = ll;
            }
        } else {
            int st = reader_state(d);
            pd->data = st == ST_WAIT || st == ST_OK ? PD_WAIT : PD_NOANALYSIS;
        }
    }
}

/* The worker's word on the requests (tick step 2): a call that was started (dj_fired_seq) and each verdict go to the
 * engine, so no slot outlives its request. The verdict is read first: it is set after the fired number, so a verdict
 * seen here has its fired number visible when that is read next. */
static void take_worker_news(void)
{
    uint32_t t32 = (uint32_t)now_ms();
    for (int d = 0; d < DECKS; d++) {
        unsigned v = atomic_load(&g_verdict[d]);
        uint32_t fs = dj_fired_seq(d);
        if (fs && fs != s_fired_seen[d]) {
            s_fired_seen[d] = fs;
            pa_slot before = s_pa.s[d];
            pa_out o;
            pa_fired(&s_pa, d, fs, t32, &o);
            apply_out(d, &o, &before, AO_PRESS);
        }
        if (!v || v == s_vd_seen[d]) continue;
        s_vd_seen[d] = v;
        unsigned seq = v >> 3;
        int ev = (int)(v & 7);
        if (seq == s_lj[d].seq && s_lj[d].valid && s_lj[d].result == LJ_CHECKING) {
            switch (ev) {
            case DJ_EV_PASS: s_lj[d].result = LJ_OK; break;
            case DJ_EV_MISS: s_lj[d].result = LJ_MISSED; break;
            case DJ_EV_FAIL: s_lj[d].result = LJ_FAILED; break;
            default: s_lj[d].result = LJ_UNCHECKED; break; /* it ended with no verdict on the jump */
            }
        }
        pa_slot before = s_pa.s[d];
        pa_out o;
        if (s_park_seq[d] && seq == s_park_seq[d]) { /* a cue's parking jump */
            s_park_seq[d] = 0;
            pa_park_verdict(&s_pa, d, seq, ev, fs == seq, &o);
        } else if (seq == s_imm_seq[d]) { /* a paused jump has no slot: its miss and failure have their labels all the same (D10) */
            s_imm_seq[d] = 0;
            pa_immediate_verdict(ev, &o);
        } else {
            pa_verdict(&s_pa, d, seq, ev, fs == seq, &o); /* fs is read after the verdict: it is final for seq (F11) */
        }
        apply_out(d, &o, &before, AO_PRESS);
    }
    /* the starts the same way: the verdict first, then the fired number (it is stored before the call) */
    for (int d = 0; d < DECKS; d++) {
        unsigned v = atomic_load(&g_ds_verdict[d]);
        uint32_t fs = ds_fired_seq(d);
        if (fs && fs != s_dfired_seen[d]) {
            s_dfired_seen[d] = fs;
            pa_slot before = s_pa.s[d];
            pa_out o;
            pa_start_fired(&s_pa, d, fs, t32, &o);
            apply_out(d, &o, &before, AO_PRESS);
        }
        if (!v || v == s_dv_seen[d]) continue;
        s_dv_seen[d] = v;
        pa_slot before = s_pa.s[d];
        pa_out o;
        pa_start_verdict(&s_pa, d, v >> 3, (int)(v & 7), fs == (v >> 3), &o); /* F11, as for the jumps */
        apply_out(d, &o, &before, AO_PRESS);
    }
}

/* A pending action whose label was replaced by a refusal that has ended shows its own label again, with the count it
 * has now. */
static void restore_waits(long t)
{
    for (int d = 0; d < DECKS; d++) {
        const pa_slot *sl = &s_pa.s[d];
        if (sl->kind == PA_NONE || sl->fired) continue;
        if (!s_lb_has[d] || (s_lb_until[d] && t >= s_lb_until[d])) label_set(d, &sl->lab, 0);
    }
}

/* The mod's row, the TRACK SEARCH option, the SEARCH mode or the arm setting is off: what depends on it does not wait
 * (quietly: the mod shows nothing then). */
static void drop_pending(int ts, int search, int cue)
{
    for (int d = 0; d < DECKS; d++) {
        int k = s_pa.s[d].kind;
        if (k == PA_NONE || (k == PA_TS ? !ts : k == PA_CUE ? !cue : !search)) continue;
        do_cancel(d, AO_QUIET);
        if (s_pa.s[d].kind == PA_NONE) label_clear(d);
    }
}

/* The deck a side shows changed: the old deck's action is cancelled (the new deck is untouched). */
static void cancel_on_side_switch(void)
{
    for (int side = 0; side < SIDES; side++) {
        int nd = deck_of_alt(side, s_alt[side]);
        if (s_sd[side] >= 0 && s_sd[side] != nd) do_cancel(s_sd[side], AO_PRESS);
        s_sd[side] = nd;
    }
}

/* ---- the mod's row (UI thread) ------------------------------------------------------------------ */

static int s_en = 1;                   /* the mod's row as the last tick saw it */
static unsigned s_dsel_seen[SIDES];    /* F4: the last g_dsel_gen tick took */
static int s_dsel_want[SIDES];         /* F4: the deck (0 / 1 as in s_alt) the last DECK press asked for */
static long s_dsel_t[SIDES];           /* F4: when tick saw it */
static int s_dsel_on[SIDES];           /* F4: the side is between two decks */
static long s_reread_at[DECKS];        /* when the deck's hot cues are read from the stick again (0 = not asked) */
static int s_cue_gen[DECKS];           /* the last g_cue_res gen tick took, per deck */
static int s_cm_deck[SIDES] = { -1, -1 }; /* the deck whose pad cells a side's look was taken for (-1 none) */
static int s_arm_pad[SIDES] = { -1, -1 }, s_arm_deck[SIDES] = { -1, -1 }; /* what g_arm_pub shows, and since when: */
static uint32_t s_arm_t0[SIDES];

/* ---- the armed cue: the events of SHIFT + pad (UI thread) ----------------------------------------- */

/* The pad's cue is armed on the deck (or refused, with the reason on its label and in the Status page) */
static void do_arm(int side, int deck, int pad)
{
    int lit = erp_led_pad_lit(s_led, s_led_len, side, pad);
    uint32_t chip = lit == 1 ? erp_led_pad_rgb(s_led, s_led_len, side, pad) : PHRASE_BAD_RGB;
    double ms = 0.0;
    int known = cm_pos(&s_cm[deck], pad, &ms);
    pa_slot before = s_pa.s[deck];
    pa_out o;
    pa_arm(&s_pa, deck, pad, known, ms, chip, &s_world, &o);
    apply_out(deck, &o, &before, AO_PRESS);
    if (o.label && o.lab.state == LB_REFUSED) cue_last_set(deck, o.lab.words);
}

static int armed_on_pad(int deck, int pad)
{
    const pa_slot *sl = &s_pa.s[deck];
    return sl->kind == PA_CUE && sl->pad == pad && !sl->fired;
}

/* One event of the bus (armpress.h) for the side, run after build_world and the TRACK SEARCH presses */
static void cue_event(int side, const ap_ev *e)
{
    int dp = deck_of_alt(side, e->alt);
    if (dp < 0) dp = side; /* the side's deck was not known when the press began: its first deck */
    if (e->alt != s_alt[side] || s_dsel_on[side]) { /* the side moved to another deck: the press was for dp */
        if (e->kind == AP_ARM || e->kind == AP_PLAIN) {
            note_label(dp, LB_REFUSED, LBT_NOTREADY, LABEL_HOLD_MS);
            return;
        }
    }
    switch (e->kind) {
    case AP_ARM: do_arm(side, dp, e->pad); break;
    case AP_PLAIN:
        if (armed_on_pad(dp, e->pad)) do_cancel(dp, AO_PRESS);
        break;
    case AP_DELETE:
        if (armed_on_pad(dp, e->pad)) do_cancel(dp, AO_QUIET);
        cm_forget(&s_cm[dp], e->pad);
        label_clear(dp);
        break;
    case AP_VOID:
        if (armed_on_pad(dp, e->pad)) do_cancel(dp, AO_QUIET);
        note_label(dp, LB_CANCELLED, LBT_CANCELLED, LABEL_HOLD_MS);
        break;
    default: break;
    }
}

/* The pad cells say which pads hold a cue (the side shows cue pads of a known deck, no DECK press in between). A pad that
 * went lit was recorded on the deck just now: its position is the playhead at the press (cm_live_pos). A pad that went dark
 * is forgotten. Any change asks the reader for the files again, after CM_REREAD_MS. */
static void live_cues(long t, uint32_t t32, const az_deck_info *di)
{
    int quantize = erp_led_quantize(s_led, s_led_len) != 0;
    for (int side = 0; side < SIDES; side++) {
        int d = deck_of_alt(side, s_alt[side]);
        int showing = d >= 0 && erp_led_cue_mode(s_led, s_led_len, side) > 0 && !s_dsel_on[side] &&
                      atomic_load(&g_dsel_gen[side]) == s_dsel_seen[side];
        if (s_cm_deck[side] >= 0 && (!showing || s_cm_deck[side] != d)) {
            cm_led_lost(&s_cm[s_cm_deck[side]]); /* the next look at that deck is a baseline */
            s_cm_deck[side] = -1;
        }
        if (!showing) continue;
        uint8_t lit = 0;
        for (int k = 0; k < 8; k++)
            if (erp_led_pad_lit(s_led, s_led_len, side, k) == 1) lit |= (uint8_t)(1u << k);
        int m = cm_led(&s_cm[d], lit);
        s_cm_deck[side] = d;
        if (!m) continue;
        s_reread_at[d] = t + CM_REREAD_MS;
        if (!s_have[d] || !(di[d].pos_s >= 0.0) || !isfinite(di[d].pos_s)) continue;
        const track_data *td = &s_td[d];
        double pos_ms = di[d].pos_s * 1000.0, op = beat_pos(td->ms, td->nbeats, pos_ms);
        double spb = (beat_to_ms(td->ms, td->nbeats, op + 1.0) - beat_to_ms(td->ms, td->nbeats, op)) / 1000.0;
        double rate = di[d].bpm > 0.0 && isfinite(di[d].bpm) && spb > 0.0 && isfinite(spb) ? di[d].bpm * spb / 60.0 : 1.0;
        for (int k = 0; k < 8; k++) {
            if (!((m & 0xff) >> k & 1)) continue;
            double pos = cm_live_pos(pos_ms, di[d].playing == 1, rate, t32, atomic_load(&g_pad_t[side][k]), quantize, td->ms,
                                     td->nbeats);
            if (isfinite(pos)) cm_learn(&s_cm[d], k, pos);
        }
    }
}

/* The files' hot cues, read again by the reader (asked by live_cues): only the hot cue part of the deck's data changes. */
static void cue_reread(long t)
{
    for (int d = 0; d < DECKS; d++) {
        if (s_reread_at[d] && t >= s_reread_at[d]) {
            s_reread_at[d] = 0;
            atomic_fetch_add(&g_cue_ask[d], 1u);
        }
        struct cue_res r;
        pthread_mutex_lock(&g_mu);
        r = g_cue_res[d];
        pthread_mutex_unlock(&g_mu);
        if (r.gen == s_cue_gen[d] || !r.ok || r.seq != s_adopted[d] || !s_have[d]) continue;
        s_cue_gen[d] = r.gen;
        s_td[d].hot = r.hot;
        memcpy(s_td[d].hot_ms, r.hot_ms, sizeof s_td[d].hot_ms);
        cm_load_file(&s_cm[d], r.hot, r.hot_ms);
    }
}

/* A SHIFT + pad held for the delete: from ARM_COUNT_FROM_MS the deck's label counts down (the bus thread says when it began) */
static void hold_labels(uint32_t t32)
{
    for (int side = 0; side < SIDES; side++) {
        uint64_t h = atomic_load(&g_ap_hold[side]);
        if (!h) continue;
        int pad = (int)(h & 0xf) - 1, alt = (int)(h >> 4 & 0xf);
        int c = ap_hold_count(t32 - (uint32_t)(h >> 8));
        int deck = deck_of_alt(side, alt == 0xf ? -1 : alt);
        if (c <= 0 || pad < 0 || deck < 0) continue;
        pj_label l;
        memset(&l, 0, sizeof l);
        l.state = LB_WAITS;
        l.icon = LI_NONE;
        l.chip = erp_led_pad_lit(s_led, s_led_len, side, pad) == 1 ? erp_led_pad_rgb(s_led, s_led_len, side, pad) : PHRASE_BAD_RGB;
        snprintf(l.words, sizeof l.words, "Delete Cue %c", 'A' + pad);
        l.count = c;
        label_set(deck, &l, ARM_HOLD_LABEL_MS);
    }
}

/* What the bus threads need to know of the armed cue of each side's deck: its pad and since when (the blink phase) */
static void publish_arm(uint32_t t32)
{
    for (int side = 0; side < SIDES; side++) {
        int d = deck_of_alt(side, s_alt[side]);
        uint64_t v = 0;
        if (d >= 0 && s_pa.s[d].kind == PA_CUE && !s_pa.s[d].fired) {
            int pad = s_pa.s[d].pad;
            if (s_arm_pad[side] != pad || s_arm_deck[side] != d) {
                s_arm_pad[side] = pad;
                s_arm_deck[side] = d;
                s_arm_t0[side] = t32;
            }
            v = ((uint64_t)s_arm_t0[side] << 8) | (uint64_t)(pad + 1);
        } else {
            s_arm_pad[side] = -1;
            s_arm_deck[side] = -1;
        }
        atomic_store(&g_arm_pub[side], v);
    }
}

static void tick(void)
{
    long t = now_ms();
    uint32_t t32 = (uint32_t)t;
    if (atomic_load(&g_hold) && t >= s_hold_until) atomic_store(&g_hold, 0);

    az_deck_info di[DECKS];
    int loaded[DECKS];
    poll_decks(t, di, loaded);
    adopt_results();
    read_leds(t32);
    live_cues(t, t32, di);
    cue_reread(t);
    hold_labels(t32);

    /* the buttons since the last tick, always taken from the ring (the pad mode counts even while no track is
     * shown). A side's loop buttons go to the deck the side shows (before the first LED frame: the side's first). */
    for (int side = 0; side < SIDES; side++) {
        int d = loop_deck(side);
        int page2 = erp_led_page2(s_led, s_led_len, side), quantize = erp_led_quantize(s_led, s_led_len);
        double pos_ms = di[d].pos_s >= 0.0 && isfinite(di[d].pos_s) ? di[d].pos_s * 1000.0 : 0.0;
        for (int ev; (ev = ev_pop(side)) != 0;) {
            ap_ev ae;
            if (ap_ev_unpack(ev, &ae)) { /* a SHIFT + pad event: cue_event takes it after the presses */
                if (s_aq_n[side] < 8) s_aq[side][s_aq_n[side]++] = ae;
                continue;
            }
            if (moves_deck(d, ev)) cancel_for_move(d); /* I1 */
            loop_event(&s_lsm[d], ev, page2, quantize, pos_ms, t32, s_have[d] ? &s_td[d] : NULL);
        }
    }

    /* each deck on its own: its count shows whenever its own data is ready, stopped or playing */
    for (int d = 0; d < DECKS; d++)
        calc_deck(d, &di[d], loaded[d], t32, &s_view[d]);

    /* The mod's row turned on again: jumping is armed again (a wrong alarm does not stop it for the set), and
     * the deck objects are looked for again if one is missing. */
    int en = enabled_now();
    if (en != s_en) {
        s_en = en;
        if (en) {
            dj_rearm();
            ds_rearm();
            atomic_store(&g_scan_req, 1);
        }
    }

    /* The pending actions (pending.c), in this order: a side that shows another deck cancels the old deck's action;
     * the worker's calls and verdicts reach the engine; the world is built; the TRACK SEARCH presses the filter took
     * out of the frames, each for the deck its side shows (s_alt, from the LED frame); the engine's tick for every
     * deck (the cancel rules, the count, a re-timed call); the labels. The row or the option off cancels everything. */
    cancel_on_side_switch();
    take_worker_news();
    pa_set_latency(&s_pa, ds_latency_ms() / 1000.0);
    pa_set_hot_latency(&s_pa, ds_hot_latency_ms() / 1000.0);
    build_world();
    int ts_on = ts_option_on(); /* a jump does not depend on the display gate */
    int sm = search_mode();
    int sr_phrase = sm == SR_PHRASE;
    if (!ts_on || !sr_phrase || !arm_on()) drop_pending(!ts_on, !sr_phrase, !arm_on());
    for (int side = 0; side < SIDES; side++) {
        int ev = atomic_exchange(&g_ts_ev[side], 0);
        int sev = atomic_exchange(&g_sr_ev[side], 0);
        /* 1.0.2 (review F4): a DECK press is read after the presses (it is counted first on the bus thread, so one in the
           same frame as a press is seen here). From it until the LED frame names that deck (at most DSEL_WAIT_MS), and in
           the tick that first sees it, the side is between two decks: which one a press is for is not known. */
        unsigned g = atomic_load(&g_dsel_gen[side]);
        int fresh = g != s_dsel_seen[side];
        if (fresh) {
            s_dsel_seen[side] = g;
            s_dsel_want[side] = atomic_load(&g_dsel_alt[side]);
            s_dsel_t[side] = t;
            s_dsel_on[side] = 1;
        } else if (s_dsel_on[side] && (t - s_dsel_t[side] >= DSEL_WAIT_MS || s_alt[side] == s_dsel_want[side])) {
            s_dsel_on[side] = 0;
        }
        int d = deck_of_alt(side, s_alt[side]);
        if (!ts_on) ev = TS_NONE;
        if (sm == SR_STOCK) sev = TS_NONE; /* an edge from before the row went back to Stock */
        if (s_dsel_on[side] && (ev != TS_NONE || sev != TS_NONE)) { /* taken, nothing happens, on neither deck */
            note_label(deck_of_alt(side, s_dsel_want[side]), LB_REFUSED, LBT_NOTREADY, LABEL_HOLD_MS);
            continue;
        }
        if (d < 0) { /* the side is not known yet: taken, nothing happens (D12: "Not ready" on the side's first deck) */
            if (ev != TS_NONE || sev != TS_NONE) note_label(side, LB_REFUSED, LBT_NOTREADY, LABEL_HOLD_MS);
            continue;
        }
        if (ev == TS_NEXT) do_press(d, PB_TS_NEXT);
        else if (ev == TS_PREV) do_press(d, PB_TS_PREV);
        if (sev != TS_NONE) {
            if (sm == SR_OFF) note_label(d, LB_REFUSED, LBT_SEARCHOFF, LABEL_HOLD_MS);
            else do_press(d, sev == TS_NEXT ? PB_S_FWD : PB_S_BACK);
        }
    }
    for (int side = 0; side < SIDES; side++) { /* the SHIFT + pad events of the bus, after the presses and before the engine ticks */
        for (int i = 0; i < s_aq_n[side]; i++) cue_event(side, &s_aq[side][i]);
        s_aq_n[side] = 0;
    }
    if (ts_on || sr_phrase || arm_on()) {
        for (int d = 0; d < DECKS; d++) {
            pa_slot before = s_pa.s[d];
            pa_out o;
            pa_tick(&s_pa, d, &s_world, &o);
            apply_out(d, &o, &before, AO_TICK);
        }
    }
    restore_waits(t);
    publish_arm(t32);

    apply_labels(t);

    if (atomic_exchange(&g_fresh, 0)) {
        C->request_redraw();
        flush_log();
    }
    /* The Status page's live lines: a repaint at most every PAGE_REFRESH_MS, and only while the page is
     * being drawn. The SDK has no callback for leaving a page, so "open" means it drew (or was entered)
     * within PAGE_ALIVE_MS; a closed page stops being drawn and the requests stop with it. */
    if (s_page_t && t - s_page_t < PAGE_ALIVE_MS && t - s_page_req >= PAGE_REFRESH_MS) {
        s_page_req = t;
        C->request_redraw();
    }
}

/* ---- the worker thread: the jump calls, their check, and the fallback scan -------------------- */

#define SCAN_DELAY_MS 3000 /* after the start: look for the deck objects if the hook missed one */
static int g_scan_delay_ms = SCAN_DELAY_MS;

#ifdef PC_TEST
static int scan_none(void *out[4], us_stats *st)
{
    (void)out;
    (void)st;
    return 0;
}
static int (*g_scan_fn)(void *out[4], us_stats *st) = scan_none;
#endif

static int scan_decks(void *out[4], void *play[4], void *cue[4], us_stats *st)
{
#ifdef PC_TEST
    for (int i = 0; i < 4; i++) play[i] = cue[i] = NULL;
    return g_scan_fn(out, st);
#else
    return unit_scan(out, play, cue, st);
#endif
}

/* Reads the deck program's memory (read-only) for the deck objects the hook missed and takes those of decks
 * that have none. One line to the log. */
static void run_scan(void)
{
    void *out[4] = { NULL, NULL, NULL, NULL }, *play[4] = { NULL, NULL, NULL, NULL }, *cue[4] = { NULL, NULL, NULL, NULL };
    us_stats st;
    char ids[16] = "";
    size_t n = 0;
    memset(&st, 0, sizeof st);
    long t0 = reader_ms();
    scan_decks(out, play, cue, &st);
    for (int id = 0; id < 4; id++) {
        if (play[id] && ds_state(id) == DS_OFF_NOT_CAPTURED) ds_captured(id, play[id]);
        if (cue[id] && hc_state(id) == HC_OFF_NOT_CAPTURED) hc_captured(id, cue[id]);
        if (!out[id]) continue;
        if (dj_state(id) == DJ_OFF_NOT_CAPTURED) dj_captured(id, out[id]);
        n += (size_t)snprintf(ids + n, sizeof ids - n, "%s%d", n ? " " : "", id);
    }
    rlog("scan: %d ranges, %llu MiB, %d ms, cand %d%s, decks %s", st.ranges, (unsigned long long)(st.bytes >> 20),
         (int)(reader_ms() - t0), st.candidates, st.capped ? " capped" : "", n ? ids : "none");
}

/* 1 when any of the four decks has no object: the worker then raises the scan (at most one extra scan when decks 3 and
 * 4 are really absent on this layout). */
static int not_captured(void)
{
    for (int d = 0; d < DECKS; d++)
        if (dj_state(d) == DJ_OFF_NOT_CAPTURED) return 1;
    return 0;
}

/* The scan has a thread of its own: it takes 0.3 to 2 s, and a worker that was in it could not make a queued call
 * until it was done (the call would then run with a beat count from a position the deck has left). The worker
 * only raises g_scan_go; this thread is the only caller of run_scan, so there is one scan at a time. It makes one
 * cheap core call a round, as the reader does, so that the SDK's harness can end it at a simulated reload. */
static void *scanner(void *arg)
{
    (void)arg;
    const struct timespec nap = { 0, 20 * 1000 * 1000 };
    for (;;) {
        reader_probe();
        if (atomic_exchange(&g_scan_go, 0) && enabled_now() && not_captured()) run_scan(); /* asked again: still needed? */
        nanosleep(&nap, NULL);
    }
    return NULL;
}

/* Every ms: the four decks' positions to dj_work (it makes the queued calls and runs the check) and the banners for
 * what it reports. It uses the kernel's clock (reader_ms), never the UI thread's. It calls deck_info (any thread)
 * and banner, nothing else of the core. When the deck objects are missing it raises g_scan_go (3000 ms after the
 * start, and each time the row went on); it never scans itself. */
#ifdef PC_TEST
static atomic_uint g_wpass; /* the worker's passes, counted (tests wait for one) */
static atomic_uintptr_t g_test_mid; /* tests: void (*)(const int ev[DECKS]), run between dj_work and ds_work */
#endif
static void *worker(void *arg)
{
    (void)arg;
    const struct timespec nap = { 0, 1000 * 1000 };
    long t_start = reader_ms();
    int timed = 0;
    for (;;) {
        double pos[DECKS], bpm[DECKS];
        int playing[DECKS];
        uint32_t cid[DECKS];
        for (int d = 0; d < DECKS; d++) {
            az_deck_info di;
            memset(&di, 0, sizeof di);
            di.size = sizeof di;
            int ok = C->deck_info(d, &di) == 0 && di.loaded == 1;
            ok = ok && isfinite(di.pos_s) && di.pos_s >= 0.0; /* 1.0.2 (review F7): an unknown position is no deck to judge */
            pos[d] = ok ? di.pos_s : 0.0;
            bpm[d] = ok ? di.bpm : 0.0;
            playing[d] = ok && di.playing == 1;
            /* a load or eject changes the id even when the new track has the same content id (0 for a browser track) */
            cid[d] = ok ? di.content_id * 31u + (uint32_t)atomic_load(&g_load_gen[d]) : 0;
        }
        long t = reader_ms();
        int ev[DECKS];
        int r = dj_work(pos, bpm, playing, cid, (uint32_t)t, ev);
        unsigned evseq[DECKS];
        for (int d = 0; d < DECKS; d++) evseq[d] = ev[d] != DJ_EV_NONE ? (unsigned)dj_ev_seq(d) : 0u;
        if (r == 1) {
            if (AZ_HAS(C, banner)) C->banner(MOD_ID, "Phrase Pilot: jump failed, jumping is off", 4000);
        } else if (r == 2) {
            /* D10: where a label can show, "Jump missed" replaces the banner (tick sets it from the verdict) */
            int label = 0;
            for (int d = 0; d < DECKS; d++)
                if (ev[d] == DJ_EV_MISS && atomic_load(&g_lb_can[d])) label = 1;
            if (!label && AZ_HAS(C, banner)) C->banner(MOD_ID, "Phrase Pilot: jump did not happen", 3000);
        }
#ifdef PC_TEST
        void (*mid)(const int *) = (void (*)(const int *))atomic_load(&g_test_mid);
        if (mid) mid(ev);
#endif
        int dev[DECKS];
        int dr = ds_work(pos, bpm, playing, cid, (uint32_t)t, dev);
        /* final review D: dj_work's verdicts are published only now, after ds_work has looked at the same snapshot. A cue's park
         * PASS comes from the pass whose snapshot first shows the jump: published before ds_work, the UI could queue the start
         * in time for this ds_work to see that jump on the deck and drop it. */
        for (int d = 0; d < DECKS; d++)
            if (ev[d] != DJ_EV_NONE) atomic_store(&g_verdict[d], evseq[d] << 3 | (unsigned)ev[d]);
        for (int d = 0; d < DECKS; d++)
            if (dev[d] != DS_EV_NONE) atomic_store(&g_ds_verdict[d], ds_ev_seq(d) << 3 | (unsigned)dev[d]);
        if (dr == 1 && AZ_HAS(C, banner)) C->banner(MOD_ID, "Phrase Pilot: a start moved another deck; Start with the phrase is off", 4000);
        int due = atomic_exchange(&g_scan_req, 0);
        if (!timed && t - t_start >= g_scan_delay_ms) timed = due = 1;
        if (due && enabled_now() && not_captured()) atomic_store(&g_scan_go, 1); /* not while the mod is off: the row on again asks */
#ifdef PC_TEST
        atomic_fetch_add(&g_wpass, 1u);
#endif
        nanosleep(&nap, NULL);
    }
    return NULL;
}

/* ---- the hook: the deck program builds one deck's object set; we note its facade --------------- */

/* The builder's signature is not known past its first two arguments (a set to fill, and a stack temporary that
 * holds the deck id at +8); all eight argument registers are passed on, as they came. */
typedef uintptr_t (*set_build_fn)(void *set, void *a1, void *a2, void *a3, void *a4, void *a5, void *a6, void *a7);
static set_build_fn orig_set_build;

/* Returns what the original returned (x0), whatever it is: a builder that returns something its caller uses must
 * not lose it here. A builder that returns nothing leaves garbage in x0, which the caller then ignores as before. */
static uintptr_t my_set_build(void *set, void *a1, void *a2, void *a3, void *a4, void *a5, void *a6, void *a7)
{
    /* the id is read before the original runs, from a1 (valid for this call only: never kept); an id past 3 is ignored */
    uint32_t id = 0xffffffffu;
    if (a1) memcpy(&id, (const char *)a1 + 8, sizeof id);
    uintptr_t ret = orig_set_build(set, a1, a2, a3, a4, a5, a6, a7);
    if (set && id <= 3) {
        dj_captured((int)id, *(void **)((char *)set + FW_SET_FACADE));
        ds_captured((int)id, *(void **)((char *)set + FW_SET_PLAYPAUSE));
        hc_captured((int)id, *(void **)((char *)set + FW_SET_CUECTL)); /* design §3.11: the pad call */
    }
    return ret;
}

#ifdef PC_TEST
/* ---- tests only (UI thread unless said) ---------------------------------------------------------- */

static struct {
    void *self;
    uint32_t beat;
    int dir, pause;
} g_tc[8];
static int g_tc_n;                              /* the calls made so far, under g_mu */
static void (*g_tc_hook)(void *, uint32_t, int); /* under g_mu */

/* stands in for the firmware's beat jump: records the call (worker thread), then lets the test move a deck */
static void test_call(void *self, uint32_t beat, int dir, int pause)
{
    pthread_mutex_lock(&g_mu);
    if (g_tc_n < 8) {
        g_tc[g_tc_n].self = self;
        g_tc[g_tc_n].beat = beat;
        g_tc[g_tc_n].dir = dir;
        g_tc[g_tc_n].pause = pause;
    }
    g_tc_n++;
    void (*hook)(void *, uint32_t, int) = g_tc_hook;
    pthread_mutex_unlock(&g_mu);
    if (hook) hook(self, beat, dir);
}

/* stands in for the firmware's play: records the call (worker thread), then lets the test react */
static struct {
    void *self;
    uint32_t a1, a2;
} g_pc[8];
static int g_pc_n;                               /* the play calls made so far, under g_mu */
static void (*g_pc_hook)(void *, uint32_t, uint32_t); /* under g_mu */
static void test_play(void *self, uint32_t a1, uint32_t a2)
{
    pthread_mutex_lock(&g_mu);
    if (g_pc_n < 8) {
        g_pc[g_pc_n].self = self;
        g_pc[g_pc_n].a1 = a1;
        g_pc[g_pc_n].a2 = a2;
    }
    g_pc_n++;
    void (*hook)(void *, uint32_t, uint32_t) = g_pc_hook;
    pthread_mutex_unlock(&g_mu);
    if (hook) hook(self, a1, a2);
}
int pj_test_play_calls(void)
{
    pthread_mutex_lock(&g_mu);
    int n = g_pc_n;
    pthread_mutex_unlock(&g_mu);
    return n;
}
int pj_test_play_call(int i, void **self, uint32_t *a1, uint32_t *a2)
{
    int ok = 0;
    pthread_mutex_lock(&g_mu);
    if (i >= 0 && i < g_pc_n && i < 8) {
        *self = g_pc[i].self;
        *a1 = g_pc[i].a1;
        *a2 = g_pc[i].a2;
        ok = 1;
    }
    pthread_mutex_unlock(&g_mu);
    return ok;
}
void pj_test_play_hook(void (*fn)(void *self, uint32_t a1, uint32_t a2))
{
    pthread_mutex_lock(&g_mu);
    g_pc_hook = fn;
    pthread_mutex_unlock(&g_mu);
}
void pj_test_capture_play(int deck_id, void *facade) { ds_captured(deck_id, facade); }

/* stands in for the firmware's pad call (design §3.11): records it (worker thread), then lets the test react */
static struct {
    void *self;
    uint32_t kind, beh, slip;
} g_hc[8];
static int g_hc_n;                          /* the pad calls made so far, under g_mu */
static void (*g_hc_hook)(void *, uint32_t); /* under g_mu */
static void test_hot(void *self, uint32_t kind, uint32_t beh, uint32_t slip)
{
    pthread_mutex_lock(&g_mu);
    if (g_hc_n < 8) {
        g_hc[g_hc_n].self = self;
        g_hc[g_hc_n].kind = kind;
        g_hc[g_hc_n].beh = beh;
        g_hc[g_hc_n].slip = slip;
    }
    g_hc_n++;
    void (*hook)(void *, uint32_t) = g_hc_hook;
    pthread_mutex_unlock(&g_mu);
    if (hook) hook(self, kind);
}
/* the vtable's jump slot is in the firmware's image, not in a test process: it reads as the function; any other word
 * (a test object's first word) is read directly */
static uintptr_t test_word(uintptr_t addr)
{
    if (addr == (uintptr_t)FW_CUECTL_VT + sizeof(uintptr_t) * FW_CUE_JUMP_SLOT) return (uintptr_t)FW_CUE_JUMP;
    return *(const volatile uintptr_t *)addr;
}
int pj_test_hot_calls(void)
{
    pthread_mutex_lock(&g_mu);
    int n = g_hc_n;
    pthread_mutex_unlock(&g_mu);
    return n;
}
int pj_test_hot_call(int i, void **self, uint32_t *kind)
{
    int ok = 0;
    pthread_mutex_lock(&g_mu);
    if (i >= 0 && i < g_hc_n && i < 8) {
        *self = g_hc[i].self;
        *kind = g_hc[i].kind;
        ok = g_hc[i].beh == HC_BEHAVIOUR && g_hc[i].slip == HC_SLIP;
    }
    pthread_mutex_unlock(&g_mu);
    return ok;
}
void pj_test_hot_hook(void (*fn)(void *self, uint32_t kind))
{
    pthread_mutex_lock(&g_mu);
    g_hc_hook = fn;
    pthread_mutex_unlock(&g_mu);
}
void pj_test_capture_cue(int deck_id, void *facade) { hc_captured(deck_id, facade); }
unsigned pj_test_ds_verdict(int deck) { return deck >= 0 && deck < DECKS ? atomic_load(&g_ds_verdict[deck]) : 0; }

double pj_test_last_other_rate(int deck, int other) { return s_lj[deck].other_rate[other]; }
double pj_test_last_other_spb(int deck, int other) { return s_lj[deck].other_spb[other]; }
int pj_test_last_jump(int deck) { return deck >= 0 && deck < DECKS && s_lj[deck].valid ? s_lj[deck].result : -1; }

int pj_test_jump_calls(void)
{
    pthread_mutex_lock(&g_mu);
    int n = g_tc_n;
    pthread_mutex_unlock(&g_mu);
    return n;
}

int pj_test_call(int i, void **self, uint32_t *beat, int *dir)
{
    int ok = 0;
    pthread_mutex_lock(&g_mu);
    if (i >= 0 && i < g_tc_n && i < 8) {
        *self = g_tc[i].self;
        *beat = g_tc[i].beat;
        *dir = g_tc[i].dir;
        ok = g_tc[i].pause == 0;
    }
    pthread_mutex_unlock(&g_mu);
    return ok;
}

void pj_test_call_hook(void (*fn)(void *self, uint32_t beat, int dir))
{
    pthread_mutex_lock(&g_mu);
    g_tc_hook = fn;
    pthread_mutex_unlock(&g_mu);
}

void pj_test_capture(int deck_id, void *facade) { dj_captured(deck_id, facade); }

unsigned pj_test_worker_passes(void) { return atomic_load(&g_wpass); }
void pj_test_worker_mid_hook(void (*fn)(const int *ev)) { atomic_store(&g_test_mid, (uintptr_t)fn); }

int pj_test_index_roots(void)
{
    pthread_mutex_lock(&g_mu);
    int r = g_stats.roots;
    pthread_mutex_unlock(&g_mu);
    return r;
}

void pj_test_set_scan(int (*fn)(void *out[4], us_stats *st), int delay_ms)
{
    g_scan_fn = fn;
    g_scan_delay_ms = delay_ms;
}

static int g_orig_ran, g_orig_saw;
static void *g_orig_args[8];
static uintptr_t test_orig(void *set, void *a1, void *a2, void *a3, void *a4, void *a5, void *a6, void *a7)
{
    void *a[8] = { set, a1, a2, a3, a4, a5, a6, a7 };
    memcpy(g_orig_args, a, sizeof a);
    g_orig_ran++;
    g_orig_saw = (dj_state(0) == DJ_OFF_NONE) | (dj_state(1) == DJ_OFF_NONE) << 1;
    return (uintptr_t)0x5eed1234u;
}

uintptr_t pj_test_hook_args(void *const args[8], void *seen[8], int *calls)
{
    g_orig_ran = g_orig_saw = 0;
    orig_set_build = test_orig;
    uintptr_t r = my_set_build(args[0], args[1], args[2], args[3], args[4], args[5], args[6], args[7]);
    memcpy(seen, g_orig_args, sizeof g_orig_args);
    *calls = g_orig_ran;
    return r;
}

int pj_test_hook(void *set, void *a1)
{
    g_orig_ran = g_orig_saw = 0;
    orig_set_build = test_orig;
    my_set_build(set, a1, NULL, NULL, NULL, NULL, NULL, NULL);
    return (g_orig_ran ? 1 : 0) | g_orig_saw << 1;
}

int pj_test_set(const char *key, int v)
{
    for (int i = 0; i < MS_N; i++)
        if (strcmp(MP_SETTINGS[i].key, key) == 0) {
            atomic_store(&g_set[i], mp_clamp(i, v));
            return 0;
        }
    return -1;
}
int pj_test_get(const char *key)
{
    for (int i = 0; i < MS_N; i++)
        if (strcmp(MP_SETTINGS[i].key, key) == 0) return atomic_load(&g_set[i]);
    return -1;
}
int pj_test_label(int deck, pj_label *out)
{
    if (deck < 0 || deck >= DECKS || !s_lb_has[deck]) return 0;
    *out = s_lb[deck];
    return 1;
}
int pj_test_layout(void) { return s_lv; }
unsigned pj_test_verdict(int deck) { return deck >= 0 && deck < DECKS ? atomic_load(&g_verdict[deck]) : 0; }
unsigned pj_test_cue_asks(int deck) { return deck >= 0 && deck < DECKS ? atomic_load(&g_cue_ask[deck]) : 0; }
int pj_test_cue_pos(int deck, int pad, double *ms) { return deck >= 0 && deck < DECKS && cm_pos(&s_cm[deck], pad, ms); }
void pj_test_cue_event(int side, int kind, int pad, int alt)
{
    if (side < 0 || side >= SIDES) return;
    ap_ev e = { kind, pad, alt };
    ev_push(side, ap_ev_pack(&e));
}
void pj_test_apply_hook(void (*fn)(int deck, const pa_out *o)) { g_test_apply_hook = fn; }

/* one deck as the last tick saw it (deck 0..3) */
int pc_test_view(int deck, deck_view *v)
{
    if (deck < 0 || deck >= DECKS) {
        memset(v, 0, sizeof *v);
        return 0;
    }
    *v = s_view[deck];
    return s_view[deck].valid;
}
#endif

/* ---- the Mod Menu page (UI thread): a snapshot of what the mod knows, painted by status_page.c ---- */

static mp_layout s_layout; /* the last page drawn (UI thread) */
static int s_focus = -1;   /* the knob's pick, -1 = none */

/* A setting changed on the page (UI thread; only on a core without rows for every setting): kept, saved in the cfg and
 * through its row when it has one (so the row and the page agree; the core runs the row's on_change later, and not at
 * all when the row already had the value), and the page repainted */
static void set_change(int i, int v)
{
    if (i < 0 || i >= MS_N) return;
    v = mp_clamp(i, v);
    atomic_store(&g_set[i], v);
    if (AZ_HAS(C, cfg_set)) C->cfg_set(MOD_ID, MP_SETTINGS[i].key, v);
    if (g_row[i] >= 0 && AZ_HAS(C, row_set)) C->row_set(g_row[i], v);
    C->request_redraw();
}

/* A setting's row changed (UI thread, after the core saved it): kept for every thread and mirrored in the cfg, which
 * init reads for a setting whose row reads 0 only because Phrase Pilot is off. Phrase Pilot switched on: its settings'
 * rows read their own values again, so they are taken (and mirrored) once more. */
static void on_row_change(int value, void *user)
{
    int i = (int)(intptr_t)user;
    if (i < 0 || i >= MS_N) return;
    int v = mp_clamp(i, value);
    atomic_store(&g_set[i], v);
    if (AZ_HAS(C, cfg_set)) C->cfg_set(MOD_ID, MP_SETTINGS[i].key, v);
    if (i == MS_ENABLED && v)
        for (int k = 0; k < MS_N; k++) {
            if (k == MS_ENABLED || g_row[k] < 0) continue;
            int rv = mp_clamp(k, C->row_value(g_row[k]));
            if (atomic_exchange(&g_set[k], rv) != rv && AZ_HAS(C, cfg_set)) C->cfg_set(MOD_ID, MP_SETTINGS[k].key, rv);
        }
    C->request_redraw();
}

static void on_enter(void *user)
{
    (void)user;
    s_focus = -1;
    s_page_t = now_ms(); /* the page is open: tick starts the repaints */
}

/* The layout line of the Status page. The page is a Mod Menu screen, so the view is taken as the DECK view. */
static int label_mode_now(void)
{
    if (atomic_load(&g_set[MS_LABEL]) == 0) return SL_OFF_ROW;
    if (C->ui_theme() != 0) return SL_OFF_THEME;
    int lv = vm_layout(AZ_VIEW_DECK, C->deck_count(), 0, atomic_load(&g_vb));
    return lv == LV_TWO ? SL_TWO : lv == LV_FOUR ? SL_FOUR : SL_OFF_TAP;
}

static void on_draw(az_draw *d, az_rect a, void *user)
{
    (void)user;
    status_index ix;
    status_deck dk[DECKS];
    memset(dk, 0, sizeof dk);
    pthread_mutex_lock(&g_mu);
    ix.scanning = g_stats.scanning;
    ix.roots = g_stats.roots;
    ix.files = g_stats.files;
    ix.entries = g_stats.entries;
    ix.unreadable = g_stats.unreadable;
    ix.index_ms = g_stats.index_ms;
    for (int s = 0; s < 2; s++) {
        ix.lib_n[s] = g_stats.lib_n[s];
        ix.lib_ms[s] = g_stats.lib_ms[s];
    }
    for (int s = 0; s < DECKS; s++) {
        int cur = g_res[s].seq == g_want[s].seq;
        dk[s].state = cur ? g_res[s].state : ST_WAIT;
        dk[s].via = cur ? g_res[s].via : VIA_NONE;
        dk[s].ms = g_res[s].ms;
        dk[s].nbeats = cur && g_res[s].state == ST_OK ? g_res[s].td.nbeats : 0;
        dk[s].nphr = cur && g_res[s].state == ST_OK ? g_res[s].td.nphr : 0;
        dk[s].cid = g_want[s].cid;
        snprintf(dk[s].file, sizeof dk[s].file, "%s", g_want[s].file);
    }
    pthread_mutex_unlock(&g_mu);
    long t = now_ms();
    for (int s = 0; s < DECKS; s++) {
        dk[s].have = s_have[s];
        dk[s].view = s_view[s];
        dk[s].is_end = s_is_end[s];
        dk[s].slip = s_loopkind[s] == LOOP_SLIP;
        dk[s].bpm = s_raw_bpm[s];
        dk[s].playing = s_raw_playing[s];
        dk[s].jump_state = dj_state(s);
        dk[s].lj_valid = s_lj[s].valid;
        dk[s].lj_next = s_lj[s].kind == JK_NEXT;
        dk[s].lj_cue = s_lj[s].kind == JK_CUE;
        dk[s].cue_pad = -1;
        const pa_slot *cs = &s_pa.s[s];
        if (cs->kind == PA_CUE && !cs->fired) {
            dk[s].cue_pad = cs->pad;
            dk[s].cue_ref = cs->ref;
            dk[s].cue_loop = cs->ev_kind == CE_LOOP_END;
            dk[s].cue_count = cs->lab.count;
        }
        if (s_cue_last[s].t) {
            snprintf(dk[s].cue_last, sizeof dk[s].cue_last, "%s", s_cue_last[s].words);
            dk[s].cue_last_age_ms = t - s_cue_last[s].t;
        }
        dk[s].lj_result = s_lj[s].result;
        dk[s].lj_delta = s_lj[s].delta;
        dk[s].lj_age_ms = t - s_lj[s].t;
    }
    s_page_t = t;
    ix.label_mode = label_mode_now();
    ix.start_off = ds_state(0) == DS_OFF_FAILED;
    ix.start_last_ms = ds_last_latency_ms();
    ix.start_med_ms = ds_latency_ms();
    int v[MS_N];
    for (int i = 0; i < MS_N; i++) v[i] = atomic_load(&g_set[i]);
    ix.cue_on = v[MS_ARM_CUE] != 0;
    ix.cue_last_ms = ds_hot_last_latency_ms();
    ix.cue_med_ms = ds_hot_latency_ms();
    if (g_rows_ok) mp_layout_status(a, C->row_height(d), &s_layout); /* the settings are Mod Menu rows */
    else mp_layout_make(a, C->row_height(d), &s_layout);
    C->draw_header(d, "Phrase Pilot");
    mp_paint(C, d, &s_layout, v, s_focus);
    status_paint(C, d, s_layout.status, &ix, dk);
}

static int on_input(const az_event *ev, void *user)
{
    (void)user;
    if (!ev) return 0;
    switch (ev->kind) {
    case AZ_EV_TAP: {
        int ch, i = mp_hit(&s_layout, ev->x, ev->y, &ch);
        if (i < 0) return 0;
        set_change(i, mp_tap_value(i, atomic_load(&g_set[i]), ch));
        return 1;
    }
    case AZ_EV_KNOB:
        if (g_rows_ok) return 0; /* no setting on the page to pick */
        s_focus = mp_knob(s_focus, ev->dir);
        C->request_redraw();
        return 1;
    case AZ_EV_CLICK:
        if (s_focus >= 0) set_change(s_focus, mp_click_value(s_focus, atomic_load(&g_set[s_focus])));
        else atomic_store(&g_rescan, 1); /* read the sticks again */
        return 1;
    default:
        return 0;
    }
}

static const az_screen_v1 PAGE = {
    .size = sizeof(az_screen_v1),
    .on_draw = on_draw,
    .on_input = on_input,
    .on_enter = on_enter,
    .user = NULL,
};

/* ---- lifecycle ------------------------------------------------------------------------------ */

/* 1.1.0 (b.sr, 2026-12-05): the settings are rows under the Phrase Pilot switch, so the Mod Menu's right pane shows
 * them as soon as the row is picked; Status is the last of them. Each row starts on the cfg's value (the 1.1.0 test
 * builds kept the settings there) until the DJ changes it; a value the core saved for the row wins. */
static void register_rows(void)
{
    static const char *const HELP[MS_N] = {
        [MS_ENABLED] = "TRACK SEARCH and SEARCH jump by phrase, on the bar. SHIFT + a lit pad arms its hot cue for the "
                       "phrase change.",
        [MS_TRACK_SEARCH] = "TRACK SEARCH jumps to the next or the previous phrase.",
        [MS_SEARCH] = "Phrase: repeat this phrase, skip the next one, or start a paused deck with the phrase. Stock: as "
                      "the deck. Off: a press does nothing.",
        [MS_ARM_CUE] = "SHIFT + a lit pad arms its hot cue for the phrase change. Off: SHIFT + pad as stock.",
        [MS_LABEL] = "The label on the waveform that shows where a jump goes.",
    };
    int ok = 1;
    for (int i = 0; i < MS_N; i++) {
        const mp_setting *st = &MP_SETTINGS[i];
        const int cur = atomic_load(&g_set[i]);
        az_row_v1 row;
        memset(&row, 0, sizeof row);
        row.size = sizeof row;
        row.key = st->key;
        row.label = st->label;
        row.parent = i == MS_ENABLED ? NULL : MP_SETTINGS[MS_ENABLED].key;
        row.help = HELP[i];
        if (st->choices) {
            row.kind = AZ_ROW_CHOICE;
            row.choices = st->choices;
            row.n_choices = st->nchoices;
            row.default_choice = cur;
        } else {
            row.kind = AZ_ROW_TOGGLE;
            row.flags = cur ? AZ_ROW_DEFAULT_ON : 0;
        }
        row.on_change = on_row_change;
        row.user = (void *)(intptr_t)i;
        g_row[i] = C->register_row(MOD_ID, &row);
        if (g_row[i] < 0) {
            ok = 0;
            C->log(MOD_ID, "no Mod Menu row %s (register_row refused): the settings stay on the page", st->key);
        }
    }
    az_row_v1 row;
    memset(&row, 0, sizeof row);
    row.size = sizeof row;
    row.key = "status";
    row.label = "Status";
    row.kind = AZ_ROW_SCREEN;
    row.parent = MP_SETTINGS[MS_ENABLED].key;
    row.screen = NULL; /* the register_screen page */
    row.help = "What Phrase Pilot knows: the armed cues, the jumps, the sticks and each deck's track.";
    if (C->register_row(MOD_ID, &row) < 0) C->log(MOD_ID, "no Status row (register_row refused)");
    /* the rows' own values. A setting's TOGGLE row reads 0 while Phrase Pilot is off: then the cfg's value stays */
    if (g_row[MS_ENABLED] >= 0) atomic_store(&g_set[MS_ENABLED], mp_clamp(MS_ENABLED, C->row_value(g_row[MS_ENABLED])));
    const int on = atomic_load(&g_set[MS_ENABLED]) != 0;
    for (int i = 0; i < MS_N; i++)
        if (i != MS_ENABLED && g_row[i] >= 0 && (on || MP_SETTINGS[i].choices))
            atomic_store(&g_set[i], mp_clamp(i, C->row_value(g_row[i])));
    g_rows_ok = ok;
}

static int init(const az_core_v1 *core)
{
    if (!core || core->abi != AZ_MOD_ABI) return 1;
    C = core;
    atomic_store(&g_stop, 0);
    atomic_store(&g_go, 0);
    atomic_store(&g_hide_ok, 0);
    if (!AZ_HAS(C, surface_create) || !AZ_HAS(C, surface_place) || !AZ_HAS(C, surface_show) ||
        !AZ_HAS(C, surface_redraw) || !AZ_HAS(C, view) || !AZ_HAS(C, deck_count) || !AZ_HAS(C, ui_theme) ||
        !AZ_HAS(C, deck_info) || !AZ_HAS(C, deck_title) || !AZ_HAS(C, thread_start)) {
        C->log(MOD_ID, "this core lacks a service phrase-pilot needs (AZ-MODS 1.2.3 or newer)");
        return 2;
    }
#ifdef PC_TEST
    dj_init(test_call);
    ds_init(test_play);
    hc_init(test_hot, test_word);
#else
    dj_init((dj_call_fn)(uintptr_t)FW_BEATJUMP); /* called, never hooked */
    ds_init((ds_call_fn)(uintptr_t)FW_PLAY);     /* the same */
    hc_init((hc_call_fn)(uintptr_t)FW_CUE_JUMP, NULL); /* the same; the vtable slot is read in place */
#endif
    pa_init(&s_pa);
    if (AZ_HAS(C, row_lookup)) g_row_pm = C->row_lookup("phase-meter");
    else C->log(MOD_ID, "no row_lookup: the Phase Meter row is not watched");
    for (int i = 0; i < MS_N; i++) {
        int v = MP_SETTINGS[i].def;
        if (AZ_HAS(C, cfg_get)) v = C->cfg_get(MOD_ID, MP_SETTINGS[i].key, v);
        atomic_store(&g_set[i], mp_clamp(i, v));
    }
    s_focus = -1;
    if (AZ_HAS(C, register_screen) && C->register_screen(MOD_ID, &PAGE) != 0)
        C->log(MOD_ID, "no Mod Menu page (register_screen refused)");
    for (int i = 0; i < MS_N; i++) g_row[i] = -1;
    g_rows_ok = 0;
    if (AZ_HAS(C, register_row) && AZ_HAS(C, row_value)) register_rows();
    else C->log(MOD_ID, "no Mod Menu rows: the settings are on the page, reached by the core's own list");
    /* the four label surfaces, in deck order (surface index = deck); they take no input and show only on the DECK view */
    int surf_logged = 0;
    for (int d = 0; d < DECKS; d++) {
        g_surf_desc[d] = (az_surface_v1){ sizeof(az_surface_v1), AZ_LAYER_OVER_EP147, AZ_VIEW_BIT(AZ_VIEW_DECK),
                                          on_label_paint, NULL, (void *)(intptr_t)d };
        g_surf[d] = C->surface_create(MOD_ID, &g_surf_desc[d]);
        if (!g_surf[d]) { /* the SDK allows 16 surfaces for all mods: another mod may have used them up. The mod goes on without labels */
            if (!surf_logged) C->log(MOD_ID, "no label surface (surface_create refused): no labels, jumps and starts work");
            surf_logged = 1;
            continue;
        }
        C->surface_show(g_surf[d], 0);
    }
    ts_init(&g_ts, TS_FWD_BIT, TS_BACK_BIT);
    ts_init(&g_sr, SR_FWD_BIT, SR_REV_BIT);
    if (!AZ_HAS(C, frame_filter) ||
        C->frame_filter(MOD_ID, (1u << AZ_BUS_ERP_IN) | AZ_FILTER_RAW, on_erp_in, NULL) != 0)
        C->log(MOD_ID, "no frame filter: loops are not seen");
    if (!AZ_HAS(C, frame_filter) || C->frame_filter(MOD_ID, 1u << AZ_BUS_ERP_IN, on_ts_filter, NULL) != 0)
        C->log(MOD_ID, "no TRACK SEARCH frame filter: TRACK SEARCH stays stock and SHIFT + pad cannot arm a cue");
    else
        atomic_store(&g_hide_ok, 1); /* a press can be hidden from the deck only through this filter */
    if (!AZ_HAS(C, touch_filter) || C->touch_filter(MOD_ID, on_touch, NULL) != 0)
        C->log(MOD_ID, "no touch filter: with four decks the label cannot tell 2/4 DECK from 4 DECK, so it stays hidden");
    if (!AZ_HAS(C, on_deck_event) || C->on_deck_event(MOD_ID, on_deck, NULL) != 0)
        C->log(MOD_ID, "no deck events: new tracks are noticed on the next tick");
    if (!AZ_HAS(C, lib_tracks)) C->log(MOD_ID, "no library from the core: tracks are found by file name");
    /* Logged before the threads start: from then on only tick logs, so no two threads log at
     * once (the SDK's harness log is not made for that). */
    C->log(MOD_ID, "loaded on %s", C->fw_tag ? C->fw_tag() : "?");
    g_ti_said = 0;
#ifndef PC_TEST /* the tests stand in for the watcher (pj_test_set_trackinfo) */
    static int s_ti_opened; /* the watcher and its descriptor are kept for the life of the deck program */
    int ti_go = 0;
    if (!atomic_load(&g_ti_on) && C->fw_tag && ti_fw_ok(C->fw_tag())) {
        if (s_ti_opened || ti_watch_open(&g_tiw) == 0) ti_go = s_ti_opened = 1;
        else C->log(MOD_ID, "cannot read /proc/self/mem: labels stay on top of TRACK INFO");
    }
#endif
    /* the threads after everything that can fail: a thread outlives a refused init */
    if (C->thread_start(MOD_ID, "phrase reader", reader, NULL) != 0) {
        C->log(MOD_ID, "thread_start refused");
        return 4;
    }
    if (C->thread_start(MOD_ID, "phrase worker", worker, NULL) != 0) {
        C->log(MOD_ID, "thread_start refused (worker)");
        atomic_store(&g_stop, 1); /* a thread outlives a refused init: the reader must not */
        return 5;
    }
    /* The scan thread is the third of the four a mod may have. A refusal leaves the mod working with no scan. */
    if (C->thread_start(MOD_ID, "phrase scan", scanner, NULL) != 0)
        C->log(MOD_ID, "thread_start refused (scan): the deck objects are found by the hook only");
#ifndef PC_TEST
    /* The fourth: TRACK INFO's watcher. A refusal leaves the labels on top of the panel, as before. */
    if (ti_go) {
        if (C->thread_start(MOD_ID, "track info", ti_watch_run, &g_tiw) == 0) atomic_store(&g_ti_on, 1);
        else C->log(MOD_ID, "thread_start refused (track info): labels stay on top of TRACK INFO");
    }
#endif
    /* The one hook, last of all (a claim cannot be undone: nothing after it may fail). A core that refuses it, or
     * does not have it, leaves the jump working; the worker's scan then looks for the deck objects. The test
     * build has no hook: a test stands in for it (pj_test_hook, pj_test_capture). */
#ifndef PC_TEST
    if (!AZ_HAS(C, claim_hook) ||
        C->claim_hook(MOD_ID, FW_SET_BUILD, (void *)my_set_build, (void **)&orig_set_build) != 0)
        C->log(MOD_ID, "no hook on the deck's object builder: the deck objects are found by reading memory");
#endif
    atomic_store(&g_go, 1); /* last: nothing after it can refuse init */
    return 0;
}

static const char *const FW_TAGS[] = { "ep147-9e9454e357389ece", NULL };

static const az_mod_v1 MOD = {
    .abi = AZ_MOD_ABI,
    .size = sizeof(az_mod_v1),
    .id = MOD_ID,
    .fw_tags = FW_TAGS,
    .init = init,
    .tick = tick,
    .on_frame = on_frame,
};

const az_mod_v1 *az_mod_v1_entry(void)
{
    return &MOD;
}
