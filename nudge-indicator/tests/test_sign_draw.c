/* SPDX-License-Identifier: GPL-3.0-only */
#include <stdio.h>
#include <string.h>

#include "geometry.h"
#include "sign_draw.h"
#include "tunables.h"

static int total, passed;
#define CHECK(c) do { total++; if (c) passed++; else printf("FAIL: %s (line %d)\n", #c, __LINE__); } while (0)

typedef struct { int x, y, w, h; uint32_t c; } fill_rec;
typedef struct { int x, y, px; uint32_t c; char s[16]; } text_rec;
static fill_rec g_fill[16];
static text_rec g_text[16];
static int g_nfill, g_ntext;
typedef struct { int x, y, w, h; const unsigned char *rgba; } img_rec;
static img_rec g_img[4];
static int g_nimg;

/* every fill also lands in a raster of the box, so a drawing is checked pixel by pixel; g_outside counts pixels
 * painted outside the box */
static az_rect g_area;
static uint32_t g_px[BOX_H][BOX_W];
static int g_outside;
static void f_fill(az_draw *d, int x, int y, int w, int h, uint32_t c)
{
    (void)d;
    if (g_nfill < 16) g_fill[g_nfill] = (fill_rec){ x, y, w, h, c };
    g_nfill++;
    for (int yy = y; yy < y + h; yy++)
        for (int xx = x; xx < x + w; xx++) {
            int bx = xx - g_area.x, by = yy - g_area.y;
            if (bx < 0 || by < 0 || bx >= BOX_W || by >= BOX_H) g_outside++;
            else g_px[by][bx] = c;
        }
}
static void f_text(az_draw *d, int x, int y, const char *s, int px, uint32_t c)
{
    (void)d;
    if (g_ntext < 16) {
        g_text[g_ntext] = (text_rec){ x, y, px, c, "" };
        snprintf(g_text[g_ntext].s, sizeof g_text[g_ntext].s, "%s", s);
    }
    g_ntext++;
}
static int f_image(az_draw *d, int x, int y, const unsigned char *rgba, int w, int h)
{
    (void)d;
    if (g_nimg < 4) g_img[g_nimg] = (img_rec){ x, y, w, h, rgba };
    g_nimg++;
    return 0;
}
static int f_text_width(const char *s, int px) { return (int)strlen(s) * px * 3 / 5; }

static az_core_v1 g_core;
static void paint(az_rect area, sign_state s)
{
    g_nfill = g_ntext = g_nimg = 0;
    g_area = area;
    g_outside = 0;
    memset(g_px, 0xff, sizeof g_px); /* nothing painted yet */
    g_core.size = sizeof g_core;
    g_core.draw_image = f_image;
    g_core.fill_rect = f_fill;
    g_core.draw_text = f_text;
    g_core.text_width = f_text_width;
    sign_paint(&g_core, NULL, area, &s);
}
static int fill_is(int i, int x, int y, int w, int h, uint32_t c)
{
    return i < g_nfill && g_fill[i].x == x && g_fill[i].y == y && g_fill[i].w == w && g_fill[i].h == h &&
           g_fill[i].c == c;
}
static int text_is(int i, const char *s, int x, int y, int px, uint32_t c)
{
    return i < g_ntext && strcmp(g_text[i].s, s) == 0 && g_text[i].x == x && g_text[i].y == y &&
           g_text[i].px == px && g_text[i].c == c;
}

static void test_nudge(void)
{
    paint((az_rect){ 456, 259, 89, 27 }, (sign_state){ 0, 12, 12, 0, 0 });
    CHECK(g_nfill == 3);
    CHECK(fill_is(0, 456, 259, 89, 27, COL_BG));
    CHECK(fill_is(1, 471, 261, 5, 10, COL_TICK));
    CHECK(fill_is(2, 483, 271, 5, 10, COL_TICK));
    CHECK(g_ntext == 2);
    CHECK(text_is(0, "12", 494, 259 + NUM_DY, NUM_PX, COL_NUM));
    CHECK(text_is(1, "ms", 494 + f_text_width("12", NUM_PX) + UNIT_GAP, 259 + UNIT_DY, UNIT_PX, COL_UNIT));
}

