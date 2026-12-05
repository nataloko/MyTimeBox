#!/bin/bash
# Guarded write of one region of the Timebox SPI flash with the chip in the
# separate socket wired to the RP2040-Zero (NOT on the Timebox board), on the
# bench host. Run it on the host: flashrom runs in the divoom-fw distrobox.
#
#   ~/divoom/tools/flash-socket.sh <flash-image> <layout> <region>
#   DRY_RUN=1 ~/divoom/tools/flash-socket.sh ...   # steps 1 to 3 only, writes nothing
#
# Needs a verified backup of the whole chip first (tools/dump-flash.sh) and the
# chip in the separate socket (notes 3.6 table, 100 nF across pins 8 and 4).
# For the chip on the board use flash-prog1.sh (reset hold guard) instead.
#
# Off the board the DO line once dropped out for about 170 ms in 15 whole chip
# reads (runs of floating 0s and 1s, notes 3.6.9), so no single read is trusted:
#  1. guard: the UART0 log must stay silent for 6 s (output means an AK1052 is
#     running, so the chip may be on a powered board);
#  2. probe, then read the whole chip until two reads match (up to 4): the
#     backup of the chip as it was;
#  3. expected = backup with the region taken from the image; stop if the chip
#     already holds it;
#  4. flashrom writes the region and verifies that region (-N);
#  5. read the whole chip until two reads match and compare with expected:
#     the region must equal the image and every other byte must be unchanged.
# Files go to ~/divoom/reads/socket-<time>/ (never dumps/).
set -uo pipefail
IMG=${1:?flash image}; LAYOUT=${2:?layout file}; WHAT=${3:?region name from the layout}
SER=/dev/serial/by-id/usb-TinyUSB_TinyUSB_Device_123456-if00
LOG=/dev/serial/by-id/usb-TinyUSB_TinyUSB_Device_123456-if02
SPEED=${SPEED:-8M}
OUT=${OUT:-$HOME/divoom/reads/socket-$(date +%Y%m%d-%H%M%S)}
# flashrom lives in the divoom-fw distrobox (as on the development PC); inside it, call it directly
if command -v flashrom >/dev/null 2>&1; then FR=(flashrom); else FR=(distrobox enter divoom-fw -- flashrom); fi
FR+=(-p "serprog:dev=$SER,spispeed=$SPEED" -c FM25Q128)
SIZE=16777216

[ -e "$SER" ] && [ -e "$LOG" ] || { echo "ABORT: serprog ports not found (is the Zero running our serprog?)"; exit 1; }
[ "$(stat -c %s "$IMG")" = $SIZE ] || { echo "ABORT: $IMG is not a 16 MiB flash image"; exit 1; }
grep -qE "^[0-9a-fA-F]+:[0-9a-fA-F]+ $WHAT\$" "$LAYOUT" || { echo "ABORT: region '$WHAT' not in $LAYOUT"; exit 1; }
mkdir -p "$OUT"
echo "== image $(basename "$IMG") sha256 $(sha256sum "$IMG" | cut -c1-16)..., region $WHAT ($(grep -E " $WHAT\$" "$LAYOUT" | cut -d' ' -f1)), files in $OUT"

# compare.py plan|check IMG LAYOUT REGION BEFORE [AFTER]
cat > "$OUT/compare.py" <<'PY'
import sys
mode, img, layout, name, before = sys.argv[1:6]
lo = hi = None
for line in open(layout):
    p = line.split()
    if len(p) == 2 and p[1] == name:
        a, b = p[0].split(":")
        lo, hi = int(a, 16), int(b, 16) + 1
img = open(img, "rb").read()
before = open(before, "rb").read()
want = img[lo:hi]
if mode == "plan":
    n = sum(1 for x, y in zip(before[lo:hi], want) if x != y)
    print(f"   region {name} {lo:#x}..{hi - 1:#x}: {n} of {hi - lo} bytes differ from the image")
    sys.exit(10 if n == 0 else 0)
