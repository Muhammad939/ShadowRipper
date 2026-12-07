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

## Roadmap / Current Status
* [x] Core C architecture (HTTP server, SHA-256 hashing, storage utilities)
* [ ] Optical drive device node verification on current firmware
* [ ] End-to-end host testing of the copy and verification engine
* [ ] Finalizing ShadowMountPlus-compatible directory output
* [ ] Web UI redesign and polish
