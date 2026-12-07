/*
 * ripper.c - copy + SHA-256 verify engine.
 */
#include "ripper.h"
#include "config.h"
#include "notify.h"
#include "sha256.h"
#include "storage.h"
#include "titles.h"

#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <pthread.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

/* ------------------------------------------------------------------------ */
/* State shared between the worker thread and the HTTP thread               */
/* ------------------------------------------------------------------------ */

typedef enum {
    ST_IDLE, ST_PREPARE, ST_COPY, ST_VERIFY, ST_DONE, ST_CANCELLED
} rip_state_t;

static const char *state_str(rip_state_t s)
{
    switch (s) {
    case ST_IDLE:      return "idle";
    case ST_PREPARE:   return "preparing";
    case ST_COPY:      return "copying";
    case ST_VERIFY:    return "verifying";
    case ST_DONE:      return "done";
    case ST_CANCELLED: return "cancelled";
    }
    return "?";
}

typedef struct {
    char     id[32];
    char     name[160];
    char     status[24];   /* verified | copied | failed | skipped | cancelled */
    char     detail[200];
    char     dest[SR_PATH_MAX];
    uint64_t files;
    uint64_t bytes;
    uint64_t mismatches;
} result_t;

#define LOG_LINES 40
#define LOG_LEN   220

static struct {
    pthread_mutex_t lock;
    int             busy;
    int             job;                 /* increments per started job */
    volatile int    cancel;
    rip_state_t     state;

    /* job definition (copied in at start) */
    title_t  jobs[RIP_MAX_JOB];
    int      job_idx[RIP_MAX_JOB]; /* index in the titles list (for cover art) */
    int      njobs;
    char     volume[256];
    int      verify;

    /* progress */
    int      cur;                 /* index into jobs */
    char     cur_file[SR_PATH_MAX];
    uint64_t files_done, files_total;      /* within current title */
    uint64_t work_done, work_total;        /* bytes, copy (+ verify) */
    uint64_t t_start, t_end;

    result_t results[RIP_MAX_JOB];
    int      nres;

    char     log[LOG_LINES][LOG_LEN];
    int      log_head, log_count;
} G = { .lock = PTHREAD_MUTEX_INITIALIZER };

static void rlog(const char *fmt, ...) __attribute__((format(printf, 1, 2)));
static void rlog(const char *fmt, ...)
{
    char line[LOG_LEN];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(line, sizeof(line), fmt, ap);
    va_end(ap);
    printf("[ripper] %s\n", line);

    pthread_mutex_lock(&G.lock);
    snprintf(G.log[G.log_head], LOG_LEN, "%s", line);
    G.log_head = (G.log_head + 1) % LOG_LINES;
    if (G.log_count < LOG_LINES)
        G.log_count++;
    pthread_mutex_unlock(&G.lock);
}

static void set_state(rip_state_t s)
{
    pthread_mutex_lock(&G.lock);
    G.state = s;
    pthread_mutex_unlock(&G.lock);
}

static void add_work(uint64_t n)
{
    pthread_mutex_lock(&G.lock);
    G.work_done += n;
    pthread_mutex_unlock(&G.lock);
}

static void set_cur_file(const char *rel, uint64_t done, uint64_t total)
{
    pthread_mutex_lock(&G.lock);
    snprintf(G.cur_file, sizeof(G.cur_file), "%s", rel);
    G.files_done = done;
    G.files_total = total;
    pthread_mutex_unlock(&G.lock);
}

/* ------------------------------------------------------------------------ */
/* File list                                                                */
/* ------------------------------------------------------------------------ */

typedef struct {
    char    *rel;      /* path relative to the source root               */
    char    *drel;     /* same, sanitised for exFAT (used at the dest)   */
    uint64_t size;
    uint8_t  sha[32];  /* SHA-256 of the source bytes                    */
    int      is_dir;
} fent_t;

typedef struct {
    fent_t  *v;
    size_t   n, cap;
    uint64_t skipped;  /* symlinks / special files */
} flist_t;

static void flist_free(flist_t *l)
{
    for (size_t i = 0; i < l->n; i++) {
        free(l->v[i].rel);
        free(l->v[i].drel);
    }
    free(l->v);
    memset(l, 0, sizeof(*l));
}

