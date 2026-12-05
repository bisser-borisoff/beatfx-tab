/* SPDX-License-Identifier: GPL-3.0-only
 * menupage: see menupage.h. */
#include <string.h>

#include "menupage.h"

static const char *const SEARCH_CHOICES[3] = { "Stock", "Off", "Phrase" };
const mp_setting MP_SETTINGS[MS_N] = {
    [MS_ENABLED]      = { "enabled", "Phrase Pilot", NULL, 2, 1 },
    [MS_TRACK_SEARCH] = { "track-search", "TRACK SEARCH jumps phrases", NULL, 2, 1 },
    [MS_SEARCH]       = { "search-buttons", "SEARCH buttons", SEARCH_CHOICES, 3, 2 }, /* Phrase by default (1.1.0) */
    [MS_ARM_CUE]      = { "arm-cue", "SHIFT + pad arms cue", NULL, 2, 1 },                    /* on by default (b.sr, 2026-12-05) */
    [MS_LABEL]        = { "jump-label", "Jump label", NULL, 2, 1 },
};

static int inside(az_rect r, int x, int y) { return r.h > 0 && x >= r.x && x < r.x + r.w && y >= r.y && y < r.y + r.h; }

void mp_layout_make(az_rect area, int header_h, mp_layout *L)
{
    memset(L, 0, sizeof *L);
    const int y0 = area.y + header_h + MP_TOP, rx = area.x + area.w - MP_PAD_X;
    int fit = 1;
    for (int i = 0; i < MS_N; i++) {
        int y = y0 + i * MP_ROW_H;
        if (y + MP_ROW_H > area.y + area.h) { fit = 0; break; }
        L->row[i] = (az_rect){ area.x, y, area.w, MP_ROW_H };
        if (i == MS_SEARCH) {
            for (int k = 0; k < 3; k++)
                L->ctl[i][k] = (az_rect){ rx - (3 - k) * MP_CHOICE_W - (2 - k) * MP_CHOICE_GAP, y + 2, MP_CHOICE_W, MP_ROW_H - 4 };
        } else {
            L->ctl[i][0] = (az_rect){ rx - MP_BOX, y + (MP_ROW_H - MP_BOX) / 2, MP_BOX, MP_BOX };
        }
    }
    if (fit) {
        int sy = y0 + MS_N * MP_ROW_H + MP_GAP, h = area.y + area.h - sy;
        L->status = (az_rect){ area.x, sy, area.w, h > 0 ? h : 0 };
    } else {
        L->status = (az_rect){ area.x, area.y + area.h, area.w, 0 };
    }
}

void mp_layout_status(az_rect area, int header_h, mp_layout *L)
{
    memset(L, 0, sizeof *L);
    const int y = area.y + header_h + MP_TOP;
    if (y + MP_ROW_H > area.y + area.h) {
        L->status = (az_rect){ area.x, area.y + area.h, area.w, 0 };
        return;
    }
    L->hint = (az_rect){ area.x, y, area.w, MP_ROW_H };
    int sy = y + MP_ROW_H + MP_GAP, h = area.y + area.h - sy;
    L->status = (az_rect){ area.x, sy, area.w, h > 0 ? h : 0 };
}

int mp_hit(const mp_layout *L, int x, int y, int *choice)
{
    if (choice) *choice = -1;
    for (int i = 0; i < MS_N; i++) {
        if (!inside(L->row[i], x, y)) continue;
        if (i == MS_SEARCH && choice)
            for (int k = 0; k < 3; k++)
                if (inside(L->ctl[i][k], x, y)) *choice = k;
        return i;
    }
    return -1;
}

int mp_clamp(int setting, int v)
{
    if (setting < 0 || setting >= MS_N) return 0;
    return v >= 0 && v < MP_SETTINGS[setting].nchoices ? v : MP_SETTINGS[setting].def;
}

int mp_tap_value(int setting, int cur, int choice)
{
    if (setting < 0 || setting >= MS_N) return 0;
    if (!MP_SETTINGS[setting].choices) return cur != 0 ? 0 : 1;
    if (choice >= 0 && choice < MP_SETTINGS[setting].nchoices) return choice;
    return (mp_clamp(setting, cur) + 1) % MP_SETTINGS[setting].nchoices;
}

int mp_click_value(int setting, int cur) { return mp_tap_value(setting, cur, -1); }

int mp_knob(int focus, int dir)
{
    int f = focus + dir;
    return f < -1 ? -1 : f > MS_N - 1 ? MS_N - 1 : f;
}

void mp_paint(const az_core_v1 *C, az_draw *d, const mp_layout *L, const int v[MS_N], int focus)
{
    if (L->hint.h > 0)
        C->draw_text(d, L->hint.x + MP_PAD_X, L->hint.y + (MP_ROW_H - MP_TEXT_PX * 3 / 2) / 2, MP_HINT, MP_TEXT_PX,
                     C->color(AZ_COL_TEXT_DIM));
    for (int i = 0; i < MS_N; i++) {
        const az_rect r = L->row[i];
        if (r.h <= 0) continue;
        const mp_setting *s = &MP_SETTINGS[i];
        const int lx = r.x + MP_PAD_X, ctl_left = L->ctl[i][0].x;
        char buf[64];
        size_t n = strlen(s->label);
        if (n >= sizeof buf) n = sizeof buf - 1;
        memcpy(buf, s->label, n);
        buf[n] = 0;
        while (n > 0 && C->text_width(buf, MP_TEXT_PX) > ctl_left - 8 - lx) {
            n--;
            while (n > 0 && ((unsigned char)buf[n] & 0xC0) == 0x80) n--;   /* whole UTF-8 characters */
            buf[n] = 0;
        }
        C->draw_text(d, lx, r.y + (MP_ROW_H - MP_TEXT_PX * 3 / 2) / 2, buf, MP_TEXT_PX, C->color(AZ_COL_TEXT));
        if (!s->choices) {
            const az_rect b = L->ctl[i][0];
            C->draw_checkbox(d, b.x, b.y, MP_BOX, v[i] != 0, focus == i);
        } else {
            for (int k = 0; k < s->nchoices && k < 3; k++) {
                const az_rect b = L->ctl[i][k];
                const int sel = v[i] == k;
                if (sel) C->fill_rect(d, b.x, b.y, b.w, b.h, C->color(AZ_COL_HI));
                C->draw_rect(d, b.x, b.y, b.w, b.h, 1, C->color(AZ_COL_TEXT_DIM));
                const int tw = C->text_width(s->choices[k], MP_CHOICE_PX);
                C->draw_text(d, b.x + (b.w - tw) / 2, b.y + (b.h - MP_CHOICE_PX * 3 / 2) / 2, s->choices[k], MP_CHOICE_PX,
                             C->color(sel ? AZ_COL_HI_TEXT : AZ_COL_TEXT));
            }
        }
        if (focus == i) C->draw_rect(d, r.x, r.y, r.w, r.h, 2, C->color(AZ_COL_HI));
    }
}
