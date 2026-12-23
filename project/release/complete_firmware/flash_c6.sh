#!/usr/bin/env bash
set -euo pipefail

PORT="${1:-/dev/ttyUSB0}"
DIR="$(cd "$(dirname "$0")" && pwd)"

python -m esptool --chip esp32c6 -p "$PORT" -b 460800 \
  --before default-reset --after hard-reset write-flash \
  --flash-mode dio --flash-freq 80m --flash-size detect \
  0x0 "$DIR/MT-ESP32_P4RASPBERRY_V09_c4_full.bin"