static int flist_add(flist_t *l, const char *rel, uint64_t size, int is_dir)
{
    if (l->n == l->cap) {
        size_t nc = l->cap ? l->cap * 2 : 1024;
        fent_t *nv = realloc(l->v, nc * sizeof(fent_t));
        if (!nv)
            return -1;
        l->v = nv;
        l->cap = nc;
    }
    fent_t *e = &l->v[l->n];
    memset(e, 0, sizeof(*e));
    e->rel = strdup(rel);
    e->drel = strdup(rel);
    if (!e->rel || !e->drel)
        return -1;
    sanitize_exfat_path(e->drel);
    e->size = size;
    e->is_dir = is_dir;
    l->n++;
    return 0;
}

static int collect(const char *root, const char *rel, flist_t *l, int depth)
{
    if (depth > 64)
        return 0;
    char dir[SR_PATH_MAX];
    if (*rel)
        snprintf(dir, sizeof(dir), "%s/%s", root, rel);
    else
        snprintf(dir, sizeof(dir), "%s", root);

    DIR *d = opendir(dir);
    if (!d) {
        rlog("cannot open %s: %s", dir, strerror(errno));
        return -1;
    }
    struct dirent *e;
    int rc = 0;
    while ((e = readdir(d)) != NULL && rc == 0) {
        if (!strcmp(e->d_name, ".") || !strcmp(e->d_name, ".."))
            continue;
        char crel[SR_PATH_MAX], full[SR_PATH_MAX];
        if (*rel)
            snprintf(crel, sizeof(crel), "%s/%s", rel, e->d_name);
        else
            snprintf(crel, sizeof(crel), "%s", e->d_name);
        snprintf(full, sizeof(full), "%s/%s", root, crel);

        struct stat st;
        if (lstat(full, &st) != 0) {
            rlog("stat failed %s: %s", crel, strerror(errno));
            rc = -1;
            break;
        }
        if (S_ISDIR(st.st_mode)) {
            if (flist_add(l, crel, 0, 1) != 0)
                rc = -1;
            else
                rc = collect(root, crel, l, depth + 1);
        } else if (S_ISREG(st.st_mode)) {
            if (flist_add(l, crel, (uint64_t)st.st_size, 0) != 0)
                rc = -1;
        } else {
            l->skipped++;
            rlog("skipping non-regular file %s", crel);
        }
    }
    closedir(d);
    return rc;
}

/* ------------------------------------------------------------------------ */
/* Helpers                                                                  */
/* ------------------------------------------------------------------------ */

static int write_all(int fd, const uint8_t *p, size_t n)
{
    while (n > 0) {
        ssize_t w = write(fd, p, n);
        if (w < 0) {
            if (errno == EINTR)
                continue;
            return -1;
        }
        p += w;
        n -= (size_t)w;
    }
    return 0;
}

/* Copies src -> dst while hashing the source.
 * Returns 0 ok, -1 I/O error (msg in err), -2 cancelled. */
static int copy_file(uint8_t *buf, const char *src, const char *dst,
                     uint64_t *out_size, uint8_t sha[32], char *err, size_t errsz)
{
    int in = open(src, O_RDONLY);
    if (in < 0) {
        snprintf(err, errsz, "open source: %s", strerror(errno));
        return -1;
    }
    int out = open(dst, O_WRONLY | O_CREAT | O_TRUNC, 0644);
    if (out < 0) {
        snprintf(err, errsz, "create dest: %s", strerror(errno));
        close(in);
        return -1;
    }

    sha256_ctx ctx;
    sha256_init(&ctx);
    uint64_t total = 0;
    int rc = 0;

    for (;;) {
        if (G.cancel) {
            rc = -2;
            break;
        }
        ssize_t r = read(in, buf, SR_COPY_BUF);
        if (r < 0) {
            if (errno == EINTR)
                continue;
            snprintf(err, errsz, "read: %s", strerror(errno));
            rc = -1;
            break;
        }
        if (r == 0)
            break;
        sha256_update(&ctx, buf, (size_t)r);
        if (write_all(out, buf, (size_t)r) != 0) {
            snprintf(err, errsz, "write: %s%s", strerror(errno),
                     errno == ENOSPC ? " (drive full)" : "");
            rc = -1;
            break;
        }
        total += (uint64_t)r;
        add_work((uint64_t)r);
    }

    if (rc == 0 && fsync(out) != 0) {
        snprintf(err, errsz, "fsync: %s", strerror(errno));
        rc = -1;
    }
    if (close(out) != 0 && rc == 0) {
        snprintf(err, errsz, "close: %s", strerror(errno));
        rc = -1;
    }
    close(in);

    if (rc == 0) {
        sha256_final(&ctx, sha);
        *out_size = total;
    }
    return rc;
}

