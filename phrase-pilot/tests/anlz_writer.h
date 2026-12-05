/* SPDX-License-Identifier: GPL-3.0-only
 * A little .2EX writer for the tests: PMAI, PPTH, PVDI (plain or masked) and filler sections. */
#ifndef VOCAL_TEST_ANLZ_WRITER_H
#define VOCAL_TEST_ANLZ_WRITER_H

#include <stdint.h>
#include <string.h>

#include "anlz.h"

/* ---- a little .2EX writer ---- */
struct file {
    uint8_t b[1 << 16];
    size_t n;
};
static inline void u8(struct file *f, unsigned v) { f->b[f->n++] = (uint8_t)v; }
static inline void u16(struct file *f, unsigned v) { u8(f, v >> 8); u8(f, v); }
static inline void u32(struct file *f, uint32_t v) { u16(f, v >> 16); u16(f, v & 0xffff); }
static inline void tag(struct file *f, const char *t) { memcpy(f->b + f->n, t, 4); f->n += 4; }
static inline void set32(struct file *f, size_t at, uint32_t v)
{
    f->b[at] = (uint8_t)(v >> 24); f->b[at + 1] = (uint8_t)(v >> 16);
    f->b[at + 2] = (uint8_t)(v >> 8); f->b[at + 3] = (uint8_t)v;
}

static inline void pmai(struct file *f)
{
    f->n = 0;
    tag(f, "PMAI");
    u32(f, 28);
    u32(f, 0); /* len_file, set by done() */
    for (int i = 0; i < 16; i++) u8(f, 0);
}
static inline void done(struct file *f) { set32(f, 8, (uint32_t)f->n); }

/* PPTH from UTF-32 code points (so the tests can hold surrogate pairs). */
static inline void ppth(struct file *f, const uint32_t *cp, int ncp)
{
    size_t at = f->n;
    tag(f, "PPTH");
    u32(f, 16);
    u32(f, 0);
    u32(f, 0);
    size_t s = f->n;
    for (int i = 0; i < ncp; i++) {
        uint32_t c = cp[i];
        if (c >= 0x10000) {
            c -= 0x10000;
            u16(f, 0xD800 | (c >> 10));
            u16(f, 0xDC00 | (c & 0x3ff));
        } else {
            u16(f, c);
        }
    }
    u16(f, 0);
    set32(f, at + 12, (uint32_t)(f->n - s));
    set32(f, at + 8, (uint32_t)(f->n - at));
}
static inline void ppth_ascii(struct file *f, const char *s)
{
    uint32_t cp[256];
    int n = 0;
    while (s[n]) { cp[n] = (unsigned char)s[n]; n++; }
    ppth(f, cp, n);
}

static inline void other(struct file *f, const char *t, int body)
{
    tag(f, t);
    u32(f, 24);
    u32(f, (uint32_t)(24 + body));
    for (int i = 0; i < 12; i++) u8(f, 0xAA);
    for (int i = 0; i < body; i++) u8(f, (uint8_t)(i * 7));
}

/* PQTZ (.DAT): header 24, u32 count at 0x14, 8-byte entries: beat in bar, tempo*100, time ms. */
static inline void pqtz(struct file *f, const uint32_t *ms, int n)
{
    tag(f, "PQTZ");
    u32(f, 24);
    u32(f, (uint32_t)(24 + 8 * n));
    u32(f, 0);
    u32(f, 0x80000);
    u32(f, (uint32_t)n);
    for (int i = 0; i < n; i++) {
        u16(f, (unsigned)(i % 4) + 1);
        u16(f, 12800);
        u32(f, ms[i]);
    }
}

static const uint8_t PSSI_KEY[19] = { 0xCB, 0xE1, 0xEE, 0xFA, 0xE5, 0xEE, 0xAD, 0xEE, 0xE9, 0xD2,
                                      0xE9, 0xEB, 0xE1, 0xE9, 0xF3, 0xE8, 0xE9, 0xF4, 0xE1 };

/* PSSI (.EXT): header 0x20, entries of 24 bytes; masked = XOR from 0x12 to the end of the tag. */
static inline void pssi(struct file *f, int mood, int end, const pssi_entry *e, int n, int masked)
{
    size_t at = f->n;
    tag(f, "PSSI");
    u32(f, 0x20);
    u32(f, (uint32_t)(0x20 + 24 * n));
    u32(f, 24);
    u16(f, (unsigned)n);
    u16(f, (unsigned)mood);
    u16(f, 1);
    u16(f, 0);
    u16(f, 0);
    u16(f, (unsigned)end);
    u16(f, 0);
    u8(f, 2); /* bank */
    u8(f, 0);
    for (int i = 0; i < n; i++) {
        size_t s = f->n;
        u16(f, (unsigned)i + 1);
        u16(f, e[i].beat);
        u16(f, e[i].kind);
        for (int k = 6; k < 24; k++) u8(f, 0);
        f->b[s + 7] = e[i].k1;
        f->b[s + 9] = e[i].k2;
        f->b[s + 11] = 1;
        f->b[s + 19] = e[i].k3;
    }
    if (masked)
        for (size_t i = 0x12; i < f->n - at; i++)
            f->b[at + i] ^= (uint8_t)(PSSI_KEY[(i - 0x12) % 19] + n);
}

/* PCOB: header 24 (list type u32 at 0xc, count u16 at 0x12), then PCPT sections of 0x38 bytes. */
static inline void pcob(struct file *f, int list, const cue_entry *c, int n)
{
    tag(f, "PCOB");
    u32(f, 24);
    u32(f, (uint32_t)(24 + 0x38 * n));
    u32(f, (uint32_t)list);
    u16(f, 0);
    u16(f, (unsigned)n);
    u32(f, 0xffffffffu);
    for (int i = 0; i < n; i++) {
        size_t s = f->n;
        tag(f, "PCPT");
        u32(f, 0x1c);
        u32(f, 0x38);
        u32(f, c[i].hot);
        u32(f, c[i].status);
        u32(f, 0x10000);
        u32(f, 0xffffffffu);
        u8(f, c[i].type);
        u8(f, 0);
        u16(f, 1000);
        u32(f, c[i].start_ms);
        u32(f, c[i].end_ms);
        while (f->n < s + 0x38) u8(f, 0);
    }
}

/* PCO2: header 0x14 (list type u32 at 0xc, count u16 at 0x10), then PCP2 sections of 0x38 bytes: hot u32 at 0xc,
 * type u8 at 0x10, time ms u32 at 0x14, loop end ms u32 at 0x18 (cue-probe/tools/anlzcues.py). */
static inline void pco2(struct file *f, int list, const cue_entry *c, int n)
{
    tag(f, "PCO2");
    u32(f, 0x14);
    u32(f, (uint32_t)(0x14 + 0x38 * n));
    u32(f, (uint32_t)list);
    u16(f, (unsigned)n);
    u16(f, 0);
    for (int i = 0; i < n; i++) {
        size_t s = f->n;
        tag(f, "PCP2");
        u32(f, 0x10);
        u32(f, 0x38);
        u32(f, c[i].hot);
        u8(f, c[i].type);
        u8(f, 0);
        u16(f, 0);
        u32(f, c[i].start_ms);
        u32(f, c[i].end_ms);
        while (f->n < s + 0x38) u8(f, 0);
    }
}

static inline int rd(void *ctx, uint64_t off, void *buf, size_t n)
{
    struct file *f = ctx;
    if (off > f->n || n > f->n - off) return -1;
    memcpy(buf, f->b + off, n);
    return 0;
}

#endif
