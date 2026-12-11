/*
 * payloads.h - find other ELF payloads and launch one through the console's
 * ELF loader after ShadowRipper has stopped.
 */
#pragma once
#include "util.h"

/* Appends a JSON array of {"path","name","bytes"} for every *.elf found in
 * the root and payloads/ folder of each connected drive and in
 * /data/payloads. Returns the number found. */
int payloads_list_json(sb_t *out);

/* 1 if path is one of the files payloads_list_json would report. */
int payloads_allowed(const char *path);

/* Checks that the ELF loader accepts connections (call before stopping). */
int payloads_loader_ok(char *err, size_t errsz);

/* Sends the ELF to the loader on 127.0.0.1 (default port 9021). Returns 0 on
 * success, -1 with the reason in err. Call after the HTTP port is closed. */
int payloads_launch(const char *path, char *err, size_t errsz);

/* 1 if something accepts connections on 127.0.0.1:port. Only connects and
 * closes - it speaks no protocol - so it is safe to use on any helper. */
int payloads_port_open(int port);
