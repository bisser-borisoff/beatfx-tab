/* SPDX-License-Identifier: GPL-3.0-only
 * Unit tests for label.c: the view mode, the rows, the width and the paint of the pill. Its own minimal fake core:
 * text_width = strlen * px * 3 / 5, and fill_rect, draw_text and draw_line record their arguments and colour. */
#include <stdio.h>
#include <string.h>

#include "label.h"

static int fails, checks;
#define CHECK(c)                                                                  \
    do {                                                                          \
        checks++;                                                                 \
        if (!(c)) {                                                               \
            fprintf(stderr, "%s:%d: CHECK(%s) failed\n", __FILE__, __LINE__, #c); \
            fails++;                                                              \
        }                                                                         \
    } while (0)

#define REC 4096
static struct { int x, y, w, h; uint32_t rgb; } g_fill[REC];
static struct { char s[48]; int x, y, px; uint32_t rgb; } g_txt[64];
static struct { int x0, y0, x1, y1, w; uint32_t rgb; } g_ln[16];
static int g_nf, g_nt, g_nl;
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
    if (g_nt < 64) {
        snprintf(g_txt[g_nt].s, sizeof g_txt[0].s, "%s", s);
        g_txt[g_nt].x = x;
        g_txt[g_nt].y = y;
        g_txt[g_nt].px = px;
        g_txt[g_nt].rgb = c;
    }
    g_nt++;
}
static void f_line(az_draw *d, int x0, int y0, int x1, int y1, int w, uint32_t c)
{
    (void)d;
    if (g_nl < 16) g_ln[g_nl] = (__typeof__(g_ln[0])){ x0, y0, x1, y1, w, c };
    g_nl++;
}
static void setup(void)
{
    memset(&C, 0, sizeof C);
    C.abi = AZ_MOD_ABI;
    C.size = sizeof C;
    C.text_width = f_tw;
    C.fill_rect = f_fill;
    C.draw_text = f_text;
    C.draw_line = f_line;
}

static void test_vm_button_at(void)
{
    CHECK(vm_button_at(211, 33) == VB_2);
    CHECK(vm_button_at(278, 33) == VB_24);
    CHECK(vm_button_at(345, 33) == VB_4);
    CHECK(vm_button_at(345, 80) == VB_NONE && vm_button_at(100, 33) == VB_NONE);
    CHECK(vm_button_at(180, 17) == VB_2 && vm_button_at(243, 49) == VB_2);
    CHECK(vm_button_at(244, 33) == VB_24 && vm_button_at(312, 33) == VB_24);
    CHECK(vm_button_at(313, 33) == VB_4 && vm_button_at(377, 33) == VB_4);
    CHECK(vm_button_at(179, 33) == VB_NONE && vm_button_at(378, 33) == VB_NONE);
    CHECK(vm_button_at(211, 16) == VB_NONE && vm_button_at(211, 50) == VB_NONE);
}

static void test_vm_layout(void)
{
    CHECK(vm_layout(AZ_VIEW_DECK, 2, 0, VB_NONE) == LV_TWO);
    CHECK(vm_layout(AZ_VIEW_DECK, 4, 0, VB_24) == LV_TWO);
    CHECK(vm_layout(AZ_VIEW_DECK, 4, 0, VB_4) == LV_FOUR);
    CHECK(vm_layout(AZ_VIEW_DECK, 4, 0, VB_NONE) == LV_NONE);
    CHECK(vm_layout(AZ_VIEW_DECK, 4, 0, VB_2) == LV_NONE);
    CHECK(vm_layout(AZ_VIEW_DECK, 2, 1, VB_NONE) == LV_NONE);
    CHECK(vm_layout(AZ_VIEW_BROWSE, 2, 0, VB_NONE) == LV_NONE);
    CHECK(vm_layout(AZ_VIEW_DECK, 3, 0, VB_4) == LV_NONE && vm_layout(AZ_VIEW_DECK, 0, 0, VB_24) == LV_NONE);
    CHECK(vm_layout(AZ_VIEW_DECK, 4, 2, VB_4) == LV_NONE);
}

