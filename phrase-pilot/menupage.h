/* SPDX-License-Identifier: GPL-3.0-only
 *
 * menupage: the mod's settings table, and the page that shows them on a core without Mod Menu rows (design §3.9):
 * the page layout, the hit test, the value changes and the paint. With rows (1.1.0) the settings are rows under the
 * Phrase Pilot switch and the page is Status under one line (mp_layout_status). Pure apart from the core's draw calls.
 * phrase-jump.c owns the rows, the cfg and the page's input.
 */
#ifndef PJ_MENUPAGE_H
#define PJ_MENUPAGE_H

#include <stdint.h>

#include "azmod-mod.h"

enum { MS_ENABLED, MS_TRACK_SEARCH, MS_SEARCH, MS_ARM_CUE, MS_LABEL, MS_N };
typedef struct {
    const char *key;            /* cfg key */
    const char *label;          /* the text on the page */
    const char *const *choices; /* NULL: a checkbox (0 off, 1 on); else the button texts */
    int nchoices;               /* 2 for a checkbox */
    int def;
} mp_setting;
extern const mp_setting MP_SETTINGS[MS_N];
#define MP_PAD_X 24
#define MP_TOP 8
#define MP_ROW_H 32
#define MP_TEXT_PX 18
#define MP_BOX 24
#define MP_CHOICE_W 104
#define MP_CHOICE_GAP 8
#define MP_CHOICE_PX 16
#define MP_GAP 8
typedef struct {
    az_rect row[MS_N];        /* h = 0: the row did not fit (not drawn, not hit) */
    az_rect ctl[MS_N][3];     /* [i][0] the checkbox; MS_SEARCH: the three buttons */
    az_rect status;           /* the rest of the area, for Status; h = 0 when nothing is left */
    az_rect hint;             /* mp_layout_status: the line that says where the settings are; h = 0 otherwise */
} mp_layout;
#define MP_HINT "Settings: Mod Menu > Phrase Pilot"
void mp_layout_make(az_rect area, int header_h, mp_layout *L);
/* 1.1.0: the page when the settings are Mod Menu rows: no setting rows, MP_HINT on top, Status below */
void mp_layout_status(az_rect area, int header_h, mp_layout *L);
int mp_hit(const mp_layout *L, int x, int y, int *choice); /* setting or -1; *choice = button 0..2 (MS_SEARCH) or -1 */
int mp_tap_value(int setting, int cur, int choice);
int mp_click_value(int setting, int cur);
int mp_knob(int focus, int dir);                            /* focus -1 = none */
int mp_clamp(int setting, int v);                           /* outside 0..nchoices-1 -> def */
void mp_paint(const az_core_v1 *C, az_draw *d, const mp_layout *L, const int v[MS_N], int focus);

#endif