after = open(sys.argv[6], "rb").read()
exp = before[:lo] + want + before[hi:]
inside = sum(1 for x, y in zip(after[lo:hi], want) if x != y)
outside = 0
for i in range(0, len(exp), 1 << 16):
    j = i + (1 << 16)
    if after[i:j] != exp[i:j]:
        outside += sum(1 for k in range(i, min(j, len(after)))
                       if not lo <= k < hi and after[k] != exp[k])
outside += abs(len(after) - len(exp))
print(f"   region {name}: {inside} bytes differ from the image; "
      f"bytes changed outside it: {outside}")
sys.exit(0 if inside == 0 and after == exp else 1)
PY

read_stable() {   # $1 = name: leaves $OUT/$1.bin once two whole chip reads match
    local n f p prev=()
    for n in 1 2 3 4; do
        f="$OUT/$1-$n.bin"
        if ! "${FR[@]}" -r "$f" > "$OUT/$1-$n.log" 2>&1; then echo "   $1 read $n failed"; continue; fi
        for p in "${prev[@]}"; do
            if cmp -s "$p" "$f"; then
                mv "$f" "$OUT/$1.bin"; rm -f "$OUT/$1"-?.bin
                echo "   $1: read $n matches an earlier read"; return 0
            fi
        done
        [ ${#prev[@]} -ge 1 ] && echo "   $1: read $n differs from the earlier read(s)"
        prev+=("$f")
    done
    return 1
}

echo "== 1. guard: UART0 log silent for 6 s"
stty -F "$LOG" 115200 raw -echo
timeout 6 cat "$LOG" > "$OUT/guard-uart.log"
if [ -s "$OUT/guard-uart.log" ]; then
    echo "ABORT: $(stat -c %s "$OUT/guard-uart.log") bytes on the UART0 log: an AK1052 is running."
    echo "       This script is for the chip in the separate socket only."; exit 2
fi

echo "== 2. probe and backup read"
"${FR[@]}" > "$OUT/probe.log" 2>&1
grep -q 'Found Fudan flash chip "FM25Q128"' "$OUT/probe.log" || { echo "ABORT: FM25Q128 not found (see $OUT/probe.log)"; exit 3; }
echo "   found FM25Q128"
read_stable before || { echo "ABORT: no two matching reads in 4: check the wiring, nothing written"; exit 3; }

echo "== 3. plan"
python3 "$OUT/compare.py" plan "$IMG" "$LAYOUT" "$WHAT" "$OUT/before.bin"
case $? in
    10) echo "== the chip already holds this region: nothing to write"; exit 0;;
    0) ;;
    *) echo "ABORT: compare failed"; exit 3;;
esac
if [ "${DRY_RUN:-0}" = 1 ]; then echo "== DRY_RUN=1: stopping before the write"; exit 0; fi

echo "== 4. write region $WHAT at $SPEED (verify: that region)"
"${FR[@]}" -N -l "$LAYOUT" -i "$WHAT" -w "$IMG" > "$OUT/write.log" 2>&1
rc=$?
tr '\r' '\n' < "$OUT/write.log" | grep -E "Reading old|Erase/write|Verifying|VERIFIED|FAILED|Error" | tail -5
if [ $rc != 0 ] || ! grep -q "VERIFIED" "$OUT/write.log"; then
    echo "== FAILED (flashrom exit $rc): see $OUT/write.log. The backup is $OUT/before.bin; ask before anything else"
    exit 4
fi

echo "== 5. read back and compare with the expected contents"
read_stable after || { echo "== FAILED: no two matching reads after the write; ask before anything else"; exit 5; }
if python3 "$OUT/compare.py" check "$IMG" "$LAYOUT" "$WHAT" "$OUT/before.bin" "$OUT/after.bin"; then
    echo "== DONE: region $WHAT now equals the image, everything else unchanged"
    exit 0
fi
echo "== FAILED: the chip differs from the expected contents; backup $OUT/before.bin; ask before anything else"
exit 5
