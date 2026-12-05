/* SPDX-License-Identifier: GPL-3.0-only
 * Unit tests for track.c: fake USBANLZ files under a temporary folder. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <signal.h>
#include <unistd.h>

#include "anlz.h"
#include "anlz_index.h"
#include "anlz_writer.h"
#include "track.h"

static int fails;
#define CHECK(c)                                                                  \
    do {                                                                          \
        if (!(c)) {                                                               \
            fprintf(stderr, "%s:%d: CHECK(%s) failed\n", __FILE__, __LINE__, #c); \
            fails++;                                                              \
        }                                                                         \
    } while (0)

static char g_tmp[256];

static void mkdirs(const char *path)
{
    char p[512];
    snprintf(p, sizeof p, "%s", path);
    for (char *s = p + 1; *s; s++)
        if (*s == '/') {
            *s = 0;
            mkdir(p, 0755);
            *s = '/';
        }
    mkdir(p, 0755);
}

static void save(const struct file *f, const char *root, const char *rel, const char *ext)
{
    char dir[512], file[600];
    snprintf(dir, sizeof dir, "%s/PIONEER/USBANLZ/%s", root, rel);
    mkdirs(dir);
    snprintf(file, sizeof file, "%s/ANLZ0000.%s", dir, ext);
    FILE *o = fopen(file, "wb");
    if (!o) { perror(file); exit(2); }
    fwrite(f->b, 1, f->n, o);
    fclose(o);
}

/* What a fixture holds. nbeats 0 = no PQTZ; mood 0 = no PSSI; has_ext 0 = no .EXT file;
 * ncue_* < 0 = no PCOB of that list in that file. */
typedef struct {
    const char *ppth; /* NULL = no PPTH in the .DAT */
    int nbeats;
    int ms_jump_at; /* > 0: the beat time at this index goes back before the one before it */
    uint32_t first_ms, step_ms; /* the grid: beat i at first_ms + i * step_ms */
    int has_ext, mood, end, nphr;
    pssi_entry phr[16];
    int dat_mem_n; cue_entry dat_mem[8];
    int ext_mem_n; cue_entry ext_mem[8];
    int ext_hot_n; cue_entry ext_hot[8];
    int dat_hot_n; cue_entry dat_hot[8];
    int ext_pco2_n; cue_entry ext_pco2[8];
} fixture;

static void init_fx(fixture *fx, const char *ppth)
{
    memset(fx, 0, sizeof *fx);
    fx->ppth = ppth;
    fx->nbeats = 400;
    fx->first_ms = 500;
    fx->step_ms = 468;
    fx->has_ext = 1;
    fx->mood = 2;
    fx->end = 385;
    fx->nphr = 4;
    fx->phr[0] = (pssi_entry){ 1, 1, 0, 0, 0 };
    fx->phr[1] = (pssi_entry){ 33, 2, 0, 0, 0 };
    fx->phr[2] = (pssi_entry){ 129, 9, 0, 0, 0 };
    fx->phr[3] = (pssi_entry){ 321, 10, 0, 0, 0 };
    fx->dat_mem_n = fx->ext_mem_n = fx->ext_hot_n = fx->dat_hot_n = fx->ext_pco2_n = -1;
}

static void write_fx(const char *root, const char *rel, const fixture *fx)
{
    static struct file f;
    static uint32_t ms[2000];
    for (int i = 0; i < fx->nbeats && i < 2000; i++) ms[i] = fx->first_ms + fx->step_ms * (uint32_t)i;
    if (fx->ms_jump_at > 0 && fx->ms_jump_at < fx->nbeats) ms[fx->ms_jump_at] = ms[fx->ms_jump_at - 1] - 14000u;
    pmai(&f);
    if (fx->ppth) ppth_ascii(&f, fx->ppth);
    if (fx->nbeats) pqtz(&f, ms, fx->nbeats);
    if (fx->dat_mem_n >= 0) pcob(&f, 0, fx->dat_mem, fx->dat_mem_n);
    if (fx->dat_hot_n >= 0) pcob(&f, 1, fx->dat_hot, fx->dat_hot_n);
    done(&f);
    save(&f, root, rel, "DAT");
    if (!fx->has_ext) return;
    pmai(&f);
    if (fx->ppth) ppth_ascii(&f, fx->ppth);
    if (fx->mood) pssi(&f, fx->mood, fx->end, fx->phr, fx->nphr, 1);
    if (fx->ext_mem_n >= 0) pcob(&f, 0, fx->ext_mem, fx->ext_mem_n);
    if (fx->ext_hot_n >= 0) pcob(&f, 1, fx->ext_hot, fx->ext_hot_n);
    if (fx->ext_pco2_n >= 0) pco2(&f, 1, fx->ext_pco2, fx->ext_pco2_n);
    done(&f);
    save(&f, root, rel, "EXT");
}

