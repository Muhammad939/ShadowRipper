/*
 * storage.c - finds mounted USB / extended-storage drives and their FS type.
 *
 * On the PS5 the system mounts USB mass storage at /mnt/usbN. statfs() on a
 * mount point that has nothing mounted returns the *parent* filesystem, so a
 * volume only counts when f_mntonname is exactly the probed path.
 */
#include "storage.h"
#include "config.h"
#include "util.h"

#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/param.h>
#ifdef __linux__
/* Linux has no f_fstypename / f_mntonname: only used for host test builds. */
#include <sys/statfs.h>
#include <sys/statvfs.h>
#define MNT_RDONLY ST_RDONLY
#else
#include <sys/mount.h>
#endif

static int fill_volume(const char *path, volume_t *v, int require_mountpoint)
{
#ifdef __linux__
    struct statvfs vf;
    struct {
        char f_fstypename[16], f_mntonname[SR_PATH_MAX];
        unsigned long f_blocks, f_bsize, f_bavail, f_flags;
    } sf;
    (void)require_mountpoint;
    if (statvfs(path, &vf) != 0)
        return -1;
    snprintf(sf.f_fstypename, sizeof(sf.f_fstypename), "linux");
    snprintf(sf.f_mntonname, sizeof(sf.f_mntonname), "%s", path);
    sf.f_blocks = vf.f_blocks;
    sf.f_bsize = vf.f_frsize;
    sf.f_bavail = vf.f_bavail;
    sf.f_flags = vf.f_flag;
#else
    struct statfs sf;
    if (statfs(path, &sf) != 0)
        return -1;
    if (require_mountpoint && strcmp(sf.f_mntonname, path) != 0)
        return -1; /* nothing mounted here */
#endif

    memset(v, 0, sizeof(*v));
    snprintf(v->path, sizeof(v->path), "%s", path);
    snprintf(v->fstype, sizeof(v->fstype), "%s", sf.f_fstypename);
    v->total = (uint64_t)sf.f_blocks * (uint64_t)sf.f_bsize;
    v->avail = sf.f_bavail > 0 ? (uint64_t)sf.f_bavail * (uint64_t)sf.f_bsize : 0;
    v->readonly = (sf.f_flags & MNT_RDONLY) ? 1 : 0;

    char lower[32];
    size_t i;
    for (i = 0; i + 1 < sizeof(lower) && sf.f_fstypename[i]; i++)
        lower[i] = (char)tolower((unsigned char)sf.f_fstypename[i]);
    lower[i] = 0;
    v->exfat = strstr(lower, "exfat") != NULL;
    return 0;
}

int storage_list(volume_t *out, int max)
{
    int n = 0;

#ifdef SR_HOST_TEST
    /* Host test: SR_VOLUMES="/tmp/a:/tmp/b" - treated as exFAT drives so the
     * full pipeline can be exercised without real hardware. */
    const char *fake = getenv("SR_VOLUMES");
    if (fake && *fake) {
        char buf[2048];
        snprintf(buf, sizeof(buf), "%s", fake);
        char *save = NULL;
        for (char *p = strtok_r(buf, ":", &save); p && n < max; p = strtok_r(NULL, ":", &save)) {
            if (fill_volume(p, &out[n], 0) == 0) {
                out[n].exfat = 1;
                n++;
            }
        }
        return n;
    }
#endif

    char path[64];
    for (int i = 0; i < SR_USB_COUNT && n < max; i++) {
        snprintf(path, sizeof(path), "%s%d", SR_USB_PREFIX, i);
        if (fill_volume(path, &out[n], 1) == 0)
            n++;
    }
    for (int i = 0; i < SR_EXT_COUNT && n < max; i++) {
        snprintf(path, sizeof(path), "%s%d", SR_EXT_PREFIX, i);
        if (fill_volume(path, &out[n], 1) == 0)
            n++;
    }
    return n;
}

int storage_get(const char *path, volume_t *out)
{
    volume_t vols[SR_MAX_VOLUMES];
    int n = storage_list(vols, SR_MAX_VOLUMES);
    for (int i = 0; i < n; i++) {
        if (strcmp(vols[i].path, path) == 0) {
            *out = vols[i];
            return 0;
        }
    }
    return -1;
}
