# AGENTS.md — AI Agent Build, Configuration & Deployment Guide

This file is the canonical entry point for AI coding agents configuring, customizing, building, or deploying **`kk-game-box`** for a user's handheld(s) and streaming host(s).

Read this file first, then open only the specific reference docs needed for the user's target setup.

---

## 0. Interactive Onboarding Interview (Start Here With a New User)

When a user asks you to set up **KK Game Box** for their setup, ask these concise questions upfront (skip any they already answered) before generating configs or building:

1. **Handheld(s) & OS:** Which handheld model(s) (e.g., Anbernic RG503, RG353P, RG351V, or another Linux handheld) and OS (ROCKNIX, ArkOS, generic Linux)?
2. **Streaming Host(s):** How many PCs or VMs, what software each runs (stock **Sunshine** vs. **Apollo/Vibepollo**), and their LAN IPs (or WAN DDNS hostname + port offsets)?
3. **Wake & Access Scope:** LAN-only (**Tier 0 Direct Mode** + optional MAC for LAN WoL) or remote WAN wake / authoritative Vibepollo multi-client status (**Tier 1 Companion API** on a Pi/NAS/Docker host, or **Tier 2** existing VM manager)?
4. **Who Will Use the Console?** Personal handheld (can pre-save home Wi-Fi + SSH key) vs. friend/guest handheld (omit home Wi-Fi & SSH key; issue per-console Moonlight cert + revocable token)?
5. **Custom Branding (Optional):** Keep default `KK Game Box` title & handheld icon, or supply a custom `app_title`, `host_label`, and PNG `brand_icon_path`?

Then:
- Generate `config.json` and validate it against `docs/config.schema.json`.
- Walk the user through generating the private files listed in `docs/secrets-and-provisioning.md` (keeping all secrets strictly outside Git!).
- If Tier 1 is needed, deploy `examples/companion-api/` per `docs/companion-server.md` and run its 3 `curl` verification checks (`401`, `200`, `403`).
- Build or cross-compile `kk-game-box` (Section 5 / `docs/rocknix-integration.md`) and burn + provision the SD card with `tools/burn-sd.sh` (single-pass Linux burn, FAT32 provisioning, offline `STORAGE` expansion & boot-card ROM sync) or `tools/provision-sd.sh` (cross-platform FAT32 drop-in).

---

## 1. Repository Map

