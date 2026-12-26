/* SPDX-License-Identifier: GPL-3.0-only
 *
 * The label must not send the waveform lanes down the X server's slow path (geometry.h, NOTCHES). Model: EP147 updates
 * a lane as one rectangle; X clips it by the label and its notches into boxes, one per band of rows; the deck's
 * modesetting driver rotates up to 4 boxes one by one, any box of 4096 pixels or less or longer than 16:1 on the CPU,
 * and more than 4 boxes as one box around them all.
 */
#include <stdio.h>
#include <string.h>

#include "geometry.h"

static int g_fail, g_checks;
#define CHECK(cond)                                                                      \
    do {                                                                                 \
        g_checks++;                                                                      \
        if (!(cond)) {                                                                   \
            g_fail++;                                                                    \
            printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond);                       \
        }                                                                                \
    } while (0)

typedef struct { int x, y, w, h; } box;

/* The lane minus the covers. Every cover reaches or joins the label's right part, so a row keeps one span: x .. end. */
static int clip(box lane, const box *c, int n, box *out)
{
    int k = 0;
    for (int y = lane.y; y < lane.y + lane.h; y++) {
        int end = lane.x + lane.w;
        for (int i = 0; i < n; i++)
            if (y >= c[i].y && y < c[i].y + c[i].h && c[i].x < end) end = c[i].x;
        if (k && out[k - 1].x + out[k - 1].w == end) out[k - 1].h++;
        else out[k++] = (box){ lane.x, y, end - lane.x, 1 };
    }
    return k;
}

static int slow(box b) { return b.w * b.h <= 4096 || b.w > 16 * b.h || b.h > 16 * b.w; }

static long cpu_pixels(const box *b, int n)
{
    if (n > 4) {
        box e = b[0];
        for (int i = 1; i < n; i++) {
            if (b[i].w > e.w) e.w = b[i].w;
            e.h = b[i].y + b[i].h - e.y;
        }
        return slow(e) ? (long)e.w * e.h : 0;
    }
    long s = 0;
    for (int i = 0; i < n; i++)
        if (slow(b[i])) s += (long)b[i].w * b[i].h;
    return s;
}

static int covers(int dy, int notches, box *c)
{
    c[0] = (box){ LABEL_X, LABEL_Y + dy, LABEL_W, LABEL_H };
    for (int i = 0; i < notches; i++) c[1 + i] = (box){ LABEL_X - 1, LABEL_Y + dy + (2 * i + 1) * NOTCH_H, 1, NOTCH_H };
    return 1 + notches;
}

int main(void)
{
    box c[1 + NOTCHES], b[128];
    /* deck 1's lane on 4 DECK, from the deck (X DAMAGE, 2026-12-26) */
    const box lane4 = { 40, 211, 1220, 84 };
    int n = clip(lane4, c, covers(DECK4_DY, 0, c), b);
    CHECK(n == 2 && b[0].w == 1220 && b[0].h == 60 && b[1].w == 1066 && b[1].h == 24); /* as recorded */
    CHECK(cpu_pixels(b, n) == 98784);                                                  /* the stutter */
    n = clip(lane4, c, covers(DECK4_DY, NOTCHES, c), b);
    CHECK(n == 5 && cpu_pixels(b, n) == 0);
    for (int i = 0; i < n; i++) CHECK(b[i].w * b[i].h > 4096 && b[i].h > 2); /* the upload stays in hardware */

    /* 2 DECK, 2/4 DECK and the Phase Meter's lanes: any lane that starts well above the label and ends 24 rows or
     * more below its top */
    for (int x0 = 40; x0 <= 212; x0 += 172) /* the left deck tab closed, open */
    for (int top = 80; top <= 180; top++)
        for (int bottom = LABEL_Y + 4 * NOTCH_H; bottom <= 310; bottom++) {
            box lane = { x0, top, 1260 - x0, bottom - top };
            n = clip(lane, c, covers(0, NOTCHES, c), b);
            int up = 1;
            for (int i = 1; i <= 4; i++) up &= b[i].h != NOTCH_H || b[i].w * b[i].h > 4096;
            if (n <= 4 || cpu_pixels(b, n) || !up) {
                printf("lane y %d-%d: %d boxes, %ld pixels on the CPU\n", top, bottom, n, cpu_pixels(b, n));
                CHECK(0);
                top = 999;
                break;
            }
        }
    CHECK(1);
    printf("test_lane_boxes: %d checks, %d failed\n", g_checks, g_fail);
    return g_fail != 0;
}
