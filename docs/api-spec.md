# Optional Companion API Specification

When `wake_api_base` is set in `config.json`, **KK Game Box** uses a minimal 3-endpoint HTTP/JSON API for host power status, remote wake, authoritative running/paused game detection, and clean app close.

> **Retro Game Store API:** For the optional online ROM catalog & background download API (`/api/retro/*`), see [retro-store-api.md](retro-store-api.md).

Any backend can implement this contract — a 150-line Python script on a Raspberry Pi (see `examples/companion-api/`), a Docker container on a NAS, or a full hypervisor manager (Proxmox, Unraid, libvirt, ESXi).

---

## Authentication & Security

- **Header:** `Authorization: Bearer <token>` on every request.
- **Per-device tokens:** Issue one token per handheld (`device_name:token` with constant-time comparison) so a lost handheld can be revoked individually.
- **Scope:** Expose **only** the public streaming hosts meant for handhelds. Never expose admin shutdown endpoints, VNC consoles, or private hosts through handheld tokens.
- **Rate limiting:** Recommended `~30 req/min` per IP (`burst=10`, HTTP `429`) at your reverse proxy.
- **Error codes:** Return `401` on missing/invalid Bearer token, `403` when a requested `server` ID is not allowed.

---

## Endpoints

### 1. `GET <wake_api_base>/api/handheld/status[?fresh=1]`

Returns overall host power state and per-server runtime state.

- **`?fresh=1`:** Sent by `kk-game-box` on boot, manual `(Y) Refresh`, post-wake recovery, and after `Quit Game` / `Switch Game`. Implementations should perform an on-demand live probe of the configured hosts' Admin APIs (with a short `~0.25s` debounce) rather than returning a stale 15–30s cache.

**Response (`200 OK`):**
```json
{
  "device": "rg503-livingroom",
  "state": "online",
  "host_up": true,
  "pending_wake": false,
  "waking_elapsed_secs": 0,
  "pause_limit_secs": 300,
  "vms": [
    {
      "id": "pc1",
      "name": "gaming-pc-1",
      "ext_addr": "stream.example.com",
      "running": true,
      "ready": true,
      "busy": true,
      "activeSessions": 1,
      "paused_app": false,
      "paused_secs": 0,
      "appName": "Hades II"
    },
    {
      "id": "pc2",
      "name": "gaming-pc-2",
      "ext_addr": "stream.example.com:48009",
      "running": true,
      "ready": true,
      "busy": false,
      "activeSessions": 0,
      "paused_app": false,
      "paused_secs": 0,
      "appName": ""
    }
  ]
}
```

**Field contract:**
- `state`: `"offline"` | `"waking"` | `"online"` | `"shutting_down"`
- `host_up`: boolean indicating whether the host machine is reachable
- `waking_elapsed_secs`: integer seconds elapsed since wake started (`0` when not waking)
- `pause_limit_secs`: seconds the backend holds a disconnected/paused game before auto-closing (used for the `Welcome Back` countdown; default `300`)
- `vms[].id`: must match `servers[].id` in `config.json`
- `vms[].ready`: host's streaming daemon is accepting connections
- `vms[].busy`: `true` if `activeSessions > 0`
- `vms[].paused_app`: `true` if an app is still running with `activeSessions == 0` (e.g., handheld asleep)
- `vms[].paused_secs`: elapsed seconds since last client disconnected
- `vms[].appName`: exact display title of the running/paused app (matched case-insensitively against `/applist` titles; `""` when idle)

---

### 2. `POST <wake_api_base>/api/handheld/wake`

Sends a Wake-on-LAN packet (or starts the target VM/PC). If the host is currently shutting down, implementations may queue a pending wake.

**Request:** Empty body or `{}`.

**Response (`200 OK`):**
```json
{
  "ok": true,
  "device": "rg503-livingroom",
  "state": "waking",
  "message": "Wake packet sent (~90s boot time)"
}
```

---

### 3. `POST <wake_api_base>/api/handheld/close`

Cleanly terminates the active or paused app on a specific allowed server (used by **`Quit Game`**, library **`(X) Quit`**, **`Power Off`**, and **`Switch to <New Game>`**).

**Request (`application/json`):**
```json
{
  "server": "pc1"
}
```

**Behavior:**
1. Verify `server` is in the allowed public server list (return `403` otherwise).
2. Invoke the host's Admin API (e.g., Sunshine/Apollo/Vibepollo `POST https://<lan_ip>:<admin_port>/api/apps/close`).
3. Refresh live cached status immediately before returning so the very next `GET /status?fresh=1` sees the cleared state.

**Response (`200 OK`):**
```json
{
  "ok": true,
  "device": "rg503-livingroom",
  "server": "pc1",
  "detail": "HTTP 200"
}
```

---

## Protocol Quirks for Implementers

1. **Vibepollo / Apollo `/serverinfo`:** Always returns `<currentgame>0</currentgame>` and `SUNSHINE_SERVER_FREE` in multi-client mode. Query the host's Admin API (`:47990/api/apps/current` or `/api/status` depending on version) on the LAN side to populate `busy`, `paused_app`, and `appName`.
2. **Stock Sunshine `/serverinfo`:** Returns the real `<currentgame>` ID directly — in Direct Mode (`wake_api_base == ""`), `kk-game-box` uses `<currentgame>` directly without needing this API.
3. **Avoid touching `:47984` from status pollers:** Keep status polling on the LAN Admin API (`:47990`) or plain HTTP `:47989/serverinfo` to avoid mTLS socket contention with active Moonlight clients.
