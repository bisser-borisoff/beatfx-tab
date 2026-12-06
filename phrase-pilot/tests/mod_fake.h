/* SPDX-License-Identifier: GPL-3.0-only
 *
 * A fake core for the tests of phrase-jump.c (test_mod.c, test_mod_nofilters.c): the
 * services the mod calls, a simulated UI clock (the mod's tick reads CLOCK_MONOTONIC through
 * clock_gettime, as in the SDK's harness; the reader thread reads the kernel clock directly),
 * fake decks, fake sticks built with anlz_writer.h, and helpers to send ERP frames.
 *
 * One mod per process: the mod keeps its state in statics and its reader thread never ends, so
 * every test runs in a process of its own (the tests' main forks and execs itself per test).
 */
#ifndef PC_MOD_FAKE_H
#define PC_MOD_FAKE_H

#include <dirent.h>
#include <math.h>
#include <pthread.h>
#include <stdarg.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>
#include <dlfcn.h>
#include <fcntl.h>
#if defined(__linux__)
#include <sys/syscall.h>
#endif

#include "anlz_writer.h"
#include "armpress.h"
#include "azmod-mod.h"
#include "deckjump.h"
#include "deckstart.h"
#include "erp.h"
#include "hotcue.h"
#include "label.h"
#include "menupage.h"
#include "pending.h"
#include "phrase.h"
#include "deck_view.h"
#include "unitscan.h"

#define UN __attribute__((unused))

/* ---- what the mod exports for the tests (phrase-jump.c, PC_TEST) ---- */
char pc_test_media[512];
double pj_test_last_other_rate(int deck, int other);      /* deck's last request: the rate it carried for deck `other` (NAN: unknown; its own entry is NAN) */
double pj_test_last_other_spb(int deck, int other);       /* ... and that deck's grid seconds per beat (NAN: unknown) */
int pj_test_last_jump(int deck);                          /* LJ_* of the deck's last jump (Status page), -1 when none */
int pj_test_set(const char *key, int v);                  /* a setting changed as the page would (0), -1 for an unknown key */
int pj_test_get(const char *key);                         /* a setting's value, -1 for an unknown key */
int pj_test_jump_calls(void);                             /* the beat-jump calls the mod made (the recorder) */
int pj_test_call(int i, void **self, uint32_t *beat, int *dir); /* call i (0-based, first 8): 1 = it exists */
void pj_test_call_hook(void (*fn)(void *self, uint32_t beat, int dir)); /* runs on the worker thread in each call */
void pj_test_capture(int deck_id, void *facade);          /* stands in for the hook's capture */
uintptr_t pj_test_hook_args(void *const args[8], void *seen[8], int *calls); /* the wrapper with eight arguments; returns what it returned; seen = what the original got */
int pj_test_hook(void *set, void *a1); /* the hook's handler with a recording original; bit 0: it ran, bits 1, 2: deck 1, 2 captured when it did */
void pj_test_set_scan(int (*fn)(void *out[4], us_stats *st), int delay_ms); /* the fallback scan */
void pj_test_set_trackinfo(int (*fn)(long now_ms)); /* stands in for ti_poll (TI_OPEN 1, TI_CLOSED 0, TI_UNKNOWN -1); NULL = the real path */
int pj_test_index_roots(void); /* the sticks the reader has indexed */
unsigned pj_test_worker_passes(void); /* the worker's passes so far */
void pj_test_worker_mid_hook(void (*fn)(const int *ev)); /* runs on the worker thread in each pass, after dj_work (ev: its DJ_EV_* per deck), before ds_work */
int pc_test_view(int deck, deck_view *v);              /* one deck as the last tick saw it (deck 0..3); returns v->valid */
int pj_test_label(int deck, pj_label *out);               /* 1 = the deck has a label (shown or not; *out is it, as set, before fitting) */
unsigned pj_test_verdict(int deck); /* the worker's last verdict on the deck (request number << 3 | DJ_EV_*), 0 = none yet */
void pj_test_apply_hook(void (*fn)(int deck, const pa_out *o)); /* runs on the UI thread first in apply_out (the answer of the engine), to race the worker */
int pj_test_layout(void);                                 /* LV_*: the layout the last tick used */
int pj_test_play_calls(void);                             /* the play calls the mod made (the recorder) */
int pj_test_play_call(int i, void **self, uint32_t *a1, uint32_t *a2); /* play call i (0-based, first 8): 1 = it exists */
void pj_test_play_hook(void (*fn)(void *self, uint32_t a1, uint32_t a2)); /* runs on the worker thread in each play call */
void pj_test_capture_play(int deck_id, void *facade);    /* stands in for the hook's capture of the play/pause facade */
int pj_test_hot_calls(void);                              /* the pad calls the mod made (the recorder, design §3.11) */
int pj_test_hot_call(int i, void **self, uint32_t *kind); /* pad call i (0-based, first 8): 1 = it exists and had behaviour 0, slip 0 */
void pj_test_hot_hook(void (*fn)(void *self, uint32_t kind)); /* runs on the worker thread in each pad call */
void pj_test_capture_cue(int deck_id, void *facade);     /* stands in for the hook's capture of the cue facade */
void pj_test_cue_event(int side, int kind, int pad, int alt);   /* pushes an armpress event into the side's ring, as the bus thread will */
unsigned pj_test_cue_asks(int deck);                      /* the cue re-reads asked of the reader for the deck */
int pj_test_cue_pos(int deck, int pad, double *ms);       /* the deck's cue map: 1 = pad (0..7) is known, at *ms */
unsigned pj_test_ds_verdict(int deck);                    /* the worker's last start verdict on the deck (request number << 3 | DS_EV_*), 0 = none yet */

/* ---- checks ---- */
static int g_checks, g_fails;
#define CHECK(c)                                                                       \
    do {                                                                               \
        g_checks++;                                                                    \
        if (!(c)) {                                                                    \
            g_fails++;                                                                 \
            printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #c);                        \
        }                                                                              \
    } while (0)

/* ---- the clocks ---- */
static atomic_long g_sim_ms = 1000000; /* the UI thread's clock */

