/* SPDX-License-Identifier: GPL-3.0-only
 * A model of the deck against the mod, for b.sr's rule (2026-12-12): the label and the stock
 * panel or tab must never show one over the other, whatever the order of taps and switches.
 *
 * The model deck, as the xwd captures of 2026-12-12 show it: a layout (2 DECK, 2/4 DECK, 4 DECK);
 * the Beat FX panel, open or closed, kept across layout and screen changes; TRACK INFO, opened
 * and closed by a tap at the top right, covering everything above the decks (no tap there
 * reaches the tab or the layout buttons) and closed by BROWSE; the screen, WAVEFORM or BROWSE.
 *
 * What the mod cannot know is drawn at random for each run, inside the assumptions it makes:
 *   - the deck acts on a layout button on press or on release, and on the tab and the handle
 *     on press or on release (b.sr's deck acts on release for all three; the mod must hold
 *     either way), 1 to 30 ms after the mod saw the finger land or EP147 saw it lift (the core offers a
 *     touch to mods before EP147, and only its landing);
 *   - the layout buttons' touch bounds: the drawn buttons with 0 to 10 px more outside, the
 *     splits between them 2 px either way (assumption: within the mod's margin box, and a
 *     landing 8 px inside a drawn button is a press of it);
 *   - the tab's touch zone up to 6 px inside the mod's, the handle's up to 6 px outside it
 *     (assumption: the mod's tab zone covers the deck's, its handle zone is covered by the
 *     deck's; measured on 2 DECK, moved by DECK4_DY on 4 DECK);
 *   - overlay ticks of 4 to 15 ms, or 20 to 60 ms on a busy deck; the core re-reads the layout
 *     every 30th overlay tick on WAVEFORM and at once when WAVEFORM comes back, and now and then
 *     reads no count; the mod ticks on an overlay tick at most every 33 ms (AZ-MODS 1.2.9);
 *   - TRACK INFO's watcher tells the mod 5 to 60 ms late (it looks every 50 ms).
 * A finger lands, holds 40 ms to 2.5 s and lifts on the same spot; the next lands 80 ms or more
 * later (one finger, no slides: the mod sees only landings, so a finger that slides off the
 * handle before lifting is outside what it can follow, as in 1.0).
 *
 * The rule, at every mod tick when no finger is down and the deck has not changed for 100 ms
 * (a change shows up at the latest one or two ticks later): if the label shows, WAVEFORM is up,
 * TRACK INFO is closed, the panel is closed and the label sits on the stock tab of the deck's
 * layout. And after each pause (8 s, longer than the mod's longest wait): the label shows
 * whenever it may, at the latest after one tap on the handle of the deck's layout (when the mod
 * could not tell the panel's state, it waits for such a tap: the safe side), unless the core's
 * last re-read found no deck count (hidden until the next). */
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "azmod-mod.h"
#include "geometry.h"
#include "panel_track.h"

static int g_fail, g_checks;

#define CHECK(cond)                                                                      \
    do {                                                                                 \
        g_checks++;                                                                      \
        if (!(cond)) {                                                                   \
            g_fail++;                                                                    \
            if (g_fail <= 10) printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond);     \
        }                                                                                \
    } while (0)

/* ---- a small seeded random source ---- */
static unsigned long long g_rng;
static unsigned rnd(unsigned n)
{
    g_rng = g_rng * 6364136223846793005ULL + 1442695040888963407ULL;
    return (unsigned)((g_rng >> 33) % n);
}
static int range(int a, int b) { return a + (int)rnd((unsigned)(b - a + 1)); }

static void trace(const char *fmt, ...);

/* ---- the model deck ---- */
enum { L_2, L_24, L_4 };
static long g_t;                 /* ms */
static int g_layout, g_panel_open, g_ti_open, g_on_wave = 1;
static long g_changed_at;        /* the deck's last change */
static int g_finger;             /* a finger is down */
static int g_flips;              /* screen changes so far */

typedef struct { int x0, x1, y0, y1; } box;
static int in_box(box b, int x, int y) { return x >= b.x0 && x <= b.x1 && y >= b.y0 && y <= b.y1; }