static void test_label_rows(void)
{
    label_row r;
    int a00[2] = { 0, 0 }, a10[2] = { 1, 0 }, unk[2] = { -1, -1 };
    CHECK(label_row_of(LV_TWO, 0, 0, a00, &r) && r.top == 106 && r.h == 30 && r.px == 17 && r.left_min == 172);
    CHECK(label_row_of(LV_TWO, 0, 1, a00, &r) && r.top == 310);
    CHECK(!label_row_of(LV_TWO, 0, 2, a00, &r) && label_row_of(LV_TWO, 0, 2, a10, &r) && r.top == 106);
    CHECK(label_row_of(LV_TWO, 0, 0, unk, &r) && r.top == 106);
    CHECK(label_row_of(LV_TWO, 0, 1, unk, &r) && r.top == 310);
    CHECK(!label_row_of(LV_TWO, 0, 2, unk, &r) && !label_row_of(LV_TWO, 0, 3, unk, &r));
    CHECK(!label_row_of(LV_TWO, 0, 0, a10, &r) && !label_row_of(LV_TWO, 0, 3, a00, &r));
    CHECK(label_row_of(LV_TWO, 1, 0, a00, &r) && r.top == 153);
    CHECK(label_row_of(LV_TWO, 1, 1, a00, &r) && r.top == 332);
    CHECK(label_row_of(LV_FOUR, 0, 2, a00, &r) && r.top == 102 && r.h == 26 && r.px == 15 && r.left_min == 216);
    CHECK(label_row_of(LV_FOUR, 0, 0, a00, &r) && r.top == 224);
    CHECK(label_row_of(LV_FOUR, 0, 1, a00, &r) && r.top == 346);
    CHECK(label_row_of(LV_FOUR, 0, 3, a00, &r) && r.top == 468);
    CHECK(label_row_of(LV_FOUR, 1, 2, a00, &r) && r.top == 172);
    CHECK(label_row_of(LV_FOUR, 1, 0, a00, &r) && r.top == 276);
    CHECK(label_row_of(LV_FOUR, 1, 1, a00, &r) && r.top == 380);
    CHECK(label_row_of(LV_FOUR, 1, 3, a00, &r) && r.top == 484);
    CHECK(!label_row_of(LV_NONE, 0, 0, a00, &r) && !label_row_of(LV_TWO, 0, 4, a00, &r));
}

