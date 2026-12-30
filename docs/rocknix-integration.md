# ROCKNIX Integration & Multi-Handheld Build Guide

This guide covers packaging **`kk-game-box`** into a custom **ROCKNIX** firmware image (tested and verified on `RK3566` — Anbernic **RG503** / **RG353P** — and `RK3326` — Anbernic **RG351V** / **ODROID-Go Super**).

---

## 1. ROCKNIX Package Recipe

Create `projects/ROCKNIX/packages/apps/kk-game-box/package.mk`:

```makefile
# SPDX-License-Identifier: GPL-2.0-or-later

PKG_NAME="kk-game-box"
PKG_VERSION="<COMMIT_SHA_OR_TAG>"
PKG_LICENSE="AGPL-3.0-only"
PKG_SITE="https://github.com/kkoshelev/kk-game-box"
PKG_URL="https://github.com/kkoshelev/kk-game-box.git"
PKG_DEPENDS_TARGET="toolchain SDL2 SDL2_ttf SDL2_image curl nlohmann-json ffmpeg"
PKG_LONGDESC="KK Game Box — lightweight C++17 + SDL2 handheld game streaming & retro frontend"
GET_HANDLER_SUPPORT="git"
PKG_TOOLCHAIN="cmake"
```

Include `kk-game-box` in `projects/ROCKNIX/packages/rocknix/package.mk`:
```makefile
PKG_DEPENDS_TARGET="toolchain autostart kk-game-box"
```

This installs:
- `/usr/bin/kk-game-box`
- `/usr/bin/kk-game-box-session.sh`
- `/usr/share/kk-game-box/assets/{fonts/NotoSans-*.ttf, logo-icon.png, systems/*.jpg}`

### Native Retro Assets & Runtime SVG Logos
- **3D Studio Backdrops (`assets/systems/*.jpg`):** Unbranded `640×360` studio hardware renders bundled right into `/usr/share/kk-game-box/assets/systems/` (and overridable in `/storage/.config/kk-game-box/assets/systems/`).
- **Official White Console Logos:** Rasterized dynamically at 2× via `SDL2_image`'s `IMG_LoadSizedSVG_RW` from ROCKNIX's built-in `/usr/share/themes/es-theme-art-book-next/_inc/systems/logos/<theme>.svg` (overridable via `KK_RETRO_LOGOS_DIR`).
- **Dual-Root ROM Storage:** `kk-game-box` scans both `/storage/roms` (TF2 card or single-SD bind mount) and `/storage/games-internal/roms` (boot card internal storage), deduplicates by `(st_dev, st_ino)` inode so single-SD bind-mounted systems never show duplicates, caches metadata in `/storage/.cache/kk-game-box/retro_index.json`, and launches games directly via `/usr/bin/runemu.sh` using the default emulator/core from `/usr/config/emulationstation/es_systems.cfg`.
- **FFmpeg Video Previews:** `CMakeLists.txt` auto-detects `libavformat`, `libavcodec`, `libavutil`, `libswscale`, and `libswresample` (FFmpeg 8 compatible) and compiles in-app `.mp4` preview playback when present (`KK_HAVE_FFMPEG`).

---

## 2. Boot Session Wrapper (`start_es.sh`)

In `projects/ROCKNIX/packages/ui/emulationstation/sources/start_es.sh`, hand off to `kk-game-box-session.sh` right after `scanout_reset_stale`:

```bash
if [ -x /usr/bin/kk-game-box-session.sh ]; then
  exec /usr/bin/kk-game-box-session.sh
fi

emulationstation --log-path /var/log --no-splash
```

When a user confirms **`Settings → Advanced Mode`** (EmulationStation), `kk-game-box` exits with code `42`, `kk-game-box-session.sh` runs EmulationStation (or `retro_command` from `config.json`), and exiting EmulationStation returns straight to **KK Game Box**. Native Retro games launch directly inside the **`Retro`** tab via `/usr/bin/runemu.sh` without leaving `kk-game-box`.

---

## 3. Sleep & Wake Hooks (`sleep.sh`)

In `projects/ROCKNIX/packages/sysutils/sleep/sources/sleep.sh`:

- **`pre)`** (immediately **before** `rocknix-games-freeze freeze` and `wifictl disable`):
  ```bash
  if pgrep -x kk-game-box >/dev/null 2>&1; then
    log $0 "Notifying kk-game-box of pre-sleep."
    pkill -USR1 -x kk-game-box 2>/dev/null || true
    sleep 0.6
  fi
  ```
- **`post)`** (immediately **after** `rocknix-games-freeze thaw`):
  ```bash
  if pgrep -x kk-game-box >/dev/null 2>&1; then
    log $0 "Notifying kk-game-box of post-wake."
    pkill -USR2 -x kk-game-box 2>/dev/null || true
  fi
  ```

*Why before `wifictl disable`?* So Moonlight disconnects cleanly over active Wi-Fi without leaving half-open sockets on the host, while keeping the remote game running for `Welcome Back` resume.

---

## 4. Launch Hint OSD (`mako-notify`)

In `projects/ROCKNIX/packages/apps/mako-notify/config/config`, set:
```ini
max-visible=1
layer=overlay
format=<b>%s</b>
font=Sans Bold 18
text-color=#F8FAFC
text-alignment=center
background-color=#111722F0
border-color=#F5A623
border-size=2
border-radius=14
padding=14,22
margin=24
ignore-timeout=1
default-timeout=4000
anchor=bottom-center
width=520
```
`format=<b>%s</b>` is required because ROCKNIX's `mako-notify` sets both `summary` and `body` to `argv[1]`.

---

