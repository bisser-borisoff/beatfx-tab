/* SPDX-License-Identifier: GPL-3.0-only
 * Unit tests for anlz.c: PPTH, PQTZ, PSSI and cue readers on synthetic files, stems, hash. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "anlz.h"
#include "anlz_writer.h"

static int total, passed;
#define CHECK(c)                                                               \
    do {                                                                       \
        total++;                                                               \
        if (c) passed++;                                                       \
        else fprintf(stderr, "%s:%d: CHECK(%s) failed\n", __FILE__, __LINE__, #c); \
    } while (0)

/* ---- tests ---- */

static void test_ppth_ascii(void)
{
    static struct file f;
    pmai(&f);
    ppth_ascii(&f, "/Contents/Artist/Album/Track (Extended Mix).mp3");
    other(&f, "PWV7", 40);
    done(&f);
    char out[256];
    int n = anlz_ppth(rd, &f, f.n, out, sizeof out);
    CHECK(n == (int)strlen("/Contents/Artist/Album/Track (Extended Mix).mp3"));
    CHECK(strcmp(out, "/Contents/Artist/Album/Track (Extended Mix).mp3") == 0);
}

static void test_ppth_utf8(void)
{
    static struct file f;
    /* "/Ø/Inéz 😀.mp3" */
    const uint32_t cp[] = { '/', 0xD8, '/', 'I', 'n', 0xE9, 'z', ' ', 0x1F600, '.', 'm', 'p', '3' };
    pmai(&f);
    ppth(&f, cp, (int)(sizeof cp / sizeof cp[0]));
    done(&f);
    char out[64];
    int n = anlz_ppth(rd, &f, f.n, out, sizeof out);
    const char *want = "/\xC3\x98/In\xC3\xA9z \xF0\x9F\x98\x80.mp3";
    CHECK(n == (int)strlen(want));
    CHECK(strcmp(out, want) == 0);

    /* too small a buffer: a cut path would never match its track, so it counts as none */
    char small[12];
    n = anlz_ppth(rd, &f, f.n, small, sizeof small);
    CHECK(n == -1 && small[0] == 0);
}

static void test_ppth_missing_or_bad(void)
{
    static struct file f;
    char out[64];
    pmai(&f);
    other(&f, "PWV7", 10);
    done(&f);
    CHECK(anlz_ppth(rd, &f, f.n, out, sizeof out) == -1);

    /* a path length past the section */
    pmai(&f);
    ppth_ascii(&f, "/a.mp3");
    set32(&f, 28 + 12, 4000);
    done(&f);
    CHECK(anlz_ppth(rd, &f, f.n, out, sizeof out) == -1);

    /* not an ANLZ file */
    memcpy(f.b, "RIFF", 4);
    CHECK(anlz_ppth(rd, &f, f.n, out, sizeof out) == -1);
}


/* ---- PQTZ ---- */

static void test_pqtz_ok(void)
{
    static struct file f;
    uint32_t ms[633], out[700];
    for (int i = 0; i < 633; i++) ms[i] = 51 + (uint32_t)i * 469;
    ms[1] = 520;
    pmai(&f);
    other(&f, "PPTH", 10);
    pqtz(&f, ms, 633);
    done(&f);
    CHECK(anlz_pqtz(rd, &f, f.n, out, 700) == 633);
    CHECK(out[0] == 51 && out[1] == 520 && out[632] == ms[632]);
    CHECK(anlz_pqtz(rd, &f, f.n, out, 633) == 633);
}

static void test_pqtz_bars(void)
{
    static struct file f;
    uint32_t ms[6] = { 51, 520, 989, 1458, 1927, 2396 }, out[8], plain[8];
    uint8_t bar[8];
    memset(bar, 0xEE, sizeof bar);
    pmai(&f);
    pqtz(&f, ms, 6);
    done(&f);
    CHECK(anlz_pqtz_bars(rd, &f, f.n, out, bar, 8) == 6);
    CHECK(bar[0] == 1 && bar[1] == 2 && bar[2] == 3 && bar[3] == 4 && bar[4] == 1 && bar[5] == 2);
    CHECK(anlz_pqtz(rd, &f, f.n, plain, 8) == 6);
    CHECK(memcmp(out, plain, 6 * sizeof out[0]) == 0);
    CHECK(anlz_pqtz_bars(rd, &f, f.n, out, bar, 5) == -1); /* over cap */
    CHECK(anlz_pqtz_bars(rd, &f, f.n, out, NULL, 8) == -1);
    f.b[28 + 24] = 0; f.b[28 + 25] = 3; /* the first entry's beat number: 3 */
    CHECK(anlz_pqtz_bars(rd, &f, f.n, out, bar, 8) == 6 && bar[0] == 3);
}