static void test_label_fit(void)
{
    label_row two = { 106, 30, 17, 172 }, four = { 102, 26, 15, 216 };
    pj_label in = { LB_WAITS, LI_TS_NEXT, 0x0FAA00, "Drop", "", 4 }, out;
    CHECK(label_fit(&C, &two, &in, &out) == 121 && label_rect(&two, 121).x == 266);
    CHECK(label_rect(&two, 121).y == 106 && label_rect(&two, 121).w == 121 && label_rect(&two, 121).h == 30);
    pj_label s = { LB_WAITS, LI_TS_NEXT, 0x0FAA00, "Break", "2 phrases", 3 };
    CHECK(label_fit(&C, &two, &s, &out) == 198 && strcmp(out.suffix, "2 phrases") == 0);
    pj_label r = { LB_REFUSED, LI_NONE, PHRASE_BAD_RGB, "No phrase analysis", "", -1 };
    CHECK(label_fit(&C, &four, &r, &out) == 168 && strcmp(out.words, "No phrase anal") == 0);
    /* a trailing " with deck N" goes whole before any character is cut, so a cut never reads "deck <count>" */
    pj_label st = { LB_WAITS, LI_PLAY, 0xC83200, "Start with deck 2", "", 12 };
    CHECK(label_fit(&C, &four, &st, &out) <= 171 && strcmp(out.words, "Start") == 0);
    CHECK(out.count == 12);
    pj_label sf = { LB_WAITS, LI_TS_NEXT, 0x0FAA00, "Break", "2 phrases", 3 };   /* suffix goes first */
    CHECK(label_fit(&C, &four, &sf, &out) <= 171 && out.suffix[0] == 0 && strcmp(out.words, "Break") == 0);
    /* a label that fits is not changed; the input is never touched */
    pj_label keep = in;
    CHECK(label_fit(&C, &two, &in, &out) == 121 && label_same(&out, &in) && label_same(&in, &keep));
    /* a done label has no count and a refused one no icon in its width, whatever the fields say */
    pj_label dn = { LB_DONE, LI_TS_PREV, 0x0FAA00, "Drop", "", 9 };
    CHECK(label_fit(&C, &two, &dn, &out) == 121 - 23);
    pj_label rf = { LB_REFUSED, LI_TS_NEXT, PHRASE_BAD_RGB, "In a loop", "", 5 };
    CHECK(label_fit(&C, &two, &rf, &out) == 8 + 22 + 7 + 9 * 17 * 3 / 5 + 1 + 8);
    /* a cut never leaves a trailing space, and a multi-byte character is cut whole (the fake counts bytes) */
    pj_label sp = { LB_REFUSED, LI_NONE, PHRASE_BAD_RGB, "Jump missed again", "", -1 };
    label_fit(&C, &four, &sp, &out);
    CHECK(out.words[strlen(out.words) - 1] != ' ');
    pj_label u = { LB_REFUSED, LI_NONE, PHRASE_BAD_RGB, "", "", -1 };
    snprintf(u.words, sizeof u.words, "Zzzzzzzzzzzzzzzz\xc3\xa9\xc3\xa9\xc3\xa9\xc3\xa9");
    label_fit(&C, &four, &u, &out);
    size_t n = strlen(out.words);
    CHECK(n > 0 && ((unsigned char)out.words[n - 1] & 0xC0) != 0x80 && (n < 2 || (unsigned char)out.words[n - 1] < 0xC0));
}

/* emulator 1.1.0: "Cue A with deck 2" with a two-digit count was cut to "Cue A with deck" + "47", which read as deck 47 */
static void test_label_fit_cue_drops_deck_whole(void)
{
    label_row two = { 106, 30, 17, 172 }, four = { 102, 26, 15, 216 };
    pj_label out;
    for (int cnt = 1; cnt <= 128; cnt++) {
        pj_label c = { LB_WAITS, LI_PLAY, 0x10FF00, "Cue A with deck 2", "", cnt };
        label_fit(&C, &two, &c, &out);
        CHECK(strcmp(out.words, "Cue A with deck 2") == 0 || strcmp(out.words, "Cue A") == 0);
        CHECK(out.count == cnt);
        label_fit(&C, &four, &c, &out);
        CHECK(strcmp(out.words, "Cue A with deck 2") == 0 || strcmp(out.words, "Cue A") == 0);
    }
    pj_label c47 = { LB_WAITS, LI_PLAY, 0x10FF00, "Cue A with deck 2", "", 47 };
    CHECK(label_fit(&C, &four, &c47, &out) <= 171 && strcmp(out.words, "Cue A") == 0 && out.count == 47);
    /* words without the segment are cut as before */
    pj_label r = { LB_REFUSED, LI_NONE, PHRASE_BAD_RGB, "No phrase analysis", "", -1 };
    CHECK(label_fit(&C, &four, &r, &out) == 168 && strcmp(out.words, "No phrase anal") == 0);
}

