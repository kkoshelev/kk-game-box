# User Guide & Visual UX Walkthrough

This guide shows what **KK Game Box** looks like in daily use (using real screenshots captured directly from the compiled C++ app) across its offline-first top-level navigation: **`Retro` → `[↓]` *(when downloading)* → [`Streaming`] → `Settings` → `Help`**.

- **Offline-first by default (`Auto`):** A clean install boots directly into **`Retro`** with zero prebaked secrets so local games are immediately playable with zero Wi-Fi walls, showing **`(X) Connect Server`** to join any `kk-game-server` anytime. When Wi-Fi is off (or no streaming servers are configured), the **`Streaming`** tab stays hidden (`Retro · Settings · Help`), the top-bar Wi-Fi icon stays calm muted gray, and zero background server checks run.
- **Dynamic `[↓]` Downloads tab:** Appears automatically as a compact animated progress ring + count badge only while 1 or more Store downloads are active, queued, paused, or failed — disappearing cleanly as soon as everything finishes so the header stays uncluttered on `640×480` and `854×480` screens.
- **Optional `Streaming` tab (`Settings → Streaming`):** Choose **`Auto`** *(default: appears only when Wi-Fi is connected and ≥1 server is configured)*, **`Always Show`**, or **`Always Hide`** *(pure offline retro console — hides both the tab and the disconnected Wi-Fi icon)*.

---

## Story 1 — Standalone Mode: Instant Offline Boot & Native Retro Games (`Retro`)

Out of the box (with **no server required**), **KK Game Box** works like a clean, simplified EmulationStation: power on the handheld and it lands straight in **`Retro`** in under a second — no Wi-Fi required — scanning local ROMs from **both** your TF2 game card (`/storage/roms`) and optional boot-card internal storage (`/storage/games-internal/roms`).

### System Picker (`Last Played` → `Favorites` → A–Z)
Only populated systems appear. Each card pairs an unbranded 3D studio hardware render with ROCKNIX's crisp pure-white vector console logo — softly faded on unselected cards and popping into natural studio color + gold glow when highlighted:

| Wide 16:9 (`4×2` Grid — RG503, Offline `Auto`) | Compact 4:3 (`2×3` Grid — RG353P / RG351V) |
| :---: | :---: |
| ![Wide Retro Systems](images/wide-retro.png) | ![Compact Retro Systems](images/compact-retro.png) |

### Game List, Video Previews & Descriptions
Inside any system, press **`(A)`** to launch immediately via ROCKNIX's default core (`runemu.sh` — zero core pickers or emulator menus):
- **Fast browsing:** 10 rows on Wide / 8 rows on Compact, `3 / 135` position counter, and **`L2` / `R2`** A–Z letter jump.
- **In-app `.mp4` video preview:** After pausing ~1.2s on a game with scraped video, the preview plays cleanly inside the box-art frame at low volume (~30%); press **`(X)`** anytime to toggle Mute/Unmute immediately.
- **Deduplicated dual-SD browsing:** If the same game exists on both TF2 and TF1, **`Retro`** shows a single clean entry marked with a **`2 copies`** badge (while **`Manage Storage`** lists each physical copy tagged `TF2` / `TF1` so you can delete the duplicate cleanly).
- **ScummVM & directory games:** Downloading directory-based games (such as ScummVM) from the Store automatically extracts the archive, registers the game entry, and makes it playable immediately.
- **Descriptions & Favorites:** 4-line auto-scrolling summary right below the box art, **`START`** for a scrollable full-description modal (with **`(X) Delete ROM`**), and **`(Y)`** to toggle Favorite ★.

| Wide 16:9 Game List | Compact 4:3 Game List |
| :---: | :---: |
| ![Wide Retro Game List](images/wide-retro-games.png) | ![Compact Retro Game List](images/compact-retro-games.png) |

![Retro Game Full Info Modal](images/wide-retro-info.png)

---

## Story 2 — With `kk-game-server`: Online Retro Game Store, Downloads & Storage Management

