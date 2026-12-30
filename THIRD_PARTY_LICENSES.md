# Third-Party Licenses & Notices

**KK Game Box** (`kk-game-box`) original source code, scripts, documentation, and original artwork are Copyright (c) 2026 Konstantin Koshelev and licensed under the **GNU Affero General Public License v3.0 only (`AGPL-3.0-only`)** (see [LICENSE](LICENSE)).

The third-party components listed below are **not** owned by Konstantin Koshelev, are **not** covered by `CLA.md`, and remain governed strictly by their respective original licenses and copyright notices.

---

## 1. Bundled Third-Party Assets (Included in This Repository)

### Noto Sans Fonts (`assets/fonts/NotoSans-Regular.ttf`, `assets/fonts/NotoSans-Bold.ttf`)
- **Copyright:** Copyright 2022 The Noto Project Authors (https://github.com/notofonts/latin-greek-cyrillic)
- **License:** **SIL Open Font License, Version 1.1 (`OFL-1.1`)**
- **Full License Text:** Included verbatim at [`assets/fonts/OFL.txt`](assets/fonts/OFL.txt)

---

## 2. Linked & Compile-Time External Dependencies (Not Bundled in Source)

When building or distributing `kk-game-box` binaries, the following upstream libraries are linked or included from the build environment / target OS and retain their original licenses:

| Library | Usage | Upstream License | Upstream Project |
| :--- | :--- | :--- | :--- |
| **SDL2** | Windowing, rendering, audio, gamepad input | **zlib License (`Zlib`)** | https://www.libsdl.org/ |
| **SDL2_ttf** | TrueType font rendering (via FreeType) | **zlib License (`Zlib`)** | https://github.com/libsdl-org/SDL_ttf |
| **SDL2_image** | PNG/JPEG/image loading | **zlib License (`Zlib`)** | https://github.com/libsdl-org/SDL_image |
| **libcurl** | HTTP/HTTPS API & ROM store downloads | **curl License (`curl`)** | https://curl.se/ |
| **nlohmann/json** | Header-only JSON parsing/serialization | **MIT License (`MIT`)** | https://github.com/nlohmann/json |
| **FFmpeg** *(optional, `KK_HAVE_FFMPEG`)* | In-app retro gameplay video/audio preview (`libavformat`, `libavcodec`, `libavutil`, `libswscale`, `libswresample`) | **LGPL-2.1-or-later** or **GPL-2.0-or-later / GPL-3.0-or-later** *(depends on build configuration)* | https://ffmpeg.org/ |

### Important Note on FFmpeg-Enabled Binaries & ROCKNIX Images
- In standard **ROCKNIX** firmware builds, FFmpeg is compiled with `--enable-gpl` under **`GPL-3.0-or-later`**.
- Pursuant to **Section 13 of GNU AGPLv3 and GNU GPLv3**, linking `kk-game-box` (`AGPL-3.0-only`) with `GPL-3.0-or-later` FFmpeg is explicitly permitted, and any distributed binary or firmware image linking GPLv3 FFmpeg must comply with GNU GPLv3 / AGPLv3 corresponding-source requirements.
- If `kk-game-box` is compiled without FFmpeg (`FFmpeg` not installed / `KK_HAVE_FFMPEG` disabled), FFmpeg is not linked.

---

## 3. Runtime-Invoked External Programs (Separate Processes)

At runtime on handheld Linux / ROCKNIX systems, `kk-game-box` may launch separate, independently licensed system programs (such as `moonlight-embedded`, `RetroArch`, ROCKNIX `runemu.sh`, `nmcli`, and `mako`). Those programs are not compiled or linked into `kk-game-box` and remain under their respective upstream licenses.

---

## 4. Reference Companion API Container (`examples/companion-api/`)

- `examples/companion-api/app.py` uses only the Python standard library (zero third-party Python packages).
- `examples/companion-api/Dockerfile` references the upstream `python:3.12-alpine` base image (Python Software Foundation License / Alpine Linux package licenses), which is not bundled in this repository.

---

## 5. Trademarks & Content Disclaimer

- All console names, system names, software names, and trademarks (including but not limited to Nintendo, PlayStation, Sega, Atari, Xbox, Anbernic, ODROID, ROCKNIX, Moonlight, Sunshine, Apollo, and RetroArch) are the property of their respective owners. **KK Game Box** is an independent project and is not affiliated with, sponsored by, or endorsed by any hardware or software vendor.
- System cards in `assets/systems/` are unbranded original 3D renders created without vendor logos or wordmarks.
- This repository contains **no** copyrighted game ROMs, BIOS files, encryption keys, or copyrighted game artwork/media.
