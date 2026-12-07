/*
 * util.h - string builder, JSON helpers, filesystem helpers, logging.
 */
#pragma once
#include <stddef.h>
#include <stdint.h>
#include <sys/types.h>

/* ---- growable string buffer --------------------------------------------- */
typedef struct {
    char  *p;
    size_t len;
    size_t cap;
} sb_t;

void sb_init(sb_t *sb);
void sb_free(sb_t *sb);
void sb_putc(sb_t *sb, char c);
void sb_puts(sb_t *sb, const char *s);
void sb_write(sb_t *sb, const void *data, size_t n);
void sb_printf(sb_t *sb, const char *fmt, ...) __attribute__((format(printf, 2, 3)));
/* Appends s as a quoted, escaped JSON string. */
void sb_json_str(sb_t *sb, const char *s);

/* ---- filesystem ---------------------------------------------------------- */
/* mkdir -p. Returns 0 on success, -1 with errno set on failure. */
int  mkdir_p(const char *path, mode_t mode);
int  path_is_dir(const char *path);
/* Removes a file or directory tree. Symlinks are removed, never followed. */
void tree_remove(const char *path);
int  path_is_file(const char *path);
/* Reads a whole (small) file into a NUL-terminated malloc'd buffer. */
char *read_small_file(const char *path, size_t max, size_t *out_len);
/* Replaces characters that exFAT does not allow in names ("*:<>?\| and
 * control chars) with '_'. Operates in place; '/' is preserved. */
void sanitize_exfat_path(char *s);

/* ---- env / misc ---------------------------------------------------------- */
/* Returns getenv(name) when built with SR_HOST_TEST, otherwise def. */
const char *cfg_str(const char *name, const char *def);
uint64_t now_ms(void);
void fmt_bytes(uint64_t b, char *out, size_t outsz);

/* Tiny JSON reader: finds the first "key": "value" pair and copies the
 * unescaped string value into out. Returns 1 if found. Good enough for
 * PS5 param.json files; not a general parser. */
int json_find_str(const char *json, const char *key, char *out, size_t outsz);
