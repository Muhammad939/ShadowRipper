/*
 * titles.c - scans the console for installed titles, game folders and PKGs.
 */
#include "titles.h"
#include "util.h"

#include <ctype.h>
#include <dirent.h>
#include <fcntl.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

static title_t         g_titles[SR_MAX_TITLES];
static int             g_count;
static pthread_mutex_t g_lock = PTHREAD_MUTEX_INITIALIZER;

const char *title_kind_str(title_kind_t k)
{
    switch (k) {
    case TK_INSTALLED: return "installed";
    case TK_FOLDER:    return "folder";
    case TK_PKGFILE:   return "pkg";
    case TK_DISC:      return "disc";
    }
    return "?";
}

/* PPSA12345 / CUSA12345 style ids. */
static int is_title_id(const char *s)
{
    if (strlen(s) != 9)
        return 0;
    for (int i = 0; i < 4; i++)
        if (!isupper((unsigned char)s[i]))
            return 0;
    for (int i = 4; i < 9; i++)
        if (!isdigit((unsigned char)s[i]))
            return 0;
    return 1;
}

static void tree_size_rec(const char *path, uint64_t *bytes, uint64_t *files, int depth)
{
    if (depth > 64)
        return;
    DIR *d = opendir(path);
    if (!d)
        return;
    struct dirent *e;
    char child[SR_PATH_MAX];
    while ((e = readdir(d)) != NULL) {
        if (!strcmp(e->d_name, ".") || !strcmp(e->d_name, ".."))
            continue;
        if (snprintf(child, sizeof(child), "%s/%s", path, e->d_name) >= (int)sizeof(child))
            continue;
        struct stat st;
        if (lstat(child, &st) != 0)
            continue;
        if (S_ISDIR(st.st_mode)) {
            tree_size_rec(child, bytes, files, depth + 1);
        } else if (S_ISREG(st.st_mode)) {
            *bytes += (uint64_t)st.st_size;
            *files += 1;
        }
    }
    closedir(d);
}

void tree_size(const char *path, uint64_t *bytes, uint64_t *files)
{
    *bytes = 0;
    *files = 0;
    tree_size_rec(path, bytes, files, 0);
}

/* Fills name/version/content_id from the first param.json that exists. */
static void load_meta(title_t *t, const char *const *candidates, int n)
{
    for (int i = 0; i < n; i++) {
        if (!candidates[i])
            continue;
        char *js = read_small_file(candidates[i], 256 * 1024, NULL);
        if (!js)
            continue;
        json_find_str(js, "titleName", t->name, sizeof(t->name));
        json_find_str(js, "contentVersion", t->version, sizeof(t->version));
        json_find_str(js, "contentId", t->content_id, sizeof(t->content_id));
        free(js);
        if (t->name[0])
            return;
    }
}

/* A mounted game root always has sce_sys/param.json (PS5) or
 * sce_sys/param.sfo (PS4 backwards-compat titles) and an eboot.bin. */
static int looks_like_game_root(const char *dir)
{
    char p[SR_PATH_MAX];
    snprintf(p, sizeof(p), "%s/sce_sys/param.json", dir);
    if (path_is_file(p))
        return 1;
    snprintf(p, sizeof(p), "%s/sce_sys/param.sfo", dir);
    if (path_is_file(p))
        return 1;
    snprintf(p, sizeof(p), "%s/eboot.bin", dir);
    return path_is_file(p);
}

static title_t *new_title(title_t *arr, int *n)
{
    if (*n >= SR_MAX_TITLES)
        return NULL;
    title_t *t = &arr[(*n)++];
    memset(t, 0, sizeof(*t));
    return t;
}

/* First existing file among candidates becomes the cover art. */
static void find_icon(title_t *t, const char *const *cands, int n)
{
    for (int i = 0; i < n; i++) {
        if (cands[i] && path_is_file(cands[i])) {
            snprintf(t->icon, sizeof(t->icon), "%s", cands[i]);
            return;
        }
    }
}

/* ---- game disc ----------------------------------------------------------- */

