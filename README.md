# KK Game Box

**A clean, console-like handheld frontend for ROCKNIX — instant offline retro gaming out of the box, with 1-link Game Store downloads and PC streaming via [`kk-game-server`](https://github.com/kkoshelev/kk-game-server).**

Pick up your handheld, pick a game, and play — no complicated menus, core pickers, or technical jargon in your way. Use it standalone as a simpler, family-friendly alternative to EmulationStation for your local classic game library, or join a self-hosted **[`kk-game-server`](https://github.com/kkoshelev/kk-game-server)** with a single link and QR code to unlock on-device ROM downloads and home PC game streaming.

![KK Game Box Classic Game Systems](docs/images/wide-retro.png)

---

## Two Ways to Use It

| | **Standalone (No Server)** | **With [`kk-game-server`](https://github.com/kkoshelev/kk-game-server)** |
| :--- | :--- | :--- |
| **Setup** | Flash & play — zero accounts, Wi-Fi, or server needed | Press **`(X) Connect Server`**, enter one URL, scan QR / approve code |
| **Retro Game Browser** | Instant offline boot, 3D console cards, box art, descriptions, `.mp4` gameplay previews, favorites, dual-SD dedup | Everything in Standalone, plus hardware-filtered **Game Store** & background downloads (including ScummVM archives) |
| **Storage Management** | Safe ROM deletion (saves always kept), dual-SD (`TF2 + TF1`) management | Automatic `TF2 → TF1` download spillover & low-space guard |
| **PC Game Streaming** | Hidden cleanly so the UI stays pure retro | Zero-touch Moonlight auto-pairing, auto-wake sleeping PCs/VMs, live `RUNNING`/`IN USE` status, mid-game quality menu, tap-sleep resume |
| **Fleet & Branding** | Default `KK Game Box` branding | Server-controlled title, host label, brand icon, and live per-device permissions (`Leave Server` resets cleanly anytime) |

---

## Standalone: A Simpler Frontend for Classic Games

Out of the box, **KK Game Box** boots straight into your local game library in under a second — like EmulationStation, simplified for everyday play and safe to hand to friends or family:

- **One-Button Play:** Unbranded 3D console renders, box art, scrollable descriptions, favorites, and auto-playing `.mp4` video clips — press **`(A)`** to launch directly with ROCKNIX's default core.
- **Smart Storage:** Scans both external `TF2` and internal `TF1` cards, deduplicates identical titles cleanly (`2 copies` badge in Retro, individual copies in `Manage Storage`), and deletes ROMs without ever touching save files.
- **Friend- & Family-Proof:** Remembers multiple Wi-Fi networks, adapts cleanly to both widescreen (`16:9`) and compact (`4:3`) pocket screens, and tucks full EmulationStation behind a confirmation-guarded **Advanced Mode**.

| Browse Systems Offline | Play Classic Games & Previews | Free Up Storage (Saves Kept) |
| :---: | :---: | :---: |
| ![Browse Systems Offline](docs/images/wide-retro.png) | ![Play Classic Games Offline](docs/images/wide-retro-games.png) | ![Free Up Storage](docs/images/compact-manage-storage.png) |

---

## Connected to [`kk-game-server`](https://github.com/kkoshelev/kk-game-server): Easy 1-Link Downloads & PC Streaming

Want on-device game downloads or PC game streaming? Run **[`kk-game-server`](https://github.com/kkoshelev/kk-game-server)** on your home server, NAS, or mini-PC — then connect any clean **KK Game Box** handheld in seconds with **zero prebaked secrets**:

1. **Easy 1-Link Join:** Press **`(X) Connect Server`** (or open **Settings → Server & Account**), type your server URL, and scan the QR code or approve the 8-character code in Web Admin.
2. **On-Device Retro Game Store:** Browse your self-hosted library (automatically filtered to platforms your handheld runs smoothly), preview artwork and clips, queue downloads in the background, and play each game the moment it finishes.
3. **Zero-Touch PC Game Streaming:** Automatically pairs Moonlight with your allowed streaming hosts (private key stays strictly on the handheld), wakes sleeping PCs/VMs automatically, warns if someone else is already playing, lets you change bitrate mid-game without disconnecting, and pauses cleanly when you tap sleep.
4. **Live Fleet Control & Branding:** Permissions, assigned PCs, custom title, and brand icon sync automatically from the server; **Leave Server** revokes access and restores clean defaults anytime.

| 1-Link QR Code Enrollment | Browse Your Home Game Store |
| :---: | :---: |
| ![Device Enrollment QR Code](docs/images/wide-enroll-code.png) | ![Browse Your Home Game Store](docs/images/wide-store-systems.png) |

| Preview & Queue Downloads | Background Downloads |
| :---: | :---: |
| ![Preview and Queue Downloads](docs/images/wide-store-games.png) | ![Background Downloads](docs/images/wide-downloads.png) |

| Stream Modern PC Games | In-Game Pause & Quality Menu |
| :---: | :---: |
| ![Stream Games From Your Home PC](docs/images/wide-home.png) | ![In-Game Pause and Quality Menu](docs/images/wide-gamemenu.png) |

| Tap Sleep & Pick Right Back Up | Server & Account Settings |
| :---: | :---: |
| ![Tap Sleep and Pick Right Back Up](docs/images/wide-resume.png) | ![Server and Account Settings](docs/images/wide-settings-server.png) |

> Want a full screen-by-screen tour? See the **[User Guide & Visual Walkthrough](docs/user-guide.md)**.

---

## Easiest Way to Set It Up (AI-Guided)

This project includes built-in instructions in [`AGENTS.md`](AGENTS.md) so an AI coding assistant (such as **[Google Antigravity](https://antigravity.google)**, Claude Code, Cursor, or Codex) can handle building, flashing, and provisioning for you.

### 1. Open Your AI Assistant
Install **[Google Antigravity](https://antigravity.google)** (or your preferred coding assistant) on a Linux computer or VM where you can build and write an SD card.

### 2. Paste This Starter Prompt
```text
Clone https://github.com/kkoshelev/kk-game-box and read AGENTS.md first.
I want to set up KK Game Box for my ROCKNIX handheld(s).
Ask me about my handheld model(s) and whether I want Standalone offline mode
or to connect to kk-game-server (on-device QR join or pre-staged fleet SD burn).
Then help me build or flash the image and prepare my SD card.
```

---

## Supported Handhelds & Technical Overview

- **Tested Handhelds & OS:** Built for **ROCKNIX** on **Anbernic RG503** (`960×544`), **Anbernic RG353P** (`640×480`), **Anbernic RG351V** (`640×480`), and **ODROID-Go Super** (`854×480`), and portable to other Linux handhelds with automatic `Wide 16:9` / `Compact 4:3` layouts.
- **Ultra-Lightweight Native App:** Written in **C++17 + SDL2** (`<3%` idle CPU, `~60 MB` RAM, `<1s` cached startup) — built for 1 GB RAM handhelds sharing memory with KWin Wayland and `moonlight-embedded`.
- **Designed for [`kk-game-server`](https://github.com/kkoshelev/kk-game-server):** All remote features (RFC 8628 QR enrollment, live permission & branding sync, zero-touch Moonlight auto-pairing, Retro Game Store downloads, and PC streaming control) speak the unified Google AIP `/api/*` contract implemented by `kk-game-server`.

### Try the Live UI Preview Locally (2 Minutes)

Preview the full interface on any Linux desktop — no handheld or server required (needs `cmake`, `g++`, `SDL2`, `SDL2_ttf`, `SDL2_image`, `libcurl`, `nlohmann-json`):

```bash
cmake -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build -j

# Interactive Wide 16:9 (RG503) or Compact 4:3 (RG351V/RG353P) demo window
./build/kk-game-box --demo --width 960 --height 544 --model "Anbernic RG503"
./build/kk-game-box --demo --width 640 --height 480 --model "Anbernic RG351V"
```

---

## Documentation Index

### For Users
- **[User Guide & Visual Walkthrough](docs/user-guide.md)** — Screen-by-screen tour with real screenshots and full button controls
- **[`kk-game-server` (Companion Server)](https://github.com/kkoshelev/kk-game-server)** — Self-hosted Retro Game Store, PC streaming host integration, browser streaming, and fleet management
- **[Configuration Reference](docs/configuration.md)** — Every setting in `config.json`, server-synced branding, and device presets
- **[Secrets & SD Card Provisioning](docs/secrets-and-provisioning.md)** — Zero-touch QR enrollment and pre-staged fleet card burning (`tools/burn-sd.sh` / `kk-provision.zip`)

### For Developers & AI Agents
- **[`AGENTS.md`](AGENTS.md)** — Agent onboarding guide, codebase map, hardware/protocol quirks, and build/deploy commands
- **[Unified Handheld API Spec](docs/api-spec.md)** — Enrollment, live policy/branding sync, auto-pairing, and PC streaming `/api/*` contract
- **[Retro Store API Spec](docs/retro-store-api.md)** — `/api/retro/*` catalog, search, media, and download contract for 20k+ ROM libraries
- **[ROCKNIX Integration Guide](docs/rocknix-integration.md)** — Packaging into ROCKNIX (`start_es.sh`, `sleep.sh`, `mako` OSD, `RK3566` / `RK3326`)
- **[JSON Config Schema](docs/config.schema.json)** — Machine-readable schema for validating `config.json`

---

## License & Contributing

- **Code & Original Assets:** Copyright (c) 2026 Konstantin Koshelev. Licensed under the **GNU Affero General Public License v3.0 only ([`AGPL-3.0-only`](LICENSE))**.
- **Third-Party Components:** Bundled fonts (`Noto Sans`, SIL OFL 1.1) and linked libraries (`SDL2`, `libcurl`, `nlohmann/json`, optional `FFmpeg`) retain their original licenses — see [THIRD_PARTY_LICENSES.md](THIRD_PARTY_LICENSES.md).
- **Contributions:** Pull requests require signing the [Individual Contributor License Agreement (CLA)](CLA.md) — see [CONTRIBUTING.md](CONTRIBUTING.md).
- **Commercial / Alternative Licensing:** Contact the project owner for non-AGPL commercial or OEM licensing inquiries.
- **Security:** See [`SECURITY.md`](SECURITY.md) for deployment hardening notes and private vulnerability reporting.
- **Disclaimer:** All console and software names/trademarks belong to their respective owners. No copyrighted ROMs, BIOS files, or commercial game assets are included in this repository — use KK Game Box strictly with your own legally obtained game backups, homebrew, and PC games.
