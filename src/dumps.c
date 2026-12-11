/*
 * dumps.c - list and delete finished dumps on a drive (see dumps.h).
 *
 * Deleting is limited to the four kinds above. The name must be a single
 * path component, and the drive must be one that storage detection reports.
 */
#include "dumps.h"

#include <errno.h>
#include <fcntl.h>
#include <pthread.h>
#include <stdlib.h>
#include <dirent.h>
#include <stdio.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#include "config.h"
#include "sha256.h"
#include "ripper.h"
#include "storage.h"
#include "titles.h"

#define DUMP_MAX 512

/* Folder a kind lives in, for a drive path. */
static int kind_dir(const char *volume, const char *kind, char *out, size_t outsz)
{
    if (!strcmp(kind, "homebrew"))
        snprintf(out, outsz, "%s/%s", volume, SR_GAMES_DIR);
    else if (!strcmp(kind, "discs"))
        snprintf(out, outsz, "%s/%s/%s", volume, SR_OUT_DIR, SR_DISCS_DIR);
    else if (!strcmp(kind, "pkg"))
        snprintf(out, outsz, "%s/%s/pkg", volume, SR_OUT_DIR);
    else if (!strcmp(kind, "work"))
        snprintf(out, outsz, "%s/%s/work", volume, SR_OUT_DIR);
    else
        return -1;
    return 0;
}

/* A single path component: not empty, not hidden, no separators. */
static int name_ok(const char *name)
{
    if (!name[0] || name[0] == '.' || strchr(name, '/') || strchr(name, '\\'))
        return 0;
    return strlen(name) < 200;
}

static int volume_ok(const char *volume)
{
    volume_t v;
    return storage_get(volume, &v) == 0;
}

int dumps_list_json(const char *volume, sb_t *out)
{
    if (!volume_ok(volume))
        return -1;

    static const char *kinds[] = {"homebrew", "discs", "pkg", "work"};
    int count = 0;
    sb_puts(out, "[");
    for (size_t k = 0; k < sizeof(kinds) / sizeof(kinds[0]); k++) {
        char dir[SR_PATH_MAX];
        if (kind_dir(volume, kinds[k], dir, sizeof(dir)) != 0)
            continue;
        DIR *d = opendir(dir);
        if (!d)
            continue;
        struct dirent *e;
        while ((e = readdir(d)) != NULL && count < DUMP_MAX) {
            if (e->d_name[0] == '.')
                continue;
            char full[SR_PATH_MAX];
            snprintf(full, sizeof(full), "%s/%s", dir, e->d_name);
            struct stat st;
            if (lstat(full, &st) != 0 || S_ISLNK(st.st_mode))
                continue;
            int is_dir = S_ISDIR(st.st_mode);
            if (!is_dir)
                continue; /* every dump kind is a folder (a pkg dump is <stem>/<file>.pkg) */
            uint64_t bytes = 0, files = 0;
            tree_size(full, &bytes, &files);
            if (count)
                sb_putc(out, ',');
            sb_puts(out, "{\"kind\":");
            sb_json_str(out, kinds[k]);
            sb_puts(out, ",\"name\":");
            sb_json_str(out, e->d_name);
            sb_printf(out, ",\"bytes\":%llu,\"files\":%llu}",
                      (unsigned long long)bytes, (unsigned long long)files);
            count++;
        }
        closedir(d);
    }
    sb_putc(out, ']');
    return 0;
}

/* Removes a file or directory tree. Symlinks are removed, never followed. */
int dumps_delete(const char *volume, const char *kind, const char *name,
                 char *err, size_t errsz)
{
    char dir[SR_PATH_MAX];
    if (dumps_verify_busy()) {
        snprintf(err, errsz, "Wait for the running check to finish");
        return -1;
    }
    if (kind_dir(volume, kind, dir, sizeof(dir)) != 0) {
        snprintf(err, errsz, "Unknown kind");
        return -1;
    }
    if (!name_ok(name)) {
        snprintf(err, errsz, "Bad name");
        return -1;
    }
    if (!volume_ok(volume)) {
        snprintf(err, errsz, "Drive %s is not connected", volume);
        return -1;
    }

    char path[SR_PATH_MAX];
    snprintf(path, sizeof(path), "%s/%s", dir, name);
    struct stat st;
    if (lstat(path, &st) != 0) {
        snprintf(err, errsz, "Not found: %s", name);
        return -1;
    }
    if (S_ISLNK(st.st_mode)) {
        snprintf(err, errsz, "Refusing to delete a symlink");
        return -1;
    }
    if (!S_ISDIR(st.st_mode)) {
        snprintf(err, errsz, "Not a %s dump", kind);
        return -1;
    }
    tree_remove(path);

    /* The checksum manifest sits beside the dump, so it goes with it. */
    if (strcmp(kind, "work") != 0) {
        char man[SR_PATH_MAX];
        snprintf(man, sizeof(man), "%s/%s/manifests/%s%s", volume, SR_OUT_DIR, name,
                 !strcmp(kind, "discs") ? ".disc.sha256"
                 : !strcmp(kind, "pkg") ? ".pkg.sha256" : ".sha256");
        unlink(man);
    }
    return 0;
}

