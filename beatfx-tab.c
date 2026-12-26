/* SPDX-License-Identifier: GPL-3.0-only
 *
 * beatfx-tab: the collapsed BEAT FX tab on the WAVEFORM screen (2 DECK, 2/4 DECK and, since 1.2,
 * 4 DECK) shows the selected effect, its beat value and where it goes (CH SELECT). README.md says
 * what it shows and how it is built.
 *
 * Threads:
 *   - the mixer bus thread runs mixer_frame(): it packs the Beat FX report into g_fx;
 *   - the touch thread runs on_touch(): it follows the panel's state in g_panel, and notes a
 *     touch on the layout buttons in g_layout_touch;
 *   - the core's overlay thread runs tick() (visibility, paced repaints) and the surface's
 *     paint, one after the other, never at the same time.
 * They share only the atomics below. paint also reads s_now, a plain static that tick
 * writes (tick alone keeps s_confirmed): both run on the overlay thread (AZ-MODS 1.2.8:
 * community_tick, then sdk_overlay_present, in one loop). The Mod Menu
 * row (v1.1) is read with row_value, one atomic load that is safe from any thread, in tick
 * and in paint.
 *   - on firmware 2.00 and 2.01 only, one thread of its own (trackinfo's watcher) reads whether the
 *     TRACK INFO panel is up and publishes it in one word, which tick and on_touch read.
 *
 * It only reads: frames go on unchanged, and every touch goes on to the deck.
 */
#include <stdatomic.h>
#include <stdint.h>
#include <time.h>

#include "azmod-mod.h"
#include "fx_decode.h"
#include "geometry.h"
#include "label_draw.h"
#include "panel_track.h"
#include "trackinfo.h"

#define MOD_ID "beatfx-tab"
#define MIN_REDRAW_MS 100 /* at most 10 repaints a second */

static const az_core_v1 *C;
static az_surface *g_label;
static az_surface *g_notch[NOTCHES]; /* geometry.h: why the label's left edge has them; NULL = refused, the label works */

static _Atomic uint64_t g_fx;                   /* fxd_pack of the last usable report */
/* The panel as the mod knows it: PT_* + 1 in the low two bits, a generation above. tick bumps
 * the generation whenever it makes the state unknown, so a tap that on_touch read under the old
 * screen or the old TRACK INFO cannot write over that (compare-and-swap on the whole word). */
static _Atomic unsigned g_panel = (unsigned)(PANEL_BOOT_STATE + 1);
static int panel_of(unsigned w) { return (int)(w & 3u) - 1; }
static unsigned panel_word(unsigned w, int st) { return (w & ~3u) | (unsigned)(st + 1); }
/* How taps are read, set by tick (and by on_touch at a touch on the layout buttons): DY_NONE,
 * not the WAVEFORM screen, they change nothing; DY_EITHER, the layout is not confirmed (a
 * layout button was touched, or the core does not know the deck count): the deck may show
 * either; else how much lower the tab and the handle sit: 0 (2 DECK, 2/4 DECK) or DECK4_DY
 * (4 DECK). Sequentially consistent with g_layout_touch: see tick. */
#define DY_NONE (-1)
#define DY_EITHER (-2)
static _Atomic int g_dy = DY_NONE;
/* on_touch -> tick: the landings on the layout buttons since tick last looked, counted by kind
 * in one word (10 bits each: sure 2 decks, sure 4 decks, unsure), and whether a tap on the
 * handle has just closed the panel */
enum { LT_SURE2 = 1, LT_SURE4 = 2, LT_UNSURE = 4 };
#define LT_ONE(kind) ((kind) == LT_SURE2 ? 1u : (kind) == LT_SURE4 ? 1u << 10 : 1u << 20)
static _Atomic unsigned g_layout_touch;
static _Atomic int g_handle_closed;
/* on_touch -> tick, on any screen: when a finger last landed where the tab or the handle is in
 * either layout, and on TRACK INFO's button (with whether TRACK INFO was up then). The core
 * shows the mod a screen change late, and TRACK INFO's watcher looks every TI_WATCH_MS, so such
 * a tap may have met the other screen, or TRACK INFO the other way: tick then forgets the
 * panel's state (hidden until the handle tells). */
