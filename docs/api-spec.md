# Unified Companion & Enrollment API Specification

When connected to a companion server (`server_url` / `wake_api_base`), **KK Game Box** speaks the unified Google AIP-style `/api/*` contract implemented by the reference server **[`kk-game-server`](https://github.com/kkoshelev/kk-game-server)**.

All `/api/*` responses use `camelCase` JSON fields, resource-oriented paths with AIP-136 custom verbs (`:wake`, `:closeApp`, `:pairClient`, `:poll`, `:leave`), AIP-159 `-` wildcards (`servers/-/apps`), and AIP-193 standard errors.

> **Retro Game Store API:** For the online ROM catalog & download endpoints (`/api/retro/*`), see [retro-store-api.md](retro-store-api.md).

---

## 1. Authentication & Scopes

- **Enrolled handhelds:** `Authorization: Bearer <token>` on every authenticated request (stored at `/storage/.config/kk-game-box/wake_token`, `chmod 600`).
- **Per-device scopes:** Tokens carry server-enforced scopes (`scopeRetro`, `scopeStreaming`, `allowedServers[]`, optional `tierOverride`).
- **Standard Error Format (AIP-193):**
  ```json
  {
    "error": {
      "code": 401,
      "status": "UNAUTHENTICATED",
      "message": "Device access was revoked by the server admin."
    }
  }
  ```
- **Client handling of auth & scope errors:**
  - `401 UNAUTHENTICATED` — token is invalid or revoked; `kk-game-box` stops periodic background streaming polls and prompts the user to re-enroll in **Settings → Server & Account**.
  - `403 PERMISSION_DENIED` on `/api/streaming/*` — device lacks streaming scope (`scopeStreaming: false`); `kk-game-box` gracefully hides/disables the PC Streaming tab while keeping the Retro Store and local games working normally.
  - `409 FAILED_PRECONDITION` — state conflict (e.g., closing an app on an already-offline server).

---

## 2. PC Streaming Endpoints (`/api/streaming/servers/*`)

### 2.1 `GET /api/streaming/servers[?fresh=true]`
Lists all streaming servers visible to the calling device (already filtered to `public: true` and device `allowedServers`). Pass `?fresh=true` to trigger a debounced live probe.

**Response (`200 OK`):**
```json
{
  "servers": [
    {
      "name": "servers/pc1",
      "serverId": "pc1",
      "displayName": "gaming-pc-1",
      "externalAddress": "stream.example.com:47989",
      "public": true,
      "state": "BUSY",
      "wakeElapsedSecs": 0,
      "activeSessions": 1,
      "pausedApp": false,
      "pausedSecs": 0,
      "pauseTimeoutSecs": 300,
      "runningApp": {"appId": "14829103", "title": "Hades II"},
      "nativeLaunchUri": "moonlight://stream.example.com:47989",
      "capabilities": {
        "canWake": true,
        "canCloseApp": true,
        "canWebStream": true
      }
    }
  ],
  "totalSize": 1
}
```
- `state` enum: `OFFLINE` | `WAKING` | `BOOTING` | `READY` | `BUSY` | `PAUSED` | `SHUTTING_DOWN` | `UNAVAILABLE`.

### 2.2 `POST /api/streaming/servers/{server}:wake`
Wakes the target server (10s idempotent debounce; per-PC WoL or hypervisor WoL). Empty request body. Returns the updated `StreamingServer` resource.

### 2.3 `POST /api/streaming/servers/{server}:closeApp`
Cleanly terminates the active or paused app via the host's Sunshine / Apollo / Vibepollo Admin API. Empty request body. Returns the updated `StreamingServer` (`409 FAILED_PRECONDITION` if offline, `403 PERMISSION_DENIED` if server not permitted).

### 2.4 `GET /api/streaming/servers/-/apps` & `GET /api/streaming/servers/{server}/apps/{app}/cover`
Returns the server-cached PC games catalog across all permitted servers (supporting **`ETag` / `If-None-Match` → `304 Not Modified`**) and cached official box art covers — allowing handhelds to browse PC games and artwork even while streaming PCs/VMs are **`OFFLINE`**.

### 2.5 `POST /api/streaming/servers/{server}:pairClient` (Zero-Touch Auto-Pairing)
Allows an enrolled streaming handheld (`scopeStreaming: true`, server in `allowedServers`) to pair its locally generated Moonlight TLS certificate automatically without manual PIN entry:
1. Handheld generates (or reuses) its RSA client certificate + private key strictly on-device (`/storage/.cache/moonlight/`) and runs `moonlight pair`.
2. Handheld sends `POST /api/streaming/servers/{server}:pairClient` with `Authorization: Bearer <deviceToken>` and JSON body `{"pin": "4829"}`.
3. Server forces `clientName` to the enrolled device name and forwards the PIN to the host's Admin API (`POST /api/pin`), completing pairing while the TLS private key never leaves the handheld.

---

## 3. Zero-Touch Device Enrollment & Leave (`/api/enrollments*`, `/api/devices/me:leave`)

Implements an RFC 8628-style device authorization flow so standard `kk-game-box` firmware images need **zero prebaked secrets**:

### 3.1 `POST /api/enrollments` (Unauthenticated, Rate-Limited)
Starts an enrollment session from **Settings → Server & Account → Connect to Server (Enroll)**.

**Request:**
```json
{
  "model": "Anbernic RG503",
  "hardwareTier": 2,
  "appVersion": "0.2.1"
}
```
**Response (`201 Created`):**
```json
{
  "deviceCode": "...",
  "userCode": "ABCD-EFGH",
  "verificationUri": "https://play.example.com/enroll",
  "verificationUriComplete": "https://play.example.com/enroll?code=ABCD-EFGH",
  "expiresIn": 600,
  "interval": 5
}
```
`kk-game-box` renders both the large `ABCD-EFGH` code and a native scannable QR code for `verificationUriComplete`.

### 3.2 `POST /api/enrollments:poll` (Unauthenticated, Rate-Limited)
Polled every `interval` seconds (backing off by `+5s` on `"slow_down"`):

**Request:** `{"deviceCode": "..."}`

**Response (`200 OK`):**
```json
{
  "status": "approved",
  "provisioning": {
    "deviceName": "rg503-livingroom",
    "deviceToken": "<one-time-raw-token>",
    "serverUrl": "https://play.example.com",
    "branding": {"appTitle": "KK Game Box", "hostLabel": "Server", "iconUrl": ""},
    "scopes": {"retroStore": true, "streaming": true, "allowedServers": ["pc1"]},
    "tierOverride": null,
    "retroStoreEnabled": true,
    "retroApiBase": "https://play.example.com",
    "streamingTabMode": "auto",
    "wakeApiBase": "https://play.example.com",
    "servers": [
      {
        "id": "pc1",
        "label": "PC 1",
        "vmName": "gaming-pc-1",
        "host": "play.example.com",
        "httpPort": 47989,
        "httpsPort": 47984,
        "accentRgb": 2282478
      }
    ]
  }
}
```
- `status`: `"pending"` | `"slow_down"` | `"denied"` | `"expired"` | `"approved"`.
- `provisioning` is **burn-after-read** (`410` on repeat poll). `kk-game-box` persists `deviceToken` (`chmod 600`) and updates `config.json` atomically.

### 3.3 `GET /api/devices/me` & `GET /api/branding/icon` (Live Policy & Server-Controlled Branding Sync)
`kk-game-box` automatically polls `GET /api/devices/me` (with `Authorization: Bearer <token>`) on boot once Wi-Fi is connected, every 60 seconds, and immediately on any `403 PERMISSION_DENIED` response from Store or Streaming:
- **Live permissions & server list:** Applies updated `deviceName`, `scopes` (`retroStore`, `streaming`, `allowedServers[]`), `tierOverride`, `retroStoreEnabled`, API bases, and `servers[]` seamlessly in the background — closing the Store or hiding the Streaming tab immediately if an admin revokes that scope, or exposing newly assigned VMs and triggering background `:pairClient` auto-pairing automatically.
- **Server-controlled branding:** Syncs `branding.appTitle` (from server's `branding.handheld_title`), `branding.hostLabel`, and downloads `branding.iconUrl` (or `/api/branding/icon` with `ETag` / `If-None-Match` → `304`) into `<cache_dir>/brand/` to hot-swap the top-bar icon at runtime without restarting.

### 3.4 `POST /api/devices/me:leave` (Handheld Bearer)
Invoked from **Settings → Server & Account → Leave Server**. Immediately revokes the calling device's Bearer token server-side; `kk-game-box` then clears its local token, server settings, and cached server brand icon — resetting `app_title` (`"KK Game Box"`), `host_label` (`"Server"`), and the top-bar icon back to clean defaults while leaving all local Retro ROMs and saves untouched.

---

## 4. Direct Mode & Protocol Quirks

1. **Direct Mode (`wake_api_base == ""`):** `kk-game-box` works without any companion server, probing stock Sunshine hosts directly via plain HTTP `/serverinfo`, sending LAN UDP Wake-on-LAN packets if `servers[].mac` is set, and fetching `/applist` + `/appasset` over mTLS.
2. **Vibepollo / Apollo `/serverinfo`:** Always returns `<currentgame>0</currentgame>` in multi-client mode — in Companion API mode, `kk-game-box` treats `GET /api/streaming/servers` (`state`, `runningApp`, `pausedApp`, `activeSessions`) as authoritative.
3. **Avoid touching `:47984` during active streams:** `SyncClient` pauses all background polling during active Moonlight streaming and caches server apps/covers via `/api/streaming/servers/-/apps` to avoid NVHTTPS socket contention.