/* Re-reads dst and compares size + SHA-256.
 * Returns 0 match, 1 mismatch, -1 I/O error, -2 cancelled. */
static int verify_file(uint8_t *buf, const char *dst, uint64_t size,
                       const uint8_t sha[32], char *err, size_t errsz)
{
    int in = open(dst, O_RDONLY);
    if (in < 0) {
        snprintf(err, errsz, "open for verify: %s", strerror(errno));
        return -1;
    }
    sha256_ctx ctx;
    sha256_init(&ctx);
    uint64_t total = 0;
    int rc = 0;
    for (;;) {
        if (G.cancel) {
            rc = -2;
            break;
        }
        ssize_t r = read(in, buf, SR_COPY_BUF);
        if (r < 0) {
            if (errno == EINTR)
                continue;
            snprintf(err, errsz, "verify read: %s", strerror(errno));
            rc = -1;
            break;
        }
        if (r == 0)
            break;
        sha256_update(&ctx, buf, (size_t)r);
        total += (uint64_t)r;
        add_work((uint64_t)r);
    }
    close(in);
    if (rc != 0)
        return rc;

    uint8_t got[32];
    sha256_final(&ctx, got);
    if (total != size) {
        snprintf(err, errsz, "size mismatch: wrote %llu, read back %llu",
                 (unsigned long long)size, (unsigned long long)total);
        return 1;
    }
    if (memcmp(got, sha, 32) != 0) {
        snprintf(err, errsz, "SHA-256 mismatch");
        return 1;
    }
    return 0;
}

static void add_result(const title_t *t, const char *status, const char *dest,
                       uint64_t files, uint64_t bytes, uint64_t mism, const char *detail)
{
    pthread_mutex_lock(&G.lock);
    if (G.nres < RIP_MAX_JOB) {
        result_t *r = &G.results[G.nres++];
        memset(r, 0, sizeof(*r));
        snprintf(r->id, sizeof(r->id), "%s", t->id);
        snprintf(r->name, sizeof(r->name), "%s", t->name);
        snprintf(r->status, sizeof(r->status), "%s", status);
        snprintf(r->dest, sizeof(r->dest), "%s", dest ? dest : "");
        snprintf(r->detail, sizeof(r->detail), "%s", detail ? detail : "");
        r->files = files;
        r->bytes = bytes;
        r->mismatches = mism;
    }
    pthread_mutex_unlock(&G.lock);
}

/* ------------------------------------------------------------------------ */
/* One title                                                                */
/* ------------------------------------------------------------------------ */

/* Returns 0 normally, -2 if the user cancelled (stop the whole job). */
/* Hashes a whole file. Returns 0, -1 I/O error (msg in err), -2 cancelled. */
static int hash_file(uint8_t *buf, const char *path, uint64_t *out_size,
                     uint8_t sha[32], char *err, size_t errsz)
{
    int in = open(path, O_RDONLY);
    if (in < 0) {
        snprintf(err, errsz, "open %s: %s", path, strerror(errno));
        return -1;
    }
    sha256_ctx ctx;
    sha256_init(&ctx);
    uint64_t total = 0;
    int rc = 0;
    for (;;) {
        if (G.cancel) {
            rc = -2;
            break;
        }
        ssize_t r = read(in, buf, SR_COPY_BUF);
        if (r < 0) {
            if (errno == EINTR)
                continue;
            snprintf(err, errsz, "read %s: %s", path, strerror(errno));
            rc = -1;
            break;
        }
        if (r == 0)
            break;
        sha256_update(&ctx, buf, (size_t)r);
        total += (uint64_t)r;
    }
    close(in);
    if (rc == 0) {
        sha256_final(&ctx, sha);
        *out_size = total;
    }
    return rc;
}

static int cmp_name_ptr(const void *a, const void *b)
{
    return strcmp(*(char *const *)a, *(char *const *)b);
}

/* Deletes files in the work folder that are not part of the source file
 * list (left over when the source changed between runs), so they cannot end
 * up in the finished dump. */