#define LONG_AGO (-1000000000L)
static _Atomic long g_zone_touch_ms = LONG_AGO;
static _Atomic long g_lbox_touch_ms = LONG_AGO; /* and on the layout buttons' box */
static _Atomic long g_tib_touch_ms = LONG_AGO;

/* v1.1, Mod Menu: the channel row on or off (on if the row could not be registered). The
 * label always sits over the stock tab. */
static int g_row_channel = -1;

/* TRACK INFO (the "i" at the top right) opens over the tab's place, under the label: while it is up the label steps
 * aside, and a tap there is on the panel, not on the tab. The watcher thread reads the panel's visible flag every
 * 50 ms (firmware 2.00 and 2.01, read-only through /proc/self/mem); when it cannot tell, all is as before. */
static ti_watch g_tiw;
static atomic_int g_ti_on; /* init -> any thread: the watcher runs */
#ifdef BFX_TEST
static int (*g_ti_test)(void);
void bfx_test_set_trackinfo(int (*fn)(void)) { g_ti_test = fn; }
/* the watcher's times and count (ti_watch_since, ti_watch_changes, ti_watch_last) */
static long (*g_ti_since_test)(void);
static unsigned (*g_ti_changes_test)(void);
static long (*g_ti_last_test)(void);
void bfx_test_set_trackinfo_watch(long (*since)(void), unsigned (*changes)(void), long (*last)(void))
{
    g_ti_since_test = since, g_ti_changes_test = changes, g_ti_last_test = last;
}
#endif

#ifdef BFX_TEST
static long (*g_clock_test)(void);
void bfx_test_set_clock(long (*fn)(void)) { g_clock_test = fn; }
#endif

/* any thread */
static long now_ms(void)
{
#ifdef BFX_TEST
    if (g_clock_test) return g_clock_test();
#endif
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (long)ts.tv_sec * 1000 + ts.tv_nsec / 1000000;
}

/* TI_*, from any thread */
static int trackinfo_state(void)
{
#ifdef BFX_TEST
    if (g_ti_test) return g_ti_test();
#endif
    return atomic_load(&g_ti_on) ? ti_watch_get(&g_tiw) : TI_UNKNOWN;
}

/* the watcher: its last look that still saw TRACK INFO as before its last change, the changes
 * it has seen, its last look (ti_watch_since, ti_watch_changes, ti_watch_last) */
static long trackinfo_since(void)
{
#ifdef BFX_TEST
    if (g_ti_test) return g_ti_since_test ? g_ti_since_test() : 0;
#endif
    return atomic_load(&g_ti_on) ? ti_watch_since(&g_tiw) : 0;
}
static unsigned trackinfo_changes(void)
{
#ifdef BFX_TEST
    if (g_ti_test) return g_ti_changes_test ? g_ti_changes_test() : 0;
#endif
    return atomic_load(&g_ti_on) ? ti_watch_changes(&g_tiw) : 0;
}
static long trackinfo_last(void)
{
#ifdef BFX_TEST
    if (g_ti_test) return g_ti_last_test ? g_ti_last_test() : 0;
#endif
    return atomic_load(&g_ti_on) ? ti_watch_last(&g_tiw) : 0;
}

static label_opts current_opts(void)
{
    return (label_opts){ g_row_channel < 0 || C->row_value(g_row_channel) == 1 };
}

/* ---- bus threads: microseconds, no blocking ---- */

static int mixer_frame(int bus, unsigned char *frame, int len, void *user)
{
    (void)user;
    if (bus == AZ_BUS_MIXER_IN) {
        uint64_t p = fxd_pack(frame, len);
        if (p) atomic_store_explicit(&g_fx, p, memory_order_relaxed);
    }
    return AZ_FRAME_OK;
}

/* A finger landing (the core passes a mod only that moment). On any screen it notes a landing
 * where the tab or the handle is, or on TRACK INFO's button, for tick. Then, on WAVEFORM, in every
 * layout: a tap in 4 DECK opens or closes the same panel as in 2 DECK, which stays so across a
 * layout change (1.1 skipped 4 DECK's taps, so a panel opened there came back under the label
 * on 2 DECK: b.sr, 2026-12-12). A touch on the layout buttons only starts the wait for the
 * core's count (tick): even under TRACK INFO, where it switches nothing, that only keeps the
 * label away longer. Other taps do not count while TRACK INFO is up: it covers the whole screen
 * above the decks. While the layout is not confirmed, a tap counts only where it means the same
 * in both layouts; anywhere else it leaves the panel unknown, which keeps the label away until
 * a tap tells again. */