int clock_gettime(clockid_t id, struct timespec *ts)
{
    if (id == CLOCK_MONOTONIC) {
        long m = atomic_load(&g_sim_ms);
        ts->tv_sec = m / 1000;
        ts->tv_nsec = (m % 1000) * 1000000L;
        return 0;
    }
#if defined(__linux__)
    return (int)syscall(SYS_clock_gettime, id, ts);
#else
    uint64_t ns = clock_gettime_nsec_np(CLOCK_UPTIME_RAW);
    ts->tv_sec = (time_t)(ns / 1000000000u);
    ts->tv_nsec = (long)(ns % 1000000000u);
    return 0;
#endif
}

/* ---- open(): counts the stick files (USBANLZ) the mod's reader opens ---- */
static atomic_int g_anlz_opens;
int open(const char *path, int flags, ...)
{
    static int (*real_open)(const char *, int, ...);
    mode_t mode = 0;
    if (flags & O_CREAT) {
        va_list ap;
        va_start(ap, flags);
        mode = (mode_t)va_arg(ap, int);
        va_end(ap);
    }
    if (!real_open) real_open = (int (*)(const char *, int, ...))dlsym(RTLD_NEXT, "open");
    if (path && strstr(path, "USBANLZ")) atomic_fetch_add(&g_anlz_opens, 1);
    return real_open(path, flags, mode);
}

UN static long real_ms(void)
{
#if defined(__linux__)
    struct timespec ts;
    syscall(SYS_clock_gettime, CLOCK_MONOTONIC, &ts);
    return (long)ts.tv_sec * 1000 + ts.tv_nsec / 1000000;
#else
    return (long)(clock_gettime_nsec_np(CLOCK_UPTIME_RAW) / 1000000);
#endif
}

/* ---- the log: only the main thread may call it ---- */
static pthread_t g_main;
static char g_logv[256][200];
static int g_nlog, g_log_bad;

static void f_log(const char *id, const char *fmt, ...)
{
    (void)id;
    if (!pthread_equal(pthread_self(), g_main)) g_log_bad++;
    char line[200];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(line, sizeof line, fmt, ap);
    va_end(ap);
    if (g_nlog < 256) memcpy(g_logv[g_nlog], line, sizeof line);
    g_nlog++;
}
/* how many log lines contain s */
UN static int log_count(const char *s)
{
    int n = 0;
    for (int i = 0; i < g_nlog && i < 256; i++)
        if (strstr(g_logv[i], s)) n++;
    return n;
}

/* ---- the decks ---- */
struct fdeck {
    int loaded, playing;
    uint32_t cid;
    double bpm, pos_s;                /* the position at the anchor */
    int still;                        /* 1: the deck's flag may be 1 while it stands still (the F1 bug condition): no creep */
    long t_sim, t_real;               /* the anchor: the UI clock and the kernel clock (ms) at the last set */
    char title[128], file[128];
};
#define FAKE_CREEP 0.01               /* a playing fake deck advances 1% of real time: enough for the motion rules, negligible for timing */
static struct fdeck g_fd[4];
static pthread_mutex_t g_fd_mu = PTHREAD_MUTEX_INITIALIZER; /* the reader calls deck_info too */
static long g_title_stale_until;                            /* sim ms: deck 1's deck_title still names the old track */
static char g_title_stale_name[128];
static atomic_long g_rd_last, g_rd_gap_max;                 /* real ms between the reader thread's core calls */
static int g_title_vary;                                    /* deck 2's deck_title names a new file every call */

static atomic_int g_thr_calls;     /* deck_info calls made by threads other than the main one */
static atomic_int g_thread_starts; /* thread_start calls so far */
static int g_thread_refuse;        /* the Nth thread_start call is refused (0 = none) */
static int g_thread_refuse_ms;     /* ... after this long (a slow core: the threads started before run meanwhile) */

static int f_deck_info(int deck, az_deck_info *o)
{
    int size = o->size;
    memset(o, 0, sizeof *o);
    o->size = size;
    if (deck < 0 || deck > 3) return -1;
    if (!pthread_equal(pthread_self(), g_main)) {
        atomic_fetch_add(&g_thr_calls, 1);
        long n = real_ms(), l = atomic_exchange(&g_rd_last, n);
        if (l && n - l > atomic_load(&g_rd_gap_max)) atomic_store(&g_rd_gap_max, n - l);
    }
    int on_main = pthread_equal(pthread_self(), g_main);
    pthread_mutex_lock(&g_fd_mu);
    struct fdeck d = g_fd[deck];
    pthread_mutex_unlock(&g_fd_mu);
    if (d.playing && !d.still) /* a playing deck creeps: on the UI clock for the main thread, on the kernel clock for the others */
        d.pos_s += FAKE_CREEP * (double)((on_main ? atomic_load(&g_sim_ms) - d.t_sim : real_ms() - d.t_real)) / 1000.0;
    o->loaded = d.loaded;
    o->playing = d.playing;
    o->pad_mode = -1;
    o->content_id = d.cid;
    o->bpm = d.bpm;
    o->pos_s = d.pos_s;
    o->len_s = -1;
    snprintf(o->title, sizeof o->title, "%s", d.title);
    return 0;
}
static int f_deck_title(int deck, char *buf, int n)
{
    static int vary;
    if (deck < 0 || deck > 3) return 0;
    pthread_mutex_lock(&g_fd_mu);
    struct fdeck d = g_fd[deck];
    int v = g_title_vary && deck == 1 ? ++vary : 0;
    pthread_mutex_unlock(&g_fd_mu);
    if (deck == 0 && g_title_stale_until && atomic_load(&g_sim_ms) < g_title_stale_until)
        snprintf(buf, (size_t)n, "%s", g_title_stale_name);
    else if (v) snprintf(buf, (size_t)n, "vary%d", v);
    else snprintf(buf, (size_t)n, "%s", d.file[0] ? d.file : d.title);
    return (int)strlen(buf);
}
UN static void deck_set(int deck, int loaded, int playing, uint32_t cid, double bpm, double pos_s,
                        const char *title, const char *file)
{
    pthread_mutex_lock(&g_fd_mu);
    struct fdeck *d = &g_fd[deck];
    memset(d, 0, sizeof *d);
    d->loaded = loaded;
    d->playing = playing;
    d->cid = cid;
    d->bpm = bpm;
    d->pos_s = pos_s;
    d->t_sim = atomic_load(&g_sim_ms);
    d->t_real = real_ms();
    snprintf(d->title, sizeof d->title, "%s", title);
    snprintf(d->file, sizeof d->file, "%s", file);
    pthread_mutex_unlock(&g_fd_mu);
}
UN static void deck_pos(int deck, double ms)
{
    pthread_mutex_lock(&g_fd_mu);
    g_fd[deck].pos_s = ms / 1000.0;
    g_fd[deck].t_sim = atomic_load(&g_sim_ms);
    g_fd[deck].t_real = real_ms();
    pthread_mutex_unlock(&g_fd_mu);
}
UN static void deck_playing(int deck, int playing)
{
    pthread_mutex_lock(&g_fd_mu);
    struct fdeck *d = &g_fd[deck];
    if (d->playing && !d->still) /* the creep so far is kept */
        d->pos_s += FAKE_CREEP * (double)(atomic_load(&g_sim_ms) - d->t_sim) / 1000.0;
    d->t_sim = atomic_load(&g_sim_ms);
    d->t_real = real_ms();
    d->playing = playing;
    pthread_mutex_unlock(&g_fd_mu);
}
/* The F1 bug condition: the flag reads 1 ("moved in the last 250 ms") while the deck stands still. */
UN static void deck_still(int deck)
{
    deck_playing(deck, 1);
    pthread_mutex_lock(&g_fd_mu);
    g_fd[deck].still = 1;
    pthread_mutex_unlock(&g_fd_mu);
}
UN static double deck_pos_ms(int deck)
{
    pthread_mutex_lock(&g_fd_mu);
    double p = g_fd[deck].pos_s * 1000.0;
    pthread_mutex_unlock(&g_fd_mu);
    return p;
}
/* 1.0.2 (review F1): the worker ends a waiting request when the deck jumps more than a beat between two of its looks (a
 * hot cue). deck_walk carries a deck to ms in steps of at most 50 ms of track, each held until the worker has made two
 * passes (so it has looked at it; at most 100 ms, for a worker held in a test hook): to the worker the deck played there.
 * No tick runs meanwhile (a tick would see the move as a cue). */
