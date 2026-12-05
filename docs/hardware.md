# Hardware: the clock, dumping its flash, the UART link

This page covers what you need on the bench before any of the software in this repository is useful. Read the whole page first; the flash chip holds the only copy of your clock's original firmware.

## Which clock

The **Divoom Timebox Evo, older generation**: the main board has an **Anyka AK1052D** (QFN48) Bluetooth audio chip with an ARM926EJ-S core and a **Fudan FM25Q128A** 16 MiB SPI NOR flash (SOP-8, 208 mil wide body). The LED matrix board has a **GigaDevice GD32F130F4P6** that receives the picture from the AK1052 over a UART and drives **Chipone ICND2153** LED drivers.

Newer units sold as "TimeBox-Evo-audio" use a different Anyka chip (105xE) with another firmware and Bluetooth protocol. **They are not supported**; nothing here applies to them. Open the case and read the chip marking before you buy anything for this.

| Part | Where | Role |
|---|---|---|
| Anyka AK1052DN048 | main board, U3 | the CPU and the Bluetooth radio; runs the firmware from the SPI flash (execute in place) |
| Fudan FM25Q128A | main board, next to the AK1052 | 16 MiB flash: boot code, the program (two slots), sounds, fonts, animations, settings |
| GD32F130F4P6 | matrix board | display controller; **its stock firmware stays** (our firmware speaks its UART protocol) |
| ICND2153 | matrix board | LED drivers |
| pads TX0, RX0 | main board | the AK1052's UART0: boot log, our command line and our updater |

The AK1052's pins and their use on this board are in [`analysis/ak1052-pin-map.md`](../analysis/ak1052-pin-map.md); [`ak1052_pin3.png`](ak1052_pin3.png) shows pin 1 and pin 3 (reset) on the board.

## What to buy

- A **Waveshare RP2040-Zero** (any RP2040 board works with other pin numbers). With our patched `pico-serprog` firmware it is the flash programmer **and** a USB serial port to the clock's UART0.
- For the flash: a hot air station to lift the chip, and a **SOP-8 208 mil socket** for the clock's board (recommended: after that the chip moves between the clock and the programmer in seconds), or a second socket or SOP-8 clip wired to the programmer. A 100 nF ceramic capacitor across the chip's pins 8 and 4 at the programmer side.
- Thin wire for three connections to the main board (GND, TX0, RX0).
- Optional: a second RP2040 board as an SWD probe for a read only backup of the GD32; an nRF52840 USB dongle (PCA10059) for the band monitor in `tools/dongle/`.

## Safety rules

1. **Keep a verified dump** of the whole flash before you write anything, in several places. It is the only way back to the stock firmware. `tools/dump-flash.sh` keeps a dump only when two reads match.
2. **Never erase or rewrite the boot area** (flash 0x0..0x5FFF, stage 1). Our firmware does not replace it; it runs on top of it. The tools here write only the program slot and the file table.
3. **Disconnect the battery** for any work on the flash in circuit.
4. **GD32:** read only. Never clear its read protection: that erases it and the display goes dark for good (there is no copy of its firmware anywhere but your own backup).
5. Do not hold the TX0 pad low while the clock powers up: TX0 is also GPIO6, a boot strap of the AK1052.

## The programmer

Build the patched serprog firmware (once):

```sh
git clone https://github.com/kukrimate/pico-serprog tools/pico-serprog-kukrimate
git -C tools/pico-serprog-kukrimate checkout 5e8af1b
git -C tools/pico-serprog-kukrimate apply ../patches/pico-serprog-kukrimate-wp-hold.patch
git clone --branch 2.3.1 https://github.com/raspberrypi/pico-sdk tools/pico-sdk
git -C tools/pico-sdk submodule update --init lib/tinyusb
tools/build-serprog.sh            # -> tools/pico_serprog_rp2040zero.uf2
```