/* ---- verify a finished dump against its manifest ------------------------- */

static struct {
    pthread_mutex_t lock;
    int      running, have;   /* have: a result exists */
    char     kind[16], name[256], cur[SR_PATH_MAX];
    char     msg[200];
    uint64_t files, done, bad, missing, bytes_total, bytes_done;
    char     bad_names[10][160];
    int      nbad;
    int      ok;
    char     volume[256];
} V = { .lock = PTHREAD_MUTEX_INITIALIZER };

int dumps_verify_busy(void)
{
    pthread_mutex_lock(&V.lock);
    int r = V.running;
    pthread_mutex_unlock(&V.lock);
    return r;
}

static void manifest_path(const char *volume, const char *kind, const char *name,
                          char *out, size_t outsz)
{
    snprintf(out, outsz, "%s/%s/manifests/%s%s", volume, SR_OUT_DIR, name,
             !strcmp(kind, "discs") ? ".disc.sha256"
             : !strcmp(kind, "pkg") ? ".pkg.sha256" : ".sha256");
}

static int hex2(const char *h, uint8_t *out)
{
    for (int i = 0; i < 32; i++) {
        int v = 0;
        for (int k = 0; k < 2; k++) {
            char c = h[i * 2 + k];
            int d = c >= '0' && c <= '9' ? c - '0' : c >= 'a' && c <= 'f' ? c - 'a' + 10
                  : c >= 'A' && c <= 'F' ? c - 'A' + 10 : -1;
            if (d < 0)
                return -1;
            v = v * 16 + d;
        }
        out[i] = (uint8_t)v;
    }
    return 0;
}

static void *verify_thread(void *arg)
{
    (void)arg;
    char vol[256], kind[16], name[256], dir[SR_PATH_MAX], mp[SR_PATH_MAX];
    pthread_mutex_lock(&V.lock);
    snprintf(vol, sizeof(vol), "%s", V.volume);
    snprintf(kind, sizeof(kind), "%s", V.kind);
    snprintf(name, sizeof(name), "%s", V.name);
    pthread_mutex_unlock(&V.lock);

    char base[SR_PATH_MAX];
    kind_dir(vol, kind, base, sizeof(base));
    snprintf(dir, sizeof(dir), "%s/%s", base, name);
    manifest_path(vol, kind, name, mp, sizeof(mp));

    size_t mlen = 0;
    char *man = read_small_file(mp, 64u * 1024u * 1024u, &mlen);
    uint8_t *buf = malloc(1u << 20);
    if (!man || !buf) {
        pthread_mutex_lock(&V.lock);
        snprintf(V.msg, sizeof(V.msg), "Could not read the checksum manifest");
        V.running = 0;
        pthread_mutex_unlock(&V.lock);
        free(man);
        free(buf);
        return NULL;
    }

    /* first pass: count entries so progress has a total */
    uint64_t n = 0;
    for (char *p = man; *p; p++)
        if (*p == '\n')
            n++;
    pthread_mutex_lock(&V.lock);
    V.files = n;
    pthread_mutex_unlock(&V.lock);

    char *save = NULL;
    for (char *line = strtok_r(man, "\n", &save); line; line = strtok_r(NULL, "\n", &save)) {
        uint8_t want[32];
        if (strlen(line) < 67 || hex2(line, want) != 0 || line[64] != ' ' || line[65] != ' ')
            continue;
        const char *rel = line + 66;
        if (strstr(rel, "..") || rel[0] == '/')
            continue; /* manifests only ever hold relative paths inside the dump */
        char full[SR_PATH_MAX];
        snprintf(full, sizeof(full), "%s/%s", dir, rel);
        pthread_mutex_lock(&V.lock);
        snprintf(V.cur, sizeof(V.cur), "%s", rel);
        pthread_mutex_unlock(&V.lock);

        int fd = open(full, O_RDONLY);
        int ok = 0, missing = 0;
        if (fd < 0) {
            missing = 1;
        } else {
            sha256_ctx c;
            sha256_init(&c);
            ssize_t r;
            while ((r = read(fd, buf, 1u << 20)) > 0) {
                sha256_update(&c, buf, (size_t)r);
                pthread_mutex_lock(&V.lock);
                V.bytes_done += (uint64_t)r;
                pthread_mutex_unlock(&V.lock);
            }
            close(fd);
            uint8_t got[32];
            sha256_final(&c, got);
            ok = r == 0 && !memcmp(got, want, 32);
        }
        pthread_mutex_lock(&V.lock);
        V.done++;
        if (!ok) {
            V.bad++;
            if (missing)
                V.missing++;
            if (V.nbad < 10)
                snprintf(V.bad_names[V.nbad++], sizeof(V.bad_names[0]), "%s%s", rel,
                         missing ? " (missing)" : "");
        }
        pthread_mutex_unlock(&V.lock);
    }
    free(man);
    free(buf);

    pthread_mutex_lock(&V.lock);
    V.cur[0] = 0;
    V.ok = V.bad == 0 && V.done > 0;
    snprintf(V.msg, sizeof(V.msg), V.ok ? "All %llu files match the manifest"
                                        : V.done == 0 ? "Manifest has no usable entries"
                                                      : "%llu file(s) do not match",
             (unsigned long long)(V.ok ? V.done : V.bad));
    V.running = 0;
    pthread_mutex_unlock(&V.lock);
    return NULL;
}