/* this run's deck */
static box g_lb[3];              /* the layout buttons' touch bounds: 2 DECK, 2/4 DECK, 4 DECK */
static box g_tab, g_handle;      /* on 2 DECK; DECK4_DY lower on 4 DECK */
static box g_ibox;               /* TRACK INFO's button (the "i", and its X while it is up) */
static int g_lb_on_release, g_panel_on_release;
static int g_busy;               /* slow overlay ticks */

static int decks_of(int l) { return l == L_4 ? 4 : 2; }
static int dy_of(int l) { return l == L_4 ? DECK4_DY : 0; }
static box lower(box b, int dy) { return (box){ b.x0, b.x1, b.y0 + dy, b.y1 + dy }; }
static void changed(void) { g_changed_at = g_t; }

static void new_deck(void)
{
    int s1 = 242 + range(-2, 2), s2 = 313 + range(-2, 2);
    int y0 = LB_Y0 - range(0, 10), y1 = LB_Y1 + range(0, 10);
    if (y0 < LAYOUT_Y0) y0 = LAYOUT_Y0;
    if (y1 > LAYOUT_Y1) y1 = LAYOUT_Y1;
    int x0 = LB2_X0 - range(0, 10), x1 = LB4_X1 + range(0, 10);
    g_lb[0] = (box){ x0, s1 - 1, y0, y1 };
    g_lb[1] = (box){ s1, s2 - 1, y0, y1 };
    g_lb[2] = (box){ s2, x1, y0, y1 };
    g_tab = (box){ range(TAB_TOUCH_X0, 1200), 1279, range(TAB_Y0, 240), range(281, TAB_Y1) };
    g_ibox = (box){ range(TI_BUTTON_X0 + 1, 1236), 1279, 0, range(46, TI_BUTTON_Y1) };
    g_handle = (box){ HANDLE_X0 - range(0, 6), HANDLE_X1 + range(0, 6), HANDLE_Y0 - range(0, 6),
                      HANDLE_Y1 + range(0, 6) };
    g_lb_on_release = rnd(2);
    g_panel_on_release = rnd(2);
    g_busy = rnd(8) == 0;
}

/* EP147 acting on a touch: on press (rel 0) or release (rel 1), as this run's deck does */
static void deck_touch(int x, int y, int rel)
{
    if (!g_on_wave) return;
    if (in_box(g_ibox, x, y)) { /* the "i" and, on TRACK INFO, its X: on release */
        if (rel) g_ti_open = !g_ti_open, changed(), trace("t %ld   deck: TRACK INFO %d", g_t, g_ti_open);
        return;
    }
    if (g_ti_open) return;
    if (rel == g_lb_on_release)
        for (int i = 0; i < 3; i++)
            if (in_box(g_lb[i], x, y)) {
                if (g_layout != i) g_layout = i, changed(), trace("t %ld   deck: layout %d", g_t, i);
                return;
            }
    if (rel != g_panel_on_release) return;
    int dy = dy_of(g_layout);
    if (!g_panel_open && in_box(lower(g_tab, dy), x, y)) g_panel_open = 1, changed(), trace("t %ld   deck: panel open", g_t);
    else if (g_panel_open && in_box(lower(g_handle, dy), x, y)) g_panel_open = 0, changed(), trace("t %ld   deck: panel closed", g_t);
}

/* EP147's queue: touches it gets 1 to 30 ms after the mod saw them */
typedef struct { long at; int x, y, rel; } ev;
static ev g_q[8];
static int g_nq;
static void queue(long at, int x, int y, int rel)
{
    if (g_nq < 8) g_q[g_nq++] = (ev){ at, x, y, rel };
}
static void run_queue(void)
{
    for (int i = 0; i < g_nq;) {
        if (g_q[i].at <= g_t) {
            ev e = g_q[i];
            g_q[i] = g_q[--g_nq];
            deck_touch(e.x, e.y, e.rel);
        } else {
            i++;
        }
    }
}