static void test_pqtz_rejects(void)
{
    static struct file f;
    uint32_t out[16], one[] = { 51 }, eq[] = { 51, 51, 600 }, dec[] = { 51, 520, 400 };
    uint32_t ok[] = { 51, 520, 989 };
    pmai(&f); pqtz(&f, one, 1); done(&f);
    CHECK(anlz_pqtz(rd, &f, f.n, out, 16) == -1);
    pmai(&f); pqtz(&f, eq, 3); done(&f);
    CHECK(anlz_pqtz(rd, &f, f.n, out, 16) == -1);
    pmai(&f); pqtz(&f, dec, 3); done(&f);
    CHECK(anlz_pqtz(rd, &f, f.n, out, 16) == -1);
    pmai(&f); pqtz(&f, ok, 3); done(&f);
    CHECK(anlz_pqtz(rd, &f, f.n, out, 2) == -1); /* over cap */
    CHECK(anlz_pqtz(rd, &f, f.n, out, 3) == 3);
    CHECK(anlz_pqtz(rd, &f, f.n - 1, out, 3) == -1); /* file shorter than it says */
    set32(&f, 28 + 0x14, 1000); /* count past the section */
    CHECK(anlz_pqtz(rd, &f, f.n, out, 16) == -1);
    pmai(&f); other(&f, "PWV7", 10); done(&f);
    CHECK(anlz_pqtz(rd, &f, f.n, out, 16) == -1); /* missing tag */
}

/* ---- PSSI ---- */

static const pssi_entry GIVEMETHAT[17] = {
    { 1, 1, 0, 0, 0 },   { 65, 5, 1, 0, 0 },  { 97, 5, 1, 0, 0 },  { 129, 3, 0, 0, 0 },
    { 161, 2, 0, 0, 0 }, { 193, 5, 1, 0, 0 }, { 225, 5, 1, 0, 0 }, { 257, 2, 0, 0, 0 },
    { 321, 5, 1, 0, 0 }, { 353, 3, 0, 0, 0 }, { 385, 2, 0, 1, 0 }, { 417, 5, 1, 0, 0 },
    { 449, 5, 1, 0, 0 }, { 481, 5, 1, 0, 0 }, { 513, 5, 1, 0, 0 }, { 545, 3, 0, 0, 0 },
    { 609, 6, 0, 0, 0 },
};

static int same_entries(const pssi_entry *a, const pssi_entry *b, int n)
{
    for (int i = 0; i < n; i++)
        if (a[i].beat != b[i].beat || a[i].kind != b[i].kind || a[i].k1 != b[i].k1 ||
            a[i].k2 != b[i].k2 || a[i].k3 != b[i].k3)
            return 0;
    return 1;
}

static void pssi_roundtrip(int masked)
{
    static struct file f;
    pssi_entry out[32];
    int mood = 0, end = 0;
    pmai(&f);
    pssi(&f, 1, 632, GIVEMETHAT, 17, masked);
    done(&f);
    CHECK(anlz_pssi(rd, &f, f.n, &mood, &end, out, 32) == 17);
    CHECK(mood == 1 && end == 632);
    CHECK(same_entries(out, GIVEMETHAT, 17));
}
static void test_pssi_plain(void) { pssi_roundtrip(0); }
static void test_pssi_masked(void)
{
    pssi_roundtrip(1);
    /* the masked tag differs from the plain one on the wire */
    static struct file a, b;
    pmai(&a); pssi(&a, 1, 632, GIVEMETHAT, 17, 0); done(&a);
    pmai(&b); pssi(&b, 1, 632, GIVEMETHAT, 17, 1); done(&b);
    CHECK(((unsigned)b.b[28 + 0x12] << 8 | b.b[28 + 0x13]) == 56563);
    CHECK(memcmp(a.b, b.b, a.n) != 0);
}

