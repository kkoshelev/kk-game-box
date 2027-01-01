# Secrets, Private Files & Provisioning Guide

**KK Game Box** is designed so your public/shared firmware images and Git repositories contain **zero secrets**.

There are two ways to provision a handheld:
1. **Zero-Touch On-Device Enrollment (Recommended with [`kk-game-server`](https://github.com/kkoshelev/kk-game-server)):** Flash a completely generic image with **zero prebaked secrets**. On the handheld, connect Wi-Fi, open **Settings → Server & Account → Connect to Server (Enroll)**, enter your server URL (e.g., `https://play.example.com`), and approve the displayed `ABCD-EFGH` code / QR code in the server's Web Admin UI. `kk-game-box` automatically saves its scoped Bearer token (`chmod 600`), configures `config.json`, and **auto-pairs** its locally generated Moonlight TLS certificate against allowed streaming hosts via `POST /api/streaming/servers/{server}:pairClient` (the RSA private key never leaves the handheld). Use **Settings → Server & Account → Leave Server** (`POST /api/devices/me:leave`) anytime to revoke and sign out cleanly.
2. **Offline / Prebaked SD Provisioning (Direct Mode or Pre-Staged Personal Fleet):** Stage files strictly outside Git in a local `chmod 700` folder and inject them via `tools/burn-sd.sh` or `tools/provision-sd.sh`.

This page documents **every private file** for offline/prebaked setups, with **safe placeholder examples** and exact creation commands.

---

## Overview: What Goes Where

```text
~/.rocknix/prebake/                          # chmod 700, NEVER committed to Git
├── authorized_keys                          # Optional: SSH public key for admin login (0600)
├── handheld-token                           # Optional (Tier 1/2): per-console Companion API token (0600)
├── NetworkManager/
│   └── system-connections/
│       └── MyHomeWiFi.nmconnection          # Optional: pre-saved Wi-Fi profile with PSK (0600)
├── moonlight-cache/                         # Required: paired Moonlight client identity
│   ├── client.pem                           #   Client X.509 public certificate (0644)
│   ├── key.pem                              #   Client RSA private key (0600)
│   ├── client.p12                           #   PKCS#12 bundle (0600)
│   └── uniqueid.dat                         #   16-hex-char client ID (0644)
├── moonlight-config/
│   ├── moonlight.conf                       # Non-secret defaults (#quitappafter = false)
│   └── gamecontrollerdb.txt                 # Non-secret SDL gamepad map
└── kk-game-box/
    ├── config.json                          # Non-secret server hostnames/ports/labels/branding
    └── brand-icon.png                       # Optional custom logo PNG override
```

*(For friend handhelds, **omit** `authorized_keys` and `NetworkManager/system-connections/` so friends boot straight into the Wi-Fi setup screen and cannot SSH into your network.)*

---

## Detailed Secret Inventory (With Redacted Examples)

### 1. Moonlight Client Certificate (`moonlight-cache/`) — **Auto-Generated When Enrolled, or Manual in Direct Mode**
Every handheld needs a paired client certificate to stream from your Sunshine / Apollo / Vibepollo host(s).

- **Zero-Touch Auto-Pairing (with `kk-game-server`):** When a handheld is enrolled with `scopeStreaming: true`, `kk-game-box` automatically generates its RSA client certificate + private key on-device (`/storage/.cache/moonlight/{client.pem,key.pem,uniqueid.dat}`, `chmod 600`), runs `moonlight pair`, and submits the 4-digit PIN via `POST /api/streaming/servers/{server}:pairClient` — zero manual pairing steps needed! You can also re-run pairing anytime from **Settings → Server & Account → Auto-Pair Streaming Hosts**.
- **Manual Pairing (Direct Mode or pre-staged SD cards):**
  - **Files:** `client.pem`, `key.pem` (`0600`), `client.p12` (`0600`), `uniqueid.dat`
  - **Example `uniqueid.dat`:**
    ```text
    0123456789abcdef
    ```
  - **How to generate & pair (on the handheld or any Linux machine with `moonlight`):**
    ```bash
    mkdir -p ~/.rocknix/prebake/moonlight-cache
    moonlight pair -keydir ~/.rocknix/prebake/moonlight-cache <HOST_IP_OR_DOMAIN>
    # Enter the 4-digit PIN shown in your Sunshine / Apollo / Vibepollo Web UI -> PIN page.
    # Repeat against a 2nd host using the SAME -keydir so one cert works on all hosts:
    moonlight pair -keydir ~/.rocknix/prebake/moonlight-cache -port 48009 <HOST2_IP_OR_DOMAIN>
    chmod 600 ~/.rocknix/prebake/moonlight-cache/key.pem ~/.rocknix/prebake/moonlight-cache/client.p12
    ```
  - **Important for Apollo / Vibepollo:** After manual pairing, open the host's Web Admin UI -> **Devices**, locate the new client, and grant **Launch applications** + **Input** permissions (2nd+ paired clients default to view-only).
  - **Per-console isolation (recommended for friends):** Generate a *separate* `-keydir` per friend handheld (or use zero-touch enrollment) so you can unpair/revoke one console without affecting anyone else.

---

### 2. Companion API Bearer Token (`/storage/.config/kk-game-box/wake_token`) — **Auto-Issued by Enrollment or Manual**
Used whenever connected to [`kk-game-server`](https://github.com/kkoshelev/kk-game-server) or another Companion API server. Skip completely in Direct Mode.

- **Recommended (Zero-Touch Enrollment):** Issued automatically on approval of **Settings → Server & Account → Connect to Server (Enroll)**, stored hashed (SHA-256) in `kk-game-server`'s device registry (`devices.db`) with per-device scopes (`scopeRetro`, `scopeStreaming`, `allowedServers[]`, optional `tierOverride`), and persisted on the handheld at `/storage/.config/kk-game-box/wake_token` (`chmod 600`). Revoke instantly from the server's Web Admin UI or from the handheld via **Settings → Server & Account → Leave Server** (`POST /api/devices/me:leave`).
- **Manual fallback (legacy `tokens.txt` or standalone Companion API):**
  - **Handheld file (`/storage/.config/kk-game-box/wake_token`, `chmod 600`):**
    ```text
    a1b2c3d4e5f60718293a4b5c6d7e8f90a1b2c3d4e5f60718
    ```
  - **How to generate:**
    ```bash
    TOKEN=$(openssl rand -hex 24)
    printf '%s\n' "$TOKEN" > ~/.rocknix/prebake/handheld-token
    chmod 600 ~/.rocknix/prebake/handheld-token
    ```

---

### 3. Companion Server Host Credentials (`examples/companion-api/servers.json`) — **Optional (Tier 1 Only)**
Lives **only on your Companion API server** (`chmod 600`), never on any handheld.

- **Redacted example:**
  ```json
  {
    "host_mac": "AA:BB:CC:DD:EE:FF",
    "servers": [
      {
        "id": "pc1",
        "name": "gaming-pc-1",
        "lan_ip": "192.168.1.50",
        "ext_addr": "stream.example.com",
        "http_port": 47989,
        "admin_port": 47990,
        "mac": "AA:BB:CC:DD:EE:01",
        "api_token": "REPLACE_WITH_SCOPED_APOLLO_OR_VIBEPOLLO_TOKEN"
      }
    ]
  }
  ```
  *(For stock Sunshine instead of Apollo/Vibepollo, replace `"api_token"` with `"username": "sunshine"` and `"password": "REPLACE_WITH_SUNSHINE_WEB_PASSWORD"`.)*

---

### 4. Pre-Saved Wi-Fi Profile (`NetworkManager/system-connections/<SSID>.nmconnection`) — **Optional (Personal Handhelds Only)**
Skip for friend consoles (they will land cleanly on the in-app Wi-Fi tab on first boot).

- **Redacted example (`chmod 600`):**
  ```ini
  [connection]
  id=MyHomeWiFi
  uuid=00000000-0000-4000-8000-000000000001
  type=wifi
  autoconnect=true

  [wifi]
  mode=infrastructure
  ssid=MyHomeWiFi

  [wifi-security]
  key-mgmt=wpa-psk
  psk=REPLACE_WITH_YOUR_WIFI_PASSWORD
  psk-flags=0

  [ipv4]
  method=auto

  [ipv6]
  method=auto
  ```
- Generate a fresh UUID with `uuidgen` (or copy an existing `.nmconnection` file off a handheld that already joined your Wi-Fi).

---

### 5. Handheld Admin SSH Key & Randomized Root Password — **Optional (Personal Handhelds Only)**
- **SSH key (`authorized_keys`, `chmod 600`):** Paste your workstation's `~/.ssh/id_ed25519.pub` (`ssh-ed25519 AAAA... user@workstation`).
- **Root password (`~/.rocknix/options`):** Set `RANDOMIZE_ROOT_PASSWORD="yes"` so every flashed handheld automatically generates a unique random 20-character root password on first boot instead of keeping ROCKNIX's stock default password.

---

## Flashing, Provisioning & Pre-Loading ROMs (`tools/burn-sd.sh` & `tools/provision-sd.sh`)

### Method 1 — Zero-Touch Card-Burn Provisioning (No Manual Certs or Tokens — Recommended for Fleet)
With [`kk-game-server`](https://github.com/kkoshelev/kk-game-server), you never need to pre-pair Moonlight certificates or hand-edit `config.json` per card:

- **Option 1A — Single-Command Linux Burn (`tools/burn-sd.sh --enroll-server` or `--fleet`):**
  Save your local defaults once in `~/.kk-fleet.env` (`chmod 600`, never committed to Git):
  ```bash
  KK_SERVER_URL="https://play.example.com"
  KK_ADMIN_HEADER="X-Play-Admin: 1"
  KK_WIFI_NM="$HOME/.rocknix/prebake/NetworkManager/system-connections/MyHomeWiFi.nmconnection"
  KK_SSH_KEY="$HOME/.ssh/id_ed25519.pub"
  KK_ROMS_DIR="/path/to/staged-showcase-roms"
  ```
  Then flash, mint a fresh per-device token (`POST /api/devices`), stage `kk-provision/provision.json`, expand `STORAGE`, and copy showcase ROMs in **one pass**:
  ```bash
  sudo ./tools/burn-sd.sh \
    --image /path/to/ROCKNIX-RK3566.aarch64-YYYYMMDD-Generic.img.gz \
    --device /dev/sdX \
    --fleet \
    --device-name rg503-livingroom \
    --scopes retro,streaming
  ```
- **Option 1B — Cross-Platform Web Admin Zip (`kk-provision.zip`):**
  In `kk-game-server` → **Admin → Devices → Manual Token**, create a device and click **Download `kk-provision.zip`**. After flashing the generic `.img.gz` with Balena Etcher / Rufus, unzip `kk-provision.zip` directly onto the **`ROCKNIX`** FAT32 boot partition.

On Boot 1, `kk-game-box-session.sh` copies `/flash/kk-provision/provision.json` into `/storage/.config/kk-game-box/provision.json` (`0600`) and wipes `/flash/kk-provision/`; `kk-game-box` ingests `provision.json` into `wake_token` (`0600`) + `config.json`, deletes `provision.json` (burn-after-read), and **auto-pairs Moonlight in the background** via `:pairClient` as soon as a streaming host is awake.

### Method 2 — Legacy Manual Cert / Token Provisioning (`tools/burn-sd.sh` / `tools/provision-sd.sh`)
For standalone/Direct Mode or pre-paired certs without `kk-game-server`:

```bash
sudo ./tools/burn-sd.sh \
  --image /path/to/ROCKNIX-RK3566.aarch64-YYYYMMDD-Generic.img.gz \
  --device /dev/sdX \
  --cert-dir ~/.rocknix/devices/handheld-1/moonlight-cache \
  --wake-token ~/.rocknix/devices/handheld-1/wake_token \
  --roms-dir /path/to/staged-showcase-roms
```

Or stage FAT32 drop-in files onto an already-flashed `ROCKNIX` boot partition:

```bash
./tools/provision-sd.sh \
  --boot /media/$USER/ROCKNIX \
  --provision-json /path/to/provision-handheld-1.json \
  --wifi-nm ~/.rocknix/prebake/NetworkManager/system-connections/MyHomeWiFi.nmconnection
```

Because `burn-sd.sh` **never creates `.config/`, `.cache/`, or `.configured` on `STORAGE`**, ROCKNIX still executes a 100% clean first-boot initialization on Boot 1, and lands straight in **`Retro`** with all pre-loaded games ready offline. For already-booted/expanded cards on Linux, `--storage /media/$USER/STORAGE` is also supported (and refuses to run if `.please_resize_me` is still present).