/* ---- the core ---- */
static int g_core_decks = 2, g_core_seen = 2; /* the count, and what the mod's last tick read */
static unsigned g_det;            /* overlay ticks on WAVEFORM */
static long g_mod_last = -1000;
/* the watcher: a look every 50 ms, now and then held up 100 to 450 ms more, rarely up to 2.5 s;
 * g_ti_since is its last look that still saw TRACK INFO as before its last change, g_ti_last
 * its last look (ti_watch_since, ti_watch_last) */
static int g_ti_seen;
static long g_ti_next, g_ti_last, g_ti_since;
/* the screen as the core sees it, and as it has published it to mods (after their ticks) */
static int g_core_wave = 1, g_view_pub = 1;
static long g_core_flip_at = -1;

static az_touch_fn g_tfn;
static az_frame_fn g_ffn;
static az_surface_v1 g_desc;
static int g_shown;
static az_rect g_place;
static int g_moved_while_shown;

static void f_log(const char *id, const char *fmt, ...)
{
    (void)id;
    char b[96];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(b, sizeof b, fmt, ap);
    va_end(ap);
    trace("t %ld   mod: %s", g_t, b);
}
static const char *f_fw(void) { return "ep147-test"; }
static int f_ff(const char *id, unsigned m, az_frame_fn fn, void *u) { (void)id; (void)m; (void)u; g_ffn = fn; return 0; }
static int f_tf(const char *id, az_touch_fn fn, void *u) { (void)id; (void)u; g_tfn = fn; return 0; }
/* the label is the first surface; its notches (the rest) follow it: test_mod checks them, the model watches they never
 * show without it */
static struct { az_rect r; int shown; } g_notches[NOTCHES];
static int g_nsurf;
static az_surface *f_screate(const char *id, const az_surface_v1 *s)
{
    (void)id;
    if (g_nsurf++) return g_nsurf - 2 < NOTCHES ? (az_surface *)&g_notches[g_nsurf - 2] : NULL;
    g_desc = *s;
    return (az_surface *)&g_desc;
}
static int notch_of(az_surface *s)
{
    for (int i = 0; i < NOTCHES; i++)
        if (s == (az_surface *)&g_notches[i]) return i;
    return -1;
}
static int notches_ok(void)
{
    for (int i = 0; i < NOTCHES; i++)
        if (g_notches[i].shown != g_shown || (g_shown && (g_notches[i].r.x != g_place.x - 1 ||
                                                         g_notches[i].r.y != g_place.y + (2 * i + 1) * NOTCH_H)))
            return 0;
    return 1;
}
static void f_splace(az_surface *s, az_rect r)
{
    int k = notch_of(s);
    if (k >= 0) {
        g_notches[k].r = r;
        return;
    }
    if (g_shown && (r.x != g_place.x || r.y != g_place.y)) g_moved_while_shown++;
    g_place = r;
}
static void f_sshow(az_surface *s, int on)
{
    int k = notch_of(s);
    if (k >= 0) g_notches[k].shown = on;
    else g_shown = on;
}
static void f_sredraw(az_surface *s) { (void)s; }
static int f_view(void) { return g_view_pub ? AZ_VIEW_DECK : AZ_VIEW_BROWSE; }
static int f_decks(void) { return g_core_decks; }

void bfx_test_set_trackinfo(int (*fn)(void));
void bfx_test_set_clock(long (*fn)(void));
void bfx_test_state(int out[6]);
static int fake_ti(void) { return g_ti_seen; }
static long fake_ti_since(void) { return g_ti_since; }
static unsigned g_ti_changes;
static unsigned fake_ti_changes(void) { return g_ti_changes; }
static long fake_ti_last(void) { return g_ti_last; }
void bfx_test_set_trackinfo_watch(long (*since)(void), unsigned (*changes)(void), long (*last)(void));
static long fake_clock(void) { return g_t; }

static long g_reread_at;
static void core_reread(void) { g_core_decks = rnd(40) == 0 ? 0 : decks_of(g_layout), g_reread_at = g_t; }