UN static void deck_walk(int deck, double ms)
{
    double from = deck_pos_ms(deck);
    int n = (int)ceil(fabs(ms - from) / 50.0);
    for (int i = 1; i <= n; i++) {
        deck_pos(deck, from + (ms - from) * (double)i / (double)n);
        unsigned p0 = pj_test_worker_passes();
        long t0 = real_ms();
        while (pj_test_worker_passes() - p0 < 2u && real_ms() - t0 < 100) usleep(200);
    }
    if (n == 0) deck_pos(deck, ms);
}

/* ---- the library of stick 0 ---- */
static struct {
    uint32_t id;
    char title[128], path[700];
} g_lt[8];
static int g_nlt, g_lib_on;
static atomic_int g_lib_block, g_in_lib; /* the reader waits inside lib_tracks while g_lib_block */
static atomic_int g_lib_calls[2];        /* lib_tracks calls per stick */

static int f_lib_tracks(const char *id, int stick, int pl, int (*fn)(const az_track *, void *), void *user)
{
    (void)id;
    (void)pl;
    if (stick >= 0 && stick < 2) atomic_fetch_add(&g_lib_calls[stick], 1);
    if (atomic_load(&g_lib_block)) {
        atomic_store(&g_in_lib, 1);
        while (atomic_load(&g_lib_block)) usleep(1000);
    }
    if (!g_lib_on || stick != 0) return -1;
    for (int i = 0; i < g_nlt; i++) {
        az_track t = { sizeof t, g_lt[i].id, g_lt[i].title, "", "", "", g_lt[i].path, 128.0, 300.0 };
        if (fn(&t, user)) break;
    }
    return 0;
}

/* ---- rows ---- */
static az_row_v1 g_rows[8];
static int g_nrows, g_rowv[8], g_guardv[2], g_guard_handle[2] = { 100, 101 };
static atomic_int g_guard_touched; /* lookups and reads of Hide Track Title / Key in Track Title (the mod makes none since 0.2.0) */
/* every row, page, setting and banner call names the mod's id: phrase-pilot since 1.1.0 (was phrase-jump) */
static atomic_int g_id_seen, g_id_other; /* banners come from the worker too */
static void note_id(const char *id)
{
    atomic_fetch_add(&g_id_seen, 1);
    if (!id || strcmp(id, "phrase-pilot") != 0) atomic_fetch_add(&g_id_other, 1);
}
/* a row's saved value (azmod.conf), set before init: register_row starts the row on it instead of its default */
static struct { const char *key; int v; } g_rowpre[8];
static int g_nrowpre, g_row_sets;
UN static void row_preset(const char *key, int v)
{
    g_rowpre[g_nrowpre].key = key;
    g_rowpre[g_nrowpre++].v = v;
}
static int f_register_row(const char *id, const az_row_v1 *row)
{
    note_id(id);
    if (g_nrows >= 8) return -1;
    g_rows[g_nrows] = *row;
    g_rowv[g_nrows] = row->kind == AZ_ROW_CHOICE ? row->default_choice : (row->flags & AZ_ROW_DEFAULT_ON) != 0;
    for (int i = 0; i < g_nrowpre; i++)
        if (strcmp(g_rowpre[i].key, row->key) == 0) g_rowv[g_nrows] = g_rowpre[i].v;
    return g_nrows++;
}
static int row_index(const char *key)
{
    for (int i = 0; key && i < g_nrows; i++)
        if (strcmp(g_rows[i].key, key) == 0) return i;
    return -1;
}
static int g_pmv, g_pm_handle = 102; /* the core's Phase Meter row (key "phase-meter") */
static int f_row_value(int h)
{
    if (h == 100 || h == 101) atomic_fetch_add(&g_guard_touched, 1);
    if (h == 100) return g_guardv[0];
    if (h == 101) return g_guardv[1];
    if (h == 102) return g_pmv;
    if (h < 0 || h >= g_nrows) return -1;
    if (g_rows[h].kind != AZ_ROW_TOGGLE) return g_rowv[h];
    for (int p = h; p >= 0; p = row_index(g_rows[p].parent)) /* as the core: a TOGGLE reads 0 while a parent is off */
        if (g_rows[p].kind == AZ_ROW_TOGGLE && !g_rowv[p]) return 0;
    return 1;
}
/* row_set: saved, and on_change run (the core runs it after the save, on the UI thread) */
static int f_row_set(int h, int v)
{
    if (h < 0 || h >= g_nrows) return -1;
    g_row_sets++;
    g_rowv[h] = v;
    if (g_rows[h].on_change) g_rows[h].on_change(v, g_rows[h].user);
    return 0;
}
static int f_row_lookup(const char *key)
{
    if (strcmp(key, "hide-track-title") == 0 || strcmp(key, "deck-key-title") == 0) atomic_fetch_add(&g_guard_touched, 1);
    if (strcmp(key, "hide-track-title") == 0) return g_guard_handle[0];
    if (strcmp(key, "deck-key-title") == 0) return g_guard_handle[1];
    if (strcmp(key, "phase-meter") == 0) return g_pm_handle;
    return -1;
}
UN static int row_by_key(const char *key)
{
    for (int i = 0; i < g_nrows; i++)
        if (strcmp(g_rows[i].key, key) == 0) return i;
    return -1;
}

