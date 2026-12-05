# tbxband: 2.4 GHz band monitor on the nRF52840 Dongle

Our own firmware for a Nordic nRF52840 Dongle (PCA10059) that turns it into a **listen only** monitor of the 2.4 GHz band, plus a host logger (`tools/bench/bandlog.py`). It runs beside the Bluetooth soak of the Timebox (`tools/bench/soak.py`) to show whether audio underruns line up with a busy band.

It replaces the firmware of unknown origin the dongle came with. It runs under Nordic's Open Bootloader (the one the dongle ships with), without a SoftDevice: application at flash 0x1000..0xE0000, bootloader from 0xE0000 untouched.

## Listen only

The radio is only ever switched on as a receiver. No code here triggers, or even names, the radio's transmit task: `build.sh` refuses to build if the string `TXEN` appears anywhere in `src/`. There are no radio shortcuts (`SHORTS = 0`) and no PPI channels, so no event can start the transmitter either.

## What it measures

The radio (Bluetooth LE 1 Mbit/s mode, fast ramp up) steps through 2400..2480 MHz in 1 MHz steps (81 channels, channel *n* = 2400 + *n* MHz). Per channel: receiver on, wait until ready, start listening, take one signal strength (RSSI) sample, receiver off. One pass over all 81 channels is a *sweep* (a few milliseconds). Every radio wait has a 1 ms limit, so a stuck radio cannot block USB; the number of such timeouts is counted (`v` shows it).

Per report interval (default 1000 ms, timed by a hardware timer on the crystal clock) it keeps, per channel:

- **max**: the strongest level seen, as a -dBm magnitude (`2D` = -45 dBm; `7F` = no sample in this interval);
- **busy**: the share of samples at or above the threshold (default -80 dBm), in percent, rounded;
- **near**: the same for a second, higher threshold (default -50 dBm). Devices on the same desk as the dongle (device 1 and the 8a during the soak) come in at about -30 to -45 dBm, sources in other rooms or houses are usually weaker, so *near* mostly shows our own link and *busy* minus *near* mostly the rest.

Reports start by themselves at power up. LED1 (green) toggles at each report.

## Line format

One ASCII line per interval, ended by CR LF:

```
R <ms since boot> <sweeps> <max: 81 x 2 hex digits> <busy: 81 x 2 hex digits> <near: 81 x 2 hex digits>
```

Builds up to `6dec5b6` sent no *near* field (`bandlog.py`'s `parse_r` reads both). `ms since boot` and `sweeps` are decimal; the hex fields have channel 0 (2400 MHz) first and no separators (upper case hex). If the host is not reading and the USB send buffer is full, whole lines are dropped, never cut or delayed. `ms since boot` is a 32 bit count (wraps after 49 days).

## Commands

ASCII, case sensitive, ended by CR or LF; every reply ends with CR LF.

| Command | Reply | What it does |
|---|---|---|
| `v` | `V tbxband <version> pselreset=<8 hex> timeouts=<n> i=<ms> t=<dbm> u=<dbm>` | Version (`git describe` of the repo at build time), UICR PSELRESET[0] (`00000012` = reset pin set up), radio timeouts since boot, the current settings |
| `i <ms>` | `OK i <ms>` | Report interval, 100..60000 ms; starts a new interval |
| `t <dbm>` | `OK t <dbm>` | Busy threshold, -100..-20 dBm; starts a new interval |
| `u <dbm>` | `OK u <dbm>` | Near threshold, -100..-20 dBm; starts a new interval |
| `s` | `OK s` | Stop sweeping and reporting |
| `g` | `OK g` | Go: sweep and report again, from a new interval |
| `boot` | `OK boot`, then the dongle resets | Into the bootloader (below) |
| anything else | `ERR <reason>` | |

## USB

VID 0x1209, PID 0x0001 (the pid.codes test ID, for private use), manufacturer `divoom-bench`, product `band monitor`, serial = the chip's factory ID (FICR DEVICEID[1] then [0], 16 upper case hex digits). Linux names it

```
/dev/serial/by-id/usb-divoom-bench_band_monitor_<SERIAL>-if00
```

which is what `bandlog.py` looks for.

## Build

Inside the `divoom-fw` distrobox (arm-none-eabi-gcc 15.2):

```sh
tools/dongle/get-deps.sh                                   # once: TinyUSB, nrfx, CMSIS_5 at pinned commits into deps/
distrobox enter divoom-fw -- tools/dongle/build.sh
```

Output in `build/`: `tbxband.hex` (for the bootloader's tools), `tbxband.bin` (starts at flash 0x1000), `tbxband.elf`, `tbxband.map`. The build checks that the vector table is at 0x1000, that everything stored in flash lies within 0x1000..0xE0000 and RAM within 0x20000008..0x20040000 (the bootloader's MBR keeps the first 8 bytes).

Sources in `src/`: `main.c` (clock, USB power, radio sweep, reports, commands), `usb_descriptors.c`, `tusb_config.h`, `nrfx_config.h` and `nrfx_glue.h` (only nrfx's MDK and register helpers are used, no nrfx drivers), `tbxband.ld`. Third party code, pinned in `tools/UPSTREAM.md`: TinyUSB (device stack and nRF USB driver), nrfx (MDK: startup, `SystemInit`, register headers), CMSIS_5 (Cortex-M core headers).

## Bootloader (DFU mode)

`boot` (or `python3 ~/divoom/tools/bandlog.py --boot`) answers `OK boot`, waits 50 ms so the reply goes out, then pulls P0.19 low. On the dongle P0.19 is wired to the reset pin (P0.18), so the chip resets, and after a pin reset the Open Bootloader stays in DFU mode (the red LED pulses) ready for a new application. If the chip is still running 100 ms later it lets go of P0.19 and answers `ERR boot: no reset (pselreset=...)`.

This needs UICR PSELRESET[0] and [1] = 18 (P0.18 as the reset pin). The factory bootloader normally sets them; if not, `SystemInit` (built with `CONFIG_GPIO_AS_PINRESET`) writes them once at the first start and resets. `v` shows the value. By hand, pressing the dongle's RESET button (the one that points sideways) does the same.

Which tool loads the new image in DFU mode is not decided yet.

## Logger

`tools/bench/bandlog.py` (stdlib only): opens the port, sends `v`, `i 1000`, `g`, and writes every line with the host's local time in front to `~/divoom/reads/soak/band-YYYYMMDD.log` (gzipped after its day). It retries every 10 s if the port disappears. `--show` also prints each report compactly, `--boot` puts the dongle into DFU mode, `--selftest` checks the report parser.
