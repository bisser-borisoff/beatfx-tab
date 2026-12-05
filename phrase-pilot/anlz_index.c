/* SPDX-License-Identifier: GPL-3.0-only
 *
 * anlz_index: which analysis folder belongs to which track (see anlz_index.h).
 */
#include "anlz_index.h"

#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#include "anlz.h"

#define IDX_MAX 100000 /* entries, all sticks: far above the 20,000 tracks lib_tracks lists */

static int fd_read(void *ctx, uint64_t off, void *buf, size_t n)
{
    int fd = *(const int *)ctx;
    size_t k = 0;
    while (k < n) {
        ssize_t r = pread(fd, (char *)buf + k, n - k, (off_t)(off + k));
        if (r < 0 && errno == EINTR) continue;
        if (r <= 0) return -1;
        k += (size_t)r;
    }
    return 0;
}

int idx_usbanlz(const char *root, char *out, size_t cap)
{
    static const char *const NAMES[] = { "PIONEER", ".PIONEER" };
    for (size_t i = 0; i < sizeof NAMES / sizeof NAMES[0]; i++) {
        struct stat st;
        int n = snprintf(out, cap, "%s/%s/USBANLZ", root, NAMES[i]);
        if (n > 0 && (size_t)n < cap && stat(out, &st) == 0 && S_ISDIR(st.st_mode)) return 0;
    }
    if (cap) out[0] = 0;
    return -1;
}

static int slot_of(const anlz_index *x, const char *root)
{
    for (int i = 0; i < x->nroots; i++)
        if (x->root[i][0] && strcmp(x->root[i], root) == 0) return i;
    return -1;
}

static int slot_for(anlz_index *x, const char *root)
{
    int s = slot_of(x, root);
    if (s >= 0) return s;
    for (s = 0; s < x->nroots && x->root[s][0]; s++)
        ;
    if (s == IDX_ROOTS) return -2;
    if (s == x->nroots) x->nroots++;
    snprintf(x->root[s], IDX_ROOT_MAX, "%s", root);
    return s;
}

static void ident_of(const char *usbanlz, idx_ident *id)
{
    static const char *const DB[] = { "rekordbox/exportLibrary.db", "rekordbox/export.pdb" };
    struct stat st;
    memset(id, 0, sizeof *id);
    if (stat(usbanlz, &st) == 0) {
        id->dev = (uint64_t)st.st_dev;
        id->ino = (uint64_t)st.st_ino;
    }
    size_t n = strlen(usbanlz);
    if (n < 8 || strcmp(usbanlz + n - 8, "/USBANLZ") != 0) return;
    for (size_t i = 0; i < sizeof DB / sizeof DB[0]; i++) {
        char db[IDX_ROOT_MAX + 64];
        snprintf(db, sizeof db, "%.*s/%s", (int)(n - 8), usbanlz, DB[i]);
        if (stat(db, &st) == 0) {
            id->db_mtime = (int64_t)st.st_mtime;
            id->db_size = (int64_t)st.st_size;
            return;
        }
    }
}

int idx_changed(const anlz_index *x, const char *root)
{
    char u[IDX_ROOT_MAX + 24];
    if (strlen(root) >= IDX_ROOT_MAX || idx_usbanlz(root, u, sizeof u) != 0) return -1;
    int s = slot_of(x, root);
    if (s < 0) return 2;
    if (strcmp(x->usbanlz[s], u) != 0) return 1;
    idx_ident now;
    ident_of(u, &now);
    return memcmp(&now, &x->ident[s], sizeof now) != 0;
}

int idx_sticks(const anlz_index *x)
{
    int k = 0;
    for (int i = 0; i < x->nroots; i++)
        if (x->root[i][0]) k++;
    return k;
}

static void drop_root(anlz_index *x, int slot)
{
    int k = 0;
    for (int i = 0; i < x->n; i++)
        if (x->v[i].root != slot) x->v[k++] = x->v[i];
    x->n = k;
}

static int add(anlz_index *x, int slot, const char *rel, const char *ppth)
{
    if (x->n == x->cap) {
        if (x->cap >= IDX_MAX) return -1;
        int ncap = x->cap ? x->cap * 2 : 1024;
        if (ncap > IDX_MAX) ncap = IDX_MAX;
        idx_entry *nv = realloc(x->v, (size_t)ncap * sizeof *nv);
        if (!nv) return -1;
        x->v = nv;
        x->cap = ncap;
    }
    idx_entry *e = &x->v[x->n++];
    const char *s;
    size_t sl;
    anlz_stem(ppth, &s, &sl);
    e->path_hash = anlz_hash(ppth, strlen(ppth));
    e->stem_hash = anlz_hash(s, sl);
    snprintf(e->rel, sizeof e->rel, "%s", rel);
    e->root = (uint8_t)slot;
    return 0;
}

typedef char name16[16];

/* The names in dir (no dot names, at most maxlen bytes, starting with `first` unless it is 0),
 * read in one pass and the folder closed before the caller opens anything in it. */
