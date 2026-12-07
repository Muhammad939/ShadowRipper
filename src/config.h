/*
 * ShadowRipper - PS5 game/PKG dumper payload
 * config.h - compile-time configuration
 *
 * Everything that is a "magic path" on the console lives here so it can be
 * adjusted without touching the logic. In host-test builds (-DSR_HOST_TEST)
 * most of these can be overridden from environment variables so the engine
 * can be exercised on a PC/Mac against fake directories.
 */
#pragma once

#define SR_NAME     "ShadowRipper"
#define SR_VERSION  "1.0.1"

/* Port of the built-in web UI (open http://<ps5-ip>:8085 on a phone/PC). */
#define SR_HTTP_PORT 8085

/* Copy/verify buffer. 4 MiB is a good trade-off for USB 3 + exFAT. */
#define SR_COPY_BUF (4u * 1024u * 1024u)

#define SR_MAX_TITLES   512
#define SR_MAX_VOLUMES  16
#define SR_PATH_MAX     1024

/*
 * Output layout on the destination drive, chosen so ShadowMountPlus (and
 * etaHEN) pick dumped games up straight from the USB drive. Their default
 * scan paths include /mnt/usbN/homebrew, scanned one level deep, and a game
 * folder must have sce_sys/ and eboot.bin directly at its root:
 *
 *   <drive>/homebrew/<TITLEID>/                     finished, verified game
 *   <drive>/ShadowRipper/pkg/<stem>/<file>.pkg      raw PKG copies
 *   <drive>/ShadowRipper/manifests/<ID>.sha256      checksums (never inside
 *                                                   a game folder)
 *   <drive>/ShadowRipper/work/<ID>/                 copy in progress / failed;
 *                                                   too deep for any scanner
 */
#define SR_GAMES_DIR "homebrew"
#define SR_DISCS_DIR "discs"

/* Where the system exposes the file tree of an inserted game disc. Reported
 * by existing PS5 disc tooling (e.g. ps-disc-detect reads bd/param.json and
 * app/<TITLEID>/ below it once this path becomes readable). It is NOT a raw
 * sector device: this is a file-level dump of what the console mounts. */
#define SR_DISC_ROOT_DEFAULT "/mnt/disc"
#define SR_OUT_DIR   "ShadowRipper"

/* Free space we always leave on the destination (bytes). */
#define SR_FREE_MARGIN (64ull * 1024ull * 1024ull)

/*
 * Where installed titles are discovered on the console.
 *
 *  SR_APP_ROOT   - one directory per installed title (PPSAxxxxx / CUSAxxxxx).
 *                  Used to enumerate what is installed.
 *  SR_PFS_ROOT   - where the system mounts the *decrypted* game image while
 *                  the title is running: <SR_PFS_ROOT>/<TITLEID>-app0.
 *                  This is what actually gets dumped for installed games
 *                  (retail PKG installs and FPKG installs alike).
 *  SR_META_ROOT  - per-title metadata (param.json, icon0.png), readable even
 *                  when the game is not mounted.
 *  SR_EXTRA_ROOTS- colon-separated list of folders scanned for extracted game
 *                  folders (sce_sys/param.json inside) and raw *.pkg files.
 *                  These are where FPKG loaders / users commonly keep them.
 */
#define SR_APP_ROOT_DEFAULT    "/user/app"
#define SR_PFS_ROOT_DEFAULT    "/mnt/sandbox/pfsmnt"
#define SR_META_ROOT_DEFAULT   "/user/appmeta"
#define SR_EXTRA_ROOTS_DEFAULT "/data/homebrew:/data/etaHEN/games:/data/games:/data/pkg"

/* Mount points probed for destination drives. */
#define SR_USB_PREFIX  "/mnt/usb"   /* /mnt/usb0 .. /mnt/usb7 */
#define SR_USB_COUNT   8
#define SR_EXT_PREFIX  "/mnt/ext"   /* /mnt/ext0 .. /mnt/ext1 (extended storage) */
#define SR_EXT_COUNT   2
