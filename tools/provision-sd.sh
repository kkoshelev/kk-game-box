#!/usr/bin/env bash
# Generic SD card provisioning helper for KK Game Box.
#
# Recommended for freshly flashed ROCKNIX SD cards (works on Linux/macOS/Windows):
#   Use --boot <ROCKNIX_FAT32_MOUNT> to stage files into <ROCKNIX>/kk-provision/.
#   Partition 2 (STORAGE) stays untouched so ROCKNIX fs-resize expands cleanly on Boot 1,
#   and kk-game-box-session.sh ingests & wipes /flash/kk-provision/ on Boot 2.
#
# For already-booted/expanded cards (Linux ext4 mount):
#   --storage <STORAGE_MOUNT> installs directly (refuses if .please_resize_me exists).

set -euo pipefail

BOOT_MOUNT=""
STORAGE_MOUNT=""
PROVISION_JSON=""
CONFIG_FILE=""
BRAND_ICON=""
CERT_DIR=""
WAKE_TOKEN_FILE=""
WIFI_NM_FILE=""
SSH_KEY_FILE=""

usage() {
  cat <<'EOF'
Usage: provision-sd.sh (--boot <rocknix-fat32-mount> | --storage <expanded-storage-mount>) [options]

Target (choose one):
  --boot <dir>            Mounted ROCKNIX FAT32 boot partition (e.g. /media/user/ROCKNIX) [Recommended]
  --storage <dir>         Already-expanded ROCKNIX STORAGE ext4 partition (refuses unexpanded cards)

Options:
  --provision-json <file> Self-contained kk-game-server provision.json (zero-touch token + server + auto-pair)
  --config <file>         Path to legacy config.json
  --brand-icon <png>      Optional custom PNG brand icon
  --cert-dir <dir>        Optional legacy Moonlight cert directory (not needed with provision.json + auto-pair)
  --wake-token <file>     Optional legacy file containing Companion API Bearer token
  --wifi-nm <file>        Optional NetworkManager .nmconnection profile
  --ssh-key <file>        Optional SSH authorized_keys file
  -h, --help              Show this help
EOF
}

while [[ $# -gt 0 ]]; do
  case "$1" in
    --boot) BOOT_MOUNT="$2"; shift 2 ;;
    --storage) STORAGE_MOUNT="$2"; shift 2 ;;
    --provision-json) PROVISION_JSON="$2"; shift 2 ;;
    --config) CONFIG_FILE="$2"; shift 2 ;;
    --brand-icon) BRAND_ICON="$2"; shift 2 ;;
    --cert-dir) CERT_DIR="$2"; shift 2 ;;
    --wake-token) WAKE_TOKEN_FILE="$2"; shift 2 ;;
    --wifi-nm) WIFI_NM_FILE="$2"; shift 2 ;;
    --ssh-key) SSH_KEY_FILE="$2"; shift 2 ;;
    -h|--help) usage; exit 0 ;;
    *) echo "Unknown argument: $1" >&2; usage; exit 2 ;;
  esac
done

if [[ -n "$BOOT_MOUNT" && -n "$STORAGE_MOUNT" ]]; then
  echo "ERROR: Pass either --boot or --storage, not both." >&2
  exit 1
fi

if [[ -n "$BOOT_MOUNT" ]]; then
  if [[ ! -d "$BOOT_MOUNT" ]]; then
    echo "ERROR: --boot mount directory does not exist: '$BOOT_MOUNT'" >&2
    exit 1
  fi
  PROV="${BOOT_MOUNT}/kk-provision"
  mkdir -p "$PROV"

  if [[ -n "$PROVISION_JSON" ]]; then
    cp -f "$PROVISION_JSON" "${PROV}/provision.json"
    echo "Staged provision.json -> ${PROV}/provision.json"
  fi
  if [[ -n "$CONFIG_FILE" ]]; then
    cp -f "$CONFIG_FILE" "${PROV}/config.json"
    echo "Staged config.json -> ${PROV}/config.json"
  fi
  if [[ -n "$BRAND_ICON" ]]; then
    cp -f "$BRAND_ICON" "${PROV}/brand-icon.png"
    echo "Staged brand-icon.png -> ${PROV}/brand-icon.png"
  fi
  if [[ -n "$WAKE_TOKEN_FILE" ]]; then
    cp -f "$WAKE_TOKEN_FILE" "${PROV}/wake_token"
    echo "Staged wake_token -> ${PROV}/wake_token"
  fi
  if [[ -n "$CERT_DIR" ]]; then
    mkdir -p "${PROV}/moonlight-cache"
    for f in client.pem key.pem uniqueid.dat client.p12; do
      if [[ -f "${CERT_DIR}/${f}" ]]; then
        cp -f "${CERT_DIR}/${f}" "${PROV}/moonlight-cache/${f}"
      fi
    done
    echo "Staged Moonlight certs -> ${PROV}/moonlight-cache/"
  fi
  if [[ -n "$WIFI_NM_FILE" ]]; then
    mkdir -p "${PROV}/wifi"
    cp -f "$WIFI_NM_FILE" "${PROV}/wifi/$(basename "$WIFI_NM_FILE")"
    echo "Staged Wi-Fi profile -> ${PROV}/wifi/$(basename "$WIFI_NM_FILE")"
  fi
  if [[ -n "$SSH_KEY_FILE" ]]; then
    cp -f "$SSH_KEY_FILE" "${PROV}/authorized_keys"
    echo "Staged authorized_keys -> ${PROV}/authorized_keys"
  fi

  sync
  echo "FAT32 drop-in provisioning staged at ${PROV}/ (auto-ingested & deleted on first boot after fs-resize)."
  exit 0