/* Non-empty directory = something is mounted/readable there. */
static int dir_has_entries(const char *path)
{
    DIR *d = opendir(path);
    if (!d)
        return 0;
    struct dirent *e;
    int found = 0;
    while ((e = readdir(d)) != NULL) {
        if (strcmp(e->d_name, ".") && strcmp(e->d_name, "..")) {
            found = 1;
            break;
        }
    }
    closedir(d);
    return found;
}

/* Title id of a PS5 game disc. Order follows what existing PS5 disc tools
 * do: contentId in bd/param.json (id = bytes 7..15 of e.g.
 * UP0000-PPSA01234_00-NAME), else the first 9-char directory under app/. */
static int disc_title_id(const char *root, char *id, size_t idsz)
{
    char p[SR_PATH_MAX], cid[96];
    snprintf(p, sizeof(p), "%s/bd/param.json", root);
    char *js = read_small_file(p, 256 * 1024, NULL);
    if (js) {
        int ok = json_find_str(js, "contentId", cid, sizeof(cid)) && strlen(cid) >= 16;
        free(js);
        if (ok) {
            char cand[10];
            memcpy(cand, cid + 7, 9);
            cand[9] = 0;
            if (is_title_id(cand)) {
                snprintf(id, idsz, "%s", cand);
                return 1;
            }
        }
    }
    snprintf(p, sizeof(p), "%s/app", root);
    DIR *d = opendir(p);
    if (d) {
        struct dirent *e;
        while ((e = readdir(d)) != NULL) {
            if (is_title_id(e->d_name)) {
                snprintf(id, idsz, "%s", e->d_name);
                closedir(d);
                return 1;
            }
        }
        closedir(d);
    }
    return 0;
}

int titles_disc_probe(char *id, size_t idsz)
{
    const char *root = cfg_str("SR_DISC_ROOT", SR_DISC_ROOT_DEFAULT);
    if (!dir_has_entries(root))
        return 0;
    if (!disc_title_id(root, id, idsz))
        snprintf(id, idsz, "DISC");
    return 1;
}

static void scan_disc(title_t *arr, int *n)
{
    const char *root = cfg_str("SR_DISC_ROOT", SR_DISC_ROOT_DEFAULT);
    char id[32];
    if (!titles_disc_probe(id, sizeof(id)))
        return;
    title_t *t = new_title(arr, n);
    if (!t)
        return;
    t->kind = TK_DISC;
    t->ready = 1;
    snprintf(t->id, sizeof(t->id), "%s", id);
    snprintf(t->src, sizeof(t->src), "%s", root);

    char m1[SR_PATH_MAX], m2[SR_PATH_MAX], i1[SR_PATH_MAX], i2[SR_PATH_MAX];
    snprintf(m1, sizeof(m1), "%s/app/%s/sce_sys/param.json", root, id);
    snprintf(m2, sizeof(m2), "%s/bd/param.json", root);
    const char *cands[] = {m1, m2};
    load_meta(t, cands, 2);
    if (!t->name[0])
        snprintf(t->name, sizeof(t->name), "Game disc %s", id);
    snprintf(i1, sizeof(i1), "%s/app/%s/sce_sys/icon0.png", root, id);
    snprintf(i2, sizeof(i2), "%s/bd/icon0.png", root);
    const char *icons[] = {i1, i2};
    find_icon(t, icons, 2);
    snprintf(t->note, sizeof(t->note), "Disc in the PS5 drive (%s)", root);
    tree_size(root, &t->bytes, &t->files);
}

/* ---- installed titles ---------------------------------------------------- */

