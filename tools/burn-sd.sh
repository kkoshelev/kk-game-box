#!/usr/bin/env bash
# Flash a ROCKNIX image onto an SD card, stage FAT32 /kk-provision/ (either via
# zero-touch kk-game-server POST /api/devices, a downloaded provision.json, or legacy files),
# and optionally expand STORAGE offline to pre-populate a selected ROM list.
#
# Must be run on a Linux host with the SD card reader attached as root/sudo.
# Note: Only writes to /storage/games-internal/roms/ on STORAGE (never touches .config/.cache),
# so /flash/kk-provision/ still ingests cleanly on first boot.

set -euo pipefail

SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"

IMAGE=""
DEVICE=""
ROM_LIST=""
ROM_MASTER=""
ROMS_DIR=""
BIOS_MODE="all"
MIN_FREE_GB="2.5"
PROV_ARGS=()

# Zero-touch server enrollment at burn time (mint a scoped device token -> provision.json)
FLEET_ENV=""
ENROLL_SERVER=""
DEVICE_NAME=""
ADMIN_HEADERS=()
SCOPES="retro,streaming"
ALLOWED_SERVERS=""
DEVICE_TIER="2"
DEVICE_NOTE=""

usage() {
  cat <<'EOF'
Usage: sudo burn-sd.sh --image <ROCKNIX.img.gz> --device /dev/sdX [options]

Required:
  --image <file>             ROCKNIX .img or .img.gz image
  --device <dev>             Target whole-disk block device (e.g. /dev/sdc)

Zero-Touch Server Provisioning (Recommended — zero manual certs/tokens):
  --provision-json <file>    Pre-downloaded provision.json from kk-game-server Web Admin
  --enroll-server <url>      Mint a new scoped device via POST <url>/api/devices during burn
  --device-name <name>       Device name registered in kk-game-server & Vibepollo (with --enroll-server)
  --admin-header <K: V>      Admin auth header for POST /api/devices (repeatable, e.g. "X-Play-Admin: 1")
  --scopes <list>            Comma-separated scopes: retro,streaming | retro | streaming (default: retro,streaming)
  --allowed-servers <csv>    Optional comma-separated streaming server IDs (default: all public servers)
  --tier <1|2|3>             Hardware tier hint for the new device (default: 2)
  --note <text>              Optional admin note saved on the device record
  --fleet                    Auto-load defaults from ~/.kk-fleet.env (or $SUDO_USER's ~/.kk-fleet.env)
  --fleet-env <file>         Load defaults (KK_SERVER_URL, KK_ADMIN_HEADER, KK_WIFI_NM, KK_SSH_KEY, KK_ROMS_DIR)

Optional FAT32 provisioning (forwarded to provision-sd.sh --boot):
  --config <file>
  --brand-icon <png>
  --cert-dir <dir>
  --wake-token <file>
  --wifi-nm <file>
  --ssh-key <file>

Optional offline ROM pre-population (expands STORAGE offline while keeping .config/.cache absent):
  --roms-dir <dir>           Pre-staged ROMs directory to rsync straight into STORAGE/games-internal/roms/
  --rom-list <file>          Plain-text or JSON list of pre-selected ROMs (requires --rom-master)
  --rom-master <dir>         Master ROMs directory (e.g. .../Retro/Library)
  --bios <all|none>          Copy master roms/bios/ when using --rom-list (default: all)
  --min-free-gb <num>        Free-space safety floor on STORAGE in GiB (default: 2.5)
  -h, --help                 Show this help
EOF
}

while [[ $# -gt 0 ]]; do
  case "$1" in
    --image) IMAGE="$2"; shift 2 ;;
    --device) DEVICE="$2"; shift 2 ;;
    --roms-dir) ROMS_DIR="$2"; shift 2 ;;
    --rom-list) ROM_LIST="$2"; shift 2 ;;
    --rom-master) ROM_MASTER="$2"; shift 2 ;;
    --bios) BIOS_MODE="$2"; shift 2 ;;
    --min-free-gb) MIN_FREE_GB="$2"; shift 2 ;;
    --enroll-server) ENROLL_SERVER="$2"; shift 2 ;;
    --device-name) DEVICE_NAME="$2"; shift 2 ;;
    --admin-header) ADMIN_HEADERS+=("$2"); shift 2 ;;
    --scopes) SCOPES="$2"; shift 2 ;;
    --allowed-servers) ALLOWED_SERVERS="$2"; shift 2 ;;
    --tier) DEVICE_TIER="$2"; shift 2 ;;
    --note) DEVICE_NOTE="$2"; shift 2 ;;
    --fleet-env) FLEET_ENV="$2"; shift 2 ;;
    --fleet)
      CALLER_HOME="$HOME"
      if [[ -n "${SUDO_USER:-}" ]]; then
        CALLER_HOME="$(getent passwd "$SUDO_USER" | cut -d: -f6 || echo "$HOME")"
      fi
      FLEET_ENV="${CALLER_HOME}/.kk-fleet.env"
      shift ;;
    --provision-json|--config|--brand-icon|--cert-dir|--wake-token|--wifi-nm|--ssh-key)
      PROV_ARGS+=("$1" "$2"); shift 2 ;;
    -h|--help) usage; exit 0 ;;
    *) echo "Unknown argument: $1" >&2; usage; exit 2 ;;
  esac