static int on_touch(const az_touch *t, void *user)
{
    (void)user;
    if (!t || !t->down) return AZ_TOUCH_PASS;
    long now = now_ms();
    /* first: tick reads g_dy after its screen check and these after storing g_dy (all
     * sequentially consistent), so a tap is either read under the new screen or forgotten */
    if (pt_in_zones(t->x, t->y)) atomic_store(&g_zone_touch_ms, now);
    int lt = pt_layout_touch(t->x, t->y);
    if (lt) atomic_store(&g_lbox_touch_ms, now);
    if (pt_ti_button(t->x, t->y)) atomic_store(&g_tib_touch_ms, now);
    /* g_panel before g_dy: a forget in between either fails the compare-and-swap below or came
     * after tick stored DY_NONE, which the load of g_dy then sees */
    unsigned w = atomic_load(&g_panel);
    int dy = atomic_load(&g_dy);
    if (dy == DY_NONE) return AZ_TOUCH_PASS;
    if (lt) {
        atomic_fetch_add(&g_layout_touch, LT_ONE(lt == 2 ? LT_SURE2 : lt == 4 ? LT_SURE4 : LT_UNSURE));
        atomic_store(&g_dy, DY_EITHER);
        return AZ_TOUCH_PASS;
    }
    int s = panel_of(w), n;
    if (dy == DY_EITHER) {
        int a = pt_on_touch(s, t->x, t->y, 0), b = pt_on_touch(s, t->x, t->y, DECK4_DY);
        n = a == b ? a : PT_UNKNOWN;
    } else {
        n = pt_on_touch(s, t->x, t->y, dy);
    }
    if (n == s) return AZ_TOUCH_PASS;
    if (trackinfo_state() == TI_OPEN) return AZ_TOUCH_PASS; /* the stock tab is under it */
    /* tick may have forgotten the state meanwhile (a new generation): that stays */
    if (atomic_compare_exchange_strong(&g_panel, &w, panel_word(w, n)) && n == PT_CLOSED)
        atomic_store(&g_handle_closed, 1);
    return AZ_TOUCH_PASS;
}

/* ---- the overlay thread ---- */

/* tick decides what the label shows and paint draws exactly that. s_confirmed is the last
 * report whose beat was confirmed: after a CH SELECT press the mixer sends the new channel's
 * BPM with the old TIME, and the label keeps that beat (fxd_decode_held). */
static uint64_t s_confirmed;
static fxd_state s_now; /* valid = 0 until the first tick */

static void paint(az_draw *d, az_rect area, void *user)
{
    (void)user;
    label_paint(C, d, area, s_now, current_opts());
}

static const az_surface_v1 LABEL = {
    .size = sizeof(az_surface_v1),
    .layer = AZ_LAYER_OVER_EP147,
    .views = AZ_VIEW_BIT(AZ_VIEW_DECK),
    .on_paint = paint,
    .on_input = NULL, /* taps go on to the deck's own tab underneath */
    .user = NULL,
};

/* The two notches on the label's left edge (geometry.h, NOTCH_*): plain COL_NOTCH, painted once per show. */
static void notch_paint(az_draw *d, az_rect area, void *user)
{
    (void)user;
    C->fill_rect(d, area.x, area.y, area.w, area.h, COL_NOTCH);
}

static const az_surface_v1 NOTCH = {
    .size = sizeof(az_surface_v1),
    .layer = AZ_LAYER_OVER_EP147,
    .views = AZ_VIEW_BIT(AZ_VIEW_DECK),
    .on_paint = notch_paint,
    .on_input = NULL,
    .user = NULL,
};

/* The label and its notches move and show as one. */
static void label_place(int dy)
{
    C->surface_place(g_label, (az_rect){ LABEL_X, LABEL_Y + dy, LABEL_W, LABEL_H });
    for (int i = 0; i < NOTCHES; i++)
        if (g_notch[i])
            C->surface_place(g_notch[i], (az_rect){ LABEL_X - 1, LABEL_Y + dy + (2 * i + 1) * NOTCH_H, 1, NOTCH_H });
}