static name16 *list_dir(const char *dir, size_t maxlen, char first, int *count)
{
    *count = 0;
    DIR *d = opendir(dir);
    if (!d) return NULL;
    name16 *v = NULL;
    int n = 0, cap = 0;
    struct dirent *e;
    while ((e = readdir(d)) != NULL) {
        size_t len = strlen(e->d_name);
        if (e->d_name[0] == '.' || len > maxlen || len >= sizeof(name16)) continue;
        if (first && e->d_name[0] != first) continue;
        if (n == cap) {
            if (cap >= IDX_MAX) break;
            int ncap = cap ? cap * 2 : 64;
            name16 *nv = realloc(v, (size_t)ncap * sizeof *nv);
            if (!nv) break;
            v = nv;
            cap = ncap;
        }
        memcpy(v[n++], e->d_name, len + 1);
    }
    closedir(d);
    *count = n;
    return v;
}

/* The PPTH of one .DAT. >0 = its length; 0 = the file is not there; -1 = no usable PPTH. */
static int read_ppth(const char *file, char *ppth, size_t cap)
{
    struct stat st;
    if (stat(file, &st) != 0 || !S_ISREG(st.st_mode)) return 0; /* not a plain file (a FIFO would block): skipped */
    int fd = open(file, O_RDONLY | O_NONBLOCK | O_NOCTTY | O_CLOEXEC);
    if (fd < 0) return 0;
    int n = fstat(fd, &st) == 0 && S_ISREG(st.st_mode) ? anlz_ppth(fd_read, &fd, (uint64_t)st.st_size, ppth, cap) : -1;
    close(fd);
    return n > 0 ? n : -1;
}

int idx_scan_root(anlz_index *x, const char *root, void (*pace)(int files))
{
    char u[IDX_ROOT_MAX + 24];
    if (strlen(root) >= IDX_ROOT_MAX || idx_usbanlz(root, u, sizeof u) != 0) return -1;
    int slot = slot_for(x, root);
    if (slot < 0) return -2;
    snprintf(x->usbanlz[slot], sizeof x->usbanlz[slot], "%s", u);
    ident_of(u, &x->ident[slot]); /* before the scan: a change during it shows as a change */
    drop_root(x, slot);
    x->files = x->unreadable = 0;

    int np = 0, rc = slot;
    name16 *ps = list_dir(u, 8, 'P', &np); /* P000 .. P07F */
    for (int i = 0; i < np && rc >= 0; i++) {
        char sub[sizeof u + 16];
        snprintf(sub, sizeof sub, "%s/%.8s", u, ps[i]);
        int nf = 0;
        name16 *fs = list_dir(sub, 12, 0, &nf);
        for (int j = 0; j < nf; j++) {
            char file[sizeof sub + 32], rel[24], ppth[IDX_PATH_MAX];
            snprintf(file, sizeof file, "%s/%.12s/ANLZ0000.DAT", sub, fs[j]);
            int n = read_ppth(file, ppth, sizeof ppth);
            if (n == 0) continue;
            x->files++;
            if (pace) pace(x->files);
            if (n < 0) {
                x->unreadable++;
                continue;
            }
            snprintf(rel, sizeof rel, "%.8s/%.12s", ps[i], fs[j]); /* lengths checked by list_dir */
            if (add(x, slot, rel, ppth) != 0) {
                rc = -2;
                break;
            }
        }
        free(fs);
    }
    free(ps);
    return rc;
}

int idx_prune(anlz_index *x)
{
    int before = x->n;
    for (int i = 0; i < x->nroots; i++) {
        struct stat st;
        if (!x->root[i][0] || (stat(x->usbanlz[i], &st) == 0 && S_ISDIR(st.st_mode))) continue;
        drop_root(x, i);
        x->root[i][0] = 0;
        x->usbanlz[i][0] = 0;
        memset(&x->ident[i], 0, sizeof x->ident[i]);
    }
    return before - x->n;
}

int idx_root_of(const anlz_index *x, const char *abs_path)
{
    for (int i = 0; i < x->nroots; i++) {
        size_t n = strlen(x->root[i]);
        if (n && strncmp(abs_path, x->root[i], n) == 0 && abs_path[n] == '/') return i;
    }
    return -1;
}

int idx_find_path(const anlz_index *x, int root, const char *rel, const idx_entry **hit)
{
    return idx_find_hash(x, root, anlz_hash(rel, strlen(rel)), hit);
}

int idx_find_hash(const anlz_index *x, int root, uint64_t h, const idx_entry **hit)
{
    int k = 0;
    for (int i = 0; i < x->n; i++)
        if (x->v[i].root == root && x->v[i].path_hash == h && k++ == 0) *hit = &x->v[i];
    return k;
}

int idx_find_stem(const anlz_index *x, const char *stem, size_t len, const idx_entry **hit)
{
    uint64_t h = anlz_hash(stem, len), first = 0;
    int k = 0, other = 0;
    for (int i = 0; i < x->n; i++) {
        if (x->v[i].stem_hash != h) continue;
        if (k++ == 0) {
            *hit = &x->v[i];
            first = x->v[i].path_hash;
        } else if (x->v[i].path_hash != first) {
            other = 1;
        }
    }
    return k == 0 ? 0 : 1 + other; /* 2 = at least two different tracks have this name */
}

int idx_file(const anlz_index *x, const idx_entry *e, const char *ext, char *out, size_t cap)
{
    int n = snprintf(out, cap, "%s/%s/ANLZ0000.%s", x->usbanlz[e->root], e->rel, ext);
    return n > 0 && (size_t)n < cap ? 0 : -1;
}

void idx_free(anlz_index *x)
{
    free(x->v);
    memset(x, 0, sizeof *x);
}