static void test_nudge_left(void)   /* dx -4, ms 4: deck 2's tick at x 467 */
{
    paint((az_rect){ 456, 259, 89, 27 }, (sign_state){ 0, -4, 4, 0, 0 });
    CHECK(g_nfill == 3);
    CHECK(fill_is(0, 456, 259, 89, 27, COL_BG));
    CHECK(fill_is(1, 471, 261, 5, 10, COL_TICK));
    CHECK(fill_is(2, 467, 271, 5, 10, COL_TICK));
    CHECK(g_ntext == 2 && strcmp(g_text[0].s, "4") == 0);
    CHECK(text_is(0, "4", 494, 259 + NUM_DY, NUM_PX, COL_NUM));
    CHECK(text_is(1, "ms", 494 + f_text_width("4", NUM_PX) + UNIT_GAP, 259 + UNIT_DY, UNIT_PX, COL_UNIT));
}

/* In phase (b.sr's B5, 2026-12-06): a 1 px square x 4..30, rows 0..26, and two triangles pointing at each other,
 * centred on x 17: rows 3..11 pointing down and rows 15..23 pointing up, a 3-row gap between them. */
static uint32_t locked_expected(int x, int y)
{
    static const int rows[9] = { 11, 9, 9, 7, 5, 5, 3, 3, 1 };
    if ((x == 4 || x == 30) && y >= 0 && y <= 26) return COL_LOCK;
    if ((y == 0 || y == 26) && x >= 4 && x <= 30) return COL_LOCK;
    int w = y >= 3 && y <= 11 ? rows[y - 3] : y >= 15 && y <= 23 ? rows[23 - y] : 0;
    if (w && x >= 17 - w / 2 && x <= 17 + w / 2) return COL_LOCK;
    return COL_BG;
}
static int locked_matches(void)
{
    int bad = 0;
    for (int y = 0; y < BOX_H; y++)
        for (int x = 0; x < BOX_W; x++)
            if (g_px[y][x] != locked_expected(x, y)) {
                if (bad < 5) printf("  locked pixel %d,%d: 0x%06x, want 0x%06x\n", x, y, (unsigned)g_px[y][x],
                                    (unsigned)locked_expected(x, y));
                bad++;
            }
    return bad == 0 && g_outside == 0;
}

static void test_locked(void)
{
    paint((az_rect){ 456, 259, 89, 27 }, (sign_state){ 1, 0, 0, 0, 0 });
    CHECK(fill_is(0, 456, 259, 89, 27, COL_BG)); /* the box first */
    CHECK(locked_matches());
    CHECK(g_ntext == 0 && g_nimg == 0);
}

static void test_other_box(void)    /* every x and y moves with the box */
{
    paint((az_rect){ 42, 90, 89, 27 }, (sign_state){ 0, 12, 12, 0, 0 });
    CHECK(g_nfill == 3);
    CHECK(fill_is(0, 42, 90, 89, 27, COL_BG));
    CHECK(fill_is(1, 57, 92, 5, 10, COL_TICK));
    CHECK(fill_is(2, 69, 102, 5, 10, COL_TICK));
    CHECK(g_ntext == 2);
    CHECK(text_is(0, "12", 80, 90 + NUM_DY, NUM_PX, COL_NUM));
    CHECK(text_is(1, "ms", 80 + f_text_width("12", NUM_PX) + UNIT_GAP, 90 + UNIT_DY, UNIT_PX, COL_UNIT));
    paint((az_rect){ 42, 90, 89, 27 }, (sign_state){ 1, 0, 0, 0, 0 });
    CHECK(fill_is(0, 42, 90, 89, 27, COL_BG));
    CHECK(locked_matches());
    CHECK(g_ntext == 0);
}

static void test_three_digits_fit(void)
{
    az_rect areas[2] = { { BOX_OFF_X, BOX_OFF_Y, BOX_W, BOX_H }, { BOX_ON_X, BOX_ON_Y, BOX_W, BOX_H } };
    for (int i = 0; i < 2; i++) {
        paint(areas[i], (sign_state){ 0, DX_MAX, 240, 0, 0 });
        CHECK(g_ntext == 2 && strcmp(g_text[0].s, "240") == 0);
        int end = g_text[0].x + f_text_width("240", NUM_PX) + UNIT_GAP + f_text_width("ms", UNIT_PX);
        CHECK(end <= areas[i].x + BOX_W);
    }
}

