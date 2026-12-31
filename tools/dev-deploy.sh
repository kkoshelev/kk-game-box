#!/usr/bin/env bash
# Fast out-of-tree cross-compile & live hot-deploy helper for kk-game-box on ROCKNIX handhelds.
#
# Usage:
#   ./tools/dev-deploy.sh --device RK3566 --host root@<HANDHELD_IP> [--toolchain /path/to/toolchain]
#   ./tools/dev-deploy.sh --host root@<HANDHELD_IP> --revert
#
# Environment defaults:
#   ROCKNIX_BUILD_ROOT   Base directory containing build.ROCKNIX-<DEVICE>.aarch64/toolchain
#                        (default: /mnt/build/rocknix)
#   KK_DEV_BUILD_ROOT    Base directory for out-of-tree CMake builds (default: /mnt/build)
set -euo pipefail

SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
REPO_ROOT="$(cd "$SCRIPT_DIR/.." && pwd)"

DEVICE="RK3566"
HOST=""
TOOLCHAIN_DIR=""
BUILD_DIR=""
REMOTE_BIN="/storage/dev/kk-game-box"
CLEAR_CACHE=1
REVERT=0
BUILD_ONLY=0
SKIP_BUILD=0

usage() {
  cat <<'EOF'
Usage: tools/dev-deploy.sh [options]

Options:
  --device <RK3566|RK3326>   ROCKNIX device family (default: RK3566)
  --host <user@ip>           SSH target handheld (required unless --build-only)
  --toolchain <dir>          Explicit ROCKNIX toolchain directory
                             (default: ${ROCKNIX_BUILD_ROOT:-/mnt/build/rocknix}/build.ROCKNIX-<DEVICE>.aarch64/toolchain)
  --build-dir <dir>          Out-of-tree CMake build directory
                             (default: ${KK_DEV_BUILD_ROOT:-/mnt/build}/kk-game-box-<device>-build)
  --remote-bin <path>        Target binary path on handheld (default: /storage/dev/kk-game-box)
  --keep-cache               Do not clear /storage/.cache/kk-game-box/retro_index.json
  --build-only               Cross-compile and strip only; skip SSH deploy
  --skip-build               Deploy existing stripped binary from --build-dir without rebuilding
  --revert                   Remove temporary essway.service.d/99-kk-bin.conf override & restart essway
  -h, --help                 Show this help
EOF
}

while [[ $# -gt 0 ]]; do
  case "$1" in
    --device) DEVICE="$2"; shift 2 ;;
    --host) HOST="$2"; shift 2 ;;
    --toolchain) TOOLCHAIN_DIR="$2"; shift 2 ;;
    --build-dir) BUILD_DIR="$2"; shift 2 ;;
    --remote-bin) REMOTE_BIN="$2"; shift 2 ;;
    --keep-cache) CLEAR_CACHE=0; shift ;;
    --build-only) BUILD_ONLY=1; shift ;;
    --skip-build) SKIP_BUILD=1; shift ;;
    --revert) REVERT=1; shift ;;
    -h|--help) usage; exit 0 ;;
    *) echo "Unknown option: $1" >&2; usage; exit 1 ;;
  esac
done

if [[ "$REVERT" -eq 1 ]]; then
  [[ -n "$HOST" ]] || { echo "Error: --host is required with --revert" >&2; exit 1; }
  echo "[dev-deploy] Reverting temporary essway override on $HOST..."
  ssh -o BatchMode=yes "$HOST" '
    set -e
    rm -f /storage/.config/system.d/essway.service.d/99-kk-bin.conf
    systemctl daemon-reload
    systemctl restart essway
    sleep 2
    systemctl is-active essway
    ps -o pid,rss,args | grep kk-game-box | grep -v grep
  '
  exit 0
fi

if [[ "$BUILD_ONLY" -eq 0 && -z "$HOST" ]]; then
  echo "Error: --host <user@ip> is required (or pass --build-only)" >&2
  usage
  exit 1
fi

DEV_LOWER="$(echo "$DEVICE" | tr '[:upper:]' '[:lower:]')"
ROCKNIX_BUILD_ROOT="${ROCKNIX_BUILD_ROOT:-/mnt/build/rocknix}"
KK_DEV_BUILD_ROOT="${KK_DEV_BUILD_ROOT:-/mnt/build}"

if [[ -z "$TOOLCHAIN_DIR" ]]; then
  TOOLCHAIN_DIR="${ROCKNIX_BUILD_ROOT}/build.ROCKNIX-${DEVICE}.aarch64/toolchain"