/* the recorded calls helpers */
static int fills_with(uint32_t rgb)
{
    int n = 0;
    for (int i = 0; i < g_nf && i < REC; i++) n += g_fill[i].rgb == rgb;
    return n;
}
static int texts_with(uint32_t rgb)
{
    int n = 0;
    for (int i = 0; i < g_nt && i < 64; i++) n += g_txt[i].rgb == rgb;
    return n;
}
static int text_at(const char *s, int x, uint32_t rgb)
{
    for (int i = 0; i < g_nt && i < 64; i++)
        if (strcmp(g_txt[i].s, s) == 0 && g_txt[i].x == x && g_txt[i].rgb == rgb) return 1;
    return 0;
}
static int fill_is(int x, int y, int w, int h, uint32_t rgb)
{
    for (int i = 0; i < g_nf && i < REC; i++)
        if (g_fill[i].x == x && g_fill[i].y == y && g_fill[i].w == w && g_fill[i].h == h && g_fill[i].rgb == rgb) return 1;
    return 0;
}
/* every recorded fill, text (its box: width by the fake's text_width) and line lies inside a */
static int all_inside(az_rect a, int px)
{
    (void)px;
    for (int i = 0; i < g_nf && i < REC; i++)
        if (g_fill[i].w <= 0 || g_fill[i].h <= 0 || g_fill[i].x < a.x || g_fill[i].y < a.y ||
            g_fill[i].x + g_fill[i].w > a.x + a.w || g_fill[i].y + g_fill[i].h > a.y + a.h)
            return 0;
    for (int i = 0; i < g_nt && i < 64; i++) {
        int w = f_tw(g_txt[i].s, g_txt[i].px), h = g_txt[i].px * 3 / 2;
        if (g_txt[i].x < a.x || g_txt[i].y < a.y || g_txt[i].x + w + 1 > a.x + a.w || g_txt[i].y + h > a.y + a.h) return 0;
    }
    for (int i = 0; i < g_nl && i < 16; i++)
        if (g_ln[i].x0 < a.x || g_ln[i].x1 > a.x + a.w || g_ln[i].y0 < a.y || g_ln[i].y1 > a.y + a.h ||
            g_ln[i].y0 > a.y + a.h || g_ln[i].x0 > a.x + a.w)
            return 0;
    return 1;
}
static az_rect paint(const label_row *r, const pj_label *in)
{
    pj_label fit;
    g_nf = g_nt = g_nl = 0;
    int w = label_fit(&C, r, in, &fit);
    az_rect a = label_rect(r, w);
    label_paint(&C, NULL, a, r, &fit);
    return a;
}

