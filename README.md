# ShadowRipper

A PlayStation 5 homebrew ELF payload for backing up owned game discs and installed titles directly to an exFAT USB drive, controlled via a responsive, console-style web interface.

> **Disclaimer:** This software is intended strictly for backing up "personal", "legally owned media". It does not include any piracy, decryption, or PSN account bypass functionality.

## Key Features
* **Disc Ripping & Verification:** Dumps game discs directly from the PS5 optical drive to an exFAT USB drive with real-time progress tracking and post-dump SHA-256 checksum verification.
* **Burnable Disc Images:** Saves dumps as disc images on USB for archival or burning on a PC using a Blu-ray burner. *(Note: The PS5 optical drive is read-only hardware; this payload cannot burn discs directly).*
* **Installed-Game Dumping:** Secondary support for backing up locally installed titles to external USB storage.
* **Mount-Ready Output:** Organizes dumped files in the folder structure expected by **ShadowMountPlus** and **Kraken Mount** so personal backups can be loaded straight from USB.
* **Console-Style Web UI:** Features a dark, tile-based interface designed for navigation on both smartphones and the built-in PS5 web browser.

## Project Structure
* `src/` — Core C implementation (disc/title ripper, USB storage handling, SHA-256 verification, embedded HTTP server, notifications, and configuration)
* `ui/` — Frontend web interface
* `tools/` — Optional host-side helper scripts
* `build/` — Compiled payload output

## Requirements & Usage
* **Console:** A jailbroken PS5 capable of receiving ELF payloads (default port `9021`).
* **Storage:** An exFAT-formatted USB drive with sufficient free space for game dumps.
* **Building:** Compile the payload from source using the included `Makefile` (see build instructions in `DESIGN.md` or run `make`).
* **Running:** Inject the compiled ELF payload to your console over the network and open the hosted web UI on your phone or PS5 browser to start a dump.

## Access PIN
When ShadowRipper starts it shows a 6-digit PIN in the console notification. The web UI asks for it the first time you change anything (start a dump, delete, run another payload) and remembers it in your browser. Five wrong tries lock changes for 30 seconds.

## Dumps on the drive
The "Dumps on drive" list shows every finished dump. **Check** re-hashes a dump against its checksum manifest (`ShadowRipper/manifests/`) so you can confirm a drive is still good; **Delete** removes a dump and its manifest.

## Run another payload
"Run another payload" lists `.elf` files in the root and `payloads/` folder of connected drives and in `/data/payloads`. **Stop & run** checks that the ELF loader on port 9021 is reachable, stops ShadowRipper, then sends the file to the loader.

## Using it with PS5Upload
[PS5Upload](https://github.com/phantomptr/ps5upload) is a separate project (GPLv3). ShadowRipper does not use its code or protocol: its console helper speaks a private encrypted protocol (port 9120) and its HTTP API runs on your computer, so there is nothing for a console payload to call. What works today:
* The header shows a **PS5Upload** pill when its helper is running on the console (a plain port check, no data exchanged).
* Finished dumps are ordinary folders (`homebrew/<ID>`, `ShadowRipper/discs/<ID>`, `ShadowRipper/pkg/<name>`), so you can copy them to your computer with PS5Upload's Files page, then check them there with `sha256sum -c ShadowRipper/manifests/<ID>.sha256` from inside the dump folder.
* You can send ShadowRipper to the console from PS5Upload's Payloads page like any other ELF.

## Roadmap / Current Status
* [x] Core C architecture (HTTP server, SHA-256 hashing, storage utilities)
* [ ] Optical drive device node verification on current firmware
* [ ] End-to-end host testing of the copy and verification engine
* [ ] Finalizing ShadowMountPlus-compatible directory output
* [ ] Web UI redesign and polish