/* ---- the run ---- */
static const az_mod_v1 *M;
static unsigned long long g_deck_no;
static long g_bad_ti;
static long g_bad, g_checked, g_clear_taps, g_misses, g_pauses, g_unknown_ends, g_stall_retaps;
static long g_stall_at = -1; /* when the overlay thread last came back from being held up */
#define NTRACE 64
static char g_trace[NTRACE][120];
static int g_ntrace;
static void trace(const char *fmt, ...)
{
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(g_trace[g_ntrace % NTRACE], sizeof g_trace[0], fmt, ap);
    va_end(ap);
    g_ntrace++;
}
static void dump(const char *why)
{
    printf("  deck %llu: %s at t %ld: wave %d, TRACK INFO %d, panel %d, layout %d, core %d decks, label %s y %d; "
           "deck: layout on %s, panel on %s, split %d/%d\n",
           g_deck_no, why, g_t, g_on_wave, g_ti_open, g_panel_open, g_layout, g_core_decks, g_shown ? "shown" : "hidden",
           g_place.y, g_lb_on_release ? "release" : "press", g_panel_on_release ? "release" : "press", g_lb[1].x0,
           g_lb[2].x0);
    int m[6];
    bfx_test_state(m);
    printf("    mod: layout wait %d (%d ticks left, %d touches), handle wait %d, panel %d, dy %d\n", m[0], m[1], m[2],
           m[3], m[4], m[5]);
    for (int i = g_ntrace > NTRACE ? g_ntrace - NTRACE : 0; i < g_ntrace; i++) printf("    %s\n", g_trace[i % NTRACE]);
}

static int may_show(void) { return g_on_wave && !g_ti_open && !g_panel_open; }

static void watcher(void)
{
    if (g_t < g_ti_next) return;
    int was = g_ti_seen;
    g_ti_seen = g_ti_open;
    if (g_ti_seen != was) g_ti_since = g_ti_last, g_ti_changes++;
    g_ti_last = g_t;
    g_ti_next = g_t + 50 + (rnd(100) == 0 ? range(100, 450) : rnd(2000) == 0 ? range(500, 2500) : 0);
}

/* BROWSE (a button on the deck) and back. The core sees WAVEFORM come 5 to 25 ms late (the next
 * paint) and go up to 90 ms late (WAVE_SEEN_MS, or at once through BROWSE's own hook). */
static void screen_flip(void)
{
    g_on_wave = !g_on_wave;
    g_flips++;
    trace("t %ld %s", g_t, g_on_wave ? "WAVEFORM" : "BROWSE");
    if (!g_on_wave && g_ti_open) g_ti_open = 0;
    g_core_flip_at = g_t + (g_on_wave ? range(5, 25) : range(0, 90));
    changed();
}

/* One overlay tick: EP147's queue, the watcher, the core's view and re-read, the mod's tick,
 * the view published (AZ-MODS 1.2.9 publishes it after the mods' ticks), the rule. */
static void overlay_tick(void)
{
    g_t += !g_view_pub ? range(25, 35) : g_busy ? range(20, 60) : range(4, 15);
    if (rnd(1000) == 0) g_t += range(100, 500), g_stall_at = g_t; /* the overlay thread held up */
    run_queue();
    watcher();
    if (g_core_flip_at >= 0 && g_t >= g_core_flip_at) {
        g_core_flip_at = -1;
        if (g_core_wave != g_on_wave) {
            g_core_wave = g_on_wave;
            if (g_core_wave) core_reread();
        }
    }
    if (g_core_wave && ++g_det % 30 == 0) core_reread();
    int ticked = 0;
    if (g_t - g_mod_last >= 33) {
        g_mod_last = g_t;
        g_core_seen = g_core_decks;
        M->tick();
        ticked = 1;
    }
    g_view_pub = g_core_wave;
    if (!ticked) return;
    int visible = g_shown && g_view_pub; /* the core shows a surface only in its views */
    /* TRACK INFO opens on the lift of a landing the mod saw: never under the label, at any tick */
    if (visible && g_ti_open && g_bad_ti++ < 3) dump("the label showed over TRACK INFO");
    if (g_finger || g_nq || g_t - g_changed_at < 150) return;
    g_checked++;
    int ok = notches_ok() && (!visible || (may_show() && g_place.x == LABEL_X && g_place.y == LABEL_Y + dy_of(g_layout)));
    if (!ok && g_bad++ < 3) dump("the label showed where it must not");
}