/* writes fx as the only track of a new stick, indexes it, loads it */
static int load_fx(const fixture *fx, track_data *t)
{
    static int seq;
    char root[300];
    snprintf(root, sizeof root, "%s/s%d", g_tmp, seq++);
    write_fx(root, "P000/00000001", fx);
    anlz_index x;
    memset(&x, 0, sizeof x);
    int rc = -9;
    int s = idx_scan_root(&x, root, NULL);
    const idx_entry *e = NULL;
    if (fx->ppth && s == 0 && idx_find_path(&x, 0, fx->ppth, &e) == 1)
        rc = track_load(&x, e, t);
    else if (!fx->ppth && s == 0 && x.n == 0) {
        /* no PPTH, no index entry: build one by hand to load the file anyway */
        static idx_entry fake;
        memset(&fake, 0, sizeof fake);
        snprintf(fake.rel, sizeof fake.rel, "P000/00000001");
        rc = track_load(&x, &fake, t);
    }
    idx_free(&x);
    return rc;
}

static const char *TRK = "/Contents/Artist/Track.mp3";

static void test_track_load_ok(void)
{
    fixture fx;
    static track_data t;
    init_fx(&fx, TRK);
    fx.dat_mem_n = 3; /* a point, a loop, and a point */
    fx.dat_mem[0] = (cue_entry){ 0, 0, 1, 0, 1000, 0xFFFFFFFFu };
    fx.dat_mem[1] = (cue_entry){ 0, 0, 2, 4, 5000, 9000 };
    fx.dat_mem[2] = (cue_entry){ 0, 0, 1, 0, 2000, 0xFFFFFFFFu };
    fx.ext_hot_n = 2;
    fx.ext_hot[0] = (cue_entry){ 1, 3, 2, 0, 20000, 24000 };
    fx.ext_hot[1] = (cue_entry){ 1, 4, 1, 0, 30000, 0xFFFFFFFFu };
    CHECK(load_fx(&fx, &t) == 0);
    CHECK(t.mood == 2 && t.end_beat == 385 && t.nbeats == 400 && t.nphr == 4);
    CHECK(t.ms[0] == 500 && t.ms[399] == 500u + 468u * 399u);
    CHECK(t.bar[0] == 1 && t.bar[1] == 2 && t.bar[4] == 1 && t.bar[399] == 4); /* beat in bar */
    CHECK(t.phr[0].beat == 1 && t.phr[2].beat == 129 && t.phr[2].kind == 9 && t.phr[3].beat == 321);
    CHECK(strcmp(t.ppth, TRK) == 0);
    CHECK(t.ncue == 2); /* loops only */
    CHECK(t.cue[0].list == 0 && t.cue[0].type == 2 && t.cue[0].status == 4 &&
          t.cue[0].start_ms == 5000 && t.cue[0].end_ms == 9000);
    CHECK(t.cue[1].list == 1 && t.cue[1].hot == 3 && t.cue[1].start_ms == 20000 &&
          t.cue[1].end_ms == 24000);

    /* no PCOB in either file is fine */
    init_fx(&fx, TRK);
    CHECK(load_fx(&fx, &t) == 0 && t.ncue == 0 && t.nphr == 4);

    /* a memory loop in the .EXT only, and the same loop in both files counts once */
    init_fx(&fx, TRK);
    fx.ext_mem_n = 1;
    fx.ext_mem[0] = (cue_entry){ 0, 0, 2, 4, 5000, 9000 };
    CHECK(load_fx(&fx, &t) == 0 && t.ncue == 1 && t.cue[0].start_ms == 5000);
    fx.dat_mem_n = 2;
    fx.dat_mem[0] = (cue_entry){ 0, 0, 2, 4, 5000, 9000 };
    fx.dat_mem[1] = (cue_entry){ 0, 0, 2, 0, 12000, 14000 };
    CHECK(load_fx(&fx, &t) == 0 && t.ncue == 2);
    CHECK(t.cue[0].start_ms == 5000 && t.cue[1].start_ms == 12000);

    /* a hot cue loop in the .DAT is not taken (hot cue loops come from the .EXT) */
    init_fx(&fx, TRK);
    fx.ext_mem_n = -1;
    fx.ext_hot_n = 1;
    fx.ext_hot[0] = (cue_entry){ 1, 2, 2, 0, 7000, 8000 };
    CHECK(load_fx(&fx, &t) == 0 && t.ncue == 1 && t.cue[0].list == 1 && t.cue[0].hot == 2);

    /* a loop that ends before it starts is dropped */
    init_fx(&fx, TRK);
    fx.ext_mem_n = 2;
    fx.ext_mem[0] = (cue_entry){ 0, 0, 2, 0, 9000, 5000 };
    fx.ext_mem[1] = (cue_entry){ 0, 0, 2, 0, 9000, 9000 };
    CHECK(load_fx(&fx, &t) == 0 && t.ncue == 0);

    /* high mood kinds */
    init_fx(&fx, TRK);
    fx.mood = 1;
    fx.nphr = 3;
    fx.phr[0] = (pssi_entry){ 1, 1, 0, 0, 0 };
    fx.phr[1] = (pssi_entry){ 33, 5, 0, 0, 0 };
    fx.phr[2] = (pssi_entry){ 97, 6, 0, 0, 0 };
    CHECK(load_fx(&fx, &t) == 0 && t.mood == 1);
}