| Path | Purpose |
| :--- | :--- |
| `src/models.h` | Core data types (`AppConfig`, `ServerConfig`, `DeviceProfile` with `hardware_tier`, `SystemSnapshot`, `StoreSystem`/`StoreGame`, `DownloadItem`/`DownloadSnapshot`, `StorageInfo`, `MatchesRunningGame`) |
| `src/config.{h,cpp}` | JSON config loader/saver (`config.json`), hardware profile & tier detection (`/sys/firmware/devicetree/base/model`), SD free-space (`statvfs`), asset & font lookup |
| `src/input.{h,cpp}` | SDL2 gamecontroller + keyboard polling (includes `Action::Select` for Store search & direct Retro ↔ Store jump) |
| `src/sync_client.{h,cpp}` | Async background sync worker (`libcurl`), plain-HTTP `/serverinfo`, mTLS `/applist` & `/appasset` cover cache, Direct LAN WoL, and optional Companion API client |
| `src/retro_store.{h,cpp}` | Self-hosted `/api/retro/*` Store client with hardware-tier filtering, ETag/304 systems cache, 64-entry RAM+disk games page LRU, 256-entry detail LRU, and bounded 100 MB media disk cache (`store-api/`, `store-media/`) |
| `src/download_manager.{h,cpp}` | Sequential background ROM downloader (atomic `.part` → `rename()`, `.m3u` multi-disc support, 256 MB SD space floor, auto-pause during gameplay/streaming, offline boxart/video + `gamelist.xml` upsert into canonical `es_systems.cfg` folders) |
| `src/stream_runner.{h,cpp}` | `moonlight-embedded` launcher (isolated child `XDG_CONFIG_HOME`/`HOME`), `mako-notify` OSD toast, brightness/volume/sleep/poweroff helpers |
| `src/hotkey_watcher.{h,cpp}` | Pure Linux `<linux/input.h>` evdev watcher (`[F]` or `Hold SELECT + START` 1.2s) |
| `src/wifi_manager.{h,cpp}` | Async `fork`/`execvp` `nmcli` wrapper for multi-profile Wi-Fi management |
| `src/gfx.{h,cpp}` | Sub-pixel anti-aliased SDF renderer (rounded rects, glows, diagonal ribbons, Style 1 faded-to-color 3D system cards, 2× SVG logo rasterizer, animated progress ring & icons, 48-entry bounded LRU texture cache) |
| `src/retro_library.{h,cpp}` | Offline Retro scanner (`es_systems.cfg` `<path>`/`<theme>`/installed emulator & core check + `gamelist.xml`, dual-root inode dedup, `retro_index.json` cache, `retro_state.json` recents/favorites, Store↔ROCKNIX alias resolution, unified local+pending display systems, safe local ROM deletion preserving saves) |
| `src/retro_runner.{h,cpp}` | 1-click ROM launcher via `/usr/bin/runemu.sh` using default system emulator & core |
| `src/video_preview.{h,cpp}` | Optional FFmpeg (`KK_HAVE_FFMPEG`) `.mp4` preview decoder + low-volume SDL2 audio with instant `(X)` mute (used by both local Retro and Game Store) |
| `src/ui_renderer.{h,cpp}` | Responsive `Wide 16:9` / `Compact 4:3` offline-first UI (`Retro` → `[↓]` → `[Streaming]` → `Settings` → `Help`) with Game Store, animated Downloads tab, Manage Storage, `streaming_tab_mode`, and plain-language diagnostics |
| `src/app.{h,cpp}` | Main loop, input state machine, bidirectional Retro ↔ Store focus & cursor preservation, debounced Store media/video loading, download promotion, `CLOCK_BOOTTIME` suspend/wake detection, async switch/quit/wake & Retro launch flows |
| `scripts/kk-game-box-session.sh` | Session supervisor loop: runs `kk-game-box`; exit `42` runs `retro_command` (EmulationStation Advanced Mode) and loops back on exit |
| `assets/` | Bundled `NotoSans-{Regular,Bold}.ttf`, generic `logo-icon.png`, and unbranded 3D studio hardware renders in `assets/systems/*.jpg` |
| `config.example.json` | Annotated starter config (validated by `docs/config.schema.json`) |
| `examples/companion-api/` | Zero-dependency Python + Dockerfile reference Companion API (bare-metal LAN WoL + Sunshine/Apollo/Vibepollo Admin API bridge) |
| `tools/burn-sd.sh` | Single-pass Linux SD card flasher: burns `.img.gz`, stages FAT32 `/kk-provision/`, expands `STORAGE` offline (removing `.please_resize_me` without creating `.config`/`.cache`), and pre-populates `/storage/games-internal/roms/` |
| `tools/dev-deploy.sh` | Fast Loop A out-of-tree cross-compile (`RK3566`/`RK3326` via cached ROCKNIX toolchain + sysroot `pkg-config`), strip, atomic SSH hot-deploy (`/storage/dev/kk-game-box` + `essway.service.d/99-kk-bin.conf`), live `essway` verification, and `--revert` cleanup |
| `tools/provision-sd.sh` | Reusable SD card provisioning script (config, custom brand icon, Moonlight certs, optional wake token & Wi-Fi) |
| `tools/sync-rom-list.py` | Syncs a selected list of retro ROMs + scraped box art/videos + filtered `gamelist.xml` + optional BIOS into `/storage/games-internal/roms/` (local mount or SSH) |

---

## 2. Deployment Architecture Decision Tree

Do **not** assume the user runs Proxmox, VMs, or a reverse proxy. Pick the simplest tier that matches their environment:

| Tier | User's Setup | What to Configure |
| :--- | :--- | :--- |
| **Tier 0 — Direct Mode (Default)** | 1+ bare-metal Windows/Linux PCs on LAN (or port-forwarded WAN) running **Sunshine** or **Apollo/Vibepollo**, no extra server | Leave `wake_api.base_url` empty (`""`). Set `servers[]` (`host`, `http_port`, `https_port`, optional `mac` for direct LAN WoL from the handheld). |
| **Tier 1 — Lightweight Companion API** | Bare-metal PC(s) that sleep/wake over WAN, **or** **Vibepollo/Apollo** multi-client hosts where authoritative `busy`/`paused`/`appName` + remote close are desired | Deploy `examples/companion-api/` on any always-on device on the same LAN (Raspberry Pi, NAS, router, mini-PC, Docker). Set `wake_api.base_url` + per-device Bearer token. See [docs/companion-server.md](docs/companion-server.md) and [docs/api-spec.md](docs/api-spec.md). |
| **Tier 2 — Custom Hypervisor / Homelab Backend** | User already manages GPU VMs (Proxmox, Unraid, ESXi, libvirt) behind NGINX/Traefik/Caddy | Implement the 3-endpoint contract in [docs/api-spec.md](docs/api-spec.md) in their existing power/admin service. Never expose private admin endpoints or non-streaming VMs to handheld tokens. |

---

## 3. Configuration Contract