static void wait_ms(long ms)
{
    long end = g_t + ms;
    while (g_t < end) overlay_tick();
}

/* A finger lands at x,y (the mod sees it at once, EP147 a little later), holds, lifts. */
static void tap_hold(int x, int y, long hold)
{
    trace("t %ld tap %d,%d hold %ld", g_t, x, y, hold);
    az_touch t = { 0, x, y, 1 };
    CHECK(g_tfn(&t, NULL) == AZ_TOUCH_PASS);
    g_finger = 1;
    int flips = g_flips;
    queue(g_t + range(1, 30), x, y, 0);
    /* now and then BROWSE is pressed while the finger is still down (another hand), but not on
     * the handle: that is the known limit of a finger held there */
    int on_handle = pt_on_touch(PT_UNKNOWN, x, y, 0) == PT_CLOSED || pt_on_touch(PT_UNKNOWN, x, y, DECK4_DY) == PT_CLOSED;
    if (hold >= 60 && !on_handle && rnd(25) == 0) {
        long a = range(20, (int)hold - 20);
        wait_ms(a);
        screen_flip();
        wait_ms(hold - a);
    } else {
        wait_ms(hold);
    }
    g_finger = 0;
    /* [assumption] as in JUCE, the lift goes to the control that got the landing: after a
     * screen change under the finger it acts on nothing */
    if (g_flips == flips) queue(g_t + range(1, 30), x, y, 1);
}
static void tap(int x, int y)
{
    tap_hold(x, y, rnd(20) ? range(40, 400) : range(1000, 2500));
}

static void random_tap(void)
{
    int dy = rnd(2) ? DECK4_DY : 0; /* either layout's spots, whatever the deck shows */
    switch (rnd(9)) {
    case 0: tap(range(TAB_X0 - 4, 1279), range(TAB_Y0 - 4, TAB_Y1 + 4) + dy); break;
    case 1: tap(range(HANDLE_X0 - 8, HANDLE_X1 + 8), range(HANDLE_Y0 - 8, HANDLE_Y1 + 8) + dy); break;
    case 2: tap(range(LB2_X0, LB2_X1), range(LB_Y0, LB_Y1)); break;
    case 3: tap(range(LB24_X0, LB24_X1), range(LB_Y0, LB_Y1)); break;
    case 4: tap(range(LB4_X0, LB4_X1), range(LB_Y0, LB_Y1)); break;
    case 5: tap(range(LAYOUT_X0 - 4, LAYOUT_X1 + 4), range(LAYOUT_Y0, LAYOUT_Y1 + 6)); break;
    case 6: tap(range(1195, 1279), range(0, 80)); break; /* "i", or TRACK INFO's X */
    default: tap(range(0, 1279), range(0, 799));
    }
}

/* The longest the mod may wait on its own: LAYOUT_TICKS mod ticks after the last layout touch
 * (each at least 33 ms, up to 60 ms on a busy deck), plus the core's re-read. */
#define PAUSE_MS 8000

static void pause_check(void)
{
    trace("t %ld pause", g_t);
    wait_ms(PAUSE_MS);
    g_pauses++;
    if (may_show() && !g_shown) g_clear_taps++;
    for (int k = 0; k < 4 && may_show() && !g_shown; k++) {
        /* a tap while the core knows no count is ambiguous (the mod stays hidden: the safe
         * side), so the check taps once the count is back and the mod has ticked */
        while (g_core_decks <= 0 || g_mod_last <= g_reread_at) overlay_tick();
        long at = g_t;
        trace("t %ld clear tap, core %d", g_t, g_core_decks);
        tap_hold((HANDLE_X0 + HANDLE_X1) / 2, (HANDLE_Y0 + HANDLE_Y1) / 2 + dy_of(g_layout), 100);
        wait_ms(PAUSE_MS);
        /* the overlay thread held up just after it: BROWSE may have come and gone unseen, so
         * the mod forgot the panel (the safe side); tap again */
        if (g_stall_at <= at || g_shown || !may_show()) break;
        g_stall_retaps++;
    }
    /* the mod's last tick found no deck count: hidden is the safe answer until the next */
    if (!g_shown && may_show() && g_core_seen <= 0) {
        g_unknown_ends++;
        return;
    }
    if (g_shown != may_show() && g_misses++ < 3) dump("after a pause the label is wrong");
}

