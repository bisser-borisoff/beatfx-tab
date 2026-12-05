/* SPDX-License-Identifier: GPL-3.0-only
 * label: see label.h. */
#include "label.h"

#include <math.h>
#include <stdio.h>
#include <string.h>

#define PAD 8       /* left and right of the content */
#define GAP 7       /* between the parts */
#define CHIP_W 6
#define CORNER 6    /* the pill's corner radius */
#define FRAME 2     /* the waiting pill's frame */

int label_same(const pj_label *a, const pj_label *b)
{
    return a->state == b->state && a->icon == b->icon && a->chip == b->chip && a->count == b->count &&
           strcmp(a->words, b->words) == 0 && strcmp(a->suffix, b->suffix) == 0;
}

/* ---- the view mode ---- */

int vm_button_at(int x, int y)
{
    if (y < 17 || y > 49 || x < 180 || x > 377) return VB_NONE;
    return x <= 243 ? VB_2 : x <= 312 ? VB_24 : VB_4;
}

int vm_layout(int view, int deck_count, int theme, int last_button)
{
    if (view != AZ_VIEW_DECK || theme != 0) return LV_NONE;
    if (deck_count == 2) return LV_TWO;
    if (deck_count != 4) return LV_NONE;
    return last_button == VB_24 ? LV_TWO : last_button == VB_4 ? LV_FOUR : LV_NONE;
}

/* ---- the rows ---- */

int label_row_of(int lv, int pm_on, int deck, const int side_alt[2], label_row *out)
{
    static const int TWO_TOP[2][2] = { { 106, 310 }, { 153, 332 } };                      /* [pm][side] */
    static const int FOUR_TOP[2][4] = { { 224, 346, 102, 468 }, { 276, 380, 172, 484 } }; /* [pm][deck] */
    pm_on = pm_on != 0;
    if (deck < 0 || deck > 3) return 0;
    if (lv == LV_TWO) {
        int side = deck & 1, alt = side_alt[side] < 0 ? 0 : side_alt[side];
        if ((deck >> 1) != alt) return 0;
        *out = (label_row){ TWO_TOP[pm_on][side], 30, 17, 172 };
        return 1;
    }
    if (lv == LV_FOUR) {
        *out = (label_row){ FOUR_TOP[pm_on][deck], 26, 15, 216 };
        return 1;
    }
    return 0;
}

/* ---- the width ---- */

static int tri_w(const label_row *r) { return (int)((r->h / 2) * 0.62); }

static int icon_of(const pj_label *l) { return l->state == LB_WAITS || l->state == LB_DONE ? l->icon : LI_NONE; }
static int has_count(const pj_label *l) { return l->state == LB_WAITS && l->count >= 0; }
static int has_chip(const pj_label *l) { return l->chip != PHRASE_BAD_RGB; }
static int has_disc(const pj_label *l) { return l->state == LB_REFUSED || l->state == LB_CANCELLED; }

static int icon_w(int icon, int tw)
{
    switch (icon) {
    case LI_TS_NEXT:
    case LI_TS_PREV: return 2 * tw + 3;
    case LI_S_FWD:
    case LI_S_BACK: return 2 * tw;
    case LI_PLAY: return tw;
    }
    return 0;
}

static int suffix_px(const label_row *r) { return r->px - 6; }

static int width_of(const az_core_v1 *C, const label_row *r, const pj_label *l)
{
    char num[16];
    int w = PAD, icon = icon_of(l);
    if (has_disc(l)) w += (r->h - 8) + GAP;
    if (has_chip(l)) w += CHIP_W + GAP;
    if (icon != LI_NONE) w += icon_w(icon, tri_w(r)) + GAP;
    w += C->text_width(l->words, r->px) + 1;
    if (l->suffix[0]) w += GAP + C->text_width(l->suffix, suffix_px(r));
    if (has_count(l)) {
        snprintf(num, sizeof num, "%d", l->count);
        w += C->text_width(num, r->px) + 1 + 12;
    }
    return w + PAD;
}

