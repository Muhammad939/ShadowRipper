/*
 * payloads.c - list and launch other ELF payloads (see payloads.h).
 *
 * Only files found by the scan can be launched, so the web client can never
 * make the payload read an arbitrary path.
 */
#include "payloads.h"
#include "config.h"
#include "storage.h"

#include <arpa/inet.h>
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <netinet/in.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <unistd.h>

#define PL_MAX 128
#define PL_MAX_BYTES (256ull * 1024ull * 1024ull)

typedef struct {
    char     path[SR_PATH_MAX];
    uint64_t bytes;
} pl_t;

static int ends_with_elf(const char *s)
{
    size_t n = strlen(s);
    return n > 4 && strcasecmp(s + n - 4, ".elf") == 0;
}

static void scan_dir(const char *dir, pl_t *out, int *n)
{
    DIR *d = opendir(dir);
    if (!d)
        return;
    struct dirent *e;
    while ((e = readdir(d)) != NULL && *n < PL_MAX) {
        if (e->d_name[0] == '.' || !ends_with_elf(e->d_name))
            continue;
        char full[SR_PATH_MAX];
        if (snprintf(full, sizeof(full), "%s/%s", dir, e->d_name) >= (int)sizeof(full))
            continue;
        struct stat st;
        if (stat(full, &st) != 0 || !S_ISREG(st.st_mode) || st.st_size <= 0)
            continue;
        snprintf(out[*n].path, sizeof(out[*n].path), "%s", full);
        out[*n].bytes = (uint64_t)st.st_size;
        (*n)++;
    }
    closedir(d);
}

static int scan_all(pl_t *out)
{
    int n = 0;
    volume_t v[SR_MAX_VOLUMES];
    int nv = storage_list(v, SR_MAX_VOLUMES);
    for (int i = 0; i < nv; i++) {
        char p[SR_PATH_MAX];
        scan_dir(v[i].path, out, &n);
        snprintf(p, sizeof(p), "%s/payloads", v[i].path);
        scan_dir(p, out, &n);
    }
    scan_dir(cfg_str("SR_PAYLOAD_DIR", "/data/payloads"), out, &n);
    return n;
}

int payloads_list_json(sb_t *out)
{
    static pl_t list[PL_MAX];
    int n = scan_all(list);
    sb_putc(out, '[');
    for (int i = 0; i < n; i++) {
        const char *name = strrchr(list[i].path, '/');
        name = name ? name + 1 : list[i].path;
        if (i)
            sb_putc(out, ',');
        sb_puts(out, "{\"path\":");
        sb_json_str(out, list[i].path);
        sb_puts(out, ",\"name\":");
        sb_json_str(out, name);
        sb_printf(out, ",\"bytes\":%llu}", (unsigned long long)list[i].bytes);
    }
    sb_putc(out, ']');
    return n;
}

int payloads_allowed(const char *path)
{
    static pl_t list[PL_MAX];
    int n = scan_all(list);
    for (int i = 0; i < n; i++)
        if (strcmp(list[i].path, path) == 0)
            return 1;
    return 0;
}

/* Opens a connection to the ELF loader. Returns the socket, or -1 (err set). */
static int loader_connect(char *err, size_t errsz)
{
    int port = atoi(cfg_str("SR_LOADER_PORT", "9021"));
    int s = socket(AF_INET, SOCK_STREAM, 0);
    if (s < 0) {
        snprintf(err, errsz, "socket: %s", strerror(errno));
        return -1;
    }
    struct sockaddr_in sa;
    memset(&sa, 0, sizeof(sa));
    sa.sin_family = AF_INET;
    sa.sin_port = htons((uint16_t)port);
    sa.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    if (connect(s, (struct sockaddr *)&sa, sizeof(sa)) != 0) {
        snprintf(err, errsz, "ELF loader on port %d not reachable: %s", port, strerror(errno));
        close(s);
        return -1;
    }
    return s;
}

int payloads_loader_ok(char *err, size_t errsz)
{
    int s = loader_connect(err, errsz);
    if (s < 0)
        return -1;
    close(s);
    return 0;
}

int payloads_launch(const char *path, char *err, size_t errsz)
{
    int in = open(path, O_RDONLY);
    if (in < 0) {
        snprintf(err, errsz, "open %s: %s", path, strerror(errno));
        return -1;
    }
    struct stat st;
    if (fstat(in, &st) != 0 || st.st_size <= 0 || (uint64_t)st.st_size > PL_MAX_BYTES) {
        snprintf(err, errsz, "%s is empty or too large", path);
        close(in);
        return -1;
    }

    int s = loader_connect(err, errsz);
    if (s < 0) {
        close(in);
        return -1;
    }

    char buf[64 * 1024];
    int rc = 0;
    for (;;) {
        ssize_t r = read(in, buf, sizeof(buf));
        if (r < 0 && errno == EINTR)
            continue;
        if (r <= 0) {
            if (r < 0) {
                snprintf(err, errsz, "read: %s", strerror(errno));
                rc = -1;
            }
            break;
        }
        for (ssize_t off = 0; off < r;) {
            ssize_t w = send(s, buf + off, (size_t)(r - off), 0);
            if (w < 0 && errno == EINTR)
                continue;
            if (w <= 0) {
                snprintf(err, errsz, "send to loader: %s", strerror(errno));
                rc = -1;
                goto done;
            }
            off += w;
        }
    }
done:
    close(s);
    close(in);
    return rc;
}

int payloads_port_open(int port)
{
    int s = socket(AF_INET, SOCK_STREAM, 0);
    if (s < 0)
        return 0;
    struct sockaddr_in sa;
    memset(&sa, 0, sizeof(sa));
    sa.sin_family = AF_INET;
    sa.sin_port = htons((uint16_t)port);
    sa.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    int ok = connect(s, (struct sockaddr *)&sa, sizeof(sa)) == 0;
    close(s);
    return ok;
}
