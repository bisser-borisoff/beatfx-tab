/* SPDX-License-Identifier: GPL-3.0-only */
#include <stdio.h>
#include "tunables.h"

static int total, passed;
#define CHECK(c) do { total++; if (c) passed++; else printf("FAIL: %s (line %d)\n", #c, __LINE__); } while (0)

int main(void)
{
    CHECK(REQ_MAX_AGE_MS == 30);
    CHECK(JUMP_GAP_MS == 300 && CHECK_MS == 500 && CHECK_BEATS == 2);
    CHECK(CHECK_TOL_BEATS == 1.0 && CHECK_TOL_MS == 5 && FRAC_DEN == 1000);
    CHECK(SNAP_BEATS == 0.15);
    printf("test_smoke: %d/%d checks passed\n", passed, total);
    return passed == total ? 0 : 1;
}