static void test_label_paint_states(void)
{
    label_row two = { 106, 30, 17, 172 };
    /* waits: the frame, the count, the chip, the words in bold */
    pj_label w = { LB_WAITS, LI_TS_NEXT, 0x0FAA00, "Drop", "", 4 };
    az_rect a = paint(&two, &w);
    CHECK(a.x == 266 && a.w == 121);
    CHECK(fills_with(LB_ORANGE) > 0 && texts_with(LB_ORANGE) == 2);
    CHECK(fill_is(a.x + 8, a.y + 6, 6, 18, 0x0FAA00)); /* the chip {x+8, top+6, 6, h-12} */
    int x0 = a.x + 8 + 13 + 28;                        /* the words come after the chip and the icon */
    CHECK(text_at("Drop", x0, LB_WHITE) && text_at("Drop", x0 + 1, LB_WHITE));
    CHECK(text_at("4", a.x + a.w - 8 - 11, LB_ORANGE) && text_at("4", a.x + a.w - 8 - 10, LB_ORANGE)); /* ends at x+W-8 */
    CHECK(g_txt[0].y == 106 + (30 - 17 * 3 / 2) / 2);
    CHECK(fills_with(LB_STOP) == 0 && fills_with(LB_GREY) == 0);
    CHECK(fills_with(LB_WHITE) > 0); /* the icon */
    /* the 2 px frame: whole top and bottom rows, and a side edge in the middle */
    CHECK(fill_is(a.x + 4, a.y, a.w - 8, 1, LB_ORANGE) && fill_is(a.x + 4, a.y + 29, a.w - 8, 1, LB_ORANGE) && fill_is(a.x + 2, a.y + 1, a.w - 4, 1, LB_ORANGE));
    CHECK(fill_is(a.x, a.y + 15, 2, 1, LB_ORANGE) && fill_is(a.x + a.w - 2, a.y + 15, 2, 1, LB_ORANGE));
    CHECK(fill_is(a.x + 2, a.y + 15, a.w - 4, 1, LB_FILL));
    CHECK(fills_with(0x000000) > 0); /* the corners outside radius 6 */
    CHECK(fill_is(a.x, a.y, 4, 1, 0x000000) && fill_is(a.x + a.w - 4, a.y + 29, 4, 1, 0x000000));
    CHECK(all_inside(a, 17));
    /* waits with a suffix: the suffix in grey at px - 6, after the words */
    pj_label s = { LB_WAITS, LI_TS_NEXT, 0x0FAA00, "Break", "2 phrases", 3 };
    a = paint(&two, &s);
    int sx = a.x + 8 + 13 + 28 + 51 + 1 + 7;
    CHECK(text_at("2 phrases", sx, LB_GREY));
    for (int i = 0; i < g_nt && i < 64; i++)
        if (strcmp(g_txt[i].s, "2 phrases") == 0) CHECK(g_txt[i].px == 11);
    CHECK(all_inside(a, 17));
    /* every icon kind paints and stays inside */
    for (int ic = LI_TS_NEXT; ic <= LI_PLAY; ic++) {
        pj_label q = { LB_WAITS, ic, 0xC83200, "Drop", "", 12 };
        label_row four = { 102, 26, 15, 216 };
        a = paint(&four, &q);
        CHECK(fills_with(LB_WHITE) > 3 && all_inside(a, 15));
    }
    /* done: no orange anywhere */
    pj_label dn = { LB_DONE, LI_TS_PREV, 0x0FAA00, "Drop", "", -1 };
    a = paint(&two, &dn);
    CHECK(fills_with(LB_ORANGE) == 0 && texts_with(LB_ORANGE) == 0 && texts_with(LB_WHITE) == 2);
    CHECK(fills_with(LB_STOP) == 0 && all_inside(a, 17));
    /* refused: the red disc with a white bar, the words grey, a cut label inside its rect */
    pj_label rf = { LB_REFUSED, LI_NONE, PHRASE_BAD_RGB, "In a loop", "", -1 };
    a = paint(&two, &rf);
    CHECK(fills_with(LB_STOP) > 10 && fills_with(LB_ORANGE) == 0);
    CHECK(fill_is(a.x + 8 + 4, 106 + 15 - 2, 2 * 11 - 7, 5, LB_WHITE)); /* the bar [x+4, cy-2, x+2r-4, cy+2] of the disc */
    int wx = a.x + 8 + 22 + 7;
    CHECK(text_at("In a loop", wx, LB_GREY) && text_at("In a loop", wx + 1, LB_GREY) && texts_with(LB_WHITE) == 0);
    CHECK(all_inside(a, 17));
    label_row four = { 102, 26, 15, 216 };
    pj_label na = { LB_REFUSED, LI_NONE, PHRASE_BAD_RGB, "No phrase analysis", "", -1 };
    a = paint(&four, &na);
    CHECK(a.w == 168 && a.x >= 216 && all_inside(a, 15) && text_at("No phrase anal", a.x + 8 + 18 + 7, LB_GREY));
    /* cancelled: no red, a grey ring with a cross */
    pj_label cn = { LB_CANCELLED, LI_NONE, PHRASE_BAD_RGB, "Cancelled", "", -1 };
    a = paint(&two, &cn);
    CHECK(fills_with(LB_STOP) == 0 && fills_with(LB_GREY) > 10 && g_nl == 2 && g_ln[0].rgb == LB_GREY);
    CHECK(fills_with(LB_ORANGE) == 0 && texts_with(LB_GREY) == 2 && all_inside(a, 17));
}

typedef void (*test_fn)(void);
int main(int argc, char **argv)
{
    static const struct { const char *name; test_fn fn; } tests[] = {
        { "test_vm_button_at", test_vm_button_at },
        { "test_vm_layout", test_vm_layout },
        { "test_label_rows", test_label_rows },
        { "test_label_fit", test_label_fit },
        { "test_label_fit_cue_drops_deck_whole", test_label_fit_cue_drops_deck_whole },
        { "test_label_paint_states", test_label_paint_states },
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
    printf("test_label: %d tests, %d checks, %d failed\n", n, checks, bad);
    return bad ? 1 : 0;
}