static void scan_installed(title_t *arr, int *n)
{
    const char *app_root  = cfg_str("SR_APP_ROOT", SR_APP_ROOT_DEFAULT);
    const char *pfs_root  = cfg_str("SR_PFS_ROOT", SR_PFS_ROOT_DEFAULT);
    const char *meta_root = cfg_str("SR_META_ROOT", SR_META_ROOT_DEFAULT);

    DIR *d = opendir(app_root);
    if (!d) {
        printf("[titles] cannot open %s\n", app_root);
        return;
    }
    struct dirent *e;
    while ((e = readdir(d)) != NULL) {
        if (!is_title_id(e->d_name))
            continue;
        title_t *t = new_title(arr, n);
        if (!t)
            break;
        t->kind = TK_INSTALLED;
        snprintf(t->id, sizeof(t->id), "%s", e->d_name);

        /* The decrypted view of the game exists only while it is mounted. */
        char pfs[SR_PATH_MAX];
        snprintf(pfs, sizeof(pfs), "%s/%s-app0", pfs_root, t->id);
        if (looks_like_game_root(pfs)) {
            snprintf(t->src, sizeof(t->src), "%s", pfs);
            t->ready = 1;
        } else {
            /* Some FPKG setups install as a plain folder in /user/app. */
            char app[SR_PATH_MAX];
            snprintf(app, sizeof(app), "%s/%s", app_root, t->id);
            if (looks_like_game_root(app)) {
                snprintf(t->src, sizeof(t->src), "%s", app);
                t->ready = 1;
            } else {
                snprintf(t->src, sizeof(t->src), "%s", pfs);
                snprintf(t->note, sizeof(t->note),
                         "Start the game, return to the home screen, then Rescan.");
            }
        }

        char m1[SR_PATH_MAX], m2[SR_PATH_MAX], m3[SR_PATH_MAX];
        snprintf(m1, sizeof(m1), "%s/sce_sys/param.json", t->src);
        snprintf(m2, sizeof(m2), "%s/%s/param.json", meta_root, t->id);
        snprintf(m3, sizeof(m3), "%s/%s/sce_sys/param.json", app_root, t->id);
        const char *cands[] = {m1, m2, m3};
        load_meta(t, cands, 3);
        if (!t->name[0])
            snprintf(t->name, sizeof(t->name), "%s", t->id);

        char i1[SR_PATH_MAX], i2[SR_PATH_MAX], i3[SR_PATH_MAX];
        snprintf(i1, sizeof(i1), "%s/sce_sys/icon0.png", t->src);
        snprintf(i2, sizeof(i2), "%s/%s/icon0.png", meta_root, t->id);
        snprintf(i3, sizeof(i3), "%s/%s/sce_sys/icon0.png", app_root, t->id);
        const char *icons[] = {i1, i2, i3};
        find_icon(t, icons, 3);

        if (t->ready)
            tree_size(t->src, &t->bytes, &t->files);
    }
    closedir(d);
}

/* ---- extracted folders and raw PKG files --------------------------------- */

static int ends_with_pkg(const char *s)
{
    size_t n = strlen(s);
    return n > 4 && strcasecmp(s + n - 4, ".pkg") == 0;
}