int label_fit(const az_core_v1 *C, const label_row *r, const pj_label *in, pj_label *out)
{
    const int avail = LABEL_RIGHT - r->left_min;
    *out = *in;
    out->words[sizeof out->words - 1] = 0;
    out->suffix[sizeof out->suffix - 1] = 0;
    int w = width_of(C, r, out);
    if (w <= avail) return w;
    out->suffix[0] = 0;
    w = width_of(C, r, out);
    /* drop a trailing " with deck N" whole: a character cut would leave "... deck" next to the count */
    char *with = strstr(out->words, " with deck ");
    if (w > avail && with) {
        *with = 0;
        w = width_of(C, r, out);
    }
    while (w > avail && out->words[0]) {
        size_t n = strlen(out->words);
        do n--;
        while (n > 0 && ((unsigned char)out->words[n] & 0xC0) == 0x80);
        out->words[n] = 0;
        while (n > 0 && out->words[n - 1] == ' ') out->words[--n] = 0;
        w = width_of(C, r, out);
    }
    return w;
}

az_rect label_rect(const label_row *r, int w)
{
    return (az_rect){ LABEL_RIGHT - w, r->top, w, r->h };
}

/* ---- the paint ---- */

/* how many pixels the corner of radius rad cuts off a row (0 = the row's end is whole); row counted from the
 * nearer top or bottom edge of a box of `rows` rows */
static int corner_cut(int rad, int row, int rows)
{
    if (row >= rows - rad) row = rows - 1 - row;
    if (row >= rad || row < 0) return 0;
    double dy = rad - row - 0.5;
    return rad - (int)(sqrt((double)rad * rad - dy * dy) + 0.5);
}

/* the pill: black outside the corners, LB_FILL inside, and a frame of FRAME px in `frame` (0 = none) */
static void paint_body(const az_core_v1 *C, az_draw *d, az_rect a, int frame_on)
{
    for (int i = 0; i < a.h; i++) {
        int c = corner_cut(CORNER, i, a.h), y = a.y + i;
        if (c > 0) {
            C->fill_rect(d, a.x, y, c, 1, 0x000000);
            C->fill_rect(d, a.x + a.w - c, y, c, 1, 0x000000);
        }
        if (!frame_on) {
            C->fill_rect(d, a.x + c, y, a.w - 2 * c, 1, LB_FILL);
        } else if (i < FRAME || i >= a.h - FRAME) {
            C->fill_rect(d, a.x + c, y, a.w - 2 * c, 1, LB_ORANGE);
        } else {
            int ci = FRAME + corner_cut(CORNER - FRAME, i - FRAME, a.h - 2 * FRAME);
            if (ci < c) ci = c;
            C->fill_rect(d, a.x + c, y, ci - c, 1, LB_ORANGE);
            C->fill_rect(d, a.x + ci, y, a.w - 2 * ci, 1, LB_FILL);
            C->fill_rect(d, a.x + a.w - ci, y, ci - c, 1, LB_ORANGE);
        }
    }
}

/* a filled disc of radius rad whose box starts at (x, cy - rad), one fill per pixel row */
static void paint_disc(const az_core_v1 *C, az_draw *d, int x, int cy, int rad, uint32_t rgb)
{
    for (int dy = -rad; dy < rad; dy++) {
        double hw = sqrt((double)rad * rad - (dy + 0.5) * (dy + 0.5));
        int n = (int)(hw + 0.5);
        if (n > 0) C->fill_rect(d, x + rad - n, cy + dy, 2 * n, 1, rgb);
    }
}

/* one triangle of height h and width w, apex right or left, one fill per pixel row */
static void paint_tri(const az_core_v1 *C, az_draw *d, int x, int cy, int h, int w, int right, uint32_t rgb)
{
    int half = h / 2;
    for (int dy = -half; dy <= half; dy++) {
        int len = (int)(w * (1.0 - fabs((double)dy) / (h / 2.0)) + 0.5);
        if (len < 1) len = 1;
        C->fill_rect(d, right ? x : x + w - len, cy + dy, len, 1, rgb);
    }
}