- Always validate generated `config.json` files against [docs/config.schema.json](docs/config.schema.json).
- Default runtime config path: `/storage/.config/kk-game-box/config.json` (overridable via `--config <path>` or `KK_GAME_BOX_CONFIG`).
- Default standalone token path: `/storage/.config/kk-game-box/wake_token` (`chmod 600`, loaded automatically if `wake_api.token` is empty in `config.json`).
- **Secrets rule:** Never commit Wi-Fi PSKs, `key.pem`, `client.p12`, SSH private keys, or `wake_token` values into Git. Stage them outside Git and apply via `tools/provision-sd.sh` or an out-of-tree OS prebake directory.

---

## 4. Mandatory Platform & Protocol Quirks (Do Not Regress!)

These were discovered and verified on real hardware; preserve them whenever modifying code or building an OS image:

1. **`moonlight-embedded` `quitappafter` Parser Bug:**
   - `moonlight-embedded` unconditionally parses `$XDG_CONFIG_HOME/moonlight/moonlight.conf` before `-config`, and its config parser **ignores** `quitappafter = false` once `quitappafter = true` has been read.
   - `StreamRunner::Start()` MUST keep isolating the child `moonlight-embedded` process (`XDG_CONFIG_HOME` & `HOME` -> `/run/kk-game-box/empty-xdg`, passing `-keydir` and `-mapping` explicitly), and `moonlight.conf` should leave `quitappafter` commented out. Otherwise `Apply & Resume` and Sleep kill the running PC game instead of resuming it.
2. **Vibepollo / Apollo Multi-Client `/serverinfo` Quirk:**
   - Vibepollo intentionally reports `<currentgame>0</currentgame>` and `SUNSHINE_SERVER_FREE` on `/serverinfo` (both HTTP and HTTPS) so multiple clients can connect concurrently.
   - In **Companion API Mode** (`wake_api.base_url` set), `/status[?fresh=1]` is authoritative for `busy`, `paused_app`, `paused_secs`, and `appName` — `FetchServerInfo()` MUST NOT wipe those fields when `<currentgame>0</currentgame>`.
   - In **Direct Mode** (`wake_api.base_url` empty), stock Sunshine returns real `<currentgame>` on `/serverinfo`, so `FetchServerInfo()` uses it directly.
3. **Avoid Hammering Vibepollo HTTPS `:47984` (Pause While Streaming + Per-Server Backoff):**
   - Opening periodic mTLS connections to `:47984` while streaming or across sleep can trigger upstream NVHTTPS hangs / `CLOSE_WAIT` accumulation.
   - `SyncClient::SetPaused(true)` MUST pause background worker polling during active `moonlight-embedded` streaming (RAII guard across `RunStreamingSessionLoop()`).
   - Keep `FetchServerInfo()` on plain HTTP (`http_port`, e.g. `:47989`), keep `CURLOPT_FORBID_REUSE` + `CURLOPT_FRESH_CONNECT` + `Connection: close` on all `libcurl` requests, use per-server exponential backoff (`60s → 120s → 300s`) on `/applist` failures, and limit HTTPS `/applist` to boot, manual `(Y) Refresh`, or every `5 min`.
4. **`es_systems.cfg` XML Wrapper Tag Parsing:**
   - When parsing `<emulator>` and `<core>` in `RetroLibrary::ParseEsSystemsCfg()`, always check that the character following the tag name is `>`, space, or tab so `<emulators>` / `<cores>` wrapper tags are never misread as standalone elements.
5. **Config-Driven Hotkey & Controller Mapping (Zero Device Hacks in C++):**
   - RG503 has **no physical `[F]` key**, and `InputPlumber` aliases physical `SELECT` (`BTN_SELECT`) to **both** `Select` and `Guide` (`BTN_MODE`). NEVER bind the in-game overlay to `BTN_MODE` on `has_f_button = false` devices (`RG503`); use **`Hold SELECT + START` (1.2s)**.
   - On handhelds with non-standard evdev codes (e.g., RG351V `OpenSimHardware` where center `[F]` emits `BTN_TR2`, `SELECT`=`BTN_TR`, `START`=`BTN_TL`), configure `KK_HOTKEY_MENU_KEY` in the OS device quirk (`001-device_config`) and let `HotkeyWatcher` read `key.hotkey.b`/`key.hotkey.c` from `system.cfg` (or `config.json` overrides) instead of hardcoding controller names in C++.
   - `InputManager::Init()` loads system `SDL-GameControllerDB` first and user `gamecontrollerdb_path` last so overrides always win.
6. **ROCKNIX `mako-notify` Duplicate Text Bug:**
   - ROCKNIX's `mako-notify` passes `argv[1]` as both `summary` and `body`. Setting `format=<b>%s</b>` + `ignore-timeout=1` + `default-timeout=4000` in `/storage/.config/mako/config` (and `/usr/config/mako/config`) eliminates duplicate text and keeps the 4-second bottom-center pill legible.