Once connected to a self-hosted **[`kk-game-server`](https://github.com/kkoshelev/kk-game-server)** (via **`(X) Connect Server`** + QR code), a cool-blue **`(X) Game Store`** pill appears in **`Retro`** (and **`SELECT`** inside any local system's game list jumps directly into that platform's Store games!).

### A. Entering Game Store (Hardware-Filtered & Emulator-Verified)
- **Zero frustration:** The Store automatically filters platforms by your handheld's **hardware tier** (`Tier 1` on RK3326 handhelds like RG351V / ODROID-Go Super; `Tier 2` on RK3566 handhelds like RG503 / RG353P) **and** verifies installed emulators/cores in `es_systems.cfg`, so unplayable platforms never appear.
- **Preserved platform focus:** Pressing **`(X)`** from Retro focuses the exact same platform in Game Store (and **`(B)`** returns focus to that platform in local Retro). Jumping from inside a local game list via **`SELECT`** opens that platform's Store game list directly and restores your local cursor when you press **`(B)`**.
- **Bandwidth-friendly caching:** Systems (`ETag` + `304`), paginated game lists (64-entry RAM + disk cache), full game details (256-entry RAM + disk cache), and box art / video clips (`100 MB` disk LRU) are all cached so scrolling back and forth or re-entering platforms uses zero redundant Wi-Fi traffic.

![Retro Ready With Game Store Pill and Animated Downloads Tab](images/wide-retro-store-ready.png)

| Wide 16:9 Store Systems (`RK3566` Tier 2) | Compact 4:3 Store Systems (`RK3326` Tier 1) |
| :---: | :---: |
| ![Wide Store Systems](images/wide-store-systems.png) | ![Compact Store Systems](images/compact-store-systems.png) |

### B. Browsing, Searching, Video Previews & Rapid 1-Click Queueing
Inside any Store system (or global cross-system search via **`SELECT`**):
- **Fast 1-click queueing:** Press **`(A)`** on any available game to queue it immediately with zero modal popups — scroll `Down → A → Down → A` to queue multiple games in seconds. Pressing **`(A)`** on a `QUEUED` item unqueues it; pressing **`(A)`** on an **`Installed`** game launches it directly.
- **Instant previews before downloading:** Full metadata, box art, and `.mp4` video previews load automatically on hover (showing a subtle `VIDEO...` badge while buffering, and replaying instantaneously from disk cache on revisit; press **`(X)`** to mute/unmute).
- **Large-library navigation (20k+ ROMs):** **`L2` / `R2`** jumps A–Z via server-indexed letter offsets, **`(Y)`** toggles **`Filter: All`** ↔ **`Filter: Not Installed`**, **`SELECT`** opens the gamepad Search keyboard, and **`START`** opens the full game description modal.

![Wide 16:9 Store Games List](images/wide-store-games.png)

| ODROID-Go Super (`854×480`, 8-Row Fit) | Compact 4:3 (`640×480`) |
| :---: | :---: |
| ![OGS Store Games](images/ogs-store-games.png) | ![Compact Store Games](images/compact-store-games.png) |

### C. Dynamic `[↓]` Downloads Tab & Live Progress in Local `Retro`
- **Background sequential downloads:** Downloads stream 1 at a time to atomic `.part` files (with multi-disc `.m3u` support), **pause automatically** whenever you launch a Retro game or Moonlight stream, and persist box art, video preview, and `gamelist.xml` alongside the ROM so completed games work **100% offline** in both KK Game Box and EmulationStation.
- **Visible in local `Retro` right away:** Active and queued downloads appear immediately in local **`Retro`** — even if it's the **very first game** for a platform with zero local ROMs yet — and become playable in-place the moment each download finishes (no waiting for the rest of the queue).
- **Direct hotkeys on `[↓]`:** **`(X)`** Cancel active download / Remove queued item · **`(Y)`** Cancel All (confirmation-guarded) · **`(A)`** Retry failed item.

![Wide 16:9 Downloads Tab](images/wide-downloads.png)

| ODROID-Go Super (`854×480`) | Compact 4:3 (`640×480`, 5-Tab Header Fit) |
| :---: | :---: |
| ![OGS Downloads Tab](images/ogs-downloads.png) | ![Compact Downloads Tab](images/compact-downloads.png) |

### D. Safe Local ROM Deletion, Storage Guard & Offline Fallback
- **Low-space guard:** Queueing checks SD free space against all pending downloads plus a `256 MB` safety reserve and shows a clear inline notice if space is low.
- **Dual-card download target picker (dual-SD handhelds only):** When two distinct SD cards (`TF2` + `TF1`) are mounted, **`Settings → Retro Library → Download Storage`** (and **`(Y)`** inside **`Manage Storage`**) lets you choose **`Auto (TF2 → TF1)`** *(default: fills external TF2 first and automatically spills to internal TF1 if TF2 runs out of room)*, **`External (TF2)`**, or **`Internal (TF1)`**, and `Manage Storage` tags each game with `TF2` or `TF1`. On single-card handhelds, this picker stays hidden automatically.
- **Safe deletion (saves always kept):** Delete any local game via **`(X)` Delete ROM** inside its **`START` Info** modal, or clean up large CD/ISO titles quickly in **`Settings → Retro Library → Manage Storage`** (sorted largest-first). Deletion removes the ROM (and `.m3u` companion discs) + updates `gamelist.xml` while **never touching save files or savestates** (`.srm`, `.sav`, `.mcr`, `.state*`).
- **Offline / unreachable catalog:** If the Store server is unreachable or unauthorized, KK Game Box shows a plain-language notice with **`(Y)` Retry** and **`(B)` Back to Retro** while keeping your local library 100% playable.

| `Settings → Retro Library` (`Download Storage` Picker) | `Settings → Retro Library → Manage Storage` |
| :---: | :---: |
| ![Settings Retro Library Download Storage](images/wide-settings-retro.png) | ![Compact Manage Storage](images/compact-manage-storage.png) |

| Safe ROM Delete Confirmation (Saves Kept) | Low SD Storage Notice |
| :---: | :---: |
| ![Retro Delete Confirm](images/wide-retro-delete.png) | ![Store Low Space Toast](images/wide-store-lowspace.png) |

![Store Unavailable Fallback](images/wide-store-offline.png)

---

## Story 3 — With `kk-game-server`: Seamless PC Game Streaming (`Streaming`)

When your handheld has PC Streaming enabled on **`kk-game-server`** and Wi-Fi is connected, the **`Streaming`** tab appears cleanly between `Retro` and `Settings` (`Retro · Streaming · Settings · Help`). **KK Game Box** automatically pairs Moonlight with your assigned PCs/VMs in the background and syncs your unified PC game library + portrait box art (or anytime you press **`(Y) Refresh`**).

- **Normal card (`PC 1` badge):** Ready to launch immediately with **`(A)`**.
- **Emerald `RUNNING • PC 2` ribbon:** This exact game is currently running — press **`(A)`** to resume instantly, or **`(X)`** to quit it cleanly right from the library.
- **Amber `IN USE • PC 2` ribbon:** Another game is active on that server (see Story 4).

### Wide 16:9 Layout (Anbernic RG503 `960×544` & ODROID-Go Super `854×480`)
![Wide 16:9 Streaming Library](images/wide-home.png)

![ODROID-Go Super 854x480 Streaming Library](images/ogs-home.png)

### Compact 4:3 Layout (Anbernic RG353P / RG351V — `640×480`)
Smaller 3.5" screens automatically switch to 3 large, breathable posters with compact 4-tab spacing and oversized typography so titles and badges stay readable at arm's length:

![Compact 4:3 Streaming Library](images/compact-home.png)

### Plain-Language Streaming Status & Diagnostics
If PC games cannot be loaded, **KK Game Box** explains *why* in plain, non-technical language (no raw HTTP/TLS error codes) — covering invalid/revoked access tokens, server offline/unreachable, console not paired, server sleeping (with one-button **`(A)` Wake**), or offline `Always Show` (with one-button **`(A)` Open Wi-Fi Settings**):

| Invalid / Revoked Access Token | Server Offline / Unreachable |
| :---: | :---: |
| ![Console Access Not Authorized](images/wide-streaming-unauth.png) | ![Streaming Server Unavailable](images/wide-streaming-down.png) |

---

## Story 4 — Zero-Touch Server Enrollment, Settings & Multi-Profile Wi-Fi (`Settings`)

All console configuration lives in one clean **`Settings`** hub with seven focused entries:
1. **`Wi-Fi & Network`** — Multi-profile Wi-Fi list + big-key gamepad keyboard + live IP address.
2. **`Server & Account`** — Zero-touch RFC 8628 server enrollment (enter server URL → scan QR or type `ABCD-EFGH` code in Web Admin → auto-saves scoped token, server-controlled title & brand icon, and auto-pairs Moonlight hosts in the background), live automatic permission/branding sync (`GET /api/devices/me`), and **`Leave Server`** (revokes token server-side and resets branding back to defaults).
3. **`Streaming`** — Choose `Streaming Tab` (`Auto` / `Always Show` / `Always Hide`), `Quality Preset`, `4s Launch Menu Tip`, and `Performance HUD` (stream-tuning rows collapse automatically in `Always Hide` pure-offline mode).
4. **`Display & Audio`** — Screen Brightness and Speaker Volume.
5. **`Retro Library`** — Rescan ROMs, open **`Manage Storage`** (largest-first ROM cleanup keeping saves), pick **`Download Storage`** (`Auto (TF2 → TF1)` / `External (TF2)` / `Internal (TF1)`), and toggle video previews / default preview mute.
6. **`Advanced Mode`** — Confirmation-guarded handoff to full EmulationStation (exiting EmulationStation returns straight to KK Game Box).
7. **`System`** — Device info, Sleep, Reboot, and Power Off.

| Wide 16:9 Settings Hub | Compact 4:3 Settings Hub |
| :---: | :---: |
| ![Wide Settings Hub](images/wide-settings.png) | ![Compact Settings Hub](images/compact-settings.png) |

### Zero-Touch Server Enrollment & Server-Controlled Branding
Connect a clean handheld to any [`kk-game-server`](https://github.com/kkoshelev/kk-game-server) in seconds via **`(X) Connect Server`** on the Retro tab or **`Settings → Server & Account`**:
- Enter your server URL, then scan the QR code or approve the 8-character code in Web Admin.
- Once approved, **KK Game Box** saves its scoped Bearer token (`chmod 600`), pulls the server's handheld title, host label, and brand icon automatically (`ETag`/`304`), silently auto-pairs allowed streaming hosts via `:pairClient`, and stays in sync whenever an admin updates scopes, servers, or branding.
- Choosing **`Leave Server`** revokes the device token immediately and restores clean default branding while keeping all local Retro ROMs and saves untouched.

| `Settings → Server & Account` | RFC 8628 QR & Code Enrollment |
| :---: | :---: |
| ![Server and Account](images/wide-settings-server.png) | ![Device Enrollment QR Code](images/wide-enroll-code.png) |

| Leave Server Confirmation | Retro-Only Scope Notice |
| :---: | :---: |
| ![Leave Server Confirmation](images/wide-leave-server.png) | ![Retro-Only Streaming Scope](images/wide-streaming-scope.png) |

| `Settings → Streaming` (`Auto` Expanded) | `Settings → Streaming` (`Always Hide` Offline Mode) |
| :---: | :---: |
| ![Streaming Settings Auto](images/wide-settings-streaming.png) | ![Streaming Settings Always Hide](images/wide-settings-streaming-hide.png) |

### Multi-Profile Wi-Fi & Big-Key Keyboard
Multiple Wi-Fi networks are saved natively by NetworkManager, so moving between home, friends' houses, and hotspots reconnects with zero retyping. Connecting inside `Settings → Wi-Fi` makes the **`Streaming`** tab appear automatically in `Auto` mode without interrupting your current screen.
- **`(A)`** Connect (instant for saved networks; opens keyboard for new networks) · **`START`** Quick-connect
- **`(X)`** Disconnect active network or Forget a saved network · **`(Y)`** Rescan nearby networks

![Wide 16:9 Wi-Fi Setup](images/wide-wifi.png)

| Compact Step 1: Network List | Compact Step 2: Big-Key Password Keyboard |
| :---: | :---: |
| ![Compact Wi-Fi List](images/compact-wifi-list.png) | ![Compact Wi-Fi Keyboard](images/compact-wifi-kbd.png) |

### Confirmation-Guarded Advanced Mode (EmulationStation)
Full EmulationStation remains installed for power users, safely tucked behind **`Settings → Advanced Mode`** with an explicit confirmation prompt so friends never land there by accident:

![Advanced Mode Confirmation](images/wide-settings-advanced.png)

---

## Story 5 — Auto-Waking a Sleeping Host & Switching Games on a Busy Server

### Waking a Sleeping PC / Server
If your gaming PC or VM host is asleep/powered off, pressing **`(A)`** on any cached game automatically sends a wake request through **`kk-game-server`**, displays live progress + the hotkey reminder, and launches the game automatically as soon as the host comes online:

![Waking Host Modal](images/wide-waking.png)

### Picking a Different Game on an `IN USE` Server
If `PC 2` is already running *Crimson Horizon* and you select *Iron Crown*, **KK Game Box** offers three clear actions:
1. **`Switch to Iron Crown`** — cleanly closes *Crimson Horizon*, waits for the server to clear, and launches *Iron Crown*.
2. **`Join Crimson Horizon`** — connects directly into the active session (for multi-client Apollo/Vibepollo hosts).
3. **`Cancel`** — returns to the library.

![Server In Use Modal](images/wide-inuse.png)

---

## Story 6 — Zero-Disconnect In-Game Menu, Sleep/Wake Resume & Help

### Mid-Game Overlay (`[F]` or `Hold SELECT + START`)
When PC streaming starts, a crisp 4-second hint at the bottom of the screen reminds you which button opens the **Game Menu** (`[F]` on devices with a Function key, `Hold SELECT + START` for 1.2s on RG503).

Opening the menu keeps your game running underneath:
- **`Resume Game`** hides the overlay instantly (`0 ms` reconnect).
- Change **Quality / Bitrate** (`Auto` / `Low` / `Balanced` / `High` / `Max`) and the top button flips to **`Apply & Resume`**, seamlessly reattaching at the new bitrate without killing your game.
- Adjust **Brightness** & **Volume** live, **`Quit Game`** cleanly, **`Sleep Console`**, or **`Power Off`**.

| Wide 16:9 Slide-Out Drawer | Compact 4:3 Centered Modal |
| :---: | :---: |
| ![Wide In-Game Menu](images/wide-gamemenu.png) | ![Compact In-Game Menu](images/compact-gamemenu.png) |

### Tap Power (Sleep) → Wake → `Welcome Back`
Tapping the **Power** button (or choosing **`Sleep Console`**) disconnects Moonlight cleanly *without* closing your remote game. When you wake the handheld, **`Welcome Back`** appears immediately while Wi-Fi reconnects:
- **`(A) Resume <Game>`** jumps straight back into gameplay as soon as Wi-Fi is back.
- **`(B)`** or **`Library (Keep Running)`** drops immediately to the Games library.
- **`Quit Game & Return to Library`** closes the remote game to free the GPU.

![Welcome Back Sleep Resume Modal](images/wide-resume.png)

### Context-Aware Controls & Help Tab (`Help`)
Adapts automatically to your device and connection state — showing **Retro-first shortcuts** and instant-resume sleep when offline, and adding the device-accurate in-game streaming menu hotkey when `Streaming` is visible:

| Offline (`Auto` / `Always Hide`) | Online (`Streaming` Visible) |
| :---: | :---: |
| ![Offline Controls and Help](images/compact-help-offline.png) | ![Online Controls and Help](images/compact-help.png) |

---

## Complete Controller Reference

| Input | Action |
| :--- | :--- |
| **`L1` / `R1`** | Switch between visible top tabs (`Retro` / `[↓]` / `[Streaming]` / `Settings` / `Help`) |
| **`D-Pad` / `Left Stick`** | Navigate Retro & Store systems/lists, Downloads, Streaming cards, Settings, Wi-Fi lists, OSK keys, and modals |
| **`L2` / `R2`** | Jump alphabetically (A–Z) inside local Retro or Store game lists (server-indexed in Store) |
| **`(A)`** | Launch local Retro game, 1-click Queue / Unqueue / Play in Store, Retry failed download, Play / Resume PC stream, open Settings item, confirm modal, connect Wi-Fi |
| **`(B)`** | Back / Cancel / Close overlay / Return from Store to local Retro (restoring focus) or Settings hub |
| **`(X)`** | Open **Game Store** (`Retro` systems), Cancel/Remove item (`[↓]` Downloads), Delete ROM (`START` Info modal / `Manage Storage`), Quit **`RUNNING`** PC game, Mute/Unmute video preview, or Disconnect / Forget Wi-Fi |
| **`(Y)`** | Rescan ROMs (`Retro` systems), Toggle Favorite ★ (`Retro` games), Refresh Store (`Store` systems), Filter `All` ↔ `Not Installed` (`Store` games), Cancel All (`[↓]` Downloads), Refresh PC games (`Streaming`), or Rescan Wi-Fi |
| **`SELECT`** | Jump straight into **Game Store** for current platform (`Retro` game list), or open **Search** keyboard (`Store` systems / games) |
| **`START`** | Open full description modal (`Retro` / `Store` game list), submit Store search, or Quick-connect (`Settings → Wi-Fi`) |
| **`[F]`** *(RG353P / RG351V / OGS)* or **`Hold SELECT + START` (1.2s)** *(RG503)* | Open / close the In-Game Menu during PC game streaming |
| **`Power (Tap)`** | Sleep handheld (instant resume offline; pauses remote game for resume while streaming) |
| **`Power (Hold)`** | Quit active remote game cleanly & power off handheld |