/* The raw PSSI tag of Givemethat's ANLZ0000.EXT on the stick (440 bytes, masked). */
static const uint8_t REAL_PSSI[440] = {
    0x50, 0x53, 0x53, 0x49, 0x00, 0x00, 0x00, 0x20, 0x00, 0x00, 0x01, 0xB8,
    0x00, 0x00, 0x00, 0x18, 0x00, 0x11, 0xDC, 0xF3, 0xFF, 0x0B, 0xF6, 0xFF,
    0xBE, 0xFF, 0xF8, 0x9B, 0xFA, 0xFC, 0xF2, 0xFA, 0x04, 0xF8, 0xFA, 0x04,
    0xF2, 0xDD, 0xF2, 0xFF, 0x0B, 0xF6, 0xFF, 0xBE, 0xFF, 0xFA, 0xE3, 0xFA,
    0xFC, 0xF2, 0xFA, 0x04, 0xF9, 0xFB, 0x05, 0xCD, 0xDC, 0xF0, 0xFF, 0x4A,
    0xF6, 0xFA, 0xBE, 0xFE, 0xFA, 0xE3, 0xFA, 0xFC, 0xF2, 0xFA, 0x04, 0xF9,
    0xFA, 0x05, 0xF2, 0xDC, 0xF2, 0xFF, 0x0B, 0xF6, 0xFF, 0xBD, 0xFF, 0x9B,
    0xE3, 0xFF, 0xFC, 0xF3, 0xFA, 0x04, 0xF9, 0xFA, 0x05, 0xF2, 0xDC, 0xF2,
    0xFF, 0x0B, 0xF6, 0xFF, 0xBE, 0xFF, 0xFA, 0xE3, 0xFA, 0xF8, 0xF2, 0x7B,
    0x04, 0xFA, 0xFA, 0x05, 0xF2, 0xDC, 0xF2, 0xFF, 0x0B, 0xF6, 0xFF, 0xBE,
    0xFF, 0xFA, 0xE3, 0xFA, 0xFC, 0xF2, 0xFA, 0x04, 0xF9, 0xFF, 0x05, 0x53,
    0xDC, 0xF0, 0xFF, 0x0B, 0xF6, 0xFF, 0xBE, 0xFF, 0xFA, 0xE3, 0xFA, 0xFC,
    0xF2, 0xFA, 0x04, 0xF9, 0xFA, 0x04, 0xF2, 0x61, 0xF2, 0xF9, 0x0B, 0x37,
    0xFF, 0xBB, 0xFF, 0xFB, 0xE3, 0xFA, 0xFC, 0xF2, 0xFA, 0x04, 0xF9, 0xFA,
    0x05, 0xF2, 0xDC, 0xF2, 0xFF, 0x0A, 0xF6, 0x22, 0xBE, 0xF8, 0xFA, 0x02,
    0xFA, 0xF9, 0xF2, 0xFB, 0x04, 0xF9, 0xFA, 0x05, 0xF2, 0xDC, 0xF2, 0xFF,
    0x0B, 0xF6, 0xFF, 0xBE, 0xFF, 0xFB, 0xE2, 0xFA, 0xFC, 0xFA, 0xFB, 0x05,
    0xF9, 0xF8, 0x05, 0xF2, 0xDC, 0xF2, 0xFF, 0x0B, 0xF6, 0xFF, 0xBE, 0xFF,
    0xFA, 0xE3, 0xFA, 0xFC, 0xF2, 0xFA, 0x04, 0xF9, 0xFA, 0x0C, 0xF3, 0x9D,
    0xF2, 0xFA, 0x0B, 0xF7, 0xFF, 0xBE, 0xFF, 0xFA, 0xE3, 0xFA, 0xFC, 0xF2,
    0xFA, 0x04, 0xF9, 0xFA, 0x05, 0xF2, 0xDC, 0xF2, 0xFF, 0x01, 0xF7, 0x9E,
    0xBE, 0xFC, 0xFA, 0xE3, 0xFA, 0xFC, 0xF2, 0xFA, 0x04, 0xF9, 0xFA, 0x05,
    0xF2, 0xDC, 0xF2, 0xFF, 0x0B, 0xF6, 0xFF, 0xBE, 0xFF, 0xF1, 0xE2, 0x7B,
    0xFC, 0xF0, 0xFA, 0x04, 0xF9, 0xFB, 0x05, 0xF3, 0xDD, 0x73, 0xFE, 0x9A,
    0xF7, 0x66, 0xBE, 0xFF, 0xFA, 0xE3, 0xFA, 0xFC, 0xF2, 0xF6, 0x05, 0x58,
    0xFA, 0x00, 0xF2, 0xDD, 0xF2, 0xFF, 0x0B, 0xF6, 0xFF, 0xBE, 0xFF, 0xFA,
    0xE3, 0xFA, 0xFC, 0xF2, 0xFA, 0x04, 0xF9, 0xFA, 0x05, 0xFF, 0xDD, 0x33,
    0xFF, 0x0E, 0xF6, 0xFE, 0xBE, 0xFF, 0xFA, 0xE3, 0xFA, 0xFC, 0xF2, 0xFA,
    0x04, 0xF9, 0xFA, 0x05, 0xF2, 0xDD, 0xF3, 0x22, 0x0B, 0xF8, 0xFE, 0x5F,
    0xFF, 0xFF, 0xE3, 0xFB, 0xFC, 0xF2, 0xFA, 0x04, 0xF9, 0xFA, 0x05, 0xF2,
    0xDC, 0xF2, 0xFF, 0x0B, 0xF6, 0xFF, 0xBE, 0xFF, 0xFA, 0xEC, 0xF8, 0xFD,
    0xF2, 0xFF, 0x04, 0xF8, 0xFA, 0x05, 0xF2, 0xDC, 0xF2, 0xFF, 0x0B, 0xF6,
    0xFF, 0xBE, 0xFF, 0xFA, 0xE3, 0xFA, 0xFC, 0xF2, 0xFA, 0x14, 0xFB, 0xDB,
    0x05, 0xF1, 0xDC, 0xF2, 0xFF, 0x0B, 0xF6, 0xFF, 0xBE, 0xFF, 0xFA, 0xE3,
    0xFA, 0xFC, 0xF2, 0xFA, 0x04, 0xF9, 0xFA, 0x05, 0xF2, 0xCD, 0xF0, 0x9E,
    0x0B, 0xF0, 0xFF, 0xBE, 0xFF, 0xFA, 0xE3, 0xFA, 0xFC, 0xF2, 0xFA, 0x04,
    0xF9, 0xFA, 0x05, 0xF2, 0xDC, 0xF2, 0xFF, 0x0B,
};

