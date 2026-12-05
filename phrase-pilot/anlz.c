/* SPDX-License-Identifier: GPL-3.0-only
 *
 * anlz: PPTH, PQTZ, PSSI and PCOB from rekordbox analysis files (see anlz.h).
 *
 * The file: a 'PMAI' header (tag, u32 header length, u32 file length), then sections, each
 * a tag, a u32 header length and a u32 length of the whole section, all big-endian. The walk
 * reads 12 bytes per section and skips the rest, so finding a tag costs a few small reads.
 */
#include "anlz.h"

#include <string.h>

#define MAX_SECTIONS 64       /* a .2EX holds about ten */
#define MAX_CUE_CHUNKS 1024   /* 1.0.2 (review F9): chunks in one cue list (a real one: a PCPT per cue, at most CUE_SCAN) */
#define PPTH_MAX_BYTES 2048   /* UTF-16 bytes of a path; rekordbox's are well under 600 */

static const uint8_t PSSI_KEY[19] = { 0xCB, 0xE1, 0xEE, 0xFA, 0xE5, 0xEE, 0xAD, 0xEE, 0xE9, 0xD2,
                                      0xE9, 0xEB, 0xE1, 0xE9, 0xF3, 0xE8, 0xE9, 0xF4, 0xE1 };

static uint32_t be32(const uint8_t *p)
{
    return (uint32_t)p[0] << 24 | (uint32_t)p[1] << 16 | (uint32_t)p[2] << 8 | p[3];
}
static unsigned be16(const uint8_t *p) { return (unsigned)p[0] << 8 | p[1]; }

/* Finds the first section `want` at or after offset from (0 = the first section). Returns 0
 * and its offset, header length and length; 1 when there is none; -1 when the file is
 * malformed. */
static int find_from(anlz_read_fn rd, void *ctx, uint64_t file_size, uint64_t from,
                     const char *want, uint64_t *off_o, uint32_t *lh_o, uint32_t *lt_o)
{
    uint8_t h[12];
    if (file_size < 12 || rd(ctx, 0, h, 12) != 0 || memcmp(h, "PMAI", 4) != 0) return -1;
    uint64_t limit = be32(h + 8);
    if (limit > file_size) limit = file_size;
    uint64_t off = be32(h + 4);
    if (off < from) off = from;
    for (int i = 0; i < MAX_SECTIONS && off + 12 <= limit; i++) {
        if (rd(ctx, off, h, 12) != 0) return -1;
        uint32_t lh = be32(h + 4), lt = be32(h + 8);
        if (lh < 12 || lt < lh || lt > limit - off) return -1; /* malformed: stop here */
        if (memcmp(h, want, 4) == 0) {
            *off_o = off;
            *lh_o = lh;
            *lt_o = lt;
            return 0;
        }
        off += lt;
    }
    return 1;
}

static int find_section(anlz_read_fn rd, void *ctx, uint64_t file_size, const char *want,
                        uint64_t *off_o, uint32_t *lh_o, uint32_t *lt_o)
{
    return find_from(rd, ctx, file_size, 0, want, off_o, lh_o, lt_o);
}

/* Appends code point c as UTF-8 if it fits with room for the NUL. 0 = appended. */
static int put_utf8(char *out, size_t cap, size_t *k, uint32_t c)
{
    uint8_t b[4];
    size_t n;
    if (c < 0x80) {
        b[0] = (uint8_t)c;
        n = 1;
    } else if (c < 0x800) {
        b[0] = (uint8_t)(0xC0 | c >> 6);
        b[1] = (uint8_t)(0x80 | (c & 0x3F));
        n = 2;
    } else if (c < 0x10000) {
        b[0] = (uint8_t)(0xE0 | c >> 12);
        b[1] = (uint8_t)(0x80 | (c >> 6 & 0x3F));
        b[2] = (uint8_t)(0x80 | (c & 0x3F));
        n = 3;
    } else {
        b[0] = (uint8_t)(0xF0 | c >> 18);
        b[1] = (uint8_t)(0x80 | (c >> 12 & 0x3F));
        b[2] = (uint8_t)(0x80 | (c >> 6 & 0x3F));
        b[3] = (uint8_t)(0x80 | (c & 0x3F));
        n = 4;
    }
    if (*k + n + 1 > cap) return -1;
    memcpy(out + *k, b, n);
    *k += n;
    return 0;
}

