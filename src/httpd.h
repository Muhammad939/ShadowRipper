/*
 * httpd.h - minimal HTTP/1.1 server that serves the UI and a JSON API.
 *
 *   GET  /               UI page
 *   GET  /api/info       version + host info
 *   GET  /api/titles     scanned titles
 *   GET  /api/volumes    detected destination drives
 *   GET  /api/status     job progress
 *   POST /api/rescan     rescan titles
 *   POST /api/start      body: idx=0,3&volume=/mnt/usb0&verify=1
 *   GET  /api/dumps?volume=  finished and unfinished dumps on a drive
 *   POST /api/delete         body: volume=&kind=&name=  delete one dump
 *   POST /api/cancel
 *   POST /api/quit       stop the payload
 *
 * POSTs must carry the header "X-ShadowRipper: <PIN>". The PIN is a random
 * 6-digit number made at startup and shown in the console notification, so
 * only someone who can see the TV can change anything. Five wrong PINs lock
 * POSTs for 30 seconds. A page on another site cannot add custom headers to
 * a cross-origin post either. Only LAN/loopback clients are accepted.
 */
#pragma once

/* The access PIN (made on first call). */
const char *httpd_pin(void);

int httpd_run(int port);