fi
if [[ -z "$BUILD_DIR" ]]; then
  BUILD_DIR="${KK_DEV_BUILD_ROOT}/kk-game-box-${DEV_LOWER}-build"
fi

SYSROOT="${TOOLCHAIN_DIR}/aarch64-rocknix-linux-gnu/sysroot"
CMAKE_TC="${TOOLCHAIN_DIR}/etc/cmake-aarch64-rocknix-linux-gnu.conf"
PKG_CFG="${TOOLCHAIN_DIR}/bin/pkg-config"
STRIP_BIN="${TOOLCHAIN_DIR}/bin/aarch64-rocknix-linux-gnu-strip"
STRIPPED_BIN="${BUILD_DIR}/kk-game-box.stripped"

if [[ "$SKIP_BUILD" -eq 0 ]]; then
  for req in "$CMAKE_TC" "$PKG_CFG" "$STRIP_BIN"; do
    [[ -e "$req" ]] || { echo "Error: missing ROCKNIX toolchain file: $req" >&2; exit 1; }
  done
  echo "[dev-deploy] Cross-compiling for ${DEVICE} aarch64 in ${BUILD_DIR}..."
  if [[ ! -f "${BUILD_DIR}/CMakeCache.txt" ]] || ! grep -q "PKG_CONFIG_EXECUTABLE:FILEPATH=${PKG_CFG}" "${BUILD_DIR}/CMakeCache.txt"; then
    rm -rf "${BUILD_DIR}"
    PKG_CONFIG_PATH="" \
    PKG_CONFIG_LIBDIR="${SYSROOT}/usr/lib/pkgconfig:${SYSROOT}/usr/share/pkgconfig" \
    PKG_CONFIG_SYSROOT_DIR="${SYSROOT}" \
    PATH="${TOOLCHAIN_DIR}/bin:${PATH}" \
    cmake -S "${REPO_ROOT}" -B "${BUILD_DIR}" \
      -DCMAKE_TOOLCHAIN_FILE="${CMAKE_TC}" \
      -DPKG_CONFIG_EXECUTABLE="${PKG_CFG}" \
      -DCMAKE_BUILD_TYPE=Release
  fi
  cmake --build "${BUILD_DIR}" -j"$(nproc)"
  "${STRIP_BIN}" -o "${STRIPPED_BIN}" "${BUILD_DIR}/kk-game-box"
  ls -lh "${STRIPPED_BIN}"
fi

if [[ "$BUILD_ONLY" -eq 1 ]]; then
  echo "[dev-deploy] Build complete: ${STRIPPED_BIN}"
  exit 0
fi

[[ -x "${STRIPPED_BIN}" ]] || { echo "Error: stripped binary not found: ${STRIPPED_BIN}" >&2; exit 1; }

REMOTE_DIR="$(dirname "$REMOTE_BIN")"
REMOTE_ASSETS="${REMOTE_DIR}/assets"
echo "[dev-deploy] Deploying ${STRIPPED_BIN} + assets -> ${HOST}:${REMOTE_DIR}..."
ssh -o BatchMode=yes "$HOST" "mkdir -p '${REMOTE_DIR}' '${REMOTE_ASSETS}' /storage/.config/system.d/essway.service.d"
scp -q "${STRIPPED_BIN}" "${HOST}:${REMOTE_BIN}.new"
tar -C "${REPO_ROOT}/assets" -cf - . | ssh -o BatchMode=yes "$HOST" "tar -C '${REMOTE_ASSETS}' -xf -"

CACHE_CMD=""
if [[ "$CLEAR_CACHE" -eq 1 ]]; then
  CACHE_CMD="rm -f /storage/.cache/kk-game-box/retro_index.json"
fi

ssh -o BatchMode=yes "$HOST" "
set -e
chmod 755 '${REMOTE_BIN}.new'
mv -f '${REMOTE_BIN}.new' '${REMOTE_BIN}'
printf '[Service]\nEnvironment=KK_GAME_BOX_BIN=%s\nEnvironment=KK_GAME_BOX_ASSETS_DIR=%s\n' '${REMOTE_BIN}' '${REMOTE_ASSETS}' > /storage/.config/system.d/essway.service.d/99-kk-bin.conf
${CACHE_CMD}
systemctl daemon-reload
systemctl restart essway
sleep 3
systemctl is-active essway
ps -o pid,rss,args | grep kk-game-box | grep -v grep
journalctl -u essway -n 25 --no-pager | grep -E 'retro|input|hotkey|sync|error|warn' || true
"