/* ---- surfaces ---- */
struct az_surface { int i; };
struct az_draw { int unused; };
static struct az_surface g_surfs[4];
static az_surface_v1 g_sdesc[4];
static az_rect g_splace[4];
static int g_nsurf, g_sshown[4], g_sshow_calls[4], g_sredraws[4];
static int g_surface_refuse; /* nonzero: surface_create fails (the SDK's 16 surfaces for all mods are used up) */
static az_surface *f_surface_create(const char *id, const az_surface_v1 *s)
{
    (void)id;
    if (g_surface_refuse || g_nsurf >= 4) return NULL;
    g_sdesc[g_nsurf] = *s;
    g_surfs[g_nsurf].i = g_nsurf;
    return &g_surfs[g_nsurf++];
}
static void f_surface_place(az_surface *s, az_rect r) { g_splace[s->i] = r; }
static void f_surface_show(az_surface *s, int on)
{
    g_sshown[s->i] = on;
    g_sshow_calls[s->i]++;
}
static void f_surface_redraw(az_surface *s) { g_sredraws[s->i]++; }

/* ---- the view, the theme, the page, the drawing ---- */
static int g_view = AZ_VIEW_DECK, g_decks = 2, g_theme;
static int f_view(void) { return g_view; }
static int f_deck_count(void) { return g_decks; }
static int f_ui_theme(void) { return g_theme; }
static const char *f_fw_tag(void) { return "ep147-9e9454e357389ece"; }
static atomic_int g_redraw_req; /* request_redraw calls (any thread) */
/* banner: any thread (the worker shows the jump banners) */
static pthread_mutex_t g_bn_mu = PTHREAD_MUTEX_INITIALIZER;
static int g_bn_n, g_bn_ms[8];
static char g_bn_txt[8][128];
static void f_banner(const char *id, const char *text, int ms)
{
    note_id(id);
    pthread_mutex_lock(&g_bn_mu);
    if (g_bn_n < 8) {
        snprintf(g_bn_txt[g_bn_n], sizeof g_bn_txt[0], "%s", text);
        g_bn_ms[g_bn_n] = ms;
    }
    g_bn_n++;
    pthread_mutex_unlock(&g_bn_mu);
}
UN static int banner_count(const char *s)
{
    int n = 0;
    pthread_mutex_lock(&g_bn_mu);
    for (int i = 0; i < g_bn_n && i < 8; i++)
        if (strstr(g_bn_txt[i], s)) n++;
    pthread_mutex_unlock(&g_bn_mu);
    return n;
}
UN static int banner_total(void)
{
    pthread_mutex_lock(&g_bn_mu);
    int n = g_bn_n;
    pthread_mutex_unlock(&g_bn_mu);
    return n;
}
UN static int banner_ms_of(const char *s)
{
    int ms = -1;
    pthread_mutex_lock(&g_bn_mu);
    for (int i = 0; i < g_bn_n && i < 8; i++)
        if (strstr(g_bn_txt[i], s)) ms = g_bn_ms[i];
    pthread_mutex_unlock(&g_bn_mu);
    return ms;
}
static void f_request_redraw(void) { atomic_fetch_add(&g_redraw_req, 1); }

/* ---- settings (cfg_get / cfg_set): an in-memory store; g_no_cfg leaves both out of the core ---- */
static struct { char key[32]; int v; } g_cfg[16];
static int g_ncfg, g_cfg_sets, g_no_cfg;
UN static void cfg_preset(const char *key, int v)
{
    for (int i = 0; i < g_ncfg; i++)
        if (strcmp(g_cfg[i].key, key) == 0) { g_cfg[i].v = v; return; }
    snprintf(g_cfg[g_ncfg].key, sizeof g_cfg[0].key, "%s", key);
    g_cfg[g_ncfg++].v = v;
}
UN static int cfg_value(const char *key) /* -1 = never set */
{
    for (int i = 0; i < g_ncfg; i++)
        if (strcmp(g_cfg[i].key, key) == 0) return g_cfg[i].v;
    return -1;
}
static int f_cfg_get(const char *id, const char *key, int def)
{
    note_id(id);
    int v = cfg_value(key);
    return v == -1 ? def : v;
}
static void f_cfg_set(const char *id, const char *key, int v)
{
    note_id(id);
    g_cfg_sets++;
    cfg_preset(key, v);
}

static az_screen_v1 g_page;
static int g_page_set;
static int f_register_screen(const char *id, const az_screen_v1 *s)
{
    note_id(id);
    g_page = *s;
    g_page_set = 1;
    return 0;
}

static struct {
    char s[120];
    uint32_t rgb;
    int x, y, px;
} g_text[256];
static int g_ntext, g_nfill, g_nline;
/* draw_image: how many calls since draw_reset, the last one's place and size, and the colour of its
 * most opaque pixel (the loop sign is orange) */
