# Deploying or Adapting the Companion API (Any Backend)

The Companion API is **optional**. If you only stream from bare-metal PC(s) on your LAN running stock Sunshine, leave `wake_api_base` empty in `config.json` and skip this guide.

Use this guide when you want:
- Remote Wake-on-LAN over WAN
- Authoritative `RUNNING` / `IN USE` / `Switch Game` support for Apollo/Vibepollo multi-client hosts
- Clean remote app termination (`Quit Game`) via the host's Admin API

---

## Reference Implementation (`examples/companion-api/`)

This repository includes a minimal, zero-dependency Python 3.12 + `Dockerfile` server in [examples/companion-api/](../examples/companion-api/) that implements the entire [api-spec.md](api-spec.md) contract without requiring Proxmox or VMs.

### Supported Backend Variations

| Backend Type | How It Works With `companion-api` |
| :--- | :--- |
| **Bare-metal Windows/Linux PC + Raspberry Pi / NAS / Mini-PC** | Run `examples/companion-api/` in Docker (`network_mode: host` so UDP broadcast WoL reaches your LAN). Put each PC's LAN IP, MAC address, Sunshine/Apollo Admin port (`47990`), and credentials/token in `servers.json`. |
| **Multiple bare-metal PCs** | List each PC in `servers.json`. `POST /api/handheld/wake` sends WoL magic packets to all configured offline MACs (or a specific host). |
| **Proxmox / Unraid / ESXi / libvirt VM Host** | Point `host_mac` to the hypervisor's NIC MAC (for S5 wake) and list each GPU VM's LAN IP + Admin API port in `servers.json`, **or** wire the 3 routes from `api-spec.md` directly into your existing homelab power manager. |
| **Reverse Proxy (NGINX / Caddy / Traefik / Cloudflare Tunnel)** | Proxy only `^/api/handheld/(status|wake|close)$` with HTTPS + rate limiting (`30r/m`), bypassing browser OAuth/SSO since handhelds authenticate with `Authorization: Bearer <token>`. |

### Quick Start (Docker on Any LAN Host)

```bash
cd examples/companion-api
cp servers.example.json servers.json
cp tokens.example.txt tokens.txt
chmod 600 servers.json tokens.txt
# Edit servers.json (LAN IPs, MACs, Admin API tokens/passwords) and tokens.txt (device_name:random_token)

docker build -t kk-companion-api .
docker run -d --name kk-companion-api --restart unless-stopped \
  --network host \
  -v "$(pwd)/servers.json:/data/servers.json:ro" \
  -v "$(pwd)/tokens.txt:/data/tokens.txt:ro" \
  kk-companion-api
```

### Verification Checklist (For Agents & Users)
```bash
# 1. Unauthenticated request MUST return 401
curl -s -o /dev/null -w "%{http_code}\n" http://127.0.0.1:8101/api/handheld/status

# 2. Authenticated status MUST return 200 with vms[]
curl -s -H "Authorization: Bearer <TOKEN>" "http://127.0.0.1:8101/api/handheld/status?fresh=1"

# 3. Disallowed server ID on /close MUST return 403
curl -s -o /dev/null -w "%{http_code}\n" -X POST \
  -H "Authorization: Bearer <TOKEN>" -H "Content-Type: application/json" \
  -d '{"server":"unknown"}' http://127.0.0.1:8101/api/handheld/close
```