static void label_show(int on)
{
    C->surface_show(g_label, on);
    for (int i = 0; i < NOTCHES; i++)
        if (g_notch[i]) C->surface_show(g_notch[i], on);
}

/* What the label shows; a change in BPM alone keeps it the same, so does TIME while a value
 * shows (ms is 0 then), and so does the channel while the channel row is off. */
static int same_look(fxd_state a, fxd_state b, label_opts o)
{
    return a.valid == b.valid && a.named == b.named && a.effect == b.effect && a.on == b.on &&
           a.percent == b.percent && a.beat == b.beat && a.ms == b.ms && a.xpad == b.xpad &&
           (!o.row || a.ch == b.ch);
}

static int same_opts(label_opts a, label_opts b)
{
    return a.row == b.row;
}

/* Why the label is hidden, logged when it changes so "it vanished" can be read back from
 * /tmp/azmod-community/beatfx-tab.log (b.sr, 2026-11-06; the core writes it only with its
 * diagnostics flag on). At most one line every LOG_MIN_MS: a burst of changes (a knob turn,
 * taps) writes the state it ends in, not every step. LOG_MAX lines a run at most. */
enum {
    WHY_SHOWN, WHY_VIEW, WHY_LAYOUT, WHY_TRACK_INFO, WHY_TI_BUTTON, WHY_REPORT, WHY_PANEL_OPEN, WHY_PANEL_UNKNOWN,
    WHY_HANDLE
};
#define LOG_MAX 2000
#define LOG_MIN_MS 250
static int s_logged_why = -1, s_logged;
static long s_log_ms = -LOG_MIN_MS;

static void log_why(int why, uint64_t p, long now)
{
    if (why == s_logged_why || s_logged >= LOG_MAX || now - s_log_ms < LOG_MIN_MS) return;
    s_logged_why = why;
    s_log_ms = now;
    s_logged++;
    switch (why) {
    case WHY_SHOWN: C->log(MOD_ID, "shown"); break;
    case WHY_VIEW:
        C->log(MOD_ID, "hidden: not the WAVEFORM screen (view %d, %d decks)", C->view(), C->deck_count());
        break;
    case WHY_LAYOUT:
        C->log(MOD_ID, "hidden: layout not confirmed yet (layout button touched, or %d decks)", C->deck_count());
        break;
    case WHY_TRACK_INFO: C->log(MOD_ID, "hidden: TRACK INFO open"); break;
    case WHY_REPORT:
        C->log(MOD_ID, "hidden: no usable Beat FX report (0x%016llx)", (unsigned long long)p);
        break;
    case WHY_PANEL_OPEN: C->log(MOD_ID, "hidden: panel open"); break;
    case WHY_HANDLE: C->log(MOD_ID, "hidden: the handle was tapped, until the finger has surely lifted"); break;
    case WHY_TI_BUTTON: C->log(MOD_ID, "hidden: TRACK INFO's button was touched, until it opens or closes"); break;
    default: C->log(MOD_ID, "hidden: panel state unknown (until a tap on the tab or the handle)");
    }
}

/* Logs once whether the watcher found the panel (tick only). */
static int s_ti_said;
static void log_trackinfo(int r)
{
    if (!atomic_load(&g_ti_on)) return;
    int finds = ti_watch_finds(&g_tiw);
    if (r != TI_UNKNOWN && !(s_ti_said & 1)) {
        s_ti_said |= 1;
        C->log(MOD_ID, "TRACK INFO panel found (%d look%s): the label steps aside while it is open", finds,
               finds == 1 ? "" : "s");
    } else if (r == TI_UNKNOWN && finds >= 30 && !(s_ti_said & 3)) {
        s_ti_said |= 2;
        C->log(MOD_ID, "TRACK INFO panel not found in 30 looks: the label stays on top of it");
    }
}

static int s_visible;
static int s_pending;
static long s_last_redraw = -MIN_REDRAW_MS;
static fxd_state s_shown_look;
static label_opts s_shown_opts;

