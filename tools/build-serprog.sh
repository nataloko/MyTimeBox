#!/bin/bash
# Build pico-serprog (kukrimate fork) for the Waveshare RP2040-Zero.
# SPI pins: GP2 SCK, GP3 MOSI (to flash DI), GP4 MISO (to flash DO), GP5 CS.
# Local patch in main.c: GP6 = WP#, GP7 = HOLD#, both driven high.
#
# Run inside the divoom-fw distrobox:
#   distrobox enter divoom-fw -- tools/build-serprog.sh
#
# Note: pico-sdk 2.x needs picotool to make the .uf2. It is not packaged in
# Fedora, so the first build fetches and compiles it from GitHub
# (raspberrypi/picotool) into build-serprog/_deps.
set -euo pipefail
HERE="$(cd "$(dirname "$0")" && pwd)"
export PICO_SDK_PATH="$HERE/pico-sdk"

cmake -S "$HERE/pico-serprog-kukrimate" -B "$HERE/build-serprog" -G Ninja \
      -DPICO_BOARD=waveshare_rp2040_zero -DCMAKE_BUILD_TYPE=Release
cmake --build "$HERE/build-serprog"

cp "$HERE/build-serprog/pico_serprog.uf2" "$HERE/pico_serprog_rp2040zero.uf2"
echo
echo "UF2 ready: $HERE/pico_serprog_rp2040zero.uf2"