static void remove_strays(const char *partial, const flist_t *list)
{
    char **names = malloc((list->n ? list->n : 1) * sizeof(char *));
    if (!names)
        return;
    size_t n = 0;
    for (size_t i = 0; i < list->n; i++)
        if (!list->v[i].is_dir)
            names[n++] = list->v[i].drel;
    qsort(names, n, sizeof(char *), cmp_name_ptr);

    flist_t have;
    memset(&have, 0, sizeof(have));
    if (collect(partial, "", &have, 0) == 0) {
        for (size_t i = 0; i < have.n; i++) {
            if (have.v[i].is_dir)
                continue;
            if (n && bsearch(&have.v[i].rel, names, n, sizeof(char *), cmp_name_ptr))
                continue;
            char p[SR_PATH_MAX];
            snprintf(p, sizeof(p), "%s/%s", partial, have.v[i].rel);
            rlog("removing leftover %s", have.v[i].rel);
            unlink(p);
        }
    }
    flist_free(&have);
    free(names);
}

static int rip_title(uint8_t *buf, const title_t *t)
{
    char safe_id[32];
    snprintf(safe_id, sizeof(safe_id), "%s", t->id);
    sanitize_exfat_path(safe_id);
    for (char *p = safe_id; *p; p++)
        if (*p == '/')
            *p = '_';

    /* See the layout comment in config.h. Work happens in ShadowRipper/work/
     * so ShadowMountPlus never mounts a half-copied game; the finished folder
     * is renamed into homebrew/ (same filesystem, so the move is atomic). */
    int is_pkg = t->kind == TK_PKGFILE;
    char base[SR_PATH_MAX], partial[SR_PATH_MAX], final[SR_PATH_MAX], manifest[SR_PATH_MAX];
    char final_parent[SR_PATH_MAX], manifest_dir[SR_PATH_MAX];
    snprintf(base, sizeof(base), "%s/%s", G.volume, SR_OUT_DIR);
    snprintf(partial, sizeof(partial), "%s/work/%s%s", base, is_pkg ? "pkg-" : "", safe_id);
    snprintf(manifest_dir, sizeof(manifest_dir), "%s/manifests", base);
    if (t->kind == TK_DISC) {
        /* A disc is dumped exactly as the console exposes it (bd/, app/...),
         * which is the tree a disc image/burn needs - not a mountable game
         * folder, so it does not go into homebrew/. */
        snprintf(partial, sizeof(partial), "%s/work/disc-%s", base, safe_id);
        snprintf(final_parent, sizeof(final_parent), "%s/%s", base, SR_DISCS_DIR);
        snprintf(manifest, sizeof(manifest), "%s/%s.disc.sha256", manifest_dir, safe_id);
    } else if (is_pkg) {
        snprintf(final_parent, sizeof(final_parent), "%s/pkg", base);
        snprintf(manifest, sizeof(manifest), "%s/%s.pkg.sha256", manifest_dir, safe_id);
    } else {
        snprintf(final_parent, sizeof(final_parent), "%s/%s", G.volume, SR_GAMES_DIR);
        snprintf(manifest, sizeof(manifest), "%s/%s.sha256", manifest_dir, safe_id);
    }
    snprintf(final, sizeof(final), "%s/%s", final_parent, safe_id);

    set_state(ST_PREPARE);
    rlog("== %s (%s) [%s] from %s", t->id, t->name, title_kind_str(t->kind), t->src);

    if (!t->ready) {
        rlog("skipped %s: %s", t->id, t->note);
        add_result(t, "skipped", NULL, 0, 0, 0, t->note);
        add_work(t->bytes * (G.verify ? 2 : 1));
        return 0;
    }
    if (path_is_dir(final)) {
        rlog("skipped %s: %s already exists", t->id, final);
        add_result(t, "skipped", final, 0, 0, 0,
                   "Destination already exists - delete or rename it first");
        add_work(t->bytes * (G.verify ? 2 : 1));
        return 0;
    }

    /* Build the file list. A raw PKG is a one-entry list rooted at its dir. */
    flist_t list;
    memset(&list, 0, sizeof(list));
    char root[SR_PATH_MAX];
    int crc;
    if (t->kind == TK_PKGFILE) {
        snprintf(root, sizeof(root), "%s", t->src);
        char *slash = strrchr(root, '/');
        if (slash)
            *slash = 0;
        struct stat st;
        crc = stat(t->src, &st) == 0
                  ? flist_add(&list, strrchr(t->src, '/') ? strrchr(t->src, '/') + 1 : t->src,
                              (uint64_t)st.st_size, 0)
                  : -1;
    } else {
        snprintf(root, sizeof(root), "%s", t->src);
        crc = collect(root, "", &list, 0);
    }
    if (crc != 0) {
        add_result(t, "failed", NULL, 0, 0, 0, "Could not read the source file list");
        flist_free(&list);
        return 0;
    }

    uint64_t nfiles = 0, nbytes = 0;
    for (size_t i = 0; i < list.n; i++)
        if (!list.v[i].is_dir) {
            nfiles++;
            nbytes += list.v[i].size;
        }
    rlog("%llu files, %llu bytes (%llu non-regular skipped)",
         (unsigned long long)nfiles, (unsigned long long)nbytes,
         (unsigned long long)list.skipped);

    /* Keep the overall progress total honest if the tree changed since scan. */
    pthread_mutex_lock(&G.lock);
    uint64_t mult = G.verify ? 2 : 1;
    G.work_total = G.work_total - t->bytes * mult + nbytes * mult;
    pthread_mutex_unlock(&G.lock);

    /* Keep the work folder of an earlier cancelled or failed run. Files there
     * are reused only after their bytes are checked against the source. */
    const char *mk_fail = NULL;
    if (mkdir_p(partial, 0777) != 0)
        mk_fail = partial;
    else if (mkdir_p(manifest_dir, 0777) != 0)
        mk_fail = manifest_dir;
    else if (mkdir_p(final_parent, 0777) != 0)
        mk_fail = final_parent;
    if (mk_fail) {
        char d[200];
        snprintf(d, sizeof(d), "Cannot create %s: %s", mk_fail, strerror(errno));
        add_result(t, "failed", NULL, 0, 0, 0, d);
        flist_free(&list);
        return 0;
    }

    char err[200] = {0};
    char src[SR_PATH_MAX], dst[SR_PATH_MAX];
    int failed = 0, cancelled = 0;
    uint64_t done = 0;

    /* ---- copy ---- */
    set_state(ST_COPY);
    for (size_t i = 0; i < list.n && !failed && !cancelled; i++) {
        fent_t *e = &list.v[i];
        snprintf(dst, sizeof(dst), "%s/%s", partial, e->drel);
        if (e->is_dir) {
            if (mkdir_p(dst, 0777) != 0) {
                snprintf(err, sizeof(err), "mkdir %s: %s", e->drel, strerror(errno));
                failed = 1;
            }
            continue;
        }
        snprintf(src, sizeof(src), "%s/%s", root, e->rel);
        set_cur_file(e->rel, done, nfiles);

        /* Resume: a file already in the work folder with the source's size is
         * reused only if its bytes match the source, so a partly written or
         * damaged file is copied again. */
        struct stat dst_st;
        if (stat(dst, &dst_st) == 0 && S_ISREG(dst_st.st_mode) &&
            (uint64_t)dst_st.st_size == e->size) {
            uint8_t sha_src[32], sha_dst[32];
            uint64_t n_src = 0, n_dst = 0;
            int r1 = hash_file(buf, src, &n_src, sha_src, err, sizeof(err));
            int r2 = r1 == 0 ? hash_file(buf, dst, &n_dst, sha_dst, err, sizeof(err)) : r1;
            if (r1 == -2 || r2 == -2) {
                cancelled = 1;
                break;
            }
            if (r1 == 0 && r2 == 0 && n_src == n_dst && !memcmp(sha_src, sha_dst, 32)) {
                memcpy(e->sha, sha_src, 32);
                e->size = n_src;
                add_work(n_src);
                rlog("resumed %s (already complete)", e->rel);
                done++;
                continue;
            }
        }

        uint64_t got = 0;
        int rc = copy_file(buf, src, dst, &got, e->sha, err, sizeof(err));
        if (rc == -2) {
            cancelled = 1;
        } else if (rc != 0) {
            rlog("copy failed %s: %s", e->rel, err);
            failed = 1;
        } else {
            if (got != e->size)
                rlog("note: %s changed size during copy (%llu -> %llu)", e->rel,
                     (unsigned long long)e->size, (unsigned long long)got);
            e->size = got;
            done++;
        }
    }

    if (!failed && !cancelled)
        remove_strays(partial, &list);

    /* ---- verify ---- */
    uint64_t mismatches = 0;
    if (!failed && !cancelled && G.verify) {
        set_state(ST_VERIFY);
        done = 0;
        for (size_t i = 0; i < list.n && !cancelled && !failed; i++) {
            fent_t *e = &list.v[i];
            if (e->is_dir)
                continue;
            snprintf(dst, sizeof(dst), "%s/%s", partial, e->drel);
            set_cur_file(e->rel, done, nfiles);
            int rc = verify_file(buf, dst, e->size, e->sha, err, sizeof(err));
            if (rc == 1) {
                /* One retry: copy again, then verify again. */
                rlog("verify mismatch %s (%s) - recopying", e->rel, err);
                snprintf(src, sizeof(src), "%s/%s", root, e->rel);
                uint64_t got = 0;
                int c = copy_file(buf, src, dst, &got, e->sha, err, sizeof(err));
                if (c == -2) {
                    cancelled = 1;
                    break;
                }
                e->size = got;
                rc = c == 0 ? verify_file(buf, dst, e->size, e->sha, err, sizeof(err)) : -1;
                if (rc == 1 || rc == -1) {
                    rlog("VERIFY FAILED %s: %s", e->rel, err);
                    mismatches++;
                    rc = 0; /* keep checking the remaining files */
                }
            }
            if (rc == -2)
                cancelled = 1;
            else if (rc == -1) {
                rlog("verify error %s: %s", e->rel, err);
                failed = 1;
            } else
                done++;
        }
    }

    /* ---- manifest (sha256sum -c format, paths relative to the dump) ---- */
    if (!failed && !cancelled) {
        FILE *mf = fopen(manifest, "w");
        if (mf) {
            for (size_t i = 0; i < list.n; i++) {
                if (list.v[i].is_dir)
                    continue;
                char hex[65];
                sha256_hex(list.v[i].sha, hex);
                fprintf(mf, "%s  %s\n", hex, list.v[i].drel);
            }
            fflush(mf);
            fsync(fileno(mf));
            fclose(mf);
        } else {
            rlog("warning: could not write manifest %s: %s", manifest, strerror(errno));
        }
    }

    /* ---- finalise ---- */
    if (cancelled) {
        rlog("cancelled during %s; partial data left in %s", t->id, partial);
        add_result(t, "cancelled", partial, done, 0, mismatches, "Cancelled by user");
        flist_free(&list);
        return -2;
    }
    if (failed) {
        add_result(t, "failed", partial, done, 0, mismatches, err);
        notify("%s: dump FAILED for %s\n%s", SR_NAME, t->id, err);
    } else if (mismatches) {
        char d[200];
        snprintf(d, sizeof(d), "%llu file(s) failed verification - see %s",
                 (unsigned long long)mismatches, partial);
        add_result(t, "failed", partial, nfiles, nbytes, mismatches, d);
        notify("%s: %s has %llu corrupt file(s)", SR_NAME, t->id,
               (unsigned long long)mismatches);
    } else if (rename(partial, final) != 0) {
        char d[200];
        snprintf(d, sizeof(d), "Copied, but rename to %s failed: %s", final, strerror(errno));
        add_result(t, "failed", partial, nfiles, nbytes, 0, d);
    } else {
        const char *st = G.verify ? "verified" : "copied";
        add_result(t, st, final, nfiles, nbytes, 0,
                   G.verify ? "All files match their SHA-256" : "Not verified");
        rlog("%s -> %s (%s)", t->id, final, st);
        notify("%s: %s %s\n%s", SR_NAME, t->id, st, t->name);
    }
    flist_free(&list);
    return 0;
}

