#!/usr/bin/env bash
# ── SmartTrap bench helper ────────────────────────────────────────────────────
# Build, flash, and watch the trap from the command line — no IDE clicking.
# Works because the sketch name now matches the folder (audit F22).
#
#   ./tools/trap.sh build     compile only
#   ./tools/trap.sh flash     compile + upload
#   ./tools/trap.sh mon       watch serial (Ctrl-C to stop)
#   ./tools/trap.sh boot      reset the board and capture a clean boot
#   ./tools/trap.sh setrtc    build + flash the standalone SetRTC sketch
#
# Requires: Arduino IDE 2.x (for its bundled arduino-cli), and for `boot`, a local
# venv with pyserial. Create it with an ABSOLUTE python path:
#
#   $(pyenv which python3) -m venv .venv && .venv/bin/pip install pyserial
#
# Do NOT use a bare `python3 -m venv .venv` from a shell that already has .venv
# activated — python3 then resolves to the venv's own interpreter, which
# bootstraps a venv with no pip in it ("no such file or directory: .venv/bin/pip").
# If that happens: deactivate, rm -rf .venv, and redo it with an absolute path.
#
# NOTE: close the IDE's Serial Monitor before flashing — it holds the port and
# the upload fails with "Resource busy".
set -euo pipefail

REPO="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
CLI="/Applications/Arduino IDE.app/Contents/Resources/app/lib/backend/resources/arduino-cli"
CFG="$HOME/.arduinoIDE/arduino-cli.yaml"

# XIAO ESP32S3 Sense. PartitionScheme is NOT optional — the default overflows at
# 106% of app space (audit F21).
FQBN="esp32:esp32:XIAO_ESP32S3:PSRAM=opi,PartitionScheme=max_app_8MB"

[ -x "$CLI" ] || { echo "arduino-cli not found — is Arduino IDE 2.x installed?" >&2; exit 1; }

port() {
    local p
    p="$("$CLI" --config-file "$CFG" board list 2>/dev/null \
         | awk '/usbmodem|usbserial/ {print $1; exit}')"
    [ -n "$p" ] || { echo "No board found. Plugged in?" >&2; exit 1; }
    echo "$p"
}

busy_check() {
    local p="$1"
    if lsof "$p" >/dev/null 2>&1; then
        echo "!! $p is held by another process (probably the IDE's Serial Monitor)." >&2
        echo "!! Close it, then retry." >&2
        exit 1
    fi
}

case "${1:-}" in
  build)  "$CLI" --config-file "$CFG" compile --fqbn "$FQBN" "$REPO" ;;
  flash)  P="$(port)"; busy_check "$P"
          "$CLI" --config-file "$CFG" compile --upload -p "$P" --fqbn "$FQBN" "$REPO" ;;
  mon)    P="$(port)"
          "$CLI" --config-file "$CFG" monitor -p "$P" --config baudrate=115200 ;;
  boot)   P="$(port)"; busy_check "$P"
          "$REPO/.venv/bin/python" -c "import serial" 2>/dev/null || {
              echo "boot needs .venv with pyserial. Create it with an absolute python path:" >&2
              echo "  \$(pyenv which python3) -m venv .venv && .venv/bin/pip install pyserial" >&2
              echo "(a bare 'python3 -m venv' from an activated shell yields a pip-less venv)" >&2
              exit 1; }
          "$REPO/.venv/bin/python" - "$P" "${2:-12}" <<'PY'
import serial, sys, time
port, secs = sys.argv[1], float(sys.argv[2])
s = serial.Serial(port, 115200, timeout=0.3)
s.dtr = False; s.rts = True; time.sleep(0.15); s.rts = False   # pulse reset
s.reset_input_buffer()
t0 = time.time()
while time.time() - t0 < secs:
    d = s.readline()
    if d:
        sys.stdout.write(d.decode('utf-8', 'replace')); sys.stdout.flush()
s.close()
PY
          ;;
  setrtc) P="$(port)"; busy_check "$P"
          "$CLI" --config-file "$CFG" compile --upload -p "$P" --fqbn "$FQBN" "$REPO/SetRTC" ;;
  *)      sed -n '2,16p' "${BASH_SOURCE[0]}" | sed 's/^# \{0,1\}//' ;;
esac
