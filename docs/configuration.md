# Configuration Reference

**KK Game Box** loads its configuration from `/storage/.config/kk-game-box/config.json` by default. You can override this path via:
- CLI flag: `kk-game-box --config /path/to/config.json`
- Environment variable: `KK_GAME_BOX_CONFIG=/path/to/config.json`

See [config.example.json](../config.example.json) for a ready-to-edit template, [config.schema.json](config.schema.json) for formal validation, and [Secrets & Provisioning Guide](secrets-and-provisioning.md) for where private keys, tokens, and Wi-Fi credentials live (with redacted examples).

---

## Top-Level Fields

| Field | Type | Default | Description |
| :--- | :--- | :--- | :--- |
| `app_title` | string | `"KK Game Box"` | Title shown in the top bar, window title, and OSD notifications. Automatically synced from `kk-game-server` (`branding.handheld_title` → `appTitle`) on join/live sync and reset to `"KK Game Box"` on **Leave Server**. |
| `host_label` | string | `"Server"` | Friendly host name shown in wake/sleep banners. Automatically synced from `branding.hostLabel` when enrolled and reset on **Leave Server**. |
| `brand_icon_path` | string | `""` | Optional absolute path to a custom PNG/JPEG/WebP brand icon. Automatically downloaded and hot-swapped from the server's `branding.iconUrl` (cached in `<cache_dir>/brand/` with `ETag`/`304`) when enrolled, and reset to bundled `logo-icon.png` on **Leave Server**. |
| `config_dir` | string | `"/storage/.config/kk-game-box"` | Directory for `config.json`, `wake_token` (`chmod 600`), and burn-after-read `provision.json`. |
| `cache_dir` | string | `"/storage/.cache/kk-game-box"` | Directory for cached `catalog.json`, portrait covers (`covers/`), server brand icon (`brand/`), Retro index (`retro_index.json`), Store API cache (`store-api/`, max `16 MB`), and Store media cache (`store-media/`, max `100 MB`). |
| `moonlight_cert_dir` | string | `"/storage/.cache/moonlight"` | Directory containing paired `client.pem`, `key.pem`, and `uniqueid.dat`. |
| `moonlight_bin` | string | `"/usr/bin/moonlight"` | Path to the `moonlight-embedded` binary. |
| `gamecontrollerdb_path` | string | `"/storage/.config/SDL-GameControllerDB/gamecontrollerdb.txt"` | SDL gamecontroller mapping file passed to Moonlight (loaded last by `kk-game-box` so user overrides take precedence). |
| `hotkey_menu_key` | string | `""` | Optional Linux evdev key name/code for dedicated `[F]` menu button (e.g., `"BTN_TR2"`, `"KEY_F1"`). Falls back to `KK_HOTKEY_MENU_KEY` env or `BTN_BACK`/`KEY_F1`/`KEY_HOMEPAGE`. |
| `hotkey_select_key` | string | `""` | Optional evdev key name/code for `SELECT` in `Hold SELECT + START` combo. Falls back to `KK_HOTKEY_SELECT_KEY` env, ROCKNIX `system.cfg` `key.hotkey.b`, or `BTN_SELECT`. |
| `hotkey_start_key` | string | `""` | Optional evdev key name/code for `START` in `Hold SELECT + START` combo. Falls back to `KK_HOTKEY_START_KEY` env, ROCKNIX `system.cfg` `key.hotkey.c`, or `BTN_START`. |
| `wifi_interface` | string | `"wlan0"` | Wireless interface name used by `nmcli`. |
| `retro_command` | string | `"/usr/bin/emulationstation --log-path /var/log --no-splash"` | Command launched by `kk-game-box-session.sh` when entering **Advanced Mode** (EmulationStation, exit code `42`). |
| `retro_es_systems_cfg` | string | `"/usr/config/emulationstation/es_systems.cfg"` | Path to ROCKNIX/EmulationStation `es_systems.cfg` used to resolve system names, theme SVG IDs, default emulators, and cores. |
| `retro_roms_dirs` | string[] | `["/storage/roms", "/storage/games-internal/roms"]` | Ordered ROM root directories scanned for native **Retro** games (deduplicated by `(st_dev, st_ino)` inode so single-SD bind mounts are scanned once; supports both TF2 card and boot-card internal storage). |
| `retro_video_previews` | bool | `true` | Play scraped `.mp4` game preview clips inside the Retro game list after ~1.2s hover (requires FFmpeg build). |
| `retro_video_muted` | bool | `false` | Mute Retro video preview audio by default (`false` = low ~30% volume; toggled live anytime via **`(X)`**). |
| `download_storage_mode` | string | `"auto"` | Target storage card for Game Store downloads on dual-SD handhelds: `"auto"` (External TF2 `/storage/roms` first, automatically spilling to Internal TF1 `/storage/games-internal/roms` if TF2 is full/unavailable), `"external"` (TF2 only), or `"internal"` (TF1 only). The UI picker in `Settings → Retro Library` and `(Y)` in `Manage Storage` appears automatically only when two distinct SD cards are mounted. |
| `server_url` | string | `""` | Enrolled `kk-game-server` base URL (e.g., `"https://play.example.com"`). |
| `enrolled_device_name` | string | `""` | Authoritative device name assigned during server enrollment and synced via `GET /api/devices/me`. |
| `tier_override` | int | `0` | Optional server-assigned hardware tier override (`0` = auto-detect from device profile, `1–3` = override). |
| `scope_retro` | bool | `true` | Server-assigned Retro Game Store scope (live-synced via `GET /api/devices/me`). |
| `scope_streaming` | bool | `false` | Server-assigned PC Streaming scope (live-synced via `GET /api/devices/me`; preserved as `true` for pre-AIP configs with `servers[]`). |
| `wake_api_base` | string | `""` | Base URL of an optional Companion API (e.g., `"https://stream.example.com"`). Leave empty (`""`) for **Direct Mode**. Also inherited by the Retro Game Store when `retro_api_base` is empty. |
| `wake_token` | string | `""` | Bearer token for `wake_api_base`. **Recommended:** leave blank here and store the token in `<config_dir>/wake_token` (`chmod 600`). |
| `retro_api_base` | string | `""` | Optional separate base URL for the `/api/retro/*` Game Store API (see [Retro Store API Spec](retro-store-api.md)). Leave empty (`""`) to inherit `wake_api_base`. |
| `retro_token` | string | `""` | Optional separate Bearer token for `retro_api_base`. **Recommended:** leave blank and use `<config_dir>/retro_token` (`chmod 600`) or inherit `wake_token`. |
| `retro_store_enabled` | bool | `true` | Enable or disable the **`(X)` / `SELECT` Game Store** entry points on the `Retro` tab. |
| `wake_eta_secs` | int | `90` | Expected wake/boot time in seconds for the wake progress bar (`10–300`). |
| `streaming_tab_mode` | string | `"auto"` | Controls `Streaming` tab visibility: `"auto"` (show only when Wi-Fi is connected **and** `servers` is non-empty), `"show"` (always visible), or `"hide"` (pure offline retro mode; hides tab, hides disconnected Wi-Fi icon, and disables background server checks). |
| `quality_preset` | string | `"Auto"` | Default preset: `"Auto"`, `"Low"`, `"Balanced"`, `"High"`, or `"Max"`. |
| `custom_bitrate_kbps` | int | `0` | Custom bitrate in kbps (`0` = use `quality_preset`). |
| `target_fps` | int | `60` | Stream frame rate (`30` or `60`). |
| `show_stats_hud` | bool | `false` | Show optional FPS/bitrate overlay info. |
| `show_launch_osd` | bool | `true` | Show the 4-second hotkey reminder pill when launching a stream. |

