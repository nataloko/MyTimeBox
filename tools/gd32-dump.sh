#!/bin/bash
# Read the GD32F130F4 (matrix board) flash over SWD twice, keep it only if both
# reads match. Read only: connects under reset, halts, reads, then restarts the
# GD32 normally. Probe: RP2040-Zero running debugprobe (see tools/gd32-swd.cfg).
#
# On the bench host (output goes to dumps/ next to this script's folder,
# ~/divoom/dumps for the bench copy):
#   distrobox enter divoom-fw -- ~/divoom/tools/gd32-dump.sh
set -euo pipefail
HERE="$(cd "$(dirname "$0")" && pwd)"
OUT="$(cd "$HERE/.." && pwd)/dumps"
mkdir -p "$OUT"
STAMP="$(date +%Y%m%d-%H%M%S)"

read_once() {   # $1 = flash output file, $2 = option bytes output file
    openocd -f "$HERE/gd32-swd.cfg" -c "adapter speed 400" \
        -c "reset_config srst_only srst_nogate connect_assert_srst" \
        -c "init" -c "reset halt" \
        -c "dump_image $1 0x08000000 0x4000" \
        -c "dump_image $2 0x1FFFF800 0x10" \
        -c "reset run" -c "shutdown" 2>&1 | grep -E "dumped|Error" || true
}

A="$OUT/gd32-$STAMP-a.bin"; B="$OUT/gd32-$STAMP-b.bin"
read_once "$A" "$OUT/gd32-$STAMP-optbytes.bin"
read_once "$B" "$OUT/gd32-$STAMP-optbytes-b.bin"
sha256sum "$A" "$B"
if cmp -s "$A" "$B" && [ "$(stat -c %s "$A")" -eq 16384 ]; then
    GOLD="$OUT/gd32-$STAMP-golden.bin"
    mv "$A" "$GOLD"; rm "$B" "$OUT/gd32-$STAMP-optbytes-b.bin"
    (cd "$OUT" && sha256sum "$(basename "$GOLD")" "gd32-$STAMP-optbytes.bin" > "$GOLD.sha256")
    chmod 444 "$GOLD" "$GOLD.sha256" "$OUT/gd32-$STAMP-optbytes.bin"
    echo "MATCH. Golden GD32 dump: $GOLD"
else
    echo "MISMATCH or wrong size; keeping both reads."
    exit 2
fi
