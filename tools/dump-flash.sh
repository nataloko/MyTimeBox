#!/bin/bash
# Dump the Timebox SPI flash (FM25Q128A, 16 MiB) through an RP2040-Zero running
# pico-serprog. Reads the chip twice and only keeps the result if both match.
#
# Run inside the divoom-fw distrobox:
#   distrobox enter divoom-fw -- tools/dump-flash.sh
#
# Options (environment variables):
#   DEV=...            serial port of the RP2040-Zero. Default is its by-id path
#                      (TinyUSB serial 123456). Don't use a bare ttyACMx: on
#                      this machine the number can change between plugs.
#   SPEED=8M           SPI clock (2026-11-10 in-circuit test: 2, 4, 8, 12 MHz all clean; above 8 MHz USB is the limit)
#   CHIP=FM25Q128      force a chip name if flashrom reports several matches
#   PROBE_ONLY=1       only identify the chip, do not read
set -euo pipefail

DEV="${DEV:-/dev/serial/by-id/usb-TinyUSB_TinyUSB_Device_123456-if00}"
SPEED="${SPEED:-8M}"
OUT="$(cd "$(dirname "$0")/.." && pwd)/dumps"
PROG="serprog:dev=${DEV},spispeed=${SPEED}"
CHIPARG=()
[ -n "${CHIP:-}" ] && CHIPARG=(-c "$CHIP")

[ -e "$DEV" ] || { echo "No $DEV. Is the RP2040-Zero plugged in and running pico-serprog?"; exit 1; }

echo "== Probe"
flashrom -p "$PROG" "${CHIPARG[@]}"
[ -n "${PROBE_ONLY:-}" ] && exit 0

mkdir -p "$OUT"
STAMP="$(date +%Y%m%d-%H%M%S)"
A="$OUT/timebox-$STAMP-a.bin"
B="$OUT/timebox-$STAMP-b.bin"

echo "== Read 1 -> $A"
flashrom -p "$PROG" "${CHIPARG[@]}" -r "$A"
echo "== Read 2 -> $B"
flashrom -p "$PROG" "${CHIPARG[@]}" -r "$B"

echo "== Compare"
sha256sum "$A" "$B"
if cmp -s "$A" "$B"; then
    GOLD="$OUT/timebox-$STAMP-golden.bin"
    mv "$A" "$GOLD"
    rm "$B"
    (cd "$OUT" && sha256sum "$(basename "$GOLD")" > "$GOLD.sha256")
    chmod 444 "$GOLD" "$GOLD.sha256"
    echo "MATCH. Golden dump: $GOLD"
    echo "Size: $(stat -c %s "$GOLD") bytes (expect 16777216)"
    if [ "$(tr -d '\377' < "$GOLD" | head -c 1 | wc -c)" -eq 0 ]; then
        echo "WARNING: the dump is all 0xFF. Check wiring, CS and power."
    elif [ "$(tr -d '\000' < "$GOLD" | head -c 1 | wc -c)" -eq 0 ]; then
        echo "WARNING: the dump is all 0x00. Check MISO (flash pin 2) and power."
    fi
    echo "Back this file up in at least two other places before going further."
else
    echo "MISMATCH: the two reads differ. Keeping both for inspection."
    cmp -l "$A" "$B" | wc -l | xargs echo "Differing bytes:"
    echo "Lower SPEED, shorten the wires, check WP#/HOLD# (GP6/GP7, must read 3.3 V) and the 100 nF cap."
    exit 2
fi