static void test_pssi_real_masked_bytes(void)
{
    static struct file f;
    pssi_entry out[32];
    int mood = 0, end = 0;
    pmai(&f);
    memcpy(f.b + f.n, REAL_PSSI, sizeof REAL_PSSI);
    f.n += sizeof REAL_PSSI;
    done(&f);
    CHECK(((unsigned)REAL_PSSI[0x12] << 8 | REAL_PSSI[0x13]) == 56563);
    CHECK(anlz_pssi(rd, &f, f.n, &mood, &end, out, 32) == 17);
    CHECK(mood == 1 && end == 632);
    CHECK(same_entries(out, GIVEMETHAT, 17));
}

static void test_pssi_rejects(void)
{
    static struct file f;
    pssi_entry out[32], dec[3] = { { 1, 1, 0, 0, 0 }, { 65, 5, 1, 0, 0 }, { 33, 3, 0, 0, 0 } };
    pssi_entry eq[2] = { { 1, 1, 0, 0, 0 }, { 1, 5, 1, 0, 0 } };
    int mood, end;
    for (int masked = 0; masked < 2; masked++) {
        pmai(&f); pssi(&f, 4, 632, GIVEMETHAT, 17, masked); done(&f);
        CHECK(anlz_pssi(rd, &f, f.n, &mood, &end, out, 32) == -1); /* mood 4 */
        pmai(&f); pssi(&f, 0, 632, GIVEMETHAT, 17, masked); done(&f);
        CHECK(anlz_pssi(rd, &f, f.n, &mood, &end, out, 32) == -1); /* mood 0 */
        pmai(&f); pssi(&f, 1, 632, dec, 3, masked); done(&f);
        CHECK(anlz_pssi(rd, &f, f.n, &mood, &end, out, 32) == -1); /* decreasing */
        pmai(&f); pssi(&f, 1, 632, eq, 2, masked); done(&f);
        CHECK(anlz_pssi(rd, &f, f.n, &mood, &end, out, 32) == -1); /* equal */
        pmai(&f); pssi(&f, 1, 632, GIVEMETHAT, 17, masked); done(&f);
        CHECK(anlz_pssi(rd, &f, f.n, &mood, &end, out, 16) == -1); /* over cap */
        CHECK(anlz_pssi(rd, &f, f.n, &mood, &end, out, 17) == 17);
        CHECK(anlz_pssi(rd, &f, f.n - 1, &mood, &end, out, 32) == -1); /* short file */
        pmai(&f); pssi(&f, 1, 632, GIVEMETHAT, 0, masked); done(&f);
        CHECK(anlz_pssi(rd, &f, f.n, &mood, &end, out, 32) == -1); /* count 0 */
    }
    /* count past the tag */
    pmai(&f); pssi(&f, 1, 632, GIVEMETHAT, 17, 0); done(&f);
    f.b[28 + 0x11] = 200;
    CHECK(anlz_pssi(rd, &f, f.n, &mood, &end, out, 255) == -1);
    pmai(&f); other(&f, "PWV7", 10); done(&f);
    CHECK(anlz_pssi(rd, &f, f.n, &mood, &end, out, 32) == -1); /* no tag */
}

