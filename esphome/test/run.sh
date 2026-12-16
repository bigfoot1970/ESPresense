#!/usr/bin/env bash
# Host checks for the ESPHome component (g++, OpenSSL headers, ArduinoJson 7 source).
#   ARDUINOJSON=/path/to/ArduinoJson/src ./run.sh
set -euo pipefail
cd "$(dirname "$0")"
C=../components/espresense
: "${ARDUINOJSON:?set ARDUINOJSON to the src directory of ArduinoJson 7}"
OUT=${TMPDIR:-/tmp}/espresense-esphome-test; mkdir -p "$OUT"
FLAGS="-std=gnu++17 -Wall -Wextra -Wno-ignored-qualifiers -Istubs -I$C -I$ARDUINOJSON"
g++ $FLAGS test_port.cpp "$C/Ble.cpp" "$C/TileHmacMbedtls.cpp" "$C/util.cpp" -lcrypto -o "$OUT/test_port"
g++ $FLAGS test_pipeline.cpp "$C"/{Ble,BleFingerprint,BleFingerprintCollection,AdaptivePercentileRSSI,TileResolver,TileHmacMbedtls,string_utils,util}.cpp \
    -lcrypto -o "$OUT/test_pipeline"
rc=0
"$OUT/test_port" || rc=1
"$OUT/test_pipeline" || rc=1
exit $rc
