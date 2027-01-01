# Secrets, Private Files & Provisioning Guide

**KK Game Box** is designed so public/shared firmware images and Git repositories contain **zero secrets**.

There are two ways to provision a handheld:

1. **Zero-Touch On-Device Enrollment (Recommended for clean images & friends/family):**
   - Flash a generic image with **zero prebaked secrets** — it works immediately offline in **Standalone** mode.
   - To unlock Game Store downloads and PC streaming, connect Wi-Fi on the handheld, press **`(X) Connect Server`** (or open **Settings → Server & Account**), enter your [`kk-game-server`](https://github.com/kkoshelev/kk-game-server) URL (e.g. `https://play.example.com`), and approve the displayed `ABCD-EFGH` code or QR code in the server's Web Admin UI.
   - `kk-game-box` automatically saves its scoped Bearer token (`chmod 600`), syncs branding & server config, and **auto-pairs** its locally generated Moonlight TLS certificate against allowed streaming hosts via `POST /api/streaming/servers/{server}:pairClient` (the RSA private key never leaves the handheld).
   - Use **Settings → Server & Account → Leave Server** (`POST /api/devices/me:leave`) anytime to revoke access and reset branding back to clean defaults.
2. **Pre-Staged SD Card Provisioning (Convenient for your own fleet):**
   - Mint a per-device `provision.json` (or `kk-provision.zip`) from [`kk-game-server`](https://github.com/kkoshelev/kk-game-server) and stage it onto the SD card during flashing — plus optional home Wi-Fi, admin SSH key, and showcase ROMs — keeping all private files strictly outside Git.

---

## Method 1 — Single-Command Fleet SD Burn (`tools/burn-sd.sh`)

Save your local fleet defaults once in `~/.kk-fleet.env` (`chmod 600`, never committed to Git):

```bash
KK_SERVER_URL="https://play.example.com"
KK_ADMIN_HEADER="X-Play-Admin: 1"
KK_WIFI_NM="$HOME/.rocknix/prebake/NetworkManager/system-connections/MyHomeWiFi.nmconnection"
KK_SSH_KEY="$HOME/.ssh/id_ed25519.pub"
KK_ROMS_DIR="/path/to/staged-showcase-roms"
```

Then flash the generic `.img.gz`, mint a fresh per-device token (`POST /api/devices`), stage `/kk-provision/provision.json`, expand `STORAGE` offline, and copy showcase ROMs in **one pass**:

```bash
sudo ./tools/burn-sd.sh \
  --image /path/to/ROCKNIX-RK3566.aarch64-YYYYMMDD-Generic.img.gz \
  --device /dev/sdX \
  --fleet \
  --device-name rg503-livingroom \
  --scopes retro,streaming
```

*(For friend/family handhelds, omit `KK_WIFI_NM` and `KK_SSH_KEY` so they join their own Wi-Fi in-app and cannot SSH into your network.)*

---

## Method 2 — Cross-Platform Web Admin Zip (`kk-provision.zip`)

If you flash SD cards on macOS/Windows (Balena Etcher / Rufus) or want zero CLI steps:

1. Flash the generic `.img.gz` onto the microSD card.
2. In **`kk-game-server` → Admin → Devices → Manual Token**, create the device and click **Download `kk-provision.zip`**.
3. Unzip `kk-provision.zip` directly onto the **`ROCKNIX`** FAT32 boot partition (creating `/kk-provision/provision.json`).

Or stage `provision.json` + optional Wi-Fi via `tools/provision-sd.sh`:

```bash
./tools/provision-sd.sh \
  --boot /media/$USER/ROCKNIX \
  --provision-json /path/to/provision-handheld-1.json \
  --wifi-nm ~/.rocknix/prebake/NetworkManager/system-connections/MyHomeWiFi.nmconnection
```

### What Happens on Boot 1 (Burn-After-Read)
1. `kk-game-box-session.sh` moves `/flash/kk-provision/provision.json` into `/storage/.config/kk-game-box/provision.json` (`0600`) and wipes `/flash/kk-provision/`.
2. `kk-game-box` ingests `provision.json`, writes `wake_token` (`0600`) and `config.json`, deletes `provision.json`, syncs server branding (`appTitle`, `hostLabel`, brand icon), and **auto-pairs Moonlight in the background** via `:pairClient` as soon as an assigned streaming host is online.
3. Because `burn-sd.sh` never creates `.config/`, `.cache/`, or `.configured` on `STORAGE`, ROCKNIX still performs a clean first-boot initialization and lands straight in **`Retro`** with any pre-loaded ROMs ready offline.

---

## Optional Private Files (Personal Handhelds Only)

Keep these strictly outside Git (e.g. `~/.rocknix/prebake/`, `chmod 700`):

### 1. Pre-Saved Wi-Fi Profile (`MyHomeWiFi.nmconnection`, `chmod 600`)
Skip for friend/family handhelds (they connect via the in-app Wi-Fi keyboard).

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

*(Generate a fresh UUID with `uuidgen`, or copy an existing `.nmconnection` from a handheld that already joined your Wi-Fi.)*

### 2. Handheld Admin SSH Key & Randomized Root Password
- **SSH key (`authorized_keys`, `chmod 600`):** Your workstation's `~/.ssh/id_ed25519.pub`.
- **Root password (`~/.rocknix/options`):** Set `RANDOMIZE_ROOT_PASSWORD="yes"` so every flashed handheld automatically generates a unique random 20-character root password on first boot.

### 3. On-Device Runtime Secrets (Auto-Managed by `kk-game-box`)
You do **not** need to create these manually — `kk-game-box` manages them automatically:
- `/storage/.config/kk-game-box/wake_token` (`0600`) — Scoped per-device Bearer token issued by `kk-game-server` (wiped automatically on **Leave Server**).
- `/storage/.cache/moonlight/{client.pem,key.pem,uniqueid.dat}` (`key.pem` `0600`) — Auto-generated on-device Moonlight TLS identity paired automatically via `:pairClient` (the private key never leaves the handheld).