static void test_track_load_codes(void)
{
    fixture fx;
    static track_data t;

    /* -1: no PPTH in the .DAT */
    init_fx(&fx, NULL);
    CHECK(load_fx(&fx, &t) == -1);
    /* -1: the file's PPTH is another track than the index entry */
    {
        char root[300];
        snprintf(root, sizeof root, "%s/other", g_tmp);
        init_fx(&fx, TRK);
        write_fx(root, "P000/00000001", &fx);
        anlz_index x;
        memset(&x, 0, sizeof x);
        CHECK(idx_scan_root(&x, root, NULL) == 0);
        const idx_entry *e = NULL;
        CHECK(idx_find_path(&x, 0, TRK, &e) == 1);
        init_fx(&fx, "/Contents/Artist/Other.mp3");
        write_fx(root, "P000/00000001", &fx); /* the folder now holds another track */
        CHECK(track_load(&x, e, &t) == -1);
        /* -1: the file is gone */
        char f[600];
        snprintf(f, sizeof f, "%s/PIONEER/USBANLZ/P000/00000001/ANLZ0000.DAT", root);
        CHECK(unlink(f) == 0);
        CHECK(track_load(&x, e, &t) == -1);
        idx_free(&x);
    }

    /* -2: no PQTZ, one beat, times that do not increase */
    init_fx(&fx, TRK);
    fx.nbeats = 0;
    CHECK(load_fx(&fx, &t) == -2);
    init_fx(&fx, TRK);
    fx.nbeats = 1;
    CHECK(load_fx(&fx, &t) == -2);
    /* a time that goes back (as on a real stick: beat 241 at 118944 ms, beat 242 at 104805 ms) */
    init_fx(&fx, TRK);
    fx.ms_jump_at = 242;
    CHECK(load_fx(&fx, &t) == -2);
    init_fx(&fx, TRK);
    fx.ms_jump_at = 1; /* and one right at the start */
    CHECK(load_fx(&fx, &t) == -2);
    /* the cap: 1400 beats load, 1401 do not */
    init_fx(&fx, TRK);
    fx.nbeats = 1400;
    CHECK(load_fx(&fx, &t) == 0 && t.nbeats == 1400);
    {
        /* too many beats for the table */
        init_fx(&fx, TRK);
        fx.nbeats = 1401;
        fx.end = 385;
        CHECK(load_fx(&fx, &t) == -2);
    }

    /* -3: no .EXT, no PSSI, bad mood, no entries, bad kinds, bad end beat, bad beats */
    init_fx(&fx, TRK);
    fx.has_ext = 0;
    CHECK(load_fx(&fx, &t) == -3);
    init_fx(&fx, TRK);
    fx.mood = 0;
    CHECK(load_fx(&fx, &t) == -3);
    init_fx(&fx, TRK);
    fx.mood = 4;
    CHECK(load_fx(&fx, &t) == -3);
    init_fx(&fx, TRK);
    fx.nphr = 0;
    CHECK(load_fx(&fx, &t) == -3);
    init_fx(&fx, TRK);
    fx.mood = 1; /* high has no kind 9 or 10 */
    CHECK(load_fx(&fx, &t) == -3);
    init_fx(&fx, TRK);
    fx.phr[3].kind = 11;
    CHECK(load_fx(&fx, &t) == -3);
    init_fx(&fx, TRK);
    fx.phr[1].kind = 0;
    CHECK(load_fx(&fx, &t) == -3);
    init_fx(&fx, TRK);
    fx.mood = 1;
    fx.nphr = 2;
    fx.phr[0] = (pssi_entry){ 1, 4, 0, 0, 0 }; /* kind 4 does not exist in high */
    fx.phr[1] = (pssi_entry){ 33, 5, 0, 0, 0 };
    CHECK(load_fx(&fx, &t) == -3);
    init_fx(&fx, TRK);
    fx.end = 320; /* below the last phrase beat 321 */
    CHECK(load_fx(&fx, &t) == -3);
    init_fx(&fx, TRK);
    fx.phr[0].beat = 0; /* beats start at 1 */
    CHECK(load_fx(&fx, &t) == -3);
    init_fx(&fx, TRK);
    fx.phr[2].beat = 33; /* not strictly increasing */
    CHECK(load_fx(&fx, &t) == -3);

    /* end_beat equal to the last phrase beat is allowed */
    init_fx(&fx, TRK);
    fx.end = 321;
    CHECK(load_fx(&fx, &t) == 0);
}

