#!/bin/bash
# Build the band monitor firmware (tbxband) for the nRF52840 Dongle (PCA10059)
# with Nordic's Open Bootloader: application at 0x1000, no SoftDevice.
#
# Run inside the divoom-fw distrobox, after ./get-deps.sh:
#   distrobox enter divoom-fw -- tools/dongle/build.sh
#
# Output: build/tbxband.elf, .hex, .bin (the .bin starts at flash 0x1000), .map.
set -euo pipefail
HERE="$(cd "$(dirname "$0")" && pwd)"
SRC="$HERE/src"
DEPS="$HERE/deps"
OUT="$HERE/build"

# Listen only: refuse to build if any of our sources names the radio's
# transmit task (or any other transmit enable).
if grep -rn TXEN "$SRC"; then
    echo "build.sh: TXEN found in $SRC; this firmware must never transmit" >&2
    exit 1
fi

for d in tinyusb nrfx CMSIS_5; do
    [ -d "$DEPS/$d" ] || { echo "build.sh: $DEPS/$d missing, run get-deps.sh first" >&2; exit 1; }
done

VERSION="$(git -C "$HERE" describe --always --dirty 2>/dev/null || date +%Y%m%d)"

CC=arm-none-eabi-gcc
CPU=(-mcpu=cortex-m4 -mthumb -mfloat-abi=soft)
DEFS=(-DNRF52840_XXAA -DCFG_TUSB_MCU=OPT_MCU_NRF5X -DCONFIG_GPIO_AS_PINRESET
      -D__STARTUP_CLEAR_BSS -D__HEAP_SIZE=0 -D__STACK_SIZE=8192 -D__START=main
      "-DTBX_VERSION=\"$VERSION\"")
# Third party headers are system headers, so their warnings do not hide ours.
INCS=(-I"$SRC"
      -isystem "$DEPS/tinyusb/src"
      -isystem "$DEPS/nrfx" -isystem "$DEPS/nrfx/mdk" -isystem "$DEPS/nrfx/hal"
      -isystem "$DEPS/nrfx/drivers/include" -isystem "$DEPS/nrfx/drivers/src"
      -isystem "$DEPS/CMSIS_5/CMSIS/Core/Include")
CFLAGS=("${CPU[@]}" -std=gnu11 -Os -g -ffunction-sections -fdata-sections
        -Wall -Wextra "${DEFS[@]}" "${INCS[@]}")

OURS=("$SRC/main.c" "$SRC/usb_descriptors.c")
THEIRS=("$DEPS/tinyusb/src/tusb.c"
        "$DEPS/tinyusb/src/common/tusb_fifo.c"
        "$DEPS/tinyusb/src/device/usbd.c"
        "$DEPS/tinyusb/src/device/usbd_control.c"
        "$DEPS/tinyusb/src/class/cdc/cdc_device.c"
        "$DEPS/tinyusb/src/portable/nordic/nrf5x/dcd_nrf5x.c"
        "$DEPS/nrfx/mdk/system_nrf52840.c")

rm -rf "$OUT"
mkdir -p "$OUT"
OBJS=()
for f in "${OURS[@]}"; do
    o="$OUT/$(basename "${f%.c}").o"
    $CC "${CFLAGS[@]}" -Werror -c "$f" -o "$o"
    OBJS+=("$o")
done
for f in "${THEIRS[@]}"; do
    o="$OUT/$(basename "${f%.c}").o"
    $CC "${CFLAGS[@]}" -c "$f" -o "$o"
    OBJS+=("$o")
done
$CC "${CPU[@]}" "${DEFS[@]}" -x assembler-with-cpp -c "$DEPS/nrfx/mdk/gcc_startup_nrf52840.S" \
    -o "$OUT/startup.o"
OBJS+=("$OUT/startup.o")

$CC "${CPU[@]}" -nostartfiles --specs=nano.specs --specs=nosys.specs \
    -Wl,--gc-sections -Wl,-Map="$OUT/tbxband.map" \
    -L"$DEPS/nrfx/mdk" -T"$SRC/tbxband.ld" \
    "${OBJS[@]}" -o "$OUT/tbxband.elf"
arm-none-eabi-objcopy -O ihex "$OUT/tbxband.elf" "$OUT/tbxband.hex"
arm-none-eabi-objcopy -O binary "$OUT/tbxband.elf" "$OUT/tbxband.bin"

# Check the layout: the vector table at 0x1000, everything stored in flash
# within 0x1000..0xE0000 (the bootloader starts at 0xE0000), RAM within
# 0x20000008..0x20040000 (the MBR keeps the first 8 bytes).
VEC="$(arm-none-eabi-nm "$OUT/tbxband.elf" | awk '$3 == "__isr_vector" { print $1 }')"
[ "$VEC" = "00001000" ] || { echo "build.sh: vector table at 0x$VEC, not 0x1000" >&2; exit 1; }
arm-none-eabi-readelf -lW "$OUT/tbxband.elf" | awk '
    $1 == "LOAD" {
        va = strtonum($3); pa = strtonum($4); fs = strtonum($5); ms = strtonum($6)
        if (fs > 0 && (pa < 0x1000 || pa + fs > 0xE0000)) { print "stored data outside flash 0x1000..0xE0000: " $0; bad = 1 }
        if (va >= 0x20000000 && (va < 0x20000008 || va + ms > 0x20040000)) { print "RAM outside 0x20000008..0x20040000: " $0; bad = 1 }
        if (va < 0x20000000 && (va < 0x1000 || va + ms > 0xE0000)) { print "flash outside 0x1000..0xE0000: " $0; bad = 1 }
    }
    END { exit bad }' >&2
# The same for the hex file itself (record types 00 data, 04 upper address).
awk '
    { sub(/\r$/, "") }
    substr($0, 8, 2) == "04" { base = strtonum("0x" substr($0, 10, 4)) * 65536 }
    substr($0, 8, 2) == "00" {
        a = base + strtonum("0x" substr($0, 4, 4)); n = strtonum("0x" substr($0, 2, 2))
        if (lo == "" || a < lo) lo = a
        if (a + n > hi) hi = a + n
    }
    END {
        printf "hex covers 0x%05X..0x%05X\n", lo, hi
        if (lo < 0x1000 || hi > 0xE0000) { print "hex outside 0x1000..0xE0000" > "/dev/stderr"; exit 1 }
    }' "$OUT/tbxband.hex"

arm-none-eabi-size "$OUT/tbxband.elf"
echo "version $VERSION"
echo "built $OUT/tbxband.hex and $OUT/tbxband.bin"