fi

if [[ -z "$STORAGE_MOUNT" || ! -d "$STORAGE_MOUNT" ]]; then
  echo "ERROR: Specify --boot <ROCKNIX_MOUNT> (recommended) or --storage <EXPANDED_STORAGE_MOUNT>." >&2
  exit 1
fi

if [[ -e "${STORAGE_MOUNT}/.please_resize_me" ]]; then
  echo "ERROR: ${STORAGE_MOUNT} has not been expanded yet (.please_resize_me present)." >&2
  echo "       Writing .config/.cache here breaks ROCKNIX fs-resize!" >&2
  echo "       Use --boot <ROCKNIX_FAT32_MOUNT> instead so STORAGE stays untouched for first boot." >&2
  exit 1
fi

CFG_DIR="${STORAGE_MOUNT}/.config/kk-game-box"
mkdir -p "$CFG_DIR" "${STORAGE_MOUNT}/games-internal/roms"

if [[ -n "$PROVISION_JSON" ]]; then
  install -m 0600 "$PROVISION_JSON" "${CFG_DIR}/provision.json"
  echo "Installed provision.json (0600) -> ${CFG_DIR}/provision.json"
fi

if [[ -n "$CONFIG_FILE" ]]; then
  install -m 0644 "$CONFIG_FILE" "${CFG_DIR}/config.json"
  echo "Installed config.json -> ${CFG_DIR}/config.json"
fi

if [[ -n "$BRAND_ICON" ]]; then
  install -m 0644 "$BRAND_ICON" "${CFG_DIR}/brand-icon.png"
  echo "Installed custom brand icon -> ${CFG_DIR}/brand-icon.png"
fi

if [[ -n "$WAKE_TOKEN_FILE" ]]; then
  install -m 0600 "$WAKE_TOKEN_FILE" "${CFG_DIR}/wake_token"
  echo "Installed wake_token (0600) -> ${CFG_DIR}/wake_token"
fi

if [[ -n "$CERT_DIR" ]]; then
  ML_CACHE="${STORAGE_MOUNT}/.cache/moonlight"
  mkdir -p "$ML_CACHE"
  for f in client.pem key.pem uniqueid.dat client.p12; do
    if [[ -f "${CERT_DIR}/${f}" ]]; then
      install -m 0600 "${CERT_DIR}/${f}" "${ML_CACHE}/${f}"
    fi
  done
  echo "Installed Moonlight certs -> ${ML_CACHE}/"
fi

if [[ -n "$WIFI_NM_FILE" ]]; then
  NM_DIR="${STORAGE_MOUNT}/.config/NetworkManager/system-connections"
  mkdir -p "$NM_DIR"
  install -m 0600 "$WIFI_NM_FILE" "${NM_DIR}/$(basename "$WIFI_NM_FILE")"
  echo "Installed Wi-Fi profile (0600) -> ${NM_DIR}/$(basename "$WIFI_NM_FILE")"
fi

if [[ -n "$SSH_KEY_FILE" ]]; then
  mkdir -p "${STORAGE_MOUNT}/.ssh"
  chmod 700 "${STORAGE_MOUNT}/.ssh"
  install -m 0600 "$SSH_KEY_FILE" "${STORAGE_MOUNT}/.ssh/authorized_keys"
  echo "Installed authorized_keys (0600) -> ${STORAGE_MOUNT}/.ssh/authorized_keys"
fi

# Ensure quitappafter is never enabled in moonlight.conf (breaks Apply & Resume / Sleep)
ML_CONF="${STORAGE_MOUNT}/.config/moonlight/moonlight.conf"
if [[ -f "$ML_CONF" ]]; then
  sed -i 's/^quitappafter = true/#quitappafter = false/' "$ML_CONF"
fi

sync
echo "Provisioning complete on ${STORAGE_MOUNT}."
