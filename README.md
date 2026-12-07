# ShadowRipper

A PS5 payload that backs up your games to an **exFAT USB drive**, checking every file with **SHA-256** after it is written.

It can rip:

| Source | What happens |
|---|---|
| **Installed games** from retail PKGs or FPKGs | The decrypted game is copied from its system mount (`/mnt/sandbox/pfsmnt/<ID>-app0`). Once installed, retail and FPKG games are handled the same way. |
| **Extracted game folders** (an FPKG/homebrew-loader layout with `sce_sys/param.json`) | The folder is copied as-is. |
| **Raw `.pkg` files** (retail or fake) | The file is copied byte-for-byte, and its header magic is shown in the UI. |

You control it from a web page served by the payload. Open `http://<ps5-ip>:8085` on a phone or PC. You get a list of titles with checkboxes, a drive picker, a progress bar showing speed and time left, the results, and a log.

---

## Read this first: limits

- **Built against the real SDK conventions but not run on a console.** The ripping engine, HTTP API and UI are tested end to end on a normal computer (`make host-test`). The PS5-specific parts have **not** been checked on hardware yet: the notification call, the `/mnt/usbN` mount detection, the exFAT filesystem name and the `-lpthread` link flag. Expect to try it on your console and adjust `src/config.h` if a path is different.
- **An installed game must be mounted before it can be ripped.** The system only exposes the decrypted files while the game is running. Start the game, go back to the home screen (leave the game open), then press **Rescan**. Games that aren't mounted show as greyed out with that hint.
- **The output is a game folder, not a `.pkg`.** Building a signed PKG is not something the console can do. The folder is the layout that FPKG/folder loaders use. Raw `.pkg` files you already have are copied unchanged.
- **The PS5 cannot burn discs.** There is no system API for it. Instead, `tools/make_disc_image.sh` turns a dump into a UDF image on your computer, which you then burn with your normal tool. See [Disc archiving](#disc-archiving).
- **Firmware:** the payload uses only plain POSIX calls and no kernel offsets, so it doesn't depend on a firmware version. Which firmwares it runs on depends entirely on whether a public exploit and ELF loader exist for yours. Check the current scene status for your exact firmware. I can't confirm that every version from 4.03 to 13.60 has one.
- Only rip games you own. These are personal backups.

---

## How it works

```
 web UI (phone/PC) ──HTTP :8085──► httpd.c ──► ripper.c (worker thread)
                                     │             │ for each title:
                                     │             │  1. walk source tree
                                     ▼             │  2. copy + SHA-256 of source bytes
                                 titles.c          │  3. fsync, re-read from USB, SHA-256 again, compare
                                 storage.c         │     (mismatch → recopy once → re-verify)
                                                   │  4. write <ID>.sha256 manifest
                                                   ▼  5. move work/<ID> → homebrew/<ID> only if all verified
                                        /mnt/usbN/
```

| File | Purpose |
|---|---|
| `src/main.c` | Entry point. Scans titles, shows a notification with the URL, runs the server. |
| `src/titles.c` | Finds installed titles (`/user/app`), their pfsmnt mount, metadata (`param.json`), game folders and `.pkg` files. |
| `src/storage.c` | Finds mounted drives at `/mnt/usb0-7` and `/mnt/ext0-1`, reads FS type and free space, flags exFAT. |
| `src/ripper.c` | Copy/verify engine: progress, cancel, retry, manifest, atomic finish. |
| `src/httpd.c` | Small HTTP server and JSON API. Only accepts LAN clients, and POSTs need an `X-ShadowRipper` header. |
| `src/sha256.c` | Self-contained SHA-256. |
| `src/notify.c` | PS5 on-screen notifications (`sceKernelSendNotificationRequest`). |
| `ui/index.html` | The UI (design notes in `DESIGN.md`). It's built into the binary by `tools/embed.sh`. |
| `src/config.h` | All console paths and limits. |

### Safety behaviour
- Writes only to a drive the payload detected itself, never to a path supplied by the browser.
- Refuses drives that aren't exFAT or are mounted read-only.
- Checks free space before starting.
- Never overwrites an existing dump. If `<ID>` already exists, that title is skipped.
- An interrupted or failed dump stays in `ShadowRipper/work/`, so it's never mistaken for a good one.
- Symlinks and special files are skipped and logged.

---

## Building

### 1. Install the PS5 payload SDK (Linux, or WSL on Windows)

```bash
sudo apt-get install bash clang-18 lld-18 wget socat make
```

```bash
wget https://github.com/ps5-payload-dev/sdk/releases/latest/download/ps5-payload-sdk.zip
```

```bash
sudo unzip -d /opt ps5-payload-sdk.zip
```

```bash
export PS5_PAYLOAD_SDK=/opt/ps5-payload-sdk
```

On macOS, use a Linux VM or container for the PS5 build. The host test below runs natively on a Mac.

### 2. Build the payload

```bash
make
```

This produces `shadowripper.elf`. If the linker says it can't find `-lpthread`, your SDK version supplies pthreads elsewhere. Run:

```bash
make LDLIBS=
```

### 3. (Optional) Test the engine on your computer

```bash
make host-test
```

This builds a native binary with `-DSR_HOST_TEST` and creates a fake console filesystem: a mounted installed game, an unmounted one, an FPKG folder and a `.pkg`. It drives the real HTTP API, then checks the dump with your system's `sha256sum`/`shasum`. It also checks that existing dumps aren't overwritten and that corruption is detected.

---

## Installing and using on a jailbroken PS5

1. **Format a USB drive as exFAT** on a PC. On macOS, use Disk Utility with ExFAT and the GUID or MBR scheme. Plug it into a rear USB port, since those are faster.
2. **Jailbreak the console** with the exploit chain for your firmware, and make sure an **ELF loader** is listening. Most setups use `ps5-payload-elfldr` on port 9021, often loaded automatically by etaHEN or similar.
3. **Send the payload** from your computer:
   ```bash
   make send PS5_HOST=192.168.1.50
   ```
   or directly:
   ```bash
   socat -t 99999999 - TCP:192.168.1.50:9021 < shadowripper.elf
   ```
   Payload menus that load `.elf` files from a folder work too.
4. A notification shows **"ShadowRipper … Open http://192.168.1.50:8085"**. Open that address on a phone or PC on the same network.
5. **Start the game** you want to rip and return to the home screen, leaving it open. In the UI, press **Rescan titles**.
6. Choose the drive, tick the titles, leave **Verify** on, and press **Start ripping**. The console shows a notification for each title and when the job finishes.
7. When you're done, press **Cancel** if anything is still running. To stop the payload:
   ```bash
   curl -X POST -H 'X-ShadowRipper: 1' http://192.168.1.50:8085/api/quit
   ```

### Output layout (ShadowMountPlus-ready)

Finished games go where ShadowMountPlus already looks. Its default scan paths include `/mnt/usbN/homebrew` (one folder level deep), and it needs `sce_sys/` and `eboot.bin` directly in the game folder. The checksum file is kept **outside** the game folder so it can't interfere with mounting.

```
<drive>/
  homebrew/
    PPSA01234/              ← verified game folder: eboot.bin, sce_sys/, ... at its root
    PPSA05555/
  ShadowRipper/
    manifests/PPSA01234.sha256     ← checksums (sha256sum format)
    pkg/Some_Game/Some_Game.pkg    ← raw .pkg copies (not mounted by anything)
    work/PPSA07777/                ← unfinished or failed copy; safe to delete
```

A game only appears in `homebrew/` after every file has verified, so ShadowMountPlus never sees a half-copied game. The finished folder is moved there in one step. If a title already exists in `homebrew/`, it is skipped, never overwritten.

Plug the drive back in, make sure ShadowMountPlus is running, and the game should show up after its next scan (every 15 seconds by default). I checked the layout against the ShadowMountPlus README, but I haven't tested mounting on a console. It also supports `.exfat`/`.ffpkg` images. This tool writes plain folders, which it supports too.

### Re-verifying a dump later, on a PC

```bash
cd /Volumes/USB/homebrew/PPSA01234 && shasum -a 256 -c ../../ShadowRipper/manifests/PPSA01234.sha256
```

On Linux, use `sha256sum -c ../../ShadowRipper/manifests/PPSA01234.sha256` instead.

---

## Disc archiving

Copy the dump to your computer, then run:

```bash
tools/make_disc_image.sh /Volumes/USB/homebrew/PPSA01234 PPSA01234.iso
```

This makes a UDF image on macOS (`hdiutil`) or uses `xorriso` on Linux. Both handle files over 4 GiB, and the `.sha256` manifest is included. Burn the image with Disk Utility, ImgBurn or K3b. A single-layer BD-R holds 25 GB, so larger games need BD-R DL or BDXL.

---

## Tuning (`src/config.h`)

| Setting | Default | Notes |
|---|---|---|
| `SR_HTTP_PORT` | 8085 | UI port |
| `SR_COPY_BUF` | 4 MiB | Copy/verify chunk size |
| `SR_PFS_ROOT_DEFAULT` | `/mnt/sandbox/pfsmnt` | Where running games are mounted |
| `SR_EXTRA_ROOTS_DEFAULT` | `/data/homebrew:/data/etaHEN/games:/data/games:/data/pkg` | Scanned for game folders and `.pkg` files |
| `SR_GAMES_DIR` | `homebrew` | Folder on the drive that finished games go to |
| `SR_USB_PREFIX` / `SR_EXT_PREFIX` | `/mnt/usb`, `/mnt/ext` | Destination drives that are probed |