static void run(unsigned long long seed, int steps)
{
    g_rng = seed;
    new_deck();
    for (int s = 0; s < steps; s++) {
        int r = (int)rnd(14);
        if (r == 0) {
            screen_flip();
        } else if (r == 1) {
            pause_check();
        } else {
            random_tap();
        }
        wait_ms(r == 0 ? range(5, 600) : range(80, 600)); /* BROWSE is a button: a tap may follow at once */
    }
}

int main(void)
{
    az_core_v1 core;
    memset(&core, 0, sizeof core);
    core.abi = AZ_MOD_ABI;
    core.size = sizeof core;
    core.log = f_log; core.fw_tag = f_fw;
    core.frame_filter = f_ff; core.touch_filter = f_tf;
    core.surface_create = f_screate; core.surface_place = f_splace;
    core.surface_show = f_sshow; core.surface_redraw = f_sredraw;
    core.view = f_view; core.deck_count = f_decks;

    bfx_test_set_clock(fake_clock);
    bfx_test_set_trackinfo(fake_ti);
    bfx_test_set_trackinfo_watch(fake_ti_since, fake_ti_changes, fake_ti_last);
    M = az_mod_v1_entry();
    CHECK(M->init(&core) == 0);
    CHECK(g_tfn != NULL && g_ffn != NULL);

    /* a usable report: ECHO 1 beat at 120.0 BPM, off */
    unsigned char f[128];
    memset(f, 0, sizeof f);
    f[0x54] = 0x01, f[0x55] = 0x10, f[0x56] = 0x0a;
    f[0x58] = 0xb0, f[0x59] = 0x04, f[0x5a] = 0xf4, f[0x5b] = 0x01, f[0x5d] = 0x57;
    f[0x1d] = 0xff;
    CHECK(g_ffn(AZ_BUS_MIXER_IN, f, (int)sizeof f, NULL) == AZ_FRAME_OK);

    /* BFX_DECKS=n for a longer run (600 by default, about 60 h of play) */
    const char *e = getenv("BFX_DECKS");
    int decks = e && atoi(e) > 0 ? atoi(e) : 600;
    const char *from = getenv("BFX_FROM"); /* to replay one deck: BFX_FROM=n BFX_DECKS=n */
    for (unsigned long long seed = from && atoi(from) > 0 ? (unsigned long long)atoi(from) : 1; seed <= (unsigned long long)decks; seed++) {
        g_deck_no = seed;
        run(seed * 0x9e3779b97f4a7c15ULL, 300);
    }

    CHECK(g_bad == 0);
    CHECK(g_bad_ti == 0);
    CHECK(g_misses == 0);
    CHECK(g_moved_while_shown == 0);
    printf("test_mod_switching: %.1f h of play, %d touches and screen changes, %d decks; the rule checked at %ld "
           "ticks, broken at %ld (over TRACK INFO at %ld); %ld of %ld pauses needed a tap on the handle first, %ld ended on the core's "
           "unknown count (hidden), %ld clear taps again after a stall, %ld still wrong\n",
           g_t / 3600000.0, g_ntrace, decks, g_checked, g_bad, g_bad_ti, g_clear_taps, g_pauses, g_unknown_ends,
           g_stall_retaps, g_misses);
    printf("test_mod_switching: %d/%d checks passed\n", g_checks - g_fail, g_checks);
    return g_fail ? 1 : 0;
}