/* The layout. s_lt: the LT_* kinds of the landings in the wait for the core's count (0: no
 * wait), s_lt_n how many; s_lt_ticks: WAVEFORM ticks left in it; s_lt_base: the count when it
 * began. With one landing, it ends when the count changes (to the pressed layout, for a sure
 * press); else after LAYOUT_TICKS. A sure press of the layout the count already says starts no
 * wait (2 DECK to 2/4 DECK, or the button already lit). s_hold: ticks left before the label may
 * show after the handle closed the panel. s_placed_dy: where the label sits (init: 2 DECK). */
static unsigned s_lt;
static int s_lt_n, s_lt_ticks, s_lt_base, s_hold;
static int s_placed_dy;
/* s_wave: WAVEFORM, as tick last saw it, at s_wave_at, and the tick before at s_wave_before;
 * s_tib_*: the last landing on TRACK INFO's button, the first one of the wait after it, and its
 * end (s_tib_until 0: no wait) */
static int s_wave;
static long s_wave_at, s_wave_before, s_tib_seen = LONG_AGO, s_tib_first, s_tib_until;
/* the watcher's count of changes and its last look, as tick last read them */
static unsigned s_ti_changes;
static long s_ti_last;

/* tick makes the panel's state unknown, in a new generation (see g_panel) */
static void panel_forget(void)
{
    unsigned w = atomic_load(&g_panel);
    while (!atomic_compare_exchange_weak(&g_panel, &w, ((w & ~3u) + 4u) | (unsigned)(PT_UNKNOWN + 1))) {
    }
}

static int layout_dy(int decks)
{
    return decks == 2 ? 0 : decks == 4 ? DECK4_DY : -1;
}