static void test_track_load_beats_beyond_grid(void)
{
    fixture fx;
    static track_data t;
    init_fx(&fx, TRK);
    fx.nbeats = 300; /* the phrase at beat 321 is outside the grid */
    fx.end = 330;
    CHECK(load_fx(&fx, &t) == -3);
    init_fx(&fx, TRK);
    fx.nbeats = 321; /* the last beat is still in */
    fx.end = 321;
    CHECK(load_fx(&fx, &t) == 0);
    init_fx(&fx, TRK);
    fx.nbeats = 320;
    fx.end = 321;
    CHECK(load_fx(&fx, &t) == -3);
}

/* a hostile grid: the first beat after 3 600 000 ms */
static void test_track_hostile_grid(void)
{
    fixture fx;
    static track_data t;
    init_fx(&fx, TRK);
    fx.nbeats = 2;
    fx.first_ms = 4000000000u;
    fx.step_ms = 1;
    fx.nphr = 1;
    fx.end = 2;
    fx.phr[0] = (pssi_entry){ 1, 1, 0, 0, 0 };
    CHECK(load_fx(&fx, &t) == -2);
    init_fx(&fx, TRK); /* a sane spacing, but the first beat is too late */
    fx.first_ms = 3600001u;
    CHECK(load_fx(&fx, &t) == -2);
    init_fx(&fx, TRK);
    fx.first_ms = 3600000u;
    fx.nbeats = 400;
    CHECK(load_fx(&fx, &t) == 0);
    /* spacings outside 100..3000 ms: not rejected (real tracks hold a 2 ms step), see the report */
    init_fx(&fx, TRK);
    fx.step_ms = 99;
    CHECK(load_fx(&fx, &t) == 0);
}

