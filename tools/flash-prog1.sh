#!/bin/bash
# Guarded in-circuit write of our firmware into the PROG1 slot (and optionally
# the file table sector) of the Timebox SPI flash, on the bench host. Run it on
# the host: flashrom runs in the divoom-fw distrobox. Needs the old in circuit
# wiring (GP1 to AK1052 pin 3, Zero 3V3 to the board), not wired since 2026-11-12.
#
#   ~/divoom/tools/flash-prog1.sh <flash-image> <layout> [filetable]
#
# Needs: a verified backup of the whole chip first (tools/dump-flash.sh), the
# board in programming mode (battery and USB DISCONNECTED, Zero 3V3 connected),
# the RP2040-Zero running our pico-serprog (cafe:4002).
#
# Guard (reset proof, notes 3.6.1): serprog holds the AK1052 RESET (pin 3) low
# through GP1 during every flashrom session. Powered from the Zero's 3V3 (battery
# off) that works: the AK1052 is silent during a session and boots afresh
# (stage 1 prints "INIT") when the session ends. On battery it does NOT work
# (hello kept running through sessions). Every firmware we know logs at least
# every 5 s. So the script listens on the UART0 log port while it runs a probe
# session and allows the write only if the AK1052 was silent during the probe
# and printed "INIT" afterwards: the reset hold works AND the log path works.
# Silence throughout is NOT accepted any more: a dead log path (GP9 came loose
# on 2026-11-11) is silent too, battery or not. ALLOW_SILENT=1 accepts it, only
# after checking by hand that the battery and USB are disconnected.
# Logging during the probe, or logging afterwards without "INIT", aborts.
# Then it writes the region at 8 MHz (the write session holds the reset) and
# lets flashrom verify the whole chip.
set -uo pipefail
IMG=${1:?flash image}; LAYOUT=${2:?layout file}; WHAT=${3:-prog1}
SER=/dev/serial/by-id/usb-TinyUSB_TinyUSB_Device_123456-if00
LOG=/dev/serial/by-id/usb-TinyUSB_TinyUSB_Device_123456-if02
SPEED=${SPEED:-8M}
LISTEN_S=${LISTEN_S:-6}
AFTER_S=${AFTER_S:-20}   # on the Zero 3V3 the AK1052 boots ~12 s after the session releases it (measured)
P="serprog:dev=$SER,spispeed=$SPEED"
OUT=$(dirname "$IMG")
# flashrom lives in the divoom-fw distrobox (as on the development PC); inside it, call it directly
if command -v flashrom >/dev/null 2>&1; then FR=(flashrom); else FR=(distrobox enter divoom-fw -- flashrom); fi
FR+=(-p "$P" -c FM25Q128)

[ -e "$SER" ] && [ -e "$LOG" ] || { echo "ABORT: serprog ports not found (is the Zero running our serprog?)"; exit 1; }
case "$WHAT" in prog1|filetable) ;; *) echo "ABORT: region must be prog1 or filetable"; exit 1;; esac

echo "== guard: reset proof (listen ${LISTEN_S} s, probe session, listen up to ${AFTER_S} s)"
stty -F "$LOG" 115200 raw -echo
CAP="$OUT/guard-uart.log"; : > "$CAP"
timeout $((LISTEN_S + AFTER_S + 40)) cat "$LOG" > "$CAP" &
CATPID=$!
sleep "$LISTEN_S"
before=$(stat -c %s "$CAP")
ok=0
for a in 1 2 3; do
    s0=$(stat -c %s "$CAP")
    if "${FR[@]}" > "$OUT/probe.log" 2>&1; then ok=1; s1=$(stat -c %s "$CAP"); break; fi
    echo "   probe attempt $a failed, retrying"
done
sleep "$AFTER_S"
kill "$CATPID" 2>/dev/null; wait "$CATPID" 2>/dev/null
[ $ok = 1 ] || { echo "ABORT: chip not found after 3 probes"; exit 3; }
during=$((s1 - s0)); after_bytes=$(( $(stat -c %s "$CAP") - s1 ))
init=$(tail -c +$((s1 + 1)) "$CAP" | tr -d '\000' | grep -a -c INIT)
echo "   before: $before bytes in ${LISTEN_S} s, during probe: $during, after: $after_bytes bytes, INIT after: $init"
if [ "$during" -gt 0 ]; then
    echo "ABORT: the AK1052 kept logging during the session: the reset hold is not working (battery connected?)"; exit 2
elif [ "$before" -eq 0 ] && [ "$after_bytes" -eq 0 ]; then
    if [ "${ALLOW_SILENT:-0}" = 1 ]; then
        echo "   AK1052 silent throughout: accepted because ALLOW_SILENT=1 (battery off checked by hand)"
    else
        echo "ABORT: AK1052 silent before, during and after the probe: no proof (a dead log path"
        echo "       is silent too). Check GP9 on TX0, or set ALLOW_SILENT=1 after checking by hand"
        echo "       that the battery and USB are disconnected"; exit 2
    fi
elif [ "$init" -ge 1 ]; then
    echo "   AK1052 held during the session and rebooted after it: reset proven, ok"
else
    echo "ABORT: AK1052 output without a fresh INIT after the session: reset not proven"; exit 2
fi
echo "   found FM25Q128"

# The firmware keeps its settings in flash 0xC1C000..0xC1FFFF (block 5), so
# the chip no longer equals the image outside our regions: verify only the
# written region (-N), then separately check that stage 1 and the file table
# (flash 0x0..0x7FFF, which must never change) still equal the image.
critical_check() {
    printf '00000000:00007fff boot\n' > "$OUT/critical-layout.txt"
    for b in 1 2 3; do
        "${FR[@]}" -l "$OUT/critical-layout.txt" -i boot -r "$OUT/critical-read.bin" \
            > "$OUT/critical-read.log" 2>&1 && break
    done
    python3 - "$OUT/critical-read.bin" "$IMG" <<'PY'
import sys
a = open(sys.argv[1], 'rb').read()[:0x8000]
b = open(sys.argv[2], 'rb').read()[:0x8000]
bad = sum(1 for x, y in zip(a, b) if x != y) + abs(len(a) - len(b))
print(f"   stage 1 + file table (0x0..0x7fff): {'identical to the image' if bad == 0 else f'{bad} bytes DIFFER'}")
sys.exit(0 if bad == 0 else 1)
PY
}

echo "== write region '$WHAT' from $(basename "$IMG") at $SPEED (verify: that region only)"
for a in 1 2 3; do
    "${FR[@]}" -N -l "$LAYOUT" -i "$WHAT" -w "$IMG" > "$OUT/write-$WHAT.log" 2>&1
    rc=$?
    if grep -q "No EEPROM/flash device found" "$OUT/write-$WHAT.log"; then
        echo "   attempt $a: probe failed, nothing written, retrying"; continue
    fi
    tr '\r' '\n' < "$OUT/write-$WHAT.log" | grep -E "Reading old|Erase/write|Verifying|VERIFIED|FAILED|Error" | tail -5
    if [ $rc = 0 ] && grep -q "VERIFIED" "$OUT/write-$WHAT.log"; then
        echo "== $WHAT written and VERIFIED; checking the critical area"
        if critical_check; then echo "== DONE"; exit 0; fi
        echo "== FAILED: critical area differs from the image; do NOT power the unit, ask before anything else"; exit 5
    fi
    echo "== FAILED (flashrom exit $rc): see $OUT/write-$WHAT.log; do NOT power the unit, ask before retrying"; exit 4
done
echo "ABORT: probe kept failing, nothing written"; exit 3