static void test_tempo_symbol(void)
{
    az_rect areas[2] = { { BOX_OFF_X, BOX_OFF_Y, BOX_W, BOX_H }, { BOX_ON_X, BOX_ON_Y, BOX_W, BOX_H } };
    const unsigned char *bmp[2] = { NULL, NULL };
    for (int i = 0; i < 2; i++) {
        for (int match = 0; match < 2; match++) {
            paint(areas[i], (sign_state){ .tempo = 1, .match = match, .locked = 1, .dx = 9, .ms = 77 });
            CHECK(g_nfill == 1 && fill_is(0, areas[i].x, areas[i].y, BOX_W, BOX_H, COL_BG)); /* no ticks */
            CHECK(g_nimg == 1 && g_img[0].x == areas[i].x + 4 && g_img[0].y == areas[i].y + 4 &&
                  g_img[0].w == 26 && g_img[0].h == 16);
            CHECK(g_ntext == 1);
            CHECK(text_is(0, "TEMPO", areas[i].x + 38, areas[i].y + 3, UNIT_PX, match ? COL_LOCK : COL_UNIT));
            CHECK(g_text[0].x + f_text_width("TEMPO", UNIT_PX) <= areas[i].x + BOX_W);
            bmp[match] = g_img[0].rgba;
        }
    }
    CHECK(bmp[0] && bmp[1] && bmp[0] != bmp[1]);
    /* the bitmaps: opaque, inside the box, the symbol's own colours where the ink is */
    CHECK(SYM_DX + SYM_W <= WORD_DX && SYM_DY + SYM_H <= BOX_H);
    int green = 0, grey = 0;
    for (int p = 0; p < 26 * 16; p++) {
        const unsigned char *g = bmp[1] + p * 4, *w = bmp[0] + p * 4;
        CHECK(g[3] == 255 && w[3] == 255);
        if (g[0] == 0x2E && g[1] == 0xE0 && g[2] == 0x6A) green++;
        if (w[0] == 0x96 && w[1] == 0x96 && w[2] == 0x96) grey++;
    }
    CHECK(green > 150);   /* two filled circles */
    CHECK(grey > 40);     /* two outlines */
    /* without draw_image only the word is drawn */
    g_nfill = g_ntext = g_nimg = 0;
    az_core_v1 old = g_core;
    old.draw_image = NULL;
    sign_paint(&old, NULL, areas[0], &(sign_state){ .tempo = 1, .match = 1 });
    CHECK(g_nimg == 0 && g_ntext == 1 && g_nfill == 1);
}

static void test_same(void)
{
    sign_state t0 = { .tempo = 1, .match = 0 }, t1 = { .tempo = 1, .match = 1 }, t1b = { .tempo = 1, .match = 1, .ms = 9 };
    sign_state lk = { .locked = 1 }, nd = { .dx = 3, .ms = 7 };
    CHECK(!sign_same(&t0, &t1) && sign_same(&t1, &t1b));   /* the symbol: only its colour counts */
    CHECK(!sign_same(&t1, &lk) && !sign_same(&lk, &t1) && !sign_same(&t0, &nd) && !sign_same(&nd, &t0));
    sign_state a = { 1, 3, 7, 0, 0 }, b = { 1, 0, 0, 0, 0 };
    CHECK(sign_same(&a, &b));                 /* locked ignores dx and ms */
    sign_state c = { 0, 3, 7, 0, 0 }, d = { 0, 4, 7, 0, 0 }, e = { 0, 3, 8, 0, 0 }, f = { 0, 3, 7, 0, 0 };
    CHECK(!sign_same(&c, &d));
    CHECK(!sign_same(&c, &e));
    CHECK(sign_same(&c, &f));
    CHECK(!sign_same(&a, &c));                /* locked vs nudging */
}

int main(void)
{
    test_nudge();
    test_nudge_left();
    test_locked();
    test_other_box();
    test_three_digits_fit();
    test_tempo_symbol();
    test_same();
    printf("test_sign_draw: %d/%d checks passed\n", passed, total);
    return passed == total ? 0 : 1;
}