/* ------------------------------------------------------------------------ */
/* Worker thread                                                            */
/* ------------------------------------------------------------------------ */

static void *worker(void *arg)
{
    (void)arg;
    uint8_t *buf = malloc(SR_COPY_BUF);
    int cancelled = 0;

    if (!buf) {
        rlog("out of memory");
    } else {
        char base[SR_PATH_MAX];
        snprintf(base, sizeof(base), "%s/%s", G.volume, SR_OUT_DIR);
        if (mkdir_p(base, 0777) != 0) {
            rlog("cannot create %s: %s", base, strerror(errno));
        } else {
            for (int i = 0; i < G.njobs; i++) {
                pthread_mutex_lock(&G.lock);
                G.cur = i;
                pthread_mutex_unlock(&G.lock);
                if (rip_title(buf, &G.jobs[i]) == -2) {
                    cancelled = 1;
                    break;
                }
            }
        }
    }
    free(buf);

    int ok = 0, bad = 0;
    pthread_mutex_lock(&G.lock);
    for (int i = 0; i < G.nres; i++) {
        if (!strcmp(G.results[i].status, "verified") || !strcmp(G.results[i].status, "copied"))
            ok++;
        else
            bad++;
    }
    G.state = cancelled ? ST_CANCELLED : ST_DONE;
    G.t_end = now_ms();
    G.cur_file[0] = 0;
    G.busy = 0;
    pthread_mutex_unlock(&G.lock);

    rlog("job finished: %d ok, %d not ok%s", ok, bad, cancelled ? " (cancelled)" : "");
    notify("%s finished: %d ok, %d failed/skipped%s", SR_NAME, ok, bad,
           cancelled ? " (cancelled)" : "");
    return NULL;
}

