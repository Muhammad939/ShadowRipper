/*
 * storage.h - detection of destination drives (USB / extended storage).
 */
#pragma once
#include <stdint.h>

typedef struct {
    char     path[256];     /* mount point, e.g. /mnt/usb0      */
    char     fstype[32];    /* e.g. "exfatfs"                   */
    uint64_t total;         /* bytes                            */
    uint64_t avail;         /* bytes available to us            */
    int      exfat;         /* 1 if the filesystem is exFAT     */
    int      readonly;      /* 1 if mounted read-only           */
} volume_t;

/* Fills up to max volumes; returns the count. */
int storage_list(volume_t *out, int max);
/* Looks up one volume by exact mount path. Returns 0 if found. */
int storage_get(const char *path, volume_t *out);
