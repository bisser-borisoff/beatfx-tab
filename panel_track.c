/* SPDX-License-Identifier: GPL-3.0-only */
#include "panel_track.h"

#include "geometry.h"

int pt_on_touch(int state, int x, int y, int dy)
{
    y -= dy;
    if (x >= TAB_TOUCH_X0 && y >= TAB_Y0 && y <= TAB_Y1) return PT_OPEN;
    if (x >= HANDLE_X0 && x <= HANDLE_X1 && y >= HANDLE_Y0 && y <= HANDLE_Y1) return PT_CLOSED;
    return state;
}

static int inside(int v, int lo, int hi)
{
    return v >= lo + LAYOUT_SURE && v <= hi - LAYOUT_SURE;
}

int pt_layout_touch(int x, int y)
{
    if (x < LAYOUT_X0 || x > LAYOUT_X1 || y < LAYOUT_Y0 || y > LAYOUT_Y1) return 0;
    if (inside(y, LB_Y0, LB_Y1)) {
        if (inside(x, LB2_X0, LB2_X1) || inside(x, LB24_X0, LB24_X1)) return 2;
        if (inside(x, LB4_X0, LB4_X1)) return 4;
    }
    return PT_LAYOUT_UNSURE;
}

int pt_in_zones(int x, int y)
{
    return pt_on_touch(PT_UNKNOWN, x, y, 0) != PT_UNKNOWN || pt_on_touch(PT_UNKNOWN, x, y, DECK4_DY) != PT_UNKNOWN;
}

int pt_ti_button(int x, int y) { return x >= TI_BUTTON_X0 && y <= TI_BUTTON_Y1; }