---

## `servers` Array

Configure zero or more Sunshine, Apollo, or Vibepollo streaming hosts (set `"servers": []` for a pure offline retro console — in `Auto` mode, the `Streaming` tab stays hidden even when Wi-Fi is connected):

```json
"servers": [
  {
    "id": "pc1",
    "label": "PC 1",
    "vm_name": "living-room-pc",
    "host": "192.168.1.50",
    "http_port": 47989,
    "https_port": 47984,
    "mac": "AA:BB:CC:DD:EE:01",
    "accent_rgb": 2282478
  }
]
```

| Field | Required | Description |
| :--- | :---: | :--- |
| `id` | Yes | Unique server identifier. When using a Companion API, must match `vms[].id`. |
| `label` | Yes | Short pill badge shown on game cards (e.g., `"PC 1"`, `"GPU 2"`). |
| `vm_name` | No | Friendly hostname for logs/diagnostics. |
| `host` | Yes | LAN IP or WAN DNS hostname. |
| `http_port` | No | GameStream HTTP port (default `47989`; offset `+10`/`+20` for additional hosts behind one WAN IP). |
| `https_port` | No | GameStream HTTPS port (default `http_port - 5`, e.g., `47984`). |
| `mac` | No | Optional MAC address (`AA:BB:CC:DD:EE:FF`) used for direct LAN Wake-on-LAN magic packets in Direct Mode. |
| `accent_rgb` | No | 24-bit RGB integer for fallback cover art gradients (e.g., `2282478` = `#22D3EE` cyan, `3462041` = `#34D399` emerald). |

---

## Per-Device Built-In Profiles

**KK Game Box** inspects `/sys/firmware/devicetree/base/model` at startup to choose layout, hotkey, and bitrate presets automatically:

| Device | Layout | Screen | Store Hardware Tier | In-Game Menu Hotkey | Default `Auto` Bitrate |
| :--- | :--- | :--- | :---: | :--- | :--- |
| **Anbernic RG503** | Wide 16:9 (4 cards) | `960×544` | Tier 2 (`RK3566`) | `Hold SELECT + START` | `15 Mbps @ 60 FPS` |
| **Anbernic RG353P** | Compact 4:3 (3 cards) | `640×480` | Tier 2 (`RK3566`) | `[F]` | `12 Mbps @ 60 FPS` |
| **Anbernic RG351V** | Compact 4:3 (3 cards) | `640×480` | Tier 1 (`RK3326`) | `[F]` | `8 Mbps @ 60 FPS` |
| **ODROID-Go Super** | Wide 16:9 (4 cards) | `854×480` | Tier 1 (`RK3326`) | `[F]` (`F3`/`F6`) | `6 Mbps @ 60 FPS` |
| **Other / Desktop** | Auto by aspect (`>= 1.50` Wide, else Compact) | Window/Panel | Tier 3 (High) | `[F]` | `15 Mbps @ 60 FPS` |
