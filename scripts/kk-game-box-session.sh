#!/bin/sh
# KK Game Box session loop: ingests optional FAT32 drop-in provisioning
# (/flash/kk-provision/) on boot, runs kk-game-box by default, and on exit 42
# launches retro_command from config.json (default: EmulationStation) before
# returning straight back to kk-game-box.

KK_BIN="${KK_GAME_BOX_BIN:-/usr/bin/kk-game-box}"
[ -x "$KK_BIN" ] || KK_BIN="/storage/kk-game-box-test/kk-game-box"

DEFAULT_RETRO="/usr/bin/emulationstation --log-path /var/log --no-splash"
CFG_PATH="${KK_GAME_BOX_CONFIG:-/storage/.config/kk-game-box/config.json}"
PROV_DIR="${KK_PROVISION_DIR:-/flash/kk-provision}"

ingest_provision() {
  mkdir -p /storage/games-internal/roms 2>/dev/null || true
  [ -d "$PROV_DIR" ] || return 0

  mkdir -p /storage/.config/kk-game-box /storage/.cache/moonlight
  if [ -f "$PROV_DIR/provision.json" ]; then
    tr -d '\r' < "$PROV_DIR/provision.json" > /storage/.config/kk-game-box/provision.json
    chmod 600 /storage/.config/kk-game-box/provision.json 2>/dev/null || true
  fi
  if [ -f "$PROV_DIR/config.json" ]; then
    cp -f "$PROV_DIR/config.json" /storage/.config/kk-game-box/config.json
    chmod 600 /storage/.config/kk-game-box/config.json 2>/dev/null || true
  fi
  if [ -f "$PROV_DIR/brand-icon.png" ]; then
    cp -f "$PROV_DIR/brand-icon.png" /storage/.config/kk-game-box/brand-icon.png
    chmod 644 /storage/.config/kk-game-box/brand-icon.png 2>/dev/null || true
  fi
  if [ -f "$PROV_DIR/wake_token" ]; then
    tr -d '\r' < "$PROV_DIR/wake_token" > /storage/.config/kk-game-box/wake_token
    chmod 600 /storage/.config/kk-game-box/wake_token 2>/dev/null || true
  fi
  if [ -d "$PROV_DIR/moonlight-cache" ]; then
    for f in client.pem key.pem client.p12 uniqueid.dat; do
      if [ -f "$PROV_DIR/moonlight-cache/$f" ]; then
        if [ "$f" = "uniqueid.dat" ]; then
          tr -d '\r' < "$PROV_DIR/moonlight-cache/$f" > "/storage/.cache/moonlight/$f"
        else
          cp -f "$PROV_DIR/moonlight-cache/$f" "/storage/.cache/moonlight/$f"
        fi
        chmod 600 "/storage/.cache/moonlight/$f" 2>/dev/null || true
      fi
    done
  fi
  if [ -d "$PROV_DIR/wifi" ]; then
    mkdir -p /storage/.config/NetworkManager/system-connections
    WIFI_ADDED=0
    for f in "$PROV_DIR"/wifi/*.nmconnection; do
      [ -f "$f" ] || continue
      BASE=$(basename "$f")
      tr -d '\r' < "$f" > "/storage/.config/NetworkManager/system-connections/$BASE"
      chmod 600 "/storage/.config/NetworkManager/system-connections/$BASE" 2>/dev/null || true
      WIFI_ADDED=1
    done
    if [ "$WIFI_ADDED" -eq 1 ] && command -v nmcli >/dev/null 2>&1; then
      nmcli connection reload >/dev/null 2>&1 || true
    fi
  fi
  if [ -f "$PROV_DIR/authorized_keys" ]; then
    mkdir -p /storage/.ssh
    chmod 700 /storage/.ssh 2>/dev/null || true
    tr -d '\r' < "$PROV_DIR/authorized_keys" > /storage/.ssh/authorized_keys
    chmod 600 /storage/.ssh/authorized_keys 2>/dev/null || true
  fi

  sync
  # Remove staged secrets from FAT32 /flash once safely installed to /storage
  if [ "$PROV_DIR" = "/flash/kk-provision" ]; then
    mount -o remount,rw /flash 2>/dev/null || true
    rm -rf /flash/kk-provision 2>/dev/null || true
    sync
    mount -o remount,ro /flash 2>/dev/null || true
  else
    rm -rf "$PROV_DIR" 2>/dev/null || true
    sync
  fi
}

resolve_retro_cmd() {
  if [ -n "${KK_RETRO_CMD:-}" ]; then
    printf '%s' "$KK_RETRO_CMD"
    return
  fi
  if [ -f "$CFG_PATH" ]; then
    CMD=$(sed -n 's/^[[:space:]]*"retro_command"[[:space:]]*:[[:space:]]*"\([^"]*\)".*/\1/p' "$CFG_PATH" | head -n 1)
    if [ -n "$CMD" ]; then
      printf '%s' "$CMD"
      return
    fi
  fi
  printf '%s' "$DEFAULT_RETRO"
}

ingest_provision

while true; do
  "$KK_BIN"
  RC=$?
  if [ "$RC" -eq 42 ]; then
    RETRO_CMD="$(resolve_retro_cmd)"
    sh -c "$RETRO_CMD"
    sleep 0.5
  else
    # Clean exit or crash restart guard
    sleep 1
  fi
done
