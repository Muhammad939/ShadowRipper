/*
 * titles.h - discovery of rippable content on the console.
 *
 * Three kinds of source are recognised:
 *   TK_INSTALLED - a title installed on internal storage (from a retail PKG or
 *                  an FPKG - after installation both look the same). Dumped
 *                  from its decrypted pfsmnt mount, which only exists while
 *                  the game is running.
 *   TK_FOLDER    - an already-extracted game folder (sce_sys/param.json
 *                  inside), the layout FPKG/homebrew loaders use.
 *   TK_PKGFILE   - a raw *.pkg file (retail or fake). Copied byte-for-byte.
 */
#pragma once
#include <stddef.h>
#include <stdint.h>
#include "config.h"

typedef enum { TK_INSTALLED = 0, TK_FOLDER = 1, TK_PKGFILE = 2, TK_DISC = 3 } title_kind_t;

typedef struct {
    char         id[32];          /* PPSA01234 / CUSA01234 / file stem      */
    char         name[160];       /* titleName from param.json, or filename */
    char         version[32];     /* contentVersion, if known               */
    char         content_id[64];  /* contentId, if known                    */
    char         src[SR_PATH_MAX];/* directory (or file) that gets copied   */
    title_kind_t kind;
    int          ready;           /* 1 = can be dumped right now            */
    char         note[160];       /* why not ready / extra info             */
    uint64_t     bytes;           /* total size of regular files under src  */
    uint64_t     files;           /* number of regular files under src      */
    char         pkg_magic[12];   /* hex of first 4 bytes for TK_PKGFILE    */
    char         icon[SR_PATH_MAX]; /* path of icon0.png (cover art), or "" */
} title_t;

/* Cheap check for the UI poller: is a disc readable right now, and which
 * title id does it carry? Returns 1 if present (id filled), else 0. */
int  titles_disc_probe(char *id, size_t idsz);

/* Rescans every source. Thread-safe with respect to titles_get/titles_count. */
int  titles_scan(void);
int  titles_count(void);
/* Copies entry idx into *out. Returns 0 on success, -1 if out of range. */
int  titles_get(int idx, title_t *out);
const char *title_kind_str(title_kind_t k);

/* Walks a directory tree, summing regular files (symlinks are not followed). */
void tree_size(const char *path, uint64_t *bytes, uint64_t *files);

/* Scans on a background thread so the web server keeps answering.
 * Returns 0 if a scan was started, 1 if one is already running, -1 on error. */
int  titles_scan_async(void);
int  titles_scanning(void);