static void tick(void)
{
    long t = now_ms();
    unsigned w = atomic_exchange(&g_layout_touch, 0);
    int n2 = (int)(w & 1023), n4 = (int)(w >> 10 & 1023), nu = (int)(w >> 20 & 1023);
    unsigned kinds = (n2 ? LT_SURE2 : 0) | (n4 ? LT_SURE4 : 0) | (nu ? LT_UNSURE : 0);
    int on_wave = C->view() == AZ_VIEW_DECK;
    int decks = on_wave ? C->deck_count() : 0;
    int dy = layout_dy(decks); /* -1: not WAVEFORM, or the count unknown */
    int sure_same = !s_lt && n2 + n4 + nu == 1 && ((n2 && decks == 2) || (n4 && decks == 4));
    if (kinds && !sure_same) {
        if (!s_lt) s_lt_base = decks, s_lt_n = 0;
        s_lt |= kinds;
        s_lt_n += n2 + n4 + nu;
        s_lt_ticks = LAYOUT_TICKS;
    }
    if (s_lt && on_wave) {
        int moved = dy >= 0 && layout_dy(s_lt_base) >= 0 && decks != s_lt_base;
        int want = s_lt == LT_SURE2 ? 2 : s_lt == LT_SURE4 ? 4 : 0;
        if ((s_lt_n == 1 && moved && (s_lt == LT_UNSURE || decks == want)) || --s_lt_ticks <= 0) s_lt = 0;
    }
    if (atomic_exchange(&g_handle_closed, 0)) s_hold = HANDLE_HOLD_TICKS;
    else if (s_hold > 0 && on_wave) s_hold--;
    atomic_store(&g_dy, !on_wave ? DY_NONE : s_lt || dy < 0 ? DY_EITHER : dy);
    /* a touch on the layout buttons after the exchange above: on_touch set DY_EITHER before or
     * after the store just made; either way this load sees its bit (all sequentially
     * consistent), and the next tick starts the wait */
    if (atomic_load(&g_layout_touch)) atomic_store(&g_dy, DY_EITHER);
    /* WAVEFORM came or went: a landing where the tab or the handle is may have met either
     * screen if it came after the core last worked the old screen out, less SCREEN_AMBIG_MS
     * (it sees a change that late). The view tick reads was worked out on an earlier overlay
     * tick, after the tick before the last one that read the old screen, however long the
     * overlay thread stalled since. Read after g_dy's store: see on_touch. */
    if (on_wave != s_wave) {
        if (atomic_load(&g_zone_touch_ms) >= s_wave_before - SCREEN_AMBIG_MS) panel_forget();
        /* and a landing on the layout buttons that on_touch dropped (WAVEFORM was up, the mod
         * did not know yet): an unsure layout touch */
        if (on_wave && atomic_load(&g_lbox_touch_ms) >= s_wave_before - SCREEN_AMBIG_MS) {
            if (!s_lt) s_lt_base = decks, s_lt_n = 0;
            s_lt |= LT_UNSURE;
            s_lt_n++;
            s_lt_ticks = LAYOUT_TICKS;
            atomic_store(&g_dy, DY_EITHER);
        }
        s_wave = on_wave;
    }
    /* the overlay thread held up: BROWSE may have come and gone unseen, so a landing where the
     * tab or the handle is meanwhile may have met a list row */
    else if (t - s_wave_at > STALL_MS && atomic_load(&g_zone_touch_ms) >= s_wave_before - SCREEN_AMBIG_MS)
        panel_forget();
    s_wave_before = s_wave_at;
    s_wave_at = t;
    if (on_wave && !s_lt && dy >= 0 && dy != s_placed_dy) {
        /* the layout changed: hidden first, then moved, so it is never drawn in the old place */
        if (s_visible) s_visible = 0, label_show(0);
        s_placed_dy = dy;
        label_place(dy);
    }

    label_opts o = current_opts();
    uint64_t p = atomic_load_explicit(&g_fx, memory_order_relaxed);
    fxd_state s = s_now = fxd_decode_held(&s_confirmed, p);
    /* the watcher's last look, then its count, then since and the answer (it publishes them in
     * the other order): the count can only be newer than the look, and since and the answer
     * at least as new as the count */
    long last = trackinfo_last();
    unsigned changes = trackinfo_changes();
    long since = trackinfo_since();
    int info = trackinfo_state();
    log_trackinfo(info);
    long tib = atomic_load(&g_tib_touch_ms);
    if (tib != s_tib_seen) {
        if (info != TI_UNKNOWN) {
            if (!s_tib_until) s_tib_first = tib;
            s_tib_until = tib + TI_BUTTON_MS;
        }
        s_tib_seen = tib;
    }
    if (changes != s_ti_changes) {
        /* TRACK INFO came or went after the look the last tick read (that look came before
         * the first change this tick sees: read before the count): a landing on the tab or the
         * handle since then (or just before, as the deck reads a touch after the core) may
         * have met either. The wait after a landing on its button ends only on a change surely
         * after that landing (not on one the watcher was late to see, from the tap before). */
        if (atomic_load(&g_zone_touch_ms) >= s_ti_last - TOUCH_LAG_MS) panel_forget();
        if (since >= s_tib_seen) s_tib_until = 0;
        s_ti_changes = changes;
    }
    s_ti_last = last;
    /* the wait ends on time once the watcher has looked after it (held up, it may not have
     * seen TRACK INFO open yet), or at twice the time if it has stopped looking */
    if (s_tib_until && (info == TI_UNKNOWN || (t >= s_tib_until && last >= s_tib_until) ||
                        t >= s_tib_until + TI_BUTTON_MS)) {
        /* no change seen after the button: TRACK INFO may have come and gone unseen (the
         * watcher held up), so a landing on the tab or the handle meanwhile tells nothing */
        if (atomic_load(&g_zone_touch_ms) >= s_tib_first - TOUCH_LAG_MS) panel_forget();
        s_tib_until = 0;
    }
    int panel = panel_of(atomic_load(&g_panel));
    int why = !on_wave ? WHY_VIEW
            : s_lt || dy < 0 || atomic_load(&g_dy) == DY_EITHER ? WHY_LAYOUT /* or a layout landing just now */
            : info == TI_OPEN ? WHY_TRACK_INFO
            : s_tib_until ? WHY_TI_BUTTON
            : !(s.valid || s.named) ? WHY_REPORT
            : panel == PT_OPEN ? WHY_PANEL_OPEN
            : panel != PT_CLOSED ? WHY_PANEL_UNKNOWN
            : s_hold > 0 ? WHY_HANDLE
            : WHY_SHOWN;
    log_why(why, p, t);
    int visible = why == WHY_SHOWN;
    if (visible != s_visible) {
        s_visible = visible;
        label_show(visible);
        if (visible) s_pending = 1; /* a fresh show always paints the current state */
    }
    if (!visible) return;
    if (!same_look(s, s_shown_look, o) || !same_opts(o, s_shown_opts)) s_pending = 1;

    if (s_pending && t - s_last_redraw >= MIN_REDRAW_MS) {
        s_pending = 0;
        s_last_redraw = t;
        s_shown_look = s;
        s_shown_opts = o;
        C->surface_redraw(g_label);
    }
}

