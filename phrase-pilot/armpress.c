/* SPDX-License-Identifier: GPL-3.0-only
 * armpress: see armpress.h. */
#include <string.h>

#include "armpress.h"
#include "tunables.h"

void ap_init(ap_side *s)
{
    memset(s, 0, sizeof *s);
    s->pad = -1;
    s->alt = -1;
}

int ap_feed(ap_side *s, uint8_t pads, int shift, const ap_ctx *c, uint32_t now, ap_ev out[4])
{
    int n = 0;
    const int own = (shift & AP_SHIFT_OWN) != 0, own_prev = s->own;
    shift = shift != 0; /* either SHIFT arms */
    s->own = own;
    s->force = 0; /* a forced pad lasts one frame */
    if (!s->primed) {
        s->primed = 1;
        s->last = pads;
        return 0;
    }
    const uint8_t rising = (uint8_t)(pads & ~s->last);
    s->last = pads;
    s->hide &= pads; /* a hidden bit clears at its pad's release, and only then */

    /* the timed pad */
    if (s->pad >= 0) {
        const uint8_t bit = (uint8_t)(1u << s->pad);
        if (!(pads & bit)) { /* released */
            /* Gemini F1: SHIFT let go first with the pad held ARM_COUNT_FROM_MS or more (the delete count shows): void, as the
             * README promises; a quicker SHIFT-first tap still arms */
            if (!s->passed && n < 4 && c->on && now - s->t0 >= ARM_HOLD_MS) {
                /* deck test 2026-12-05: the deck sends a frame on a change, so a still hold may see no frame at ARM_HOLD_MS.
                 * The hold is over all the same, and it never arms: with the own SHIFT still down, the pads still cue pads
                 * and the side still on the deck of the press, the firmware gets the press in this frame (SHIFT + pad: it
                 * deletes); otherwise it is void (the press would act on another deck or mode, or be a plain press) */
                const int here = c->cue_mode && !(c->alt >= 0 && c->alt != s->alt);
                if (here && own && !s->own_lost) {
                    s->force |= bit;
                    out[n++] = (ap_ev){ AP_DELETE, s->pad, s->alt };
                } else {
                    out[n++] = (ap_ev){ AP_VOID, s->pad, s->alt };
                }
            } else if (!s->passed && n < 4 && c->on) {
                out[n++] = (ap_ev){ !shift && now - s->t0 >= ARM_COUNT_FROM_MS ? AP_VOID : AP_ARM, s->pad, s->alt };
            }
            s->pad = -1; /* a passed pad's release ends with no event */
            s->passed = 0;
        } else if (!s->passed) {
            if (own_prev && !own) s->own_lost = 1;
            if (!c->on) {
                s->pad = -1; /* the setting went off: the press ends (its bit stays hidden until the release) */
            } else if (!c->cue_mode || (c->alt >= 0 && c->alt != s->alt)) {
                /* Gemini F2: the pads left HOT CUE / GATE CUE, or the side shows another deck: handed on at 3 s the press would
                 * act there (a loop, a beat jump, another deck's delete). Void now; the bit stays hidden until the release */
                if (n < 4) out[n++] = (ap_ev){ AP_VOID, s->pad, s->alt };
                s->pad = -1;
            } else if (now - s->t0 >= ARM_HOLD_MS) {
                s->passed = 1;
                if (own && !s->own_lost) { /* the firmware now sees SHIFT + pad and deletes (P3b) */
                    s->hide &= (uint8_t)~bit;
                    if (n < 4) out[n++] = (ap_ev){ AP_DELETE, s->pad, s->alt };
                } else if (n < 4) {
                    out[n++] = (ap_ev){ AP_VOID, s->pad, s->alt }; /* stays hidden until the release */
                }
            }
        }
    }

    /* the rising edges */
    for (int k = 0; k < 8; k++) {
        const uint8_t bit = (uint8_t)(1u << k);
        if (!(rising & bit)) continue;
        if (s->pad >= 0 && !s->passed && shift) { /* already timing another pad */
            s->hide |= bit;
        } else if (shift && c->on && c->cue_mode && c->alt >= 0 && ((c->lit & bit) || k == c->armed_pad)) {
            s->pad = k;
            s->alt = c->alt;
            s->t0 = now;
            s->passed = 0;
            s->own_lost = 0;
            s->hide |= bit;
        } else if (!shift && c->on && c->cue_mode && k == c->armed_pad) {
            s->hide |= bit;
            if (n < 4) out[n++] = (ap_ev){ AP_PLAIN, k, c->alt };
        } /* otherwise stock (SHIFT + an empty pad records a cue, P2) */
    }
    return n;
}

uint64_t ap_hold_pub(const ap_side *s)
{
    if (s->pad < 0 || s->passed || !s->own) return 0;
    return ((uint64_t)s->t0 << 8) | ((uint64_t)(s->alt & 0xf) << 4) | (uint64_t)(s->pad + 1);
}

int ap_hold_count(uint32_t held_ms)
{
    if (held_ms < ARM_COUNT_FROM_MS || held_ms >= ARM_HOLD_MS) return 0;
    return held_ms < 2000 ? 2 : 1;
}

int ap_blink_dark(uint32_t now_ms, uint32_t t0_ms) { return ((now_ms - t0_ms) / ARM_BLINK_MS) % 2 == 0; }

int ap_ev_pack(const ap_ev *e)
{
    return AP_EV_TAG | (e->kind & 0xff) << 8 | (e->alt < 0 ? 0xf : (e->alt & 0xf)) << 4 | (e->pad & 0xf);
}

int ap_ev_unpack(int v, ap_ev *e)
{
    if (!(v & AP_EV_TAG)) return 0;
    e->kind = (v >> 8) & 0xff;
    e->alt = (v >> 4) & 0xf;
    if (e->alt == 0xf) e->alt = -1;
    e->pad = v & 0xf;
    return 1;
}
