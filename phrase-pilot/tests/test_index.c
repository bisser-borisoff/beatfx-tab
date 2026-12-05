/* SPDX-License-Identifier: GPL-3.0-only
 * Unit tests for anlz_index.c (keyed on ANLZ0000.DAT), on fake sticks in a temporary folder. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <signal.h>
#include <unistd.h>

#include "anlz.h"
#include "anlz_index.h"
#include "anlz_writer.h"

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

/* ANLZ0000.<ext> with a PPTH (when track is not NULL) */
static void write_anlz(const char *root, const char *pioneer, const char *rel, const char *ext,
                       const char *track)
{
    static struct file f;
    char dir[512], file[600];
    snprintf(dir, sizeof dir, "%s/%s/USBANLZ/%s", root, pioneer, rel);
    mkdirs(dir);
    pmai(&f);
    if (track) ppth_ascii(&f, track);
    other(&f, "PWAV", 16);
    done(&f);
    snprintf(file, sizeof file, "%s/ANLZ0000.%s", dir, ext);
    FILE *o = fopen(file, "wb");
    if (!o) { perror(file); exit(2); }
    fwrite(f.b, 1, f.n, o);
    fclose(o);
}

static int g_paced;
static void pace(int files) { g_paced = files; }

static void test_index_dat_scan(void)
{
    char root[300], other_root[300], u[400], file[600];
    snprintf(root, sizeof root, "%s/stick", g_tmp);
    snprintf(other_root, sizeof other_root, "%s/stick2", g_tmp);
    write_anlz(root, ".PIONEER", "P000/00000001", "DAT", "/Contents/A/Song One.mp3");
    write_anlz(root, ".PIONEER", "P000/00000002", "DAT", "/Contents/B/Song Two.mp3");
    write_anlz(root, ".PIONEER", "P000/00000002", "EXT", "/Contents/B/Song Two.mp3");
    write_anlz(root, ".PIONEER", "P001/00000003", "DAT", "/Contents/C/Song One.flac");
    write_anlz(root, ".PIONEER", "P001/00000004", "DAT", NULL);                   /* no PPTH */
    write_anlz(root, ".PIONEER", "P001/00000005", "2EX", "/Contents/D/Only2ex.mp3"); /* not keyed */
    write_anlz(root, ".PIONEER", "P001/00000006", "EXT", "/Contents/E/OnlyExt.mp3"); /* no .DAT */
    mkdirs(other_root);

    CHECK(idx_usbanlz(root, u, sizeof u) == 0 && strstr(u, "/.PIONEER/USBANLZ"));
    CHECK(idx_usbanlz(other_root, u, sizeof u) != 0);

    anlz_index x;
    memset(&x, 0, sizeof x);
    CHECK(idx_scan_root(&x, other_root, NULL) == -1);
    CHECK(idx_scan_root(&x, root, pace) == 0);
    CHECK(x.n == 3 && x.files == 4 && x.unreadable == 1 && g_paced == 4);

    const idx_entry *e = NULL;
    CHECK(idx_find_path(&x, 0, "/Contents/B/Song Two.mp3", &e) == 1);
    CHECK(e && idx_file(&x, e, "DAT", file, sizeof file) == 0);
    CHECK(strstr(file, "/.PIONEER/USBANLZ/P000/00000002/ANLZ0000.DAT") != NULL);
    CHECK(idx_file(&x, e, "EXT", file, sizeof file) == 0);
    CHECK(strstr(file, "/.PIONEER/USBANLZ/P000/00000002/ANLZ0000.EXT") != NULL);
    CHECK(idx_file(&x, e, "EXT", file, 10) != 0); /* does not fit */
    CHECK(idx_find_path(&x, 1, "/Contents/B/Song Two.mp3", &e) == 0);
    CHECK(idx_find_path(&x, 0, "/Contents/D/Only2ex.mp3", &e) == 0);
    CHECK(idx_find_path(&x, 0, "/Contents/E/OnlyExt.mp3", &e) == 0);
    CHECK(idx_find_stem(&x, "Song Two", 8, &e) == 1);
    CHECK(idx_find_stem(&x, "Song One", 8, &e) == 2);
    CHECK(idx_find_stem(&x, "Song", 4, &e) == 0);

    char abs[400];
    snprintf(abs, sizeof abs, "%s/Contents/A/Song One.mp3", root);
    CHECK(idx_root_of(&x, abs) == 0);
    snprintf(abs, sizeof abs, "%s2/Contents/A/Song One.mp3", root);
    CHECK(idx_root_of(&x, abs) == -1);

    /* a rescan replaces the stick's entries */
    write_anlz(root, ".PIONEER", "P001/00000007", "DAT", "/Contents/F/Song Four.mp3");
    CHECK(idx_scan_root(&x, root, NULL) == 0);
    CHECK(x.nroots == 1 && x.n == 4 && idx_find_stem(&x, "Song Four", 9, &e) == 1);

    /* PIONEER/ wins over .PIONEER/ when a stick has both */
    write_anlz(root, "PIONEER", "P000/00000001", "DAT", "/Contents/G/Only Here.mp3");
    CHECK(idx_usbanlz(root, u, sizeof u) == 0 && strstr(u, "/PIONEER/USBANLZ") && !strstr(u, ".PIONEER"));
    CHECK(idx_scan_root(&x, root, NULL) == 0);
    CHECK(x.n == 1 && idx_find_stem(&x, "Only Here", 9, &e) == 1);
    idx_free(&x);
    CHECK(x.n == 0 && x.v == NULL && x.nroots == 0);
}

