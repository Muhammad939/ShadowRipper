/*
 * dumps.c - list and delete finished dumps on a drive (see dumps.h).
 *
 * Deleting is limited to the four kinds above. The name must be a single
 * path component, and the drive must be one that storage detection reports.
 */
#include "dumps.h"

#include <errno.h>
#include <dirent.h>
#include <stdio.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#include "config.h"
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

static int kind_is_file(const char *kind)
{
    return !strcmp(kind, "pkg");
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
            if (kind_is_file(kinds[k]) ? is_dir : !is_dir)
                continue;
            uint64_t bytes = 0, files = 0;
            if (is_dir)
                tree_size(full, &bytes, &files);
            else {
                bytes = (uint64_t)st.st_size;
                files = 1;
            }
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
    if (kind_is_file(kind) == S_ISDIR(st.st_mode)) {
        snprintf(err, errsz, "Not a %s dump", kind);
        return -1;
    }
    tree_remove(path);

    /* The checksum manifest sits beside the dump, so it goes with it. */
    if (!strcmp(kind, "homebrew") || !strcmp(kind, "discs")) {
        char man[SR_PATH_MAX];
        snprintf(man, sizeof(man), "%s/%s/manifests/%s%s", volume, SR_OUT_DIR, name,
                 !strcmp(kind, "discs") ? ".disc.sha256" : ".sha256");
        unlink(man);
    }
    return 0;
}
