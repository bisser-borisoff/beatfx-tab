/* SPDX-License-Identifier: GPL-3.0-only
 *
 * anlz_index: which .DAT file belongs to which track, for the sticks in the deck.
 *
 * The SDK gives a track's path but not its analysis file, and rekordbox names those folders
 * by a hash nobody has published (USBANLZ/P000/00000920/). So the mod reads the PPTH of every
 * .DAT once (the first few hundred bytes of each) and keeps a small table in memory: two
 * 64-bit hashes and a folder name per track. A hit is checked again against the file's own
 * PPTH when it is read, so a stale or colliding entry never shows the wrong track.
 *
 * Read-only: it opens files to read and closes them straight away. Run it on the mod's own
 * thread, never on the UI thread.
 */
#ifndef PHRASE_ANLZ_INDEX_H
#define PHRASE_ANLZ_INDEX_H

#include <stddef.h>
#include <stdint.h>

#define IDX_ROOTS 4
#define IDX_ROOT_MAX 192
#define IDX_PATH_MAX 1024 /* bytes of a stick path, UTF-8 */

typedef struct {
    uint64_t path_hash; /* anlz_hash of the PPTH path ("/Contents/...") */
    uint64_t stem_hash; /* of its file name without extension */
    char rel[24];       /* the folder under USBANLZ, e.g. "P000/00000920" */
    uint8_t root;       /* the stick's slot */
} idx_entry;

/* What says a stick's export is still the one indexed: the USBANLZ folder's device and inode,
 * and the size and time of the export's database. */
typedef struct {
    uint64_t dev, ino;
    int64_t db_mtime, db_size;
} idx_ident;

typedef struct {
    int nroots;                                 /* slots used so far; a freed slot has root "" */
    char root[IDX_ROOTS][IDX_ROOT_MAX];         /* a stick's mount point, no trailing slash */
    char usbanlz[IDX_ROOTS][IDX_ROOT_MAX + 24]; /* its USBANLZ folder */
    idx_ident ident[IDX_ROOTS];                 /* as it was when the stick was scanned */
    idx_entry *v;
    int n, cap;
    int files, unreadable; /* .DAT files the last scans opened; ones without a usable PPTH */
} anlz_index;

/* The USBANLZ folder of a stick root: PIONEER/ first, then .PIONEER/ (rekordbox's name on
 * an HFS+ stick). 0 = found. */
int idx_usbanlz(const char *root, char *out, size_t cap);

/* Indexes every .DAT of the stick at root, replacing what the index held for it. pace (may
 * be NULL) is called after each file, to let the caller slow the scan down. Folders are read
 * and closed before any file in them is opened, so nothing stays open on the stick for long.
 * Returns the stick's slot, -1 when root has no USBANLZ folder, -2 when the index is full or
 * out of memory. */
int idx_scan_root(anlz_index *x, const char *root, void (*pace)(int files));

/* 2 = root has an export the index has not seen, 1 = its export changed since it was indexed,
 * 0 = indexed and unchanged, -1 = root has no USBANLZ folder. A few stat calls. */
int idx_changed(const anlz_index *x, const char *root);

/* Drops every stick whose USBANLZ folder is gone (ejected; the empty mount point stays
 * behind), with its entries, and frees its slot. Returns how many entries it dropped. */
int idx_prune(anlz_index *x);

/* How many sticks the index holds. */
int idx_sticks(const anlz_index *x);

/* The slot whose root is a prefix of abs_path followed by '/', or -1. */
int idx_root_of(const anlz_index *x, const char *abs_path);

/* The entries for a stick path (rel = "/Contents/...") on one stick: returns how many match.
 * For a file name without extension on any stick: returns how many different stick paths
 * match (the same file on two sticks is one track). *hit is the first match. */
int idx_find_path(const anlz_index *x, int root, const char *rel, const idx_entry **hit);
int idx_find_hash(const anlz_index *x, int root, uint64_t path_hash, const idx_entry **hit);
int idx_find_stem(const anlz_index *x, const char *stem, size_t len, const idx_entry **hit);

/* The entry's analysis file with the extension ext ("DAT" or "EXT"). 0 = it fit in out. */
int idx_file(const anlz_index *x, const idx_entry *e, const char *ext, char *out, size_t cap);

void idx_free(anlz_index *x);

#endif