static void touch_db(const char *root, const char *content)
{
    char dir[400], file[450];
    snprintf(dir, sizeof dir, "%s/PIONEER/rekordbox", root);
    mkdirs(dir);
    snprintf(file, sizeof file, "%s/exportLibrary.db", dir);
    FILE *o = fopen(file, "wb");
    if (!o) { perror(file); exit(2); }
    fputs(content, o);
    fclose(o);
}

static void test_index_prune_on_eject(void)
{
    char a[300], b[300];
    snprintf(a, sizeof a, "%s/pa", g_tmp);
    snprintf(b, sizeof b, "%s/pb", g_tmp);
    write_anlz(a, "PIONEER", "P000/00000001", "DAT", "/Contents/X/Track A.mp3");
    write_anlz(b, ".PIONEER", "P000/00000001", "DAT", "/Contents/Y/Track B.mp3");
    write_anlz(b, ".PIONEER", "P000/00000002", "DAT", "/Contents/Y/Track C.mp3");
    touch_db(a, "one");

    anlz_index x;
    memset(&x, 0, sizeof x);
    CHECK(idx_changed(&x, a) == 2);
    CHECK(idx_scan_root(&x, a, NULL) == 0 && idx_changed(&x, a) == 0);
    touch_db(a, "a longer export");
    CHECK(idx_changed(&x, a) == 1);
    CHECK(idx_scan_root(&x, a, NULL) == 0 && idx_changed(&x, a) == 0);
    CHECK(idx_scan_root(&x, b, NULL) == 1);
    CHECK(idx_sticks(&x) == 2 && x.n == 3);

    /* stick b is ejected: the mount point stays, its USBANLZ is gone */
    const idx_entry *e = NULL;
    char moved[400], back[400];
    snprintf(back, sizeof back, "%s/.PIONEER", b);
    snprintf(moved, sizeof moved, "%s/.PIONEER-away", b);
    CHECK(rename(back, moved) == 0);
    CHECK(idx_prune(&x) == 2);
    CHECK(idx_sticks(&x) == 1 && x.n == 1 && x.root[1][0] == 0);
    CHECK(idx_find_path(&x, 1, "/Contents/Y/Track B.mp3", &e) == 0);
    CHECK(idx_find_stem(&x, "Track B", 7, &e) == 0);
    CHECK(idx_find_stem(&x, "Track A", 7, &e) == 1);

    /* mounted again: the freed slot is reused */
    CHECK(rename(moved, back) == 0);
    CHECK(idx_prune(&x) == 0);
    CHECK(idx_scan_root(&x, b, NULL) == 1 && x.n == 3);
    CHECK(idx_find_stem(&x, "Track C", 7, &e) == 1);
    idx_free(&x);
}

/* an ANLZ0000.DAT that is a FIFO (nobody writes to it) is skipped; opening it would block */
static void test_index_fifo_skipped(void)
{
    char root[300], dir[500], fifo[600];
    snprintf(root, sizeof root, "%s/fifostick", g_tmp);
    write_anlz(root, "PIONEER", "P000/00000001", "DAT", "/Contents/A/Real.mp3");
    snprintf(dir, sizeof dir, "%s/PIONEER/USBANLZ/P000/00000002", root);
    mkdirs(dir);
    snprintf(fifo, sizeof fifo, "%s/ANLZ0000.DAT", dir);
    CHECK(mkfifo(fifo, 0644) == 0);
    anlz_index x;
    memset(&x, 0, sizeof x);
    alarm(5); /* a blocked open ends the test here */
    CHECK(idx_scan_root(&x, root, NULL) == 0);
    alarm(0);
    CHECK(x.n == 1 && x.files == 1 && x.unreadable == 0);
    idx_free(&x);
}

int main(void)
{
    const char *t = getenv("TMPDIR");
    snprintf(g_tmp, sizeof g_tmp, "%s/phrase-index-XXXXXX", t && *t ? t : "/tmp");
    if (!mkdtemp(g_tmp)) { perror("mkdtemp"); return 2; }
    test_index_dat_scan();
    test_index_prune_on_eject();
    test_index_fifo_skipped();
    char cmd[400];
    snprintf(cmd, sizeof cmd, "rm -rf '%s'", g_tmp);
    if (system(cmd) != 0) fprintf(stderr, "could not remove %s\n", g_tmp);
    if (fails) {
        fprintf(stderr, "test_index: %d failed\n", fails);
        return 1;
    }
    printf("test_index: ok\n");
    return 0;
}