## 5. Keeping Secrets Out of Git (Prebake & SD Provisioning)

Never commit Wi-Fi passwords, Moonlight `key.pem`, or `wake_token` to your ROCKNIX fork. See the full [Secrets & Provisioning Guide](secrets-and-provisioning.md) for the exact file layout, redacted examples, permissions, and key-generation commands:

- **Option A — Generic Base Image + Post-Flash Provisioning & Optional Boot-Card ROMs (Recommended for Friends & Multi-Device Fleets):**
  - **Linux single-pass (`tools/burn-sd.sh`):** Burns `.img.gz`, stages FAT32 `ROCKNIX/kk-provision/`, expands `STORAGE` offline (`parted` + `e2fsck` + `resize2fs` + `tune2fs -U random`), removes `.please_resize_me`, and pre-populates `STORAGE/games-internal/roms/` while keeping `.config`/`.cache`/`.configured` absent so ROCKNIX runs full clean first-boot initialization + `/flash/kk-provision/` ingestion on Boot 1.
  - **Cross-platform FAT32-only (`tools/provision-sd.sh --boot`):** Flash `.img.gz`, leave unexpanded `STORAGE` untouched for on-device `fs-resize`, and stage `config.json`, `brand-icon.png`, Moonlight certs, optional `wake_token`, and optional Wi-Fi profile into `ROCKNIX/kk-provision/`. After first-boot `fs-resize`, `kk-game-box-session.sh` ingests the files into `/storage/` (`0600`) and deletes `/flash/kk-provision/`.
- **Option B — Local Out-of-Tree Prebake (`~/.rocknix/options`):**
  Point `LOCAL_PREBAKE_DIR` to a `chmod 700` local folder outside Git so `rocknix/package.mk` + `userconfig-setup` inject per-owner SSH keys, Wi-Fi, `config.json`, `brand-icon.png`, Moonlight certs (`#quitappafter = false` in `moonlight.conf`), and `wake_token` (`chmod 600`) on first boot.

---

## 6. Out-of-Tree Build Commands

Keep large build artifacts out of your Git checkout via `~/.rocknix/options`:
```bash
BUILD_DIR="/mnt/build/rocknix"
SOURCES_DIR="/mnt/build/rocknix/sources"
TARGET_DIR="/mnt/build/rocknix/target"
CCACHE_DIR="/mnt/build/ccache"
```

- **Fast incremental `kk-game-box` rebuild (~25s once toolchain/SDL2 are built):**
  ```bash
  PROJECT=ROCKNIX DEVICE=RK3566 ARCH=aarch64 ./scripts/clean kk-game-box
  PROJECT=ROCKNIX DEVICE=RK3566 ARCH=aarch64 ./scripts/build kk-game-box
  ```
- **Fast targeted image repack (~4–9 min — preserves warm toolchain/emulators/lib32 caches):**
  Do **not** run full `make RK3566` / `make RK3326` for incremental edits (`make <DEVICE>` cleans `emulators`, `box86`, `lib32`, `arm`, and `kernel-firmware`). Clean only the modified packages and call `scripts/image mkimage` directly:
  ```bash
  DEVICE_ROOT=RK3566 PROJECT=ROCKNIX DEVICE=RK3566 ARCH=aarch64 ./scripts/clean kk-game-box quirks
  DEVICE_ROOT=RK3566 PROJECT=ROCKNIX DEVICE=RK3566 ARCH=aarch64 ./scripts/image mkimage
  ```
  *(For a single-file DTS change in `linux`, copy the updated `.dts` into the warm `build/linux-*/arch/arm64/boot/dts/...` tree and remove only `.stamps/linux/build_target` + `image/.stamps/linux/install_target` before `mkimage` so kernel `.o` files are reused.)*
- **Initial cold build (first time only, before caches exist):**
  ```bash
  make RK3566   # Covers RG503 & RG353P
  make RK3326   # Covers RG351V & ODROID-Go Super
  ```
- **Do not wipe `BUILD_DIR/build.ROCKNIX-*` between iterations** — keeping it warm avoids multi-hour toolchain/Mesa/SDL2 rebuilds.

---

## 7. Hardware OS Quirks & Clean-Boot QA Gate

Keep **`kk-game-box` C++ and prebake 100% device-agnostic** — hardware-specific fixes belong in ROCKNIX DTS/quirks (e.g., `rk3326-anbernic-rg351v.dts` `hp-det-gpios = GPIO_ACTIVE_LOW`, `gamecontrollerdb.txt` keeping `rightstick:b9,rightx:a2,righty:a3` for sibling devices, aligned SDL3 PPSSPP `controls.ini` with `SELECT+START` exit, `075-dpad-volbright` using `[F]` `BTN_TR2` instead of `L1` `BTN_WEST`, `KK_HOTKEY_MENU_KEY="BTN_TR2"`, and `system.cfg` non-empty `sort_settings` / `chksysconfig` guards).

Before rebuilding any firmware image:
1. **Audit all consumers** of any shared config you edit (`gamecontrollerdb.txt`, ALSA UCM, `input_sense`, `system.cfg`) across frontend, `moonlight-embedded`, `RetroArch`, standalone emulators (`PPSSPP`, `DraStic`, `OpenBOR`, `ScummVM`), and sibling devices sharing the same controller GUID or DTSI.
2. **Verify live on real hardware first** across all 4 modes (Frontend, RetroArch, standalone emulators, Moonlight streaming) plus hardware audio/jack, volume/brightness buttons, and sleep/wake.
3. **Verify the flashed image on a fresh cold boot** (never trusting a manually patched live state or OTA `.tar` upgrade) after clean-boot initialization and `/flash/kk-provision/` ingestion.
