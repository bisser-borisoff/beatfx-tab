/* SPDX-License-Identifier: GPL-3.0-only
 * status_page: see status_page.h. */
#include "status_page.h"

#include <math.h>
#include <stdio.h>
#include <string.h>

#include "deckjump.h"

#define STATUS_PX 16
#define LJ_QUIET_MS 6000 /* a check ends within 5.5 s (dj_work): one still "checking" after that has lost its verdict */

static const char *state_text(int state)
{
    switch (state) {
    case ST_NONE: return "no track";
    case ST_WAIT: return "looking...";
    case ST_OK: return "found";
    case ST_NOFILE: return "no analysis file found";
    case ST_SAME_NAME: return "two files have this name";
    case ST_BADGRID: return "no usable beat grid";
    case ST_NOPHRASE: return "no phrase analysis";
    }
    return "?";
}

/* what the label's layout is, or why it is off */
static const char *layout_text(int mode)
{
    switch (mode) {
    case SL_TWO: return "two decks";
    case SL_FOUR: return "four decks";
    case SL_OFF_TAP: return "off: tap a view button";
    case SL_OFF_THEME: return "off: theme";
    case SL_OFF_ROW: return "off: row";
    }
    return "?";
}

/* One line of the page, cut short (at a whole character) to fit maxw; nothing below the area. */
static void put_line(const az_core_v1 *C, az_draw *d, az_rect a, int x, int *y, const char *s, int px, uint32_t col)
{
    char buf[200];
    int lh = px * 3 / 2 + 4, maxw = a.x + a.w - x - 8;
    if (*y + px * 3 / 2 > a.y + a.h) return;
    snprintf(buf, sizeof buf, "%s", s);
    size_t len = strlen(buf);
    while (len > 0 && C->text_width(buf, px) > maxw) {
        do len--;
        while (len > 0 && ((unsigned char)buf[len] & 0xC0) == 0x80);
        buf[len] = 0;
    }
    if (len) C->draw_text(d, x, *y, buf, px, col);
    *y += lh;
}

/* what the deck looks like to the phrase math, live */
static void deck_live_line(int side, const status_deck *k, char *out, size_t n)
{
    const deck_view *v = &k->view;
    if (!v->valid) {
        if (k->have) snprintf(out, n, "Deck %d: no count here (past the last phrase, or no position)", side + 1);
        else snprintf(out, n, "Deck %d: no track data", side + 1);
        return;
    }
    char bpm[24], loop[40], next[40];
    if (k->bpm > 0.0 && isfinite(k->bpm)) snprintf(bpm, sizeof bpm, "%.1f BPM", k->bpm);
    else snprintf(bpm, sizeof bpm, "tempo unknown");
    snprintf(next, sizeof next, "%s in %.1f", k->is_end ? "track end" : "next phrase", v->f);
    if (!v->looping) snprintf(loop, sizeof loop, "no loop");
    else if (v->loop_mod) snprintf(loop, sizeof loop, "loop %g beats", v->loop_len);
    else if (k->slip) snprintf(loop, sizeof loop, "slip loop");
    else snprintf(loop, sizeof loop, "short loop");
    snprintf(out, n, "Deck %d: %s, %s, %s, %s", side + 1, k->playing ? "plays" : "stopped", bpm, next, loop);
}

/* "Deck 1  Jump: ready" (or "not found (row off/on)", "off (failed)"), then the last jump and what its check said. */
static void jump_line(int side, const status_deck *k, char *out, size_t n)
{
    const char *state = k->jump_state == DJ_OFF_NONE         ? "ready"
                        : k->jump_state == DJ_OFF_NOT_CAPTURED ? "not found (row off/on)"
                                                               : "off (failed)";
    size_t len = (size_t)snprintf(out, n, "Deck %d  Jump: %s", side + 1, state);
    if (!k->lj_valid || len >= n) return;
    const char *res = k->lj_result == LJ_FAILED      ? "FAILED"
                      : k->lj_result == LJ_MISSED    ? "did not happen"
                      : k->lj_result == LJ_OK        ? "ok"
                      : k->lj_result == LJ_UNCHECKED ? "not checked"
                      : k->lj_age_ms < LJ_QUIET_MS   ? "checking"
                                                     : "not checked";
    snprintf(out + len, n - len, ", last: %s %+.1f beats, %ld s ago, %s",
             k->lj_cue ? "cue" : k->lj_next ? "next phrase" : "phrase start",
             k->lj_delta, k->lj_age_ms / 1000, res);
}

/* "Deck 1  Cue: A waits for deck 2, phrase change in 12 beats", with the last result appended ("; last: Cue A, 5 s ago") or alone.
 * 0 = nothing to show. */
static int cue_line(int side, const status_deck *k, char *out, size_t n)
{
    size_t len = (size_t)snprintf(out, n, "Deck %d  Cue:", side + 1);
    int any = 0;
    if (k->cue_pad >= 0 && len < n) {
        const char *ev = k->cue_loop ? "loop end" : "phrase change";
        if (k->cue_ref == side)
            len += (size_t)snprintf(out + len, n - len, " %c waits for its own %s in %d beats", 'A' + k->cue_pad, ev, k->cue_count);
        else
            len += (size_t)snprintf(out + len, n - len, " %c waits for deck %d, %s in %d beats", 'A' + k->cue_pad,
                                    k->cue_ref + 1, ev, k->cue_count);
        any = 1;
    }
    if (k->cue_last[0] && len < n) {
        len += (size_t)snprintf(out + len, n - len, "%s last: %s, %ld s ago", any ? ";" : "", k->cue_last, k->cue_last_age_ms / 1000);
        any = 1;
    }
    return any;
}