done

# Optional fleet defaults file (chmod 600, never committed to Git)
if [[ -n "$FLEET_ENV" ]]; then
  if [[ ! -f "$FLEET_ENV" ]]; then
    echo "ERROR: fleet env file not found: '$FLEET_ENV'" >&2
    exit 1
  fi
  # shellcheck disable=SC1090
  source "$FLEET_ENV"
  [[ -z "$ENROLL_SERVER" && -n "${KK_SERVER_URL:-}" ]] && ENROLL_SERVER="$KK_SERVER_URL"
  [[ ${#ADMIN_HEADERS[@]} -eq 0 && -n "${KK_ADMIN_HEADER:-}" ]] && ADMIN_HEADERS+=("$KK_ADMIN_HEADER")
  [[ -z "$ROMS_DIR" && -z "$ROM_LIST" && -n "${KK_ROMS_DIR:-}" ]] && ROMS_DIR="$KK_ROMS_DIR"
  [[ -n "${KK_WIFI_NM:-}" ]] && PROV_ARGS+=("--wifi-nm" "$KK_WIFI_NM")
  [[ -n "${KK_SSH_KEY:-}" ]] && PROV_ARGS+=("--ssh-key" "$KK_SSH_KEY")
  [[ -n "${KK_BRAND_ICON:-}" ]] && PROV_ARGS+=("--brand-icon" "$KK_BRAND_ICON")
fi

if [[ $EUID -ne 0 ]]; then
  echo "ERROR: burn-sd.sh must be run with sudo/root." >&2
  exit 1
fi
if [[ -z "$IMAGE" || ! -f "$IMAGE" ]]; then
  echo "ERROR: --image file not found: '$IMAGE'" >&2
  exit 1
fi
if [[ -z "$DEVICE" || ! -b "$DEVICE" ]]; then
  echo "ERROR: --device is not a block device: '$DEVICE'" >&2
  exit 1
fi
if [[ -n "$ENROLL_SERVER" && -z "$DEVICE_NAME" ]]; then
  echo "ERROR: --enroll-server requires --device-name <name>." >&2
  exit 1
fi
if [[ -n "$ROM_LIST" && -n "$ROMS_DIR" ]]; then
  echo "ERROR: Pass either --roms-dir or --rom-list/--rom-master, not both." >&2
  exit 1
fi
if [[ -n "$ROM_LIST" && -z "$ROM_MASTER" ]]; then
  echo "ERROR: --rom-list requires --rom-master <dir>." >&2
  exit 1
fi
if [[ -n "$ROMS_DIR" && ! -d "$ROMS_DIR" ]]; then
  echo "ERROR: --roms-dir directory not found: '$ROMS_DIR'" >&2
  exit 1
fi

MNT_BOOT="$(mktemp -d /tmp/kk-burn-boot.XXXXXX)"
MNT_STOR="$(mktemp -d /tmp/kk-burn-stor.XXXXXX)"
TMP_PROV_JSON=""
cleanup() {
  sync || true
  umount "$MNT_BOOT" 2>/dev/null || true
  umount "$MNT_STOR" 2>/dev/null || true
  rmdir "$MNT_BOOT" "$MNT_STOR" 2>/dev/null || true
  if [[ -n "$TMP_PROV_JSON" && -f "$TMP_PROV_JSON" ]]; then
    rm -f "$TMP_PROV_JSON"
  fi
}
trap cleanup EXIT

# Mint per-device provision.json BEFORE burning SD card (fail fast on auth/name conflict!)
if [[ -n "$ENROLL_SERVER" ]]; then
  echo "==> Minting scoped device '${DEVICE_NAME}' on ${ENROLL_SERVER}..."
  TMP_PROV_JSON="$(mktemp /tmp/kk-provision.XXXXXX.json)"
  chmod 600 "$TMP_PROV_JSON"

  SCOPE_RETRO="false"
  SCOPE_STREAMING="false"
  [[ ",${SCOPES}," == *",retro,"* ]] && SCOPE_RETRO="true"
  [[ ",${SCOPES}," == *",streaming,"* ]] && SCOPE_STREAMING="true"

  REQ_JSON="$(python3 - "$DEVICE_NAME" "$DEVICE_NOTE" "$DEVICE_TIER" "$SCOPE_RETRO" "$SCOPE_STREAMING" "$ALLOWED_SERVERS" <<'PY'
import json, sys
name, note, tier, sr, ss, srv_csv = sys.argv[1:7]
servers = [s.strip() for s in srv_csv.split(",") if s.strip()]
print(json.dumps({
    "name": name,
    "note": note,
    "hardwareTier": int(tier),
    "scopeRetro": sr == "true",
    "scopeStreaming": ss == "true",
    "allowedServers": servers,
}))
PY
)"

  CURL_ARGS=(-sS -w "\n%{http_code}" -X POST -H "Content-Type: application/json" -d "$REQ_JSON")
  for h in "${ADMIN_HEADERS[@]}"; do
    CURL_ARGS+=(-H "$h")
  done
  RESP_WITH_CODE="$(curl "${CURL_ARGS[@]}" "${ENROLL_SERVER%/}/api/devices")"
  HTTP_CODE="$(printf '%s' "$RESP_WITH_CODE" | tail -n 1)"
  RESP_BODY="$(printf '%s' "$RESP_WITH_CODE" | sed '$d')"

  if [[ "$HTTP_CODE" != "201" ]]; then
    echo "ERROR: POST ${ENROLL_SERVER%/}/api/devices failed (HTTP ${HTTP_CODE}): ${RESP_BODY}" >&2
    exit 1
  fi

  python3 - "$TMP_PROV_JSON" <<<"$RESP_BODY" <<'PY'
import json, sys
out_path = sys.argv[1]
data = json.load(sys.stdin)
prov = data.get("provisioning")
if not isinstance(prov, dict) or not prov.get("deviceToken"):
    sys.stderr.write("ERROR: Server response missing provisioning bundle (update kk-game-server?)\n")
    sys.exit(1)
with open(out_path, "w", encoding="utf-8") as f:
    json.dump(prov, f, indent=2)
    f.write("\n")
PY
  PROV_ARGS+=("--provision-json" "$TMP_PROV_JSON")
  echo "==> Minted provision.json for '${DEVICE_NAME}' (auto-pairs Moonlight on first boot)."
fi

# Determine partition naming (/dev/sdc1 vs /dev/mmcblk0p1)
if [[ "$DEVICE" =~ (mmcblk|nvme) ]]; then
  PART1="${DEVICE}p1"
  PART2="${DEVICE}p2"
else
  PART1="${DEVICE}1"
  PART2="${DEVICE}2"
fi

echo "==> Unmounting any existing partitions on ${DEVICE}..."
for p in "${DEVICE}"*; do
  [[ "$p" == "$DEVICE" ]] && continue
  umount "$p" 2>/dev/null || true
done

echo "==> Flashing $(basename "$IMAGE") -> ${DEVICE}..."
if [[ "$IMAGE" == *.gz ]]; then
  gzip -dc "$IMAGE" | dd of="$DEVICE" bs=4M conv=fsync status=progress
else
  dd if="$IMAGE" of="$DEVICE" bs=4M conv=fsync status=progress
fi
sync
partprobe "$DEVICE" || true
sleep 2

if [[ ${#PROV_ARGS[@]} -gt 0 ]]; then
  echo "==> Staging FAT32 /kk-provision/ on ${PART1}..."
  mount "$PART1" "$MNT_BOOT"
  "${SCRIPT_DIR}/provision-sd.sh" --boot "$MNT_BOOT" "${PROV_ARGS[@]}"
  sync
  umount "$MNT_BOOT"
fi

if [[ -n "$ROM_LIST" || -n "$ROMS_DIR" ]]; then
  echo "==> Expanding STORAGE partition (${PART2}) offline..."
  # Relocate backup GPT header to end of disk (needed for GPT images like RK3566; harmless on MBR)
  if command -v sgdisk >/dev/null 2>&1; then
    sgdisk -e "$DEVICE" >/dev/null 2>&1 || true
  else
    printf 'Fix\n' | parted ---pretend-input-tty "$DEVICE" print >/dev/null 2>&1 || true
  fi
  parted -s "$DEVICE" resizepart 2 100%
  partprobe "$DEVICE" || true
  sleep 1
  e2fsck -fy "$PART2" || true
  resize2fs "$PART2"
  tune2fs -U random "$PART2" >/dev/null

  mount "$PART2" "$MNT_STOR"
  rm -f "${MNT_STOR}/.please_resize_me"
  mkdir -p "${MNT_STOR}/games-internal/roms"

  if [[ -n "$ROMS_DIR" ]]; then
    echo "==> Syncing staged ROMs directory into ${MNT_STOR}/games-internal/roms/..."
    rsync -ah --info=progress2 "${ROMS_DIR%/}/" "${MNT_STOR}/games-internal/roms/"
    chown -R root:root "${MNT_STOR}/games-internal/roms"
  else
    echo "==> Syncing selected ROM list into ${MNT_STOR}/games-internal/roms/..."
    python3 "${SCRIPT_DIR}/sync-rom-list.py" \
      --master "$ROM_MASTER" \
      --rom-list "$ROM_LIST" \
      --dest-dir "${MNT_STOR}/games-internal/roms" \
      --bios "$BIOS_MODE" \
      --min-free-gb "$MIN_FREE_GB"
  fi
  sync
  umount "$MNT_STOR"
fi

echo "==> SD card ready on ${DEVICE}."