/* a .DAT or .EXT that is a FIFO is refused without blocking */
static void test_track_fifo(void)
{
    fixture fx;
    static track_data t;
    char root[300], f[600];
    anlz_index x;
    const idx_entry *e = NULL;
    for (int which = 0; which < 2; which++) {
        snprintf(root, sizeof root, "%s/fifo%d", g_tmp, which);
        init_fx(&fx, TRK);
        write_fx(root, "P000/00000001", &fx);
        memset(&x, 0, sizeof x);
        CHECK(idx_scan_root(&x, root, NULL) == 0);
        CHECK(idx_find_path(&x, 0, TRK, &e) == 1);
        snprintf(f, sizeof f, "%s/PIONEER/USBANLZ/P000/00000001/ANLZ0000.%s", root, which ? "EXT" : "DAT");
        CHECK(unlink(f) == 0 && mkfifo(f, 0644) == 0);
        alarm(5); /* a blocked open ends the test here */
        int rc = e ? track_load(&x, e, &t) : 99;
        alarm(0);
        CHECK(rc == (which ? -3 : -1));
        idx_free(&x);
    }
}

/* Gemini F6: per hot cue slot the newest source wins: EXT PCO2, then EXT PCOB, then DAT PCOB. The deck writes a live edit
 * to the .EXT (probe P4); whether it rewrites the .DAT for pads 1 to 3 is not known, so a stale .DAT never wins */
static void test_track_hot_ms(void)
{
    fixture fx;
    static track_data t;
    init_fx(&fx, TRK);
    fx.dat_hot_n = 3;
    fx.dat_hot[0] = (cue_entry){ 1, 1, 1, 0, 38690, 0xFFFFFFFFu };
    fx.dat_hot[1] = (cue_entry){ 1, 3, 1, 0, 215330, 0xFFFFFFFFu };
    fx.dat_hot[2] = (cue_entry){ 1, 7, 1, 0, 70000, 0xFFFFFFFFu };
    fx.ext_hot_n = 4;
    fx.ext_hot[0] = (cue_entry){ 1, 1, 1, 0, 99999, 0xFFFFFFFFu };
    fx.ext_hot[1] = (cue_entry){ 1, 4, 1, 0, 276770, 0xFFFFFFFFu };
    fx.ext_hot[2] = (cue_entry){ 1, 6, 2, 0, 40000, 44000 }; /* a loop: its start */
    fx.ext_hot[3] = (cue_entry){ 1, 3, 1, 0, 215400, 0xFFFFFFFFu };
    fx.ext_pco2_n = 4;
    const uint8_t slots[4] = { 1, 2, 4, 5 };
    for (int k = 0; k < 4; k++) fx.ext_pco2[k] = (cue_entry){ 1, slots[k], 1, 0, 1000u * slots[k], 0 };
    CHECK(load_fx(&fx, &t) == 0);
    CHECK(t.hot == 0x7f);
    CHECK(t.hot_ms[0] == 1000 && t.hot_ms[1] == 2000 && t.hot_ms[3] == 4000 && t.hot_ms[4] == 5000); /* PCO2 */
    CHECK(t.hot_ms[2] == 215400);                      /* EXT PCOB over DAT PCOB */
    CHECK(t.hot_ms[5] == 40000);                       /* a loop by its start */
    CHECK(t.hot_ms[6] == 70000 && t.hot_ms[7] == 0);   /* DAT only */
}

int main(void)
{
    const char *tmp = getenv("TMPDIR");
    snprintf(g_tmp, sizeof g_tmp, "%s/phrase-track-XXXXXX", tmp && *tmp ? tmp : "/tmp");
    if (!mkdtemp(g_tmp)) { perror("mkdtemp"); return 2; }
    test_track_load_ok();
    test_track_hot_ms();
    test_track_load_codes();
    test_track_load_beats_beyond_grid();
    test_track_hostile_grid();
    test_track_fifo();
    char cmd[400];
    snprintf(cmd, sizeof cmd, "rm -rf '%s'", g_tmp);
    if (system(cmd) != 0) fprintf(stderr, "could not remove %s\n", g_tmp);
    if (fails) {
        fprintf(stderr, "test_track: %d failed\n", fails);
        return 1;
    }
    printf("test_track: ok\n");
    return 0;
}
