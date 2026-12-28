#!/bin/sh
# On-board RTSP recorder for dart-flight capture.
# Records the exact H264 stream served by rtsp_preview_xr -- which already
# includes all detection overlays (rp_venc draws them before VENC encoding) --
# straight to the TF card with -c copy (no re-encode, low CPU, no PC needed).
#
# Usage (on the board):
#   /usr/bin/dart-rec start      # ensure vision app is up, start recording
#   /usr/bin/dart-rec stop       # finish recording cleanly
#   /usr/bin/dart-rec status     # show recorder + vision state
#
# Output: /mnt/data/record/dart_001.h264 ... (raw H.264 Annex-B access units)
# The board has no RTC (clock starts at 1970), so files use an incrementing
# sequence number instead of a wall-clock timestamp to avoid name collisions.
# Decode on the host with PyAV (see scripts/h264_to_mp4.py) into a faststart mp4.

set -u

REC_DIR=/mnt/data/record
PID_FILE=/run/dart-rec.pid
RTSP_URL=rtsp://127.0.0.1:8554/live
VISION_BIN=/mnt/system/usr/bin/rtsp_preview_xr
VISION_LOG=/mnt/data/log/rtsp_preview_xr.log
LOG_FILE=/mnt/data/log/dart-rec.log

log() {
  echo "$(date '+%Y-%m-%d %H:%M:%S') $*" >> "$LOG_FILE"
}

vision_running() {
  pidof rtsp_preview_xr >/dev/null 2>&1
}

ensure_vision() {
  if vision_running; then
    return 0
  fi
  log "vision app not running, starting $VISION_BIN"
  mkdir -p "$(dirname "$VISION_LOG")"
  nohup "$VISION_BIN" >"$VISION_LOG" 2>&1 &
  # wait up to ~10s for the RTSP port to come up
  i=0
  while [ "$i" -lt 20 ]; do
    sleep 0.5
    if vision_running && grep -q "H264 chn OK" "$VISION_LOG" 2>/dev/null; then
      return 0
    fi
    i=$((i + 1))
  done
  log "WARNING: vision app may not be ready yet"
  return 1
}

recording() {
  [ -f "$PID_FILE" ] && kill -0 "$(cat "$PID_FILE")" 2>/dev/null
}

do_start() {
  if recording; then
    echo "already recording (pid $(cat "$PID_FILE"))"
    return 0
  fi
  ensure_vision || true
  mkdir -p "$REC_DIR" "$(dirname "$LOG_FILE")"
  n=1
  while [ -e "$REC_DIR/dart_$(printf '%03d' "$n").h264" ]; do
    n=$((n + 1))
  done
  OUT="$REC_DIR/dart_$(printf '%03d' "$n").h264"
  log "start -> $OUT"
  # -c copy keeps the hardware-encoded H264 (with detection overlays) intact;
  # -f h264 writes raw Annex-B access units, no container, decoded on the host.
  nohup ffmpeg -y -loglevel warning \
    -rtsp_transport tcp -use_wallclock_as_timestamps 1 \
    -i "$RTSP_URL" -c copy -f h264 "$OUT" \
    >>"$LOG_FILE" 2>&1 &
  echo $! > "$PID_FILE"
  # Wait until the first keyframe arrives so an immediate stop cannot yield an
  # empty file (the RTSP server sends an IDR only on its GOP boundary).
  i=0
  while [ "$i" -lt 30 ]; do
    sleep 0.5
    if [ -s "$OUT" ]; then
      break
    fi
    i=$((i + 1))
  done
  echo "recording to $OUT (pid $(cat "$PID_FILE"))"
}

do_stop() {
  if ! recording; then
    echo "not recording"
    rm -f "$PID_FILE"
    return 0
  fi
  pid=$(cat "$PID_FILE")
  # SIGINT lets ffmpeg flush the MPEG-TS stream cleanly
  kill -INT "$pid" 2>/dev/null || true
  i=0
  while [ "$i" -lt 20 ] && kill -0 "$pid" 2>/dev/null; do
    sleep 0.2
    i=$((i + 1))
  done
  kill -KILL "$pid" 2>/dev/null || true
  rm -f "$PID_FILE"
  log "stopped (pid $pid)"
  echo "stopped"
}

do_status() {
  if recording; then
    echo "recorder: RUNNING (pid $(cat "$PID_FILE"))"
  else
    echo "recorder: stopped"
  fi
  if vision_running; then
    echo "vision:   RUNNING (pid $(pidof rtsp_preview_xr))"
  else
    echo "vision:   stopped"
  fi
  echo "files:"
  ls -lh "$REC_DIR"/*.h264 2>/dev/null | tail -n 10 || true
}

case "${1:-}" in
  start)  do_start ;;
  stop)   do_stop ;;
  status) do_status ;;
  *)
    echo "Usage: $0 <start|stop|status>" >&2
    exit 2
    ;;
esac
