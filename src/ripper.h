/*
 * ripper.h - the dump engine. Runs one job at a time on a worker thread.
 *
 * For every selected title:
 *   1. walk the source tree and build a file list
 *   2. copy each file to <drive>/ShadowRipper/<ID>.partial/, hashing the
 *      source bytes with SHA-256 as they stream through
 *   3. (optional, default on) re-read every written file from the drive,
 *      hash it, and compare against the source hash; a mismatching file is
 *      re-copied once and checked again
 *   4. write <drive>/ShadowRipper/<ID>.sha256 (sha256sum -c compatible)
 *   5. rename <ID>.partial -> <ID> only if every file verified
 */
#pragma once
#include <stddef.h>
#include "util.h"

#define RIP_MAX_JOB 64

/* idx: indexes into the titles list. Returns 0 if the job started;
 * otherwise -1 and a human-readable reason in err. */
int  ripper_start(const int *idx, int n, const char *volume, int verify,
                  char *err, size_t errsz);
void ripper_cancel(void);
int  ripper_busy(void);
/* Appends the current progress/state as a JSON object. */
void ripper_status_json(sb_t *out);
