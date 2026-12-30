# Optional Retro Game Store API Specification

When a Retro catalog API is configured (`retro_api_base`, or inherited from `wake_api_base` when enabled), **KK Game Box** provides a dedicated **`Game Store`** view (entered via `(X)` from the offline `Retro` systems grid or `SELECT` from any local system's game list) with hardware-tier & installed-emulator filtering, paginated search across 20,000+ titles, multi-layer RAM/disk caching, live box art / `.mp4` previews, background downloads, and safe local storage management.

The API is deliberately minimal (**5 read-only `GET` endpoints**), follows pragmatic Google API style conventions (hierarchical resources, `-` wildcard cross-platform search, `page_size`/`page_token`/`skip`, `filter`/`order_by`, `view=BASIC|FULL`, `:download`, and AIP-193 errors), and works identically for **1 GB RAM handhelds** and **future browser-based emulators**.

---

## Authentication & Security

- **Handhelds (`kk-game-box`):** `Authorization: Bearer <token>` on every request (can reuse `wake_token` or use a standalone `retro_token` file `chmod 600`).
- **Browser clients (optional):** Reverse proxies may also allow session/SSO authentication on the same `/api/retro/*` routes.
- **No path traversal:** Backends MUST resolve game and media files strictly from an internal catalog index (e.g., SQLite) and never trust raw filesystem paths from clients.
- **Recommended reverse-proxy delivery:** Authenticate in the API service and return `X-Accel-Redirect` (NGINX) or `X-Sendfile` so ROMs, box art, and video clips stream zero-copy with **`Accept-Ranges: bytes`** (resumable downloads), **`ETag` / `304 Not Modified`**, and **`gzip`** for JSON.
- **Recommended rate limits:** `~120 req/min` (`burst=40`, HTTP `429`) for metadata/media browsing, plus per-IP concurrent download caps.

---

## Standard Error Format (AIP-193)

All `4xx`/`5xx` JSON responses use a consistent error envelope:

```json
{
  "error": {
    "code": 401,
    "status": "UNAUTHENTICATED",
    "message": "Invalid or missing bearer token."
  }
}
```

| HTTP Code | `status` | Meaning |
| :---: | :--- | :--- |
| `400` | `INVALID_ARGUMENT` | Malformed `filter`, `order_by`, or pagination token |
| `401` | `UNAUTHENTICATED` | Missing, expired, or invalid Bearer token |
| `403` | `PERMISSION_DENIED` | Device or user not authorized for this resource |
| `404` | `NOT_FOUND` | Unknown system, game, or media asset |
| `429` | `RESOURCE_EXHAUSTED` | Rate limit exceeded |

---

## Hardware Capability Tiers

To ensure users only see games that run well on their handheld, each system has a `defaultTier` and each game has a `minTier` (defaulting to its system's tier, with per-game overrides for unusually light or heavy titles). Clients filter with `min_tier<=<device_tier>`:

| Tier | Target Hardware Class | Typical Default Systems |
| :---: | :--- | :--- |
| **`1`** | Entry ARM (`RK3326`, Cortex-A35, 1 GB RAM) | 8/16-bit (`nes`, `snes`, `gb`, `gbc`, `gba`, `megadrive`, `mastersystem`, `gamegear`, `segacd`, `sega32x`, `pcengine`, `pcenginecd`, `atari2600`, `atari7800`, `atarilynx`, `ngp`, `ngpc`, `wonderswan`, `wonderswancolor`), Arcade (`fbneo`, `neogeo`, `cps1`, `cps2`, `cps3`, `mame`), `psx`, `nds` *(DraStic)*, `pico-8`, `tic80`, `scummvm`, `pc`/`dos`, `openbor`, `ports` *(plus light titles tagged `minTier: 1`)* |
| **`2`** | Mid-range ARM (`RK3566`, Cortex-A55, 1–2 GB RAM) | All of Tier 1 + `n64`, `dreamcast`, `naomi`, `atomiswave`, `psp`, `saturn`, `3do` *(heavy games tagged `minTier: 3` stay hidden)* |
| **`3`** | High-power handhelds / Desktop / Browser | All systems (`ps2`, `gc`, `wii`, `3ds`, etc.) |

---

## Endpoints

### 1. `GET /api/retro/systems`

Returns hardware-compatible systems, game counts, total sizes, and available genres. Payload is small (`<5 KB`) and should support `ETag` / `304 Not Modified`.

- **Query parameters:**
  - `filter` *(optional)*: e.g. `default_tier<=2`
- **Response (`200 OK`):**
```json
{
  "systems": [
    {
      "name": "systems/psx",
      "systemId": "psx",
      "displayName": "PlayStation",
      "defaultTier": 1,
      "gameCount": 1480,
      "totalSizeBytes": 542000000000,
      "genres": ["Action", "Fighting", "Platformer", "Racing", "RPG", "Stealth"],
      "updateTime": "2026-12-28T16:40:00Z"
    }
  ],
  "totalSize": 12
}
```
- `systemId` MUST match standard EmulationStation / ROCKNIX system folder names (`snes`, `gba`, `psx`, `megadrive`, `n64`, `dreamcast`, `psp`, `fbneo`, etc.) so clients map local 3D renders, logos, `/storage/roms/<systemId>/`, and default emulators automatically.

---

### 2. `GET /api/retro/systems/{system}/games`

Unified paginated browse, filter, and search endpoint designed to scale smoothly to **20,000+ titles** on 1 GB RAM handhelds.

- **Single-system browse:** `GET /api/retro/systems/psx/games`
- **Cross-platform global search (`-` wildcard):** `GET /api/retro/systems/-/games`
- **Query parameters:**
  - `filter` *(optional, `AND`-combined subset)*:
    - `min_tier<=2` — hardware capability filter
    - `title:"metroid"` — case-insensitive title search (FTS5 prefix/substring match recommended)
    - `genre="RPG"` — exact genre match
    - `letter="M"` — starting character (`A`–`Z` or `#`)
  - `order_by` *(optional)*: `title asc` *(default)* | `release_year desc` | `size_bytes desc` | `size_bytes asc`
  - `view` *(optional)*: `BASIC` *(default on list — omits `description`, `sha256`, `files`)* | `FULL`
  - `page_size` *(optional)*: default `60`, max `100`
  - `page_token` *(optional)*: opaque cursor from previous `nextPageToken`
  - `skip` *(optional)*: integer row offset for instant `L2/R2` A–Z jumping into the continuous list

- **Response (`200 OK`, ~8–12 KB gzipped):**
```json
{
  "games": [
    {
      "name": "systems/psx/games/metal-gear-solid",
      "gameId": "metal-gear-solid",
      "systemId": "psx",
      "title": "Metal Gear Solid",
      "filename": "Metal Gear Solid (USA).chd",
      "sizeBytes": 717225984,
      "minTier": 1,
      "releaseYear": 1998,
      "genre": "Stealth Action",
      "players": "1",
      "boxartUri": "/api/retro/systems/psx/media/images/metal-gear-solid.jpg",
      "hasVideo": true
    }
  ],
  "totalSize": 1480,
  "nextPageToken": "eyJvIjo2MH0",
  "letterIndex": [
    {"letter": "#", "skip": 0, "count": 12},
    {"letter": "A", "skip": 12, "count": 94},
    {"letter": "M", "skip": 782, "count": 118}
  ]
}
```
- **Performance notes:**
  - Include `letterIndex` only on initial pages (`skip == 0` and empty `page_token`) so subsequent pages stay tiny.
  - Clients keep a small sliding window in RAM (~4–6 pages) and match `filename` against local ROM directories to determine installed status without uploading local file lists.

---

### 3. `GET /api/retro/systems/{system}/games/{game}`

Returns full metadata (`view=FULL` default) for a single highlighted or queued game. Clients debounce this call (`~150 ms` on scroll) and cache recent responses in a small LRU.

- **Response (`200 OK`):**
```json
{
  "name": "systems/psx/games/metal-gear-solid",
  "gameId": "metal-gear-solid",
  "systemId": "psx",
  "title": "Metal Gear Solid",
  "filename": "Metal Gear Solid (USA).chd",
  "sizeBytes": 717225984,
  "sha256": "a1b2c3...",
  "minTier": 1,
  "releaseYear": 1998,
  "genre": "Stealth Action",
  "players": "1",
  "description": "Infiltrate Shadow Moses Island as Solid Snake...",
  "boxartUri": "/api/retro/systems/psx/media/images/metal-gear-solid.jpg",
  "videoUri": "/api/retro/systems/psx/media/videos/metal-gear-solid.mp4",
  "downloadUri": "/api/retro/systems/psx/games/metal-gear-solid:download",
  "files": []
}
```
- **Single-file vs. multi-file ROMs:** Single-file ROMs (`.chd`, `.zip`, `.iso`, `.pbp`, `.sfc`, `.gba`) leave `files` empty and download directly from `downloadUri`. Multi-disc or `.cue`+`.bin` sets populate `files` with `[{"filename": "...", "sizeBytes": 123, "downloadUri": "...:download?file_index=0"}, ...]`.
- **Optional future browser-play fields:** Backends may add optional fields such as `biosUri` or `emulatorHint` without breaking existing clients.

---

### 4. `GET /api/retro/systems/{system}/games/{game}:download`

Streams the ROM binary for download (or browser emulator loading).

- **Query parameters:** `file_index` *(optional integer index into `files[]` for multi-file sets)*
- **Response headers:** `Content-Length`, `Content-Type: application/octet-stream`, `Accept-Ranges: bytes`, `ETag`.
- **Client download safety:** `kk-game-box` streams atomically to `<rom_root>/<systemId>/.<filename>.part`, checks SD free space (preserving a `256 MB` safety reserve), verifies size and optional `sha256`, atomically renames on completion, saves box art/video locally, and updates `gamelist.xml` so the game works 100% offline immediately. Cancelling deletes `.part` immediately.

---

### 5. `GET /api/retro/systems/{system}/media/{kind}/{file}`

Serves scraped box art (`kind = "images"`) and short `.mp4` preview clips (`kind = "videos"`).

- **Response headers:** `ETag`, `Cache-Control: public, max-age=86400`, `Accept-Ranges: bytes`.
- **Client media caching:** `kk-game-box` debounces remote box art (`~200 ms`) and `.mp4` previews (`~1.2 s`) into a bounded disk LRU (`~100 MB` max) feeding its 48-texture RAM cache.