/* ---- cues ---- */

static void test_anlz_cues2(void)
{
    static struct file f;
    cue_entry hot[2] = { { 1, 4, 1, 0, 276770, 0xFFFFFFFFu }, { 1, 6, 2, 0, 313, 1313 } };
    cue_entry mem[1] = { { 0, 0, 1, 0, 1000, 0 } };
    cue_entry out[8];
    pmai(&f); pco2(&f, 1, hot, 2); done(&f);
    int n = anlz_cues2(rd, &f, f.n, out, 8);
    CHECK(n == 2);
    CHECK(out[0].list == 1 && out[0].hot == 4 && out[0].type == 1 && out[0].start_ms == 276770);
    CHECK(out[1].list == 1 && out[1].hot == 6 && out[1].type == 2 && out[1].start_ms == 313 && out[1].end_ms == 1313);
    pmai(&f); pco2(&f, 0, mem, 1); done(&f);
    CHECK(anlz_cues2(rd, &f, f.n, out, 8) == 0); /* a memory list gives none */
    /* final review E: only list 1, slots 1..8, types 1 and 2, PCP2 entries; a memory list (even with a slot) is skipped,
     * and the hot cue list after it is still read */
    cue_entry memh[1] = { { 0, 3, 1, 0, 2000, 0 } };
    cue_entry odd[4] = { { 1, 0, 1, 0, 100, 0 }, { 1, 9, 1, 0, 200, 0 }, { 1, 2, 3, 0, 300, 0 }, { 1, 5, 1, 0, 400, 0 } };
    pmai(&f); pco2(&f, 0, memh, 1);
    size_t at = f.n;
    pco2(&f, 1, odd, 4);
    f.b[at + 0x14 + 0x38 * 3 + 3] = 'X'; /* the fourth entry is a PCPX: not a cue */
    done(&f);
    CHECK(anlz_cues2(rd, &f, f.n, out, 8) == 0);
    pmai(&f); pco2(&f, 0, memh, 1); pco2(&f, 1, hot, 2); done(&f);
    CHECK(anlz_cues2(rd, &f, f.n, out, 8) == 2 && out[0].hot == 4 && out[1].hot == 6);
    pmai(&f); pco2(&f, 1, hot, 2); done(&f);
    CHECK(anlz_cues2(rd, &f, f.n, out, 1) == -1); /* over cap */
    pmai(&f); other(&f, "PWV7", 10); done(&f);
    CHECK(anlz_cues2(rd, &f, f.n, out, 8) == -1); /* no PCO2 */
}