The patch drives the flash's WP# and HOLD# high (GP6, GP7; without it the RP2040's pull downs freeze the bus), can hold the AK1052's reset (GP1) for in circuit work, and adds a second USB serial port that bridges the clock's UART0 (GP9 receives from TX0, GP8 sends to RX0, 115200 baud). Hold BOOTSEL while plugging the board in and copy the `.uf2` onto it (or use `picotool load`). It enumerates as `cafe:4002`; the flash programmer is interface 0 (`/dev/serial/by-id/usb-TinyUSB_TinyUSB_Device_123456-if00`), the UART bridge interface 2 (`...-if02`). Address both by these by-id names, never by `ttyACMx`.

## Dumping the flash

The FM25Q128A is easiest to read **off the board**. In circuit, the AK1052 shares the bus, its reset must be held, and the board's 33 Ω series resistors load the lines; this project gave that up after unreliable reads.

Wiring, flash chip to RP2040-Zero (top view, USB-C up):

| Flash pin | Signal | RP2040-Zero |
|---|---|---|
| 1 | CS# | GP5 |
| 2 | DO (IO1) | GP4 |
| 3 | WP# | GP6 (driven high by the patched firmware) |
| 4 | GND | GND |
| 5 | DI (IO0) | GP3 |
| 6 | CLK | GP2 |
| 7 | HOLD# | GP7 (driven high by the patched firmware) |
| 8 | VCC | 3V3 |

Plus 100 nF between pins 8 and 4 at the chip. Keep the wires short.

```sh
PROBE_ONLY=1 tools/dump-flash.sh   # must report: Found Fudan flash chip "FM25Q128" (16384 kB, SPI)
tools/dump-flash.sh                # two whole reads; keeps dumps/timebox-<date>-golden.bin if they match
```

Ignore flashrom's `requested mapping ... is incompatible` and `UNTESTED for operations: ERASE WRITE WP` lines. Then extract the files the build checks need:

```sh
uv run --script tools/anyka-files.py --extract analysis/files dumps/timebox-*-golden.bin
```

`firmware/check.sh` and `tools/make-flash-patch.py` find the dump as `dumps/timebox-*-golden.bin`, or wherever `TIMEBOX_DUMP` points.

## The UART link

Three wires from the RP2040-Zero to the main board: **GND**, **GP9 to the TX0 pad**, **GP8 to the RX0 pad**. Then `...-if02` is the clock's UART0 at 115200 baud:

- the boot log of the stock firmware and of ours (`tools/uartcap.py` records it with time stamps);
- our firmware's command line (`tools/tbx.py`, for example `tbx.py status`);
- our firmware's updater (`tools/update.py`, the normal way to install a build on a clock that runs ours).

Only one program may have `...-if02` open at a time; two split the bytes between them.

## Putting the chip in a socket

With a socket on the main board the chip moves between the clock and the programmer's socket. This is also the recovery path if a build ever fails to start: put the chip into the programmer and write the program slot back with `tools/flash-socket.sh` (it reads the whole chip until two reads agree, writes and verifies only the region you name, reads back twice and refuses if anything else changed; `DRY_RUN=1` writes nothing). After seating the chip in the clock again, check the boot log on the UART link before closing the case.

## The display board's GD32 (optional backup)

The GD32's firmware is never changed by this project, but a backup costs little. Load Raspberry Pi's `debugprobe` onto an RP2040 board (SWCLK GP2, SWDIO GP3, reset GP1), wire the matrix board's `SWC`, `SWD`, `RST` and GND pads (not `3V3`: the clock powers the GD32), then `tools/gd32-dump.sh` (OpenOCD with `tools/gd32-swd.cfg`; set `GD32_PROBE_SERIAL` to the probe's USB serial; it connects under reset, reads the 16 KiB twice and compares). A plain attach fails because the GD32's firmware reuses the SWD pins; connecting under reset works. Do not run any write, erase or protection command on it.

## Bluetooth hardware

The AK1052's baseband (the radio's link controller) is undocumented. What this project learnt about it, enough to write our own controller, is summarised in [`analysis/bt/ctrl/registers.md`](../analysis/bt/ctrl/registers.md); the controller itself is `firmware/ctrl/` with its design notes in `firmware/README.md`.
