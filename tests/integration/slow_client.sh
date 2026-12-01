#!/usr/bin/env bash
# A browser that reads the UI updates too slowly must not hold up the HTTP server (1.4.7):
# one WebSocket client on /api/v1/events that never reads; /livez and /metrics must answer
# within 100 ms for 30 s, and the stuck client must then be dropped. CPU backend, no inputs.
set -euo pipefail

ROOT="$(cd "$(dirname "$0")/../.." && pwd)"
BIN="${1:-$ROOT/build/mxl-multiviewer}"
LIB_DIR="${MXL_LIB_DIR:-/tmp/mxl-install/lib}"
if [[ ! -x "$BIN" ]]; then
  echo "missing binary: $BIN" >&2
  exit 1
fi

WORK="$(mktemp -d /dev/shm/mv-slow-XXXXXX)"
MV_PID=""
cleanup() {
  local status=$?
  if [[ -n "$MV_PID" ]]; then kill "$MV_PID" 2>/dev/null || true; wait "$MV_PID" 2>/dev/null || true; fi
  if [[ "$status" -ne 0 ]]; then tail -40 "$WORK/mv.log" >&2 || true; fi
  rm -rf "$WORK"
}
trap cleanup EXIT

WEB_PORT=18130
export LD_LIBRARY_PATH="${LIB_DIR}${LD_LIBRARY_PATH:+:$LD_LIBRARY_PATH}"
mkdir -p "$WORK/mxl"
env MXL_DOMAIN_SCAN_PATH="$WORK/mxl" MV_OUTPUT_DOMAIN_DIR="$WORK/mxl/mv" MV_STATE_DIR="$WORK/config" \
  MV_BACKEND=cpu MV_MAX_INPUTS=4 MV_OUTPUTS=1 MV_OUTPUT_FORMAT=320x180p25 MV_AUDIO_CHANNELS=0 \
  NMOS_ENABLE=false TSL_ENABLE=false WEB_PORT="$WEB_PORT" LOG_LEVEL=info \
  "$BIN" >"$WORK/mv.log" 2>&1 &
MV_PID=$!
for _ in $(seq 1 50); do
  if curl -sf "http://127.0.0.1:${WEB_PORT}/livez" >/dev/null; then break; fi
  if ! kill -0 "$MV_PID" 2>/dev/null; then echo "multiviewer exited early" >&2; exit 1; fi
  sleep 0.2
done

python3 -I "$ROOT/tests/integration/slow_client.py" "$WEB_PORT" 30
grep -q 'web_client_dropped' "$WORK/mv.log" || { echo "no web_client_dropped log line" >&2; exit 1; }
echo "slow client: ok"
