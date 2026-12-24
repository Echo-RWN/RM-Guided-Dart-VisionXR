#!/usr/bin/env bash
set -euo pipefail

VISIONXR_ROOT="$(cd "$(dirname "$0")/.." && pwd)"
BOARD=${BOARD:-root@10.125.46.1}
BIN="$VISIONXR_ROOT/build/release/vision_xr_app"
CFG="$VISIONXR_ROOT/configs/rtsp_preview.ini"
SENSOR_CFG="$VISIONXR_ROOT/configs/sensor_cfg.ini.OV5647"
PQ="$VISIONXR_ROOT/configs/cvi_sdr_bin_OV5647.bin"
XR_BIN="/mnt/system/usr/bin/rtsp_preview_xr"
BOARD_CFG="/mnt/data/rtsp_preview.ini"
BOARD_SENSOR_CFG="/mnt/data/sensor_cfg.ini"
BOARD_PQ="/mnt/cfg/param/cvi_sdr_bin"
BOARD_PQ_OV5647="/mnt/cfg/param/cvi_sdr_bin_OV5647.bin"

test -x "$BIN" || { echo "missing binary: $BIN" >&2; exit 1; }
test -f "$CFG" || { echo "missing config: $CFG" >&2; exit 1; }
test -f "$SENSOR_CFG" || { echo "missing sensor config: $SENSOR_CFG" >&2; exit 1; }

sshpass -p root ssh -o StrictHostKeyChecking=no -o UserKnownHostsFile=/dev/null "$BOARD" \
  'mkdir -p /mnt/data /mnt/system/usr/bin /mnt/cfg/param'

sshpass -p root scp -o StrictHostKeyChecking=no -o UserKnownHostsFile=/dev/null \
  "$BIN" "$BOARD:$XR_BIN"
sshpass -p root scp -o StrictHostKeyChecking=no -o UserKnownHostsFile=/dev/null \
  "$CFG" "$BOARD:$BOARD_CFG"
sshpass -p root scp -o StrictHostKeyChecking=no -o UserKnownHostsFile=/dev/null \
  "$SENSOR_CFG" "$BOARD:$BOARD_SENSOR_CFG"
if [ -f "$PQ" ]; then
  sshpass -p root scp -o StrictHostKeyChecking=no -o UserKnownHostsFile=/dev/null \
    "$PQ" "$BOARD:$BOARD_PQ_OV5647"
  sshpass -p root ssh -o StrictHostKeyChecking=no -o UserKnownHostsFile=/dev/null "$BOARD" \
    "ln -sf $BOARD_PQ_OV5647 $BOARD_PQ"
fi

sshpass -p root ssh -o StrictHostKeyChecking=no -o UserKnownHostsFile=/dev/null "$BOARD" \
  "chmod +x $XR_BIN; sha256sum $XR_BIN $BOARD_CFG; grep -nE '^(ae_mode|exp_time|wb_mode|awb_enable)=' $BOARD_CFG; grep -nE '^name[[:space:]]*=' $BOARD_SENSOR_CFG"

echo "[VisionXR] deployed $BIN -> $BOARD:$XR_BIN"
echo "[VisionXR] deployed $CFG -> $BOARD:$BOARD_CFG"
echo "[VisionXR] deployed $SENSOR_CFG -> $BOARD:$BOARD_SENSOR_CFG"
