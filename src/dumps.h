/*
 * dumps.h - list and delete finished dumps on a drive.
 *
 * Kinds and where they live on the drive:
 *   homebrew  <drive>/homebrew/<ID>            installed games and folder games
 *   discs     <drive>/ShadowRipper/discs/<ID>  disc dumps
 *   pkg       <drive>/ShadowRipper/pkg/<stem>  raw PKG copies (folder holding <stem>.pkg)
 *   work      <drive>/ShadowRipper/work/<x>    unfinished or cancelled copies
 * Deleting a homebrew, disc or pkg dump also removes its checksum manifest.
 */
#pragma once
#include "util.h"

/* Writes a JSON array of dumps on the drive. Returns 0, or -1 if the drive is
 * not a connected exFAT volume. */
int dumps_list_json(const char *volume, sb_t *out);

/* Deletes one dump. kind is one of the four above; name is the folder
 * name (never a path). Returns 0, or -1 with the reason in err. */
int dumps_delete(const char *volume, const char *kind, const char *name,
                 char *err, size_t errsz);

/* Re-hashes a finished dump against its checksum manifest on a background
 * thread. Returns 0 if started, -1 with the reason in err. */
int dumps_verify_start(const char *volume, const char *kind, const char *name,
                       char *err, size_t errsz);
int dumps_verify_busy(void);
/* Appends the state of the last/current check as a JSON object. */
void dumps_verify_json(sb_t *out);