void status_paint(const az_core_v1 *C, az_draw *d, az_rect a, const status_index *ix, const status_deck dk[PJ_DECKS])
{
    uint32_t fg = C->color(AZ_COL_TEXT), dim = C->color(AZ_COL_TEXT_DIM);
    int x = a.x + 24, y = a.y;
    const int px = STATUS_PX, small = STATUS_PX - 2;
    char line[200];

    /* `a` is the rect the settings page leaves for Status (no header; on the deck it is short: 169 px, 93 px in the
     * split view), so the most useful lines come first and a line that does not fit is not drawn. Deck 3 and 4 show
     * a jump line, a live line and a found line only once a track is asked for on them (state is not ST_NONE). */
    for (int s = 0; s < PJ_DECKS; s++) { /* the armed cues first: on air they matter most */
        if (cue_line(s, &dk[s], line, sizeof line)) put_line(C, d, a, x, &y, line, px, fg);
    }
    for (int s = 0; s < PJ_DECKS; s++) {
        if (s >= 2 && dk[s].state == ST_NONE) continue;
        jump_line(s, &dk[s], line, sizeof line);
        put_line(C, d, a, x, &y, line, px, fg);
    }
    for (int s = 0; s < PJ_DECKS; s++) {
        if (s >= 2 && dk[s].state == ST_NONE) continue;
        deck_live_line(s, &dk[s], line, sizeof line);
        put_line(C, d, a, x, &y, line, px, fg);
    }
    snprintf(line, sizeof line, "Label: %s", layout_text(ix->label_mode));
    put_line(C, d, a, x, &y, line, px, fg);
    if (ix->start_off)
        snprintf(line, sizeof line, "Start: off (a start moved another deck)");
    else if (ix->start_last_ms < 0.0)
        snprintf(line, sizeof line, "Start: latency not measured yet (%.1f ms assumed)", ix->start_med_ms);
    else
        snprintf(line, sizeof line, "Start: latency %.1f ms (last), median %.1f ms", ix->start_last_ms, ix->start_med_ms);
    put_line(C, d, a, x, &y, line, px, fg);
    if (ix->cue_on) {
        if (ix->cue_last_ms < 0.0)
            snprintf(line, sizeof line, "Cue start: latency not measured yet (%.1f ms assumed)", ix->cue_med_ms);
        else
            snprintf(line, sizeof line, "Cue start: latency %.1f ms (last), median %.1f ms", ix->cue_last_ms, ix->cue_med_ms);
        put_line(C, d, a, x, &y, line, px, fg);
    }
    if (ix->scanning)
        snprintf(line, sizeof line, "Index: reading the sticks... %d files", ix->files);
    else
        snprintf(line, sizeof line, "Index: %d tracks on %d stick%s, read in %d.%d s", ix->entries, ix->roots,
                 ix->roots == 1 ? "" : "s", ix->index_ms / 1000, ix->index_ms % 1000 / 100);
    put_line(C, d, a, x, &y, line, px, fg);
    for (int s = 0; s < 2; s++) {
        if (ix->lib_n[s] == -2)
            snprintf(line, sizeof line, "Library USB %d: not read yet", s + 1);
        else if (ix->lib_n[s] < 0)
            snprintf(line, sizeof line, "Library USB %d: none from the core (tracks are found by file name)", s + 1);
        else
            snprintf(line, sizeof line, "Library USB %d: %d tracks, read in %d ms", s + 1, ix->lib_n[s], ix->lib_ms[s]);
        put_line(C, d, a, x, &y, line, px, fg);
    }
    for (int s = 0; s < PJ_DECKS; s++) {
        const status_deck *k = &dk[s];
        if (s >= 2 && k->state == ST_NONE) continue;
        if (k->state == ST_OK)
            snprintf(line, sizeof line, "Deck %d: found, %d beats, %d phrases, in %d ms by %s", s + 1, k->nbeats,
                     k->nphr, k->ms, k->via == VIA_LIBRARY ? "library" : "file name");
        else if (k->state == ST_NONE || k->state == ST_WAIT)
            snprintf(line, sizeof line, "Deck %d: %s", s + 1, state_text(k->state));
        else
            snprintf(line, sizeof line, "Deck %d: %s (%d ms)", s + 1, state_text(k->state), k->ms);
        put_line(C, d, a, x, &y, line, px, fg);
        snprintf(line, sizeof line, "id %u, file name: %.120s", k->cid, k->file[0] ? k->file : "(not known)");
        put_line(C, d, a, x + 24, &y, line, small, dim);
    }
    put_line(C, d, a, x, &y, "Each deck counts the beats to its next phrase, also while stopped.", px, dim);
    put_line(C, d, a, x, &y, "Tap a setting to change it; the knob picks one and a press changes it.", px, dim);
    put_line(C, d, a, x, &y, "With no setting picked, a press reads the sticks again.", px, dim);
}