static int g_nimage, g_img_x, g_img_y, g_img_w, g_img_h;
static unsigned g_img_rgb;
static int f_image(az_draw *d, int x, int y, const unsigned char *rgba, int w, int h)
{
    (void)d;
    int best = -1;
    for (int i = 0; i < w * h; i++)
        if (rgba[i * 4 + 3] > best) {
            best = rgba[i * 4 + 3];
            g_img_rgb = (unsigned)rgba[i * 4] << 16 | (unsigned)rgba[i * 4 + 1] << 8 | rgba[i * 4 + 2];
        }
    g_nimage++;
    g_img_x = x;
    g_img_y = y;
    g_img_w = w;
    g_img_h = h;
    return 0;
}
static void f_fill(az_draw *d, int x, int y, int w, int h, uint32_t c)
{
    (void)d; (void)x; (void)y; (void)w; (void)h; (void)c;
    g_nfill++;
}
static void f_line(az_draw *d, int x0, int y0, int x1, int y1, int w, uint32_t c)
{
    (void)d; (void)x0; (void)y0; (void)x1; (void)y1; (void)w; (void)c;
    g_nline++;
}
static void f_text(az_draw *d, int x, int y, const char *s, int px, uint32_t c)
{
    (void)d;
    if (g_ntext < 256) {
        snprintf(g_text[g_ntext].s, sizeof g_text[0].s, "%s", s);
        g_text[g_ntext].rgb = c;
        g_text[g_ntext].x = x;
        g_text[g_ntext].y = y;
        g_text[g_ntext].px = px;
    }
    g_ntext++;
}
static int g_nrect, g_ncheck;
static struct { int x, y, size, on, hi; } g_check[16];
static void f_rect(az_draw *d, int x, int y, int w, int h, int lw, uint32_t c)
{
    (void)d; (void)x; (void)y; (void)w; (void)h; (void)lw; (void)c;
    g_nrect++;
}
static void f_checkbox(az_draw *d, int x, int y, int size, int on, int hi)
{
    (void)d;
    if (g_ncheck < 16) g_check[g_ncheck] = (__typeof__(g_check[0])){ x, y, size, on, hi };
    g_ncheck++;
}
static void f_header(az_draw *d, const char *t) { f_text(d, 0, 0, t, 20, 0); }
static int f_text_width(const char *s, int px) { return (int)strlen(s) * px * 3 / 5; }
static uint32_t f_color(int role) { return role == AZ_COL_BG ? 0 : 0xffffff; }
static int g_row_h = 48; /* what the core gives: 48 in most tests, 50 on the deck (core 1.2.8) */
static int f_row_height(az_draw *d) { (void)d; return g_row_h; }
UN static void draw_reset(void) { g_ntext = g_nfill = g_nline = g_nimage = g_nrect = g_ncheck = 0; }
UN static int text_has(const char *s)
{
    for (int i = 0; i < g_ntext && i < 256; i++)
        if (strstr(g_text[i].s, s)) return 1;
    return 0;
}
/* draws g_page in `area`, then taps the centre of the setting's row, or of its SEARCH button when choice >= 0 */
UN static void page_tap(az_rect area, int setting, int choice)
{
    az_draw *d = NULL;
    draw_reset();
    g_page.on_draw(d, area, g_page.user);
    mp_layout L;
    mp_layout_make(area, g_row_h, &L);
    az_rect r = choice >= 0 ? L.ctl[setting][choice] : L.row[setting];
    az_event e = { AZ_EV_TAP, 0, r.x + r.w / 2, r.y + r.h / 2 };
    CHECK(g_page.on_input(&e, g_page.user) == 1);
}

/* ---- the filter, deck events, threads ---- */
/* The first filter the mod registers (the RAW one, for the loops) is g_ffn; the second (the TRACK
 * SEARCH takeover, which edits frames) is g_ffn2. */
static unsigned g_fmask, g_fmask2;
static az_frame_fn g_ffn, g_ffn2;
static int g_nframe_filters, g_ntouch_filters; /* registrations made */
static int f_frame_filter(const char *id, unsigned m, az_frame_fn fn, void *u)
{
    (void)id; (void)u;
    g_nframe_filters++;
    if (!g_ffn) {
        g_fmask = m;
        g_ffn = fn;
    } else {
        g_fmask2 = m;
        g_ffn2 = fn;
    }
    return 0;
}
static az_touch_fn g_tfn;
static int f_touch_filter(const char *id, az_touch_fn fn, void *u)
{
    (void)id; (void)u;
    g_ntouch_filters++;
    g_tfn = fn;
    return 0;
}
/* a tap on a view button of the top bar (VB_2, VB_24, VB_4): down, then up, through the touch filter; always passed on */
UN static void view_tap(int vb)
{
    int x = vb == VB_2 ? 211 : vb == VB_24 ? 278 : 345;
    az_touch t = { 0, x, 33, 1 };
    CHECK(g_tfn && g_tfn(&t, NULL) == AZ_TOUCH_PASS);
    t.down = 0;
    CHECK(g_tfn && g_tfn(&t, NULL) == AZ_TOUCH_PASS);
}
static void (*g_deck_fn)(int, int, void *);
static int f_on_deck_event(const char *id, void (*fn)(int, int, void *), void *u)
{
    (void)id; (void)u;
    g_deck_fn = fn;
    return 0;
}
static int f_thread_start(const char *id, const char *name, void *(*fn)(void *), void *arg)
{
    (void)id; (void)name;
    pthread_t t;
    if (atomic_fetch_add(&g_thread_starts, 1) + 1 == g_thread_refuse) {
        if (g_thread_refuse_ms) usleep((useconds_t)g_thread_refuse_ms * 1000);
        return -1;
    }
    if (pthread_create(&t, NULL, fn, arg) != 0) return -1;
    pthread_detach(t);
    return 0;
}

/* The core with every service this mod can use. nofilters: no frame_filter, no row_lookup;
 * norows: no register_row, row_value (and a core that has register_screen). */
UN static void fake_core(az_core_v1 *c, int nofilters, int norows)
{
    memset(c, 0, sizeof *c);
    c->abi = AZ_MOD_ABI;
    c->size = sizeof *c;
    c->log = f_log;
    c->fw_tag = f_fw_tag;
    c->register_screen = f_register_screen;
    c->draw_header = f_header;
    c->draw_text = f_text;
    c->fill_rect = f_fill;
    c->draw_rect = f_rect;
    c->draw_checkbox = f_checkbox;
    c->draw_line = f_line;
    c->draw_image = f_image;
    c->color = f_color;
    c->row_height = f_row_height;
    c->text_width = f_text_width;
    c->request_redraw = f_request_redraw;
    c->deck_count = f_deck_count;
    c->deck_title = f_deck_title;
    c->ui_theme = f_ui_theme;
    c->view = f_view;
    c->surface_create = f_surface_create;
    c->surface_place = f_surface_place;
    c->surface_show = f_surface_show;
    c->surface_redraw = f_surface_redraw;
    c->deck_info = f_deck_info;
    c->on_deck_event = f_on_deck_event;
    c->thread_start = f_thread_start;
    c->banner = f_banner;
    c->lib_tracks = f_lib_tracks;
    if (!nofilters) {
        c->frame_filter = f_frame_filter;
        c->touch_filter = f_touch_filter;
        c->row_lookup = f_row_lookup;
    }
    if (!g_no_cfg) {
        c->cfg_get = f_cfg_get;
        c->cfg_set = f_cfg_set;
    }
    if (!norows) {
        c->register_row = f_register_row;
        c->row_value = f_row_value;
        c->row_set = f_row_set;
    }
}

