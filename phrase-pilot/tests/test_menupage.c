/* SPDX-License-Identifier: GPL-3.0-only
 * Unit tests for menupage.c: the settings table, the page layout, the hit test, the values and the paint.
 * Its own minimal fake core: text_width = strlen * px * 3 / 5; fill_rect, draw_text, draw_rect and
 * draw_checkbox record their arguments; color(role) returns 0x100 + role. */
#include <stdio.h>
#include <string.h>

#include "menupage.h"

static int fails, checks;
#define CHECK(c)                                                                  \
    do {                                                                          \
        checks++;                                                                 \
        if (!(c)) {                                                               \
            fprintf(stderr, "%s:%d: CHECK(%s) failed\n", __FILE__, __LINE__, #c); \
            fails++;                                                              \
        }                                                                         \
    } while (0)

#define REC 256
static struct { int x, y, w, h; uint32_t rgb; } g_fill[REC];
static struct { char s[64]; int x, y, px; uint32_t rgb; } g_txt[REC];
static struct { int x, y, w, h, lw; uint32_t rgb; } g_rc[REC];
static struct { int x, y, size, on, hi; } g_cb[REC];
static int g_nf, g_nt, g_nr, g_ncb;
static az_core_v1 C;

static int f_tw(const char *s, int px) { return (int)strlen(s) * px * 3 / 5; }
static void f_fill(az_draw *d, int x, int y, int w, int h, uint32_t c)
{
    (void)d;
    if (g_nf < REC) g_fill[g_nf] = (__typeof__(g_fill[0])){ x, y, w, h, c };
    g_nf++;
}
static void f_text(az_draw *d, int x, int y, const char *s, int px, uint32_t c)
{
    (void)d;
    if (g_nt < REC) {
        snprintf(g_txt[g_nt].s, sizeof g_txt[0].s, "%s", s);
        g_txt[g_nt].x = x;
        g_txt[g_nt].y = y;
        g_txt[g_nt].px = px;
        g_txt[g_nt].rgb = c;
    }
    g_nt++;
}
static void f_rect(az_draw *d, int x, int y, int w, int h, int lw, uint32_t c)
{
    (void)d;
    if (g_nr < REC) g_rc[g_nr] = (__typeof__(g_rc[0])){ x, y, w, h, lw, c };
    g_nr++;
}
static void f_cb(az_draw *d, int x, int y, int size, int on, int hi)
{
    (void)d;
    if (g_ncb < REC) g_cb[g_ncb] = (__typeof__(g_cb[0])){ x, y, size, on, hi };
    g_ncb++;
}
static uint32_t f_color(int role) { return 0x100u + (uint32_t)role; }
static void setup(void)
{
    memset(&C, 0, sizeof C);
    memset(g_fill, 0, sizeof g_fill);
    memset(g_txt, 0, sizeof g_txt);
    memset(g_rc, 0, sizeof g_rc);
    memset(g_cb, 0, sizeof g_cb);
    g_nf = g_nt = g_nr = g_ncb = 0;
    C.abi = AZ_MOD_ABI;
    C.size = sizeof C;
    C.text_width = f_tw;
    C.fill_rect = f_fill;
    C.draw_text = f_text;
    C.draw_rect = f_rect;
    C.draw_checkbox = f_cb;
    C.color = f_color;
}

static int rect_is(az_rect r, int x, int y, int w, int h) { return r.x == x && r.y == y && r.w == w && r.h == h; }
static int text_at(const char *s, int x, int y)
{
    for (int i = 0; i < g_nt && i < REC; i++)
        if (strcmp(g_txt[i].s, s) == 0 && g_txt[i].x == x && g_txt[i].y == y) return 1;
    return 0;
}
static int text_has(const char *s)
{
    for (int i = 0; i < g_nt && i < REC; i++)
        if (strcmp(g_txt[i].s, s) == 0) return 1;
    return 0;
}
static uint32_t text_colour(const char *s)
{
    for (int i = 0; i < g_nt && i < REC; i++)
        if (strcmp(g_txt[i].s, s) == 0) return g_txt[i].rgb;
    return 0;
}
static int fill_at(int x, int y, int w, int h, uint32_t c)
{
    for (int i = 0; i < g_nf && i < REC; i++)
        if (g_fill[i].x == x && g_fill[i].y == y && g_fill[i].w == w && g_fill[i].h == h && g_fill[i].rgb == c) return 1;
    return 0;
}
static int rect_drawn(int x, int y, int w, int h, int lw, uint32_t c)
{
    for (int i = 0; i < g_nr && i < REC; i++)
        if (g_rc[i].x == x && g_rc[i].y == y && g_rc[i].w == w && g_rc[i].h == h && g_rc[i].lw == lw && g_rc[i].rgb == c) return 1;
    return 0;
}

static void test_mp_settings_table(void) {
    CHECK(strcmp(MP_SETTINGS[MS_ENABLED].key, "enabled") == 0 && strcmp(MP_SETTINGS[MS_ENABLED].label, "Phrase Pilot") == 0 && MP_SETTINGS[MS_ENABLED].def == 1);
    CHECK(strcmp(MP_SETTINGS[MS_TRACK_SEARCH].label, "TRACK SEARCH jumps phrases") == 0 && MP_SETTINGS[MS_TRACK_SEARCH].def == 1);
    CHECK(MP_SETTINGS[MS_SEARCH].nchoices == 3 && strcmp(MP_SETTINGS[MS_SEARCH].choices[2], "Phrase") == 0 && MP_SETTINGS[MS_SEARCH].def == 2); /* Phrase by default (1.1.0) */
    CHECK(strcmp(MP_SETTINGS[MS_ARM_CUE].key, "arm-cue") == 0 && strcmp(MP_SETTINGS[MS_ARM_CUE].label, "SHIFT + pad arms cue") == 0 && MP_SETTINGS[MS_ARM_CUE].def == 1); /* on by default (1.1.0) */
    CHECK(strcmp(MP_SETTINGS[MS_LABEL].key, "jump-label") == 0 && MP_SETTINGS[MS_LABEL].def == 1);
    CHECK(mp_clamp(MS_SEARCH, 7) == 2 && mp_clamp(MS_SEARCH, 2) == 2 && mp_clamp(MS_ENABLED, -1) == 1);
}
static void test_mp_layout_full(void) {   /* the deck's Installed page, core 1.2.8 source, row height 50 */
    mp_layout L; mp_layout_make((az_rect){ 32, 292, 1216, 395 }, 50, &L);
    CHECK(rect_is(L.row[0], 32, 350, 1216, 32) && rect_is(L.row[4], 32, 478, 1216, 32));
    CHECK(rect_is(L.ctl[MS_ENABLED][0], 1200, 354, 24, 24));
    CHECK(rect_is(L.ctl[MS_SEARCH][2], 1120, 416, 104, 28) && rect_is(L.ctl[MS_SEARCH][0], 896, 416, 104, 28));
    CHECK(rect_is(L.status, 32, 518, 1216, 169));
}
static void test_mp_layout_split(void) {
    mp_layout L; mp_layout_make((az_rect){ 656, 368, 592, 319 }, 50, &L);
    CHECK(rect_is(L.row[4], 656, 554, 592, 32) && rect_is(L.status, 656, 594, 592, 93));
}
static void test_mp_layout_tiny(void) {
    mp_layout L; mp_layout_make((az_rect){ 0, 0, 300, 120 }, 50, &L);
    CHECK(L.row[0].h == 32 && L.row[1].h == 0 && L.row[4].h == 0 && L.status.h == 0);
    int ch; CHECK(mp_hit(&L, 150, 100, &ch) == -1);          /* where row 1 would be */
}
static void test_mp_hit(void) {
    mp_layout L; mp_layout_make((az_rect){ 32, 292, 1216, 395 }, 50, &L); int ch = 9;
    CHECK(mp_hit(&L, 600, 398, &ch) == MS_TRACK_SEARCH && ch == -1);
    CHECK(mp_hit(&L, 1170, 430, &ch) == MS_SEARCH && ch == 2);
    CHECK(mp_hit(&L, 600, 430, &ch) == MS_SEARCH && ch == -1);
    CHECK(mp_hit(&L, 600, 600, &ch) == -1);                   /* Status */
}
static void test_mp_values(void) {
    CHECK(mp_tap_value(MS_ENABLED, 1, -1) == 0 && mp_tap_value(MS_ARM_CUE, 0, -1) == 1);
    CHECK(mp_tap_value(MS_SEARCH, 0, 2) == 2 && mp_tap_value(MS_SEARCH, 2, -1) == 0);
    CHECK(mp_click_value(MS_SEARCH, 1) == 2 && mp_click_value(MS_LABEL, 1) == 0);
    CHECK(mp_knob(-1, 1) == 0 && mp_knob(4, 1) == 4 && mp_knob(0, -1) == -1 && mp_knob(-1, -1) == -1);
}
static void test_mp_paint(void) {
    mp_layout L; mp_layout_make((az_rect){ 32, 292, 1216, 395 }, 50, &L);
    int v[MS_N] = { 1, 0, 2, 0, 1 };
    mp_paint(&C, NULL, &L, v, MS_SEARCH);
    CHECK(text_at("Phrase Pilot", 56, 352) && text_at("SHIFT + pad arms cue", 56, 448));
    CHECK(g_ncb == 4 && g_cb[0].on == 1 && g_cb[1].on == 0 && g_cb[2].on == 0 && g_cb[3].on == 1 && g_cb[0].hi == 0);
    CHECK(fill_at(1120, 416, 104, 28, 0x100 + AZ_COL_HI) && text_colour("Phrase") == 0x100 + AZ_COL_HI_TEXT);
    CHECK(text_colour("Stock") == 0x100 + AZ_COL_TEXT && rect_drawn(32, 414, 1216, 32, 2, 0x100 + AZ_COL_HI));
}
static void test_mp_paint_cuts_labels(void) {
    mp_layout L; mp_layout_make((az_rect){ 0, 0, 200, 400 }, 50, &L);
    int v[MS_N] = { 1, 1, 0, 0, 1 };
    mp_paint(&C, NULL, &L, v, -1);
    CHECK(text_has("TRACK SEARC") && !text_has("TRACK SEARCH"));  /* max 120 px: 11 chars * 18 * 3/5 = 118 */
}

/* 1.1.0: with the settings in Mod Menu rows the page is Status, under one dim line that says where the settings are */
static void test_mp_layout_status(void) {
    mp_layout L; mp_layout_status((az_rect){ 32, 292, 1216, 395 }, 50, &L);
    for (int i = 0; i < MS_N; i++) CHECK(L.row[i].h == 0);
    CHECK(rect_is(L.hint, 32, 350, 1216, 32) && rect_is(L.status, 32, 390, 1216, 297));
    int ch; CHECK(mp_hit(&L, 600, 366, &ch) == -1 && mp_hit(&L, 600, 500, &ch) == -1);
    int v[MS_N] = { 1, 1, 2, 1, 1 };
    mp_paint(&C, NULL, &L, v, -1);
    CHECK(g_ncb == 0 && text_at(MP_HINT, 56, 352) && text_colour(MP_HINT) == 0x100 + AZ_COL_TEXT_DIM);
    CHECK(strcmp(MP_HINT, "Settings: Mod Menu > Phrase Pilot") == 0);
    mp_layout_status((az_rect){ 0, 0, 300, 70 }, 50, &L);    /* no room: neither the line nor Status */
    CHECK(L.hint.h == 0 && L.status.h == 0);
}

typedef void (*test_fn)(void);
int main(int argc, char **argv)
{
    static const struct { const char *name; test_fn fn; } tests[] = {
        { "test_mp_settings_table", test_mp_settings_table },
        { "test_mp_layout_full", test_mp_layout_full },
        { "test_mp_layout_split", test_mp_layout_split },
        { "test_mp_layout_tiny", test_mp_layout_tiny },
        { "test_mp_hit", test_mp_hit },
        { "test_mp_values", test_mp_values },
        { "test_mp_paint", test_mp_paint },
        { "test_mp_paint_cuts_labels", test_mp_paint_cuts_labels },
        { "test_mp_layout_status", test_mp_layout_status },
    };
    const int n = (int)(sizeof tests / sizeof tests[0]);
    int bad = 0;
    for (int i = 0; i < n; i++) {
        if (argc > 1 && strcmp(argv[1], tests[i].name) != 0) continue;
        int before = fails;
        setup();
        tests[i].fn();
        if (fails != before) {
            fprintf(stderr, "FAIL: %s\n", tests[i].name);
            bad++;
        }
    }
    printf("test_menupage: %d tests, %d checks, %d failed\n", n, checks, bad);
    return bad ? 1 : 0;
}
