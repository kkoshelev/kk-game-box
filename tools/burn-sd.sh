#!/usr/bin/env bash
# Flash a ROCKNIX image onto an SD card, stage FAT32 /kk-provision/, and optionally
# expand STORAGE offline to pre-populate a selected ROM list via tools/sync-rom-list.py.
#
# Must be run on a Linux host with the SD card reader attached (e.g. kk-ubox) as root/sudo.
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

usage() {
  cat <<'EOF'
Usage: sudo burn-sd.sh --image <ROCKNIX.img.gz> --device /dev/sdX [options]

Required:
  --image <file>       ROCKNIX .img or .img.gz image
  --device <dev>       Target whole-disk block device (e.g. /dev/sdc)

Optional FAT32 provisioning (forwarded to provision-sd.sh --boot):
  --config <file>
  --brand-icon <png>
  --cert-dir <dir>
  --wake-token <file>
  --wifi-nm <file>
  --ssh-key <file>

Optional offline ROM pre-population (expands STORAGE offline while keeping .config/.cache absent):
  --roms-dir <dir>     Pre-staged ROMs directory to rsync straight into STORAGE/games-internal/roms/
  --rom-list <file>    Plain-text or JSON list of pre-selected ROMs (requires --rom-master)
  --rom-master <dir>   Master ROMs directory (e.g. .../KK-Retro-Master/roms)
  --bios <all|none>    Copy master roms/bios/ when using --rom-list (default: all)
  --min-free-gb <num>  Free-space safety floor on STORAGE in GiB (default: 2.5)
  -h, --help           Show this help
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
    --config|--brand-icon|--cert-dir|--wake-token|--wifi-nm|--ssh-key)
      PROV_ARGS+=("$1" "$2"); shift 2 ;;
    -h|--help) usage; exit 0 ;;
    *) echo "Unknown argument: $1" >&2; usage; exit 2 ;;
  esac
done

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

MNT_BOOT="$(mktemp -d /tmp/kk-burn-boot.XXXXXX)"
MNT_STOR="$(mktemp -d /tmp/kk-burn-stor.XXXXXX)"
cleanup() {
  sync || true
  umount "$MNT_BOOT" 2>/dev/null || true
  umount "$MNT_STOR" 2>/dev/null || true
  rmdir "$MNT_BOOT" "$MNT_STOR" 2>/dev/null || true
}
trap cleanup EXIT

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