int anlz_ppth(anlz_read_fn rd, void *ctx, uint64_t file_size, char *out, size_t cap)
{
    uint64_t off;
    uint32_t lh, lt;
    uint8_t buf[PPTH_MAX_BYTES], n4[4];
    if (!out || cap == 0) return -1;
    out[0] = 0;
    if (find_section(rd, ctx, file_size, "PPTH", &off, &lh, &lt) != 0 || lh < 16) return -1;
    if (rd(ctx, off + 12, n4, 4) != 0) return -1;
    uint32_t len = be32(n4);
    if (len > lt - lh || len > sizeof buf || (len & 1)) return -1;
    if (rd(ctx, off + lh, buf, len) != 0) return -1;

    size_t k = 0;
    for (uint32_t i = 0; i + 1 < len; i += 2) {
        uint32_t c = be16(buf + i);
        if (c == 0) break;
        if (c >= 0xD800 && c <= 0xDBFF && i + 3 < len) {
            uint32_t lo = be16(buf + i + 2);
            if (lo >= 0xDC00 && lo <= 0xDFFF) {
                c = 0x10000 + ((c - 0xD800) << 10) + (lo - 0xDC00);
                i += 2;
            } else {
                c = 0xFFFD;
            }
        } else if (c >= 0xD800 && c <= 0xDFFF) {
            c = 0xFFFD;
        }
        if (put_utf8(out, cap, &k, c) != 0) { /* a cut path would never match its track */
            out[0] = 0;
            return -1;
        }
    }
    out[k] = 0;
    return (int)k;
}

/* PQTZ reader: bar may be NULL (times only). */
static int pqtz_read(anlz_read_fn rd, void *ctx, uint64_t size, uint32_t *ms, uint8_t *bar, int cap)
{
    uint64_t off;
    uint32_t lh, lt;
    uint8_t h[0x18], e[8 * 64];
    if (!ms || cap < 2) return -1;
    if (find_section(rd, ctx, size, "PQTZ", &off, &lh, &lt) != 0 || lh < 0x18) return -1;
    if (rd(ctx, off, h, 0x18) != 0) return -1;
    uint32_t count = be32(h + 0x14);
    if (count < 2 || count > (uint32_t)cap || count > (lt - lh) / 8) return -1;
    for (uint32_t i = 0; i < count;) {
        uint32_t k = count - i < 64 ? count - i : 64;
        if (rd(ctx, off + lh + (uint64_t)i * 8, e, (size_t)k * 8) != 0) return -1;
        for (uint32_t j = 0; j < k; j++, i++) {
            ms[i] = be32(e + j * 8 + 4);
            if (bar) bar[i] = (uint8_t)be16(e + j * 8);
            if (i > 0 && ms[i] <= ms[i - 1]) return -1;
        }
    }
    return (int)count;
}

int anlz_pqtz(anlz_read_fn rd, void *ctx, uint64_t size, uint32_t *ms, int cap)
{
    return pqtz_read(rd, ctx, size, ms, NULL, cap);
}

int anlz_pqtz_bars(anlz_read_fn rd, void *ctx, uint64_t size, uint32_t *ms, uint8_t *bar, int cap)
{
    if (!bar) return -1;
    return pqtz_read(rd, ctx, size, ms, bar, cap);
}

int anlz_pssi(anlz_read_fn rd, void *ctx, uint64_t size, int *mood, int *end_beat,
              pssi_entry *out, int cap)
{
    uint64_t off;
    uint32_t lh, lt;
    uint8_t h[0x20], e[24];
    if (!mood || !end_beat || !out || cap < 1) return -1;
    if (find_section(rd, ctx, size, "PSSI", &off, &lh, &lt) != 0 || lh < 0x20) return -1;
    if (rd(ctx, off, h, 0x20) != 0) return -1;
    uint32_t count = be16(h + 0x10);
    if (count == 0 || count > (uint32_t)cap || count > (lt - lh) / 24) return -1;
    int masked = be16(h + 0x12) > 20;
    if (masked) /* the header bytes from 0x12 on; the count at 0x10 is plain */
        for (uint32_t i = 0x12; i < 0x20; i++)
            h[i] ^= (uint8_t)(PSSI_KEY[(i - 0x12) % 19] + count);
    int md = (int)be16(h + 0x12);
    if (md < 1 || md > 3) return -1;
    for (uint32_t i = 0; i < count; i++) {
        uint32_t at = lh + i * 24; /* offset in the tag */
        if (rd(ctx, off + at, e, 24) != 0) return -1;
        if (masked)
            for (uint32_t j = 0; j < 24; j++)
                e[j] ^= (uint8_t)(PSSI_KEY[(at + j - 0x12) % 19] + count);
        out[i].beat = (uint16_t)be16(e + 2);
        out[i].kind = (uint8_t)be16(e + 4);
        out[i].k1 = e[7];
        out[i].k2 = e[9];
        out[i].k3 = e[19];
        if (i > 0 && out[i].beat <= out[i - 1].beat) return -1;
    }
    *mood = md;
    *end_beat = (int)be16(h + 0x1a);
    return (int)count;
}

