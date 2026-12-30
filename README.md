# KK Game Box

**Turn a pocket handheld into a simple, console-like game machine.**

Pick up your handheld, pick a game, and play — no complicated menus, emulator settings, or technical jargon in your way. Play your classic console games anywhere offline, download more titles from your own home library over Wi-Fi, or stream modern games from your home PC.

![KK Game Box Classic Game Systems](docs/images/wide-retro.png)

---

## What You Can Do

- **Instant Classic Gaming, Offline:** Turns on straight into your game collection with artwork, descriptions, favorites, and short gameplay previews — press one button to play.
- **Download More Games Right on the Console:** When connected to Wi-Fi, browse your personal online game library (automatically showing only games that play smoothly on your handheld), preview artwork and clips before downloading, queue several games in the background, and free up storage space without ever losing your saves.
- **Stream Modern PC Games Anywhere:** Play games from your home PC on the couch or away from home — it automatically wakes a sleeping PC, warns you if someone else is already playing, lets you adjust picture quality mid-game without disconnecting, and pauses cleanly when you tap sleep so you can pick right back up.
- **Friend- & Family-Proof:** Remembers multiple Wi-Fi networks, explains connection issues in plain English, hides streaming automatically when you're offline, and tucks advanced system menus behind a confirmation prompt so nobody breaks anything by accident.
- **Made for Pocket Screens:** Adapts cleanly to both widescreen and classic 4:3 handhelds with crisp, easy-to-read text and full gamepad controls.

---

## See It in Action

| Browse Your Home Game Store | Preview & Queue Downloads |
| :---: | :---: |
| ![Browse Your Home Game Store](docs/images/wide-store-systems.png) | ![Preview and Queue Downloads](docs/images/wide-store-games.png) |

| Background Downloads | Free Up Storage (Saves Kept) |
| :---: | :---: |
| ![Background Downloads](docs/images/wide-downloads.png) | ![Free Up Storage](docs/images/compact-manage-storage.png) |

| Play Classic Games Offline | Stream Games From Your Home PC |
| :---: | :---: |
| ![Play Classic Games Offline](docs/images/wide-retro-games.png) | ![Stream Games From Your Home PC](docs/images/wide-home.png) |

| In-Game Pause & Quality Menu | Tap Sleep & Pick Right Back Up |
| :---: | :---: |
| ![In-Game Pause and Quality Menu](docs/images/wide-gamemenu.png) | ![Tap Sleep and Pick Right Back Up](docs/images/wide-resume.png) |

> Want a full screen-by-screen tour? Check out the **[User Guide & Visual Walkthrough](docs/user-guide.md)** (covering classic games, the online Game Store, downloads & storage management, PC streaming, Wi-Fi setup, waking a sleeping PC, switching games on a busy computer, and sleep/resume across widescreen and compact 4:3 screens).

---

## Easiest Way to Set It Up (AI-Guided)

