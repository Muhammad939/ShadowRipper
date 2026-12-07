/*
 * util.c - shared helpers.
 */
#include "util.h"
#include "config.h"

#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/time.h>
#include <unistd.h>

/* ---- string builder ------------------------------------------------------ */

void sb_init(sb_t *sb)
{
    sb->p = NULL;
    sb->len = 0;
    sb->cap = 0;
}

void sb_free(sb_t *sb)
{
    free(sb->p);
    sb_init(sb);
}

static void sb_reserve(sb_t *sb, size_t extra)
{
    if (sb->len + extra + 1 <= sb->cap)
        return;
    size_t ncap = sb->cap ? sb->cap : 256;
    while (ncap < sb->len + extra + 1)
        ncap *= 2;
    char *np = realloc(sb->p, ncap);
    if (!np)
        abort(); /* out of memory in a payload: nothing sensible to do */
    sb->p = np;
    sb->cap = ncap;
}

void sb_write(sb_t *sb, const void *data, size_t n)
{
    sb_reserve(sb, n);
    memcpy(sb->p + sb->len, data, n);
    sb->len += n;
    sb->p[sb->len] = 0;
}

void sb_putc(sb_t *sb, char c) { sb_write(sb, &c, 1); }
void sb_puts(sb_t *sb, const char *s) { sb_write(sb, s, strlen(s)); }

void sb_printf(sb_t *sb, const char *fmt, ...)
{
    va_list ap;
    va_start(ap, fmt);
    int n = vsnprintf(NULL, 0, fmt, ap);
    va_end(ap);
    if (n <= 0)
        return;
    sb_reserve(sb, (size_t)n);
    va_start(ap, fmt);
    vsnprintf(sb->p + sb->len, (size_t)n + 1, fmt, ap);
    va_end(ap);
    sb->len += (size_t)n;
}

void sb_json_str(sb_t *sb, const char *s)
{
    sb_putc(sb, '"');
    for (const unsigned char *p = (const unsigned char *)(s ? s : ""); *p; p++) {
        switch (*p) {
        case '"':  sb_puts(sb, "\\\""); break;
        case '\\': sb_puts(sb, "\\\\"); break;
        case '\n': sb_puts(sb, "\\n"); break;
        case '\r': sb_puts(sb, "\\r"); break;
        case '\t': sb_puts(sb, "\\t"); break;
        default:
            if (*p < 0x20)
                sb_printf(sb, "\\u%04x", *p);
            else
                sb_putc(sb, (char)*p); /* UTF-8 passes through unchanged */
        }
    }
    sb_putc(sb, '"');
}

/* ---- filesystem ---------------------------------------------------------- */

int mkdir_p(const char *path, mode_t mode)
{
    char tmp[1024];
    size_t n = strlen(path);
    if (n == 0 || n >= sizeof(tmp)) {
        errno = ENAMETOOLONG;
        return -1;
    }
    memcpy(tmp, path, n + 1);
    for (char *p = tmp + 1; *p; p++) {
        if (*p != '/')
            continue;
        *p = 0;
        if (mkdir(tmp, mode) != 0 && errno != EEXIST)
            return -1;
        *p = '/';
    }
    if (mkdir(tmp, mode) != 0 && errno != EEXIST)
        return -1;
    return 0;
}

int path_is_dir(const char *path)
{
    struct stat st;
    return stat(path, &st) == 0 && S_ISDIR(st.st_mode);
}

int path_is_file(const char *path)
{
    struct stat st;
    return stat(path, &st) == 0 && S_ISREG(st.st_mode);
}

char *read_small_file(const char *path, size_t max, size_t *out_len)
{
    int fd = open(path, O_RDONLY);
    if (fd < 0)
        return NULL;
    char *buf = malloc(max + 1);
    if (!buf) {
        close(fd);
        return NULL;
    }
    size_t len = 0;
    while (len < max) {
        ssize_t r = read(fd, buf + len, max - len);
        if (r < 0 && errno == EINTR)
            continue;
        if (r <= 0)
            break;
        len += (size_t)r;
    }
    close(fd);
    buf[len] = 0;
    if (out_len)
        *out_len = len;
    return buf;
}

void sanitize_exfat_path(char *s)
{
    for (unsigned char *p = (unsigned char *)s; *p; p++) {
        if (*p < 0x20 || strchr("\"*:<>?\\|", *p))
            *p = '_';
    }
}

/* ---- env / misc ---------------------------------------------------------- */

const char *cfg_str(const char *name, const char *def)
{
#ifdef SR_HOST_TEST
    const char *v = getenv(name);
    if (v && *v)
        return v;
#else
    (void)name;
#endif
    return def;
}

uint64_t now_ms(void)
{
    struct timeval tv;
    gettimeofday(&tv, NULL);
    return (uint64_t)tv.tv_sec * 1000ull + (uint64_t)tv.tv_usec / 1000ull;
}

void fmt_bytes(uint64_t b, char *out, size_t outsz)
{
    const char *u[] = {"B", "KiB", "MiB", "GiB", "TiB"};
    double v = (double)b;
    int i = 0;
    while (v >= 1024.0 && i < 4) {
        v /= 1024.0;
        i++;
    }
    snprintf(out, outsz, i ? "%.2f %s" : "%.0f %s", v, u[i]);
}

int json_find_str(const char *json, const char *key, char *out, size_t outsz)
{
    char pat[96];
    snprintf(pat, sizeof(pat), "\"%s\"", key);
    const char *p = strstr(json, pat);
    if (!p || outsz == 0)
        return 0;
    p += strlen(pat);
    while (*p == ' ' || *p == '\t' || *p == '\r' || *p == '\n')
        p++;
    if (*p != ':')
        return 0;
    p++;
    while (*p == ' ' || *p == '\t' || *p == '\r' || *p == '\n')
        p++;
    if (*p != '"')
        return 0;
    p++;
    size_t o = 0;
    while (*p && *p != '"' && o + 1 < outsz) {
        if (*p == '\\' && p[1]) {
            p++;
            switch (*p) {
            case 'n': out[o++] = ' '; break;
            case 't': out[o++] = ' '; break;
            case 'u': /* non-ASCII escape: keep it readable, don't decode */
                out[o++] = '?';
                for (int i = 0; i < 4 && p[1]; i++)
                    p++;
                break;
            default: out[o++] = *p; break;
            }
            p++;
            continue;
        }
        out[o++] = *p++;
    }
    out[o] = 0;
    return 1;
}

void tree_remove(const char *path)
{
    struct stat st;
    if (lstat(path, &st) != 0)
        return;
    if (!S_ISDIR(st.st_mode)) {
        unlink(path);
        return;
    }
    DIR *d = opendir(path);
    if (d) {
        struct dirent *e;
        char child[SR_PATH_MAX];
        while ((e = readdir(d)) != NULL) {
            if (!strcmp(e->d_name, ".") || !strcmp(e->d_name, ".."))
                continue;
            snprintf(child, sizeof(child), "%s/%s", path, e->d_name);
            tree_remove(child);
        }
        closedir(d);
    }
    rmdir(path);
}