/* ---- sticks ---- */
UN static void mkdirs(const char *path)
{
    char p[1024];
    snprintf(p, sizeof p, "%s", path);
    for (char *s = p + 1; *s; s++)
        if (*s == '/') {
            *s = 0;
            mkdir(p, 0755);
            *s = '/';
        }
    mkdir(p, 0755);
}

UN static void rm_tree(const char *path)
{
    DIR *d = opendir(path);
    if (d) {
        struct dirent *e;
        while ((e = readdir(d)) != NULL) {
            if (!strcmp(e->d_name, ".") || !strcmp(e->d_name, "..")) continue;
            char sub[1100];
            snprintf(sub, sizeof sub, "%s/%s", path, e->d_name);
            struct stat st;
            if (lstat(sub, &st) == 0 && S_ISDIR(st.st_mode)) rm_tree(sub);
            else unlink(sub);
        }
        closedir(d);
    }
    rmdir(path);
}

/* A new folder for the fake sticks, inside the build folder; pc_test_media is where the mod looks. */
UN static void media_make(void)
{
    char t[300];
    mkdir("out", 0755);
    mkdir("out/unit", 0755);
    snprintf(t, sizeof t, "out/unit/pcmedia.XXXXXX");
    if (!mkdtemp(t)) {
        perror("mkdtemp");
        exit(2);
    }
    if (!realpath(t, pc_test_media)) {
        perror("realpath");
        exit(2);
    }
}
UN static void media_drop(void) { rm_tree(pc_test_media); }

static void save(const struct file *f, const char *root, const char *rel, const char *ext)
{
    char dir[1100], file[1200];
    snprintf(dir, sizeof dir, "%s/PIONEER/USBANLZ/%s", root, rel);
    mkdirs(dir);
    snprintf(file, sizeof file, "%s/ANLZ0000.%s", dir, ext);
    FILE *o = fopen(file, "wb");
    if (!o) {
        perror(file);
        exit(2);
    }
    fwrite(f->b, 1, f->n, o);
    fclose(o);
}

/* One track of a fake stick: its .DAT (PPTH, PQTZ of nbeats at t0 + i * step ms) and .EXT (PPTH
 * and PSSI). ext: 0 no .EXT at all, 1 with phrases, 2 without a PSSI. */
/* hot cues track_write puts in the next .DAT it writes (a test sets them before add_downer and so on) */
static cue_entry g_tw_cue[8];
static int g_tw_ncue;
UN static void track_write(const char *root, const char *rel, const char *path, int nbeats, uint32_t t0,
                           uint32_t step, int mood, int end, const pssi_entry *phr, int nphr, int ext)
{
    static struct file f;
    static uint32_t ms[1400];
    for (int i = 0; i < nbeats && i < 1400; i++) ms[i] = t0 + step * (uint32_t)i;
    pmai(&f);
    ppth_ascii(&f, path);
    if (nbeats) pqtz(&f, ms, nbeats);
    if (g_tw_ncue) pcob(&f, 1, g_tw_cue, g_tw_ncue);
    done(&f);
    save(&f, root, rel, "DAT");
    if (!ext) return;
    pmai(&f);
    ppth_ascii(&f, path);
    if (ext == 1) pssi(&f, mood, end, phr, nphr, 1);
    done(&f);
    save(&f, root, rel, "EXT");
}

static const pssi_entry GIVE[17] = {
    { 1, 1, 0, 0, 0 },   { 65, 5, 1, 0, 0 },  { 97, 5, 1, 0, 0 },  { 129, 3, 0, 0, 0 },
    { 161, 2, 0, 0, 0 }, { 193, 5, 1, 0, 0 }, { 225, 5, 1, 0, 0 }, { 257, 2, 0, 0, 0 },
    { 321, 5, 1, 0, 0 }, { 353, 3, 0, 0, 0 }, { 385, 2, 0, 1, 0 }, { 417, 5, 1, 0, 0 },
    { 449, 5, 1, 0, 0 }, { 481, 5, 1, 0, 0 }, { 513, 5, 1, 0, 0 }, { 545, 3, 0, 0, 0 },
    { 609, 6, 0, 0, 0 },
};
static const pssi_entry DANIMAL[3] = { { 1, 1, 1, 0, 0 }, { 65, 5, 1, 0, 0 }, { 97, 5, 1, 0, 0 } };

#define GIVE_PATH "/Contents/Givemethat.mp3"
#define DA_PATH "/Contents/Digital Animal.mp3"
#define GIVE_MS(p) (51.0 + 469.0 * ((p)-1.0)) /* where beat p of Givemethat is, in ms */
#define DA_MS(p) (40.0 + 500.0 * ((p)-1.0))

UN static char *stick_root(void)
{
    static char r[700];
    snprintf(r, sizeof r, "%s/stickA", pc_test_media);
    return r;
}

/* Givemethat (633 beats from 51 ms, +469, mood high, end 632) and Digital Animal (300 beats from
 * 40 ms, +500, three phrases, end 200) on one stick; the library lists both (ids 101 and 102). */
UN static void std_sticks(int lib, int give_ext)
{
    media_make();
    const char *root = stick_root();
    track_write(root, "P000/00000001", GIVE_PATH, 633, 51, 469, 1, 632, GIVE, 17, give_ext);
    track_write(root, "P000/00000002", DA_PATH, 300, 40, 500, 1, 200, DANIMAL, 3, 1);
    g_lib_on = lib;
    g_nlt = 2;
    g_lt[0].id = 101;
    snprintf(g_lt[0].title, sizeof g_lt[0].title, "Givemethat");
    snprintf(g_lt[0].path, sizeof g_lt[0].path, "%s%s", root, GIVE_PATH);
    g_lt[1].id = 102;
    snprintf(g_lt[1].title, sizeof g_lt[1].title, "Digital Animal");
    snprintf(g_lt[1].path, sizeof g_lt[1].path, "%s%s", root, DA_PATH);
}
UN static void deck_give(int deck, int playing, double pos_ms)
{
    deck_set(deck, 1, playing, 101, 128.0, pos_ms / 1000.0, "Givemethat", "Givemethat");
}
UN static void deck_da(int deck, int playing, double pos_ms)
{
    /* the deck reports 128 BPM, as Givemethat: two decks that play in time (the grid is 500 ms a beat) */
    deck_set(deck, 1, playing, 102, 128.0, pos_ms / 1000.0, "Digital Animal", "Digital Animal");
}