static void scan_extra_root(const char *root, title_t *arr, int *n)
{
    DIR *d = opendir(root);
    if (!d)
        return;
    struct dirent *e;
    char p[SR_PATH_MAX];
    while ((e = readdir(d)) != NULL) {
        if (e->d_name[0] == '.')
            continue;
        if (snprintf(p, sizeof(p), "%s/%s", root, e->d_name) >= (int)sizeof(p))
            continue;
        struct stat st;
        if (stat(p, &st) != 0)
            continue;

        if (S_ISDIR(st.st_mode) && looks_like_game_root(p)) {
            title_t *t = new_title(arr, n);
            if (!t)
                break;
            t->kind = TK_FOLDER;
            t->ready = 1;
            snprintf(t->src, sizeof(t->src), "%s", p);
            char m1[SR_PATH_MAX];
            snprintf(m1, sizeof(m1), "%s/sce_sys/param.json", p);
            const char *cands[] = {m1};
            load_meta(t, cands, 1);
            /* Prefer the real title id from param.json, else the folder name. */
            char *js = read_small_file(m1, 256 * 1024, NULL);
            if (!js || !json_find_str(js, "titleId", t->id, sizeof(t->id)))
                snprintf(t->id, sizeof(t->id), "%.31s", e->d_name);
            free(js);
            if (!t->name[0])
                snprintf(t->name, sizeof(t->name), "%s", e->d_name);
            snprintf(t->note, sizeof(t->note), "Folder in %s", root);
            char ic[SR_PATH_MAX];
            snprintf(ic, sizeof(ic), "%s/sce_sys/icon0.png", p);
            const char *icons[] = {ic};
            find_icon(t, icons, 1);
            tree_size(p, &t->bytes, &t->files);
        } else if (S_ISREG(st.st_mode) && ends_with_pkg(e->d_name)) {
            title_t *t = new_title(arr, n);
            if (!t)
                break;
            t->kind = TK_PKGFILE;
            t->ready = 1;
            snprintf(t->src, sizeof(t->src), "%s", p);
            snprintf(t->name, sizeof(t->name), "%s", e->d_name);
            /* id = file stem, used as the output folder name */
            snprintf(t->id, sizeof(t->id), "%.31s", e->d_name);
            char *dot = strrchr(t->id, '.');
            if (dot)
                *dot = 0;
            t->bytes = (uint64_t)st.st_size;
            t->files = 1;

            /* Record the header magic so the UI can show what it is.
             * Raw PKGs - retail or fake - are copied unchanged either way. */
            unsigned char mg[4] = {0};
            int fd = open(p, O_RDONLY);
            if (fd >= 0) {
                if (read(fd, mg, 4) == 4)
                    snprintf(t->pkg_magic, sizeof(t->pkg_magic), "%02x%02x%02x%02x",
                             mg[0], mg[1], mg[2], mg[3]);
                close(fd);
            }
            snprintf(t->note, sizeof(t->note), "PKG file in %s", root);
        }
    }
    closedir(d);
}

static void scan_extra(title_t *arr, int *n)
{
    char roots[2048];
    snprintf(roots, sizeof(roots), "%s", cfg_str("SR_EXTRA_ROOTS", SR_EXTRA_ROOTS_DEFAULT));
    char *save = NULL;
    for (char *r = strtok_r(roots, ":", &save); r; r = strtok_r(NULL, ":", &save))
        scan_extra_root(r, arr, n);
}

/* ---- public API ---------------------------------------------------------- */

int titles_scan(void)
{
    /* Scan into a private buffer so readers never see a half-built list. */
    title_t *tmp = calloc(SR_MAX_TITLES, sizeof(title_t));
    if (!tmp)
        return -1;
    int n = 0;
    scan_disc(tmp, &n); /* the disc always comes first: it is the main use */
    scan_installed(tmp, &n);
    scan_extra(tmp, &n);

    pthread_mutex_lock(&g_lock);
    memcpy(g_titles, tmp, sizeof(title_t) * (size_t)n);
    g_count = n;
    pthread_mutex_unlock(&g_lock);
    free(tmp);
    printf("[titles] found %d entries\n", n);
    return n;
}

static volatile int g_scanning;

static void *scan_thread(void *arg)
{
    (void)arg;
    titles_scan();
    g_scanning = 0;
    return NULL;
}

int titles_scanning(void) { return g_scanning; }

int titles_scan_async(void)
{
    pthread_mutex_lock(&g_lock);
    if (g_scanning) {
        pthread_mutex_unlock(&g_lock);
        return 1;
    }
    g_scanning = 1;
    pthread_mutex_unlock(&g_lock);

    pthread_t th;
    pthread_attr_t attr;
    pthread_attr_init(&attr);
    pthread_attr_setdetachstate(&attr, PTHREAD_CREATE_DETACHED);
    pthread_attr_setstacksize(&attr, 512 * 1024);
    int rc = pthread_create(&th, &attr, scan_thread, NULL);
    pthread_attr_destroy(&attr);
    if (rc != 0) {
        g_scanning = 0;
        return -1;
    }
    return 0;
}

int titles_count(void)
{
    pthread_mutex_lock(&g_lock);
    int n = g_count;
    pthread_mutex_unlock(&g_lock);
    return n;
}

int titles_get(int idx, title_t *out)
{
    int rc = -1;
    pthread_mutex_lock(&g_lock);
    if (idx >= 0 && idx < g_count) {
        *out = g_titles[idx];
        rc = 0;
    }
    pthread_mutex_unlock(&g_lock);
    return rc;
}