/* ------------------------------------------------------------------------ */
/* Public API                                                               */
/* ------------------------------------------------------------------------ */

int ripper_busy(void)
{
    pthread_mutex_lock(&G.lock);
    int b = G.busy;
    pthread_mutex_unlock(&G.lock);
    return b;
}

void ripper_cancel(void)
{
    G.cancel = 1;
}

int ripper_start(const int *idx, int n, const char *volume, int verify,
                 char *err, size_t errsz)
{
    if (n <= 0) {
        snprintf(err, errsz, "Nothing selected");
        return -1;
    }
    if (n > RIP_MAX_JOB) {
        snprintf(err, errsz, "Too many titles selected (max %d)", RIP_MAX_JOB);
        return -1;
    }

    /* The destination must be one of the drives we detected - never an
     * arbitrary path supplied by the client. */
    volume_t vol;
    if (storage_get(volume, &vol) != 0) {
        snprintf(err, errsz, "Drive %s is not connected", volume);
        return -1;
    }
    if (!vol.exfat) {
        snprintf(err, errsz, "%s is %s - format the drive as exFAT", vol.path, vol.fstype);
        return -1;
    }
    if (vol.readonly) {
        snprintf(err, errsz, "%s is mounted read-only", vol.path);
        return -1;
    }

    title_t jobs[RIP_MAX_JOB];
    uint64_t need = 0;
    for (int i = 0; i < n; i++) {
        if (titles_get(idx[i], &jobs[i]) != 0) {
            snprintf(err, errsz, "Unknown title index %d - rescan and try again", idx[i]);
            return -1;
        }
        for (int j = 0; j < i; j++) {
            if (!strcmp(jobs[j].src, jobs[i].src)) {
                snprintf(err, errsz, "%s selected twice", jobs[i].id);
                return -1;
            }
        }
        if (jobs[i].ready)
            need += jobs[i].bytes;
    }
    if (need + SR_FREE_MARGIN > vol.avail) {
        char a[32], b[32];
        fmt_bytes(need, a, sizeof(a));
        fmt_bytes(vol.avail, b, sizeof(b));
        snprintf(err, errsz, "Not enough space: need %s, %s free", a, b);
        return -1;
    }

    pthread_mutex_lock(&G.lock);
    if (G.busy) {
        pthread_mutex_unlock(&G.lock);
        snprintf(err, errsz, "A dump is already running");
        return -1;
    }
    G.busy = 1;
    G.job++;
    G.cancel = 0;
    G.state = ST_PREPARE;
    memcpy(G.jobs, jobs, sizeof(title_t) * (size_t)n);
    memcpy(G.job_idx, idx, sizeof(int) * (size_t)n);
    G.njobs = n;
    snprintf(G.volume, sizeof(G.volume), "%s", vol.path);
    G.verify = verify ? 1 : 0;
    G.cur = 0;
    G.cur_file[0] = 0;
    G.files_done = G.files_total = 0;
    G.work_done = 0;
    G.work_total = 0;
    for (int i = 0; i < n; i++)
        G.work_total += jobs[i].bytes * (G.verify ? 2 : 1);
    G.t_start = now_ms();
    G.t_end = 0;
    G.nres = 0;
    G.log_head = G.log_count = 0;
    pthread_mutex_unlock(&G.lock);

    pthread_t th;
    pthread_attr_t attr;
    pthread_attr_init(&attr);
    pthread_attr_setdetachstate(&attr, PTHREAD_CREATE_DETACHED);
    pthread_attr_setstacksize(&attr, 512 * 1024);
    int rc = pthread_create(&th, &attr, worker, NULL);
    pthread_attr_destroy(&attr);
    if (rc != 0) {
        pthread_mutex_lock(&G.lock);
        G.busy = 0;
        G.state = ST_IDLE;
        pthread_mutex_unlock(&G.lock);
        snprintf(err, errsz, "pthread_create failed: %s", strerror(rc));
        return -1;
    }
    notify("%s: dumping %d title(s) to %s", SR_NAME, n, vol.path);
    return 0;
}