7. **Same-Second Redraw & Slow-Exiting DX12 Games:**
   - Always use monotonic `SystemSnapshot::sync_seq` (never `time(nullptr)` seconds) to trigger UI redraws.
   - Windows DX12 games take `1.5–3.0s` to exit after `/close` or `/cancel`; quit/switch flows must wait asynchronously for clear status, and clean in-game exits must schedule a follow-up refresh (`~2.5s`).
8. **Dual Sleep/Wake Detection:**
   - Support both `sleep.sh` `SIGUSR1`/`SIGUSR2` signals **and** native `CLOCK_BOOTTIME - CLOCK_MONOTONIC` jump detection (`>= 1.5s`) so hardware Power-button sleep recovers immediately even on OSes without custom `sleep.sh` hooks.

---

## 5. Build, Verify & Cross-Compile Commands

### Native x86_64 Build & Visual Smoke Test
```bash
cmake -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build -j"$(nproc)"

# Render Wide 16:9 and Compact 4:3 demo views headlessly
for view in retro retro-store-ready retro-games retro-info retro-delete retro-empty store-systems store-games store-lowspace store-offline downloads streaming streaming-unauth streaming-down settings settings-streaming settings-advanced manage-storage wifi gamemenu resume inuse waking help; do
  SDL_VIDEODRIVER=dummy ./build/kk-game-box --demo --width 960 --height 544 \
    --model "Anbernic RG503" --view "$view" --screenshot "/tmp/wide_${view}.png"
done
for view in retro retro-games store-systems store-games downloads manage-storage streaming settings settings-streaming wifi wifi-kbd gamemenu help; do
  SDL_VIDEODRIVER=dummy ./build/kk-game-box --demo --width 640 --height 480 \
    --model "Anbernic RG353P" --view "$view" --screenshot "/tmp/compact_${view}.png"
done
```

### ROCKNIX Cross-Compile (`RK3566` / `RK3326`) & Fast Loop A Hot-Deploy
For rapid on-device iteration without rebuilding a full OS image (~5–15s, no reboot), use `tools/dev-deploy.sh` against a cached ROCKNIX toolchain (sets `PKG_CONFIG_LIBDIR`, `PKG_CONFIG_SYSROOT_DIR`, and `-DPKG_CONFIG_EXECUTABLE` cleanly so host `/usr/include` is never picked up, strips the binary, deploys atomically to `/storage/dev/kk-game-box`, wires `essway.service.d/99-kk-bin.conf`, restarts `essway`, and checks logs):
```bash
# Cross-compile + hot-deploy + verify live on handheld
./tools/dev-deploy.sh --device RK3566 --host root@<HANDHELD_IP>

# Revert temporary override back to baked /usr/bin/kk-game-box before OTA or clean-boot tests
./tools/dev-deploy.sh --host root@<HANDHELD_IP> --revert
```

See [docs/rocknix-integration.md](docs/rocknix-integration.md) for full packaging, `start_es.sh`, `sleep.sh`, and prebake steps. Incremental ROCKNIX package rebuild once toolchain/SDL2 are cached (~25s):
```bash
PROJECT=ROCKNIX DEVICE=RK3566 ARCH=aarch64 ./scripts/clean kk-game-box
PROJECT=ROCKNIX DEVICE=RK3566 ARCH=aarch64 ./scripts/build kk-game-box
```

### Pre-Release Hygiene & Hardware Verification Strategy
Before committing, rebuilding an OS image, or publishing changes to `kk-game-box`, enforce these gates:
- **Code & privacy hygiene:** Zero compiler warnings in native CMake Release build; zero hardcoded personal domains, hostnames, tokens, Wi-Fi SSIDs, or private assets in `src/`, `assets/`, `docs/`, `examples/`, or `config.example.json`; `config.example.json` validates against `docs/config.schema.json`; both **Direct Mode** (`wake_api.base_url == ""`) and **Companion API Mode** work cleanly.
- **OS-first separation:** Never add device-specific controller/audio/hardware hacks to `kk-game-box` C++ or prebake — put them in OS quirks/DTS (`docs/rocknix-integration.md`).
- **Proactive consumer audit:** Before changing shared OS controller/audio configs (`gamecontrollerdb.txt`, ALSA UCM, `input_sense`), audit every consumer (`kk-game-box`, `moonlight-embedded`, `RetroArch`, standalone emulators like `PPSSPP`/`DraStic`/`OpenBOR`, `EmulationStation`) and sibling handhelds sharing the same GUID/DTSI.
- **Live 4-way hardware check + clean-boot gate:** Verify all 4 paths (Frontend, RetroArch, standalone emulators, Moonlight streaming) plus clean-boot audio/volume/brightness/sleep-wake live on hardware before repacking an image via targeted `./scripts/clean <pkg>` + `./scripts/image mkimage` (never full `make <DEVICE>` on warm caches), then confirm on a fresh cold boot after flashing.