#ifdef BFX_TEST
/* for the switching model's dumps: the layout wait, its ticks left, touches in it, the
 * handle wait, the panel, how taps are read */
void bfx_test_state(int out[6])
{
    out[0] = (int)s_lt, out[1] = s_lt_ticks, out[2] = s_lt_n, out[3] = s_hold;
    out[4] = panel_of(atomic_load(&g_panel)), out[5] = atomic_load(&g_dy);
}
#endif

static int init(const az_core_v1 *core)
{
    if (!core || core->abi != AZ_MOD_ABI) return 1;
    C = core;
    if (!AZ_HAS(C, surface_create) || !AZ_HAS(C, view) || !AZ_HAS(C, deck_count)) {
        C->log(MOD_ID, "this core lacks a service beatfx-tab needs (AZ-MODS 1.2.3 or newer)");
        return 2;
    }
    g_label = C->surface_create(MOD_ID, &LABEL);
    if (!g_label) return 3; /* the core logged why */
    for (int i = 0; i < NOTCHES; i++) g_notch[i] = C->surface_create(MOD_ID, &NOTCH);
    label_place(0);
    label_show(0);
    /* Without either filter the mod stays loaded and inert: no report or no panel state
     * means the label never shows (AZ-MODS 1.2.3+ has both; the SDK's harness has neither). */
    if (!AZ_HAS(C, frame_filter) ||
        C->frame_filter(MOD_ID, (1u << AZ_BUS_MIXER_IN) | AZ_FILTER_RAW, mixer_frame, NULL) != 0)
        C->log(MOD_ID, "no mixer frames: the label stays hidden");
    if (!AZ_HAS(C, touch_filter) || C->touch_filter(MOD_ID, on_touch, NULL) != 0)
        C->log(MOD_ID, "no touches: the label stays hidden");
    if (AZ_HAS(C, register_row) && AZ_HAS(C, row_value)) {
        const az_row_v1 row = {
            .size = sizeof(az_row_v1),
            .key = "channel-row",
            .label = "Beat FX channel row",
            .kind = AZ_ROW_TOGGLE,
            .flags = AZ_ROW_DEFAULT_ON,
            .help = "Under the effect name: where the effect goes (CH SELECT 3 1 2 4, MST, MIC, A, B).",
        };
        g_row_channel = C->register_row(MOD_ID, &row);
        if (g_row_channel < 0) C->log(MOD_ID, "no Mod Menu row: the channel row stays on");
    }
    C->log(MOD_ID, "loaded on %s", C->fw_tag ? C->fw_tag() : "?");
    /* Last, as it cannot refuse init: TRACK INFO's watcher, on the one firmware whose addresses trackinfo knows. Kept
     * for the life of the deck program (a thread cannot be stopped); a second init finds it running. */
    if (!atomic_load(&g_ti_on) && C->fw_tag && ti_fw_ok(C->fw_tag()) && AZ_HAS(C, thread_start)) {
        if (ti_watch_open(&g_tiw) != 0)
            C->log(MOD_ID, "cannot read /proc/self/mem: the label stays on top of TRACK INFO");
        else if (C->thread_start(MOD_ID, "track info", ti_watch_run, &g_tiw) != 0)
            C->log(MOD_ID, "thread_start refused: the label stays on top of TRACK INFO");
        else
            atomic_store(&g_ti_on, 1);
    }
    return 0;
}

static const char *const FW_TAGS[] = { "any", NULL };

static const az_mod_v1 MOD = {
    .abi = AZ_MOD_ABI,
    .size = sizeof(az_mod_v1),
    .id = MOD_ID,
    .fw_tags = FW_TAGS,
    .init = init,
    .tick = tick,
    .on_frame = NULL,
};

const az_mod_v1 *az_mod_v1_entry(void)
{
    return &MOD;
}