static void paint_icon(const az_core_v1 *C, az_draw *d, int icon, int x, int cy, int ih, int tw)
{
    int half = ih / 2;
    switch (icon) {
    case LI_TS_NEXT:
        paint_tri(C, d, x, cy, ih, tw, 1, LB_WHITE);
        paint_tri(C, d, x + tw, cy, ih, tw, 1, LB_WHITE);
        C->fill_rect(d, x + 2 * tw, cy - half, 3, 2 * half + 1, LB_WHITE);
        break;
    case LI_TS_PREV:
        C->fill_rect(d, x, cy - half, 3, 2 * half + 1, LB_WHITE);
        paint_tri(C, d, x + 3, cy, ih, tw, 0, LB_WHITE);
        paint_tri(C, d, x + 3 + tw, cy, ih, tw, 0, LB_WHITE);
        break;
    case LI_S_FWD:
        paint_tri(C, d, x, cy, ih, tw, 1, LB_WHITE);
        paint_tri(C, d, x + tw, cy, ih, tw, 1, LB_WHITE);
        break;
    case LI_S_BACK:
        paint_tri(C, d, x, cy, ih, tw, 0, LB_WHITE);
        paint_tri(C, d, x + tw, cy, ih, tw, 0, LB_WHITE);
        break;
    case LI_PLAY: paint_tri(C, d, x, cy, ih, tw, 1, LB_WHITE); break;
    }
}

/* bold: the text at x and at x + 1 */
static void bold_text(const az_core_v1 *C, az_draw *d, int x, int top, int h, const char *s, int px, uint32_t rgb)
{
    int y = top + (h - px * 3 / 2) / 2;
    C->draw_text(d, x, y, s, px, rgb);
    C->draw_text(d, x + 1, y, s, px, rgb);
}

void label_paint(const az_core_v1 *C, az_draw *d, az_rect a, const label_row *r, const pj_label *l)
{
    const int top = a.y, h = r->h, cy = top + h / 2, ih = h / 2, tw = tri_w(r), icon = icon_of(l);
    int x = a.x + PAD;
    paint_body(C, d, a, l->state == LB_WAITS);
    if (has_disc(l)) {
        int rad = (h - 8) / 2;
        if (l->state == LB_REFUSED) {
            paint_disc(C, d, x, cy, rad, LB_STOP);
            C->fill_rect(d, x + 4, cy - 2, 2 * rad - 7, 5, LB_WHITE);
        } else { /* cancelled: a grey ring with a cross */
            paint_disc(C, d, x, cy, rad, LB_GREY);
            paint_disc(C, d, x + 2, cy, rad - 2, LB_FILL);
            int k = rad / 2 - 1;
            C->draw_line(d, x + rad - k, cy - k, x + rad + k, cy + k, 2, LB_GREY);
            C->draw_line(d, x + rad - k, cy + k, x + rad + k, cy - k, 2, LB_GREY);
        }
        x += 2 * rad + GAP;
    }
    if (has_chip(l)) {
        C->fill_rect(d, x, top + 6, CHIP_W, h - 12, l->chip);
        x += CHIP_W + GAP;
    }
    if (icon != LI_NONE) {
        paint_icon(C, d, icon, x, cy, ih, tw);
        x += icon_w(icon, tw) + GAP;
    }
    uint32_t col = has_disc(l) ? LB_GREY : LB_WHITE;
    bold_text(C, d, x, top, h, l->words, r->px, col);
    x += C->text_width(l->words, r->px) + 1;
    if (l->suffix[0]) {
        x += GAP;
        bold_text(C, d, x, top, h, l->suffix, suffix_px(r), LB_GREY);
    }
    if (has_count(l)) {
        char num[16];
        snprintf(num, sizeof num, "%d", l->count);
        bold_text(C, d, a.x + a.w - PAD - (C->text_width(num, r->px) + 1), top, h, num, r->px, LB_ORANGE);
    }
}
