/* SPDX-License-Identifier: GPL-3.0-only
 *
 * tsearch: the TRACK SEARCH takeover filter (see tsearch.h). Bus thread: a few byte operations. */
#include "tsearch.h"

void ts_init(ts_state *s, uint8_t fwd_bit, uint8_t back_bit)
{
    s->last[0] = s->last[1] = 0;
    s->taken[0] = s->taken[1] = 0;
    s->fwd_bit = fwd_bit;
    s->back_bit = back_bit;
}

void ts_filter(ts_state *s, uint8_t *frame, int len, const int active[2], int ev[2])
{
    ev[0] = TS_NONE;
    ev[1] = TS_NONE;
    if (len < 0x14)
        return;
    const uint8_t mask = (uint8_t)(s->fwd_bit | s->back_bit);
    for (int side = 0; side < 2; side++) {
        uint8_t *b = &frame[0x0b + 8 * side];
        uint8_t cur = *b & mask;
        uint8_t rise = (uint8_t)(cur & ~s->last[side]);
        s->last[side] = cur;
        s->taken[side] &= cur; /* a released button is no longer taken */
        int ours = active[side] && !(frame[0x09 + 8 * side] & 0x80);
        if (ours)
            s->taken[side] |= cur; /* what we clear now stays cleared until its button is released */
        /* a taken press stays hidden from the deck also when SHIFT goes down, the option goes off or the side
           or view stops being ours while it is held: EP147 never saw it begin */
        *b &= (uint8_t)~s->taken[side];
        if (!ours)
            continue;
        if (rise == s->fwd_bit)
            ev[side] = TS_NEXT;
        else if (rise == s->back_bit)
            ev[side] = TS_PREV;
    }
}