int anlz_cues(anlz_read_fn rd, void *ctx, uint64_t size, cue_entry *out, int cap)
{
    uint64_t off, from = 0;
    uint32_t lh, lt;
    uint8_t h[0x10], c[0x28];
    int n = 0, found = 0, lists = 0;
    if (!out || cap < 0) return -1;
    int r;
    while ((r = find_from(rd, ctx, size, from, "PCOB", &off, &lh, &lt)) == 0) {
        from = off + lt;
        found = 1;
        if (++lists > MAX_SECTIONS) return -1; /* 1.0.2 (review F9): bounded work on a corrupt file */
        if (lh < 0x10 || rd(ctx, off, h, 0x10) != 0) return -1;
        uint32_t list = be32(h + 0x0c);
        if (list > 1) continue;
        uint64_t p = off + lh, end = off + lt;
        for (int chunks = 0; p + 12 <= end; chunks++) {
            if (chunks >= MAX_CUE_CHUNKS) return -1;
            if (rd(ctx, p, h, 12) != 0) return -1;
            uint32_t ph = be32(h + 4), pt = be32(h + 8);
            if (ph < 12 || pt < ph || pt > end - p) return -1;
            if (memcmp(h, "PCPT", 4) == 0 && pt >= sizeof c) {
                if (rd(ctx, p, c, sizeof c) != 0) return -1;
                uint32_t slot = be32(c + 0x0c);
                uint8_t type = c[0x1c];
                int ok = (type == 1 || type == 2) && (list == 0 || (slot >= 1 && slot <= 8));
                if (ok) {
                    if (n >= cap) return -1;
                    out[n].list = (uint8_t)list;
                    out[n].hot = list ? (uint8_t)slot : 0;
                    out[n].type = type;
                    out[n].status = be32(c + 0x10);
                    out[n].start_ms = be32(c + 0x20);
                    out[n].end_ms = be32(c + 0x24);
                    n++;
                }
            }
            p += pt;
        }
    }
    return r < 0 || !found ? -1 : n;
}

/* The PCO2 hot cue lists of the .EXT (armed-cue/probe/report.md P4: live cues land there too). */
int anlz_cues2(anlz_read_fn rd, void *ctx, uint64_t size, cue_entry *out, int cap)
{
    uint64_t off, from = 0;
    uint32_t lh, lt;
    uint8_t h[0x10], c[0x28];
    int n = 0, found = 0, lists = 0;
    if (!out || cap < 0) return -1;
    int r;
    while ((r = find_from(rd, ctx, size, from, "PCO2", &off, &lh, &lt)) == 0) {
        from = off + lt;
        found = 1;
        if (++lists > MAX_SECTIONS) return -1; /* 1.0.2 (review F9): bounded work on a corrupt file */
        if (lh < 0x10 || rd(ctx, off, h, 0x10) != 0) return -1;
        uint32_t list = be32(h + 0x0c); /* PCO2: type u32 at +0x0c, count u16 at +0x10 */
        if (list != 1) continue; /* hot cues only: memory cues are not asked for */
        uint64_t p = off + lh, end = off + lt;
        for (int chunks = 0; p + 12 <= end; chunks++) {
            if (chunks >= MAX_CUE_CHUNKS) return -1;
            if (rd(ctx, p, h, 12) != 0) return -1;
            uint32_t ph = be32(h + 4), pt = be32(h + 8);
            if (ph < 12 || pt < ph || pt > end - p) return -1;
            if (memcmp(h, "PCP2", 4) == 0 && pt >= sizeof c) {
                if (rd(ctx, p, c, sizeof c) != 0) return -1;
                uint32_t slot = be32(c + 0x0c);
                uint8_t type = c[0x10];
                int ok = (type == 1 || type == 2) && slot >= 1 && slot <= 8;
                if (ok) {
                    if (n >= cap) return -1;
                    out[n].list = (uint8_t)list;
                    out[n].hot = (uint8_t)slot;
                    out[n].type = type;
                    out[n].status = 0;
                    out[n].start_ms = be32(c + 0x14);
                    out[n].end_ms = be32(c + 0x18);
                    n++;
                }
            }
            p += pt;
        }
    }
    return r < 0 || !found ? -1 : n;
}

void anlz_stem(const char *path, const char **stem, size_t *len)
{
    const char *s = strrchr(path, '/');
    s = s ? s + 1 : path;
    const char *dot = strrchr(s, '.');
    *stem = s;
    *len = dot ? (size_t)(dot - s) : strlen(s);
}

uint64_t anlz_hash(const void *p, size_t n)
{
    const uint8_t *b = p;
    uint64_t h = 0xcbf29ce484222325ull;
    for (size_t i = 0; i < n; i++) {
        h ^= b[i];
        h *= 0x100000001b3ull;
    }
    return h;
}