void ripper_status_json(sb_t *o)
{
    pthread_mutex_lock(&G.lock);

    uint64_t end = G.t_end ? G.t_end : now_ms();
    uint64_t elapsed = G.t_start ? end - G.t_start : 0;
    double pct = G.work_total ? (double)G.work_done * 100.0 / (double)G.work_total : 0.0;
    if (pct > 100.0)
        pct = 100.0;
    if (G.state == ST_DONE)
        pct = 100.0;
    double speed = elapsed ? (double)G.work_done / ((double)elapsed / 1000.0) : 0.0;
    uint64_t eta = (speed > 1.0 && G.work_total > G.work_done)
                       ? (uint64_t)((double)(G.work_total - G.work_done) / speed)
                       : 0;

    sb_puts(o, "{\"state\":");
    sb_json_str(o, state_str(G.state));
    sb_printf(o, ",\"busy\":%d,\"verify\":%d,\"volume\":", G.busy, G.verify);
    sb_json_str(o, G.volume);
    sb_printf(o, ",\"job\":%d,\"title_index\":%d,\"title_count\":%d", G.job, G.cur, G.njobs);
    sb_printf(o, ",\"cur_idx\":%d", G.njobs ? G.job_idx[G.cur] : -1);
    sb_puts(o, ",\"title_id\":");
    sb_json_str(o, G.njobs ? G.jobs[G.cur].id : "");
    sb_puts(o, ",\"title_name\":");
    sb_json_str(o, G.njobs ? G.jobs[G.cur].name : "");
    sb_puts(o, ",\"file\":");
    sb_json_str(o, G.cur_file);
    sb_printf(o, ",\"files_done\":%llu,\"files_total\":%llu",
              (unsigned long long)G.files_done, (unsigned long long)G.files_total);
    sb_printf(o, ",\"work_done\":%llu,\"work_total\":%llu,\"pct\":%.2f",
              (unsigned long long)G.work_done, (unsigned long long)G.work_total, pct);
    sb_printf(o, ",\"elapsed_s\":%llu,\"speed_bps\":%.0f,\"eta_s\":%llu",
              (unsigned long long)(elapsed / 1000), speed, (unsigned long long)eta);

    sb_puts(o, ",\"results\":[");
    for (int i = 0; i < G.nres; i++) {
        result_t *r = &G.results[i];
        if (i)
            sb_putc(o, ',');
        sb_puts(o, "{\"id\":");
        sb_json_str(o, r->id);
        sb_puts(o, ",\"name\":");
        sb_json_str(o, r->name);
        sb_puts(o, ",\"status\":");
        sb_json_str(o, r->status);
        sb_puts(o, ",\"detail\":");
        sb_json_str(o, r->detail);
        sb_puts(o, ",\"dest\":");
        sb_json_str(o, r->dest);
        sb_printf(o, ",\"files\":%llu,\"bytes\":%llu,\"mismatches\":%llu}",
                  (unsigned long long)r->files, (unsigned long long)r->bytes,
                  (unsigned long long)r->mismatches);
    }
    sb_puts(o, "],\"log\":[");
    int start = (G.log_head - G.log_count + LOG_LINES) % LOG_LINES;
    for (int i = 0; i < G.log_count; i++) {
        if (i)
            sb_putc(o, ',');
        sb_json_str(o, G.log[(start + i) % LOG_LINES]);
    }
    sb_puts(o, "]}");

    pthread_mutex_unlock(&G.lock);
}
