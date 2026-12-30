# Host Server Setup Guide

**KK Game Box** works with any standard **Sunshine**, **Apollo**, or **Vibepollo** host — whether that's a single bare-metal Windows/Linux gaming PC, multiple PCs on your home network, or GPU VMs on a homelab server.

---

## Minimum Host Requirements (Direct Mode — Zero Extra Backend)

If you just want to stream from one or more gaming PCs on your network:

1. **Install Sunshine, Apollo, or Vibepollo** on your Windows or Linux gaming PC.
2. **Add your games** in the host's Applications list (with portrait boxart PNGs for the nicest grid).
   - Tip: disable `auto-detach` on standalone games so the host tracks when the game exits cleanly.
   - Tip: for virtual-display setups (Apollo/Vibepollo), enable automatic virtual display matching the client's resolution.
3. **Pair your handheld once** using `moonlight-embedded` on the handheld (or copy a paired `client.pem`, `key.pem`, `uniqueid.dat` into `/storage/.cache/moonlight/`):
   ```bash
   moonlight pair -keydir /storage/.cache/moonlight <HOST_IP_OR_DOMAIN>
   ```
   - **Apollo / Vibepollo note:** The 2nd+ paired client defaults to **view-only** permissions. Open the host's Web Admin UI -> **Devices** and grant your handheld **Launch applications** and **Input** permissions.
   - **Multiple hosts:** You can reuse the **same** handheld client certificate (`client.pem`/`key.pem`/`uniqueid.dat`) across all of your hosts by pairing the handheld with each host.
4. **Configure `/storage/.config/kk-game-box/config.json`:**
   - Leave `"wake_api_base": ""` (Direct Mode).
   - Add each PC under `"servers"`, optionally including `"mac"` for built-in LAN Wake-on-LAN.

---

## Running Multiple Hosts Behind One Public IP (WAN Access)

If you want to stream away from home (or share with friends) across multiple PCs/VMs behind a single DDNS hostname (e.g., `stream.example.com`), assign each host a non-overlapping port offset (never forward the Web Admin UI port `P+1` to the internet!):

| Slot | Base HTTP (`P`) | HTTPS (`P-5`) | TCP Forwards | UDP Forwards |
| :--- | :---: | :---: | :--- | :--- |
| **Host 1 (`+0`)** | `47989` | `47984` | `47984, 47989, 48010` | `47998, 47999, 48000, 48002` |
| **Host 2 (`+10`)** | `47999` | `47994` | `47994, 47999, 48020` | `48008, 48009, 48010, 48012` |
| **Host 3 (`+20`)** | `48009` | `48004` | `48004, 48009, 48030` | `48018, 48019, 48020, 48022` |

Enable NAT reflection (hairpin NAT) on your router so the same `stream.example.com` hostname works identically at home on LAN and remotely over WAN.

---

## When Should You Add the Optional Companion API?

Direct Mode works great for bare-metal Sunshine hosts on LAN. Add the lightweight **Companion API** (see [companion-server.md](companion-server.md) and [api-spec.md](api-spec.md)) if you want any of:
- **Remote Wake-on-LAN over WAN** (waking a sleeping PC or VM host from outside your home network)
- **Authoritative `RUNNING` / `IN USE` badges on Apollo/Vibepollo** (Vibepollo reports `<currentgame>0</currentgame>` on `/serverinfo` for multi-client support; the Companion API queries Vibepollo's Admin API to expose real running/paused state)
- **Reliable `Quit Game` & `Switch Game`** on paused/cross-session games via the host's Admin API
- **Per-handheld revocable tokens** without giving handhelds admin credentials