/* ---- the mod and the time ---- */
static const az_mod_v1 *M;
static az_core_v1 g_core;

/* one UI tick, 33 ms later */
UN static void step(void)
{
    atomic_fetch_add(&g_sim_ms, 33);
    M->tick();
}
UN static void steps(int n)
{
    for (int i = 0; i < n; i++) step();
}
/* ticks (a little real time each, for the reader) until fn() or 20 s of real time; 1 = fn held */
UN static int until(int (*fn)(void))
{
    long t0 = real_ms();
    while (real_ms() - t0 < 20000) {
        step();
        if (fn()) return 1;
        usleep(2000);
    }
    return 0;
}
/* one deck's view: returns v->valid (a number exists for it) */
UN static int view_of(int side, deck_view *v) { return pc_test_view(side, v); }
UN static int first_valid(void)
{
    deck_view v;
    return view_of(0, &v);
}
UN static int second_valid(void)
{
    deck_view v;
    return view_of(1, &v);
}
UN static int valid_of(int side)
{
    deck_view v;
    return view_of(side, &v);
}
UN static int both_valid(void) { return first_valid() && second_valid(); }
/* the beats a deck counts: to the end of the loop turn in a loop of 4 beats or more, else to the next phrase */
UN static int vbeats(const deck_view *v) { return (int)ceil(v->loop_mod ? v->g : v->f); }
/* both decks at a beat of their own track (both play, so a position is all it takes) */
UN static void at_beats(double b0, double b1)
{
    deck_pos(0, GIVE_MS(b0));
    deck_pos(1, DA_MS(b1));
}

/* ---- the jump: fake deck objects (first word = the facade vtable, as dj_request checks) ---- */
static uintptr_t g_fac[4][4];
static uintptr_t g_pfac[4][4]; /* the play/pause facades (first word = their vtable, as ds_request checks) */
static uintptr_t g_cfac[4][4]; /* the cue facades (first word = their vtable, as hc_state checks) */
UN static void capture(int id)
{
    g_fac[id][0] = FW_FACADE_VT;
    pj_test_capture(id, g_fac[id]);
    g_pfac[id][0] = FW_PLAYPAUSE_VT;
    pj_test_capture_play(id, g_pfac[id]);
    g_cfac[id][0] = FW_CUECTL_VT;
    pj_test_capture_cue(id, g_cfac[id]);
}
UN static void capture_both(void)
{
    capture(0);
    capture(1);
}
UN static void capture_all(void)
{
    for (int i = 0; i < 4; i++) capture(i);
}
UN static int fac_deck(const void *self)
{
    for (int i = 0; i < 4; i++)
        if (self == (const void *)g_fac[i]) return i;
    return -1;
}
UN static int pfac_deck(const void *self)
{
    for (int i = 0; i < 4; i++)
        if (self == (const void *)g_pfac[i]) return i;
    return -1;
}
UN static int cfac_deck(const void *self)
{
    for (int i = 0; i < 4; i++)
        if (self == (const void *)g_cfac[i]) return i;
    return -1;
}
/* real-time wait (ms) until the mod has made n pad calls (worker thread). 1 = it has */
UN static int wait_hot_calls(int n)
{
    long t0 = real_ms();
    while (real_ms() - t0 < 3000) {
        if (pj_test_hot_calls() >= n) return 1;
        usleep(1000);
    }
    return 0;
}
/* real-time wait (ms) until the mod has made n play calls (worker thread). 1 = it has */
UN static int wait_play_calls(int n)
{
    long t0 = real_ms();
    while (real_ms() - t0 < 3000) {
        if (pj_test_play_calls() >= n) return 1;
        usleep(1000);
    }
    return 0;
}
/* the recorded call i: 1 = it exists; deck of its object in *deck */
UN static int call_at(int i, int *deck, uint32_t *beat, int *dir)
{
    void *self = NULL;
    if (!pj_test_call(i, &self, beat, dir)) return 0;
    *deck = fac_deck(self);
    return 1;
}
/* real-time wait (ms) until the mod has made n calls; the worker thread makes them. 1 = it has */
UN static int wait_calls(int n)
{
    long t0 = real_ms();
    while (real_ms() - t0 < 3000) {
        if (pj_test_jump_calls() >= n) return 1;
        usleep(1000);
    }
    return 0;
}
/* ---- ERP frames, sent through the captured filters as the bus thread would ---- */
#define FLEN 120
static unsigned char g_in[FLEN];
/* through both filters (the RAW one first, then the TRACK SEARCH one); the frame may be edited */
UN static void in_send_edit(void)
{
    if (g_ffn) CHECK(g_ffn(AZ_BUS_ERP_IN, g_in, FLEN, NULL) == AZ_FRAME_OK);
    if (g_ffn2) CHECK(g_ffn2(AZ_BUS_ERP_IN, g_in, FLEN, NULL) == AZ_FRAME_OK);
}
/* A SEARCH press on a side (forward = 1, back = 0): bit 0x01 / 0x02 of the TRACK SEARCH byte, through both filters, the
 * release, then one tick. sr_press expects the press to be taken (cleared in the frame), sr_press_stock expects it to pass. */