Setting up a custom handheld and connecting it to your home PC involves a few technical steps. **This project is designed so an AI coding assistant can handle the technical work for you** (such as **[Google Antigravity](https://antigravity.google)**, Claude Code, Cursor, or Codex) using the built-in instructions in [`AGENTS.md`](AGENTS.md).

### 1. Open Your AI Assistant
Install **[Google Antigravity](https://antigravity.google)** (or your preferred coding assistant) on a Linux computer or VM where you can build and write an SD card.

### 2. Paste This Starter Prompt
Open a workspace folder and paste:

```text
Clone https://github.com/kkoshelev/kk-game-box and read AGENTS.md first.
I want to set up KK Game Box for my handheld(s) and gaming PC(s).
Ask me about my handheld model(s), whether I'm streaming from bare-metal PC(s)
or VMs, and whether I need LAN-only or remote WAN wake. Then generate my
config.json, help me pair my streaming host(s) and generate any needed private
files/tokens, build the binary or ROCKNIX image, and guide me through flashing
and provisioning my SD card.
```

Your assistant will ask a few short questions about your handheld and PC, pick the simplest setup for your hardware (no extra server needed for regular home PCs), and guide you step by step through building and preparing your SD card.

---

## Supported Handhelds & Technical Overview

For developers, tinkerers, and self-hosters:

- **Tested Handhelds & OS:** Built for **ROCKNIX** on **Anbernic RG503** (`960×544`), **Anbernic RG353P** (`640×480`), **Anbernic RG351V** (`640×480`), and **ODROID-Go Super** (`854×480`), and portable to other Linux handhelds with automatic `Wide 16:9` / `Compact 4:3` layouts.
- **Ultra-Lightweight Native App:** Written in **C++17 + SDL2** (`<3%` idle CPU, `~60 MB` RAM, `<1s` cached startup) — designed for 1 GB RAM handhelds sharing memory with KWin Wayland and `moonlight-embedded`.
- **Flexible PC Streaming Backends (3 Tiers):**
  - **Tier 0 — Direct Mode:** Zero extra server. Streams directly to 1+ Windows/Linux PCs running **Sunshine**, **Apollo**, or **Vibepollo**, with built-in LAN Wake-on-LAN.
  - **Tier 1 — Lightweight Companion API:** Optional ~150-line Python/Docker sidecar ([`examples/companion-api/`](examples/companion-api/)) on any Raspberry Pi, NAS, or always-on LAN box for remote WAN wake + authoritative multi-client session status & remote app close.
  - **Tier 2 — Custom Hypervisor / Homelab:** Implement the 3-endpoint contract in [`docs/api-spec.md`](docs/api-spec.md) on Proxmox, Unraid, ESXi, or any existing power manager.
- **Optional Self-Hosted Retro Game Store:** Connects to any server implementing the 5-endpoint `/api/retro/*` catalog contract ([`docs/retro-store-api.md`](docs/retro-store-api.md)) with hardware-tier & installed-emulator filtering, multi-layer RAM/disk caching, sequential background downloads, and dual-SD (`TF2 → TF1`) automatic spillover.

### Try the Live UI Preview Locally (2 Minutes)

No handheld required to preview the interface on any Linux desktop (needs `cmake`, `g++`, `SDL2`, `SDL2_ttf`, `SDL2_image`, `libcurl`, `nlohmann-json`):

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
- **[Host PC Setup](docs/server-setup.md)** — How to prepare your Windows/Linux gaming PC for streaming
- **[Configuration Reference](docs/configuration.md)** — Every setting in `config.json`, custom branding, and device presets
- **[Secrets & SD Card Provisioning](docs/secrets-and-provisioning.md)** — Which private keys, tokens, and passwords stay outside Git and how to set up an SD card

### For Developers & AI Agents
- **[`AGENTS.md`](AGENTS.md)** — Agent onboarding interview, codebase map, hardware/protocol quirks, and build commands
- **[Companion API Spec](docs/api-spec.md)** — 3-endpoint streaming wake/status/close JSON contract
- **[Retro Store API Spec](docs/retro-store-api.md)** — 5-endpoint `/api/retro/*` catalog, search, media, and download contract for 20k+ ROM libraries
- **[Companion Server Deployment](docs/companion-server.md)** — Running [`examples/companion-api/`](examples/companion-api/) on a Pi, NAS, Docker, or VM host
- **[ROCKNIX Integration Guide](docs/rocknix-integration.md)** — Packaging into ROCKNIX (`start_es.sh`, `sleep.sh`, `mako` OSD, out-of-tree prebake, `RK3566` / `RK3326`)
- **[JSON Config Schema](docs/config.schema.json)** — Machine-readable schema for validating `config.json`

---

## License & Contributing

- **Code & Original Assets:** Copyright (c) 2026 Konstantin Koshelev. Licensed under the **GNU Affero General Public License v3.0 only ([`AGPL-3.0-only`](LICENSE))**.
- **Third-Party Components:** Bundled fonts (`Noto Sans`, SIL OFL 1.1) and linked libraries (`SDL2`, `libcurl`, `nlohmann/json`, optional `FFmpeg`) retain their original licenses — see [THIRD_PARTY_LICENSES.md](THIRD_PARTY_LICENSES.md).
- **Contributions:** Pull requests require signing the [Individual Contributor License Agreement (CLA)](CLA.md) — see [CONTRIBUTING.md](CONTRIBUTING.md).
- **Commercial / Alternative Licensing:** Contact the project owner for non-AGPL commercial or OEM licensing inquiries.
- **Disclaimer:** All console and software names/trademarks belong to their respective owners. No copyrighted ROMs, BIOS files, or game assets are included in this repository.
