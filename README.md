# MyTimeBox: custom firmware for the Divoom Timebox Evo

A replacement firmware for the **Divoom Timebox Evo** pixel clock and Bluetooth speaker (the older generation with an Anyka AK1052 chip), written from scratch, with an Android app to control it. It keeps the clock's own boot code and the display board's controller, and replaces everything else: the clock, the alarms, the display, the audio, and the whole Bluetooth stack down to the radio's link controller.

> **Status:** personal hobby project, in daily use on two clocks. It works well for its author; it has not been tried by anyone else yet. Installing it means opening the clock and working on its flash chip. You can lose the clock's original firmware if you skip the backup steps. No warranty of any kind. Not affiliated with Divoom or Anyka.

## What it does

- **Clock**: several clock faces and fonts, hour and minute colours, a night face, brightness, a music visualiser (six styles), the stock animations from your clock's flash.
- **Alarms**: ten alarms with days of the week, snooze per alarm, a holiday pause, your own alarm sounds (`tools/make-voice.py` puts them in the clock's sound region); an alarm rings even while music plays.
- **Speaker**: Bluetooth A2DP sink (SBC, 44.1 kHz), AVRCP absolute volume and play, next and previous on the keys, 0.5 dB volume steps with loudness compensation, reconnects to the last phone at power on and after an out of range drop.
- **App link**: a Bluetooth LE service the Android app uses (settings, alarms, display, battery, firmware updates); pairing only in pairing mode.
- **Updates**: two program slots with a trial boot and automatic revert after three failed starts; install over the UART link, over Bluetooth from a Linux PC, or from the Android app (which carries the firmware).
- **Our own Bluetooth controller** (`firmware/ctrl/`): LE advertising, connections, encryption and data length extension; classic Bluetooth (BR) paging and page scan, role switch, Secure Simple Pairing (P-192), E0 encryption, AFH. The vendor's Bluetooth library is not used: an image from this repository contains no vendor code. [BTstack](https://github.com/bluekitchen/btstack) is the host stack on top.

## What you need

- A **Divoom Timebox Evo with an AK1052** inside (check the chip marking; the newer "TimeBox-Evo-audio" with an Anyka 105xE is **not** supported).
- A **Raspberry Pi RP2040-Zero** (or another RP2040 board), a way to take the SPI flash chip off the board (hot air) and ideally a SOP-8 208 mil socket. [`docs/hardware.md`](docs/hardware.md) has the parts, the wiring and the safety rules.
- A **Linux PC** (developed on Fedora 44 and 45; any recent distribution should work) with Bluetooth (BlueZ) if you want to update over Bluetooth.
- An **Android phone** (Android 12 or newer) for the app. There is no iOS app.

## How it fits together

```
 your clock's flash (16 MiB)
 ┌─────────────────────────────────────────────────────────────────┐
 │ stage 1 boot code   │ file table │ ... │ program slot A │ slot B │ sounds, fonts, animations │ settings, keys │
 │ (vendor, kept)      │            │     │ (our firmware) │        │ (vendor assets, read)     │ (ours)         │
 └─────────────────────────────────────────────────────────────────┘
        AK1052 runs our program from flash ──UART2──> GD32 on the matrix board (stock firmware) ──> LEDs
```

Our firmware is linked to run where the stock program ran and uses a small, checked set of routines from the clock's own stage 1 boot code (`firmware/platform/stage1.h`, checked by `firmware/check.py` against your dump). The display board's GD32 keeps its stock firmware; we speak its UART protocol.

## Getting started

### 1. Back up your clock

Follow [`docs/hardware.md`](docs/hardware.md): build the programmer firmware, take the flash chip off, read it twice with `tools/dump-flash.sh`. You get `dumps/timebox-<date>-golden.bin`. **Keep copies of it in several places.** Then extract its files for the build checks:

```sh
uv run --script tools/anyka-files.py --extract analysis/files dumps/timebox-*-golden.bin
```

The firmware and the tools look for the dump as `dumps/timebox-*-golden.bin`, or wherever the environment variable `TIMEBOX_DUMP` points.

### 2. Set up the build tools

The firmware needs an ARM cross compiler and Python; the checks need a host C compiler and a few Python packages (through [uv](https://docs.astral.sh/uv/)). The development PC runs them in a [Distrobox](https://distrobox.it/) container, which keeps the host clean:

```sh
distrobox create --name divoom-fw --image registry.fedoraproject.org/fedora-toolbox:44
distrobox enter divoom-fw -- sudo dnf install -y arm-none-eabi-gcc-cs arm-none-eabi-newlib \
    arm-none-eabi-binutils-cs gcc python3 uv ffmpeg-free flashrom openocd cmake ninja-build git patch
```

(With the tools installed on the host directly, run the same commands without `distrobox enter`. Tested with arm-none-eabi-gcc 15.2.)

### 3. Build and check the firmware

```sh
firmware/build.sh      # -> firmware/build/timebox-ownhost.bin (re-runs itself in divoom-fw if the compiler is missing)
firmware/check.sh      # host tests and image checks, about 10 minutes
```

`check.sh` runs about forty test programs: the firmware's own logic on the PC (the Bluetooth controller against a model of the radio hardware, BTstack and our Bluetooth host against a scripted phone, the audio pipeline, the updater with injected faults, the settings store with power cuts at every byte), and `check.py`, which proves things about the image itself (every fixed entry point the boot code calls, no code outside its windows, no vendor bytes in the image). Stages that need your dump say `SKIPPED` without one.

The build id (`platform-v1-<n>-g<commit>`) shows on the clock's boot screen. In a copy of this repository it comes from the `VERSION` file, plus `-dirty` for local changes.

### 4. The first install

The clock's own updater cannot be used from a PC without vendor files, so the first install writes the flash directly, with the chip in the programmer:

```sh
uv run --script tools/make-flash-patch.py patch firmware/build/timebox-ownhost.bin
#   -> firmware/build/flash-timebox-ownhost.bin and flash-layout.txt: your dump with our program
#      in the second program slot and the file table pointing at it (the same swap the stock updater does)
tools/flash-socket.sh firmware/build/flash-timebox-ownhost.bin firmware/build/flash-layout.txt prog1
tools/flash-socket.sh firmware/build/flash-timebox-ownhost.bin firmware/build/flash-layout.txt filetable
```

`flash-socket.sh` refuses unless the chip reads back exactly as expected (try `DRY_RUN=1` first). Put the chip back in the clock, connect the UART link (GND, TX0, RX0; [`docs/hardware.md`](docs/hardware.md)), power on and watch the boot log:

```sh
python3 tools/uartcap.py 60      # 60 s of log: stage 1 "INIT", then our banner and "selftest: 8 of 8 passed"
```

Then add the second program slot, once (a file table change; Bluetooth updates need it):

```sh
python3 tools/tbx.py slot setup --yes
python3 tools/tbx.py slot           # running=A, progb=yes
```

**Back to stock:** `tools/make-flash-patch.py revert` rebuilds the original file table and program from your dump; write those regions the same way.

### 5. Updating

Once the clock runs our firmware, it updates itself; the chip stays in the clock and the battery connected:

```sh
python3 tools/update.py firmware/build/timebox-ownhost.bin --dry-run   # link test
python3 tools/update.py firmware/build/timebox-ownhost.bin              # over the UART link
python3 tools/update.py --bt AA:BB:CC:DD:EE:FF firmware/build/timebox-ownhost.bin   # over Bluetooth
```

The two routes differ. Over the UART link the updater (running from RAM) rewrites the slot that runs, so a build that does not start needs the chip in the programmer again (`flash-socket.sh`). Over Bluetooth, and from the Android app, the new build goes into the other slot and runs on trial: if it does not confirm itself within three starts, the clock goes back to the previous slot by itself (`tbx.py slot swap --yes` is the way back by hand). An update over Bluetooth needs the PC paired with the clock once (put the clock in pairing mode from its menu). The app updates the clock to the firmware it carries.

`tools/tbx.py` talks to the running firmware over the UART link (`tbx.py --help`): status, time sync, settings, alarms, audio tests, Bluetooth state and much more.

## The Android app

Download the APK from the [Releases](../../releases) page and install it (allow installs from your browser). It needs Bluetooth permission only (no location). It finds clocks running this firmware, pairs (put the clock in pairing mode), and has four tabs: Home (time, volume, battery, music), Alarms, Display, and Devices (several clocks, settings backup and restore, firmware update).

To build it yourself you need JDK 25 and the Android SDK (platform 37, build tools 36.0.0); see [`app/android/README.md`](app/android/README.md). `app/android/build.sh` builds the firmware first and bundles it; `app/android/build.sh release` builds a release APK, signed when the `MYTIMEBOX_KEYSTORE*` variables name your key (unsigned otherwise).

## Repository layout

| Path | What |
|---|---|
| `firmware/` | the firmware: `platform/` (boot glue, interrupts, timers, heap, log, updater), `drivers/` (display link, keys, battery, RTC, audio, flash), `app/` (clock, alarms, faces, media, settings, commands), `bt/` (our Bluetooth host on BTstack: A2DP, AVRCP, the app link, the update link), `ctrl/` (our Bluetooth controller), `test/` (host tests), `third_party/`; `build.sh`, `check.sh`, `check.py`; **`firmware/README.md` is the detailed design document** |
| `tools/` | PC tools: `update.py` (install a build), `tbx.py` (command line), `uartcap.py` (log), `dump-flash.sh`, `flash-socket.sh`, `make-flash-patch.py`, `anyka-files.py`, `ble.py` (the app link from a PC), `bt-ota.py` (talks to the stock firmware's updater), `make-voice.py` (your alarm sounds), the programmer build, `dongle/` (an optional 2.4 GHz band monitor on an nRF52840 dongle) |
| `app/android/` | the Android app (Kotlin, Jetpack Compose) |
| `docs/hardware.md` | the hardware, the programmer, dumping, the UART link, safety |
| `analysis/` | hardware notes: the AK1052 pin map, the Bluetooth baseband's registers |

Comments and `firmware/README.md` often name plan documents and research notes (`analysis/...`, `m8-plan.md`, "plan 20") that are not part of this repository: they are the private working notes behind the code.

## Known issues and limitations

- **First install needs the flash chip out** (or careful in circuit work), and a dump of your own clock. A closed clock can in principle take our firmware through its stock Bluetooth updater (`tools/bt-ota.py`, used on the author's second clock), but the update image that tool builds needs the boot code and board file from a dump of a clock you own, so it does not help a newcomer yet.
- **Your dump is needed to build the flash image and for part of the checks**; nothing of the vendor's firmware can be distributed here.
- **Classic Bluetooth is basic rate only** (no EDR): plenty for SBC music, but no faster data. No calls (no SCO), no sniff mode, no AAC.
- **Pairing is Just Works** (no code shown on the screen); pairing is accepted only while the clock is in pairing mode. The clock keeps four classic Bluetooth bonds; a fifth replaces the oldest.
- **One phone streams at a time** (the clock reconnects to the last one).
- **A phone may not reconnect by itself** if its Bluetooth was switched off within about two seconds of the clock connecting to it, before audio started (seen on a Pixel 8a, 3 of 3 times): the phone then has no audio device to restore. The clock's reconnect at its next radio start, or connecting from the phone's Bluetooth settings, brings it back.
- **A missed reconnect**, once in a two week automated test (224 phone reconnects), cause unknown.
- **Android only**; the app has been used on a Pixel 8a and a tablet.
- **Memory is the tight resource**: the heap is about 57 KB at boot with a 56 KB floor checked at link time; at run time the lowest free heap seen in two weeks was about 30 KB.
- **The GD32 display controller keeps its stock firmware**, and the clock's stage 1 boot code must stay in place; both are from the vendor and are on your clock already.
- The clock's own Divoom app does not work with this firmware.

## Testing behind it

Before it became the default, our Bluetooth controller ran a two week automated soak on a clock with a phone: 913 music streams (4.4 million packets, none lost), 42 of 42 alarms, 14 of 14 Bluetooth updates, phone and radio reconnects every hour, no unplanned restart. The host tests run on every change.

## Licence

Our code and documentation: **MIT** ([`LICENSE`](LICENSE)). Third party code keeps its own licence ([`THIRD_PARTY.md`](THIRD_PARTY.md)). **BTstack's licence allows personal, non commercial use only**, and every firmware image links it, so firmware images and the APK are for personal use.

This project contains no firmware, sounds, fonts or animations of Divoom's; it reads them from your own clock's flash.