UN static void sr_press_gen(int side, int fwd, int taken)
{
    const unsigned char bit = fwd ? 0x01 : 0x02;
    g_in[0x0b + 8 * side] |= bit;
    in_send_edit();
    CHECK(((g_in[0x0b + 8 * side] & bit) == 0) == (taken != 0));
    g_in[0x0b + 8 * side] = 0;
    in_send_edit();
    step();
}
UN static void sr_press(int side, int fwd) { sr_press_gen(side, fwd, 1); }
UN static void sr_press_stock(int side, int fwd) { sr_press_gen(side, fwd, 0); }
UN static void in_send(void)
{
    unsigned char copy[FLEN];
    memcpy(copy, g_in, sizeof copy);
    in_send_edit();
    CHECK(memcmp(copy, g_in, sizeof copy) == 0); /* never edited */
}
/* hold bit in byte (side B is 8 bytes on), send */
UN static void in_hold(int side, int byte, int bit)
{
    g_in[byte + 8 * side] |= (unsigned char)(1u << bit);
    in_send();
}
UN static void in_release(int side, int byte, int bit)
{
    g_in[byte + 8 * side] &= (unsigned char)~(1u << bit);
    in_send();
}
UN static void in_press(int side, int byte, int bit)
{
    in_hold(side, byte, bit);
    in_release(side, byte, bit);
}
/* The LED frame a deck sends: quantize on, the loop light steady, BEAT LOOP page 1 (byte 0x10 is 0x07 on
 * both sides), each side on deck 1 / 2 (the low nibble of bytes 0x0c and 0x44 is 6; 9 = deck 3 / 4). The mod
 * shows nothing until it has seen one: before that it cannot tell which deck a side shows. A test changes
 * g_led_base and sends it again. */
UN static unsigned char g_led_base[120];
UN static int g_led_base_init;
UN static void led_send_base(void)
{
    if (!g_led_base_init) {
        g_led_base_init = 1;
        g_led_base[0x0c] = g_led_base[0x44] = 0x26;
    }
    g_led_base[0x0a] = 0xa8;
    g_led_base[0x10] = g_led_base[0x48] = 0x07;
    M->on_frame(AZ_BUS_ERP_LED, g_led_base, 120);
}
/* The cue pads of a side as the LED frame shows them (armed-cue/probe/report.md, P1): mode PADM_HOTCUE / PADM_GATECUE
 * writes the mode cell and 0xff at 0x0f; PADM_OTHER (0) a mode without cue pads (07 0c 07). A lit pad k (bit k of
 * lit) is 10 ff 00, an empty one 08 0b 04. Side B is 0x38 bytes on. Sends the frame. */
UN static void led_cue(int side, int mode, unsigned lit)
{
    int o = 0x38 * side;
    if (!g_led_base_init) {
        g_led_base_init = 1;
        g_led_base[0x0c] = g_led_base[0x44] = 0x26;
    }
    if (mode == PADM_OTHER) {
        g_led_base[o + 0x0e] = 0x07;
        g_led_base[o + 0x0f] = 0x0c;
        g_led_base[o + 0x10] = 0x07;
    } else {
        g_led_base[o + 0x0e] = mode == PADM_GATECUE ? 0x9b : 0x98;
        g_led_base[o + 0x0f] = 0xff;
    }
    for (int k = 0; k < 8; k++) {
        unsigned char *c = &g_led_base[o + 0x1e + 4 * k];
        if (lit >> k & 1) { c[0] = 0x10; c[1] = 0xff; c[2] = 0x00; }
        else { c[0] = 0x08; c[1] = 0x0b; c[2] = 0x04; }
        c[3] = 0;
    }
    led_send_base();
}
/* The pad byte of each side as a hand holds it: pad_edge sets and clears bits here, held_send puts them in the frame and
 * sends it through both filters, so a pad held across several frames stays down in each (a plain in_send_edit() after an
 * edit would send it as released). Returns the pad byte after the filters (a hidden pad's bit is clear). */
UN static unsigned char g_pads_down[2];
UN static unsigned held_send(int side)
{
    g_in[0x0e + 8 * side] = g_pads_down[side];
    in_send_edit();
    return g_in[0x0e + 8 * side];
}
/* SHIFT (bit 7 of byte 0x09 of the side) on or off, sent */
UN static void shift_set(int side, int on)
{
    if (on) g_in[0x09 + 8 * side] |= 0x80;
    else g_in[0x09 + 8 * side] &= (unsigned char)~0x80;
    held_send(side);
}
/* pad k (0..7) down or up, sent; 1 = the firmware saw the pad down in that frame */
UN static int pad_edge(int side, int k, int down)
{
    if (down) g_pads_down[side] |= (unsigned char)(1u << k);
    else g_pads_down[side] &= (unsigned char)~(1u << k);
    return (int)(held_send(side) >> k & 1u);
}
/* the LED frame (g_led_base) through on_frame, and the frame as the mod left it, in out[120] */
UN static void led_frame_out(unsigned char *out)
{
    memcpy(out, g_led_base, 120);
    out[0x0a] = 0xa8;
    out[0x10] = out[0x48] = 0x07;
    M->on_frame(AZ_BUS_ERP_LED, out, 120);
}
#define B_MODE 0x0d
#define B_PAD 0x0e
#define B_LOOP 0x0c
#define B_RELOOP 0x09

/* ---- the test driver: one process per test ---- */
typedef void (*test_fn)(void);
struct test_entry {
    const char *name;
    test_fn fn;
};

UN static int run_tests(int argc, char **argv, const struct test_entry *tests, int n, const char *suite)
{
    g_main = pthread_self();
    if (argc > 1) {
        for (int i = 0; i < n; i++)
            if (strcmp(argv[1], tests[i].name) == 0) {
                tests[i].fn();
                CHECK(g_log_bad == 0); /* C->log from the main thread only */
                printf("%s: %s, %d checks%s\n", g_fails ? "FAIL" : "ok", tests[i].name, g_checks,
                       g_fails ? " (see above)" : "");
                fflush(stdout);
                return g_fails ? 1 : 0;
            }
        fprintf(stderr, "no test %s\n", argv[1]);
        return 2;
    }
    int bad = 0;
    fflush(stdout);
    for (int i = 0; i < n; i++) {
        pid_t pid = fork();
        if (pid < 0) {
            perror("fork");
            return 2;
        }
        if (pid == 0) {
            execl(argv[0], argv[0], tests[i].name, (char *)NULL);
            _exit(127);
        }
        int st = 0;
        waitpid(pid, &st, 0);
        if (!WIFEXITED(st) || WEXITSTATUS(st) != 0) {
            printf("FAIL: %s did not pass (status %d)\n", tests[i].name, st);
            bad++;
        }
    }
    printf("%s: %d tests, %d failed\n", suite, n, bad);
    return bad ? 1 : 0;
}

#endif