int dumps_verify_start(const char *volume, const char *kind, const char *name,
                       char *err, size_t errsz)
{
    char dir[SR_PATH_MAX], path[SR_PATH_MAX], mp[SR_PATH_MAX];
    if (!strcmp(kind, "work") || kind_dir(volume, kind, dir, sizeof(dir)) != 0) {
        snprintf(err, errsz, "Only finished dumps can be checked");
        return -1;
    }
    if (!name_ok(name)) {
        snprintf(err, errsz, "Bad name");
        return -1;
    }
    if (!volume_ok(volume)) {
        snprintf(err, errsz, "Drive %s is not connected", volume);
        return -1;
    }
    if (ripper_busy()) {
        snprintf(err, errsz, "Wait for the running dump to finish");
        return -1;
    }
    snprintf(path, sizeof(path), "%s/%s", dir, name);
    struct stat st;
    if (lstat(path, &st) != 0 || !S_ISDIR(st.st_mode)) {
        snprintf(err, errsz, "Not found: %s", name);
        return -1;
    }
    manifest_path(volume, kind, name, mp, sizeof(mp));
    if (!path_is_file(mp)) {
        snprintf(err, errsz, "No checksum manifest for %s", name);
        return -1;
    }

    pthread_mutex_lock(&V.lock);
    if (V.running) {
        pthread_mutex_unlock(&V.lock);
        snprintf(err, errsz, "A check is already running");
        return -1;
    }
    V.running = V.have = 1;
    V.ok = 0;
    V.files = V.done = V.bad = V.missing = V.bytes_done = 0;
    V.nbad = 0;
    V.cur[0] = V.msg[0] = 0;
    snprintf(V.volume, sizeof(V.volume), "%s", volume);
    snprintf(V.kind, sizeof(V.kind), "%s", kind);
    snprintf(V.name, sizeof(V.name), "%s", name);
    pthread_mutex_unlock(&V.lock);

    pthread_t th;
    pthread_attr_t attr;
    pthread_attr_init(&attr);
    pthread_attr_setdetachstate(&attr, PTHREAD_CREATE_DETACHED);
    pthread_attr_setstacksize(&attr, 512 * 1024);
    int rc = pthread_create(&th, &attr, verify_thread, NULL);
    pthread_attr_destroy(&attr);
    if (rc != 0) {
        pthread_mutex_lock(&V.lock);
        V.running = V.have = 0;
        pthread_mutex_unlock(&V.lock);
        snprintf(err, errsz, "Could not start the check");
        return -1;
    }
    return 0;
}

void dumps_verify_json(sb_t *o)
{
    pthread_mutex_lock(&V.lock);
    sb_printf(o, "{\"running\":%s,\"have\":%s,\"ok\":%s,\"kind\":",
              V.running ? "true" : "false", V.have ? "true" : "false", V.ok ? "true" : "false");
    sb_json_str(o, V.kind);
    sb_puts(o, ",\"name\":");
    sb_json_str(o, V.name);
    sb_puts(o, ",\"file\":");
    sb_json_str(o, V.cur);
    sb_puts(o, ",\"message\":");
    sb_json_str(o, V.msg);
    sb_printf(o, ",\"files\":%llu,\"done\":%llu,\"bad\":%llu,\"missing\":%llu,\"bytes_done\":%llu,\"bad_names\":[",
              (unsigned long long)V.files, (unsigned long long)V.done, (unsigned long long)V.bad,
              (unsigned long long)V.missing, (unsigned long long)V.bytes_done);
    for (int i = 0; i < V.nbad; i++) {
        if (i)
            sb_putc(o, ',');
        sb_json_str(o, V.bad_names[i]);
    }
    sb_puts(o, "]}");
    pthread_mutex_unlock(&V.lock);
}