static void test_cues_loops(void)
{
    static struct file f;
    cue_entry hot[2] = { { 1, 1, 1, 0, 51, 0 }, { 1, 7, 2, 0, 221589, 225281 } };
    cue_entry mem[2] = { { 0, 0, 1, 0, 1000, 0 }, { 0, 0, 2, 4, 5000, 9000 } };
    cue_entry out[16];
    pmai(&f);
    pcob(&f, 1, hot, 2);
    other(&f, "PCO2", 8);
    pcob(&f, 0, mem, 2);
    done(&f);
    int n = anlz_cues(rd, &f, f.n, out, 16);
    CHECK(n == 4);
    CHECK(out[0].list == 1 && out[0].hot == 1 && out[0].type == 1 && out[0].start_ms == 51);
    CHECK(out[1].list == 1 && out[1].hot == 7 && out[1].type == 2 && out[1].start_ms == 221589 &&
          out[1].end_ms == 225281);
    CHECK(out[2].list == 0 && out[2].hot == 0 && out[2].type == 1 && out[2].start_ms == 1000);
    CHECK(out[3].list == 0 && out[3].type == 2 && out[3].status == 4 && out[3].start_ms == 5000 &&
          out[3].end_ms == 9000);
    CHECK(anlz_cues(rd, &f, f.n, out, 3) == -1); /* over cap */
    CHECK(anlz_cues(rd, &f, f.n, out, 4) == 4);
    CHECK(anlz_cues(rd, &f, f.n - 1, out, 16) == -1); /* short file */

    /* no PCOB at all, or an empty one */
    pmai(&f); other(&f, "PWV7", 10); done(&f);
    CHECK(anlz_cues(rd, &f, f.n, out, 16) == -1);
    pmai(&f); pcob(&f, 1, hot, 0); done(&f);
    CHECK(anlz_cues(rd, &f, f.n, out, 16) == 0);

    /* a hot cue with a slot outside 1..8 and an unknown type are skipped */
    cue_entry odd[3] = { { 1, 9, 1, 0, 1, 0 }, { 1, 2, 3, 0, 2, 0 }, { 1, 3, 2, 0, 3, 4 } };
    pmai(&f); pcob(&f, 1, odd, 3); done(&f);
    CHECK(anlz_cues(rd, &f, f.n, out, 16) == 1 && out[0].hot == 3);

    /* a PCPT that runs past its PCOB */
    pmai(&f); pcob(&f, 1, hot, 2); done(&f);
    set32(&f, 28 + 24 + 0x38 + 8, 0x1000);
    CHECK(anlz_cues(rd, &f, f.n, out, 16) == -1);
}

/* F9: a corrupt file with very many cue lists, or a cue list of very many chunks, is refused (bounded work), not walked */
static void test_cues_caps(void)
{
    static struct file f;
    cue_entry out[16];
    pmai(&f);
    for (int i = 0; i < 100; i++) pcob(&f, 2, NULL, 0); /* lists that are skipped: more than a file can hold */
    done(&f);
    CHECK(anlz_cues(rd, &f, f.n, out, 16) == -1);
    pmai(&f);
    for (int i = 0; i < 2; i++) pcob(&f, 2, NULL, 0); /* a few skipped lists are fine */
    done(&f);
    CHECK(anlz_cues(rd, &f, f.n, out, 16) == 0);
    /* one list of 1100 chunks that are not cues */
    pmai(&f);
    tag(&f, "PCOB");
    u32(&f, 24);
    u32(&f, 24 + 12 * 1100);
    u32(&f, 0);
    u16(&f, 0);
    u16(&f, 0);
    u32(&f, 0xffffffffu);
    for (int i = 0; i < 1100; i++) {
        tag(&f, "PZZZ");
        u32(&f, 12);
        u32(&f, 12);
    }
    done(&f);
    CHECK(anlz_cues(rd, &f, f.n, out, 16) == -1);
}

static void test_stem_and_hash(void)
{
    const char *s;
    size_t n;
    anlz_stem("/Contents/A/B.c.mp3", &s, &n);
    CHECK(n == 3 && memcmp(s, "B.c", 3) == 0);
    anlz_stem("/Contents/dir.x/file", &s, &n);
    CHECK(n == 4 && memcmp(s, "file", 4) == 0);
    anlz_stem("plain", &s, &n);
    CHECK(n == 5 && memcmp(s, "plain", 5) == 0);

    CHECK(anlz_hash("", 0) == 0xcbf29ce484222325ull);
    CHECK(anlz_hash("a", 1) == 0xaf63dc4c8601ec8cull);
}

int main(void)
{
    test_ppth_ascii();
    test_ppth_utf8();
    test_ppth_missing_or_bad();
    test_pqtz_ok();
    test_pqtz_bars();
    test_pqtz_rejects();
    test_pssi_plain();
    test_pssi_masked();
    test_pssi_real_masked_bytes();
    test_pssi_rejects();
    test_anlz_cues2();
    test_cues_loops();
    test_cues_caps();
    test_stem_and_hash();
    printf("test_anlz: %d/%d checks passed\n", passed, total);
    return passed == total ? 0 : 1;
}
