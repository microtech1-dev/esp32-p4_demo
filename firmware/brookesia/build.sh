#!/usr/bin/env bash
# One-click build for firmware/brookesia (ESP32-P4).
# Usage:
#   ./build.sh              # set-target esp32p4 (if needed) and build
#   ./build.sh clean        # fullclean then build
#   IDF_PATH=/path/to/esp-idf ./build.sh

set -euo pipefail

SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
cd "${SCRIPT_DIR}"

TARGET="${IDF_TARGET:-esp32p4}"
DO_CLEAN=0
if [[ "${1:-}" == "clean" ]]; then
    DO_CLEAN=1
fi

detect_idf_path() {
    if [[ -n "${IDF_PATH:-}" && -f "${IDF_PATH}/export.sh" ]]; then
        printf '%s\n' "${IDF_PATH}"
        return 0
    fi

    local candidate
    for candidate in \
        "${HOME}/esp-idf" \
        "${HOME}/esp/esp-idf" \
        "/opt/esp-idf" \
        "/home/lys/esp-idf"
    do
        if [[ -f "${candidate}/export.sh" ]]; then
            printf '%s\n' "${candidate}"
            return 0
        fi
    done
    return 1
}

if ! IDF_ROOT="$(detect_idf_path)"; then
    echo "ERROR: ESP-IDF not found. Install ESP-IDF v5.5+ and set IDF_PATH." >&2
    exit 1
fi
export IDF_PATH="${IDF_ROOT}"

# export.sh is not compatible with nounset.
set +u
# shellcheck disable=SC1091
source "${IDF_PATH}/export.sh"
set -u

if ! command -v idf.py >/dev/null 2>&1; then
    echo "ERROR: idf.py not available after sourcing ${IDF_PATH}/export.sh" >&2
    exit 1
fi

echo "==> ESP-IDF : ${IDF_PATH}"
idf.py --version
echo "==> Project : ${SCRIPT_DIR}"
echo "==> Target  : ${TARGET}"

need_set_target=0
if [[ ! -f sdkconfig ]]; then
    need_set_target=1
elif ! grep -q "^CONFIG_IDF_TARGET=\"${TARGET}\"" sdkconfig; then
    need_set_target=1
fi

if [[ "${need_set_target}" -eq 1 ]]; then
    echo "==> Setting target ${TARGET}"
    idf.py set-target "${TARGET}"
fi

if [[ "${DO_CLEAN}" -eq 1 ]]; then
    echo "==> Full clean"
    idf.py fullclean
fi

echo "==> Building"
idf.py build

echo
echo "Build succeeded."
echo "Firmware: ${SCRIPT_DIR}/build/esp-brookesia.bin"
echo "Flash with: idf.py -p <PORT> flash"
