# timebox: custom PROG for the Divoom Timebox Evo (AK1052D), a clock

Today (plan 20 M8.4): the default build (`firmware/build.sh`, `build/timebox-ownhost.*`) runs our own Bluetooth controller (`ctrl/`) with BTstack as the host; the vendor controller BBLib2, which the paragraphs below and the sections "Bluetooth stage 0" to "Bluetooth stage 2" describe, left the tree at plan 20 M8.4 (its last images in `~/divoom/steps/bblib2-final/`, build `platform-v1-532-g90a55dc`). Those sections stay as history.

`timebox` replaces the vendor PROG file only. The vendor stage 1 (flash 0x0..0x7FFF) stays byte for byte in flash and boots it from the PROG1 slot. **Bluetooth stage 3** (this build, `analysis/bt/00-plan.md`) adds the audio side of an A2DP sink without the radio: an SBC decoder (vendored Bluedroid, Apache-2.0), the sink pipeline (RTP, jitter queue, rate matching by sample drop and insert), canned SBC clips fed as A2DP packets by a fake media channel, and display sends sliced so the main loop never waits for the GD32 link (section "Bluetooth stage 3 (SBC and A2DP pipeline)"). **Bluetooth stage 0** placed the vendor link controller BBLib2 at its original addresses (taken from the user's own dump at build time, checked at boot, not called yet), added IRQ and IRQ off timing, a read only Bluetooth register dump and a faster updater (section "Bluetooth stage 0"); `BT=0` builds the audio-only firmware. Block 7 added **MP3 playback of the 52 stored voice prompts**: the VOICE file found through the file table, read from flash in small chunks and decoded by the Helix fixed point MP3 decoder inside the audio player's fill calls (section "Block 7"). Block 6 added the **audio output path**: the on chip DAC brought up the vendor way, the speaker amplifier pin, DMA fed 16 bit PCM from a ring of blocks, volume, a tone, a beep set and raw PCM behind a PCM source interface that an MP3 decoder will plug into (section "Block 6"); at boot it only logs the audio registers. Block 5 added **storage and assets**: it reads the vendor's file table, animations and font from the SPI flash and shows them (display modes clock, animation player, scrolling text), and keeps its own settings across power off in a small power fail safe store (section "Block 5"). Block 4 added **buttons, battery and charger status, power off and the RTC** and turned the unit into a clock set from the host over the UART link (section "Block 4"). Underneath is the **platform layer** of block 2 that later blocks (audio, Bluetooth) plug into:

* own IRQ handling (redirected IRQ vector, dispatch table, per line counts), critical sections on the CPSR I bit,
* 64 bit microsecond uptime from timer A, a 1 kHz tick from timer B (measured at boot), software timers (one shot, periodic) that run in the main loop,
* an event queue that ISRs can post to, a main loop that dispatches events and sleeps with WFI,
* the watchdog started and fed the vendor way (a `WDT_TEST=1` build measures its timeout),
* a first fit heap with free and coalescing, stack high water marks, a printf style UART0 log,
* the LED matrix through the stock GD32 (bring up as in hello), showing the uptime seconds,
* an **in-firmware updater**: the line `@@TBX UPDATE` on UART0 RX switches to a RAM only update loop that rewrites the PROG1 slot over the UART link (`tools/update.py`), so new builds go in with the battery and USB connected (section "Updater"),
* **host commands** on the same link: other `@@TBX ...` lines set and read the RTC, start the key learning log and report the status (`tools/tbx.py`, section "Host commands"), list the file table, play animations, switch the display mode and show or reset the settings (section "Block 5"),
* a **flash access layer**: reads anywhere in the chip through the stage 1 page API with IRQs off per call; erase and write only in the settings region, from RAM wrappers.

The first block, `hello`, is in git tag `hello-v1` (verified on the unit, notes 3.6.2); its drivers moved here with their evidence comments.

## Layout

| Path | What |
|---|---|
| `platform/stage1.h` | every stage 1 routine, stage 1 global and SoC register the firmware uses, with address, mode, signature and evidence; the four stage 1 words of the IRQ redirect; the stage 1 stack layout |
| `platform/fixed.c` | Thumb code at the fixed PROG addresses stage 1 jumps to (hooks, entry, pin mux and L2 thunk targets) |
| `platform/cpu.S` | ARM code: exception handlers at 0x26EF34 / 0x26EE24 / 0x26EE5C, `irq_entry`, critical sections, WFI, cache maintenance, CP15 and CPSR reads, `probe_read32`, `probe_read16` |
| `platform/irq.c` | IRQ redirect (`irq_patch_table`, `irq_install`), vector page probe, dispatch, line enable and counts |
| `platform/time.c` | timer A and B as the vendor programs them, uptime glue, tick ISR, timer A wrap ISR, tick preflight, delays |
| `platform/wdt.c` | watchdog start, feed, read (vendor sequences) |
| `platform/cpuclk.c` | clock step (Bluetooth stage 4a): measurement, the stock 240 MHz register sequence and UART divisor rewrite in RAM (`.clockram`), section "Clock (BT stage 4a)" |
| `platform/platform.c` | .bss, stack fill and high water marks, bring up (`platform_early_init`, `platform_irq_init`), event handlers, timers and heap wrappers, main loop |
| `platform/log.c`, `platform/fmt.c` | log lines through stage 1 `boot_print`; the formatter |
| `platform/uptime.c`, `swtimer.c`, `evq.c`, `heap.c` | pure logic (no hardware), unit tested on the host |
| `platform/updater.c` | updater, target side: UART0 RX driver (polled), main loop hook for the magic line, the RAM hardware functions (stage 1 flash API, boot_print, watchdog, reset), the erase path thunk patch |
| `platform/updproto.c`, `updproto.h` | updater protocol: frame receiver, CRC32, commands and their bounds, replies; pure logic, runs from RAM on the target and on the host in the tests |
| `platform/caltime.c` | calendar time <-> seconds since 2000-01-01 00:00:00, `YYYY-MM-DD HH:MM:SS` text; pure, host tested |
| `platform/cmdline.c` | `@@TBX ...` command lines: collection from the RX bytes, parser; pure, host tested |
| `platform/flash.c` | flash access layer: reads through the stage 1 page API, erase and write of the settings region and (Bluetooth stage 2) the key region only, each through its own functions (RAM wrappers in `.flashram`), IRQs off per stage 1 call, error events |
| `platform/platform.h` | the platform API |
| `platform/timebox.ld` | linker script: fixed sections at their addresses, the updater's RAM code and data at 0x805000 (stored in flash, copied at boot), .bss after them, heap symbols |
| `drivers/power.c` | vendor PMU / system register sequence, GPIO14 (from hello) |
| `drivers/pinmux.c` | ports of the vendor pin mux and L2 free routines that stage 1 calls back into (from hello) |
| `drivers/screen.c` | GD32 bring up, packet writer, Divoom palette frame encoder (from hello); display off before power off (black frame, command 5, GPIO13 low) |
| `drivers/power.c` (block 4 part) | power off (`power_off_now`) and soft reset, vendor `app_power_off` / `hw_soft_reset` |
| `drivers/adc.c` | SAR ADC readings: key ladder, VBAT, channel 2, vendor sequences |
| `drivers/keys.c` | key ladder and ONOFF scan (20 ms), events, key learning log |
| `drivers/battery.c` | VBAT average and percent, charger plug GPIO20, charge status bit |
| `drivers/anabus.c` | serial bus to the analog die (busy bit, request bit, frames, CRC4) |
| `drivers/rtc.c` | RTC registers on the analog die: boot dump, vendor init, read, write |
| `drivers/board.c` | copies of the BOARD key and sys sections and the ADC reference table (checked by `check.py`) |
| `drivers/hwlogic.c` | pure logic of the block 4 drivers: CRC4, RTC fields, key classification and state machine, filters, battery percent; what each key event does (`key_action`) and the volume key step (Bluetooth stage 5); host tested |
| `app/main.c` | `timebox_main`, image header at 0x200000, boot order, heartbeat, `WDT_TEST` |
| `app/selftest.c` | the boot self tests (PASS / FAIL lines) |
| `app/display.c` | the boot page: uptime digits (3x5 font), quarter second bar, build number, self test row |
| `app/clock.c` | the clock app: pages, keys, brightness, software clock synced from the RTC, battery sampling, power off and offline charge; the volume overlay (Bluetooth stage 5) |
| `app/alarm.c` | plan 12: the two alarms (trigger, ring, the radio stopped for a tune, snooze), the alarm menu on the keys, the clock set with the keys, `@@TBX ALARM` (with the holiday, plan 21); ordinary `.text` since plan 21, compiled apart (section "Alarms") |
| `app/volume.c` | Bluetooth stage 5: the one volume (`volume_set`): the player, a quiet settings update, a short rate limited log line, the phone told over AVRCP, the overlay hook |
| `app/clockface.c` | clock and status pictures (5x7 and 3x5 fonts); pure, host tested |
| `app/commands.c` | the host commands and their `@@` replies |
| `app/assets.c` | file table parser, frame stream probe and animation index, Divoom frame checks, GD32 decoder model, re-encoder; pure, host tested on the golden dump |
| `app/font.c` | FONT glyph lookup (copy of the vendor range table), text column strip; pure, host tested |
| `app/store.c` | power fail safe record store, settings record, save schedule; pure, host tested with power cuts |
| `app/settings.c` | the settings in the store: boot load, save timer, reset, flush at power off |
| `app/media.c` | assets at boot (table, CRC, index), animation player, scrolling text, display modes |
| `app/vis.c`, `app/vis.h` | plan 21: the music visualiser (analysis and the six styles pure, host tested; the glue that runs them during a Bluetooth stream) |
| `drivers/audio.h` | the audio API, the PCM source interface, the pure functions, the HAL |
| `drivers/audio.c` | the player: ring of DMA blocks, refill, amplifier timing, DAC hold, sources, status; portable (runs on the host against a model) |
| `drivers/audio_hw.c` | the audio registers: DAC bring up, sample rate, close, HP ON / OFF, amplifier pin, L2 DMA transmit, line 0 ISR, register dump |
| `drivers/audiologic.c` | pure: the vendor sample rate computation, volume steps, conversion (gain, mono to stereo, 0 -> 1), the block ring, the amplifier pin rule |
| `drivers/audio_src.c` | pure: sine tone with fades, the beep set, raw PCM |
| `app/audiocmd.c` | the audio host commands (TONE, BEEP, VOLUME, AUDIO, KEYCLICK; block 7: PLAY VOICE, MP3BENCH, the `@@MP3` line) |
| `../analysis/bt/bb-spans.txt` | the BBLib2 ranges with the SHA-256 of the dump bytes: the manifest of the BBLib2 build until plan 20 M8.4 (then `bt/bb-spans.txt`), now read by `check.py`'s clean room search (no BBLib2 bytes in any image) and `tools/bt-regscan.py` |
| `bt/bt.h`, `bt/bt_hci.c`, `bt/hci_link.h`, `bt/bt_addr.h` | Bluetooth stage 1: the controller interface (`bt_hw_*`, the RX ring; ctrl/ctrl_hci.c has it), the `@@TBX BT ...` commands (raw HCI), the HCI link to our controller (send results, packet kinds, `ctrl_hci_cmd`, `ctrl_hci_acl`), the fallback addresses (section "Bluetooth stage 1"; until plan 20 M8.4 also BBLib2's `bt/bt_hw.c`, `bt/bblib.h`, `bt/btimage.c` and `bt/bb_thunks.S`) |
| `bt/bt_peek.c` | `@@TBX BT PEEK`, the read only look at the baseband (BT=1 and CTRL=own builds) |
| `ctrl/` | plan 20 M2, M3, our own Bluetooth controller (CTRL=own builds only): `ctrl_reg.h` (the access layer), `ctrl_hw.c` (bring up and stop), `ctrl_adv.c` (the advertiser), `ctrl_ring.c` (the slot ring and the IRQ 9 handler), `ctrl_scan.c` (the passive scanner: setup, receive copy, packet ring), `ctrl_cmd.c` (`@@TBX OWN ...`, the reports) (section "Own controller (plan 20 M2)") |
| `bt/bt_host.c`, `bt/bt_port.c`, `bt/bt_host.h`, `bt/btstack_config.h`, `bt/timebox.gatt` | Bluetooth stage 2: BTstack as the host (start, shutdown, pairing, the stage 2 `@@TBX BT` words), its platform (transport on our controller's HCI layer, until plan 20 M8.4 with a shim on BBLib2; run loop, key region store, private heap), its configuration and the GATT database (section "Bluetooth stage 2"); `bt_host.c` also holds the A2DP sink of stage 4b and the AVRCP glue of stage 5 |
| `platform/diag.c`, `app/diagcmd.c` | Bluetooth stage 0: IRQ handler and IRQ off timing, stack figures; the `@@IRQ` / `@@DIAG` lines of STATUS and the BTDUMP command |
| `drivers/mp3src.h`, `drivers/mp3src.c` | block 7: MP3 PCM source on the Helix decoder: chunked flash reader, frame headers and resync, one frame per fill call, timing, heap accounting; pure apart from the decoder (host tested) |
| `app/voice.c` | block 7: the VOICE file (index parser, background sum32 check), play and bench of a prompt |
| `third_party/helix-mp3/` | Helix fixed point MP3 decoder (RPSL / RCSL), local changes listed in its `UPSTREAM.md` |
| `drivers/sbcdec.h`, `drivers/sbcdec.c` | BT stage 3: SBC frame header and one frame decode on the Bluedroid decoder; pure apart from the decoder |
| `drivers/a2dp.h`, `drivers/a2dp.c` | BT stage 3: the A2DP sink as a PCM source: RTP, jitter queue, prefill, rate controller, sample drop and insert, fades, AVRCP volume mapping; pure apart from the decoder, the heap and `uptime_us` (host tested) |
| `app/sbcplay.c`, `app/sbcclips.S`, `app/sbc/*.sbc` | BT stage 3: the canned clips (made by `tools/make-sbc-clips.py`), the fake media channel, SBCBENCH, SBCPLAY, SCREENSLICE, LOOPGAP |
| `platform/loopgap.c` | BT stage 3: main loop pass times (longest, over 5 / 10 / 20 / 40 ms); linked after the updater so its `.bss` keeps its addresses |
| `third_party/sbc-bluedroid/` | Bluedroid SBC decoder (Apache-2.0, from BTstack v1.8.3), local change listed in its `UPSTREAM.md` |
| `third_party/micro-ecc/` | micro-ecc v1.2 (BSD 2-clause), unmodified subset, and our `uecc_p192.c` (P-192 only, plan 20 M5.3, section "Secure Simple Pairing crypto"); `tools/UPSTREAM.md` |
| `third_party/btstack/` | BTstack v1.8.3 (commit `51e11ce3`), unmodified: `src/` without mesh and LE audio, `platform/embedded/`, `tool/compile_gatt.py`, `LICENSE` (personal use licence, plan D3) |
| `test/host_sbc.c`, `test/check_sbc.py` | BT stage 3: unit tests (headers, decoder, RTP, queue, rate controller, drop and insert, volume, the sink end to end on virtual time); the decoder against ffmpeg |
| `test/host_a2dp.c`, `test/check_a2dp_sim.py` | BT stage 3: the firmware's player, sink, fake channel, commands, sliced display send and loop timer on virtual time with models of the DMA, both UARTs and the decode cost; `tools/tbx.py sbcbench`, `sbcplay` end to end |
| `build.sh` | builds `build/timebox-ownhost.{elf,bin,map,lst,sym}`, our own controller with BTstack (plan 20 M8.3: the default; `MAINT=1`: the helper, `build/timebox-ownhost-maint.*`; `WDT_TEST=1`: adds `-wdttest` to the name; `BT=0`: `build/timebox-nobt.*`, without Bluetooth; `CTRL=own`: `build/timebox-own.*`; `BT=1`, the vendor controller BBLib2, is refused since plan 20 M8.4) |
| `check.sh`, `check.py` | static checks of the build, host unit tests, host wire test, flash image check |
| `test/host_units.c` | host unit tests: fmt, uptime, swtimer, evq, heap |
| `test/host_screen.c`, `test/check_wire.py` | `screen.c` and `display.c` on the host with stage 1 stubbed; the UART2 stream is parsed like the GD32 firmware does and every frame compared with an independent rendering |
| `test/host_upd_units.c` | updater protocol unit tests: CRC32, magic line, frames, every command and its rules on a simulated NOR flash |
| `test/host_upd.c`, `test/check_updater.py` | updater simulator (the protocol code, a simulated 16 MiB flash, a pseudo terminal) and the end to end test of `tools/update.py` against it, with link faults |
| `test/host_drv.c`, `test/check_crc4.py` | block 4 driver logic tests; the CRC4 also against the vendor machine code run in a small Thumb interpreter |
| `test/host_alarm.c` | plan 12: `app/alarm.c` with the real settings on a fake clock and a simulated settings region, built for BT=1 and BT=0 (section "Alarms") |
| `test/host_clock.c` | calendar (against the C library), command lines, clock face pictures against hand drawn pixel maps |
| `test/host_cmd.c`, `test/check_tbx.py` | command simulator (the firmware's command, RTC and bus code, an emulated analog die with RTC, a pseudo terminal; built as the shipped firmware, CTRL_HCI, with the fake of our HCI layer; until plan 20 M8.4 with the fake BBLib2) and the end to end test of `tools/tbx.py` |
| `test/host_hcictl.c`, `test/check_bt_sim.py` | Bluetooth stage 1: a fake of our controller's HCI layer (since plan 20 M8.4 in place of the fake BBLib2 `test/host_bblib.c`), and the raw `@@TBX BT` line protocol test against `host_cmd` |
| `test/host_ctrl.c`, `test/check_tbx_own.py`, `test/ctrl-expected.txt`, `test/ctrl_expected.py` | plan 20 M2, M3: the own controller on a recording register layer and a hardware model (with an air of advertisers for scanning), `tools/tbx.py own` against it as a simulator, the writes BBLib2 made in the emulator (advertising and scanning) and the script that extracts them from the traces |
| `test/host_assets.c` | file table, animation index and every frame of the golden dump, the GD32 decoder model, FONT glyphs |
| `test/host_store_units.c` | settings store: power cuts at every byte of every erase and write, wear, `flash.c` refusals and IRQ handling |
| `test/host_slot.c` | `app/slot.c` on a fake flash (plan 11): boot marks, revert, ways back, confirmation, change notes, `SLOT` commands, power cuts in a switch; built for BT=0 and BT=1 |
| `test/host_store.c`, `test/check_store.py` | simulator of the flash layer, assets, player, settings and commands on a 16 MiB flash image, and the end to end test of `tools/tbx.py` against it |
| `test/host_audio_units.c`, `test/check_dacsr.py` | audio unit tests (sample rate, volume, conversion, sine, tone, beeps, raw PCM, ring, interleaving and timed DMA models, pin rule); the sample rate computation against the vendor machine code in a Thumb interpreter |
| `test/host_audio.c`, `test/check_audio.py` | the player and the audio commands against a model of the DAC, the L2 DMA and the amplifier pin, and the end to end test of `tools/tbx.py` against it (stream, order, timing); block 7: with a flash image also VOICE through `flash.c` |
| `test/host_voice.c`, `test/check_voice.py`, `test/check_voice_sim.py` | block 7: VOICE index, chunked reader, headers, resync, damaged prompts, all 52 prompts through `flash.c`; the comparison with ffmpeg; `tbx.py play voice`, `mp3bench` end to end |
| `../tools/update.py` | host tool: installs a build over the UART link (the PC, port `...-if02`) or, with `--bt ADDR`, over Bluetooth into the inactive slot (plan 11) |
| `../tools/tbx.py` | host tool: `time-sync`, `gettime`, `status`, `keylog`, `log`, `files`, `play` (also `play voice N [--wait]`), `mode`, `settings`, `tone`, `beep`, `volume`, `audio`, `keyclick`, `mp3bench`, `sbcbench`, `sbcplay`, `screenslice`, `loopgap`, `btdump`, `bt ...` (stage 5: `bt avrcp play\|pause\|next\|prev`) over the same link |
| `../tools/make-sbc-clips.py` | BT stage 3: makes `app/sbc/*.sbc` from synthesized periodic signals with ffmpeg's SBC encoder |
| `../tools/make-flash-patch.py` | full 16 MiB flash image with a firmware bin in PROG1 and the swapped file table, flashrom layout, revert image |

## Architecture

```
            boot ROM -> stage 1 (flash 0x0, RAM 0x800000, unchanged in flash)
                 |  hooks 0x22F468, 0x22F378, 0x29B8B8 (timer A start), 0x22E488
                 v  entry 0x2012B4
 +---------------------------------------------------------------------------+
 | app/       main.c: bring up, heartbeat; clock.c: pages (EV_FRAME 4 Hz),  |
 |            keys (EV_KEY), battery 2 s, RTC sync 60 s, power off;          |
 |            commands.c (@@TBX lines); clockface.c, display.c, selftest.c   |
 |            media.c: file table, animation index, player, text, modes;     |
 |            settings.c: settings store, save check 1 s; assets.c, font.c,  |
 |            store.c (pure)                                                 |
 +---------------------------------------------------------------------------+
 | drivers/   power.c   pinmux.c (stage 1 calls back into it)   screen.c     |
 |            adc.c keys.c battery.c anabus.c rtc.c board.c hwlogic.c        |
 +---------------------------------------------------------------------------+
 | platform/                                                                 |
 |   main loop: wdt_feed, upd_poll (UART0 RX: magic line, @@TBX commands)   |
 |              -> event? dispatch : WFI                                     |
 |   updater (RAM only, own loop, never returns): updproto.c + updater.c    |
 |   evq (ring 32) <--- ev_post (main or ISR)                                |
 |   swtimer (16, us deadlines) <--- EV_TIMERS <--- tick ISR (line 20, 1 kHz)|
 |   uptime (64 bit us) <--- timer A count, wrap ISR (line 19, every 2 s)    |
 |   irq_dispatch <--- irq_entry (ARM) <--- 0x800018 ldr pc / 0x800AF4 ldr pc|
 |   heap (first fit)   wdt (vendor start(6), feed per loop)   log -> UART0  |
 |   flash.c: reads (any address), erase/write (store region, .flashram)    |
 +---------------------------------------------------------------------------+
 | stage 1 services: boot_print (UART0), hw_uart_open/write (UART2),         |
 | hw_gpio_*, hw_clk_*; never called inside a critical section, except the  |
 | flash page API (flash.c: CPSR I and 0x401000 = 0 around each call)       |
 +---------------------------------------------------------------------------+
```

Contexts: one foreground thread (SVC mode, stage 1 SVC stack) and the ISRs (IRQ mode, stage 1 IRQ stack, no nesting). ISRs only acknowledge, count, advance the uptime and post events; they never log or block. Software timer callbacks and event handlers always run in the main loop.

## Build and check

```sh
firmware/build.sh                          # build/timebox-ownhost.*: our own controller with BTstack (the default since plan 20 M8.3)
MAINT=1 firmware/build.sh                  # build/timebox-ownhost-maint.*: the maintenance helper on it (section "Maintenance helper")
WDT_TEST=1 firmware/build.sh               # build/timebox-ownhost-wdttest.* (TRIAL_FAIL=1: timebox-ownhost-trialfail.*)
BT=0 firmware/build.sh                     # build/timebox-nobt.*: audio-only, no Bluetooth
CTRL=own firmware/build.sh                 # build/timebox-own.*: BT=0 plus our own controller (section "Own controller (plan 20 M2)")
firmware/check.sh                          # everything below; also checks timebox-nobt and the wdttest builds if built
uv run --script tools/make-flash-patch.py patch firmware/build/timebox-ownhost.bin
                                           # build/flash-timebox-ownhost.bin, flash-layout.txt, SHA256SUMS
uv run --script tools/make-flash-patch.py revert   # build/flash-revert.bin (must equal golden)
```

Both scripts re-run themselves in the `divoom-fw` container when started on the host. **The stock flash dump**: `check.sh`, `check.py` and `make-flash-patch.py` read the unit's own dump, `TIMEBOX_DUMP` if set, else the one `dumps/timebox-*-golden.bin` (what `tools/dump-flash.sh` makes, with its `.sha256` next to it, which `make-flash-patch.py` checks), and `check.py` also the files extracted from it into `analysis/files/` (`uv run --script tools/anyka-files.py <dump> --extract analysis/files`, and `boot0.bin`, the dump's first 0x5000 bytes: `head -c 20480 <dump> > analysis/files/boot0.bin`). Without them `check.sh` runs everything else, says `SKIPPED (no dump: ...)` for each stage that needs them and counts them in its last line; `build.sh` needs neither. `BT=1` (the vendor controller BBLib2, the default build until plan 20 M8.3) stops with a message since plan 20 M8.4: BBLib2 left the tree, its last images are in `~/divoom/steps/bblib2-final/` (build `platform-v1-532-g90a55dc`). Flags: `-mcpu=arm926ej-s -mthumb -mthumb-interwork -Os -Wall -Wextra -Werror`, linked with `--gc-sections --fatal-warnings --use-blx` and `-lgcc` (only for the division helpers; the `thumb/nofp` multilib is ARMv4T code, which the ARM926 runs). `BUILD_ID` defaults to `git describe --always --dirty`. The SHA-256 of the bin identifies the content.

`check.sh` runs: `check.py` (fixed entry points against `boot0.bin`, size, RAM placement, every absolute address in literal pools and constants, copied vendor tables including the BOARD key and sys sections and the ADC reference table, the IRQ redirect encoding, the updater's RAM code: no branch or literal into the flash window), the host unit tests, the host wire test (now also the power off bytes), the updater protocol unit tests, the updater end to end simulation (`tools/update.py` against `test/host_upd.c`, with link faults), the block 4 logic tests (`test/host_drv.c`, `test/check_crc4.py`, `test/host_clock.c`), the host command simulation (`tools/tbx.py` against `test/host_cmd.c`), the block 5 tests (`test/host_assets.c`, `test/host_store_units.c`, `tools/tbx.py` against `test/host_store.c`), the block 6 tests (`test/host_audio_units.c`, `test/check_dacsr.py`, `tools/tbx.py` against `test/host_audio.c`), the block 7 tests (`test/host_voice.c`, `test/check_voice.py` against ffmpeg, `test/check_voice_sim.py`; section "Block 7"), the Bluetooth stage 3 tests (`test/host_sbc.c`, `test/check_sbc.py` against ffmpeg, `test/check_a2dp_sim.py`; section "Bluetooth stage 3 (SBC and A2DP pipeline)") and `make-flash-patch.py check`. For stage 3 `check.py` (section 11) checks that every SBC decoder function is ARM code, no decoder object has writable data, and the clips in the image equal their files. `check.py` also checks the flash access layer's RAM code (`.flashram`) like `.ramcode`, that only the updater's RAM code and `flash.c`'s two RAM wrappers refer to the stage 1 erase and write routines, and the FONT range table copy; for block 6 the copied audio tables (BOARD gpio record, oversample ratios, volume steps, gain codes), the two new pin mux rows and the stage 1 and PROG instructions the audio driver relies on (section "Block 6"); section 10 prints the layout (until plan 20 M8.4 it checked the BBLib2 ranges of a BT=1 build and kept them 0xFF in every other build, section "Bluetooth stage 0"); section 15b, the clean room search, looks for every 24 byte window of BBLib2's ranges (`analysis/bt/bb-spans.txt`, the bytes from the golden dump) in every image. Section 11b (plan 19): `.far` and `.far_ro` start at 0x26EF78 and end at or below 0x28336C, hold every Helix and SBC function and constant table and nothing of ours (linker veneers allowed, listed), and are scanned like the other code (literal pools, PROG window words); until plan 20 M8.4 it also checked that no BBLib2 span reached into the area.

## Fixed address contract

Every row is checked by `check.py` against the bytes of `analysis/files/boot0.bin` (thunk literal, vector branch, or BL/BLX call site plus thunk literal) and against the symbols and mapping symbols of the ELF.

| Address | Mode | Stage 1 caller | What stage 1 expects | timebox | Evidence |
|---|---|---|---|---|---|
| 0x2012B4 | Thumb | thunk 0x804030 (lit 0x804038 = 0x2012B5), also `jump_to_app` 0x800088 (lit 0x8000D0) | entry, never returns; boot_main ends in `b .` at 0x8043AE | `app_entry` -> `timebox_main` | 01-boot.md 5.1, disassembly 0x804354..0x8043AE |
| 0x22F468 | Thumb | thunk 0x804000 (lit 0x22F469), first hook | vendor maps BOARD, stores 0x8032A4..0x8032AC, returns 1; boot_main ignores r0 | prints, returns 1, stores nothing | decomp 0022f468.c; no stage 1 literal references 0x8032A4..0x8032AC |
| 0x22F378 | Thumb | thunk 0x80400C (lit 0x22F379) | vendor heap init 0x804000, 0x19000 | prints; own heap later | decomp 0022f378.c; stage 1 malloc/free thunks 0x801114/0x801138 not reachable from the firmware's calls |
| 0x29B8B8 | Thumb | thunk 0x804018 (lit 0x29B8B9), r0 = &{0x1052, 0x80010D, 0x22F3C9, 0x22F3E7} built at 0x80438C | vendor copies the 4 words to 0x803A8C, starts timers A and B with IRQs 19, 20, enables IRQ 16, 0x4000D8 \|= 0xA00, init array, prints CHIPID | copies words 0, 1, zeroes words 2, 3, runs 0x802084, starts timer A without IRQ, prints timer and CHIPID | disassembly 0x29B8B8..0x29B8EA, 0x29B754..0x29B7C2 |
| 0x22E488 | Thumb | thunk 0x804024 (lit 0x22E489), r0 = 0x23F0CD | vendor stores r0 at 0x803278 (used only by its GPIO IRQ handler) | prints r0, stores nothing | decomp 0022e488.c |
| 0x26EF34 | ARM | vector 0x800004 `b 0x26EF34` | undefined instruction handler | prints lr, SPSR, FAR, FSR, stops (watchdog resets) | disassembly 0x800000..0x80001C |
| 0x26EE24 | ARM | vector 0x80000C `b 0x26EE24` | prefetch abort handler | same | same |
| 0x26EE5C | ARM | vector 0x800010 `b 0x26EE5C` | data abort handler | skips the load when `probe_read32` is armed, else as above | same |
| 0x23E6CC | Thumb | thunk 0x801150 (lit 0x23E6CD), called unconditionally by `hw_gpio_set_dir` at 0x801846 with r0 = pin | vendor `hw_pinmux_release(pin)` | port for pins 13, 14, 15, 20 (and 0x24), others logged and ignored | disassembly 0x23E6CC..0x23E786, 0x23E620, 0x23E80A |
| 0x23E7D2 | Thumb | thunk 0x801168 (lit 0x23E7D3), `hw_uart_open` 0x8022E4 with r0 = n+6 when byte 0x803AA8 != 0 | 1 if a function of pinlist[id] is claimed | port | disassembly 0x23E7D2..0x23E7F4; byte 0x803AA8 set to 1 by stage 1 at 0x802892 |
| 0x23E788 | Thumb | thunk 0x801174 (lit 0x23E789), `hw_uart_open` 0x8022EE | claim pinlist[id] | port; id 8 (UART2): 0x400074[8:6] = 5 (vendor row 23) | disassembly 0x23E788, 0x23E562, 0x23E4F8; BOARD pinlist[8] = 0x10 |
| 0x22E4B8 | Thumb | thunk 0x801180 (lit 0x22E4B9), `hw_uart_open` 0x802318, only if the second L2 buffer allocation fails | free an L2 buffer | exact port | disassembly 0x22E4B8..0x22E4F8 |

No other PROG address can be reached: the 13 IRQ thunks 0x800D0C..0x800DD8 into PROG belonged to the stage 1 IRQ handler, which no longer runs (next section), and the reach sets of the stage 1 routines the firmware calls (below) contain no other helper thunk.

## IRQ redirect

**Why.** The stage 1 IRQ handler 0x800AF4 calls fixed thunks into the vendor PROG (0x800D0C..0x800DD8), runs the vendor soft timers and the display TX pump from timer B (0x8020B0 -> 0x80134C) and switches into vendor micro tasks on exit (0x800BAC..0x800C38, 0x801608, 0x801624). The firmware takes IRQ entry over instead.

**Where.** Disassembly of `boot0.bin` (ARM, `--adjust-vma=0x800000`):

```
0x800014  e1a00000  nop                 reserved vector slot (never taken on ARMv5)
0x800018  ea0002b5  b   0x800af4        IRQ vector
0x80001c  ea0002a4  b   0x800ab4        FIQ vector (left alone, FIQ stays disabled)
0x800af4  e24ee004  sub lr, lr, #4      stage 1 IRQ handler
0x800af8  e92d5fff  push {r0-r12, lr}
```

A literal scan of `boot0.bin` and `04_PROG.bin` finds no reference to 0x800014, 0x800018, 0x800AF4 or 0x800AF8; only the vector word branches to 0x800AF4. How the boot ROM forwards the CPU's vector at 0x18 to 0x800018 is not known (01-boot.md open question 1), but the stage 1 vectors are relative branches that are only right when executed at 0x8000xx (`b 0x26EF34` from 0x800004 etc.), so the word at 0x800018 is what runs. The redirect writes (`irq_patch_table`, irq.c):

```
0x800014 = &irq_entry       (0x00201378 in the current build)
0x800018 = e51ff00c         ldr pc, [pc, #-12]   -> loads [0x800014]
0x800af8 = &irq_entry
0x800af4 = e51ff004         ldr pc, [pc, #-4]    -> loads [0x800af8]
```

* Absolute loads instead of a relative `b`: they reach 0x2xxxxx from wherever the word executes, also if the RAM were mirrored at address 0 (a `b` written at 0x800018 would then land 8 MiB too low). An ARM `b` from 0x800018 would reach 0x201378 (offset about -6 MiB, range +-32 MiB), but the load needs no range at all. Neither changes lr, so `irq_entry` sees `lr_irq` as the CPU set it.
* The second patch at 0x800AF4 only matters if something still entered the stage 1 handler (a ROM that jumped there directly, or a stale cached copy of the old vector); it costs nothing because that handler is dead once the vector is patched.
* Order and caches: the old words are checked first (redirect refused if any differs); IRQ and FIQ are masked (CPSR I via `crit_enter`, F since boot, 0x401000 = 0); each literal is written before the instruction that loads it; then `cpu_code_patched` runs the stage 1 style loops: test, clean and invalidate the whole D cache (c7, c14, 3, as stage 1 0x800CE8), drain the write buffer (c7, c10, 4), invalidate the whole I cache (c7, c5, 0, as 0x800CE0). Page attributes from `boot_mmu_setup` 0x804168: 0x800000..0x802FFF are small pages with flags 0xFF2 (C = 0, B = 0: uncached, unbuffered; call at 0x8041EA), so the stores reach RAM directly; VA 0x0..0x3FFFFF is a cached write through section (0xC1A), which is why whole caches are maintained instead of single lines.
* `check.py` decodes the table from the bin: old words equal `boot0.bin`, the four addresses are exactly these (in the uncached page, no other vector touched), each instruction decodes to `ldr pc, [pc, #imm]` loading a word that the table sets earlier to the ELF address of `irq_entry`, that address is ARM code (`$a`), word aligned, bit 0 clear (an `ldr pc` with bit 0 set would switch to Thumb on ARMv5), and `irq_entry` starts with `sub lr, lr, #4` and returns with `ldmfd sp!, {.., pc}^`.
* Evidence at boot: `irq_probe_vectors` reads the CPU vector page 0x0..0x1C (data aborts are caught by the abort handler and reported, not fatal) and, if the IRQ vector is `ldr pc, [pc, #imm]`, the ROM literal it loads. This answers open question 1 on the first run.
* Verification at boot: after enabling lines 19 and 20 the firmware waits up to 20 ms for the first `irq_entry`. If none comes (or the redirect was refused), the lines are masked again and the main loop polls the tick work itself (`TICK_POLLED`): timers, events and the display still work, the `irq-redirect` self test fails and the status row turns red.

**Entry and dispatch.** `irq_entry` (ARM, cpu.S): `sub lr, lr, #4`, push r0..r3, r12, lr (6 words, the IRQ sp 0x820000 stays 8 byte aligned), `blx irq_dispatch` (Thumb C), `ldmfd sp!, {r0-r3, r12, pc}^`. `irq_dispatch` reads `0x401008 & 0x401000` (as 0x800AFC..0x800B18), serves every pending line with a handler in the vendor priority order (19, 20, 21, 0, 7, 2, 3, 4, 9, 16, 25, 14, 23, 22, 24, 18, 17, 13; 0x800B1C..0x800BA8), then the remaining lines; a pending enabled line without a handler is masked and counted (no storm). Each handler acknowledges its source like the vendor: timer A `0x400030 |= 1 << 28` (0x802120), timer B `0x400038 |= 1 << 28` (0x8020B0). No nesting; FIQ disabled (CPSR F, 0x401004 = 0).

**Stacks and canaries.** The ISRs run on the stage 1 IRQ stack (top 0x820000, 0x370 bytes, `kern_stack_init` 0x801408). Stage 1 checked the canaries 0x76543210 at 0x81FC90 (IRQ), 0x81ED04 (ABT) and 0x81D004 (SVC) after every IRQ (0x800C30, 0x800C38); its handler no longer runs, so the heartbeat checks them, and the free parts of the SVC and IRQ stacks are filled with 0x0BADF00C at boot to measure the high water marks.

**Critical sections.** `crit_enter` sets CPSR I and returns the old CPSR, `crit_exit` restores only the saved I bit (ARM `mrs`/`msr`, cpu.S), so sections nest. Rule (stage1.h): never call a stage 1 routine inside one; `hw_uart_open` reaches 0x800C58, which clears I in SVC mode. One exception: `flash.c` calls the stage 1 flash page API with CPSR I set **and** 0x401000 = 0, so a stage 1 path that clears I (the error print 0x802854) cannot let an IRQ in; it sets I again before it restores 0x401000 (section "Block 5").

## Time base, tick and software timers

| What | Value | Evidence |
|---|---|---|
| Timer A | 0x400030 = 0x1E8480 then \|= 0x4C000000; 22 bit down count in 0x400034; 1 MHz, reload every 2 s | vendor `hw_timer_init` 0x29B788..0x29B7A0; 1 MHz confirmed on the unit (notes 3.6.2) |
| Uptime | 64 bit us; each read adds the counts since the previous read, one reload when the count went up | uptime.c; exact while reads are < 2 s apart, guaranteed by the tick (1 ms) and the timer A wrap IRQ (line 19, every 2 s), either alone |
| Timer B (tick) | 0x400038 = 10 then \|= 0x4C000000, line 20 | 0x29B7A2..0x29B7AE, 0x29B7B0..0x29B7C0 |
| Tick period | **1 ms expected** (inferred): the micro task tick is a soft timer of 10 timer B ticks (`kern_microtask_create` 0x22FA0A), and movie playback runs a micro task with period frame time / 10 (`disp_movie_play_start` 0x22CB62, frame time in ms), so one micro task period is 10 ms and one timer B tick 1 ms. That means timer B counts at 10 kHz, not timer A's 1 MHz (with 1 MHz, reload 10 would be 100 kHz) | measured at boot, below |
| Software timers | 16, deadlines in us of uptime, one shot or periodic (phase kept, resync after a whole missed period) | swtimer.c |

Measured at boot, three ways: (1) `tick_preflight` polls the timer B pending flag (bit 29, the layout of timer A's flag in 0x802200, inferred for B) for 20 ms with line 20 masked and logs the count; if the estimate is outside 200..5000 Hz the reload is rescaled once (reload x rate / 1000) and measured again; a flag that stays set after its ack gives no estimate. (2) The `tick-rate` self test counts tick IRQs against timer A over 1 s and passes within 1 %. (3) The heartbeat shows `ticks` next to the uptime every 5 s.

Because deadlines are in microseconds of uptime, the tick rate only sets how soon after its deadline a timer is noticed (up to one tick plus dispatch latency), never how long it waits. The tick ISR posts one `EV_TIMERS` when `uptime >= next_due`; the main loop runs the due callbacks.

## Event queue and main loop

Ring of 32 events `{u16 type, u16 aux, u32 arg}`; post (main or ISR) and get run inside critical sections; a full ring drops and counts. Types: `EV_TIMERS` (1, platform), app types from 8 (`EV_FRAME`, `EV_SELFTEST`).

`platform_loop_once`: feed the watchdog; poll UART0 RX for the updater's magic line (`upd_poll`); in polled mode do the tick work; take one event and call its handler; with the queue empty, set CPSR I, check again, WFI, restore I. The vendor main loop idles the same way (`hw_cpu_wfi` 0x800C80 = `mcr p15, 0, r0, c7, c0, 4`, called through thunk 0x26F2A8 at 0x28EBC8 when its queues are empty). The ARM926 wakes from WFI on a pending IRQ even with I set; the IRQ is taken when I is restored, so an event posted between the check and the WFI is never slept through.

## Watchdog

| Vendor | Sequence (disassembly; the Ghidra decompile collapses the start) |
|---|---|
| `hw_wdt_stop` 0x22EC0C | 0x400048 = 0 |
| `hw_wdt_start(t)` 0x22EBC2 | t clamped to 7; 0x400048 &= ~7; = 0x40000000 \| t; \|= 0x80000000 |
| `hw_wdt_kick` 0x22EBF4 | 0x400048 \|= 0x80000000 |
| `app_wdt_start` 0x2044B8 | stop, start(6) |
| `app_wdt_feed` 0x2044CE | kick, first call of every main loop pass (0x28EB66) |

Readings on the unit (hello-run1 log): 0x403E2055 at entry (the boot ROM leaves it running; stage 1 has no reference to 0x400048), 0x003E1F30 right after writing 0, so bit 30 reads as "enabled" and the low 22 bits move on their own (a counter, inferred). The unit of t is unknown.

Policy: `wdt_start(6)` early in `timebox_main` (exactly `app_wdt_start`), then the vendor read modify write feed from the main loop and from busy waits, at most once per millisecond (the vendor's rate is about once per tick). Exceptions stop in a loop and the watchdog resets the unit. Update mode keeps the same setting and feeds from RAM (section "Updater"). The `watchdog` self test logs the register before and 5 ms after a pause in feeding (counter direction and rate) and after a feed. `WDT_TEST=1` builds stop feeding at 20 s of uptime and log `0x400048` every 100 ms: the time from `feeding stopped` to the last `wdt-test` line before stage 1 prints `INIT` again is the timeout of t = 6.

## Memory map

| Range | Use |
|---|---|
| 0x800000..0x802FFF | stage 1 code and data (uncached); the firmware writes only 0x800014, 0x800018, 0x800AF4, 0x800AF8 (IRQ redirect) and 0x8011C4 (erase path thunk literal, section "Updater") |
| 0x802FEC..0x803F30 | stage 1 bss (DrvLib hook block 0x803A8C..0x803A98 written by the DrvLib hook, as hello); BBLib2 keeps its globals at 0x8034C8..0x803523 here (Bluetooth stage 0: nothing of ours names them) |
| 0x804000..0x804FFF | stage 1 boot code; flash helpers 0x80447C.. still referenced; untouched |
| 0x805000..0x805BC0 | updater RAM code (.ramcode, 3,008 bytes in the current build), stored in flash at 0x29B938, copied by `platform_early_init` |
| 0x805BC0..0x805CE8 | updater RAM data (.ramdata: reply strings, build id) |
| 0x805D10..0x80C4F8 | firmware .bss, 26,600 bytes (current build: updater frame buffer 4,120 B, page buffer, CRC table 1 KiB, screen frame buffer and (stage 3) send queue 1,280 B, clock picture buffers, timers, event ring, exception stack 512 B; block 5: animation counts (the index itself, 6,980 bytes, is on the heap only in the anim mode since stage 4b, see below), player frame buffers 2.2 KiB and palette, text strip, flash bounce buffers 1.5 KiB; block 6: silence and staging blocks 1 KiB, player state; block 7: VOICE index 428 B, two MP3 source states 224 B each, checksum state; stage 3: sink and fake channel state, loop timer; stage 4b: the Bluetooth sink 312 B, its state 56 B, the SDP record 128 B, BTstack's A2DP and AVDTP state 1,148 B more, mostly the 10 endpoint discovery table of `a2dp.c`, 920 B; BTstack's part of it, 2,556 bytes, is zeroed at every radio start). Its start moves with the length of the build id string in `.ramdata` |
| 0x80C4F8..0x80C540 | flash access layer RAM code (.flashram: `flash_ram_erase`, `flash_ram_program`, 72 bytes), stored in flash after .ramdata, copied by `platform_early_init` |
| after .flashram | clock step RAM code (.clockram: `clk_ram_switch_240` and its helpers, the measurement loop, 936 bytes; section "Clock (BT stage 4a)"), stored in flash after .flashram, copied by `platform_early_init` |
| after .clockram | BT=1: BTstack's initialised data (`.bt_host_data`, 40 bytes since stage 4b), stored after `.bt_host_ro`, copied by `platform_early_init` and again at every radio start (section "Bluetooth stage 2") |
| ..0x81D000 | heap, from the end of the above (BT=1 build of stage 2: 0x80D990, **63,088 bytes**; BT=0: 65,792; stage 4a: 62,104 and 64,856; stage 4 with the animation index on the heap: 69,008; stage 4b (A2DP sink): 0x80C910, **67,312 bytes**, BT=0 71,728; the linker asserts >= **60 KiB** since Bluetooth stage 2, 64 KiB before; >= 56 KiB in the builds with our own controller since plan 20 M5.2, section "Classic BTstack on our controller"); the audio ring takes 8 KiB of it while the DAC is open, the MP3 decoder 28,248 bytes while a prompt plays or a bench runs (section "Block 7"), the A2DP sink 12,760 bytes and the fake channel's packet 680 bytes while SBCPLAY runs (section "Bluetooth stage 3"), the radio 32,168 bytes while it is on (36,120 before stage 4b; section "Bluetooth stage 4b"), the Bluetooth stream's sink 12,760 bytes while it plays, the animation index 6,980 bytes while the mode is anim (built at boot, freed unless the mode is anim, built again in about 240 ms of flash reads when the mode changes to anim; without room `@@PLAY err noroom` and the clock face shows) |
| 0x81D004 | SVC canary; SVC stack 0x81D008..0x81ED00 (7,416 bytes, the firmware's main stack) |
| 0x81ED04..0x81EE00 | ABT stack (data abort probe) |
| 0x81EE00..0x81F000 | FIQ stack (unused) |
| 0x81F000..0x81FBFF | L2 DMA buffers (UART TX and RX, SPI flash reads), uncached; slots >= 6 are 0x80 bytes at (slot - 6) * 0x80 from the base (`hw_l2_buf_addr` 0x80198C); the UART0 RX ring is one of them |
| 0x81FC00..0x81FC83 | L2 page table entries in use (33) |
| 0x81FC90 | IRQ canary; IRQ stack 0x81FC94..0x820000 (876 bytes) |
| 0x820000..0x823FFF | L1 page table |

### Flash layout of the image (since plan 20 M8.4)

The slot is 0x200000..0x2DF000 (913,408 bytes). BBLib2 left the tree at plan 20 M8.4 and the layout tidy (its step 7) let our code into its old ranges; the stock contract's fixed hooks stay where stage 1 calls them.

| PROG range | Sections | What |
|---|---|---|
| 0x200000, 0x2012B4..below 0x22E488 | `.image_header`, `.text`, `.rodata` | ordinary code and constants, entry first |
| 0x22E488..0x26EF40 | `.fixed_*` | ten stock contract hooks (section "Fixed address contract") |
| 0x23E7DA..0x26EE24 | (free, 0xFF) | about 198 KB; BBLib2's spans at 0x240294, 0x242AF4, 0x25D7E0, 0x2695BC until M8.4 |
| 0x26EF78.. | `.far`, `.far_ro` | the Helix MP3 and SBC decoders, ARM state (none in the helper) |
| right after `.far_ro`..below 0x29B8B8 | `.ctrl`, `.ctrl_ro` | our controller (`build/own/ctrl_*.o`); until M8.4 at 0x2890A8, behind BBLib2's last span |
| 0x29B8B8 | `.fixed_0029b8b8` | the DrvLib hook |
| 0x29B938.. | stored `.ramcode`, `.ramdata`, `.flashram`, `.clockram` | copied to RAM by `platform_early_init` |
| 0x29D000..below 0x2DF000 | `.bt_host`, `.bt_host_ro`, stored `.bt_host_data` | BTstack, the port, the host, the update link, the slots, the flash layer; until M8.4 below BBLib2's data window 0x2C4A00 |

One heap floor for every build, 56 KiB (60 KiB for BBLib2's builds and BT=0 until M8.4). Default build `timebox-ownhost` at the tidy (2026-12-05): 800,252 bytes; `.far` + `.far_ro` 0x26EF78..0x2797D0, `.ctrl` + `.ctrl_ro` 61,388 + 14,360 from 0x2797D0, **63,748 bytes left below 0x29B8B8** (about 50 before); `.bt_host` + `.bt_host_ro` 132,884 + 24,248 at 0x29D000, the image ending at 0x2C35FC: 113,156 bytes left below the slot's end; heap 57,840 bytes (floor 57,344).

## Log

Lines go to UART0 (115200 8N1) through stage 1 `boot_print`: UART TX on this chip goes through an L2 buffer and a DMA start (0x8023B8), no polled data register is known (03-hwdrv.md 5.1), and `boot_print` is proven on the unit. It blocks until the last chunk is started, fine in main context. Called in any mode but SVC the line is dropped and counted (`log drops` in the heartbeat). Format: `[seconds.millis] text`; the hooks before `app_entry` print with `tb:` and no time stamp. The formatter supports `%d %i %u %x %X %p %s %c %%`, `-`, `0`, width, `l`, `ll`; on the target `uint32_t` is `unsigned long`, so the code uses `%lu`/`%08lx` (checked by `-Wformat`). **The heartbeat while a sound plays** (plan 20 M8.2, `../analysis/bt/ctrl/m8-plan.md` 10.13): its block of about 1.6 KB waits for room in the 1 KB log ring for 73 ms (idle) to 90 ms (a ring's extra lines), measured with `LOOPGAP`, longer than the audio ring's 70 ms of queued blocks; an alarm tune underran once per heartbeat (11 in 75 s, the radio on or not). While `audio_busy()` the block is skipped (as while an A2DP stream plays, stage 4b, or `SBCPLAY` runs) and one short line comes every 10 s: `hb: playing <source>, volume <v>, <n> blocks, <k> underruns, queued <q>; heap free <f> largest <l>`; the block comes back at the first heartbeat after the sound. After it: 0 underruns in 75 s, the longest main loop pass 3 to 12 ms.

## Updater

Installs a new build into the running slot (slot A 0x7A0000, the PROG1 slot of the golden table, or since plan 11 slot B 0x9E0000; section "Bluetooth update (plan 11)") over the UART link while the unit runs on its battery, so nothing has to be unplugged. Why: the flash can only be written in circuit with the battery off (on battery the AK1052 RESET pin 3 is the audio reference VCM2 and pulling it low does not stop the chip, notes 3.6.1), so the running firmware has to write its own slot. The link is the RP2040-Zero's second USB serial port (`/dev/serial/by-id/usb-TinyUSB_TinyUSB_Device_123456-if02` on the PC; until 2026-11-12 on the old bench Pi): host writes go out on GP8 to the AK1052 **RX0** pad, the AK1052 TX0 log comes back on GP9. UART0 stays at 115200 8N1.

> **If an update is interrupted, the slot may be broken.** As long as the unit is not reset, it stays in update mode (watchdog fed, nothing else running) and `tools/update.py` can simply be run again. Once it is reset with a broken slot, stage 1 boots garbage and the only way back is the battery off flashrom path: `tools/flash-prog1.sh` (below, "First install"), or the file table back to golden to boot the stock firmware (section "How to revert"). The updater never touches anything outside the slot, so stage 1, the file table and the stock program at 0x6C0000 always survive.

### Design

```
 normal mode (flash code)                     update mode (RAM code only, never returns)
 main loop: upd_poll ── "@@TBX UPDATE\n" ──>  upd_start: log line, CPSR I, 0x401000 = 0, 0x401004 = 0
   UART0 RX ring -> magic line matcher          upd_run (RAM): CPSR I+F, READY, then per loop pass:
   other bytes counted, dropped                   feed the watchdog (once per ms), CPSR I+F again,
                                                  read UART0 RX, feed bytes to the frame receiver,
                                                  run a complete frame, answer with a @@ line
 stage 1 used from RAM: boot_print (replies), hw_flash_read_pages / write_pages / erase_4k / erase_64k
```

* **Entry.** The main loop polls UART0 RX on every pass (`upd_poll`, at least once per 1 ms tick). Only the exact line `@@TBX UPDATE\n` enters update mode; every other byte is counted in the heartbeat (`hb: upd rx on, bytes N ignored N magic N cmds N`). Other complete `@@TBX ...` lines also go to the host command handler (section "Host commands"); the magic line is matched first, on its newline, so it never reaches the handler. No interrupt is used.
* **RAM only.** Update mode runs from `.ramcode` / `.ramdata` (linked at 0x805000, stored in flash after the last fixed section, copied by `platform_early_init`, then D cache clean and I cache invalidate) and `.bss`. It calls only stage 1 RAM routines (`boot_print`, the flash page API) and touches only registers. It never executes or reads the flash window 0x200000..0x3FFFFF: `check.py` disassembles `.ramcode` and fails on any B / BL / BLX target outside `.ramcode`, any `ldr pc` / `mov pc`, any linker veneer, any literal pool word in 0x200000..0x3FFFFF, any non text `.ramdata` word there, and any stage 1 address other than the vetted ones (boot_print, the four flash routines, the thunk literal). The updater sources are compiled with `no-jump-tables` and `no-tree-loop-distribute-patterns` (GCC pragmas): without them GCC turns the command if chain into a libgcc switch helper in flash (seen, and caught by the check) or loops into `memcpy` calls.
* **Interrupts.** Off at the controller (0x401000 = 0, 0x401004 = 0) for the whole of update mode, and CPSR I and F set on every loop pass: stage 1 `boot_print` clears I on its way (`hw_l2_buf_select` 0x8019FC ends in 0x800C58, `bic` of I in SVC mode), so the controller mask is what keeps every IRQ out; the flash routines mask 0x401000 themselves (`hw_spi_enter_cmd_mode` 0x802AEC = `kern_crit_enter` + XIP pause) and restore the 0 we left.
* **Watchdog.** Not stopped: it keeps the vendor setting (start(6), 12.7 s measured, notes 3.6.3) and the RAM loop feeds it with the vendor kick (`0x400048 |= 0x80000000`) at most once per ms, also between the 4 KiB steps of long operations. If the RAM code ever hung, the watchdog would reset the unit.
* **Leaving.** Only by a reset: REBOOT (after a verified CRC), ABORT (only if the slot was not changed in this session), or 10 minutes without any received byte while the slot is unchanged (an accidental entry cannot hang the unit). With a changed and unverified slot the loop waits for the host indefinitely, so an interrupted update can be resumed.
* **Reset.** Vendor `hw_soft_reset` 0x20D7F8 (used after its own OTA update, `ota_apply_update` 0x23C136): watchdog stop (0x400048 = 0), `hw_wdt_start(0)` (&= ~7, = 0x40000000, |= 0x80000000), spin. t = 0 resetting at once is inferred (02-kernel). Before that the updater waits for UART0 TX ready and 15 ms more, so the reply line is on the wire. If t = 0 were not immediate, the spin without feeding still ends in a watchdog reset.

### UART0 RX (evidence)

No polled RX data register is known (03-hwdrv.md 5.1). RX goes through an L2 DMA ring, as in the vendor UART driver (only used by the vendor for UART2, same register layout at + n * 0x1000):

| Step | Registers | Vendor evidence |
|---|---|---|
| UART0 open with an RX L2 buffer | stage 1 at boot: `hw_uart_open(0, 115200)` (boot_main 0x80403C -> 0x8000E0 -> 0x802240): clock, divisor `0x30A00000 \| div` into 0x430000, +0xC = 0, +4 = 0, L2 ids 7 (TX) and 8 (RX) allocated (0x8022FC, 0x80230C -> `hw_l2_alloc_buf` 0x801C2C) | disassembly 0x802240..0x802320 |
| Pin mux of both UART0 pads | first open: 0x80287C, `0x400070 [23:18] = 0b001001` (two 3 bit pad fields set to function 1; TX0 pin 32, RX0 pin 33, inferred) | disassembly 0x80287C..0x802892 |
| Ring address | `hw_l2_buf_addr(8, &addr, &size, &slot)` 0x80198C: 0x80 bytes at 0x800000 + (word 0x80398C << 12) + (slot - 6) * 0x80, in the uncached L2 page 0x81F000 | 0x80198C..0x8019D6; vendor calls it through thunk 0x26F29C at 0x28A36A |
| RX on (upd_init, as `hw_uart_rx_enable` 0x28A2E0 without its callback and IRQ line) | +0 \|= 0x20000000; +0xC &= ~0x1F, \|= 0x83F; +8 &= 0x01FFFFFF, \|= 0x02000000; +0xC &= 0xFF000FFF; read the ring index; +0xC &= ~0x20; +4 \|= 0x14C00000 (after waiting for TX ready); 0x401000 bit 2 stays 0 | 0x28A32A..0x28A390 |
| Status acknowledge (each poll, as the ISR body 0x28A858) | read +4; if bit 1 or 17: write it back \| 2; bit 3: \| 8; bit 2: +0xC \|= 0x80000000, then +4 \|= 4; bit 30: +0xC \|= 0x80000020, &= ~0x20, then +4 = value \| 0x40000000. The firmware waits for TX ready (+4 bit 19, at most 20 ms by timer A: a poll count would shrink at 240 MHz) and reads +4 again before writing it back | 0x28A872..0x28A8B8 |
| New bytes (each poll, as `hw_uart_rx_poll_ring` 0x28A950) | write index = (+8 << 12) >> 25 (bits 19:13, 0..127); bytes from the last index up to it, wrapping at 0x80 | 0x28A964..0x28A9AE |

`upd_init` logs the UART0 registers before and after, the ring address and the result of the thunk patch; the heartbeat shows the RX byte count, the ring index and the status flags seen, so the first boot of this build shows whether RX works before any update is tried (hardware checks below). The ring holds 128 bytes, 11 ms at 115200: the main loop polls at least every 1 ms except while it logs (about 5 to 9 ms per line), the update loop polls continuously except while it executes a frame, when the host is waiting for the reply (stop and wait).

### Stage 1 flash API and the erase path thunk

`hw_flash_read_pages(page, buf, n)` 0x800418, `hw_flash_write_pages(page, buf, n)` 0x800E58, `hw_flash_erase_4k(sector)` 0x800EEC, `hw_flash_erase_64k(block)` 0x800ED0: 256 byte pages, flash addresses (not the window), buffers 4 byte aligned, each pauses XIP and masks 0x401000 itself, waits for the flash with `hw_flash_wait_ready` 0x80057A (up to 100,000 status reads; erase suspend mode is off: SPIP +0x1A = 0xAA, bit 6 clear). Reach sets in `platform/stage1.h`. All stage 1 RAM code, except one call: `hw_flash_erase_cmd` 0x800FC0 first calls 0x802ABC, which calls **PROG 0x209E18** through thunk 0x8011BC (literal 0x8011C4 = 0x00209E19), before it pauses XIP. In the vendor program that function decides whether audio keeps its L2 DMA IRQ during a 4 KiB erase; in this firmware 0x209E18 is unrelated code and during an update possibly erased flash. `upd_init` therefore points the literal (uncached stage 1 page, data for an `ldr`, no cache maintenance needed) at `upd_s1_no_audio` in `.ramcode` (`movs r0, #0; bx lr`), the vendor's own "no audio" path; the old value is checked first, the RAM code checks the literal again before every erase and refuses ERASE (NAK `patch`) if it differs. `check.py` verifies the call chain 0x800FC6 -> 0x802ABC -> 0x8011BC in `boot0.bin`, the old value and the replacement.

A 64 KiB erase may outlast the 100,000 status reads (about 0.1 to 0.5 s, not measured): the routine then returns 0 while the chip is still busy. The updater retries the erase up to 3 times (the chip ignores commands while busy, the retry's own wait covers the rest) and always reads the range back.

### Protocol (v1)

Magic line `@@TBX UPDATE\n`, answered by `@@READY v1 slot=007a0000 size=000df000 page=4096 build=<build id>` (`slot=009e0000` while slot B runs, plan 11; `00000000` would mean no slot: every change refused with `noslot`). The same line in update mode (between frames) answers READY again and forgets the last sequence number, so a restarted host can start over. Then binary frames, one in flight; every reply is one text line on the UART0 log (no other log lines in update mode):

| Offset | Size | Field |
|---|---|---|
| 0 | 4 | magic `TBXF` |
| 4 | 1 | type |
| 5 | 1 | flags, 0 |
| 6 | 2 | seq, little endian; new number per new frame, same number for a retry |
| 8 | 4 | off: slot offset; flash address = slot + off (0x7A0000, or 0x9E0000 while slot B runs) |
| 12 | 4 | len: range length; for WRITE also the payload length |
| 16 | 4 | arg: REBOOT: the CRC32 of the whole slot; else 0 |
| 20 | len | payload (WRITE only) |
| 20 + len | 4 | CRC32 (zlib, IEEE 802.3) of bytes 0 .. 20 + len - 1, little endian |

| Type | Request | Rules | Reply |
|---|---|---|---|
| 1 PING | | | `@@ACK <seq> rx=.. junk=.. frames=.. crcerr=.. timeouts=.. dups=.. naks=.. eraseretries=..` |
| 2 ERASE | off, len | multiples of 4096; 64 KiB erase where aligned, else 4 KiB; up to 3 tries per unit; reads back 0xFF | `@@ACK <seq> us=<device time>` |
| 3 WRITE | off, len, data | multiples of 256, 1..4096 bytes; range must read blank first; all 0xFF pages skipped; read back and compared | `@@ACK <seq> us=..` |
| 4 CRC | off, len | multiples of 256; read through `hw_flash_read_pages` in 4 KiB steps | `@@CRC <seq> <crc32> us=..` |
| 5 REBOOT | arg = CRC32 | only if the last CRC covered the whole slot, was taken after the last ERASE / WRITE and equals arg | `@@ACK <seq>`, then reset |
| 6 ABORT | | only if the slot was not changed in this session | `@@ACK <seq>`, then reset |

`<seq>` is 4 hex digits, `<crc32>` 8. Refusals: `@@NAK <seq> <reason>` with reason `crc` (frame CRC), `len` (WRITE length 0 or above 4096, refused at the header), `type`, `flags`, `bounds` (any part outside [0, 0xDF000), checked without overflow), `align`, `flash` (stage 1 routine failed), `verify` (read back differs), `notblank`, `nocrc`, `badcrc`, `dirty`, `patch`. Every offset and length is checked against the slot before any flash call, and the RAM hardware functions check again (erase and write only inside the running slot, 0x7A0000..0x87EFFF or 0x9E0000..0xABEFFF, from `upd_slot`). Type 7 (SWITCH) is the Bluetooth link's and is refused here (`type`).

Robustness: the receiver hunts for `TBXF` (and the magic line) between frames; a frame whose bytes stop for 200 ms is dropped; a frame with a bad CRC is answered `NAK crc`; a frame with the sequence number of the last successful one is answered with the cached reply and not run again (lost reply). The host retries on a timeout (after 0.3 s of quiet) and on `NAK crc` / `NAK flash`, up to 5 times per frame; a WRITE refused with `verify` / `notblank` erases that sector again and rewrites it.

Trade off of REBOOT: the slot is already overwritten when the CRC is checked, so the check cannot keep the old firmware; it only guarantees that a corrupt slot is never booted silently. A mismatch leaves the unit in update mode, where the host can try again.

### Timing (115200 baud, 11,520 bytes/s; estimates, not measured)

| Phase | Current build | Whole slot image |
|---|---|---|
| Erase 13 x 64 KiB + 15 x 4 KiB, plus blank read back | about 3 to 8 s (typical SPI NOR erase times, inferred) | same |
| Write: 4 KiB frames of 4,120 bytes, only non blank sectors | 12 sectors (the bin is mostly 0xFF fill between the fixed addresses): 4.3 s on the wire, plus about 20 ms per frame | 223 sectors: 80 s |
| CRC32 of the slot (913,408 bytes read back) | under 2 s (inferred) | same |
| Total | **about 10 to 15 s** | about 90 s |

`update.py -v` prints the device time (`us=`) of every ERASE, WRITE and CRC: the first real run measures the erase and program times. Since Bluetooth stage 0 the tool compares first and erases and writes only the sectors that differ (`--full` for the old whole slot path); timing of that in section "Bluetooth stage 0".

### First install (battery off, flashrom)

A unit that runs a build without the updater gets this build once the old way (with a verified backup of the chip): build and check, `uv run --script tools/make-flash-patch.py patch firmware/build/timebox-ownhost.bin`, copy `flash-timebox-ownhost.bin` (as `flash-timebox.bin`), `flash-layout.txt`, `SHA256SUMS` to `~/divoom/timebox/`, then with the battery and USB disconnected and the Zero's 3V3 connected:

```sh
~/divoom/tools/flash-prog1.sh ~/divoom/timebox/flash-timebox.bin ~/divoom/timebox/flash-layout.txt
```

(the script proves the reset hold first, writes `prog1` at 8 MHz, lets flashrom verify the chip). Then disconnect the Zero's 3V3, reconnect the battery and start the unit; keep the GP8 -> RX0, GP9 <- TX0 and GND wires.

### Updating (everything connected)

Copy the new `firmware/build/timebox-ownhost.bin` (until plan 20 M8.4 the BT=1 build's `timebox.bin`; the examples below keep that name) and `tools/update.py` to `~/divoom/timebox/` and `~/divoom/tools/`, then (the unit running a build with the updater, battery and USB connected, serprog on the Zero):

```sh
python3 ~/divoom/tools/update.py ~/divoom/timebox/timebox.bin --dry-run   # link test, nothing written
python3 ~/divoom/tools/update.py ~/divoom/timebox/timebox.bin
```

No flashrom session may run at the same time (same Zero; the update uses only `...-if02`). Expected output (times are estimates; `x` = varies):

```
update.py: image ~/divoom/timebox/timebox.bin: 640572 bytes, build <new id>, CRC32 of the padded slot xxxxxxxx
update.py: slot 0x7a0000 + 0xdf000, 79 of 223 sectors not blank (only those that differ are written); port /dev/serial/by-id/usb-TinyUSB_TinyUSB_Device_123456-if02 at 115200
[   0.0 s] sending "@@TBX UPDATE" (attempt 1 of 5)
[   0.0 s] READY: device runs build <old id>, protocol v1, slot 007a0000 size 000df000 page 4096
[   0.1 s] device counters: rx=24 junk=0 frames=1 crcerr=0 timeouts=0 dups=0 naks=0 eraseretries=0
[   x.x s] compare: 5 of 14 blocks and 32 of 223 sectors differ (94 CRC frames, x.x s)
[   x.x s] erase: 32 sectors that differ, 5 frames
[   x.x s] erase done in x.x s (device time x.x s)
[   x.x s] write: 32 sectors, 131072 bytes
[   x.x s] write 4/32 sectors, 12%, 10.x kB/s, ETA x s, retries 0
...
[   x.x s] write done in 1x.x s, 10.x kB/s (device programming and verify time 0.x s)
[   x.x s] verify: slot CRC32 xxxxxxxx = image CRC32 (read in x.x s)
[   x.x s] device counters: rx=xxxxx junk=0 frames=xxx crcerr=0 timeouts=0 dups=0 naks=0 eraseretries=0
[   x.x s] REBOOT accepted
[   x.x s] link: xxxxxx bytes sent, xxxx received in update mode and before: 12.x s of wire time at 115200 baud
[   x.x s] boot: stage 1 INIT000000a0
[   x.x s] boot: banner build <new id> (as expected)
[   x.x s] boot: selftest: 8 of 8 passed
[   x.x s] done, host retries 0, NAKs 0, timeouts 0
```

Exit code 0 only if the new banner shows the image's build id and all self tests passed. `--dry-run` instead prints `slot CRC32 .., image ..: the slot holds this image` (or `different`), `ABORT accepted: the device reboots its unchanged firmware` and the boot of the old build. `--no-reboot` stops after the verify (unit stays in update mode), `--verify-reboot` then only checks the CRC and reboots.

UART0 log of the unit: `[ x.xxx] upd: update request, entering update mode (RAM only, IRQs off, watchdog fed from RAM); replies follow as @@ lines`, the `@@` replies, then stage 1 `INIT000000a0` and the normal boot.

### Tests without hardware

`check.sh` runs `test/host_upd_units.c` (1,923 checks since plan 11: CRC32 vectors, magic line matcher, frames split / garbled / timed out / repeated, every command with its bounds, alignment and state rules, erase retry, verify failure, no flash call outside the slot, all of it with slot A and with slot B running, no slot; the Bluetooth step engine, section "Bluetooth update (plan 11)") and `test/check_updater.py`: `tools/update.py` against `test/host_upd.c` (the same `updproto.c`, a 16 MiB flash loaded from the golden dump, a pseudo terminal) for a dry run, an update with compare first (only the differing sectors erased), a `--full` update with a corrupted ERASE frame, a corrupted WRITE payload and a lost byte (all recovered by retries; the slot equals the padded image; every byte outside the slot equals the initial flash), the same image again (no ERASE, no WRITE), an image with two changed sectors and a corrupted CRC frame (exactly those two erased and written), and raw frames that must be refused (out of bounds, wrapping offset, unaligned, unknown type, REBOOT without or with a wrong CRC, ABORT after a change, WRITE over data) or answered from the cache (repeated sequence number); since plan 11 also with slot B running (scenario 8).

## Stage 1 routines used and why they are safe

Reach sets from `analysis/ghidra/export/calls.tsv`, checked for indirect calls in the disassembly. Details in `platform/stage1.h`. None touches 0x401000 except the flash routines (updater only, which save it, write 0 and restore it through `kern_crit_enter` / `kern_crit_exit`); `hw_uart_open` and `hw_clk_module_reset` end in 0x800C58 (CPSR I cleared in SVC mode), so they are only called outside critical sections, before IRQs are enabled.

| Routine | Address | Reaches PROG? |
|---|---|---|
| `boot_print(str, value, newline)` | T 0x80010C | no; only `boot_error_print` 0x802854 calls the log hook 0x803A90, set to `boot_print` |
| `hw_uart_open(n, baud)` | T 0x802240 | yes: 0x23E7D2, 0x23E788 (taken), 0x22E4B8 (error path); all provided |
| `hw_uart_write(n, buf, len)` | T 0x802344 | no |
| `hw_gpio_set_dir(pin, out)` | T 0x801840 | yes: 0x23E6CC, provided |
| `hw_gpio_write`, `hw_gpio_pull`, `hw_gpio_read` | T 0x8017F0, 0x80190C, 0x80180C | no (leaf) |
| `hw_clk_gate(id, on)`, `hw_clk_module_reset(id)` | T 0x802800, 0x8027B0 | no |
| `0x802084` (0x4000D8 \|= 0xA00) | T 0x802084 | no (leaf) |
| `hw_get_chip_id()` | T 0x802868 | no (leaf) |
| `hw_l2_assign(id, slot)` | T 0x801928 | no; used by the L2 free port |
| `hw_l2_buf_addr(id, &addr, &size, &slot)` | T 0x80198C | no (leaf); finds the UART0 RX ring |
| `hw_flash_read_pages` | T 0x800418 | no; updater (from RAM) and `flash.c` (from flash, IRQs off) |
| `hw_flash_write_pages` | T 0x800E58 | no; updater and `flash.c`'s RAM wrapper only, from RAM |
| `hw_flash_erase_4k`, `hw_flash_erase_64k` | T 0x800EEC, 0x800ED0 | **yes**: 0x800FC6 -> 0x802ABC -> thunk 0x8011BC -> PROG 0x209E18, before XIP is paused; redirected to a RAM `return 0` (section "Updater"); updater only (both), and `flash.c`'s RAM wrapper (4 KiB only), from RAM |
| `hw_l2_alloc_buf(id)` | T 0x801C2C | no: 0x801FA0, 0x801928, 0x8019FC (CPSR I set and cleared: main context, never in a critical section), error print 0x802854; audio_hw.c, DMA id 1, when the DAC opens |
| `hw_l2_buf_select(slot, mode)` | T 0x8019FC | no (0x800C40 / 0x800C58 only); audio_hw.c, only if a transmit never ends (the vendor stop 0x22E4FA) |

`hw_delay_us` 0x8021A4 is not called, but `boot_print` reaches it in the 10 us poll steps of its L2 timeout loops (0x801AA0, 0x801FF8). Its seconds word 0x803954 is advanced only by the stage 1 timer A ISR, which no longer runs, so a step that crosses a timer A wrap ends early (exactly as with hello); it never hangs.

## Power related register writes (drivers/power.c)

Unchanged from hello, in vendor order, each from the vendor boot path `app_hw_init` 0x20DED2: 0x4000CC LDO sequence (`hw_pmu_ldo_init` 0x22E654, `hw_pmu_ldo_enable(1)`, `hw_pmu_set_ldo_x(7)`, `hw_pmu_set_ldo33_sel(6)`), byte 0x470001 = 0, 0x4000D8 = 0x1000 then \|= 0xA00, 0x400008 &= ~0x1000, clock gate and reset id 4, `hw_sys_regs_init` 0x22DCC8 (SAR ADC set up), 0x4000CC bit 1 low then high and bit 9 low (`app_power_on_check` 0x20DD02), GPIO14 high. With this the unit stays on after the power key is released (notes 3.6.2). The only difference to hello: the watchdog is started (vendor `app_wdt_start`) instead of written 0.

## Block 4: keys, battery, charger, RTC, power off, clock

Design rule of this block: **observe first.** Every new driver logs what it reads before anything acts on it, and the only new hardware writes are copies of what the stock firmware itself does on every boot or every reading (each with its vendor address below). Writes that change state only happen on a key or a host command: the RTC time only on `@@TBX TIME`, power off only on a long press of the power key. Evidence = disassembly of `analysis/files/04_PROG.bin` (Thumb, `--adjust-vma=0x200000`) and `boot0.bin`, plus the Ghidra export; *(inferred)* marks interpretations.

### Keys (drivers/keys.c, adc.c, hwlogic.c, board.c)

| What | Registers and sequence | Evidence |
|---|---|---|
| BOARD key section | copy of BOARD +0xD0..+0x14B (`board_key`, checked by `check.py`): pin 0x36, 6 ladder keys, valid 0..1090 mV, windows code 0 468..538, 1 205..275, 2 0..70, 3 727..797, 4 1020..1090, 5 135..205 mV; GPIO key pin 0x38, level 1, code 6; event map {code, short, long, double} | `hw_key_init` 0x29B5A4, 03-hwdrv.md 4.6 |
| Ladder reading | `hw_adc_read_ain_mv(0x36)` 0x28A58C: `hw_adc_mux_pre` 0x28A3EC (0x400008 bit 6 low then high, 0x4000C8 bit 25 low then high), `hw_adc_clk_off` 0x28A3B4 (0x400008 \|= 0x20, 0x4000C8 &= ~bit 26), 0x4000C8 \|= 0x200000, 0x401018 \|= 0x20, 0x401014 \|= 0x40000000, wait bit 30 clear (0x10000 polls, 0x28A624), raw = 0x401014 [9:0], both enables off, `hw_adc_clk_on` 0x28A3D0; mV = 0x2BCA70[0x4000CC [8:6]] * raw >> 10 (LDO33 table 2700..3500, `adc_ref_mv`; [8:6] = 6 after power init: 3300 mV) | disassembly 0x28A58C..0x28A616 |
| Filter, class | six readings, sum minus largest and smallest, / 4; first window in table order that holds the value, inside 0..1090 mV (205 mV goes to code 1) | vendor scan 0x23F430 |
| ONOFF | stage 1 `hw_gpio_read(0x38)` = 0x401010 bit 24, 1 = pressed (proven with hello) | 0x80180C..0x80182E |
| Scan and states | 20 ms software timer; a change is taken after 2 equal scans; long press after 2000 ms, then a repeat every 250 ms; a key down when scanning starts is ignored until released (the power key is still held from switching on) | vendor: re-read after 10 ms (0x23F300), long press used by `app_power_key_event` 0x203914 |
| Events | EV_KEY, aux = code \| type << 8 (1 press, 2 long, 3 repeat, 4 release); every event logged with the vendor event code and the ADC reading | |
| Key learning log | first 60 s after boot and for `@@TBX KEYLOG <s>`: every change of the ladder reading (15 mV, at most every 100 ms) or class, and of ONOFF | |

Identifiers are the BOARD key codes. The stock log's `[KEY:%x,%d]` (0x203DBC) prints the **event** code, not the key code: `[KEY:47,n]` is event 0x47 = key code 6 (ONOFF), `[KEY:60,n]` is event 0x60 = the long press of ladder key 3; n is the state (0 press, 1 long, 2 repeat, 3 release). The vendor uses keys 1 and 3 for volume down and up (events 0x5F / 0x60) and key 0 as the alarm key (its boot combo enters mass boot: the "third button"), 07-storage-app.md 9.4. Which physical button has which code is not known beyond that; the key learning log answers it.

### Battery and charger (drivers/battery.c, adc.c)

| What | Registers and sequence | Evidence |
|---|---|---|
| VBAT | `hw_adc_read_vbat_mv(1)` 0x28A414: IRQ lines 19 and 23 masked in 0x401000 (CPSR I around the edit), mux_pre, clk_off, 0x4000C8 \|= 0x480000 and &= ~0x1000000, 0x401018 \|= 0x40, 20 us, start, wait, raw = 0x401014 [19:10], 0x401018 &= ~0x40, 0x4000C8 &= ~0x480000 \|= 0x1000000, clk_on, lines restored; mV = raw * 6000 >> 10 (5200 if 0x4000C0 bit 2) | disassembly 0x28A414..0x28A4CE |
| Average | four readings minus largest and smallest / 2 every 2 s, and the last four of those averaged | 0x204114, 0x204240 (the stock `V:` line every 2 s) |
| Percent | (mV - 3300) * 100 / (4150 - 3300), clamped 0..100; BOARD sys[5] = 3300 mV is the vendor's empty level, 4150 mV its full level (its 4200 mV variant is never selected: `hw_gpio_func_get(1)` returns 0); the vendor 0..9 level is logged too | `app_battery_level` 0x2009D8 |
| Channel 2 ("aux") | `hw_adc_read_aux_mv` 0x28A4E0: same as VBAT with 0x4000C8 bit 20 and 0x401018 bit 4, raw [29:20]; the stock boot prints it as `vol:t` (4.7 to 4.9 V in both stock logs: VBUS inferred) | disassembly 0x28A4E0..0x28A57A, `app_power_on_check` 0x20DD02 |
| Charger plug | GPIO20 (0x14), 1 = plugged; set up as `app_power_on_check` does: `hw_pinmux_release(0x14)` (0x400074 [29:27] = 0, vendor row 55, added to `vendor_pin_rows`), `hw_gpio_set_dir(0x14, 0)` (input), `hw_gpio_pull(0x14, 0)`; logged before and after | `app_power_off` 0x20D99C, `app_offline_charge` 0x20D80A |
| Charge status | 0x401010 bit 28 (`(reg & 0x1FFFFFFF) >> 28`); the vendor turns its charge LEDs off when it is 0 (charging, inferred) | 0x22E7CA, `app_offline_charge` |

Read only: no charger or PMU setting is written. Note: the VBAT reading leaves 0x4000C8 bit 19 cleared, which `hw_sys_regs_init` set; the stock firmware's first reading does the same. A battery below BOARD sys[4] = 3350 mV is marked `LOW` in the heartbeat; the firmware does not power off for it (the vendor refuses to start below it, `app_battery_start_check` 0x20DF58).

### Analog bus and RTC (drivers/anabus.c, rtc.c, hwlogic.c)

| What | Registers and sequence | Evidence |
|---|---|---|
| Bus register 0x400068 | bit 31 reads 1 when idle (the vendor waits while it is 0), bit 25 request, bit 24 bus enable *(inferred)*, [23:22] frame kind (0b11 read, 0b10 write), [21:18] register, [17:4] data, [3:0] CRC4 | 0x28A814, 0x28A830, 0x28A65C, 0x28A688 |
| Read | wait idle, \|= 1 << 25; = (old & 0xFF000000) \| reg << 18 \| 0x2C00000; wait idle, &= ~(1 << 25), 312 us; data = 0x40006C & 0x3FFF | 0x28A65C..0x28A680, 0x28A848 (0xFF + 0x39) |
| Write | CRC4 of (reg << 18 \| data << 4) over 23 bits; wait idle, \|= 1 << 25; = (old & 0xFF000000) \| reg << 18 \| data << 4 \| crc \| 0x2800000; finish; then reg 0xD bit 13 = write error | 0x28A688..0x28A6D8 |
| CRC4 | state c3..c0, per bit from bit 22 down: fb = bit ^ c3; c = {c2, c1 ^ c3, c0, fb}; not a textbook CRC, ported bit for bit and checked against the vendor machine code (`test/check_crc4.py`) | 0x28A7A0..0x28A810 |
| Timeouts | the vendor waits forever; here 10 ms per wait, counted (`ana ... timeouts` in the heartbeat) | |
| RTC init | `hw_rtc_init(0)` (stock boot, twice): 0x400068 \|= 1 << 25, \|= 1 << 24; reg 8 bit 0 cleared; reg 0xF \|= 0x2000, read until bit 13 clears, 0x400068 &= ~(1 << 25) | 0x29B6D0..0x29B71E, 0x29B670 |
| Read time | reg 0xD \|= 0x10 (latch, inferred), then reg 0: sec [5:0], min [11:6]; reg 1: hour [4:0], day [9:5], weekday [12:10]; reg 2: month [3:0], year - 2000 [10:4] | `hw_rtc_get_time` 0x22E93E |
| Set time | regs 0, 1, 2 written in that layout, reg 0xD \|= 8, read reg 0xD until bit 3 clears (bounded here: 100 ms) | 0x22E8CE (called through 0x20E14A by the phone app's set time, "Fwl_RTCSetTime ok") |
| Not used | alarm regs 3..5 (same layout, bit 13 enable; 0x22EA32, 0x22E99E), reg 0xD bits 1 / 5 event flags (IRQ 18 handler 0x28A728), regs 0xE / 0xF counter (0x22EAF0) | |

**Format and epoch.** The RTC holds calendar fields, not a counter: year 2000..2127 (7 bits), weekday 0 = Sunday (the vendor's weekday routine 0x22CD0E gives 2000-01-01 = 6). The firmware's time is **seconds since 2000-01-01 00:00:00 local time** (`platform/caltime.c`, a `uint32_t`, good to 2136; no time zone: the RTC holds what the host sent, `tbx.py time-sync` sends the host's local time). The vendor app itself counts from 1980 in software (0x22CE46) and only stores calendar fields in the RTC.

**At boot** (`rtc_boot`): log 0x400068 / 0x40006C, dump registers 0..15 with reads only, bus enable (bits 25, 24 as `hw_rtc_init`), dump again, the vendor's `hw_rtc_init(0)` writes, dump again, read the time. After the self tests (about 3.5 s later) the time is read again and the difference logged: this shows whether the RTC counts and whether repeated latching works. The clock app then keeps a software clock (RTC time at a sync point plus uptime) and syncs from the RTC every 60 s (a difference of 2 s or more and a stuck RTC are logged). The stock logs show the RTC kept counting through a watchdog reset (`time:1-1:0-8-37` before, `0-8-48` after) and was never set (January 1).

**Timing (measured on unit 1, 2026-11-15).** *Reads block for the half second before each tick*: an RTC read (`rtc_read`, also `@@TBX GETTIME`) started in the half second before the RTC's seconds change does not return until they change (round trips of 370 to 500 ms, all ending at the same point of each second; reads in the half second after a tick take about 2 ms). A blocked read stalls the main loop: the 60 s sync's read lands at a fixed point of the RTC's second (both run off timers that drift slowly apart), so on some boots it stalls the loop up to 0.5 s once a minute (seen as `ana ... wait max 496080 us` in the heartbeat; *inferred*: also the cause of the 321 ms `process max` of Bluetooth). *A write restarts the second*: the first tick comes 1 s after the write (a write at .00 ticked at .00, one at .485 at .49), so the single write of `@@TBX TIME` keeps the RTC in step with the time sent. Host measurements must not take a GETTIME reply as the moment its request was sent (an earlier reading of "the first tick comes 0.5 s after a write" came from exactly that); the software clock is read without the RTC through `@@TBX INFO`. **The sync uses this** (`app/rtcedge.c`, `app/clock.c`, 2026-11-15): the software clock's sync point is the RTC's tick, found by a read started 12 ms before the expected tick (the software clock's next second), which waits for it and ends about 1.5 ms after it; one read a minute, the main loop waits about 12 to 20 ms instead of up to 0.5 s. A read that came too late (it did not wait) is repeated a second later 48 ms early, then the search goes on without a guess: from a read that did not wait, the next read 0.94 s later either waits (at most 60 ms) or moves the window, at most 10 reads, one a second (at boot, after the self tests, and after a stopped RTC). After `@@TBX TIME` or the alarm menu's clock setting the software clock starts its second when the time arrives and the RTC (restarted by the write) ticks about 7 ms later; the next search moves the clock to the RTC's tick and logs `rtc: tick found after N reads (the last waited X us), the clock moved Y ms`, also at boot and whenever a sync moves the clock by more than 20 ms. The display frames (4 Hz) come 3 ms after each quarter of the software clock's second, so a new minute shows when it starts. Measured on unit 1 (`platform-v1-269`): software clock and RTC within the 20 ms of the measurement; after a sync from the app the unit within 5 ms of the phone.

### Power off, offline charge and wake (drivers/power.c, screen.c, app/clock.c)

Long press of the power key (2 s, key code 6) calls `power_off`. Decision copied from `app_power_off` 0x20D998:

* **Charger plugged** (GPIO20 = 1, 0x20D99C): the vendor never powers off; it calls `app_offline_charge` 0x20D80A (0x20D9A8): black frame, 100 ms, GD32 command 5, 50 ms, GPIO13 low, then a loop: power key pressed -> `hw_soft_reset` (boot again), charger unplugged -> back through a reset into `app_power_on_check`, which then powers off. Here: the same display sequence, then page `charge-off`; the main loop keeps running (heartbeat, updater and host commands stay reachable); a power key press logs and resets (`power_soft_reset`), an unplugged charger (seen by the 2 s battery sampling) powers off (`power_off_now`). The vendor loop's RTC alarm check is not copied (no alarms here).
* **No charger:** `screen_power_down(50)` = `disp_screen_clear` 0x229CA6 (a black frame), 50 ms, `disp_screen_cmd5` 0x229A8E (AA 01 00 05 00 BB and zeros, 0x26 bytes, the same bytes `screen.c` sends; the GD32 stops listening until reset, G2-link.md 5.3), 50 ms; then `power_off_now`, the rest of `app_power_off` in order:

| Vendor | Here |
|---|---|
| 0x20D9CC `kern_crit_enter` (0x8011C8 -> 0x8001DA: 0x401000 saved, = 0) | `crit_enter`, 0x401000 = 0 |
| 0x20D9D2 `hw_pmu_set_bit2(1)` 0x29B6AC: analog reg 0xD \|= 4 | `ana_read` / `ana_write` of reg 0xD |
| 0x20D9D8 0x802958(1): 0x4000CC &= ~0x400, \|= 0x800, &= ~0x800 | same writes |
| 0x20D9DE `hw_pa_enable(0)` | amplifier pin low (`audio_power_off`, block 6) |
| 0x20D9E2 `disp_screen_power_off` 0x229E0C: release(13), output, pull(13, 0), GPIO13 low, 100 ms | `screen_supply_off` |
| 0x20D9E8 100 ms | 100 ms, log line |
| 0x20D9EC `hw_pmu_power_down` 0x802938: `hw_wdt_stop`, `hw_wdt_start(1000)` = start(7), 0x4000CC \|= 1, spin | same register writes (the stage 1 routine itself jumps into the vendor PROG through thunks 0x801198 / 0x8011B0, so it is not called) |
| 0x20D9F0 2000 ms, `hw_soft_reset` (dead code after the spin) | 2 s wait, then `power: still running 2 s after ...` and the soft reset |

The only deliberate difference: if power is not cut, the vendor spins until watchdog timeout 7 resets the unit (length unknown); this firmware logs after 2 s and resets at once (vendor `hw_soft_reset` 0x20D7F8: 0x401000 = 0, watchdog stop, start(0)). Command 5 is sent only on these two paths, right before the GD32 loses its supply (GPIO13 low), exactly where the vendor sends it.

**Wake** *(inferred)*: by the power key. ONOFF (pin 0x38) is the PMU's power on key: holding it powers the AK1052, the boot ROM and stage 1 run and boot this firmware, which keeps the supply on with the hello power init (notes 3.6.2). An RTC alarm wake exists in the vendor only as a compare inside the offline charge loop ("This is rtc intterupt!"); this firmware sets no alarm. While the charger is plugged after a power off, the unit is not off (offline charge page).

### Clock app (app/clock.c, clockface.c)

| Page | Picture (16x16, x right, y down; 4 colours, 2 bits per pixel, 83 byte frames) |
|---|---|
| boot (5 s after display on) | the platform demo picture: uptime digits, quarter second bar, self test row green / red |
| clock | hours y 0..6, minutes y 8..14, two 5x7 digits at x 2 and 9; hours in a colour per hour (12 colours, by hour modulo 12), minutes white; seconds bar on y 15, (s + 1) * 16 / 60 pixels, blue. No valid time: `--` `--` in red, bar from uptime. Plan 12: the alarm dot at x 0, y 7 (blue) while an alarm is on, blinking without a valid time |
| status (10 s, then clock) | percent in a 3x5 font with `%` on y 1..5; battery outline x 0..13 y 8..14 with tip x 14..15 y 10..12, filled (pct * 12 + 50) / 100 columns: green, red below 20 %, yellow with the charger plugged; the tip takes the fill colour while bit 28 says charging |
| charge-off | display off (offline charge); an alarm switches it on for each ring (section "Alarms") |

Keys: code 3 press or repeat = brightness up, code 1 = down (the GD32's 15 levels, thresholds 6, 13, 20, 26, 33, 40, 46, 53, 60, 66, 73, 80, 86, 93, 100 %, never 0; start from the settings, default 40 %, G2-link.md 4.4 and 4.5), code 0 press = status page on / off, code 0 held 2 s = the alarm menu and held on to 6 s = Bluetooth pairing mode (plan 12, section "Alarms"), code 6 held 2 s = power off; codes 2, 4, 5: display modes, animations and clock options (block 5, section "Display modes and keys"). Frames are sent when the picture changes and at least every 5 s.

### Host commands (platform/cmdline.c, app/commands.c, tools/tbx.py)

`upd_poll` feeds every UART0 RX byte to the magic line matcher (unchanged) and to the command line collector. A complete line that starts with `@@TBX ` (other than the magic line, which enters update mode on its newline first) goes to `cmd_handle`, in main context. Replies are log lines without a time stamp that start with `@@`:

| Line | Reply |
|---|---|
| `@@TBX UPDATE` | update mode, unchanged (section "Updater") |
| `@@TBX TIME YYYY-MM-DD HH:MM:SS` | RTC written, read back: `@@TIME ok <read back>`; `@@TIME err bus <time>`; `@@TIME err readback <read back> raw=<r0>,<r1>,<r2>` (more than 2 s off) |
| `@@TBX GETTIME` | `@@GETTIME <rtc time> rtc=ok\|invalid\|bus raw=<r0>,<r1>,<r2> clock=<software clock>\|none` |
| `@@TBX KEYLOG <seconds>` | key learning log for that long (0..3600, 0 = off): `@@KEYLOG on <s> s` / `@@KEYLOG off` |
| `@@TBX STATUS` | `@@STATUS up=<s.ms> build=<id> bat=<mV>mV pct=<n> lvl=<0..9> charger=<0\|1> charging=<0\|1> aux=<mV>mV adc=<mV>mV key=<code\|-> onoff=<0\|1> keyev=<n> time=<YYYY-MM-DDTHH:MM:SS\|none> page=<name> bright=<pct>` |
| `@@TBX FILES`, `PLAY`, `MODE`, `SETTINGS [RESET]` | block 5, section "Host commands (block 5)" |
| `@@TBX INFO` | plan 13, one line for the app: `@@INFO build=<id> slot=<A\|B\|?> trial=<none\|n/3\|confirmed\|closed\|damaged> bat=<mV> pct=<0..100> chg=<charger 0\|1> charging=<0\|1> vol=<0..100> bright=<1..15> hour12=<0\|1> colour=<0..6> mode=<clock\|anim\|text> time=<yyyy-mm-ddThh:mm:ss\|none> alarms=<alarm 1 on><alarm 2 on>` (`tbx.py info`); plan 23 adds `autoconn=<0\|1>` before `name=`; plan 24: `alarms=` has one digit per alarm, 10 (its length is the count); plan 25: `bd=<XX:XX:XX:XX:XX:XX>` between `autoconn=` and `name=` (the classic address, upper case, most significant byte first, as Android prints it; BT=1 builds once the radio ran, absent otherwise; `tbx.py info` prints `info: Bluetooth address ...`). At its longest (build id of 30 characters) the line is 314 characters, LOG_LINE 320 holds 318 |
| `@@TBX BRIGHT <1..15>` | plan 13, as the brightness keys, saved in the settings: `@@BRIGHT ok <n>` (`tbx.py bright N`); with the automatic brightness on, the level of the current period |
| `@@TBX BRIGHT AUTO [ON\|OFF]`, `BRIGHT NIGHT <1..15>`, `BRIGHT TIMES <HHMM> <HHMM>` | plan 16 D9, automatic brightness by the time of day (also over the app link), each answering `@@BRIGHT auto=<0\|1> day=<n> night=<n> from=<HHMM> to=<HHMM> now=<n>` (`tbx.py bright auto\|night\|times`) |
| `@@TBX HOUR12 <0\|1>` | plan 13, 24 h or 12 h clock, saved: `@@HOUR12 ok <n>` (`tbx.py hour12 0\|1`) |
| `@@TBX COLOUR <0..6>` | plan 13, clock colour (0 by the hour), saved: `@@COLOUR ok <n>` (`tbx.py colour N`) |
| `@@TBX ANIM NEXT\|PREV` | plan 13, the next or previous animation as the sun key (display mode anim, the choice saved): `@@ANIM ok <file>:<n>`, `@@ANIM err noanim` without animations (`tbx.py anim next\|prev`) |
| `@@TBX AUTOCONN [ON\|OFF]` | plan 23, auto connect (section "Auto connect (plan 23)"), saved; alone: no change; every form answers `@@AUTOCONN on\|off` (also over the app link; `tbx.py autoconn [on\|off]`) |
| `@@TBX POWER RESTART\|OFF` | restart or power off from the app (also over the app link, `POWER RESTART` / `POWER OFF`; `tbx.py power restart\|off`). The reply comes at once, `@@POWER restart` or `@@POWER off`, and the action runs 500 ms later (`POWER_CMD_DELAY_MS`), so the reply reaches the app over LE before the link goes. A second `POWER` while one is waiting: `@@ERR busy POWER`. Bad form: `@@ERR args POWER`. The maintenance helper build answers `@@ERR maint POWER` |
| other | `@@ERR unknown <word>`, bad arguments `@@ERR args <word>` |

The app link over LE (plan 13) runs the same lines without `@@TBX `, from an allow list (section "Bluetooth stage 6").

Lines end with LF (CR ignored), at most 79 bytes; anything else is dropped and counted. The handler is registered after the self tests (lines before that are only counted).

`tools/tbx.py` (stdlib only, Linux termios; `python3 tbx.py ...` on the PC, default port `...-if02`): `time-sync` (waits for the next whole second and sends it so that the newline arrives at that second; prints the read back time against the host clock), `gettime`, `status`, `keylog [s]` (then prints the log for that long), `log [--seconds N]`. `-v` shows the other log lines. Each command is sent up to 3 times if no reply comes within `--timeout` (1.5 s): the RX ring holds 11 ms of data and the main loop does not poll while it writes a log line.

### Block 4 expected log

Between `irq: lines 19, 20 enabled` and `selftest: start` (`x` = not known; first readings of these registers on this unit):

```
[    0.1xx] keys: BOARD ladder pin 0x36, 6 keys, valid 0..1090 mV; gpio key pin 0x38 level 1 code 6
[    0.1xx] keys: code 0 468..538 mV, vendor events short 69 long 69 double ff
[    0.1xx] keys: code 1 205..275 mV, vendor events short 0c long 5f double ff
[    0.1xx] keys: code 2 0..70 mV, vendor events short 15 long 15 double 15
[    0.1xx] keys: code 3 727..797 mV, vendor events short 16 long 60 double ff
[    0.1xx] keys: code 4 1020..1090 mV, vendor events short 67 long ff double ff
[    0.1xx] keys: code 5 135..205 mV, vendor events short 66 long 66 double ff
[    0.1xx] keys: code 6 ONOFF, vendor events short 47 long 47 double 47
[    0.1xx] keys: first reading adc x mV raw x (reference 3300 mV, 0x4000cc [8:6] = 6) class -1, ONOFF 1 (0x401010=0xxxxxxx), adc timeouts 0
                                    (idle ladder: above 1090 mV, class -1; ONOFF 1 while still held from switching on)
[    0.1xx] battery: GPIO20 as found: mux 0x400074 [29:27] = 0, dir x, pull bit x, level x
[    0.1xx] battery: GPIO20 after the vendor input set up: mux 0x400074 [29:27] = 0, dir in, pull bit 1, level x   (1 with USB plugged)
[    0.1xx] battery: charge status 0x401010=xxxxxxxx bit 28 = x
[    0.2xx] battery: aux (vendor vol:t) mV x x x x x x x x x x     (about 4700..4950 with USB as in the stock logs; without USB not known)
[    0.2xx] battery: aux raw x x x x x x x x x x
[    0.2xx] battery: VBAT mV x x x x x x, raw x x x x x x (0x4000c0 bit 2 = x: scale 6000), adc timeouts 0   (about 3600..4200 mV)
[    0.2xx] rtc: analog bus at entry 0x400068=xxxxxxxx 0x40006c=xxxxxxxx
[    0.2xx] rtc: regs as found (reads only): 0-7 xxxx xxxx xxxx xxxx xxxx xxxx xxxx xxxx
[    0.2xx] rtc: regs as found (reads only): 8-f xxxx xxxx xxxx xxxx xxxx xxxx xxxx xxxx
                                    (or "bus timeout at reg 0": the bus needs the enable first)
[    0.2xx] rtc: bus enable as hw_rtc_init 0x29b6de: 0x400068=8xxxxxxx           (bit 24 set, bit 31 idle)
[    0.2xx] rtc: regs after bus enable: 0-7 ...
[    0.2xx] rtc: regs after bus enable: 8-f ...
[    0.2xx] rtc: hw_rtc_init(0): reg 8 xxxx -> bit 0 cleared, reg f sync bit cleared after x us (reg f xxxx), bus timeouts 0 write errors 0
[    0.2xx] rtc: regs after hw_rtc_init(0): 0-7 ...
[    0.2xx] rtc: regs after hw_rtc_init(0): 8-f ...
[    0.2xx] rtc: time 20xx-xx-xx xx:xx:xx weekday x (regs 0-2 xxxx xxxx xxxx)[, not a valid time (never set?)]
```

After the display commands (`screen: cmd type 2 value 1`):

```
[    3.8xx] rtc: 35xx ms after the boot reading: <time>, advanced 3 s     (3 or 4; or "no valid time ... until "@@TBX TIME"")
[    3.8xx] keys: scanning every 20 ms; learning log until 60 s of uptime; a key held now is ignored until released
[    3.8xx] clock: page boot
[    3.8xx] clock: keys: code 0 status page, 3 brightness up, 1 down, 6 held 2 s power off; 5 next / long previous mode, 4 next / long previous animation, 2 12/24 h / long clock colour; host commands on (@@TBX TIME/GETTIME/KEYLOG/STATUS/FILES/PLAY/MODE/SETTINGS)
[    3.8xx] main: display at 4 Hz, keys every 20 ms, battery every 2 s, RTC sync every 60 s, settings check every 1 s, heartbeat every 5 s, main loop
[    3.8xx] keys: learn adc x mV raw x class -, onoff x                       (on every change until 60 s)
[    8.8xx] clock: page clock
```

A key: `key: code 3 press (vendor event 16), held 0 ms; adc 7xx mV raw 2xx, onoff 0`, then `clock: brightness level 7 = 46 %` and `screen: cmd type 1 value 46`. Power off: `key: code 6 long (vendor event 47), held 2000 ms; ...`, `power: off (power key held 2 s): battery x mV x %, charger x, charging x`, then either the offline charge lines or `screen: black frame, GD32 command 5 (the GD32 stops listening)`, `power: no charger: power off as app_power_off 0x20d998`, `power: analog reg 0xd xxxx |= 4 ok, 0x4000cc=xxxxxxxx, GPIO13 low; watchdog start(7), 0x4000cc |= 1 now` and silence (or `power: still running 2 s after ...` and a new boot).

Failure signs: `adc timeouts` above 0, `bus timeout`, `STUCK`, `write errors` above 0, `RTC NOT advancing`, `pinmux:` lines (GPIO20 release not supported would show here), any `@@ERR`.

### Tests without hardware (block 4)

* `test/host_drv.c`: CRC4 for every register and data value (2^18 frames) against a model of the vendor routine written instruction by instruction; write frame layout; RTC fields both ways (fixed values worked out by hand from 0x22E8CE, 20,000 round trips); the BOARD key section against `05_BOARD.bin`; classification of every value 0..3500 mV against the windows; key states (a key held at the start, short press, long press at 2000 ms, repeats without drift, bounce, a one scan glitch, one key to another); filters; percent and the vendor level 0..9 at every mV.
* `test/check_crc4.py`: runs the vendor's own machine code at 0x28A7A0 in a small Thumb interpreter (fails on any instruction it does not know) on 672 vectors from `host_drv` and compares.
* `test/host_clock.c`: calendar against the C library for every day 2000..2127 and 100,000 random times (leap years 2000 yes, 2100 no; weekdays; validity; text form), command line collection and parsing (all commands, bad arguments, long lines, junk), clock face and status pictures against pixel maps drawn by hand in the test, and their palettes.
* `test/host_screen.c`: also checks that `screen_cmd(5, ..)` is refused and that `screen_power_down` sends a black frame and then exactly the vendor's command 5 bytes, and that `screen_supply_off` drives GPIO13 low.
* `test/check_tbx.py`: `tools/tbx.py` against `test/host_cmd.c`, which runs the firmware's command, RTC and analog bus code (with the CRC4 of `hwlogic.c`) against an emulated analog die (frames checked with an independent CRC4, a calendar from the C library): GETTIME and STATUS before the RTC was set, time-sync (the emulated RTC must hold the host's local time within 2 s; every frame with a good CRC4 and the bus enable bit; regs 0..2 written once per TIME), KEYLOG on and off, log, error replies, and a port that never answers (3 attempts, exit code 1).

### Hardware test plan, block 4 (observe first)

Install this build with `tools/update.py` (or the battery off path), then keep `python3 ~/divoom/tools/tbx.py log` running in one terminal (or capture the log as before) and use `tbx.py` commands in another. Copy `tools/tbx.py` to `~/divoom/tools/` with `update.py`. Step 1 to 6 write nothing that the stock firmware does not write at every boot; step 7 writes the RTC; step 8 to 10 power off.

1. **Boot readings, battery only (USB unplugged).** Record the block 4 boot lines. Expected: `keys: first reading ... class -1`, ONOFF 1 if still held; `GPIO20 ... level 0`; VBAT 6 values within about 20 mV of each other, 3600..4200 mV; aux (any value; note it); `rtc: regs as found` (two lines or a bus timeout), `bus enable ... 0x400068=8xxxxxxx` with bit 24 set, `hw_rtc_init(0): ... sync bit cleared`, `write errors 0`; `rtc: time ...` (probably not valid, never set). Compare VBAT with a multimeter on the battery (expect within about 50 mV).
2. **RTC counting.** The `rtc: 35xx ms after the boot reading` line: `advanced 3 s` or `4 s` means the RTC counts and repeated latching works; `NOT advancing` means it does not (then note the regs). Then `tbx.py gettime` twice 10 s apart: `raw=` regs 0..2 must change by 10 s (reg 0 [5:0] seconds). If the time never changes, the latch bit (reg 0xD bit 4) may need clearing between reads: report the regs.
3. **Key learning (60 s window after boot, or `tbx.py keylog 60`).** Press each button once briefly and once for 3 s, one after the other, and say which physical button it was. Expected per button: `keys: learn adc <mV> raw <raw> class <code>` while pressed and the idle reading after; `key: code N press`, `key: code N release` (short) or `press`, `long`, `repeat`... `release` (3 s). Note mV and code for each button. ONOFF: `onoff 1` / `key: code 6 ...` (a long press of ONOFF powers off, so press it only briefly here).
4. **Status.** `tbx.py status`: `bat=` near the VBAT reading, `pct=` as (mV - 3300) / 8.5, `charger=0`. Press the status button (code 0 if the mapping is as expected): the status page for 10 s.
5. **Charger.** Plug USB (powered hub or PC port, never a Raspberry Pi bench host): within 2 s `tbx.py status` shows `charger=1` and `charging=1` (bit 28; record its value, its meaning is inferred), the heartbeat `aux` value changes (record it: is aux VBUS?). Unplug: back to 0. The status page shows yellow while plugged.
6. **Brightness.** The up / down buttons step through the levels (`clock: brightness level N = P %`); the matrix gets brighter / dimmer; level 1 (6 %) still lit.
7. **Set the time (first RTC write).** `tbx.py time-sync`: `@@TIME ok <host local time>`, `device - host` within about 1 s; the matrix shows the time within 1 s. `tbx.py gettime` after 60 s: `rtc=ok`, RTC and `clock=` equal within 1 s, no `rtc: sync: ... off by` lines. Power cycle is not needed for this step.
8. **Power off without charger.** USB unplugged; hold ONOFF 2 s: the log shows `key: code 6 long`, `power: off ...`, `screen: black frame, GD32 command 5`, `power: ... 0x4000cc |= 1 now`, then silence; the matrix goes dark; the supply current drops to the off level (measure if possible). If instead `power: still running 2 s after` appears and a new boot follows, power was not cut: record the 0x4000CC and 0x400048 values in that line.
9. **Wake.** Press ONOFF: the unit boots (stage 1 `INIT`, banner); `rtc: time` still holds the time set in step 7 (it kept counting while off).
10. **Power off with charger (offline charge).** USB plugged; hold ONOFF 2 s: `power: charger plugged: offline charge ...`, `screen: black frame, GD32 command 5`, `clock: page charge-off`; heartbeats continue, `tbx.py status` answers (`page=charge-off`). Press ONOFF briefly: `power: power key in offline charge: reset` and a new boot. Repeat the power off, then unplug USB: within 2 s `power: charger unplugged in offline charge: power off`, then as step 8.
11. **Updater still reachable:** after step 10's charge-off page, `update.py --dry-run` must still work (READY, ABORT, boot).

## Block 5: storage and assets

Design rule of this block, as block 4: **observe first.** Everything new reads first (the file table, the animations, the font, the settings store); the only new flash writes are the settings records, only after a change, rate limited, and only in a region that nothing else uses. Evidence = disassembly of `analysis/files/04_PROG.bin` and `boot0.bin`, the Ghidra export, and the golden dump; *(inferred)* marks interpretations.

### Flash map as used by this firmware

All flash access outside the running slot goes through the stage 1 page API (the flash window at 0x200000 shows only the PROG slot, XIP window register 0x440008).

| Flash range | What (file table names after the swap) | This firmware |
|---|---|---|
| 0x000000..0x005FFF | stage 1 | never touched (runs from RAM) |
| 0x006000..0x006FFF | file table (PROG <-> PROG1 swapped) | read at boot: 512 bytes parsed, CRC32 of the 4 KiB sector logged; plan 11: rewritten only by `flash_table_rewrite` (SETUP adds PROGB, SWAP exchanges PROG and PROGB; section "Bluetooth update (plan 11)") |
| 0x007000..0x007FFF | stale copy of the table | never |
| 0x008000..0x00DFFF | BIOS1 | never |
| 0x00E000..0x015FFF | GIF | read: 1 animation |
| 0x016000..0x129FFF | FONT | read: glyphs of the text mode |
| 0x12A000..0x6BFFFF | VOICE | never |
| 0x6C0000..0x79FFFF | stock PROG and BOARD (now named PROG1, BOAR1) | never: the stock firmware stays as the recovery copy |
| 0x7A0000..0x87EFFF | **slot A** (PROG1 in the golden table): this firmware (named PROG, or PROGB while slot B runs) | the running slot: written only by the updater (RAM code, update mode, section "Updater"); the inactive slot: by the Bluetooth update (section "Bluetooth update (plan 11)") |
| 0x87F000..0x87FFFF | BOAR1 (named BOARD) | never written |
| 0x880000..0x9DFFFF | PFILE, LEAVE (LEAVE ends at 0x9DFFFF after the plan 11 SETUP) | never |
| 0x9E0000..0xABEFFF | **slot B** (plan 11 D1: the end of LEAVE, erased in the golden dump; PROGB, or PROG while it runs) | as slot A |
| 0xABF000..0xABFFFF | the last 4 KiB of LEAVE | never |
| 0xAC0000..0xC16FFF | MOVIE: frames 0xAC0100..0xB3DB5F, MP3 0xB60000..0xC11BFF, the rest erased | read: 162 animations; probed every 64 KiB |
| **0xC17000..0xC17FFF** | **trial record** (plan 11): one more sector of MOVIE's erased tail, below the key region | read at boot; erase (one 4 KiB sector when a trial starts or the change notes are full), write (bytes, page programs): `flash.c` only (`flash_trial_erase`, `flash_trial_program`) |
| **0xC18000..0xC1BFFF** | **key region** (BT=1, Bluetooth stage 2): 4 more sectors of MOVIE's erased tail, two TLV banks of 8 KiB (link keys, LE bonds, our addresses) | read, erase (4 KiB sectors), write (any bytes, page programs): `flash.c` only (`flash_keys_erase`, `flash_program_bytes`) |
| **0xC1C000..0xC1FFFF** | **settings store**: the last 16 KiB of MOVIE, erased (0xFF) in the golden dump | read, erase (4 KiB sectors), write (256 byte pages): `flash.c` only |
| 0xC20000..0xC5FFFF | PIC | probed (empty) |
| 0xC60000..0xF5FFFF | ALARM | read: the gif pass animation at +0x2B0000 (59 frames); probed every 64 KiB |
| 0xF60000..0xFFFFFF | DIVM | probed (empty) |

### Why the settings region is safe

**The candidate 0xFF0000..0xFFFFFF (the chip's last 64 KiB) is not provably unused**, although it is erased in the golden dump and lies beyond DIVM's used length: the vendor reaches it. (1) `divoom_screen_save_format_hot_version` 0x22BC8A erases DIVM in 64 KiB blocks for its whole reserved size (`fs_file_info("DIVM")` returns the reserved 0xA0000 bytes, so blocks 0xF6..0xFF) whenever DIVM page 0 holds 0xFE0B and page 0x100 holds 0xFE6F; (2) `res_pic_divm_region_info` 0x225D54 splits DIVM into two halves of 0x50000, the second 0xFB0000..0xFFFFFF, for the user defined gallery (mode 5); (3) the vendor write guard region 8 (`divoom_config_lock_init` 0x20AD26) is DIVM's whole reservation. So the stock firmware may write, erase and read it after an app upload.

**Chosen: 0xC1C000..0xC1FFFF**, the last 4 sectors of MOVIE:

1. Erased in the golden dump: MOVIE's data ends at 0xC11BFF (last non 0xFF byte); 0xC12000..0xC1FFFF is all 0xFF (checked by `test/check_store.py` through the image, and when making this choice).
2. No vendor code derives an address in it. The only references to the name "MOVIE" are the strings at PROG 0x20B058 (used by `divoom_config_lock_init`, which only builds the write guard table) and 0x2C4494 (literal 0x8016C4 of the stage 1 helper 0x801690, reached through thunk 0x26F1F4), which returns MOVIE + 0xA00 pages with the length 0xB1C00: exactly the MP3 data 0xB60000..0xC11BFF. No `fs_file_start_page` / `fs_file_info("MOVIE")` call exists elsewhere (Ghidra export, strings of every function). The MOVIE frame stream itself has no vendor reader found (07-storage-app.md open question 7).
3. A scan of every word of PROG and boot0 finds no page number (0xC120..0xC1FF) and no 64 KiB block number (0xC1) of the range. The three byte address like words (0xC1680A, 0xC18980, 0xC183D1) are Thumb instruction pairs; the seven sector number like words are other constants: 3100 mV in the LDO33 table at 0x2BCA70, the MMU page attribute 0xC1A in boot0 (0x804254, next to 0xFF2), and 0xC13 / 0xC1A / 0xC1C in literal pools next to values like 0x80F, 0x80D, 0x803, 0x41D (table constants, *(inferred)*).
4. Every vendor flash write and erase goes through `fs_flash_*` wrappers that halt unless the address is inside the region selected with `cfg_set_write_region`; region 5 (MOVIE) can only cover addresses the code has derived, and none derives this range. So neither the stock firmware (if the table is ever reverted) nor this firmware's updater (0x7A0000..0x87EFFF only) writes it; this firmware's asset reader reads MOVIE frames up to 0xB3DB60 and probes 64 KiB boundaries (the last at 0xC10000), never inside the store.
5. Outside both regions `make-flash-patch.py` writes, so the patch image keeps it golden (erased).

Consequence: once the firmware has written a record, the chip differs from the golden dump in 0xC1C000..0xC1FFFF. A **whole chip** flashrom verify (`flash-prog1.sh`, the battery off path) then reports a difference there. Before such a write, either accept that (the region holds only settings) or erase the region back to 0xFF with the layout region `settings` (not yet in `flash-layout.txt`; see the open issues of this block).

### Flash access rules (platform/flash.c)

* **Reads** anywhere in the chip: `flash_read(addr, dst, len)`, any alignment and length, through a 4 byte aligned bounce buffer, at most 1 KiB (4 pages) per stage 1 call, watchdog fed between calls.
* **Plan 11** adds three regions, each with its own functions (section "Bluetooth update (plan 11)"): the trial record sector 0xC17000 (`flash_trial_erase`, `flash_trial_program`); the inactive slot of ours (`flash_slot_erase`, `flash_slot_write`: 4 KiB sectors and pages only in the other of 0x7A0000 and 0x9E0000, set once at boot by `flash_slots_set`, never the running slot, the stock program, a BOARD copy; `check.py` allows only the Bluetooth update's hardware functions to call them); and the file table sector 0x6000 (`flash_table_rewrite`: only a table it built itself from the one it just read; only `slot.c`'s `table_op` calls it). In BT=1 builds `flash.c` is linked into `.bt_host` (its RAM wrappers stay in `.flashram`).
* **Erase and write** only inside 0xC1C000..0xC1FFFF, checked before every stage 1 call (`flash_store_range_ok`, no overflow): `flash_store_erase(addr)` one 4 KiB sector, read back blank; `flash_store_write(addr, page)` one 256 byte page, read back and compared. Refused before any stage 1 call: outside the region, unaligned, or the erase path thunk literal 0x8011C4 not pointing at `upd_s1_no_audio` (checked before every erase, as the updater does). Every refusal and failure is counted and posted as `EV_FLASH`; its handler logs `flash: <op> at <addr> failed: <reason>` afterwards in main context.
* **Interrupts**: around every stage 1 call CPSR I is set and 0x401000 = 0 (XIP is paused while the stage 1 routine runs, and the IRQ entry, every ISR and the log live in the flash window). The stage 1 routines save and restore 0x401000 themselves (`hw_spi_enter_cmd_mode` 0x802AEC); their error path prints through `boot_print`, which clears CPSR I (0x800C58), so the controller mask is what keeps every line out. After the call I is set again, then 0x401000 restored, then I restored. No logging inside.
* **RAM wrappers**: the stage 1 erase and program routines stop waiting after 100,000 status reads (`hw_flash_wait_ready` 0x80057A) and can return while the chip is still busy; returning to the flash window then would fetch garbage. So `flash_ram_erase` (up to 8 tries) and `flash_ram_program` (up to 3 tries) run from RAM (`.flashram`, after .bss, copied at boot; `check.py` checks them like `.ramcode`) and retry as the updater does: the chip ignores commands while busy and the retry's own wait covers the rest. The updater's `.ramcode`, `.ramdata` and .bss addresses are unchanged by this block: built with the same `BUILD_ID` (`cmp`), `.ramcode` and `.ramdata` are byte identical to the block 4 build (commit 8175ad0; SHA-256 916f1058… and 329084aa…, same run and load addresses), and every updater .bss variable keeps its address (new .bss comes after it, the new RAM code after .bss).
* **Who may erase or write**: `check.py` fails if any literal pool other than those of the updater's `upd_hal_flash_write` / `upd_hal_flash_erase` and `flash_ram_erase` / `flash_ram_program` holds the address of a stage 1 write or erase routine, or any immediate branch targets one.

Worst case interrupt off times (per stage 1 call; *(inferred)* from typical SPI NOR timings, the FM25Q128A datasheet values are not at hand; the heartbeat line `hb: flash ... IRQs off max read / erase / write us` measures them on the unit):

| Call | When | IRQs off |
|---|---|---|
| read, 1 KiB | boot (about 600 calls for the index), 2 to 3 per animation frame, 1 per glyph per text pass | well under 1 ms (quad read 0x6B plus DMA and copy) |
| page write | one settings save (at most every 30 s) plus its 256 byte read back | about 1 ms (typical program 0.7 ms, worst about 3 ms; up to 3 tries) |
| 4 KiB erase | once every 16 saves (at most every 8 minutes) | typically about 50 ms, worst about 0.4 s (chip); bounded by 8 waits of 100,000 status reads (0.1 to 0.5 s each, not measured) |

What it does to the platform: the 1 kHz tick has one pending flag, so a section longer than 1 ms loses ticks (the heartbeat's `ticks` lags by the erase time; `tick-rate` is measured before any write). Software timers are due in microseconds of uptime, so they fire late, and periodic ones resync without a burst (swtimer.c). The uptime stays exact as long as a section is shorter than one timer A period (2 s); only an erase that needs more than about 4 retries could exceed it, and then the uptime loses 2 s. The UART0 RX ring (128 bytes, 11 ms) can overflow during an erase: `tbx.py` retries. The watchdog (12.7 s) is fed between calls.

### Formats (what is read)

* **File table** (stage 1 `boot_find_file` 0x8005F4): count in byte 0, entries at +4 + 32 i: +2 name (6 chars), +8 reserved KiB, +12 flash offset, +16 used bytes; the flag byte at +32 i. Checks: count 1..15, printable non empty names, offset + reserved inside the chip, used <= reserved.
* **Frame streams** (`movie_open_from_page` 0x23D084): a header page at a page boundary of GIF, MOVIE, ALARM, PIC or DIVM; byte 2 == 0xAA: u16 length, frames from +2; byte 4 == 0xAA: u32 length, frames from +4; otherwise u32 end offset, frames from +0x100; 0xFF 0xFF: empty. Every 64 KiB of these files is probed (all vendor stream positions are 64 KiB aligned: ALARM +0, +0x60000, +0xC0000, +0x120000, +0x2A0000, +0x2B0000; DIVM n x 0x10000; GIF, MOVIE, PIC +0); a probe needs a plausible length and a flag 0 first frame.
* **Divoom frame** (04-display.md 4.3, G2-link.md 4.3): AA, u16 length, u16 time ms (0 = 500), flag (0 new palette, else append), count (flag 0: 0 = 256), RGB palette, 256 indices of bpp bits LSB first. A frame is sent only if: length 7..1100 (GD32 type 0 limit) and equal to 7 + 3 n + ceil(256 bpp / 8), palette at most 256 colours, an append only after a flag 0 frame, every index below the palette size. Otherwise it is logged (at most 8 per animation start) and skipped, and the palette is not trusted until the next flag 0 frame.
* **GD32 model** (`pix_decode_divoom_frame` 0x08000E10, decompile): after a flag 0 frame of n colours the GD32's palette capacity is 2n (64 if 2n < 32, at most 256); an append beyond it, or before any flag 0 frame, is dropped by the GD32 and would desynchronise later appends. A frame the model says the GD32 would not decode the same way is sent as a flag 0 frame of our whole palette and the indices (at most 1031 bytes). In the golden dump this never happens.
* **Animations** *(inferred)*: MOVIE is one stream of 3778 frames without an index (07-storage-app.md open question 7, the "49 movies" there were an estimate). Every run of equal frame times starts with a flag 0 frame, so an animation starts at the first flag 0 frame of a stream and at every flag 0 frame whose time differs from the previous frame's. Animations that vary their frame time are split into parts by this rule.
* **FONT** (flash 0x16000, `divoom_disp_font_print` 0x23557C, `res_font_index_main` 0x235524): not CJK only: 13 code point ranges (table at PROG 0x2C28E4, copied in `font.c` and checked by `check.py`), 35,203 glyphs of 32 bytes; ASCII 0x21..0x7E are glyphs 0..93, 16 x 16, one u16 per column, bit 0 the top row, digits 6 columns wide on rows 4..12. Space is not in the table (3 blank columns here). The text strip adds one blank column after each glyph, as the vendor scroller.

### Assets in the golden dump

| File | Streams | Animations | Frames | Notes |
|---|---|---|---|---|
| GIF | +0 (end 0x180) | 1 | 2 | 4 and 2 colours, 500 ms |
| MOVIE | +0 (end 0x7DB60) | 162 | 3778 | frame times 50..583 ms; 343 flag 0 frames, the rest appends |
| ALARM | +0x2B0000 (end 0x238F) | 1 | 59 | the gif pass slot 2 (`FUN_0021b0c4(1)`); hot gallery +0x120000 is another format and is not taken |
| PIC, DIVM | none | 0 | 0 | erased |

All 3839 frames parse, the longest is 480 bytes (limit 1100), and the GD32 model accepts every one unchanged (no re-encoding), playing every animation twice in a loop. The index scan reads about 590 KiB (78 probes).

### Display modes and keys (app/media.c, clock.c)

The main page ("clock" page of block 4) shows the display mode from the settings:

| Mode | Shows |
|---|---|
| `clock` | the block 4 clock face, with the clock options: 12 / 24 h, hour colour by hour or fixed (white, red, green, blue, yellow, cyan) |
| `anim` | the selected animation, frame by frame with the stored frame times, looping (one shot timer per frame, due at the previous due time plus the frame time) |
| `text` | weekday, date and time (`Tue 2026-11-10 14:05`, or `2:05pm` in 12 h) scrolling right to left, one column per 100 ms, in FONT glyphs, white |

The boot, status and charge-off pages stop the player or the text; the main page starts it again. Keys (BOARD codes; the physical mapping comes from the key learning log): **5** short = next mode, long = previous mode; **4** short = next animation (switches to `anim`), long = previous; **2** short = 12 / 24 h, long = next clock colour. Short means released before 2 s; the action comes on the release, so a long press never also does the short action. Brightness (codes 3, 1), mode, animation and clock options are saved.

### Settings store (app/store.c, settings.c)

* Ring of 64 pages over the 4 sectors, one record per page: magic `TBS1`, u32 sequence number, u16 length and its complement, payload, CRC32 (zlib) of header and payload, rest 0xFF. Open: the valid record with the highest sequence number wins. Append: the page after it; at a sector start that sector is erased first, but never the sector of the newest record; a page that does not read blank is skipped; a failed write or erase moves to the next page or sector.
* Power cut safe: during an erase the newest record is in another sector; during a write the new page fails its CRC; so a read after any cut gives the old or the new record (tested at every byte of every erase and write).
* Settings record (8 bytes): version 1, brightness level 1..15, mode, 12 h flag, clock colour 0..6, animation file (GIF, MOVIE, ALARM, PIC, DIVM), animation number (u16). A record of another version gives the defaults; an out of range field gets its default. Defaults: level 6 (40 %), clock, 24 h, colour by hour, MOVIE 0. Later versions (2 to 5) add, one byte each at the end: volume and key click (2), bt (3), clock in MHz (4), `music_anim` (5, 13 bytes in all: 0 = the clock face while Bluetooth music streams, the default; 1 = the current mode keeps running; set by `@@TBX BT HOLD ON` (0) and `OFF` (1), saved by the normal rules). Versions 4, 3, 2 and 1 still load, the missing fields at their defaults (version 4 gives `music_anim` 0); an out of range `music_anim` is fixed to 0 and counted. `@@SETTINGS` shows it as `musicdisp=clock|anim` (after `bt=`). Version 6 (plan 12, 29 bytes) adds the two alarms of 8 bytes each from byte 13: on, hour, minute, days (bit 0 Monday .. bit 6 Sunday, 0 once), sound (0..12), volume (0..100), two spare bytes written 0; a version 5 record loads with both alarms at their defaults (off, 07:00 Monday to Friday and 09:00 Saturday and Sunday, sound 8, volume 15); an alarm with any field out of range gets its defaults (off), counted once. `@@TBX ALARM` shows them. Versions 7 to 11 add fields at the end (sections "Clock colours and fonts", "Automatic brightness", "Plan 21 core", "Auto connect"); version 12 (plan 24, 120 bytes) adds alarms 3 to 10 and the snooze per alarm (section "More alarms, snooze per alarm (plan 24)").
* Save rules: a change marks the settings dirty; a 1 s timer writes them once nothing changed for 5 s and the previous write is at least 30 s old (never while a sound plays or an A2DP stream plays; a link without a stream does not hold it back since 2026-11-14, when a radio setting changed with the phone connected was lost at a reboot; a change of the alarms is saved at once, plan 12 3.5). Power off writes pending changes if the 30 s rule allows it, else the last changes are lost (logged). Wear: one erase per 16 writes; at the maximum rate (one write per 30 s around the clock) each sector is erased about 45 times a day, so 100,000 cycles last about 6 years of continuous changes; normal use is far below that.

### Host commands (block 5)

| Line | Reply |
|---|---|
| `@@TBX FILES` | one `@@FILE <i> <name> off=<hex> resv=<hex> used=<hex> flag=<n> anims=<n>` per table entry, then `@@FILES n=<entries> crc=<CRC32 of the table sector> anims=<n> frames=<n> streams=<n> longest=<bytes>` (`n=0 ... err=table` if it did not parse) |
| `@@TBX PLAY <file> <n>` | animation n (from 0) of GIF, MOVIE, ALARM, PIC or DIVM, mode `anim`: `@@PLAY ok <file> <n> index=<i> frames=<n> time=<ms> addr=<hex>`, `@@PLAY err nofile <file>`, `@@PLAY err noanim <file> <n> count=<n>` |
| `@@TBX MODE <clock\|anim\|text>` | `@@MODE ok <name>`, `@@MODE err unknown <name>` |
| `@@TBX SETTINGS` | `@@SETTINGS bright=<1..15> mode=<name> hour12=<0\|1> colour=<0..6> anim=<file>:<n> version=1 seq=<newest record> at=<hex> saved=<yes\|no> writes=<n> erases=<n> failures=<n>` |
| `@@TBX SETTINGS RESET` | defaults now (saved by the normal rules), then `@@SETTINGS reset bright=...` |

Table sector CRC32: **3779be99** for the swapped table (this firmware in PROG1, first 512 bytes 223756eb), c245c0e8 for the golden table (first 512 bytes 046b1186); both computed by `test/host_assets.c` and checked with zlib. `tools/tbx.py`: `files`, `play FILE N`, `mode NAME`, `settings [reset]`.

### Block 5 expected log

After `irq: lines 19, 20 enabled` (store empty on the first boot; `x` = varies):

```
[    0.1xx] settings: store 00c1c000..00c1ffff: 0 valid, 0 invalid, 64 blank pages; newest seq 0 at 00000000, next 00c1c000
[    0.1xx] settings: defaults: bright level 6, mode clock, 24 h, clock colour 0, animation MOVIE 0
           ... block 4 boot lines (keys:, battery:, rtc:)
[    0.2xx] media: file table 0x6000: CRC32 3779be99 (4 KiB sector), 223756eb (first 512 bytes), 14 entries, parse ok (0)
[    0.2xx] media: file  0 BIOS1  flag 0 attr 1,1 offset 00008000 reserved 00006000 used 00005000
           ... 14 lines; PROG1 at 006c0000 flag 0, PROG at 007a0000 flag 1 (the swap renames, the flags stay)
[    0.xxx] media: stream GIF +000000: frames 00e100..00e180, 2 frames, 1 animations, 0 skipped, whole
[    0.xxx] media: stream MOVIE +000000: frames ac0100..b3db60, 3778 frames, 162 animations, 0 skipped, whole
[    0.xxx] media: stream ALARM +2b0000: frames f10100..f1238f, 59 frames, 1 animations, 0 skipped, whole
[    0.xxx] media: 164 animations (GIF 1, MOVIE 162, ALARM 1, PIC 0, DIVM 0), 3839 frames, longest 480 bytes, 78 probes, read errors 0, dropped 0, in xxx ms
```

On a mode change or a save: `media: mode anim (host command)`, `settings: host command: bright level 6, mode anim, ...`, `media: playing MOVIE animation 3 (index 4): 18 frames from 00ac1c72, first frame 135 ms`, 5 s later `settings: saved seq 1 at 00c1c000 (sector erased first)`. Failure signs: `parse FAILED`, `TRUNCATED`, `read errors` above 0, any `flash: ... failed`, `erase path patch MISSING`, `save FAILED`, `frame at ... skipped`, `refused` or `errors` above 0 in the heartbeat.

### Tests without hardware (block 5)

* `test/host_assets.c` (82 checks): the golden and the swapped file table parse to the 14 entries of `analysis/file-table.txt`, broken tables are refused; the index over the whole golden dump (3 streams, 164 animations, 3839 frames, each stream walked to its stored end); every frame of every animation played twice through `as_frame_decode`, the GD32 model and, where needed, the re-encoder, and the picture an independent model of the GD32 decoder shows from the bytes sent compared with ours (all 7678 equal, all sent unchanged); synthetic frames for every refusal and the capacity overflow (re-encoded, same picture); synthetic streams of all three header flavours, a truncated one, one starting with an append; FONT: the range table equals PROG 0x2C28E4 and adds up to the file size, index edges, glyphs '0', 'A', ':', 'g' and the strip of "12:34" against drawn bitmaps.
* `test/host_store_units.c` (74 checks): CRC32 check values; settings records (round trip, out of range fields, other version); the store on a simulated NOR flash (program clears bits, erase sets a sector): 200 appends around the ring, corrupted and non blank pages; **power cuts after every byte of every erase and write of 70 appends** (38,470 cuts, the ring wraps once, every sector erased): always the old or the new record, and the next append works; 20,000 random cuts leaving the interrupted byte half changed; failing writes and erases (the old record survives, the next page or sector is used, the newest record is never erased); 48 simulated hours of key presses checked once a second: no two writes within 30 s, none sooner than 5 s after a change, the last change saved, erases per sector; `flash.c` with stage 1 stubbed: erases and writes outside the region, unaligned or without the patch refused before any stage 1 call, IRQs off at the CPU and in 0x401000 during every call and restored, retries, read back mismatch, reads in 1 KiB chunks.
* `test/check_store.py`: `tools/tbx.py` against `test/host_store.c` (the firmware's flash layer, assets, player, text, settings and commands on the 16 MiB image `make-flash-patch.py` makes, with shortened save rules): FILES, SETTINGS, PLAY of three animations and refusals, MODE text and clock, bad arguments, saves, SETTINGS RESET; afterwards every byte outside 0xC1C000..0xC1FFFF equals the image before, the records parsed independently in Python hold the defaults, the UART2 stream parsed like the GD32 shows the frames of the three animations in order and looping (pictures decoded independently from the dump), every stage 1 call had IRQs off; a second run on the image the first left reads the saved settings back.

### Hardware test plan, block 5 (observe first)

Install with `tools/update.py` as before; keep `python3 ~/divoom/tools/tbx.py log` running and copy the new `tools/tbx.py` to `~/divoom/tools/`. Steps 1 to 4 only read the flash; step 5 is the first flash write of this firmware outside its slot.

1. **Boot readings (reads only).** The `flash:` line says `erase path patch in place`. The `media: file table` line shows **CRC32 3779be99** and `parse ok`; the 14 `media: file` lines match the table above; the three `media: stream` lines are `whole` with 2, 3778 and 59 frames; `164 animations`, `read errors 0`; note the `in xxx ms` (index scan time). The `settings: store` line shows 64 blank pages (first boot) and `defaults`. The self tests still pass 8 of 8.
2. **First heartbeat.** `hb: flash reads ... IRQs off max read <n> us`: record it (expected well under 1000). `refused 0 errors 0`. `ticks` still grows by about 5000 per heartbeat.
3. **FILES.** `tbx.py files`: 14 rows, `crc=3779be99`, `anims=164 frames=3839 streams=3 longest=480`.
4. **Play one animation.** `tbx.py play MOVIE 0`: `@@PLAY ok MOVIE 0 ... frames=17 time=116`; the matrix shows the animation (about 8.6 frames per second); the heartbeat shows `frames raw` growing, `encoded 0 bad 0`, `loops` counting. Then `tbx.py play GIF 0` (two pictures, 500 ms each) and `tbx.py play ALARM 0`. `tbx.py mode text`: the date scrolls; `tbx.py mode clock`: the clock face. Watch for `frame at ... skipped` (must not appear) and for any flicker or garbage on the matrix (would mean the GD32 model is wrong).
5. **First settings write.** About 5 s after step 4's last change: `settings: saved seq 1 at 00c1c000 (sector erased first)`; the next heartbeat shows `erases 1 writes 1`, `IRQs off max erase <n> us write <n> us` (record both: the real erase and program times) and still `refused 0 errors 0`. `tbx.py settings`: `seq=1 saved=yes`, the mode and animation of step 4.
6. **Keys.** With the key mapping from block 4: code 5 short / long cycles the modes, code 4 the animations, code 2 short / long 12 / 24 h and the clock colour; brightness keys still work. Each change logs `settings: key: ...` and is saved 5 s later (at most every 30 s).
7. **Power cycle persistence.** Set a recognisable state (for example `tbx.py play MOVIE 20`, brightness up two steps), wait for `settings: saved`, power off with the power key, power on: the boot log shows `settings: store ... newest seq <n>` and `loaded` with those values, and the matrix comes up in that mode at that brightness.
8. **Cut during a save (optional).** Change a setting and remove power about 5 s later (around the save): after the next boot `settings: ... loaded` shows either the old or the new values, never the defaults (unless no record existed).
9. **SETTINGS RESET.** `tbx.py settings reset`: the clock at 40 %, saved 5 s later; the reset survives a power cycle.
10. **Updater still works** after all this: `update.py --dry-run` (READY, the slot CRC, ABORT, boot); the settings stay (the updater never touches them).

## Block 6: audio output

The speaker path of the stock firmware (05-audio.md): on chip sigma delta DAC and headphone driver, fed by the L2 DMA from a ring of 16 bit stereo blocks, and an external amplifier switched by one GPIO. Design rule as before: **observe first**. At boot the firmware only reads and logs the audio registers (and runs the vendor's ADC based amplifier pin rule, which the stock firmware runs at every boot); the first audio register write happens with the first sound (`@@TBX TONE`, `BEEP`, or a key click once switched on). Every write is a copy of a vendor write in vendor order, with the address of the original instruction in `drivers/audio_hw.c`. The decompile collapses several of them (0x40002C in `hw_dac_init` and in `hw_dac_write_divider`), so the disassembly is the reference; `check.py` checks the key instructions (section 8 of its checks).

### Bring up, rate, close (drivers/audio_hw.c)

| Step | Registers, in order | Vendor |
|---|---|---|
| DAC init | `hw_clk_gate(5, 1)` (clock on), `hw_clk_module_reset(5)`; 0x40002C bit 18 cleared, then set; \|= 0xFF000000; \|= bit 23; 0x4000D4 \|= bit 17; 0x480004 = 0x2F; 0x480000 = 0x13; VCM pulse (0x4000C0 bit 12 for 100 us); `hw_l2_alloc_buf(1)` (stage 1) | `hw_dac_init` 0x22DEE6..0x22DF3A, `hw_dac_vcm_pulse` 0x22DECC |
| path | 0x4000C0 bit 12 for 100 us, then \|= bit 13 | `hw_audio_path_enable(0, 1, 0)` 0x22DBC6, from 0x23F73A |
| "DAC ON in dac_open" | log only (no write for the DAC) | `hw_audio_in_bits` 0x22D9E0 |
| HP ON (first user) | 0x4000C0 &= ~3; \|= 0xC0000 (bits 19:18, output shorted *(inferred)*); 1 ms; &= ~0x300 (byte 0x802CEE = 2: both bits 8 and 9; 0 / 1 would clear only bit 8 / 9); &= ~0xC00; bit 12 set and cleared; &= ~0xC0000 | 0x801750(0), from `hw_audio_adc_hp_power` 0x22DA62 |
| gain | 0x4000C0 [24:20] = 0x10 (index 5 of the codes 0x2BCA5C) | `hw_dac_set_out_gain(5)` 0x22DC4A, from 0x23F74E |
| rate | path off (0x4000C0 &= ~bit 13), 100 us, 0x40002C &= ~bit 18; source divider: wait bit 22, [31:24] = asic / 120 MHz - 1 with bit 22, wait; divider: &= ~bit 16, 0x400028 = den << 16 \| num, [15:0] = (0x10000 - num) >> 1, wait bit 17 clear, \|= bit 17, wait clear, \|= bit 16; 0x4000D4 [20:18] = oversample index; 0x40002C \|= bit 18; bit 12 pulse (100 us each side); path on | `hw_dac_set_samplerate` 0x22E04A, `hw_dac_set_src_clock` 0x22E2EC, `hw_dac_write_divider` 0x22E15E |
| close | path off; HP OFF (0x4000C0 \|= 0xC00, \|= 0x1000, \|= 0x300, \|= 3); "DAC OFF in dac_close"; 0x4000D4 &= ~bit 17; 0x480000 &= ~1; 0x40002C &= ~bit 23; `hw_clk_gate(5, 0)`; L2 buffer of id 1 freed (port of 0x22E4B8) | `aud_pcm_dac_close_hw` 0x23F76A, `hw_dac_deinit` 0x22DF4E |
| amplifier | `hw_gpio_set_dir(pin, 1)` (output; stage 1 calls the pin mux release port: GPIO17 = vendor row 45, 0x400074 [23:21] = 0; GPIO24 = row 24, [11:9] and bit 31), `hw_gpio_write(pin, on)` | `hw_pa_enable` 0x204074 |

The vendor's waits that hang forever on a timeout ("dac error", "high dac error1/2") are bounded here (20 ms) and abort the sound with a log line.

**Sample rate** (`aud_sr_calc`, `drivers/audiologic.c`): asic = (4 x PLL[5:0] + 180) MHz / (PLL[30:27] + 1) (`hw_clk_get_asic_hz` 0x23E3C4); the unit's PLL 0x0802000F (notes 3.6.2) gives **120 MHz**, and so does the 240 MHz point of the clock step (0x0800804F: [30:27] stays 1; section "Clock (BT stage 4a)"). For each oversample ratio of the table 0x2BCABC {256, 272, 264, 248, 240, 136, 128, 120} the fraction asic / (rate x osr) is reduced by the GCD to num / den, doubled if num is odd, and is exact when num < 0xFFFF; the first exact ratio wins. "set sr" = asic / num x den / osr. num and den are x10 if both stay <= 0xFFFF. 22050 Hz: 120e6 / (22050 x 256) = 3125 / 147 -> 6250 / 294 -> 62500 / 2940: **0x400028 = 0x0B7CF424, 0x40002C [15:0] = 0x05EE, [31:24] = 0, 0x4000D4 [20:18] = 0, set sr = 0x5622**, the stock log's `dac sr = 0x00005622, set sr = 0x00005622`. The vendor stores num / den only on the exact path; for a rate without one it would program stale values, so such a rate is refused (`@@TONE err start`). At 120 MHz 10,855 of the rates 4000..48000 are exact, among them 8000, 11025, 12000, 16000, 22050, 24000, 32000, 44100 and 48000 (all with osr 256 and set sr = rate). `test/check_dacsr.py` runs the vendor routine 0x22E1DC itself in a Thumb interpreter on 216 vectors (four PLL values) and compares.

**Volume**: digital, 0..100; until plan 17 linear between the 17 vendor steps (table 0x2A2040, Q10, 0 .. 1024, about 2 dB apart, `aud_player_set_volume`), since then 0.5 dB per step (section "Volume curve (plan 17)"); the analog gain stays at the vendor's fixed index 5. A change is ramped over one block. Saved in the settings (format version 2; version 1 records still load, with the default volume (30 then, 55 since plan 17, the same loudness) and key click off).

### DMA, IRQ and the ring (drivers/audio.c, audio_hw.c)

* **Transmit** (port of `hw_l2dma_start_tx(1, buf, len)` 0x801CB8, DMA id <= 22 branch): 0x410004 = RAM address & 0x3FFFF; 0x410008 = (L2 buffer size / 4) << 20 \| (L2 buffer address - 0x800000) \| 0x80000; 0x41000C = len / 4 \| 0x2000 (bit 13 = busy); 0x410000 \|= bit 16. The vendor cleans and invalidates the whole D cache first (0x800218); RAM from 0x803000 is write through (page flags 0xFFA), so `cpu_drain_wb` (c7, c10, 4) is enough. Block = 0x200 bytes = 128 stereo frames (vendor `aud_pcm_open(0, 0x1000, 0x200)`), 5.8 ms at 22050 Hz, 2.7 ms at 48 kHz.
* **Completion**: IRQ line 0 (stage 1 dispatch 0x800B34 `tst r9, #1` -> thunk 0x800D0C -> `hw_l2_isr` 0x801EA8). The ISR is the vendor test: bit 16 set and 0x41000C bit 13 clear -> clear bit 16 (channel 0, which the vendor callback 0x8025FC sends to the DAC feeder 0x802620); the same for the receive bit 18 (ADC, unused). Then `audio_dma_done`: free the block just sent, start the next one (or the silence block if the ring is empty: an underrun, counted; the DMA never stops while a source plays), post `EV_AUDIO` (3). Nothing else in the ISR: no logging, no source call. While a transmit runs the DAC plays the previous block out of its L2 buffer (double buffering, as the vendor).
* **Fallbacks**: if a finished block gets no IRQ within 30 ms, or 1000 line 0 IRQs in a row bring no completion (a storm: the ISR masks the line), the player polls the engine from a 2 ms software timer and logs `audio: WARNING ... polled`. A transmit that does not finish within 500 ms stops the sound (`DMA stalled`, counted); if the engine stays busy the vendor abort runs (`hw_l2_buf_select(slot, 0)` until bit 13 clears, at most 1 s).
* **Ring**: 16 blocks (8 KiB, heap, only while the DAC is open; 93 ms at 22050 Hz, 43 ms at 48 kHz) filled in main context on `EV_AUDIO` and every 2 ms: the source fills a staging block, `aud_convert` applies the gain, duplicates mono to L and R, replaces every 0 by 1 (vendor feeder 0x802554; silence is 1 too, as the vendor's underrun fill after that pass). The block in flight stays out of the producer's reach until its completion.
* **Order and amplifier** (vendor `aud_pcm_api_start` 0x20E06A / `_stop` 0x20E09E): DAC open and rate before anything; 20 ms of silence first (lead in), then the source; the amplifier goes on after the first block completed (the vendor switches it on just before the first start; here data already flows, the DAC sits at its idle level and the amplifier settles in the silence); at the end of the stream 20 ms of silence (lead out), the ring drains, the DMA stops, **amplifier off first**, line 0 masked; the DAC stays open for 2 s (so close sounds do not cycle HP ON / OFF) and is then closed as the vendor and the ring freed. A stop (`AUDIO STOP`) or a replacement fades the next block to 0 and drops the rest. The amplifier is never on without a running DMA (`test/host_audio.c` counts any violation). Before update mode the updater calls `upd_before_update` (weak in `updater.c`, the player's in `audio.c`): the sound stops and the amplifier goes off. Power off drives the amplifier pin low at the vendor's place (0x20D9DE). A settings save waits while a sound plays (an erase masks every IRQ for tens of ms).

### L2 buffers and channels

| User | DMA id | L2 slot | Engine use |
|---|---|---|---|
| ADC (vendor microphone) | 0 | large | receive channel (0x410038/3C/40, bit 18); not used here |
| DAC (this block) | 1 | large (0x200), or small if none free; from the first sound until the DAC closes | transmit channel (0x410004/08/0C, bit 16): only user |
| SPI0 flash reads | 4 | large, `hw_spi0_init` 0x804634 at boot | none: CPU copies through the buffer (`hw_l2_copy` 0x801AA0) |
| UART0 TX / RX (log, updater, host commands) | 7 / 8 | small (0x80), stage 1 `hw_uart_open(0)` | none: CPU copy and the UART's own start (0x8023B8); RX ring read by `updater.c` |
| UART2 TX / RX (GD32 screen link) | 11 / 12 | small, `hw_uart_open(2)` in `screen.c` | none, as UART0 |

`hw_l2dma_start_by_type` 0x801EFC has no caller but the vendor audio feeders (calls.tsv), so the transmit channel is the DAC's alone. Shared is the register 0x410000: `hw_l2_buf_select` 0x8019FC (every UART write) rewrites its slot and mode fields with CPSR I set and keeps bits 16 and 18; the audio code changes bit 16 only in the ISR or with CPSR I set, so the two never interleave. The boot dump logs the slot table 0x803994 (ids 0..12); the DAC's slot and address are logged when it opens.

### PCM source interface (drivers/audio.h)

```c
#define AUDIO_FILL_END (-1)

struct audio_source {
	const char *name;
	uint32_t rate;			/* Hz */
	uint32_t channels;		/* 1 or 2 */
	int (*open)(struct audio_source *s);
	int32_t (*fill)(struct audio_source *s, int16_t *buf, uint32_t frames);
	void (*close)(struct audio_source *s);
	void *ctx;			/* for the source's own use */
};

int audio_play_source(struct audio_source *src);	/* 0 ok, -1 refused */
void audio_stop(void);
void audio_set_volume(uint32_t vol);			/* 0..100 */
```

`open` (optional) runs once in `audio_play_source` and may set `rate` and `channels` (a decoder reads the first frame header there); `fill` writes up to `frames` frames of interleaved signed 16 bit samples and returns how many: fewer than asked (0 included) means "nothing more right now" (called again on the next block completion; meanwhile the ring plays out and then silence), `AUDIO_FILL_END` ends the stream; `close` (optional) runs once at the end, on stop or on replacement. All calls are in main context. The rate must have an exact DAC divider and stays fixed for the stream (no resampling): an MP3 decoder producing 16 bit frames at the file's rate (the VOICE prompts: 22050 Hz mono) plugs in with no change to the driver. Built in sources: `audio_tone_init` (sine, 5 ms linear fades, first and last sample 0), `audio_notes_init` (the beep set: 0 click, 1 beep, 2 double, 3 alarm, 4 chime, 5 up, 6 down, 7 error), `audio_pcm_init` (raw PCM in memory, mono or stereo).

### Host commands (block 6)

| Line | Reply |
|---|---|
| `@@TBX TONE <hz> <ms> [rate]` | 20..20000 Hz below rate / 2, 1..60000 ms, rate 4000..48000 (default 22050), peak -12 dBFS before the volume: `@@TONE ok hz= ms= rate= setsr= amp= vol=`; `@@TONE err hz <hz> rate <rate>`; `@@TONE err start rate <rate>` (no exact divider, or the DAC failed: the log says why) |
| `@@TBX BEEP <n>` | `@@BEEP ok n= name= ms=`; `@@BEEP err n= count=12` (beeps 8 to 11 are the sound effects, section "Sound effects") |
| `@@TBX VOLUME <0..100>` | `@@VOLUME ok <v> gain=<Q15>` (Q10 before plan 17); saved |
| `@@TBX AUDIO` | `@@AUDIO state=<idle\|play\|drain\|hold> src= rate= setsr= ch= vol= gain= amp= pa= variant= dac= blocks= underruns= queued= irqs= other= polled= starts= stalls= errors= slot= keyclick=` (blocks and underruns of the current or last sound; irqs, other cumulative) |
| `@@TBX AUDIO STOP` / `DUMP` / `PA <17\|24>` | stop (lead out, then amplifier off); register dump on the log (reads only); amplifier pin (only while no sound plays); then the AUDIO line with `stop `, `dump ` or `pa ` in front |
| `@@TBX KEYCLICK <0\|1>` | `@@KEYCLICK ok <0\|1>`; saved; with 1 every key press plays beep 0 (not over another sound) |

`tools/tbx.py tone HZ MS [--rate R]`, `beep N`, `volume V`, `audio [stop|dump|pa 17|24]`, `keyclick 0|1`; `settings` now also shows `volume=` and `keyclick=`.

### Block 6 expected log

At boot, after the settings lines (reads only; `x` = not known, first readings on this unit):

```
[    0.1xx] audio: regs as found (reads only): 0x40000c=xxxxxxxx (DAC clock gated?) 0x400028=x 0x40002c=x 0x4000c0=x 0x4000c4=x 0x4000d4=x
[    0.1xx] audio: 0x480000 / 0x480004 not read: DAC clock gated          (or their values if stage 1 left the clock on)
[    0.1xx] audio: L2 0x410000=x 0x410004=x 0x410008=x 0x41000c=x 0x410030=x 0x410040=x; owner bits 0x803990=x; 0x401000=x 0x401008=x
[    0.1xx] audio: L2 slot by DMA id 0..12 (1 = DAC, 4 = SPI0, 7/8 = UART0, 11/12 = UART2; 31 = none): 31 31 31 31 <s> 31 31 <s> <s> 31 31 <s> <s>
[    0.1xx] audio: 0x400004=0802000f (asic 120000000 Hz), HP mode byte 0x802cee=2; GPIO17 dir x out x in x, GPIO24 ...; 0x400074=x (...) 0x401058=x
[    0.1xx] audio: asic clock 120000000 Hz: 22050 Hz would give dac sr = 0x00005622, set sr = 0x00005622 (osr 256, num 6250 den 294, 0x400028=0b7cf424 0x40002c[15:0]=05ee [31:24]=0)
[    0.1xx] audio: amplifier pin rule (app_power_on_check 0x20dd02): ADC channel 2 x mV, then x .. x mV: normal   (or "low or unstable, second pass")
[    0.1xx] audio: amplifier enable pin GPIO17 (BOARD gpio[3] = 0x11, variant 0x18); not driven until the first sound
[    0.1xx] audio: amplifier off (GPIO17 low) ...
[    0.1xx] audio: [libk: da open] ... HP ON ... DAC open: ...
[    0.1xx] audio: first DAC power up at boot, amplifier off (its click unheard); DAC kept on for 2000 ms
[    2.1xx] audio: HP OFF, 0x4000c0=x / DAC OFF in dac_close / audio: idle 2000 ms: DAC closed, ring memory freed
```

**The first power up at boot** (2026-11-22): the DAC's first power up after a boot clicks in the speaker; the later ones do not. On device 2 only the first sound after a restart clicked, about as loud at any volume (so not in the sound data), with the stock controller build too; the first open after a boot starts with 0x4000C0 bits 19:18 still set from reset, every later one with them clear (device 1's soak log). The stock powers the DAC up within 2 s of every boot for its power on voice (its UART log of 2026-11-12: `Init OK!`, `[libk: da open]`, `HP ON`), so its first power up never came at the start of music; ours came with the first sound, which with the key click off is the music. So `audio_boot` now drives the amplifier pin low (as the vendor's boot, `hw_pa_enable(0)` in `app_entry`) and powers the DAC up once (`first_power_up`), and the hold closes it after `AUDIO_HOLD_MS` as after any sound; a sound before that takes the open DAC and allocates its ring then. The microphone counts the hold as in use, so the generator's first capture on our controller tries again a second later (`rng: microphone busy, again in 1 s`). `test/check_audio.py`: the state at boot (hold, DAC on, amplifier off), idle after the hold, the boot's amplifier off before the DAC open with no amplifier on and no DMA until the close, one more off than ons.

The heartbeat adds `hb: audio idle, source none, 0 Hz, volume 30, amp 0 (GPIO17), blocks 0 underruns 0 queued 0, line 0 IRQs 0 other 0, starts 0 stalls 0 errors 0`. A tone (`tbx.py volume 10`, `tbx.py tone 1000 2000`):

```
[   xx.xxx] cmd: "@@TBX TONE 1000 2000"
[   xx.xxx] audio: [libk: da open] as aud_pcm_dac_open_hw 0x23f718; before: 0x40000c=x 0x40002c=x 0x4000c0=x 0x4000d4=x
[   xx.xxx] audio: L2 buffer of DMA id 1: slot <0..5> at 0081fxxx, 512 bytes; 0x410030=x
[   xx.xxx] audio: DAC ON in dac_open
[   xx.xxx] audio: HP ON (0x801750, mode byte 0x802cee = 2), 0x4000c0=x
[   xx.xxx] audio: DAC open: 0x40000c=x (bit 5 clear) 0x40002c=ff8xxxxx 0x4000c0=x 0x4000d4=x 0x480000=x 0x480004=x
[   xx.xxx] audio: dac sr = 0x00005622, set sr = 0x00005622 (asic 120000000 Hz, osr 256 index 0, num 6250 den 294)
[   xx.xxx] audio: rate 22050 Hz: 0x400028=0b7cf424 0x40002c=xxxx05ee 0x4000d4=x 0x4000c0=x
[   xx.xxx] audio: play tone: 22050 Hz (set sr 22050), 1 channel (duplicated to L and R), volume 10 (gain 184/32768), lead in 4 blocks
@@TONE ok hz=1000 ms=2000 rate=22050 setsr=22050 amp=8192 vol=10
[   xx.xxx] audio: amplifier on (GPIO17 high): first block sent, data flows
[   xx.xxx] audio: source tone closed (end of stream): xxx blocks, 0 underruns
[   xx.xxx] audio: amplifier off (GPIO17 low): ring drained
[   xx.xxx] audio: stopped (ring drained): 353 blocks, 0 underruns, line 0 IRQs 353 (other 0), IRQ driven; DAC kept on for 2000 ms
[   xx.xxx] audio: HP OFF, 0x4000c0=x
[   xx.xxx] audio: DAC OFF in dac_close
[   xx.xxx] audio: idle 2000 ms: DAC closed, ring memory freed
```

Failure signs: `dac alloc buf fail`, `high dac error`, `dac error`, `WARNING ... polled`, `DMA stalled`, `transmit still busy`, `underruns` above 0 at 22050 Hz with an idle main loop, `other` growing in the heartbeat, `pinmux: release not supported`.

### Tests without hardware (block 6)

* `test/host_audio_units.c` (228 checks): asic clock; 22050 Hz against the values worked out by hand above; every common rate exact with set sr = rate; asic x den = num x rate x osr for every exact rate 4000..48000; vectors for the vendor code check; volume steps and interpolation; conversion (mono to stereo, unity stereo, 0 -> 1, gain ramp); the sine table within 3 LSB of the C library; tones at six rates (length, first and last sample 0, peak, frequency by zero crossings, no step above the sine's slope plus the fade's: no click); every beep; raw PCM; the ring (wrap, underrun to silence, drain stop, flush); 2,000,000 random interleavings of a producer writing blocks in two halves and the DMA completion (every block sent once and in order, none written while in flight, underruns = silence blocks); a timed model of the DMA and a main loop with random latency (48 kHz up to 30 ms late and 8 kHz up to 200 ms: no underrun; 48 kHz up to 80 ms: underruns, the DMA keeps running).
* `test/check_dacsr.py`: the vendor's `hw_dac_calc_divider` 0x22E1DC with its three helpers run instruction by instruction (stubs for rt_udiv, memcpy, boot_error_print; the PLL register from the vector) on 216 vectors: same ratio and index everywhere, same num, den and printed values for the 76 exact ones, and for the 140 refused ones the vendor indeed leaves num / den unwritten; 22050 Hz on the unit's PLL prints the stock log's pair.
* `test/check_audio.py`: `tools/tbx.py` against `test/host_audio.c` (the player and the commands with a model of the DAC, the DMA timed in real time, the amplifier pin): status at boot, volume, a 1 kHz tone (lead in and out of value 1, L = R, 1000 Hz, peak = 8192 x gain, no click; DAC open, rate, first block, amplifier on after the first completion and off after the last, DAC closed 2 s later; the 22050 Hz register values), a sweep 8000..48000 (each tone 1000 Hz at its rate), every beep, a main loop blocked for 250 ms at 48 kHz (underruns as silence, the DMA never stops, the tone ends normally), a stop (one faded block, amplifier off within 120 ms), a replacement, bad arguments, a rate without an exact divider, the amplifier pin, key click, a line 0 that never fires (the player switches to polling and finishes). The model counts violations (amplifier on without a running DMA, a rate change while a block is in flight, closing with the amplifier on): none.
* `test/host_clock.c`: the new command lines and their limits; `test/host_store_units.c`: settings version 2 and loading version 1.

### Hardware test plan, block 6 (observe first)

Install with `tools/update.py`; keep `python3 ~/divoom/tools/tbx.py log` running and copy the new `tools/tbx.py` to `~/divoom/tools/`. Step 1 writes nothing; every later step writes audio registers only while a sound plays. Start every sound at low volume: the amplifier gain is not known.

1. **Boot dump (reads only).** Record the eight `audio:` boot lines. Expected: `0x400004=0802000f (asic 120000000 Hz)`; the 22050 Hz line shows `dac sr = 0x00005622, set sr = 0x00005622` (the stock log's values; a different asic clock means the PLL differs from notes 3.6.2); `HP mode byte 0x802cee=2`; the DAC clock probably gated; the L2 slot of id 1 = 31 (none) and ids 4, 7, 8, 11, 12 with slots; the amplifier pin rule `normal` and `GPIO17`. Note the ADC channel 2 readings with and without USB (the rule picks GPIO24 when they are below 1500 mV or spread more than 300 mV: if it says `variant` on battery only, the rule's meaning is in doubt and GPIO17 should be tried first: `tbx.py audio pa 17`). `tbx.py audio` answers `state=idle dac=0 amp=0`; `tbx.py audio dump` repeats the dump.
2. **First tone, 1 kHz, low volume.** `tbx.py volume 10`, then `tbx.py tone 1000 2000`. Expected: the log above; a faint 1 kHz tone for 2 s; no loud click at the start or end; `tbx.py audio` afterwards: `state=hold`, `underruns=0`, `irqs` about equal to `blocks` (353), `other=0`, `polled=0`, `stalls=0`; 2 s later `state=idle` (DAC closed). If it is silent: is there an `amplifier on` line? Try `tbx.py audio pa 24` and the tone again; then a meter or scope on GPIO17 / GPIO24 during the tone (high while it plays). `WARNING ... polled` means line 0 does not fire (the sound still plays); `DMA stalled` means the DAC does not take data: record `tbx.py audio dump` right after it.
3. **Volume.** The same tone at volume 20, 40, 60: louder each time (about 6 dB per step of 20 near the top, see the vendor table); stop at a comfortable level. `tbx.py audio stop` in the middle of a long tone (`tone 1000 10000`): the tone ends within about 40 ms, no click.
4. **Sample rate sweep.** `tbx.py tone 1000 1500 --rate R` for R = 8000, 11025, 16000, 22050, 32000, 44100, 48000: the pitch must be the same each time (a phone tuner app: 1000 Hz within 1 %); record the `dac sr / set sr`, `0x400028` and `0x40002c` lines of each (they confirm the divider formula); `underruns=0` at every rate with an idle main loop. A pitch off by a constant factor would mean the asic clock or the oversample index is read wrongly.
5. **Underruns.** `tbx.py tone 440 15000 --rate 48000`, and while it plays `tbx.py play MOVIE 0` (frame sends block the main loop up to about 45 ms, the ring holds 43 ms at 48 kHz): short gaps may be heard; `tbx.py audio` shows `underruns` above 0 and `stalls=0`, and the tone runs to its end. The same at 22050 Hz (ring 93 ms): no underrun expected. Note how an underrun sounds (silence gap, or repeated L2 buffer content: the DAC's behaviour when its buffer empties is not known).
6. **Amplifier pop check.** `tbx.py volume 0`, then `tbx.py beep 1`: only the amplifier switching remains audible (it goes on after 20 ms of silence and off after 20 ms of silence): note any click, and compare with a beep at volume 10. Then two beeps less than 2 s apart (DAC stays on) and more than 3 s apart (HP OFF / HP ON between them): note whether either is quieter at the edges. If the amplifier switching clicks, the amplifier on point can move (before the first block, as the vendor) in `audio.c`.
7. **Beeps and key click.** `tbx.py beep 0` .. `7`: click, beep, double, alarm, chime, up, down, error. `tbx.py keyclick 1`: every button press clicks (not over a running tone); the setting survives a power cycle (`tbx.py settings`: `keyclick=1`); `tbx.py keyclick 0`.
8. **Power off and update during a sound.** Hold ONOFF 2 s during `tone 440 10000`: the log shows the tone stopped and the power off sequence. `update.py --dry-run` during a long tone: the tone stops before update mode (`audio: amplifier off (GPIO17 low): update mode`), the dry run works as before.

## Block 7: MP3 playback (VOICE prompts)

The 52 voice prompts the stock firmware stores in the VOICE file (all MPEG-2 Layer III, 22,050 Hz mono, almost all 32 kbps; `analysis/audio/decoder-evaluation.md`, `analysis/audio/voice/index.md`) play through the block 6 player, decoded by the **Helix fixed point MP3 decoder** (`third_party/helix-mp3`, RPSL / RCSL). Design rule as before: observe first. At boot the firmware only reads (the VOICE index; the checksum of its data in the background); a prompt plays only on `@@TBX PLAY VOICE <n>`, and `@@TBX MP3BENCH` decodes without any sound.

### Where the code is

* `drivers/mp3src.c` (`mp3src.h`): a PCM source (`struct audio_source`, block 6) that decodes MP3 from any byte range given a read function. It knows nothing about VOICE, the file table or commands, so it sits next to the other sources in `drivers/` (`audio_src.c`) and runs unchanged on the host. Pure apart from the decoder, `mem_alloc` and `uptime_us`.
* `app/voice.c`: the VOICE container (found by name through block 5's file table, `media_table()`), its index and checksum, play and bench of a prompt: application knowledge, as `media.c` is for the animations.
* `app/audiocmd.c`: the commands (PLAY VOICE is routed there from `commands.c`'s PLAY; `PLAY <animation file> <n>` is unchanged).

### Data path

```
VOICE entry in flash (base from the file table + index offset, size)
  -> mp3_in: input buffer of 2048 bytes, topped up when fewer than 1536 bytes are left;
     each read call at most 1024 bytes and inside one aligned 1 KiB window, so it is
     one stage 1 page read of flash.c (IRQs off per call, as block 5)
  -> mp3_sync: MP3FindSyncWord, then the Layer III header must parse and the next
     header (at the frame length) must agree in version, rate and channels (or the
     frame ends the range); bytes before it are dropped: the junk leads of entries
     9, 15, 38, 41, 42, 43, 45, 46 (4..80 bytes) and nothing else
  -> per frame: header checked (rate and channels of the stream, at most 1152
     samples, whole frame buffered), MP3Decode timed with timer A
  -> PCM of one frame (576 samples) -> fill() -> the player's ring (block 6:
     volume, mono duplicated to L and R, 0 -> 1, 16 blocks of 128 stereo frames)
```

* **open** (from `audio_play_source`): allocates the decoder and buffers, reads, finds the first frame, sets the stream's rate and channels from its header (22050 Hz, 1). Fails cleanly (nothing left allocated) if no frame is found or the heap is short.
* **fill** decodes **at most one frame per call** (one MP3Decode, a few ms on the unit), copies its PCM out, and returns fewer frames than asked ("nothing more right now", block 6 interface) when that frame's PCM runs out; the player calls again on the next block completion or its 2 ms timer. So one call of the player's refill decodes about one frame in the steady state (one block of 128 frames is used every 5.8 ms, a frame of 576 lasts 26.1 ms); only at the start, or after an underrun, does one refill decode up to 4 frames to fill the ring.
* **Errors never stall** (each call consumes bytes or ends the stream): a frame whose header or side info does not parse is skipped through a resync (counted); a frame that parsed but whose data is bad (bit reservoir not filled, scale factors, Huffman codes, ...) was consumed by Helix, which zeroes its output: it plays as one frame of silence (counted). A read error, a change of rate or channels, or a frame cut short by the end of the range ends the stream. The LAME "Info" frame at the start of 44 prompts is a valid frame without audio: one frame (26 ms) of silence, as any decoder that does not parse the tag.
* **close** frees everything; the figures of the last prompt stay for `@@TBX AUDIO` and the heartbeat.

### Helix build (build.sh)

ARM state (`-marm`; Thumb-1 on ARMv5TE has no `SMULL` / `SMLAL`, which `MULSHIFT32` and `MADD64` need), `-mcpu=arm926ej-s -O2 -DARM` (its GCC ARM path in `real/assembly.h`: inline `SMULL`, `FASTABS`; `MADD64` in C, which GCC turns into `SMLAL`), C polyphase filter (`real/arm/asmpoly_gcc.S` puts its code in `.data`, which this firmware never copies to RAM). `-Dmalloc=mp3_malloc -Dfree=mp3_free`: its eight allocations come from our heap through `drivers/mp3src.c`, which counts them. Warnings stay errors except `-Wno-unused-parameter` and `-Wno-unused-but-set-variable` (listed with the places in build.sh); our code keeps `-Wall -Wextra -Werror` (and includes only Helix's public `pub/mp3dec.h`). Our Thumb code calls the ARM functions through `BLX` (`--use-blx`). Three local changes to Helix (`third_party/helix-mp3/UPSTREAM.md`): `Word64` / `MADD64` / `SAR64` in the GCC ARM branch (missing upstream), a portable C branch for the host tests, and `const` on eight read only tables that would otherwise have been `.data`. `check.py` (section 9) proves every Helix function in the image is ARM code, no Helix object has writable data, and none of the image's 341 `SMULL` / `SMLAL` / `UMULL` / `UMLAL` uses a register combination ARMv5 forbids.

### Budget

| What | Bytes | Notes |
|---|---|---|
| Helix code in the image | 25,376 | 28 functions after `--gc-sections`, ARM, -O2 |
| Helix tables in the image | 13,214 | Huffman tables, Q31 coefficients, band edges (flash) |
| block 7 code of our own | about 4,000 | `mp3src.c`, `voice.c`, the new commands |
| `.text` + `.rodata` growth | 44,668 | they end at 0x219DF0; 83,608 bytes left below the fixed section at 0x22E488 |
| image (`timebox.bin`) | 640,648 | unchanged (its end is set by the fixed sections and the RAM code copies), slot 913,408 |
| Helix state (heap, while a prompt plays) | 13,364 (plan 18 R1, mono; 23,816 before) | 8 blocks: MP3DecInfo with the 1,940 byte main data buffer 2,024, frame header 56, side info 168, scale factors 160, Huffman 2,312, dequantiser 816, IMDCT 3,472, subband 4,356 (`sizeof` on the ARM build; stereo: 2,032, 56, 328, 284, 4,624, 840, 6,944, 8,708) |
| input buffer + one frame of PCM (heap) | 2,048 + 2,304 | one block |
| **decoder RAM, requested / heap with headers** | **17,716 / 17,792** (plan 18; 28,168 / 28,248 before) | reported by `@@PLAY ok` and `@@MP3BENCH` (`ram=`, `heap=`); `MP3_SRC_HEAP` in `drivers/mp3src.h` |
| **mono only** (plan 18 R1) | | Helix built with `MAX_NCHAN` 1 (`third_party/helix-mp3/UPSTREAM.md`, change 4: also its synthesis FIFO laid out for one channel, which a plain `MAX_NCHAN` 1 overran); every stock prompt and every `make-voice.py` sound is mono. A stream whose first frame is stereo is refused at open (`voice: prompt N ... refused: stereo`); a stereo frame later ends it (`format-change`) before Helix sees it, and Helix's header unpacking refuses one too. `check.sh` decodes the 52 prompts and the loop tests also on the stereo build (host only) and compares them byte for byte |
| player ring (block 6, heap) | 8,192 | while the DAC is open |
| checksum buffer (heap) | 1,024 | from boot until the VOICE checksum is done |
| `.bss` | +936 | VOICE index, the prompt's and the bench's source state, checksum state |
| stack | < 1 KiB | deepest decode path from `-fstack-usage`: IMDCT 304, mp3_decode 112, MP3Decode 72, Huffman 128 bytes; SVC stack 7,416 |

The heap is 67,672 bytes, so a playing prompt leaves about 31 KiB. On the host the same code reports 28,208 / 28,288 (8 byte pointers); `test/host_voice.c` checks there that the heap use the real allocator (`platform/heap.c`) shows equals the counted figure and that open and close leave the heap as it was.

### Timing

* **Measured on the unit** by the firmware itself: every MP3Decode call is timed with `uptime_us()` (timer A, 1 us); the first 3 calls of a stream are kept apart as **cold** (code and tables not yet in the caches, the flash window cold), the rest as **warm** (min, average, max). Flash top ups (the reads between frames) are timed apart (`readmax`). `@@TBX MP3BENCH <n> [frames]` decodes without sound and replies with all of these; `@@TBX AUDIO` adds an `@@MP3` line for the current or last prompt; the heartbeat adds `hb: voice ...` after a prompt.
* **Budget**: a frame lasts 576 / 22050 = 26.1 ms, so the decoder must stay well below that on average; the ring holds 16 x 128 = 2048 frames = 92.9 ms, so the main loop may be busy that long between two refills before an underrun. The display's longest frame send blocks the loop up to about 45 ms (block 5), one decode plus a top up adds a few ms: about 45 ms of headroom at 22050 Hz. Expected decode time (not measured; `analysis/audio/decoder-evaluation.md`: about 5 to 9 MHz of CPU for these streams): 1 to 3 ms per warm frame, cold frames a few times that.
* While a prompt plays the VOICE checksum pauses (it reads 8 KiB every 10 ms otherwise), so the only flash reads are the prompt's own (about one 512 to 1024 byte read every 5 to 10 frames at 32 kbps) and the animation frames.
* The host simulation (below) runs the decoder in the player's main loop with the main loop blocked 45 ms every 150 ms: no underrun; it does not model the decoder's CPU time, which only the unit can tell.

### VOICE file

Found by name in the file table (golden dump: flash 0x12A000, reserved 0x596000, used 0x586700; `tools/extract-voice.py`, `analysis/deepdive/07-storage-app.md`): 52 x {u32 offset from the file start, u32 size} at 0x000, the u32 sum32 of the data bytes and their length at 0x1A0, data from 0x400. `voice_index_parse` refuses an entry before 0x400, past the used bytes, or empty, and a data length past the file. The sum32 over the 5,792,512 data bytes (stored 2c9594c5) is computed in the background after boot, 8 KiB every 10 ms (about 7 s), paused while a sound plays, and logged; a mismatch only logs (the prompts still play).

### Host commands (block 7)

| Line | Reply |
|---|---|
| `@@TBX PLAY VOICE <n>` | prompt n (0..51), replaces a sound playing: `@@PLAY ok VOICE <n> addr=<flash hex> bytes=<n> rate=<Hz> ch=<n> kbps=<first frame> lead=<bytes before it> ram=<decoder bytes> heap=<with headers>`; `@@PLAY err novoice` (no VOICE index), `@@PLAY err noentry VOICE <n> count=52`, `@@PLAY err start VOICE <n>` (the log says why) |
| `@@TBX MP3BENCH <n> [frames]` | decodes up to frames frames (1..3000, default 100) of prompt n without sound, refused while a sound plays: `@@MP3BENCH ok n= frames=<decoded> errors= resyncs= lead= rate= ch= kbps=<min>-<max> reads= bytes= cold=<min>/<avg>/<max> warm=<min>/<avg>/<max> readmax=<us> ram= heap= sum=<VOICE checksum none\|pending\|ok\|BAD> end=<frames\|end-of-data\|...>` (times in us per MP3Decode call); `@@MP3BENCH err novoice\|busy`, `@@MP3BENCH err noentry n=<n> count=52`, `@@MP3BENCH err open n=<n>`. The main loop is busy meanwhile (the display stops, the watchdog is fed): about frames x the decode time |
| `@@TBX AUDIO` (and STOP, DUMP, PA) | as block 6, after a new line `@@MP3 src=<voice\|none> frames= errors= resyncs= lead= samples= cold=<max us of the first 3> avg= max=<us, warm> readmax= end=<playing\|end-of-data\|...>` (a log line holds at most 255 characters, so the AUDIO line itself stays as it was) |

`tools/tbx.py play voice N [--wait]` (`--wait` polls `AUDIO` until the prompt has played, prints the decoder and player figures, exit 1 on underruns or an end other than `end-of-data`), `tbx.py mp3bench N [FRAMES]`; `tbx.py audio` prints the `@@MP3` line too.

### Block 7 expected log

At boot, after the `media:` lines (reads only):

```
[    0.xxx] voice: VOICE at 0012a000 used 00586700: 52 prompts (entry 0 at +00400, 3291..287607 bytes: entries 47, 29), data 5792512 bytes, stored sum32 2c9594c5; checking it in the background
[    7.xxx] voice: checksum ok: sum32 of 5792512 data bytes 2c9594c5, stored 2c9594c5 (xxx ms reading, paused 0 times for a sound)
```

A prompt (`tbx.py volume 10`, `tbx.py play voice 3`):

```
[   xx.xxx] cmd: "@@TBX PLAY VOICE 3"
[   xx.xxx] audio: play voice: 22050 Hz (set sr 22050), 1 channel (duplicated to L and R), volume 10 (gain 184/32768), lead in 4 blocks
[   xx.xxx] voice: prompt 3 at 00133900, 102765 bytes: 22050 Hz, 1 channel(s), first frame 48 kbps, 0 bytes before it; decoder 28168 bytes (heap 28248)
@@PLAY ok VOICE 3 addr=00133900 bytes=102765 rate=22050 ch=1 kbps=48 lead=0 ram=28168 heap=28248
[   xx.xxx] audio: amplifier on (GPIO17 high): first block sent, data flows
[   xx.xxx] hb: voice 190 frames, 0 errors, 0 resyncs, lead 0, 109xxx samples, decode us cold max x, warm avg x max x, read max x us, playing
[   xx.xxx] audio: source voice closed (end of stream): 44xx blocks, 0 underruns
[   xx.xxx] audio: stopped (ring drained): 4432 blocks, 0 underruns, line 0 IRQs x (other 0), IRQ driven; DAC kept on for 2000 ms
```

Expected decoder figures per prompt (from the host decode of the golden dump): every prompt ends with `end-of-data`, 0 resyncs; `lead` 80 (entry 9), 28 (15, 38, 43, 45), 4 (41, 42, 46), else 0; `errors` 1 for 41 and 42, 2 for 46, else 0 (their first frames refer to bit reservoir bytes that are not in the entry: main data underflow, played as silence; ffmpeg does the same); frames + errors = the frame count of `analysis/audio/voice/index.md` (54,651 in all). Failure signs: `checksum MISMATCH`, `index parse FAILED`, `@@PLAY err start`, `end=read-error` / `format-change` / `truncated-frame` / `no-frame` / `no-memory`, `resyncs` or `errors` other than above, `underruns` above 0, `DMA stalled`.

### Tests without hardware (block 7)

* `test/host_voice.c` (347 checks): the VOICE index of the dump and broken ones (offset in the index, size 0, past the used bytes, overflow, data length, short file, erased); sum32; the **chunked reader** over 3000 ranges (every start alignment of two windows, random sizes and random consumption): the bytes equal the source, no read call longer than 1 KiB or across an aligned window, none outside the range, the end, a failing read; **headers** (MPEG-2 and MPEG-1 rates and bitrates, padding, MPEG-1 stereo, free format, bad fields, Layer II refused); **sync**: junk with false sync words and a false header, a header split at the end of the buffer, the last frame of a range, a frame cut at the end, a rate change in the second header; **damaged prompts**: 100 junk bytes with false syncs before prompt 3 (same PCM), frame 300's header destroyed (one resync, the first 299 frames equal, length within 3 frames), side info of frame 500 garbled, the range cut inside a frame, only junk (open fails, heap as before), 20 x 64 KiB of random bytes with plausible headers (ends every time); the PCM does not depend on the fill size (1, 128, 1000, 4096 frames); then **voice_boot** through `flash.c` on the dump (index, the background checksum: ok, BAD with one data byte changed, ok again) and **all 52 prompts** through the source calls the player makes, with one stage 1 call per read and IRQs off in each: frames, leads, errors, heap use as above. Writes `build/voice-pcm/NN.s16`.
* `test/check_voice.py`: an independent Python reading of the file table and the index (the entries equal `analysis/audio/voice/NN.mp3`), a frame walk per prompt (lead and frame count equal the firmware's), and **ffmpeg** (`-f s16le -ac 1 -ar 22050`) for every prompt. ffmpeg drops an Info frame and the 576 + 529 samples of encoder and decoder delay it assumes for such a file (1681 samples), nothing otherwise; the offset found by cross correlation must be exactly that, after it both have the same length, and the thresholds are **SNR >= 60 dB and a largest difference <= 4 LSB** per prompt. Result: all 52 pass, 31,405,012 samples compared, **worst SNR 65.1 dB (prompt 12, a quiet one), largest difference 2 LSB** (prompt 49; everywhere else 1 LSB): the difference is rounding between Helix's 32 bit fixed point and ffmpeg's floating point. Skipped with a message if ffmpeg is not installed (in the `divoom-fw` container: `sudo dnf install -y ffmpeg-free`).
* `test/check_voice_sim.py`: `tools/tbx.py` against `test/host_audio.c` with the golden dump as its flash: refusals; `mp3bench 3 50` and `mp3bench 49`; `play voice 9 --wait` (lead 80, no underrun); **`play voice 3 --wait` with the main loop blocked 45 ms every 150 ms: 4432 blocks (4 lead in, 4424 of the prompt, 4 lead out), 0 underruns, 983 frames, and every played sample (volume 100) equals the host decode of `test/host_voice.c` (0 -> 1)**; no model violation, every stage 1 read with IRQs off.
* `test/host_clock.c`: the new command lines (`PLAY VOICE`, `MP3BENCH` and its limits).

### Hardware test plan, block 7 (observe first)

Install with `tools/update.py`; keep `python3 ~/divoom/tools/tbx.py log` running and copy the new `tools/tbx.py` to `~/divoom/tools/`. Steps 1 and 2 make no sound.

1. **Boot readings (reads only).** The `voice: VOICE at 0012a000 used 00586700: 52 prompts ...` line as above; about 7 s later `voice: checksum ok ... 2c9594c5`: note the `ms reading` (the flash read speed of the stage 1 path: 5.5 MiB). The other blocks' boot lines and the self tests unchanged; note the heartbeat's heap `free` and `largest` (a prompt needs 28,248 bytes plus the ring's 8,200).
2. **Decoder benchmark, no sound.** `tbx.py mp3bench 3` (32 kbps), `tbx.py mp3bench 3 3000` (the whole prompt, 983 frames, about a few seconds of busy loop), `tbx.py mp3bench 49` (96 kbps), `tbx.py mp3bench 50` (160 kbps). Expected: `errors=0 resyncs=0 lead=0`, `ram=28168 heap=28248`, `sum=ok` once the checksum is done. Record `cold` and `warm` (min/avg/max us) and `readmax`: warm average well below 26,100 us (a frame's play time); a warm max above about 40,000 us would leave too little of the ring's 92.9 ms for the display. If it is slow, the next steps are cheap: hot functions to RAM, or the assembly polyphase filter copied to RAM.
3. **First prompt, low volume.** `tbx.py volume 10`, `tbx.py play voice 47 --wait` (0.8 s), then `0` (96 kbps), `3` (25.7 s). Listen: speech without clicks, gaps or pitch errors (pitch wrong by a constant factor would mean the rate is wrong; noise would mean a decoder or byte order fault). `--wait` prints `0 underruns`, `end end-of-data`, the decode times while playing; `tbx.py audio` shows the `@@MP3` line.
4. **Long prompt with the display animating.** `tbx.py play MOVIE 0` (animation running, frame sends block the main loop), then `tbx.py play voice 29 --wait` (71.9 s, the longest): `0 underruns`; listen for gaps; note the `hb: voice` lines (warm max). Then the same with `tbx.py mode text`.
5. **Junk lead prompts.** `play voice N --wait` for 9, 15, 38, 41, 42, 43, 45, 46: `lead` 80, 28, 28, 4, 4, 28, 28, 4; a clean start (no click or burst); 41 and 42 show `errors=1`, 46 `errors=2` (bit reservoir underflow of the cut start: 26 or 52 ms of silence), the others 0.
6. **Replace and stop.** `play voice 10` then, while it plays, `play voice 3` (replaced at once, no click), `tbx.py audio stop` (ends within about 40 ms), `tbx.py beep 1` during a prompt (replaces it); `mp3bench 3` during a prompt answers `err busy`; a key press with key click on does not cut a prompt.
7. **Update during a prompt.** `update.py --dry-run` while `play voice 29` plays: the prompt stops before update mode (`amplifier off ... update mode`), the dry run works as before.

### Licence

Helix is under the RealNetworks Public Source License (or the Community Source License; `third_party/helix-mp3/LICENSE.txt`, `RPSL.txt`, `RCSL.txt`). Keep those files with the source; if a firmware image is shared, the source of the Helix files including the local changes (listed in `UPSTREAM.md`) must be available under the RPSL. Our own files are not affected (they only call Helix's public API).

### Assumptions and risks, block 7 (most important first)

1. **Decode time on the unit is not measured.** The C polyphase filter is used (the assembly one wants to run from RAM) and the code runs from the flash window, so cold frames and cache misses may be slow. Step 2 measures it before any sound; the ring and the one frame per fill call bound what a slow decode can do (underruns, not a hang).
2. **Main loop latency.** Display frame sends (up to about 45 ms) plus a decode and a flash top up must stay under the ring's 92.9 ms; the host simulation shows the logic holds with 45 ms blocks but cannot show CPU time. A slow decoder (step 2) or longer sends would give underruns (heard as gaps, counted).
3. **Heap.** The decoder (28,248) and the ring (8,192) come and go with each prompt in a first fit heap of 67,672 bytes; nothing else allocates large blocks after boot, so fragmentation is unlikely; a failed allocation refuses the prompt (`no-memory`), nothing else.
4. **Flash reads with IRQs off during playback** (block 5 rules): one stage 1 call of at most 1 KiB per top up, measured well under 1 ms in block 5's estimate; it delays the DMA completion IRQ by at most that, which the double buffered DMA absorbs.
5. **The cut prompts 41, 42, 46** start with 1 or 2 frames of silence (their bit reservoir data is not in the entry); ffmpeg does the same; the stock firmware's decoder may differ, which only a listening comparison would show.
6. **MP3BENCH blocks the main loop** for its whole run (about frames x decode time): the display stops meanwhile; the default is 100 frames.

## Bluetooth stage 0: harness, instrumentation, stock sanity

> **History.** BBLib2 left the tree at plan 20 M8.4 (2026-12-05): the BT=1 build, its stage 0 block, `bt/bt_hw.c`, `bt/btimage.c`, `bt/bb_thunks.S`, `bt/bblib.h`, `tools/bt-assemble.py` and the fake `test/host_bblib.c` are gone. Its last images (build `platform-v1-532-g90a55dc`, `timebox.bin` and the helper `timebox-maint.bin`, with their ELFs and `SHA256SUMS`) are in `~/divoom/steps/bblib2-final/`. What follows describes the BBLib2 build as it was.

Plan: `analysis/bt/00-plan.md` (option A: the vendor link controller BBLib2 as a black box at its original addresses, BTstack as the host later, our own SBC and A2DP pipeline). Stage 0 only builds the harness: a BT=1 image carries BBLib2 byte for byte at its vendor addresses and checks it at boot, but **nothing initialises or calls it**. The platform gets timing and stack instrumentation and a read only register dump, and the updater on the host skips sectors that did not change.

### Layout of a BT=1 image

The ranges come from `analysis/bt/01-controller.md` 2.1 and 2.10 (code closure, constant tables) and are listed in `bt/bb-spans.txt`. None overlaps our code, our fixed hooks or our RAM (01 section 3.1, re derived in 00-plan verdict 8; `check.py` proves it on every build):

| CPU range | Bytes | What | Source |
|---|---|---|---|
| 0x200000..0x200032 | 50 | our image header (must stay below 0x200044; ld refuses an overlap) | ours |
| 0x200044..0x20004C, 0x200058..0x200060 | 8, 8 | thunks `ldr pc, [pc, #-4]` to stage 1 `rt_udiv` 0x8009AC and `memcpy` 0x800884 | ours (`bt/bb_thunks.S`), equal to the dump |
| 0x2012B4..0x21A5B0 | 103,164 | our `.text` (entry hook first) and `.rodata`; 81,624 bytes left below 0x22E488 | ours |
| 0x22E488, 0x22E4B8, 0x22F378, 0x22F468, 0x23E6CC, 0x23E788, 0x23E7D2 | | fixed hooks (unchanged) | ours |
| 0x240294..0x24069C | 1,032 | public API wrappers | dump |
| 0x242AF4..0x258A4C | 89,944 | controller core | dump |
| 0x25D7E0..0x25DEBC | 1,756 | buffer pools, SSP helpers | dump |
| 0x2695BC..0x26B998 | 9,180 | P-192, SHA-256, ARM libc helpers | dump |
| 0x26EE24, 0x26EE5C, 0x26EF34..0x26EF40 | | exception handlers (unchanged) | ours |
| 0x26EF70..0x26EF78 | 8 | thunk to stage 1 `memcpy_blocks` 0x80093C | ours, equal to the dump |
| 0x26EF78..0x28336C (at most) | 43,096 now | **`.far` + `.far_ro` (plan 19)**: the Helix MP3 decoder (`build/helix/*.o`) and the SBC decoder (`build/sbc/*.o`), code and constants, ARM state; 39,836 of the 82,932 bytes left (BT=0 and the helper too; the helper has no decoders and no `.far`). `check.py` section 11b | ours |
| 0x28336C..0x2890A8 | 23,868 | IRQ 9 handler 0x287550, HCI parser, `bblib_process` 0x288718 | dump |
| 0x29B8B8..0x29B938 | 128 | DrvLib hook (unchanged) | ours |
| 0x29B938..0x29C688 | 3,408 | stored `.ramcode`, `.ramdata`, `.flashram` (same load addresses as before) | ours |
| 0x2C4A00..0x2CEA98 | 41,112 | constant data window (trace tags, slot tables, SAFER+, P-192, SHA-256 K); the whole window for now, trimmed later (01 open question 10) | dump |

Image extent 0x200000..0x2CEA98 = **846,488 bytes** of the 913,408 byte slot (66,920 left). BBLib2 in the image: 166,892 bytes from the dump plus 24 bytes of our thunks. Our code stays in one block below 0x22E488: it does not need splitting into the holes yet (BTstack went to its own section at 0x29D000 in stage 2; free holes are listed in 01 section 3.2). Plan 19 added a third code area `.far` + `.far_ro` (0x26EF78, ends at or below 0x28336C: linker `ASSERT`s) between two BBLib2 spans; it holds the Helix and SBC objects, so about 49 KB came free below 0x22E488. The image did not grow (the gap was 0xFF). The linker adds one veneer there (`__mp3_free_from_arm`). BBLib2's RAM, 15 globals at 0x8034C8..0x803523, is stage 1 bss that stage 1 zeroes at reset and that nothing of ours names (`check.py`).

A BT=0 image (`timebox-nobt`) is the audio-only firmware as before (640,648 bytes, 0xFF in every BBLib2 range), so it can always be built and installed without a dump.

### Build flag, manifest, where the bytes come from

* Until plan 20 M8.3 `firmware/build.sh` built BT=1 by default; now `BT=1 firmware/build.sh` builds it (`build/timebox.*`) and the plain command builds our own controller (`build/timebox-ownhost.*`); `BT=0 firmware/build.sh` builds `build/timebox-nobt.*`; with `WDT_TEST=1` the names get `-wdttest`. The build id of a BT=0 build ends in `-nobt`. Both variants link the same linker script: the `.bb_<address>` output sections simply have no input in BT=0.
* `bt/bb-spans.txt` (committed): kind (`span` = vendor bytes, `thunk` = our code), start, end, SHA-256 of the dump bytes, description. Hashes only, never bytes.
* `tools/bt-assemble.py` (run by `build.sh` for BT=1): reads the user's own flash dump (`BT_DUMP`, default `dumps/timebox-<date>-golden.bin`), takes each range from the stock PROG at flash 0x6C0000 (= CPU 0x200000; our tools never write that slot, so any dump of this unit works), refuses to build unless every range has its manifest hash, and writes `build/bt/bb_<start>.bin` plus `build/bt/bb_spans.S` (one section per span through `.incbin`, and the table `bt_spans` of start, end and CRC32 of every range). `--print-hashes` prints the hashes of a dump for the manifest. `build/` is ignored by git.
* **The BT=1 image contains Anyka proprietary code and can never be shared**, and neither can `build/bt/`. Our source stays shareable.
* `check.py` (section 10): every range is a section of exactly that size at that address, its bytes have the manifest SHA-256 and equal the dump; the thunks are ARM `ldr pc, [pc, #-4]` to the stage 1 routine declared in `stage1.h`; no other section overlaps a range by its run or load address; no immediate branch of ours and no literal or constant word points into a range (only `bt_spans`, whose words are checked against the image); nothing names 0x8034C8..0x803523; extent inside the slot; for BT=0 no BBLib2 section and 0xFF in every range. It prints the layout.
* At boot (after the flash access layer) `bt/btimage.c` computes the CRC32 of every range in the flash window and logs one line: `bt: image ok: 9 ranges, 166916 bytes of BBLib2 at their vendor addresses, 0 bad (CRC32 in N us); not initialised (stage 0)` (BT=0: `bt: image off (BT=0 build, no BBLib2)`; a bad range logs its own line and `image BAD`). N is expected in the tens of milliseconds *(estimate: bitwise CRC32 from XIP flash at the boot clock; the core turned out to run at 60 MHz before the clock step, 240 MHz after it: section "Clock (BT stage 4a)")*. The state shows in `@@DIAG bt=` and `@@BTDUMP image=`.

### Instrumentation (all device side, read only)

| Figure | How | Where |
|---|---|---|
| Per IRQ line: count and longest handler run | `irq_dispatch` reads timer A (1 us) before and after each handler | `@@IRQ <line> count=<n> max=<us>us`; heartbeat `line:count/max us` |
| Longest IRQ entry | all handlers served in one `irq_dispatch` | `entrymax` |
| Longest time with CPSR I set | outermost `crit_enter` to its `crit_exit` (cpu.S calls `diag_crit_begin` / `diag_crit_end`, with the return address of `crit_exit`); the idle WFI restarts the clock, because an IRQ ends the sleep | `critmax`, `critat` (where it ended, Thumb addresses have bit 0 set; look it up in `build/timebox.sym`) |
| Longest stage 1 flash call with IRQs off | flash.c's existing per operation maxima (read chunk, erase, page write); flash calls also run inside a critical section, so `critmax` includes them | `flashmax`; `irqoffmax` = the larger of `critmax` and `flashmax` |
| SVC and IRQ stack high water | existing fill pattern scan | `svcstk`, `irqstk`, `canaries` |

`tbx.py status` prints these before the STATUS line and summarises them; the heartbeat adds one line every 5 s:

```
hb: irq off max <us> us (crit <us> us at <addr>, flash <us> us), isr max <us> us line <n>, entry max <us> us; line:count/max us 19:<n>/<us> 20:<n>/<us>
```

All maxima are since boot (the boot itself included). The diag code keeps its `.bss` in `platform/diag.c`, linked after the updater, so `.ramcode` and `.ramdata` stay byte identical to the block 7 build (checked against HEAD with the same build id).

`tbx.py btdump` (`@@TBX BTDUMP`) reads the registers of 05-radio-power.md 2.4 and step R1, each through `probe_read32` (a data abort is caught and reported as `abort`, as for the vector page probe), the analog register over the analog bus (`timeout` if it does not answer). Each line is sent as soon as it is read, so a read that hangs the bus shows which register it was. Nothing is written.

| Name | Address | Expected now |
|---|---|---|
| chip_id | 0x400000 | 0x20150104 |
| clk_gate2 | 0x400010 | bits 0, 1 set (timers); record bits 8, 9 (BB clock, expected 0) and 24, 25 (BB reset) for stage 1 (05 Q8) |
| ana_bus | 0x400068 | bit 24 set (analog bus enable, our RTC code), bit 31 idle |
| ana_c8 | 0x4000C8 | about 0x2F8F405C as in earlier logs (bit 4 set, bit 9 clear: RF clock pulse not done) |
| pmu_cc | 0x4000CC | about 0x898B718A |
| ana_reg_f | analog reg 0xF | record (stock writes 0x2000 before BB init, 05 Q6) |
| irq_mask, irq_status | 0x401000, 0x401008 | lines 19, 20 (and 0 while audio plays); bit 9 clear |
| bb_0000, bb_clock | 0x4F0000, 0x4F0808 | `abort` or 0 (BB clock gated) |
| rf_00, rf_3c | 0x4F2000, 0x4F203C | `abort` or 0 |

If a read of the gated block hangs the bus instead of aborting, the unit stops after that `@@BTREG` line and the watchdog resets it (12.7 s). That is a result, not a fault: the BB registers can then only be read after the clock gate is opened (stage 1).

### Updater speed up (host side only)

The device side (protocol v1, `.ramcode`, `.ramdata`) is unchanged. `tools/update.py` now compares before it erases: CRC32 of each 64 KiB block of the slot (14 frames, the existing CRC command), and inside every block that differs the CRC32 of each 4 KiB sector; it erases only the sectors that differ (one ERASE frame per run, at most one 64 KiB block per frame, so a whole differing block is still one 64 KiB erase), writes those of them that are not blank in the image, then the whole slot CRC and REBOOT as before. `--full` keeps the old path (erase the whole slot, write every non blank sector), `--dry-run` also prints what an update would erase and write. An interrupted update is resumed by running the tool again: the compare finds the sectors still to do.

Numbers for the current BT=1 image (79 of 223 sectors not blank; wire time = bytes moved at 115200 baud, from the simulation; device erase, program and read times and USB turnaround come on top and are not measured yet):

| Case | CRC frames | Sectors erased / written | Wire time |
|---|---|---|---|
| `--full` | 1 | whole slot / 79 | 29 s (plus about 3 to 8 s of erase) |
| first BT=1 install over the golden slot (stock PROG there: 36 of the 79 sectors already equal) | 237 | 175 / 43 | 17 s |
| typical rebuild of our code (measured between the BT=1 and BT=1 WDT_TEST images: blocks 0, 1, 2, 6, 9 differ) | 94 | 32 / 32 | 12 s |
| same image again | 14 | 0 / 0 | 0.1 s |

The first install of a BT=1 image over a block 7 build writes all 79 sectors once (the slot holds 0xFF where BBLib2 goes); after that only our sectors move. The simulation (`test/check_updater.py`) covers the compare path from the golden slot, `--full` with link faults, the same image again (no ERASE, no WRITE on the device) and a two sector change with a corrupted CRC frame.

### Hardware test, stage 0

Install with the updater (battery and USB connected; nothing else writes flash):

1. Here: `firmware/build.sh`, `BT=0 firmware/build.sh`, `firmware/check.sh` (all pass). Copy `firmware/build/timebox.bin` and `tools/update.py`, `tools/tbx.py` (the `.bin` into `~/divoom/timebox/`, the tools into `~/divoom/tools/`).
2. `update.py ~/divoom/timebox/timebox.bin --dry-run`: READY, "different", the sectors it would write (about 79 the first time), ABORT, the old build boots.
3. `update.py ~/divoom/timebox/timebox.bin`: compare, erase, write, verify, REBOOT; exit code 0 with the new banner and `selftest: 8 of 8 passed`. Note the total time (first BT install, about 40 to 60 s expected).
4. Boot log (`tbx.py log` or the update output with `-v`): unchanged apart from `bt: image ok: 9 ranges, 166916 bytes ..., 0 bad (CRC32 in N us); not initialised (stage 0)` after the flash layer lines and the new heartbeat line. Display, tick rate, keys as before; `tbx.py tone 1000 1000` sounds as before.
5. `tbx.py status`: `@@IRQ 19` and `@@IRQ 20` lines (counts rising between two calls; line 0 after a tone), `@@DIAG ... bt=ok canaries=ok`. Expected order of magnitude *(estimates)*: handler maxima of a few to a few tens of us, `irqstk` well below 876, `critmax` and `flashmax` around a millisecond (a 1 KiB flash read chunk) and higher right after boot if the settings store erased a sector. Note `critat` and look it up in `build/timebox.sym` if it is large.
6. `tbx.py btdump`: twelve lines as in the table above, then `@@BTDUMP regs=12 aborts=<n> image=ok`. Record the values (they are the stage 1 baseline, 05 step R1). Pass: no hang (or, if the BB read hangs and the watchdog resets the unit, record that; nothing is damaged).
7. Baseline: `tbx.py log --seconds 600 > hb-baseline.log` with the clock page showing and one animation played; keep the `hb:` lines (heap, stacks, IRQ off, handler maxima) as the reference for stage 1.
8. Skip path: run `update.py ~/divoom/timebox/timebox.bin` again: `compare: 0 of 14 blocks and 0 of 223 sectors differ`, `erase: nothing`, REBOOT, same banner; total a few seconds plus the boot.
9. Optional, audio-only path: `update.py ~/divoom/timebox/timebox-nobt.bin` (from `BT=0 firmware/build.sh`) boots with `bt: image off (BT=0 build, no BBLib2)` and build id `...-nobt`; then install `timebox.bin` again (only the BBLib2 sectors and ours move).

Pass: nothing behaves differently from block 7, the new figures are plausible, the 10 minute baseline is recorded.

### Stock radio sanity session (user, before stage 1)

Why: the stock log we hold shows only paging timeouts, never a connection (00-plan verdict 14, contradiction C9). One session with the stock firmware proves that this unit's radio pairs and plays, and gives the first real connect log.

1. **Boot the stock firmware** (with a verified backup of the chip). Put the golden file table back; the stock PROG at 0x6C0000 has never been written, so it boots. Since 2026-11-12 the flash is socketed (notes 3.6.9): unit off, chip in the separate socket wired to the Zero, then
   ```sh
   ~/divoom/tools/flash-socket.sh ~/divoom/dumps/timebox-<date>-golden.bin ~/divoom/timebox/flash-layout.txt filetable
   ```
   (the script reads the whole chip until two reads match, writes only the 0x6000 sector, then reads it back twice and checks that the sector equals the image and nothing else changed; `DRY_RUN=1` stops before the write). With the chip on the board and the Zero wired for in circuit work, `flash-prog1.sh` with the same arguments does the same with its reset hold guard. Our BT=1 build stays in the PROG1 slot untouched.
2. Chip back in the board socket; the Zero keeps only GND, GP9 on TX0 and GP8 on RX0. Start capturing UART0 before power on: `python3 ~/divoom/tools/uartcap.py 1800 ~/divoom/stock-bt-session.log`, then connect the battery and start the unit.
3. With a phone (note its model and OS version), **using only the phone's Bluetooth settings and an ordinary music player, never the Divoom app** (the app can start an OTA, which rewrites PROG1 and stage 1, 07-storage-app.md): find `TimeBox-Evo-audio` (note whether it also shows as an LE device), pair (note any PIN or confirm prompt), play music for about 2 minutes (note whether it sounds right), change the volume on the phone and on the unit, pause and resume, disconnect from the phone, reconnect, then switch the unit off. Write down the wall clock time of each action so it can be matched to the log. Optional: on Android, enable "Bluetooth HCI snoop log" in the developer options before pairing and save a bug report afterwards (the phone side HCI trace).
4. Keep: `stock-bt-session.log` (from power on to off), the action times, the phone details, the HCI snoop log if taken. Note that pairing makes the stock firmware store the phone's link key in PFILE, so the chip now differs from golden there (expected; do not share dumps).
5. **Return to our firmware**: unit off, chip in the separate socket, write the swapped table back (the same sector `make-flash-patch.py patch` produces for any build):
   ```sh
   ~/divoom/tools/flash-socket.sh ~/divoom/timebox/flash-timebox.bin ~/divoom/timebox/flash-layout.txt filetable
   ```
   then put the chip back in the board and start the unit on battery: our build boots. `update.py ~/divoom/timebox/timebox.bin --dry-run` should report "the slot holds this image" (PROG1 untouched).

## Bluetooth stage 1: the radio controller under our firmware (gate G1)

> **History.** BBLib2 left the tree at plan 20 M8.4 (2026-12-05): the BT=1 build, its stage 0 block, `bt/bt_hw.c`, `bt/btimage.c`, `bt/bb_thunks.S`, `bt/bblib.h`, `tools/bt-assemble.py` and the fake `test/host_bblib.c` are gone. Its last images (build `platform-v1-532-g90a55dc`, `timebox.bin` and the helper `timebox-maint.bin`, with their ELFs and `SHA256SUMS`) are in `~/divoom/steps/bblib2-final/`. The raw `@@TBX BT` commands (`bt/bt_hci.c`) stay and run on our own controller (`ctrl/ctrl_hci.c` has the `bt_hw_*` interface, section "BTstack on our controller (plan 20 M4.2)"). What follows describes BBLib2's bring up as it was.

Plan: `analysis/bt/06-stage1-plan.md` (approved 2026-11-12). BBLib2, which a BT=1 image carries at its vendor addresses since stage 0, is started **on request** with our own callbacks, in exactly the stock order and values, and the PC talks raw HCI to it over the command link. Nothing new runs at boot: the radio stays off until `@@TBX BT INIT`. (Since stage 2 the same bring up starts at boot under BTstack, section "Bluetooth stage 2"; this raw mode stays for probes while the host is off, and the settings and voice rules below changed there.) All of it is behind `#if BT`; a BT=0 image has none of it (`check.py`).

### Where the code is

* `bt/bt_hw.c`: the bring up (`bt_hw_init`), the twelve callbacks, the 10 ms process timer, the RX ring, the stop. `bt/bblib.h`: the BBLib2 entry points (Thumb, bit 0 set) and the 0x58 byte init block; for the host test the same names are plain functions of a fake. `bt/bt_addr.h`: the development addresses (plan D1).
* `bt/bt_hci.c`: the `@@TBX BT ...` commands, the command in flight, the presets, the reply lines; `bt/bt_peek.c`: `BT PEEK` (also in the own controller build, section "Own controller (plan 20 M2)").
* `drivers/board.c`: `board_find_section`, the BOARD directory lookup of `cfg_board_find_section` 0x22F4BC (6 entries of name and offset linked at 0x380000, `cfg_board_map_init` 0x22F468).
* `platform/stage1.h`: `S1_DCACHE_CLEAN_INV` 0x800219 (cb2) and the bring up register bits; `platform/log.c`: `log_raw` for reply lines longer than a log line; `platform/cmdline.c`, `app/commands.c`: the `BT` word; `app/diagcmd.c`: BTDUMP with 14 registers; `drivers/audio.c`: `upd_before_update` stops the radio first; `app/settings.c`: no save while the radio is on (stage 2: only while the raw mode runs or a link is up).

### Bring up (`@@TBX BT INIT`), from the disassembly of the stock glue

| Step | What | Stock evidence |
|---|---|---|
| 1 | BOARD bt record from the flash (file table entry BOARD): trim +0x60 (0x55 on this unit), role +0x61 (must be 0, else `step=board`) | `bt_bb_start_with_trim` 0x203F14 |
| 2 | 0x4000C8 bit 4 low, 100 us, bit 9 high, 100 ms (each read modify write with IRQs off) | `hw_bt_rf_clk_reset_pulse` 0x22E6C0 |
| 3 | `bblib_set_param` 1 (a nop error hook), 3 = 10, 0 = role, 4 = 1, 5 = 0, 0xF0 = 0; then `bblib_get_version` | calls at 0x22EE56..0x22EE9C, in this order |
| 4 | 0x400068 bit 24 on, analog reg 0xF read, written 0x2000, read back | `hw_rtc_enable_irq` 0x29B728 (called at 0x22EEAA) |
| 5 | private heap 24,000 bytes and a 2 KiB RX ring from the global heap | (stock: its own malloc) |
| 6 | the init block, on the stack as in stock: callbacks; +0x30 0xFFFF; BD_ADDR; name "timebox"; ACL 0x180 (stage 1 data 0x802CF6), SCO 0x78, ACL buffers 8, 6, 48000, 0; LMP mask `bf ee 0d fa c8 1f 1b 81`; flags +0x54 = 0x101 | stores 0x22ED80..0x22EE4E |
| 7 | `bblib_init` (must return 1), `bblib_set_trim(0x7600 \| trim)`, TX config (0x4E37, 0xF0C2) | 0x22EEB0, 0x22EFD4, 0x22EFE6 |
| 8 | a periodic 10 ms software timer: `bblib_process`, then the command in flight | `bt_bb_poll_task` 0x22EC72 |

Values worked out from 0x22ECD8 with the config 0x203F14 builds (+0x10 = 0x13, +0x11 = 0x01, +0xF = 0x0C): the LMP mask is boot0.bin 0x2CF8 `bf ee 0d fa 88 1f 19 81` with byte 3 |= 0x80 ("enable esco", 0x22ED10), byte 5 &= ~0x20 (no 2-EV, 0x22ED2E), byte 4 |= 0x40 and byte 6 |= 2 ("enable le", 0x22ED3E..0x22ED4A); **+0x54 = 0x101** is confirmed by the disassembly: 0x22EE2C sets 0x100 (+0x10 bit 0 set, bit 3 clear), and at 0x22EE3C `bge` is taken because N = +0x11 bit 2 = 0 and V = 0 (V last set by `adds r1, #1` at 0x22EE2E: 255 + 1, no overflow), so r2 = 1 is ORed in. Ghidra's `SBORROW4` term is that V flag. `check.py` recomputes the mask and the ACL maximum from boot0.bin.

A failure at any step leaves the radio off (line 9 masked and detached, BB reset and clock as `bt off` leaves them) and gives the heap back: `@@BT init rc=0 ms=<n> step=<board|params|ana|heap|init>` (`pulse` cannot fail).

### Callbacks (init block +0x00..+0x2C)

| | Ours | Stock |
|---|---|---|
| cb0, cb1 | count only (trace printf and tag) | 0x22EC71, 0x22EC6F: `bx lr` |
| cb2 | stage 1 D cache clean and invalidate 0x800219 (push, `blx 0x800CE8`, pop; 0x800CE8 loops on `mrc p15, 0, r15, c7, c14, 3`; leaf, safe in the ISR), counted | 0x22F1DA -> thunk 0x26F15C -> 0x800219 |
| cb3..cb6 | the private heap (`heap.c`) inside a critical section; peak recorded | 0x22F18F, 0x22F19F: the vendor malloc and free |
| cb7 | 0x400010 bits 8, 9 on or off, IRQs off | 0x22DE01 |
| cb8 | 0x400010 bit 24 low, 10 ms, bit 24 high and bit 25 low, 10 ms, bit 25 high | 0x22DE25 |
| cb9 | op 0: our wrapper on IRQ 9 (`irq_attach`, `irq_line_enable`), it calls BBLib2's handler (0x287551) and times it; a null handler masks and detaches; returns 1, other ops 0 | 0x22F17B -> 0x22DE92 |
| cb10 | packet up (event: code, length, parameters; ACL: from its header) into the RX ring as u16 length, type, bytes; dropped and counted when full; never calls back into BBLib2; can run in the ISR and inside the HCI send call (a refusal before Reset sends its Command Complete from there) | 0x22F1A7 (writes the H4 type at p[-1]: not done here) |
| cb11 | id 0: line 9 mask or unmask, returns 1; id 2: enter (arg 0) or leave (arg 1) a critical section, nesting counted, only the outermost entry's CPSR kept (inner ones saved I set); also from inside the ISR | 0x22F1E3 |

Our code never names BBLib2's RAM 0x8034C8..0x803523; "initialised" is our own flag. The ISR logs nothing.

**Stop** (`@@TBX BT OFF`, update mode, power off): a running `BT CMD` or `BT PRESET` ends with its reply (`status=none`), the timer stops, `bblib_destroy` (removes the handler through cb9), line 9 masked, cb8 and cb7(0), heap and ring freed. `upd_before_update` (audio.c, still the only strong definition) calls `bt_stop` first; `settings_flush` (power off) too. **While the radio is on no settings save runs** (no sector erase with the radio up; the pending save happens after `bt off`); flash reads (animations, voice prompts) stay allowed.

### Command link (plan section 4)

Hex in replies is lowercase, the unit accepts either case. Every reply line is flushed before the next one is built.

| Host sends | Unit replies |
|---|---|
| `@@TBX BT INIT` | `@@BT init rc=1 ms=<n> trim=7655 c8=<0x4000C8 after the pulse> anaf=<reg 0xF before>-><read back> heap=24000 ver=BBLib2_V0.3.00--svn1348`; failure as above; `@@ERR bt on` |
| `@@TBX BT OFF` | `@@BT off ms=<n>`; `@@ERR bt off` |
| `@@TBX BT CMD <hex>` | opcode (little endian), length, parameters, 3 to 41 bytes (`CMD_LINE_MAX` is now 96), the length byte must match, else `@@ERR args BT`. The send's return is `rc` (00 queued, 0c refused or the same opcode queued, 07 queue full, 12 length, f1 not initialised). A queued command completes **in the background** from the process timer, at its Command Complete (0x0E) or Command Status (0x0F), or after 1000 ms (`status=none`): first `@@BTEV <code length parameters>` per event (`@@BTACL len=<n> <first 16 bytes>` per ACL packet), then `@@BTCMD op=<hex4> rc=<hex2> status=<hex2\|none> ms=<n> events=<n>`. `rc` other than 00: no wait, `status=none`, but any event the refusal produced is printed (before HCI Reset BBLib2 refuses every other opcode with 0x0c and sends a Command Complete of status 0x0c from inside the send call). `@@ERR bt off`, `@@ERR bt busy` while a CMD or PRESET runs |
| `@@TBX BT PEEK <addr> <nbytes> [W] [FORCE]` | read only look at the baseband (plan 20): hex address, length decimal or `0x` hex (2..512), `W` for 32 bit reads (default 16 bit); addr and addr + nbytes inside `0x4F0000..0x4F0FFF` (registers), `0x4F1000..0x4F1BFF` (shared RAM) or `0x4F2000..0x4F23FF` (RF registers), aligned to the read width, else `@@ERR args BT`; `@@ERR bt off` unless the radio is on (the blocks hang the bus with the radio clock gated). One line per 16 bytes `@@BTPEEK <addr 6 hex> <v> <v> ...` (8 halfwords `%04x` or 4 words `%08x`; `----` / `--------` for a skipped unit, `abrt` / `abrtabrt` for a read that took a data abort), then `@@BTPEEKEND addr=<hex> n=<dec> w=<2\|4> clk=<0x4F0808 as one word, hex, or abort> us=<uptime low 32 bits> aborts= skips=`. Never read (`skip`): the interrupt status block `0x4F0140..0x4F017F` (reads may clear events BBLib2 needs) and the command register `0x4F08A0..0x4F08A3`; unless `FORCE`, also the RF registers `0x4F2060..0x4F23FF`: on unit 1 a read of 0x4F2060 hangs the bus whenever no link is up (after Reset with nothing running, and with inquiry and page scan on), and the watchdog resets the unit about 13 s later; with a classic link up they read fine (2026-11-15, `../analysis/bt/ctrl/m1-emulator.md` section 10). Reads go through `probe_read16` / `probe_read32` (cpu.S, the same abort skip), the 8 or 4 reads of one line inside one `crit_enter` / `crit_exit` (well under a microsecond each, far below the `critmax` figures of flash calls), the output outside it. Answered before the host's words, so it works while BTstack runs and in raw mode. `tbx.py bt peek ADDR NBYTES [--word]` or `--region ring\|ebram\|regs\|rf\|all`, `--force-rf` sends `FORCE` (with a warning) (larger ranges are split into commands of at most 512 bytes inside one area; without `--out` a hex dump), `--out FILE` writes a snapshot (v1: `# bt snapshot v1`, a `# source=unit scenario=- clk_unit_us=- t_us= clk= note=` line, then tab separated `addr width value`, sorted, `skip` / `abort` for those units; shared with the emulator), `--note TEXT`, `--repeat N --interval S` (files `FILE-1`, `FILE-2` ... before the extension, and the counts per second of the clock 0x4F0808 between snapshots) **Not while music plays**: a read holds up the main loop long enough to starve the player (about 8 audio blocks of silence per 360 byte read, plan 20 M6.2, `m6-plan.md` 10); read before and after a stream. |
| `@@TBX BT PRESET DISCOVERABLE` / `ADV` | per command its events and `@@BTPRESET <name> op= rc= status=`, at the end `@@BTPRESET <name> done ok=<n> fail=<n>` (ok: status 00); `<name>` is `discoverable` or `adv` |
| `@@TBX BT STATS` | `@@BTSTATS on= irq= irqmax=<us> proc= procmax=<us> heap=<used>/24000 heappeak= ring=<used>/2048 ringdrops= cb0= cb2= cb11= irqstk=<used>/<size> pending=<0\|1> criterr=` (criterr: cb11 sections the ISR left open, repaired; the last session's counters while off; cb0 counts cb0 and cb1) |
| `@@TBX BTDUMP` | 14 `@@BTREG <name> <addr> <value\|abort\|timeout\|gated>`: chip_id, clk_gate2, ana_bus, ana_c8, pmu_cc, ana_reg_f, irq_mask, irq_status, bb_0000, bb_clock, rf_00, rf_10, rf_14, rf_3c; the last six print `gated` (not read: a read of the gated block hangs the bus, notes 3.6.8) unless the radio is on; then `@@BTDUMP regs=14 aborts=<n> gated=<n> radio=<off\|on> image=<off\|ok\|BAD>` |

Packets that arrive while no command runs stay in the ring and are printed before the next command's own (`BT STATS` shows the fill). The presets (plan D2: name `TimeBox-Dev`, CoD 0x240414) are fixed lists in `bt_hci.c`: DISCOVERABLE = Write_Local_Name (zero padded to 248), Write_Class_Of_Device 14 04 24, Write_Simple_Pairing_Mode 1, Write_Inquiry_Mode 2, Write_Inquiry_Scan_Type 1, Write_Inquiry_Scan_Activity (0x0400, 0x0012), Write_Page_Scan_Type 0, Write_Page_Scan_Activity (0x0200, 0x0012), Write_Extended_Inquiry_Response (FEC 0, complete local name, zero padded to 240), Write_Scan_Enable 3; ADV = Set_Event_Mask ff ff ff ff ff ff ff 3f, Write_LE_Host_Supported (1, 0), LE_Set_Random_Address c2:00:00:0c:c9:9c, LE_Set_Advertising_Parameters (0x0190, 0x0190, ADV_IND, own random, peer 0 and zero address, channels 7, filter 0), LE_Set_Advertising_Data (16: flags 06, complete local name; padded to 31), LE_Set_Advertise_Enable 1. BD_ADDR 02:00:00:0a:f3:77 (plan D1).

### Expected log (`bt init`, values from the stock log and stage 0 where known)

```
bt: BOARD bt trim 0x55, role 0
bt: 0x4000C8 pulse: 2f87424c (100 ms)
bt: set_param 1, 3=10, 0=0, 4=1, 5=0, 0xF0=0: ok; BBLib2 V0.3.00--svn1348
bt: analog reg 0xF 0319 -> <read back>
bt: bblib_init ok in <150..400> ms, cb7 1 cb8 1 cb9 1 malloc peak <n>
bt: init ok in <n> ms, trim 0x7655, heap 24000 + 2048 bytes
...
bt: radio off (host command)
```

### Budget

| What | Bytes |
|---|---|
| `.text` + `.rodata` (BT=1) | +5,716: they end at 0x22BC9C, **10,220 bytes left** below 0x22E488 (15,936 before); BT=0: +96 (BTDUMP, the command line), 16,232 left |
| `.bss` (BT=1) | +176: 160 for stage 1 (state 56, statistics 60, the rest pointers and flags; the init block is on the stack, the private heap's `struct heap` in its own allocation) and 16 for the longer command line in the updater's `.bss` |
| heap (BT=1) | 65,632 (was 65,808): **96 bytes above the 64 KiB floor** of the linker script. BT=0: 65,792 |
| global heap while the radio is on | 24,032 (private heap with its header and `struct heap`) + 2,056 (ring) = 26,088 |
| updater RAM code | `.ramcode` instructions unchanged; three literal words (`rx` 0x807650 and `crc_tab` 0x807664) move by 16 because the updater's command line buffer grew (`CMD_LINE_MAX` 80 -> 96); `.ramdata` byte identical |

### Tests without hardware (Bluetooth stage 1)

* `test/host_bblib.c`: a fake BBLib2 with the real library's rules (00288a54.c, 00288770.c, 0024032e.c, 00240298.c): 2 queue slots, the same opcode queued -> 0x0c, before Reset every opcode but 0x0c03 -> 0x0c and a Command Complete (status 0x0c) through cb10 inside the send call, length mismatch -> 0x12, not initialised -> 0xf1, `bblib_init`'s checks and callback calls; answers from `bblib_process` through cb10 (Read_BD_ADDR from the block, Read_Local_Version LMP 9 / 0x01f8 / 0x0005, Read_Buffer_Size 384 x 8, LE_Encrypt of zero with key zero 2e2b34ca59fa4c883b2c8aefd44be966, Command Status for Inquiry); opcodes can be held (never answered) and the init made to fail.
* `test/host_cmd.c` is built with BT=1 and runs `bt_hw.c` and `bt_hci.c` against it (0x4000C8 and 0x400010 emulated, a BOARD file behind `flash_read`, the real heap size, software timers), with `@@SIM` lines to steer the fake. `test/check_bt_sim.py` sends raw `@@TBX BT` lines: every row of the table above, INIT ok and its board, heap and init failures with the heap given back, the bring up order and values (pulse, parameters, version, analog reg 0xF, init, trim, TX config, cb7 then cb8), a command before Reset, Reset, the reads, LE_Encrypt, Command Status, timeout, busy (CMD and PRESET), the same opcode pending, a full queue, events and ACL that arrived between commands, bad hex, a wrong length byte, a 41 byte command, a line over 96 bytes dropped, both presets byte for byte, BTDUMP off (gated) and on (trim and TX config read back), PEEK (refused while off, every argument rule and area edge, halfwords and words, the skipped units never read, an abort, 512 bytes), OFF with a command in flight, STATS after OFF, a second session.
* `test/check_tbx_bt.py`: `tbx.py bt peek` against a fake unit (hex dump, the regions and their splitting into 512 byte commands, local refusals, snapshot files, `--repeat` and the clock rate). `test/check_tbx.py`: BTDUMP through `tools/tbx.py` with the radio off. `test/host_drv.c` (built with BT=1): the BOARD lookup on `05_BOARD.bin` (every section, the bt record 0x55 / 0, names that must not match).
* `check.py`: the only words of ours into a BBLib2 range are the entry points of `bt/bblib.h` (`BB_ENTRIES`), the LMP mask and ACL maximum against boot0.bin, cb2's stage 1 routine and the stock thunk to it, no stage 1 symbol in a BT=0 image.

### Hardware steps (plan section 5; install each build with `update.py`, approval at the time)

| Step | What | Pass |
|---|---|---|
| 1a | `tbx.py bt init`, then `tbx.py bt stats` and `tbx.py btdump` | rc 1; init 150 to 400 ms (stock 150 ms at 240 MHz); rf_3c 0x7655, rf_10 0x4E37, rf_14 0xF0C2; ana_c8 0x2F87424C (our 0x4000C8 differs from stock, plan F8); `irqstk` below 600 of 876; then display, keys, a tone at volume 2 to 3, `gettime` before and after `bt init` and again after 10 minutes (analog reg 0xF, risk R3), `update.py --dry-run` (the radio stops first), 10 minutes of heartbeats without errors |
| 1b | `tbx.py bt cmd reset`, `read_bd_addr`, `read_buffer_size`, `read_local_version`, `read_local_features`, `read_local_ext_features 1` and `2` | status 0 each; BD_ADDR 02:00:00:0a:f3:77; ACL 384 x 8 *(inferred)*; LMP 9, 0x01F8, 0x0005; features against `3fee0dfac81d1b81` as the phone read them from the stock unit |
| 1c | `tbx.py bt probe --out analysis/bt/stage1-probe.md` | the status of every command of the plan's list recorded (no addresses or keys in the file) |
| 1d | `tbx.py bt preset discoverable`, `tbx.py bt preset adv` | the phone lists `TimeBox-Dev`; an LE scanner sees the advertising. Pairing is not expected to work yet (no host) |

Stop conditions (plan): `bblib_init` hangs or fails twice with this exact replay; IRQ stack use above 600 of 876 bytes.

### Assumptions and risks, Bluetooth stage 1

1. **Nothing has run on hardware.** The fake BBLib2 checks our side of the interface, not the library: callback signatures and the event layout cb10 passes up are from the decomp and the stock glue, and cb10's packet type values (4 event, 2 ACL) are the H4 types the stock glue writes *(inferred)*.
2. **cb2 is called from the ISR** (Appendix A); the stage 1 routine is a leaf without CPSR or interrupt register access, but a full D cache clean per call may cost time (R5: `cb2=` in STATS).
3. **The init block lives on the stack** as in stock; `bblib_init` copies +0x00..+0x2F and is assumed to copy what it keeps of +0x30.. (the stock block dies when the glue returns, so it must).
4. **Heap margin**: 96 bytes above the 64 KiB floor; the next `.bss` growth must come out of something else.
5. Reply lines are flushed one by one from the 10 ms timer (the protocol asks for it): a long event (Read_Local_Supported_Commands: 70 bytes, about 150 characters) blocks the main loop for about 13 ms at 115,200 baud.

## Bluetooth stage 2: BTstack host, pairing and key storage

> **History.** BBLib2 left the tree at plan 20 M8.4 (2026-12-05): the BT=1 build, its stage 0 block, `bt/bt_hw.c`, `bt/btimage.c`, `bt/bb_thunks.S`, `bt/bblib.h`, `tools/bt-assemble.py` and the fake `test/host_bblib.c` are gone. Its last images (build `platform-v1-532-g90a55dc`, `timebox.bin` and the helper `timebox-maint.bin`, with their ELFs and `SHA256SUMS`) are in `~/divoom/steps/bblib2-final/`. BTstack, the port and the host stay and run on our own controller (section "BTstack on our controller (plan 20 M4.2)"); the port's shim and the IRQ 9 mask test (`BT IRQMASK`, `tbx.py bt irqmask`, and `tbx.py bt probe --stage2`) went with BBLib2. What follows describes the BBLib2 version as it was.

Plan: `analysis/bt/07-stage2-plan.md` (approved 2026-11-12; decisions D3 to D9 in its section 7), with the controller probe of step 2.0 (`analysis/bt/stage2-probe.md`). BTstack v1.8.3 (`third_party/btstack/`, unmodified) runs as the host on top of BBLib2: the unit is a pairable classic and LE device whose keys survive a reboot. No profile yet (no A2DP, AVRCP, SPP: stage 4): after pairing the phone lists the unit as paired, not as an audio device. All of it is behind `#if BT`; a BT=0 image has none of it (`check.py` section 12). **Nothing of this section has run on hardware.**

### Where the code is

* `bt/bt_host.c`: the device: start (boot timer or `BT ON`), shutdown, identity and address generation, pairing mode and visibility, the BTstack event handlers (state, link key stored, pairing results, LE Just Works), the stage 2 `@@TBX BT` words, the clock face pixel, the `hb: bt` line.
* `bt/bt_port.c`: BTstack's platform: the HCI transport on BBLib2 with the shim, the receive data source on the stage 1 RX ring, link tracking and counters, the run loop glue (`hal_time_ms`, `hal_cpu_*`), `bt_malloc` / `bt_free` on a private heap, the log and trace output (`hci_dump`), the key region store (`hal_flash_bank` and the TLV), erase ahead.
* `bt/bt_host.h`: both interfaces. `bt/btstack_config.h`: BTstack's configuration. `bt/timebox.gatt`: the LE GATT database, turned into `build/bt/timebox_gatt.h` by `build.sh` (BTstack's `tool/compile_gatt.py`, `python3 -I`; no Database Hash characteristic, so no crypto package is needed).
* Changed: `bt/bt_hw.c` (the BD_ADDR of the next start, a hook after each process pass instead of the raw mode's poll, `bt_ring_put` for the shim, one process pass on demand for the shutdown, the IRQ 9 hold), `bt/bt_hci.c` (raw mode refused while the host runs, the other words and `bt_stop` go to the host, the ADV preset's LE address), `bt/bblib.h` (the ACL entry), `platform/flash.c` (the key region), `platform/platform.c` (`memcmp`, `strlen`, the main loop hook, BTstack's data copy), `platform/timebox.ld` (the sections below, heap floor 60 KiB), `app/store.c` and `app/settings.c` (settings version 3, the save rule), `app/voice.c` and `app/audiocmd.c` (no MP3 prompt while the radio is on), `app/clock.c` (long press, pixel, charge page), `drivers/power.c` (soft reset), `app/main.c` (boot, heartbeat), `check.py` (section 12, the constant scan).

### Facts the design rests on (checked before coding)

* **The ACL entry copies.** 0x24041E -> 0x247BEE -> 0x24AEDA -> `FUN_0024ae94` (`00253938.c` always returns 1, so the queue path is always taken) -> `FUN_002587c6`, which takes a BB pool buffer (`FUN_0028864c`) and `stub_memcpy`s the whole packet into it at +4 before it returns (`002587c6.c`; 0x24AE94 returns 7 when no buffer is free). So the transport passes BTstack's buffer straight in; no buffer pool of ours.
* **C library**: `memcpy`, `memmove`, `memset` were in `platform/platform.c` (the stage 1 `memcpy` thunk 0x200058 is BBLib2's, not ours); `memcmp` and `strlen` are new there. Division (`__aeabi_uidiv`), `__clzsi2`, the 64 bit multiply and the Thumb switch helpers come from libgcc as for the rest. `vsnprintf` is not linked (only BTstack helpers that `--gc-sections` drops use it); `abort` is ours (bt_port.c: radio off, soft reset; only `hci_init` calls it, when its first malloc fails). BTstack's asserts are compiled out (no `HAVE_ASSERT`).
* **RAM** (ARM sizes at link time): BTstack's `.bss` is 1,408 bytes, its initialised data 24 bytes (`log_level_enabled`, two CID allocators, two SDP search patterns, three SM / ATT fields); the port 860 bytes (receive buffer 396, key page cache 256, counters, the TLV state), the host about 180. `.bss` grew by 2,464 bytes; the heap is **63,144 bytes**, 1,704 above the new 60 KiB floor. The structures BTstack mallocs: `hci_stack_t` 716 bytes, `hci_connection_t` 1,056 (+16 for the tracking and heap headers), `l2cap_channel_t` 96, `l2cap_service_t` 16: about 3.5 KB with two links and SDP. The private heap is the plan's first value, **10,000 bytes**, until a hardware peak (step 2d, 2f) sets it.

### Layout

| Section | Where | What |
|---|---|---|
| `.bt_host` | 0x29D000.., 61,408 bytes | code of `bt_host.o`, `bt_port.o` and BTstack (`build/btstack/*.o`), Thumb, `-Os` |
| `.bt_host_ro` | after it, 7,936 bytes | their constants, the GATT table |
| `.bt_host_data` | RAM after `.flashram`, 24 bytes; stored after `.bt_host_ro` | BTstack's initialised data, copied at boot and again at every radio start |
| BTstack's `.bss` | the end of `.bss`, `__btbss_start`..`__btbss_end` | zeroed again at every radio start, so every `bt on` starts from scratch |

The empty flash between the stored RAM code and the BBLib2 data window (0x29C688..0x2C4A00 in this build) takes the host; it starts at **0x29D000, not at the plan's 0x29C680**: the stored RAM code already ends at 0x29C688 because the build id in `.ramdata` is longer with `-dirty` (and longer still in the `-nobt-wdttest` builds), so 0x29D000 leaves it 2.4 KB. 90,652 bytes stay free below 0x2C4A00; the image extent is unchanged (846,488 bytes, the BBLib2 window ends it). The linker asserts the order and the limits; `check.py` section 12 checks them again, that every BTstack, port and host function lies in `.bt_host`, that BTstack's entry points are linked, and that `host_start` calls them. The ordinary sections leave these objects out (`EXCLUDE_FILE`). BTstack is built Thumb `-Os` with its own sections and without `-Werror` (it has one unused function warning in `sm.c`); `bt_port.c` and `bt_host.c` with our full flags, as separate objects.

`check.py`'s constant scan (section 3) treats `.bt_host_ro` as data and words into `.bt_host_data` as RAM. It scans the literal pools and constant objects of `bt_port.o` and `bt_host.o` like ours but not BTstack's own input sections (found in the map): portable code with no address of this layout, whose pools are full of numbers in the PROG range (Thumb switch tables such as 0x002e002e, masks such as 0x00800000), as Helix's tables. The class of device 0x240414 lies in a BBLib2 range and is listed as a number (`gap_setup`).

### Transport and shim (plan 3.2, 3.3)

* **Commands** go to `bblib_hci_cmd`, one at a time from BTstack (BBLib2's queue has 2 slots). A send BBLib2 refuses (rc other than 0: 0x0c, 7, 0x12, 0xf1) is answered by the port with a Command Status of status rc, so BTstack gets its command credit back instead of waiting forever (a deviation from the plan's "return 1": `hci.c` takes the credit before the send and an error return gives it no answer); counted (`refused`), the first four logged.
* **Shim**: 0x1002 Read_Local_Supported_Commands is answered with a Command Complete, status 00 and a 64 byte bitmap with **only octet 14 bit 7 (Read_Buffer_Size) and octet 24 bit 6 (Write_LE_Host_Supported)**; 0x1003 Read_Local_Supported_Features with `3f ee 0d fa c8 1d 1b 81` (the phone's view of this controller: LE, SSP, no sniff). 0x041B Read_Remote_Supported_Features (added after the unit, 2026-11-13: BBLib2 answers it with 01 and never sends its Complete event, while BTstack authenticates a link only after that event) is answered with a Command Status 00 and then the Complete event with status 01 and no feature bits, so BTstack takes the remote features as unknown and goes on. None of the three reaches BBLib2. LE_Read_Remote_Features (0x2016, never answered by BBLib2) stays clear. Everything else passes through; non-zero statuses are counted and the last four kept (`@@BTNZ`).
* **Command slots** (added after the unit): BBLib2 keeps Create_Connection, Authentication_Requested, Set_Connection_Encryption and Disconnect in its 2 slot queue after their Command Status until their completion event (measured for Authentication_Requested; inferred for the rest) and then reports 0 free slots in the next Command Complete without ever raising the count again; BTstack honours the 0 and stalls (it never sent Set_Connection_Encryption after a successful authentication). The port tracks these held commands and, when one completes while BTstack was last told 0, hands BTstack right after that completion event a Command Complete for opcode 0x0000 with 1 free slot (the HCI specification's way of freeing slots); counted (`nops` in the port statistics), the first four logged.
* **Scan state** (added after the unit): BBLib2 refuses Write_Scan_Enable with 0x0D while a classic link is up (the stock host's "single connect"); BTstack ignores the status and never resends. `bt_host.c` writes the scan state BTstack holds again once after the last classic link went down (log line "scan state written again after the last classic link"). `BT CONNECT` turns page scan, inquiry scan and LE advertising off before it pages, as the stock host does, and back on with its result.
* **LE advertising** at the public address (BD_ADDR) with flags 1A (LE general discoverable, LE and BR/EDR at once), so a phone sees one dual mode `MyTimeBox-XXXX` (`TimeBox-Dev` until 2026-11-20) and pairs over BR/EDR (user decision A, 2026-11-13; the stored LE static address is not used).
* **ACL** goes to the ACL entry 0x24041E (copied, above): 0 sent; anything else returns 1 to BTstack (it logs and drops the packet) and puts a Number_Of_Completed_Packets for that handle into the ring: `hci.c` counted the packet against the controller's 8 buffers before the send and never gives that credit back after a failed one. (The made up Command Status of a refused command always reports 1 free slot; rc 7, both slots busy, should not occur: BTstack keeps one command in flight and follows BBLib2's count, the shim answers 0x1002 / 0x1003 / 0x041B itself, and the "1 free" after a held command comes only once that command has completed.)
* **Up**: cb10 keeps filling the stage 1 RX ring (2 KiB). A BTstack data source (polled) takes up to 8 packets per run loop pass into a buffer with 8 bytes of room in front (`HCI_INCOMING_PRE_BUFFER_SIZE` with classic) and hands them to BTstack; the shim's answers go into the same ring. On the way it counts Number_Of_Completed_Packets (`nocp`), follows the links (one log line per link up and down) and notices L2CAP echo responses.
* **Run loop**: BTstack's embedded run loop with `HAVE_EMBEDDED_TIME_MS` (`hal_time_ms` = `uptime_ms`), one pass (`bt_port_run`) per main loop pass (`platform_set_loop_hook`) and after each `bblib_process` pass (the 10 ms process timer's hook); never nested. `hal_cpu_enable_irqs_and_sleep` does not sleep (the main loop has its own WFI). Synchronous transport: `can_send_packet_now` is NULL, BTstack posts its "packet sent" itself.
* Config: `HCI_ACL_PAYLOAD_SIZE` 384, `HCI_OUTGOING_PRE_BUFFER_SIZE` 0, `HCI_RESET_RESEND_TIMEOUT_MS` 2000 (Reset takes 325 ms here), `ENABLE_CLASSIC`, `ENABLE_BLE`, `ENABLE_LE_PERIPHERAL`, `HAVE_MALLOC`, `NVM_NUM_LINK_KEYS` 4, `NVM_NUM_DEVICE_DB_ENTRIES` 4, `ENABLE_LOG_ERROR` only. **No `MAX_NR_*` pool sizes** (the plan lists them): with them `btstack_memory.c` takes static pools in `.bss` even with `HAVE_MALLOC`, against D4; the link limits are kept by the host instead (a classic connection filter: one classic link, no SCO; one LE link because the controller stops advertising while connected).

### Device behaviour (plan 3.4, 3.10)

* **Start**: at boot 5 s after `bt_host_boot` (after the boot page and the self tests) when the setting `bt` is on (default on, D5) and audio is idle (retried every 250 ms while a sound plays: the Reset pass blocks the main loop for about 321 ms); or `BT ON` (refused with `step=audio` while a sound plays). Order: key region opened, addresses read or generated and stored, BTstack heap (10,000 bytes), the stage 1 bring up (`bt_hw_init`) with the port's hook, then `hci_init` on our transport, the TLV (`btstack_tlv_set_instance`, the link key database, `le_device_db_tlv_configure`), `l2cap_init`, `sdp_init` (no records), `sm_init`, `att_server_init` (the GATT table), the GAP settings, `hci_power_control(HCI_POWER_ON)`. Done at `HCI_STATE_WORKING` (one log line, the `BT ON` reply), failed (and stopped) after 3 s. **The boot does not touch the key region at all**: with the setting off nothing reads or writes it; with it on, the start from the timer (5 s after `bt_host_boot`, so the main loop and the updater's UART poll are already running) opens it. A region that is damaged or cannot be read makes that start fail with `step=keys` (radio off, everything else runs), so a bad region can never stop the boot or the updater.
* **Identity**: `MyTimeBox-XXXX` (the last two bytes of the classic address, plan 14 D3; `TimeBox-Dev` until 2026-11-20), class of device 0x240414 (D6); BD_ADDR into the BBLib2 init block (BTstack reads it back with Read_BD_ADDR); the LE static address through `gap_random_address_set`.
* **Pairing**: SSP Just Works (NoInputNoOutput, authentication 0x04 general bonding without MITM, confirmations accepted automatically), bondable, security level 2; LE Security Manager NoInputNoOutput with bonding, Just Works requests confirmed. **Since plan 13 step 13.1 (D5) only in pairing mode**, classic and LE alike; outside it a new pairing is refused and a stored key or LE bond still works without pairing (section "Bluetooth stage 6", "Pairing mode gate").
* **Visibility**: always connectable; discoverable in pairing mode (120 s after the **clock key, code 0, held 6 s** (plan 12 D6; at 2 s the alarm menu opens, it closes again at 6 s), or `BT PAIR [s]`) and while no classic key is stored; LE connectable advertising (interval 0x0190, flags 06, complete name) while the radio is on (BTstack advertises again after an LE disconnect *(inferred from hci.c, not run)*). The press of the clock key still toggles the status page first.
* **Pixel** (column 15, row 7 of the clock face, the seconds bar colour; RAM only): dark radio off or starting, a 250 ms flash every 4 s radio on without a link, steady with a link, blinking at 1 Hz in pairing mode. Animation and text modes show none.
* **Addresses** (D8): at the first start (and `BT NEWADDR`, radio off) 64 ADC conversions, alternately the key ladder and the battery, each mixed in with the uptime microsecond at its completion, plus the three RTC registers, through splitmix64 (`bt_mix64`); BD_ADDR retried while its LAP is in 0x9E8B00..0x9E8B3F, its top bytes are 11:75:58 or all bits are equal; LE address top two bits 11, the rest neither all 0 nor all 1. Stored as TLV tags `BDAD`, `LEAD` (6 bytes each, least significant first). With `CTRL=own HOST=1` the 64 bit seed of that draw is 8 bytes of the random generator instead (plan 20 M8.0, "The random generator"); its saved seed is the tag `RSED`. From then on also the raw mode (`BT INIT`, the ADV preset) uses them; `bt/bt_addr.h` only until the region holds them.
* **Shutdown** (`BT OFF`, power off via `settings_flush`, update mode via `upd_before_update`, `power_soft_reset`, the charge page when the charger is unplugged): every link disconnected (`gap_disconnect`, reason 0x13), a local loop of process passes and run loop passes with `delay_ms(1)` (feeds the watchdog) for up to 500 ms until the Disconnection Complete events are in, `bt_hw_stop`, `hci_deinit`, `l2cap_deinit`, `sm_deinit`, `att_server_deinit`, `sdp_deinit`, `btstack_crypto_deinit`, `btstack_memory_deinit`, `btstack_run_loop_deinit`, the BTstack heap freed, erase ahead. A power off also cancels a pending boot start (no radio on the charge page unless `BT ON`).

### Key region (plan 3.5)

0xC18000..0xC1BFFF (all 0xFF in the golden dump, inside the range "Why the settings region is safe" argues no vendor code addresses), right below the settings store: bank 0 0xC18000, bank 1 0xC1A000, 8 KiB each. BTstack's TLV (`btstack_tlv_flash_bank.c`, alignment 4) appends entries and deletes by writing zeros over a tag. `flash.c` has its own two functions for it, refused outside it (and the store's refused inside it): `flash_keys_erase` (one sector, read back blank) and `flash_program_bytes` (any length at any offset: per 256 byte page a buffer of 0xFF with the new bytes, programmed, those bytes read back; a 1 over a 0 fails the read back). Reads go through a one page cache. **Erase ahead**: at every start (before the radio) and after every shutdown, the inactive bank is erased if it is not blank (at a shutdown not while a sound plays: then at the next start, as the settings save waits), so a bank switch during a link only writes; an erase with a link up is counted (`erasel`), it should stay 0. `BT FORGET` deletes every key and bond (zero writes only) and keeps the addresses (and deletes the last phone tags `LPHN` and `LPH2` of stage 5 D7 and the update host tag `UHST` of plan 11). The region is only written from the first radio start on (bank header and addresses): with the setting on, that is the first boot of this build (**approval needed at that install**, plan step 2a).

**Checks before the store opens** (`bt_port_keys_open`). BTstack's TLV iterator (`btstack_tlv_flash_bank.c` `tlv_iterator_fetch_next`) adds `align4(8 + len)` to the entry offset with the length from flash and no overflow check: a length of 0xFFFFFFF5..0xFFFFFFF8 gives a step of 0 (an endless loop at every open), slightly smaller ones jump back into a cycle. A power cut early in programming an entry header (bits only go from 1 to 0) can leave exactly such lengths. So before BTstack sees the region the port reads both bank headers (with `flash_read`, no cache), picks the bank BTstack would open (valid header; of two, the one whose epoch is one more), and walks its entries with every length checked against the room left in the bank. The store is **not opened** (logged `bt: key region not used: ...`, `BT ON` answers `step=keys`) when a header read fails, both banks claim the same epoch (BTstack would erase bank 0), an entry length runs past the bank, or a flash error happens while BTstack opens it. Damage in the other bank only is harmless (BTstack never walks it; the erase ahead clears it). A read failure is tried again at the next `BT ON`; damage stays refused until `BT ERASEKEYS` (or a reboot finds it again). A key write that fails its read back, an erase or a read that fails while the store is open marks the store broken: no further writes, the host stops from its 250 ms timer (not from inside the BTstack call), and `BT ON` answers `step=keys` until `BT ERASEKEYS`.

**Recovery** from a damaged region: `tbx.py bt off` (also with the host not running: it cancels a pending boot start and saves `bt=0`, so the next boots do not start the radio), then `tbx.py bt erasekeys` (radio off: all four sectors erased; every key, bond and both addresses are gone, phones must pair again), then `tbx.py bt on` (the start finds a blank region and generates new addresses, `bt=1` saved again).


### Flash and audio rules while the radio is on (plan 3.6, D4, D9)

| | radio off | radio on, no link | link up |
|---|---|---|---|
| flash reads | yes | yes | yes |
| settings save | yes | **yes (new)** | waits until the last link drops |
| key and bond writes | no | yes | yes (pairing) |
| key bank erase | erase ahead | erase ahead | counted (`erasel`) |
| MP3 voice prompts, MP3BENCH | yes | **no**: `@@PLAY err bt VOICE <n>`, `@@MP3BENCH err bt` | no |

Raw mode (`BT INIT`) keeps stage 1's rule (no settings save while the radio is on): it does not follow links. Key clicks, beeps and tones play as before.

### Command link (plan section 4)

| Host sends | Unit replies |
|---|---|
| `@@TBX BT ON` | (sets the setting `bt` to 1) when BTstack works: `@@BT on rc=1 ms=<total> hw=<bring up ms> host=<BTstack ms> heap=<BB heap peak>/<BTstack heap peak>`; failure: `@@BT on rc=0 step=<board\|pulse\|params\|ana\|heap\|init\|host\|audio\|raw\|keys\|entropy>` (radio off; `keys`: the key region is damaged, unreadable or failed, see "Key region"; `entropy`: `CTRL=own HOST=1`, the random generator has no seed after 5 s); `@@ERR bt on` if the host runs |
| `@@TBX BT OFF` | while the host runs (sets `bt` to 0): `@@BT off ms=<n> links=<links disconnected>`; with the host and raw mode off it still cancels a pending boot start and saves `bt=0`: `@@BT off ms=0 links=0`; raw mode: `@@BT off ms=<n>` as in stage 1 |
| `@@TBX BT STATUS` | `@@BTSTATUS state=<off\|raw\|starting\|on\|stopping> addr=<bd addr\|none> le=<le addr\|none> name=MyTimeBox-XXXX disc=<0\|1> pair=<s left> links=<n> keys=<classic>/<le> bank=<0\|1\|none> used=<bytes> erases=<n> erasel=<n> shim=<n> nz=<n> nocp=<n> acltx=<n> aclrx=<n> heap=<BB peak>/<BTstack peak> ring=<peak>/2048 drops=<n>`, then `@@BTLINK handle=<hex4> type=<classic\|le> peer=<addr> role=<central\|peripheral> enc=<0\|1>` per link and `@@BTNZ op=<hex4> status=<hex2>` per remembered non-zero status (at most 4) |
| `@@TBX BT PAIR [s]` | `@@BT pair s=<n>` (default 120, 1..3600); `@@ERR bt off`; `@@ERR args BT` |
| `@@TBX BT FORGET` | `@@BT forget keys=<classic>/<le>`; `@@ERR bt link` with a link up; `@@ERR bt keys` (region not usable) |
| `@@TBX BT FORGET <aa:bb:cc:dd:ee:ff>` | Deletes one peer's bond only (its classic key, its LE bonds with their CCCD values and BTV, and `LPHN`, `LPH2`, `UHST` when they name it): `@@BT forget peer=<addr> keys=<classic>/<le>` (0/0 if nothing was stored); `@@ERR bt link` only while a link of that peer is up (other links are fine); `@@ERR args BT` for a malformed address; `@@ERR bt keys`. Test: `host_bt.c` case 74 |
| `@@TBX BT IRQMASK <ms>` (5..400) | masks IRQ 9 for ms (BBLib2's own mask and unmask requests through cb11 id 0 held back, the main loop blocked as a flash busy wait would), then an L2CAP echo request on the classic link: `@@BT irqmask ms=<n> echo=<ok\|timeout> rtt=<ms> link=<up\|down> irq=<IRQ 9 runs during the mask> held=<requests held back>`; `@@ERR bt link` (no classic link), `@@ERR bt off`, `@@ERR bt busy` (a test running), `@@ERR args BT` |
| `@@TBX BT DISCONNECT` | `@@BT disconnect n=<n>` (also ends a `BT CONNECT` keep alive) |
| `@@TBX BT CONNECT [aa:bb:cc:dd:ee:ff]` | a classic link from the unit to that address or, without one, the last phone (stage 5 D7: the bonded phone last encrypted, else the one whose link key was stored last): HCI Create_Connection through BTstack, then security level 2 (authentication with the stored key, encryption); `@@BT connect rc=<hex2 status> peer=<addr> enc=<0\|1> ms=<n>` once encrypted (rc 00, enc 1) or failed (the HCI status; `ff`: no result within 20 s). The link is then kept up by an L2CAP echo every 5 s (BTstack drops a classic link without an L2CAP channel after 10 s idle) until `BT DISCONNECT` or 120 s (the 120 s start again while a flood runs or A2DP signalling is up on the link: music with the unit as master). `@@ERR bt off`, `@@ERR bt link` (a classic link is up), `@@ERR bt nokey` (no stored peer and no address), `@@ERR bt busy` (also while the reconnect of D7 pages), `@@ERR args BT` |
| `@@TBX BT CONNECT [aa:bb:cc:dd:ee:ff] [NOSWITCH] [HOLD] [SINK] [QUIET]` | test options (plan 20 M6.4): `NOSWITCH` sends Create_Connection with no role switch allowed, so the unit stays central even when the peer asks for the switch (the log says "the unit is central" or "peripheral" with the result, and any Role Change); `HOLD` opens an L2CAP channel to the peer's SDP once encrypted and keeps it (a Linux peer ends a link without a channel 2 s after its setup; log "SDP channel to hold the link: status <hex>"); `SINK` lets that peer, and only it while this connect runs, open one L2CAP channel to the test sink on PSM 0x1001 (MTU 672, no SDP record; registered at the first `SINK`, any other channel to it refused): each SDU is counted and dropped, its first 4 bytes a sequence number (little endian) whose gaps count as missing; a progress line every 10 s, and at the close `@@BT sink sdus= bytes= missing= ms=<first to last SDU> bps=<bytes a second> end=closed` (`tools/bench/l2flood.py` sends from the PC); `QUIET` keeps page scan and LE advertising off until the link ends (back with its end or `BT DISCONNECT`). Any other word: `@@ERR args BT` |
| `@@TBX BT ECHO <n> <size> [win]` | an L2CAP echo flood on `BT CONNECT`'s link (plan 20 M6.4): n (1..100000) echo requests of size bytes of zeros (0..668, one ACL buffer), win (1..4, default 1) out at once, each next one sent as soon as an answer comes (a Linux peer echoes the data, so both directions carry size bytes; BTstack answers with none). The keep alive pauses meanwhile and the 120 s window starts again after it. A progress line every 10 s; at the end `@@BT echo n= sent= ok= lost= size= win= ms= bps=<bytes a second each way> rtt_min= rtt_avg= rtt_max=<us, from the send to the main loop seeing the answer> over50= over100=<round trips above 50 and 100 ms> end=<done\|stopped\|link>` (an answer missing 5 s counts as lost). `@@TBX BT ECHO STOP` ends it (`@@ERR bt noecho` if none runs). `@@ERR bt nolink` (no encrypted `BT CONNECT` link), `@@ERR bt busy`, `@@ERR args BT` |
| `@@TBX BT NEWADDR` | (radio off) `@@BT newaddr addr=<bd addr> le=<le addr> keys=<deleted classic>/<le>`; `@@ERR bt on`; `@@ERR bt keys`; `@@ERR bt entropy` (`CTRL=own HOST=1`: the random generator has no seed after 5 s; nothing deleted) |
| `@@TBX BT ERASEKEYS` | (radio off) erases the whole key region (4 sectors) and closes the store: `@@BT erasekeys ok=<sectors erased, 4>`; keys, bonds and addresses are gone, the next start makes new addresses; `@@ERR bt on` |
| `@@TBX BT TRACE ON\|OFF` | `@@BT trace <on\|off>`; then one line per packet, at most 20 per second (drops counted): `bt: <tx\|rx> <cmd\|ev\|acl> <opcode, event code or handle> len <n> <first 8 bytes>` |
| `@@TBX BT INIT`, `CMD`, `PRESET` | as stage 1; `@@ERR bt host` while the host runs |

`BT STATS` and `BTDUMP` are unchanged. `@@TBX SETTINGS` shows `bt=<0|1>`; settings version 3 adds the byte (version 2 and 1 records still load, with `bt` on).

### Expected log (values *(inferred)* until step 2a)

```
flash: reads anywhere ... and 00c18000..00c1bfff (Bluetooth keys), erase path patch in place
bt: radio start in 5 s (setting bt on)
bt: new addresses <aa:bb:cc:dd:ee:ff>, LE <..> stored in the key region      (first start only)
bt: start (boot)
bt: BOARD bt trim 0x55, role 0                                                (stage 1 lines)
bt: init ok in <n> ms, trim 0x7655, heap 24000 + 2048 bytes
bt: host working in <n> ms (radio <n> ms, BTstack <n> ms), shim 2, non-zero statuses <n>, heaps <n>/24000 and <n>/10000, keys 0/0
hb: bt on, links 0, keys 0/0, irq9 <n> max <us> us, process max <us> us, heaps ..., ring drops 0, nocp 0, nz <n>
bt: classic link 000b up, peer <phone>, we are peripheral
bt: Just Works confirmation from <phone>, accepted
bt: pairing with <phone>: status 00
bt: link key (type 4) stored for <phone>; keys 1/0
bt: discoverable off (keys stored)
bt: key region bank 1 erased ahead (ok)                                       (only when it was not blank)
bt: off (power off) in <n> ms, 1 link(s) disconnected
```

`non-zero statuses` is expected to hold at least Read_Local_Name (0x0C14, 01 in step 2.0) and whatever else of BTstack's init list BBLib2 does not know; `BT STATUS` lists the last four.

### Budget

| What | Bytes |
|---|---|
| `.bt_host` + `.bt_host_ro` | 63,064 + 8,564 at 0x29D000; 90,652 left below 0x2C4A00 |
| `.text` + `.rodata` (BT=1) | +1,392 (bt_hw, bt_hci, flash.c, settings, the rest): they end at 0x22C2BC, **8,652 bytes left** below 0x22E488 |
| `.bss` (BT=1) | +2,520: BTstack 1,408, port about 870, host and stage 1 changes about 240 |
| heap (BT=1) | **63,088** (65,640 before), floor 61,440; BT=0 unchanged at 65,792 |
| global heap while the radio is on | 26,088 (BB heap and ring, stage 1) + 10,032 (BTstack heap with its header) = 36,120; with a tone's audio ring (8,200) about 18.8 KB stay free; an MP3 prompt (36,448 with its ring) would not fit, hence the refusal |

### Tests without hardware

`test/host_bt.c` (run by `check.sh`, evaluated by `test/check_bt_host.py`): the real BTstack with `bt_port.c`, `bt_host.c`, `bt_hw.c`, `bt_hci.c` and `flash.c` against the strict fake BBLib2 of `test/host_bblib.c` (the measured quirks of both probes) and a scripted phone and LE central, each boot a forked process on a shared simulated flash; **283 checks**. Cases 1 to 9 are plan 3.11; 10 to 14 start failures, the boot start, pairing mode, a second link and the IRQ mask test, key store capacity, erase ahead at the boot start (and no key region access before it), the 32 bit clock wrap, idle links. Case 15: each dangerous entry length (0xFFFFFFF5..0xFFFFFFF8, and a length whose step jumps back to the first entry) in the bank BTstack opens: the boot ends (an `alarm` turns a hang into a failed boot; with the check removed these boots hang), the radio stays off, `BT ON` gives `step=keys`, `BT ERASEKEYS` erases the region, then a clean start with new addresses; the same damage in the inactive bank only (start works, addresses kept, bank erased ahead); with `bt=0` no key region access at boot; a read failure while opening (`step=keys`, region unchanged, the next `BT ON` works); a key write failing its read back while running (store broken, host stopped from the timer, `step=keys` until `BT ERASEKEYS`). Case 16: `BT OFF` before the boot start (`@@BT off ms=0 links=0`, `bt=0`, no start, region untouched); the erase ahead held back while a sound plays and done at the next start; ten ACL refusals by BBLib2 each give the credit back (BTstack still has its 8 credits); `BT CONNECT` to the stored phone (Create_Connection, Authentication_Requested, the stored key, encryption; an echo every 5 s keeps the link 30 s and longer; the unit disconnects at 120 s; again with the address and ended by `BT DISCONNECT`; a peer that does not answer: `rc=ff` after 20 s; no stored phone: `@@ERR bt nokey`). Also: `test/host_store_units.c` (key region guard, settings version 3), `check_store.py`, `check.py` section 12, `test/check_tbx_bt.py` (`tools/tbx.py` against a fake unit, with `bt erasekeys` and `bt connect`).

### Hardware steps (plan section 5; install each build with `update.py`, approval at the time)

| Step | What | Pass |
|---|---|---|
| 2a | install; boot (**approval: the first write to the key region**, bank header and generated addresses); `tbx.py bt status` | addresses generated and stored, the same after a reboot; `host working` within 1.5 s of `bt: start`; no Reset resend; `shim=2`; `nz` only unsupported commands; heap peaks recorded; then display, keys, a tone at volume 2 to 3, `gettime`, `update.py --dry-run` (shutdown path), 10 minutes of heartbeats |
| 2b | the phone's Bluetooth settings; an LE scanner | `TimeBox-Dev` listed (no key yet, so discoverable); advertising seen |
| 2c | change the brightness with the radio on and no link, wait for the save (**approval**) | saved; radio still answers; the IRQ 9 gap and the flash busy time logged (`hb: irq off max`) |
| 2d | pair from the phone (**approval: first key write**) | Just Works, paired; `keys=1/0`, `used` grows, `erases=0`; `nocp` above 0 (the phone's SDP query); BB heap peak with a link recorded |
| 2e | reboot (power key off and on); tap the unit in the phone's settings, or (an Android phone without profiles to connect may open no link) `tbx.py bt connect` | Link_Key_Request answered from flash; encrypted (`rc=00 enc=1`); no pairing dialog |
| 2f | nRF Connect: connect, read the name, bond; reboot; connect again | name read; `keys=1/1`; encrypted again without pairing |
| 2g | `tbx.py bt connect` (the link stays up 120 s), then `tbx.py bt irqmask` 5, 20, 50, 100, 400 | per value echo ok and link up, `irq=0` during the mask, or the first value that breaks |
| 2h | link up and an animation for 2 minutes | link stays; ring drops 0 |
| 2i | power off, update dry run, charge page then unplug, each with a link up | the phone sees a disconnect each time; no watchdog reset; it reconnects after power on |
| 2j | `tbx.py bt forget`, forget on the phone, pair again | keys 0, then a new pairing works |
| soak | 10 minutes connected and idle, 10 minutes discoverable | drops 0, canaries ok, IRQ stack below 600, heaps stable |

### Assumptions and risks, Bluetooth stage 2 (most important first)

1. **Nothing has run on hardware.** The host tests run the real BTstack against a fake BBLib2 built from the probes; the real controller's answers to connection flows (commands marked "needs a phone" by `check_bt_host.py`, among them Create_Connection, Authentication_Requested and Read_Remote_Supported_Features for `bt connect`) are not measured yet.
2. **Number_Of_Completed_Packets** from BBLib2 is *(inferred)*; without them ACL stops after 8 packets (`nocp` in `BT STATUS`; the plan's fallback is one change, decided on step 2d).
3. **A refused command gets a made up Command Status** (status = BBLib2's rc). Expected rare (one command at a time from BTstack, 2 queue slots); a same opcode refusal (0x0c) followed by the real answer later could confuse BTstack's command count. A refused ACL packet gets a made up Number_Of_Completed_Packets.
4. **Flash busy time with the radio on** (plan R3): a key write is a page program per 256 bytes touched with IRQs off; a bank erase two sector erases. Measured in 2c before writes during a link.
5. **The private heap of 10,000 bytes** is an estimate (about 3.5 KB of structures with two links); `heap_fails` is counted, peaks in `BT STATUS`.
6. **LE advertising after an LE disconnect** is left to BTstack *(inferred)*.
7. **Entropy of the addresses** at the first start (plan R14): ADC noise and timing; compare both units' `bt status` once the second one runs this firmware; `bt newaddr` fixes a clash.
8. Heap margin 1,648 bytes above the 60 KiB floor; stage 4 recomputes the budget (plan 3.7).

## Bluetooth stage 3 (SBC and A2DP pipeline)

Stage 3 of `analysis/bt/00-plan.md` (option A: vendor controller as a black box, BTstack as the host later, **our own A2DP sink audio pipeline**), built and proven **without the radio**: SBC media frames come from canned clips in the image; stage 4 connects the real AVDTP media channel to the same entry (`a2dp_sink_media`). Design: `analysis/bt/04-a2dp-audio.md` section 4. Gate G2 (decode CPU and drift numbers) is read from `tbx.py sbcbench` and `sbcplay` on the unit. Observe first, as before: nothing new runs at boot; SBCBENCH makes no sound; SBCPLAY plays only when asked.

### Where the code is

* `drivers/sbcdec.c` (`sbcdec.h`): the SBC frame header (pure: sync, rate, blocks, mode, subbands, bitpool range per mode, A2DP's bitpool cap of 250, frame length) and the decode of exactly one frame to interleaved 16 bit stereo (mono copied to both channels) on the vendored decoder. The decoder is reset, its state cleared first, at the first frame and whenever rate, mode or subbands change.
* `drivers/a2dp.c` (`a2dp.h`): the sink, a `struct audio_source` (block 6 interface) fed from outside: RTP, the jitter queue, prefill, the rate controller, sample drop and insert, fades, the AVRCP volume mapping. Pure apart from the decoder, `mem_alloc` and `uptime_us` (decode times); runs unchanged on the host.
* `app/sbcplay.c`: the canned clips (`app/sbcclips.S` links `app/sbc/*.sbc` as `.rodata`), the fake media channel, the commands SBCBENCH, SBCPLAY, SCREENSLICE, LOOPGAP.
* `drivers/screen.c`: the display send, now sliced; `app/media.c`: the animation player waits for room in the send queue; `platform/loopgap.c`: main loop pass times; `app/main.c`: the heartbeat is quiet while SBCPLAY runs.
* `third_party/sbc-bluedroid/`: the decoder (Apache-2.0, BTstack v1.8.3 `3rd-party/bluedroid/decoder`), one local change (`UPSTREAM.md`).

### Data path

```
AVDTP media packet (stage 4: BTstack's media callback; stage 3: app/sbcplay.c), main context
  -> a2dp_sink_media: RTP version 2 (CSRCs, extension and padding skipped), sequence gaps
     counted (late or repeated packets dropped), SBC media payload header (frame count;
     fragmented frames refused), each frame's header checked (bitpool, length, rate)
  -> jitter queue: whole frames, 8 KiB (66 frames of 119 bytes = 191 ms at bitpool 53);
     full: the oldest frames dropped down to the target (overrun, counted)
  -> the player's fill (audio.c, on EV_AUDIO and every 2 ms):
       buffering: silence until the queue holds A2DP_TARGET_MS (70 ms) + half a packet
       playing:   frames decoded one at a time into a PCM buffer that keeps one request
                  plus 128 frames of lookahead; rate matching drops or inserts single
                  stereo samples; the samples go to the player's ring
  -> block 6: volume, 0 -> 1, the ring of 16 DMA blocks (46.4 ms at 44.1 kHz), the DAC
```

| Event | What the sink does |
|---|---|
| Start, and after an underrun | silence until the queue reaches 70 ms plus half the largest packet; the first decoded frame fades in over 128 samples; the level right after the first decodes, less (packet - frame) / 2 (the average of the saw tooth the packets make, since each packet brings several frames at once and each decode takes one), is the level held until the next start (at least 70 ms, at most A2DP_HOLD_MAX_MS = 140 ms: a higher start is trimmed down to 140 ms by the controller; until plan 20 M5.4 a start above 140 ms fell back to 70 ms, about five minutes of drops at the 500 ppm limit) |
| Queue runs dry while playing | the decoded PCM left (at least one block) fades out to 0, silence follows, underrun counted, back to the start rule (hysteresis: the full prefill) |
| Queue full | the oldest frames are dropped until the level is at 70 ms (overrun and frames counted); never blocks the caller |
| Frame does not decode (CRC of the scale factors, header) | the PCM not yet played fades out, the frame becomes silence of its length, the next frame fades in (counted) |
| Stream end (AVDTP suspend; SBCPLAY: the last packet) | the queue plays out, the last samples fade to 0, then `AUDIO_FILL_END`: the player's lead out and amplifier off as for any source |
| Frame of another rate | refused (the DAC runs at the configured rate; a new configuration means a new stream) |

### Rate matching

The DAC divider is exact for 44,100 and 48,000 Hz at the 120 MHz asic clock (block 6), but the phone's clock is its own: 100 ppm is 6 ms per minute. Option A of 04 section 4.3, in `a2dp.c`:

* **Level**: the jitter queue's, in microseconds of audio, measured after every decoded frame. The PCM lookahead and the player's ring are near constant and not part of it, so they cannot bias the controller.
* **Average**: first order, 1/512 per frame (about 1.5 s at 44.1 kHz).
* **PI controller**: error = average minus the held level; P = error / 100 us (10 ppm per ms), I = sum(error x dt) >> 34 (Ki = 5.8e-5 / s^2); output and integral limited to +-500 ppm. The level integrates the clock offset, so the loop is s^2 + Kp s + Ki: natural frequency 7.6 mrad/s, damping 0.66. A +100 ppm step moves the level by a few ms; the output settles at the offset within about 15 minutes, while the queue keeps 40 ms or more of margin all along.
* **Actuator**: acc += ppm per frame played; at +1,000,000 one stereo frame is dropped, at -1,000,000 one is inserted, each with a 32 frame crossfade (a time warp of 1/33 over 0.7 ms at 44.1 kHz; the largest step stays within the signal's own slope x (1 + 2/33): at 1 kHz 2929 against 2848 of the signal, 5392 for a plain drop). 100 ppm is 4.4 operations a second.
* **Phase 2** (not built): trimming the DAC divider live instead (04 experiment E5).

### AVRCP volume

`a2dp_avrcp_to_volume(v) = round(v x 100 / 127)` onto block 6's volume (0..100, linear between the 17 vendor steps of table 0x2A2040, so the gain is monotonic in v); `a2dp_volume_to_avrcp(vol) = round(vol x 127 / 100)` for the VolumeChanged notification. Volume to AVRCP to volume is exact for 0..100; AVRCP to volume to AVRCP is within 1. Stage 5 wires it to BTstack (section "Bluetooth stage 5").

### Main loop latency: sliced display sends

The old display send wrote a whole packet (up to 1,136 bytes, 49 ms at 230,400 baud) in one `hw_uart_write`, waited for its wire time and then for the GD32's 20 ms idle gap: one main loop pass blocked up to about 70 ms, more than the 46.4 ms the ring holds at 44.1 kHz (42.7 ms at 48 kHz). Now (`screen.c`):

* `screen_send_frame` / `screen_send_raw` / `screen_cmd` build the packet (the same bytes: AA, length, type, payload, BB, the zero padding) into a 1,280 byte queue and return.
* A one shot software timer writes the next slice of at most 128 bytes (one L2 buffer, which `hw_uart_write` starts at once when the UART is idle: about 5.6 ms of wire) when the previous slice is on the wire; after the last slice of a packet the 20 ms gap is a deadline, not a wait. Slices never span two packets, so the wire carries exactly the old byte stream (the wire test's stream is byte identical to the one before the change) and every packet still starts 20 ms after the previous one ended; inside a packet the GD32 sees pauses of up to about 1 ms (its parser has no byte timeout below 2 s, G2-link.md 4.3).
* A send to a full queue waits (counted); the animation player checks `screen_tx_room` first and retries 5 ms later, so it runs at the wire's pace as before. Power off flushes the queue and sends the black frame and command 5 with the old waits.
* `@@TBX SCREENSLICE 0` restores the blocking send (for comparing on the unit); `@@TBX LOOPGAP [RESET]` reports the longest main loop pass and how many took over 5, 10, 20 and 40 ms (every pass that did work is timed with `uptime_us`; WFI is not counted).

| Main loop, longest pass (host simulation on virtual time, animation with 1,064 byte packets every 100 ms, decode 1 ms per frame) | Blocking send | Sliced send |
|---|---|---|
| longest pass | 67,832 us | 2,006 us (two decodes at the start of the stream) |
| passes over 5 ms in 20 s | 240 | 0 |
| player ring underruns in 20 s of SBCPLAY | 1,006 | 0 |

UART0 log lines block too: `boot_print` starts at once when UART0 is idle, but each line waits for the previous one to leave at 87 us per character. The heartbeat (5 lines, about 600 characters every 5 s) would block about 50 ms; it is skipped while SBCPLAY runs. Stage 4 needs the trace ring of plan stage 1 for any logging during a stream.

### Canned clips and the fake media channel

Synthesized, periodic signals (no recorded material), encoded with ffmpeg's SBC encoder by `tools/make-sbc-clips.py`, one steady state period each (the second period's frames equal the third's byte for byte), so they loop seamlessly. ffmpeg codes 180 to 420 kbit/s as plain stereo and joins subbands only outside that range: joint stereo at bitpool 53 ("joint0") is made from stereo frames with an all zero join byte and a new CRC (a valid joint stereo frame with no joined subband, what the joint stereo framing and bit allocation need); `t441j26` has real joined subbands.

| Clip | Rate | Mode | Bitpool | Frames x bytes | Loop | Use |
|---|---|---|---|---|---|---|
| 0 `a441j53` | 44,100 | joint stereo (no joined subband) | 53 | 320 x 119 = 38,080 | 929 ms, A major arpeggio rising left, falling right | SBCPLAY default |
| 1 `t480j53` | 48,000 | joint stereo (no joined subband) | 53 | 32 x 119 = 3,808 | 85 ms, steady tones | 48 kHz |
| 2 `t441s32` | 44,100 | stereo | 32 | 32 x 76 = 2,432 | 93 ms, steady tones | low bitpool |
| 3 `t441j26` | 44,100 | joint stereo, every frame joins subbands | 26 | 32 x 65 = 2,080 | 93 ms, steady tones | the joint stereo path |

The fake channel (`app/sbcplay.c`) sends the clip as AVDTP media packets: RTP header (version 2, payload type 96, sequence, timestamp in samples, SSRC), the SBC media payload header and as many frames as fit a 672 byte MTU (5 of 119 bytes). Packet k is due when the frames before it have played on the sender's clock, the clip's rate x (1 + ppm 1e-6) on timer A (the DAC runs from the same crystal, so the sink sees ppm), plus a pseudo random delay of 0..jitter ms, never before the packet before it. A 1 ms software timer delivers what is due, at most 16 packets per run, as a host stack's process call would.

### Host commands (Bluetooth stage 3)

| Line | Reply |
|---|---|
| `@@TBX SBCBENCH [frames]` | decodes frames (1..10,000, default 200) of every clip without sound, each decode timed; refused while a sound plays. Per clip `@@SBCBENCH clip= rate= mode= bitpool= bytes= frames= errors= cold=<min>/<avg>/<max> warm=<min>/<avg>/<max> period=<us of audio per frame> load=<warm avg / period, %>` (us, the first 3 decodes cold), then `@@SBCBENCH ok clips= frames= asic=<Hz> ram= heap=`; `@@SBCBENCH err busy\|nomem`. The main loop is busy meanwhile (4 x frames x the decode time) |
| `@@TBX SBCPLAY [s [ppm [jitter_ms [clip]]]]` | 1..3,600 s (10), -1,000..1,000 ppm (0, + = sender fast), jitter 0..200 ms (10), clip 0..3 (0); `@@SBCPLAY ok clip= rate= s= ppm= jitter= per=<frames per packet> flen=<frame bytes>` at once (`@@SBCPLAY err busy\|start`, `@@SBCPLAY err noclip n= count=4`); when the stream has played out or was stopped (`AUDIO STOP`, another sound, update mode): two `@@SBCSTAT` lines (packets, lost, bad, fragmented, frames in, overruns, dropped; decoded, bad frames, starts, silence, samples, controller now / min / max in ppm, most frames queued, decode us cold max and warm min/avg/max, sink RAM and heap) and `@@SBCPLAY done end=<end-of-stream\|stopped\|...> underruns=<sink> plunderruns=<player ring> inserts= drops= qmin=<us> qmax=<us> gap=<longest main loop pass, us> gap5= gap10= gap20= gap40= passes=` (the loop timer is reset at the start) |
| `@@TBX SCREENSLICE <0\|1>` | `@@SCREENSLICE ok <0\|1> packets= writes= waits= timerfails= maxqueued=` |
| `@@TBX LOOPGAP [RESET]` | `@@LOOPGAP [reset ]max=<us> passes= over5= over10= over20= over40= sliced=` (RESET: then reset) |

`tools/tbx.py sbcbench [FRAMES]` (prints each clip and the gate G2 reading of clip 0), `tbx.py sbcplay [S [PPM]] [--jitter MS] [--clip N]` (waits for the done line, exit 1 on any underrun or an end other than end-of-stream), `tbx.py screenslice 0|1`, `tbx.py loopgap [reset]`.

### Budget

| What | Bytes | Notes |
|---|---|---|
| SBC decoder in the image | 10,279 | ARM, -O2, code and tables after `--gc-sections` |
| canned clips | 46,400 | `.rodata`, budget 64 KiB |
| our code (sink, glue, fake channel, commands, sliced send, loop timer) | about 7,800 | Thumb, -Os (7,801 bytes of growth besides the decoder and the clips) |
| `.text` + `.rodata` | +64,480 | they end at 0x2299C8; 19,136 bytes left below the fixed section at 0x22E488 (83,616 before) |
| image (`timebox.bin`) | 640,640 | unchanged in size (set by the fixed sections) |
| decoder state | 1,980 | context and `CODEC_DATA_WORDS(2, 27)`: subband samples of a frame and both channels' synthesis history |
| sink, heap while a stream is open | 12,752 / 12,760 | decoder 1,984 + jitter queue 8,192 + one frame 524 + PCM 2,052 (512 stereo frames and one for an insert); requested / with the heap header |
| fake channel packet (heap) | 672 / 680 | SBCPLAY only |
| player ring (block 6, heap) | 8,192 | while the DAC is open |
| SBCBENCH (heap) | 2,496 / 2,504 | decoder and one frame of PCM, during the bench |
| `.bss` | +656 | send queue (+143 over the old packet buffer), sink and fake channel state, loop timer |
| heap | 67,024 | was 67,672; while SBCPLAY runs about 21.6 KiB of it are in use |

Against the plan's budget (section 4.2: jitter queue 8,192, decoder state 2,500 to 4,000, PCM staging 512 to 1,024): the queue and the decoder are within it; the decoded PCM is 2,052 + 524 bytes, about 1.5 KiB over the staging line, for the lookahead that lets an underrun fade out and a drop or insert crossfade; it could shrink to two frames later.

### Gate G2 (plan stage 3)

* `tbx.py sbcbench` at the boot clock (written as 120 MHz; the core ran at 60 MHz, measured in stage 4a; 219 us warm at 240 MHz), clip 0 (44.1 kHz joint stereo bitpool 53, frame period 2,902 us): warm average **at most 20 % of the frame (580 us) passes**; up to 1,200 us (the plan's figure for a tuned decoder) means: optimise the synthesis or take the 240 MHz step of stage 4a, which is planned anyway; slower than 2,902 us fails. Above 25 % at 240 MHz with the radio running (stage 4), evaluate the hardware synthesis assist (04 section 3.3).
* `tbx.py sbcplay 600 100` with the display animating: no underrun (sink and player ring) in 10 minutes, the queue bounded, drops near 100 ppm x 44,100 x 600 s less what the level absorbed (about 2,700 in the simulation).
* Main loop: the longest pass during SBCPLAY well below the ring's 46 ms (the simulation: one or two decodes; the unit adds whatever else the loop runs).

### Tests without hardware (Bluetooth stage 3)

* `test/host_sbc.c` (212 checks): frame headers of every mode against hand worked lengths and the refusals; the decoder on the four clips (every frame, looped clips seamless: the second and third pass equal), damage (CRC, cut frame), a format change resetting the decoder to a clean state; RTP; the jitter queue against a model over 200,000 random operations and across the 32 bit wrap of its offsets; the rate controller in a queue model for 2 h at 0, +-50, +-100, +-300 ppm with 0, 20 and 40 ms of jitter (level bounded, the output settles at the offset within 5 ppm, the average level near the target and not growing); drop and insert at 100 Hz to 15 kHz (untouched outside the crossfade, one frame less or more, no step above the signal's); fades; the volume mapping; then **the sink end to end** with the real decoder on virtual time: bit exact output after the prefill, 10 minutes at +100 and -100 ppm with 20 ms of jitter (no underrun, overrun or loss; drops or inserts only in the expected direction; samples in = out + drops - inserts + held), at 0 ppm the start level held (2 operations in 60 s), a start with 100 ms queued held as it is and one with 174 ms held at the 140 ms cap (120 s each, no underrun or overrun), a 300 ms outage (one underrun, no step above the music's, recovery), a 400 ms burst ahead of time (overrun, back to the target, no underrun), a damaged frame and a lost packet, the stream end, 48 kHz and frames of another rate refused; the heap use of the sink equals the reported figure and close returns it.
* `test/check_sbc.py`: the decoder against **ffmpeg's SBC decoder** on 16 streams: stereo and joint stereo at bitpool 32 and 53, joint stereo with joined subbands (bitpool 26 and 22), mono bitpool 32, each at 44.1 and 48 kHz (synthesized source: a tone with harmonics left, low passed noise and a tone right), and the four clips. Thresholds: same length and no offset, largest difference at most 8 LSB, RMS difference at most 2 LSB, SNR at least 60 dB against ffmpeg. Result: **all 16 pass, 2,132,608 samples, largest difference 6 LSB, worst RMS 1.79 LSB, worst SNR 68.0 dB** (most streams 74 dB). Both decoders are fixed point with their own rounding (Bluedroid's synthesis window is 16 bit), so they are close but not sample exact; which one is nearer an exact decode was not checked. Skipped with a message without ffmpeg.
* `test/check_a2dp_sim.py`: `tools/tbx.py` against `test/host_a2dp.c` (the firmware's player, sink, fake channel, commands, sliced send and loop timer on **virtual time**: ten minutes take a few seconds; models of the DMA with its completion ISR, UART2 and UART0 with the chunk rule of `hw_uart_write`, a decode cost of 1 ms per frame, and an animation sending a 1,064 byte packet every 100 ms): `sbcbench 50`; **`sbcplay 600 100` with the animation: 0 underruns, 2,685 drops, 0 inserts, queue 63.9 to 95.8 ms, longest pass 2,006 us**; `sbcplay 600 -100 --jitter 40`: 0 underruns, 2,869 inserts, queue 43.5 to 104.5 ms; `sbcplay 60 50 --clip 1` (48 kHz); blocking sends (`screenslice 0`, `sbcplay 20 0`): 1,006 player underruns, longest pass 67,832 us; then 12,689 display packets intact on the wire, each 15 ms or more after the last, no UART2 write while it was busy, the largest step between two played samples no larger than the clips' own, no model rule broken, the heap empty at the end.
* `test/host_screen.c`: half the frames sliced through a fake timer (each write at most 128 bytes, after the previous one's wire time; every packet 15 ms after the last; the send returns at once), half blocking as before; `test/check_wire.py` parses the stream as before (it is byte identical to the stream before the change). `test/host_clock.c`: the new command lines and their limits.

### Hardware test plan, Bluetooth stage 3 (observe first)

Install with `tools/update.py`; copy the new `tools/tbx.py` to `~/divoom/tools/`; keep `python3 ~/divoom/tools/tbx.py log` running in a second terminal. Steps 1 and 2 make no sound. Start every sound at low volume.

1. **Boot and the loop timer.** The boot log and self tests as before. `tbx.py loopgap reset`, wait 30 s, `tbx.py loopgap`: the longest pass with the clock page (note it; heartbeat lines are in it). `tbx.py play MOVIE 0` (animation), `tbx.py loopgap reset`, 30 s, `tbx.py loopgap`: sliced sends, note `max` and `over5`. `tbx.py screenslice 0`, `loopgap reset`, 30 s, `loopgap`: blocking sends, expected `max` about 50 to 70 ms; `tbx.py screenslice 1`. The animation must look the same in both modes (the bytes are the same); report any torn or missing frames.
2. **Decoder benchmark (gate G2).** `tbx.py sbcbench`, then `tbx.py sbcbench 2000`. Record cold and warm for each clip and the G2 line for clip 0. Expected `errors=0`, `ram=2496 heap=2504`, `asic=120000000`. Warm average at most 580 us passes G2 at the boot clock (then thought to be 120 MHz; the core runs at 60 MHz before the stage 4a step); up to 1,200 us: plan the 240 MHz step (stage 4a) or optimise the synthesis; above 2,902 us: stop and report.
3. **First sound.** `tbx.py volume 10`, `tbx.py sbcplay 10`: an A major arpeggio looping about once a second, rising on the left and falling on the right, no clicks, no gaps; the result line `0 (sink) + 0 (player ring)` underruns, `end end-of-stream`; note `dec` (decode us while playing) and `gap`.
4. **Ten minutes with the display (gate G2).** `tbx.py play MOVIE 0`, then `tbx.py sbcplay 600 100` (+100 ppm, 10 ms jitter): 0 underruns, drops near 2,700 (about 4 a second, crossfaded: listen for any tick), inserts near 0, `qmin`/`qmax` (the simulation: 64 to 96 ms), `gap` and `gap5` (passes over 5 ms). Then `tbx.py sbcplay 600 -100 --jitter 40`: inserts instead.
5. **48 kHz and the other clips.** `tbx.py sbcplay 30 50 --clip 1` (48 kHz: the ring holds 42.7 ms), `--clip 2`, `--clip 3` (steady tones): no underrun. The lower tone on the left is 445 Hz in clip 1 (48 kHz) and 441 Hz in clip 2 (44.1 kHz): they must sound at the same pitch (a wrong DAC rate would put clip 1 about 9 % off).
6. **Underruns on purpose.** `tbx.py sbcplay 30 0 --jitter 200`: deliveries up to 200 ms late against a 70 ms queue: underruns are expected; listen: each must be a short fade to silence and a fade back in, never a click or a burst of noise. `tbx.py screenslice 0` and `tbx.py sbcplay 20 0` with the animation: player ring underruns (the old blocking send), then `screenslice 1`.
7. **Stop and update.** `tbx.py audio stop` during `sbcplay 60`: `@@SBCPLAY done end=stopped` at once, no click. `update.py --dry-run` during `sbcplay 60`: the stream stops before update mode (`amplifier off ... update mode`), the dry run works as before.

### Assumptions and risks, Bluetooth stage 3 (most important first)

1. **Decode time on the unit is not measured.** The decoder is the portable C one (16 x 32 bit multiplies, no DSP instructions used deliberately), running from the flash window; 04 estimated 60 to 100 kcycles per frame plus cache misses, about 0.5 to 1 ms at 120 MHz (17 to 34 % of a frame): G2 may well say "240 MHz" at 120 MHz. Step 2 measures it; the simulation assumed 1 ms.
2. **Main loop passes other than the display.** UART0 log lines (87 us per character once lines queue up), the 60 s RTC sync and key or settings lines still block; the heartbeat is quiet only during SBCPLAY. Stage 4 needs a log ring before streaming with the radio. The flash reads of the animation player (IRQs off up to about 1 ms per KiB) are unchanged.
3. **The GD32 and sliced packets.** The bytes and the idle gap after every packet are as before, but a packet now arrives in slices with pauses of up to about 1 ms; the GD32 firmware's parser has no byte timeout below 2 s (G2-link.md), so this is expected to be invisible. Step 1 compares both modes on the unit.
4. **Rate controller tuned on models.** The gains are from the queue model and the virtual time simulation with uniform jitter; real phones send in bursts (04 E4). The integral takes about 15 minutes to settle at 100 ppm; the P term keeps the level within a few ms meanwhile. A burst much longer than the 191 ms queue overruns (frames dropped, an audible jump).
5. **Bitpool above 53, fragmented frames, mono and dual channel streams** decode (tested against ffmpeg for mono; dual channel and 4 subbands only by header tests), but the sink refuses fragmented SBC frames (phones do not fragment SBC at a 672 byte MTU) and phase 1 has no concealment beyond silence between fades.
6. **Joint stereo clips have no joined subband at bitpool 53** (ffmpeg cannot make them); the joint stereo reconstruction is tested at bitpool 26 and 22 against ffmpeg. A phone's encoder joins subbands at bitpool 53.
7. **The decoder's reset does not clear its state** (found here): `sbcdec.c` clears it; any other user of the vendored decoder must too.

## Clock (BT stage 4a)

Plan: `analysis/bt/09-stage4-plan.md` 3.1, steps 4.0 to 4.2, D2, R1 to R3. Code: `platform/cpuclk.c` (RAM part in section `.clockram`), the `CLOCK` lines in `platform/cmdline.c` and `app/commands.c`, the boot call in `app/main.c`, the setting in `app/store.c` and `app/settings.c`, the skip key in `drivers/keys.c` (`keys_held_now`).

**Step 4.1 passed on the unit (2026-11-13, build 01e9514, `CLOCK 240` by command, radio off):** done in 4,036 us; 0x400004 0x0802000F -> **0x0800804F** (the host model's value); 0x400018 stayed **0x00000402** before and after (the [23:16] value written with each PLL step does not read back: write only or consumed by the hardware *(inferred)*); UART divisors 519 / 259 -> **1040 / 519**, the command link kept working; the measurement loop **60 MHz before, 240 MHz after**, from RAM and from the flash window alike: the core ran at the 60 MHz peripheral clock all along, not 120; tick 1000 Hz before and after; uptime against the host clock over 115 s: ratio 1.00000 (timers A and B do not follow divider A); tones at 22,050, 44,100 and 48,000 Hz exact, 0 underruns; `sbcbench` warm average 219 us per frame (817 before), 7.5 % of the frame; `update.py --dry-run` at 240 worked (slot CRC read 0.1 s instead of 0.4 s); the soft reboot after the updater's ABORT came back at 0x0802000F, 60 MHz: **any reboot returns to the boot clock**. The user approved D2: 240 from boot, now the default.

### What changes, what does not

The stock firmware's "240 MHz" is not a PLL change: stage 1 leaves the PLL at 240 MHz already (0x400004 = 0x0802000F: N 15, divider A 1, mode bit 15 clear). Stock `app_set_cpu_240mhz` 0x20D704 takes the PLL down to 180 MHz, sets mode bit 15 and divider A = 0, ramps the PLL back to 240 MHz in 12 MHz steps and rewrites the divisor of every open UART. The clock step copies that:

| | at boot (stage 1) | after the step |
|---|---|---|
| 0x400004 | 0x0802000F | 0x0800804F (measured, step 4.1) |
| PLL | 240 MHz | 240 MHz |
| `hw_clk_get_freq` 0x23EC88 (bit 15 set: PLL / (A + 1), clear: the peripheral clock) | 60 MHz (bit 15 clear) | 240 MHz |
| ARM core clock (measured, step 4.1) | **60 MHz** (the peripheral clock, as `hw_clk_get_freq` says; not 120) | **240 MHz** |
| peripheral clock (UART divisors) | 60 MHz | 120 MHz |
| asic clock, PLL / ([30:27] + 1) (DAC source, `AUD_SRC_HZ`) | 120 MHz | 120 MHz (unchanged: every PLL step writes [30:27] = 1) |
| UART0 divisor at 115200 | 519 (115,385 baud, +0.16 %) | 1040 (115,274 baud, +0.064 %) |
| UART2 divisor at 230400 (GD32) | 259 (230,769 baud, +0.16 %) | 519 (230,769 baud, +0.16 %) |
| 0x400018 [7:0] (flash clock divider) | as stage 1 set it | **never written** |
| 0x400018 [23:16] | 0 (0x400018 = 0x00000402 on the unit) | written with every PLL step, as `hw_pll_program` 0x80273C does: ceil(new PLL / flash clock) - 1, flash clock = PLL / ([7:0] + 1) at that moment (3 at the end for [7:0] = 2); reads back 0 (0x00000402 after the step) |
| timers A (uptime) and B (tick) | 1 MHz, 1000 Hz | unchanged (measured: ratio 1.00000 over 115 s, tick 1000 Hz) |

Not touched: the flash clock divider (`hw_clk_set_flash_div` 0x8026F8 is not called by the stock step either), the LDO, timers A and B (stock programmed them before its step and never again; step 4.1 showed they do not follow divider A), the DAC code (the asic clock stays 120 MHz). The stage 1 divisor formula truncates (`peripheral / baud - 1`); at 120 MHz UART2 gets 519 (230,769 baud), not the 521 the plan's R3 named.

### The sequence (RAM code, IRQs off)

`cpuclk_set_240` (flash) checks the state, copies the stage 1 UART open mask (byte 0x8039B1) and baud table (0x8039D4) to the stack, flushes the log, waits until every open UART's transmitter is idle (bit 19 of +4, at most 20 ms each, then 1 ms), sets CPSR I and 0x401000 = 0 and calls `clk_ram_switch_240` in RAM, which copies hw_clk_apply_freq 0x2892B6..0x28930E (the path stock takes from the boot state):

1. mode bit 15 off if set (FUN_0028917c(0), 0x2892CA);
2. `hw_pll_set_cpu_hz(180 MHz)` 0x23E400: 0x400018 [23:16] = d, then 0x400004 [5:0] = N 0, [30:27] = 1, [20:17] = 0, bit 12 set, wait for bit 12 to clear (`hw_pll_program` 0x80273C), then the UART divisors (FUN_002890a8 at 0x23E47E);
3. mode bit 15 on (FUN_0028917c(1), 0x2892E4);
4. FUN_0028910c(0, shift) (0x2892F8): [25:22] = 0, A = 0, [8:6] = shift (the register's, 0 counts as 1), bits 26 and 14 set, wait until both clear (0x289146..0x289150), the UART divisors;
5. FUN_00289460(240 MHz) (0x2892FE): `hw_pll_set_cpu_hz` for 180 (no change), 192, 204, 216, 228, 240 MHz, each followed by an empty loop of 5,000 iterations;
6. FUN_0028910c(0, 1) (0x289306).

The UART divisor rewrite (FUN_002890a8): for each UART in the open mask, [15:0] = peripheral Hz / baud - 1, the upper half kept and ORed with 0x30E00000 when that value is odd, else 0x30A00000 (the same flags `hw_uart_open` 0x802294 picks; the rewrite ORs, so it never clears bit 22; its meaning is not known). Left out on purpose: the stack probe 0x26EF18 and 0x26B4D0 (no effect with a non zero argument), the clock change callback 0x803A84 (stock PROG only).

Every busy wait ends after at most `CLK_POLL_MAX` (1,000,000) reads of 0x400004; if one does not end, the step stops there (no further write), IRQs come back, the log says which wait (1 = the 180 MHz PLL step, 2 = the first divider step, 3 to 7 = the ramp's PLL steps 192..240, 8 = the last divider step) and the reply is `@@ERR clock busy step=<n> pll=<hex8>`. The clock is then whatever that register state gives: power cycle.

The RAM code (`.clockram`, 936 bytes, after `.flashram`) has no division instruction call (its own shift and subtract division), no constant table and no flash or stage 1 address (check.py section 7b). It costs the heap the same 936 bytes. check.py also proves that every input section of `.clockram` comes from cpuclk.c's object and that nothing in it branches through a register (only `bx lr`). Not checked: pointers passed in from the flash side (the `struct clk_uarts` argument); it lives on the stack of `cpuclk_set_240`, in RAM, and must stay there.

### Commands

| Host sends | Unit replies |
|---|---|
| `@@TBX CLOCK` | `@@CLOCK pll=<hex8 0x400004> flash=<hex8 0x400018> u0=<UART0 divisor> u2=<UART2 divisor> cpu=<MHz RAM loop> xip=<MHz flash loop> tick=<Hz> boot=<120\|240>` |
| `@@TBX CLOCK 240` | the step, then the same line; already at 240 MHz: nothing changed, the same line (and a log line); `@@ERR clock busy step=<n> pll=<hex8>`; `@@ERR clock state pll=<hex8>` (0x400004 is not a state the copied stock path starts from); `@@ERR clock audio` (a sound plays: the asic clock moves to 90 MHz during the ramp); `@@ERR clock radio` (BT=1: the radio is on; step 4.1 ran with it off) |
| `@@TBX CLOCK 120` | `@@ERR clock 120`: stock has no way back to the boot state (`hw_clk_set_low` 0x23ED50 sets the PLL to 180 MHz and changes the flash divider, `hw_clk_request_min` 0x23ECF6 only raises; neither is called by stock). A power cycle returns to the boot clock |
| `@@TBX CLOCK BOOT 240\|120` | `@@CLOCK boot=<n>`: the setting `clock` (saved like any setting, used at the next boot). 240 only after the step worked since this boot (`CLOCK 240`, or the boot step itself), else `@@ERR clock boot`: the setting can only be put to 240 on a unit where the switch has just worked. 120 always |

`tools/tbx.py clock [240|120|boot N]` sends these.

### Measurement

`cpuclk_measure`: 0x400004, 0x400018, the UART0 and UART2 divisor fields (0 for a UART not in the stage 1 open mask: UART2 at boot, before `screen_power_on`; its block may be gated), the peripheral clock from 0x400004, and a fixed loop of 20,000 iterations of 30 `nop` (`mov r8, r8`), `subs` and `bne`: 32 Thumb instructions, **34 cycles per iteration** on the ARM926EJ-S when the loop runs from the cache (a taken branch costs 3 cycles), 680,000 cycles in all, once from RAM (`clk_ram_loop`) and once from the flash window (`clk_xip_loop`), each with CPSR I set, timed with timer A. MHz = 680,000 / us. Expected *(before step 4.1)*: cpu=120 at boot if the core ran at PLL / (A + 1), 60 if at the peripheral clock. **Measured in step 4.1: cpu=60 xip=60 at boot (11.3 ms with IRQs off each), cpu=240 xip=240 after the step (2.8 ms)**: the loop runs from the cache in both places, and the core follows `hw_clk_get_freq`. Then the tick: 50 timer B IRQs timed with timer A (`tick=1000` expected; 0 when the tick is polled).

### Boot

`app/main.c`: platform init, IRQs (tick preflight), settings, then `cpuclk_boot(clock_step_wanted())`: the step is wanted when the setting is 240 and the **play key** (BOARD key code 2, about 9 mV on the ladder) is not held at power on. The key scan does not run yet, so `keys_held_now` parses the BOARD key section and reads the ladder ADC directly (pin 0x36, six readings filtered as the scan does), twice 20 ms apart; both must give code 2. A skip logs `clock: play key held at power on (<mV> mV): the 240 MHz step is skipped this boot, the setting stays 240`. Not the clock key (code 0): the stock firmware enters the ROM mass boot when it is held at power on (notes 3.6.1), and that check may sit in stage 1. Then the measurement line `clock: at boot: ...`; with the setting at 240 the step and a second line `clock: after the switch: ...`; then `screen_power_on` opens UART2 (at the clock now set: `hw_uart_open` computes the divisor from 0x400004). The screen power on moved after the IRQ init and the settings for this (it was before them); the GD32 still gets its 1000 ms before the first packet (`screen_wait_ready`).

Settings version 4 adds the byte `clock` (120 or 240, anything else loads as the default); versions 3, 2 and 1 still load, with `clock` at its default. **The default is 240** (`SETTINGS_CLOCK_DEFAULT`, D2 after step 4.1): a unit with a stored version 4 record keeps its value, a fresh store or an older record gets 240 without any command (the `CLOCK BOOT` rule above applies to the command only).

After `cpuclk_boot` and after every `@@TBX CLOCK` measurement the critical section maximum (`critmax`, heartbeat and `@@DIAG`) is reset: the two loops hold IRQs off for up to 11 ms each on purpose (their times are in the measurement line), which would otherwise hide the figure step 4.2 compares.

### Recovery

* Any reset returns to the boot clock (60 MHz core): a power cycle, the watchdog, the updater's soft reboot (seen in step 4.1). Stage 1 never writes the PLL; this firmware writes it only on `CLOCK 240` or at boot with the setting at 240.
* **Hold the play key while pressing power**: the boot step is skipped for that boot (the setting stays 240). Then `tbx.py clock boot 120`, wait for the save (5 s without changes, at most one save per 30 s), reset.
* The command link and the updater work at both clocks (the divisors are rewritten; the updater's UART0 transmitter wait is bounded by time, 20 ms, not by a poll count that would shrink at 240 MHz).
* The setting can only be put to 240 by command on a unit where `CLOCK 240` (or the boot step) has just worked (`@@ERR clock boot` otherwise); the default 240 reaches only units whose store has no version 4 record yet.
* If the step itself stops at boot (`@@ERR clock busy`, a busy wait that stopped between a PLL write and its divisor rewrite), UART0 may be at the wrong baud: hold the play key at the next power on. If even that fails, a flashrom write in the socket (`tools/flash-socket.sh`).

### Tests without hardware (stage 4a)

* `test/host_cpuclk.c` (154 checks): the peripheral clock of five register values; the divisors of 115200 and 230400 at 60 and 120 MHz with the baud error (printed); the division routine against C; `hw_clk_div_calc`; the write sequence from 0x0802000F (31 writes) compared one by one with the stock order worked out by hand; mode bit 15 set at the start (cleared first); late busy bits (bit 14 after bit 26, bit 12 after 1000 reads); only UART2 open; each busy bit stuck, and bit 12 sticking at the ramp's 216 MHz step: the step stops after exactly 1,000,000 reads, writes nothing more and names the wait; the start state checks.
* `test/host_clock.c`: the `CLOCK` command lines and their limits.
* `test/host_store_units.c`: settings version 4, versions 3, 2 and 1 loading with `clock` 240 (the default), a stored 120 kept, out of range values; `test/check_store.py`: the stored default record is version 4 with 240.
* `check.py` section 7b: `.clockram` placement, functions only from cpuclk.c's object (map), immediate branches inside, no register branch but `bx lr`; section 3: no flash window or stage 1 address in it.
* `test/check_tbx_bt.py`: `tools/tbx.py clock` against a fake unit, with `@@ERR clock radio` and `@@ERR clock boot` (refused before a switch, accepted after).
* `test/host_cmd.c`, `test/host_store.c`: a model of the clock results so `CLOCK` lines answer in the tbx.py simulations.

### Assumptions and risks, stage 4a (most important first)

1. **The busy bits.** Bit 12 (PLL), 26 and 14 (dividers) cleared on the unit in step 4.1 (4,036 us for the whole step); if one never clears the step stops with `@@ERR clock busy` and the clock may be anywhere between the steps (R1).
2. **0x400018 [23:16]** is written as stock does with each PLL step and reads back 0; its meaning is not known *(inferred: a divider the hardware takes with the PLL change)*.
3. **Timers A and B** do not follow divider A (step 4.1, R2 closed).
4. **The loop's 34 cycles** assume the loop runs from the I cache with no wait states; RAM and flash gave the same figures (60, then 240) in step 4.1, so they hold.
5. **The skip key reading** at boot is the first ADC use after `power_init`; the ladder value with play held (about 9 mV) is from the block 4 key learning, not from a reading this early *(the log line shows the mV)*.
6. **Boot order.** The screen power on moved after the IRQ init and the settings read (about 0.2 s later); `screen_wait_ready` still waits for the full second.

## Bluetooth stage 4b (A2DP sink)

Plan: `analysis/bt/09-stage4-plan.md` 3.2 (approved 2026-11-13: D1 RAM, D3 display, D5 delay report, D6 tones, D4 test volume 10), facts F4 to F12, risks R4 to R10. The phone connects A2DP to the unit, sees it as a speaker and plays through the stage 3 pipeline (`drivers/a2dp.c`, `sbcdec.c`, `audio.c`) at the 240 MHz clock of stage 4a. No AVRCP here (the phone's volume slider and play keys: section "Bluetooth stage 5"). All of it is behind `#if BT`. **Nothing of this section has run on hardware.**

### Where the code is

* `bt/bt_host.c`: the A2DP sink: setup at every radio start (`a2dp_setup`), the configuration validator, the A2DP event handler, the media handler, stream start, end and stop, the display hold and its release from the 250 ms tick, `BT HOLD`, the `a2dp=` fields of `BT STATUS`, the `@@A2DP` line, the speaker mode summary line and the `hb: a2dp` line.
* `build.sh`, `check.sh`: BTstack's `classic/a2dp.c`, `a2dp_sink.c`, `avdtp.c`, `avdtp_acceptor.c`, `avdtp_initiator.c`, `avdtp_sink.c`, `avdtp_util.c` and `sdp_client.c` added to the BTstack group (still unmodified; `avdtp_source.c` is not needed: nothing of it is referenced after section GC). The host build of `test/host_bt.c` links the pipeline (`drivers/a2dp.c`, `sbcdec.c`, the SBC decoder) too.
* `drivers/a2dp.c`, `a2dp.h`: **`a2dp_sink_init` is now `a2dp_sink_setup`**: BTstack's `a2dp_sink_init(void)` has the same global name (the link would fail); callers `app/sbcplay.c` and `test/host_sbc.c` follow.
* `bt/bt.h`, `bt/bt_host.h`: the D1 sizes, the stage 4b constants and calls. `drivers/audio.c`, `audio.h`: the DMA completion gap (`dma_gap_us`). `app/media.c`, `app/app.h`: `media_hold`. `app/main.c`: speaker mode heartbeat. `app/audiocmd.c`: TONE and BEEP refused while streaming, the `@@A2DP` line. `app/sbcplay.c`: SBCPLAY busy while streaming. `app/commands.c`: `@@PLAY err streaming`.

### Design

* **Endpoint**: one SBC sink endpoint (`a2dp_sink_create_stream_endpoint`), capabilities `3F FF 02 35`: 44.1 and 48 kHz, every channel mode, every block length, 4 and 8 subbands, both allocations, bitpool 2 to 53. BTstack adds delay reporting to every sink endpoint (`a2dp_sink.c:106`). BTstack checks rate, mode, subbands and allocation against the capabilities (`avdtp_util.c:1139`); **our validator** (`a2dp_sink_register_media_config_validator`, BTstack v1.8.3 has it) refuses any rate but 44,100 and 48,000 (`NOT_SUPPORTED_SAMPLING_FREQUENCY`, 0xC4), a maximum bitpool above 53 (0xCE), a minimum below 2 or above the maximum (0xCC), and any codec but SBC; each refusal is logged and counted (`refused`).
* **SDP**: `a2dp_sink_create_sdp_record` into a static 128 byte buffer (89 bytes used): audio sink, AVDTP 1.3, A2DP 1.4, supported features 0x0002 (speaker), service name "Audio Sink", no provider name; `sdp_register_service`. Class of device unchanged (0x240414).
* **Order at the start**: after `gap_setup` (AVDTP registers its L2CAP service with the security level set there, level 2), before the HCI event handler: `a2dp_sink_init`, the packet handler, the media handler, the validator, the endpoint, the SDP record. **Shutdown** adds `a2dp_sink_deinit` and `sdp_client_deinit` before `sdp_deinit`; BTstack's heap (endpoint, connection, channels) goes with `btstack_memory_deinit` and the private heap as before.

| BTstack event | `a2dp=` | our pipeline |
|---|---|---|
| `SIGNALING_CONNECTION_ESTABLISHED` (status 0) | connected | the a2dp cid and the ACL handle remembered |
| `SIGNALING_MEDIA_CODEC_SBC_CONFIGURATION` | | rate, channel mode, maximum bitpool and our seid remembered, one log line |
| `STREAM_ESTABLISHED` (status 0) | open | |
| `STREAM_STARTED` | streaming | display held (D3); a sink still playing out the last stream stopped (`audio_stop`, its memory freed); `a2dp_sink_setup(&sink, "bt", rate)`, `audio_play_source` (refused: counted as `fails`, logged); one delay report (D5) |
| media packet (`a2dp_sink_register_media_handler`) | | `a2dp_sink_media` straight from the callback: the packet is BTstack's receive buffer, valid only during the call, the sink copies the frames into its queue; while no sink is open: counted (`nosink`) |
| `STREAM_SUSPENDED` | open | `a2dp_sink_end`: the queue plays out, then the source ends by itself |
| `STREAM_STOPPED`, `STREAM_RELEASED` | connected | `a2dp_sink_end` |
| `SIGNALING_CONNECTION_RELEASED` | off | `audio_stop` if our sink is open (lead out, the sink's memory freed at once) |
| `HCI_EVENT_DISCONNECTION_COMPLETE` of the A2DP link | off | the same |
| host down (`BT OFF`, power off, update mode, soft reset, the charge page, start timeout, key store failure) | off | the same, first thing in `host_down` (before the disconnect loop), and in the abort path of `host_stop` |

* **Delay report** (D5): `a2dp_sink_delay_report` right after the start, value A2DP_TARGET_MS plus the DAC ring (16 blocks of 128 frames) in 0.1 ms: **1164 (116.4 ms) at 44.1 kHz, 1126 at 48 kHz**. BTstack refuses it (`0x0C`, logged "not sent") when the phone did not configure delay reporting; nothing else needed. Once playback starts the sink knows the level it holds (`a2dp_sink_held_us`, 70 to 140 ms, section "Bluetooth stage 3"): when that moves the latency by more than 1 ms, the host tick sends a second report with the held level instead of the target (`bt: a2dp: delay report <ms> sent (00): level held <us> us`; AVDTP allows it while streaming). One try per held level; a refusal is logged and not repeated. Again after an underrun's restart if the new held level differs.
* **Display** (D3): `media_hold(1)` at the stream start stops animations and the scrolling text and frees the animation index (the clock face shows, no flash reads); mode and animation changes by key meanwhile only go to the settings; `@@TBX PLAY <file> <n>` is refused with `@@PLAY err streaming`. When the sink has closed, the 250 ms tick releases the hold **BT_A2DP_HOLD_MS = 5 s later** (not between two tracks, and the index build, about 240 ms of flash reads, never during a stream); a new stream within those 5 s keeps it. `@@TBX BT HOLD ON|OFF` is a **saved setting** (`music_anim` in the settings record, version 5; default ON, the clock face; saves wait while a radio link is up, so the value acts at once in RAM and reaches flash when the link is down or at power off). `OFF` leaves the display alone during streams and ends a hold at once when no stream plays (during a stream it takes effect after it); `ON` during a stream holds at once (it only frees memory). That is how step 4.4 measures an animation during a stream.
* **Tones and beeps** (D6): `@@TBX TONE` answers `@@TONE err streaming`, `@@TBX BEEP` `@@BEEP err streaming n=<n>` while our sink is open; key clicks are already skipped while audio is busy; `SBCPLAY` answers `@@SBCPLAY err busy`; MP3 prompts are refused with the radio on (stage 2).
* **Speaker mode logging** (F8): while our sink is open the 5 s heartbeat block is not printed (it waits for room in the 1 KiB log ring for tens of ms and the radio's receive ring fills meanwhile); every 30 s two lines instead (`a2dp: ...`, below: the sink, then the radio with both private heap peaks for D1 / R7); the block comes back with the first heartbeat after the stream (within 5 s), with an `hb: a2dp` line. The stream's own lines (start, end, summary at the end) are single lines.
* **Settings saves** wait while an A2DP stream plays (`app/settings.c`); until 2026-11-14 they waited while any link was up (stage 2 D9), which lost changes made with the phone connected (the radio setting after an install, plan 12 step 12.2), so a link without a stream no longer holds them back.
* **DMA completion gap** (R6, F10): `audio.c` keeps the longest time between two DMA completions in a row since the sound started (`dma_gap_us`, the `dmagap=` field and `dma gap` in the summary line). The next block starts from the completion IRQ, so this is the block period (2,902 us at 44.1 kHz, 2,667 at 48 kHz) plus the lateness of that IRQ (for example behind an IRQ 9 handler); the DAC still has the previous block in its L2 buffer, so a gap below about two block periods is not yet audible *(inferred)*.

### RAM (D1)

| What | Before | Now |
|---|---|---|
| BBLib2 private heap (`BT_HEAP_BYTES`) | 24,000 (peak 18,880 with a link) | **22,000** |
| radio receive ring (`BT_RING_BYTES`) | 2,048 (about 43 ms of media) | **4,096** (6 of the Pixel's 608 byte packets of 5 frames, about 87 ms) |
| BTstack private heap (`BT_HOST_HEAP_BYTES`) | 10,000 (peak 1,832 with a link) | **7,000** (6,000 until step 4.3 raised the ACL payload size; peak 4,000 streaming on the unit); **8,000 since stage 5** (D8, AVRCP) |
| ACL payload size (`HCI_ACL_PAYLOAD_SIZE`, `bt/btstack_config.h`) | 384 (L2CAP MTU 380) | **676** (MTU 672, as the stock firmware; step 4.3, below) |
| global heap while the radio is on | 36,120 | **33,168** (22,000 + 4,096 + 40 of headers, 7,000 + 32) |
| `.bss` (BT=1) | | **+1,680**: BTstack 1,148 (its A2DP endpoint discovery table 920), the sink 312, the SDP record 128, the stream state 56, the audio gap counters, the hold flag |
| `.bt_host_data` | 24 | 40 |
| heap (BT=1) | 69,032 (this build id) | **66,712**, floor 61,440 (5,272 above; 67,312 before the payload size change of step 4.3: the port's receive buffer and BTstack's packet buffers follow it); BT=0 71,728 |
| `.bt_host` + `.bt_host_ro` | 64,068 + 8,796 | **86,672 + 12,368** (+26,176), ending at 0x2B5308: **63,224 bytes left** below 0x2C4A00 |

**While a stream plays**: radio 33,168 + the sink 12,760 + the audio ring 8,200 = 54,128 of 66,712, so **about 12.6 KB stay free** (12,584 measured on the unit, step 4.3) (the animation index is freed by the hold). BTstack's heap peak (`BT STATUS` second number) is expected at about 3 KB with A2DP *(inferred: ARM sizes `avdtp_connection_t` 532 bytes, `avdtp_stream_endpoint_t` 324, two more `l2cap_channel_t` of 96 for signalling and media, an `l2cap_service_t` 16, with tracking and heap headers, on top of the 1,832 measured in stage 2)*; the BB heap peak with a streaming link is not known (R7: raise `BT_HEAP_BYTES` again if `heap=` comes near 22,000).

### Media packet size: L2CAP MTU 672 (step 4.3, 2026-11-13)

The first stream on the unit sounded echoey and crackly. `@@A2DP` showed no lost or bad packets but `badin` (frames refused) at exactly twice `packets`. A temporary log of the media packets showed why: the Pixel 8a (A2DP offload: the phone's Bluetooth chip encodes) put **5 SBC frames of bitpool 53 (608 bytes) in every media packet and cut it at our MTU of 380**: frames 0 to 2 arrived, frame 3 had 10 of its 119 bytes, frame 4 none, so 40 % of the audio was missing. The phone's own L2CAP header said 380 bytes: the cut is the phone's, nothing was lost on our side. The stock firmware offers **MTU 672 on every channel** (its phone snoop of 2026-11-12), where 608 bytes fit. `HCI_ACL_PAYLOAD_SIZE` is now 676, so BTstack offers 672 (`l2cap_max_mtu`); what we send is still split to BBLib2's 384 byte buffers. With it every packet arrives whole (608 bytes, 5 frames, `badin` 0) and the music sounds right (user). A phone that assumed more than 672 would still be cut; the sink then keeps the whole frames. `test/host_bt.c` case 26 sends the Pixel's packets and checks the MTU (it fails with the old size).

### Command link

| Host sends | Unit replies |
|---|---|
| `@@TBX BT STATUS` | as stage 2, with `a2dp=<off\|connected\|open\|streaming> rate=<Hz of the last configuration, 0: none> bitpool=<its maximum bitpool>` after `aclrx=` and before `heap=` (`name=` is still followed by `disc=`); `ring=<peak>/4096` |
| `@@TBX AUDIO` (and `STOP`, `DUMP`, `PA`) | before the `@@AUDIO` line (after `@@MP3`) one line of the Bluetooth stream's sink, current or last: `@@A2DP a2dp=<state> rate= bitpool= sink=<closed\|buffering\|playing> streams=<started> packets=<accepted> lost=<by RTP sequence> bad= frag= badin=<bad frames> overruns= dropped= underruns=<sink> level=<queue us now> qmin=<us> qmax=<us> ppm=<rate controller now> ppmmin= ppmmax= inserts= drops= dec=<average decode us> dmagap=<us> delay=<0.1 ms sent, 0: none> nosink=<packets without a sink> refused=<configurations>`; the player's own underruns stay in `@@AUDIO underruns=` |
| `@@TBX BT HOLD ON\|OFF` | `@@BT hold <on\|off>`; `@@ERR args BT` |
| `@@TBX TONE ...`, `@@TBX BEEP <n>` while streaming | `@@TONE err streaming`, `@@BEEP err streaming n=<n>` |
| `@@TBX PLAY <file> <n>` while held | `@@PLAY err streaming <file> <n>` (nothing changed) |
| `@@TBX SBCPLAY ...` while streaming | `@@SBCPLAY err busy` |

### Expected log (values *(inferred)* until step 4.3)

```
bt: init ok in <n> ms, trim 0x7655, heap 22000 + 4096 bytes
bt: host working in <n> ms (radio <n> ms, BTstack <n> ms), shim 2, non-zero statuses <n>, heaps <n>/22000 and <n>/6000, keys 1/0
bt: classic link 000b up, peer <phone>, we are peripheral
bt: a2dp: signalling connected (cid 1, handle 000b)
bt: a2dp: SBC configuration: 44100 Hz, joint, block length 16, subbands 8, allocation 1, bitpool 2..53
bt: a2dp: stream open
media: animation index freed (hold: Bluetooth audio)                          (anim mode only)
media: held (Bluetooth audio): the clock face shows
audio: play bt: 44100 Hz (set sr 44100), 2 channels, volume 10 (gain ...), lead in <n> blocks
bt: a2dp: stream 1 started: 44100 Hz, joint, bitpool 53; delay report 116.4 ms sent (00)
bt: a2dp: delay report <ms> sent (00): level held <us> us                     (held level more than 1 ms off the target)
a2dp: streaming 44100 Hz bp 53, pkts <n> lost 0 bad 0 frag 0, queue <us> min <us> us, under 0/<n> over 0, ppm <n>, dma gap <us> us     (every 30 s)
a2dp: radio ring peak <n> drops 0, irq9 max <us>, proc max <us> us; heaps bb <peak>/22000 host <peak>/6000 fails 0; irq stack <n>, heap free <n>
bt: a2dp: stream suspended                                                    (pause on the phone)
audio: source bt closed (end of stream): <n> blocks, <n> underruns
bt: a2dp: stream over (end-of-stream): packets <n> lost 0 bad 0 frag 0 badin 0, underruns 0 overruns 0, queue min <us> max <us> us, ppm <n>..<n>, inserts <n> drops <n>, decode avg <us> us
media: hold over, mode anim                                                   (5 s later)
media: animation index on the heap (6980 bytes, <n> animations) in <n> ms (hold over)
hb: a2dp open, 44100 Hz bitpool 53, streams 1, refused 0, player refused 0, packets without a sink <n>
bt: a2dp: signalling released                                                 (the phone disconnects audio)
```

The "under" pair is the sink's underruns (queue empty while playing) and the player's (DMA ring empty). The joint stereo and allocation figures are BTstack's numbering (mode 1 mono .. 4 joint, printed by name; allocation bitmap 1 loudness, 2 SNR).

### Tests without hardware

`check.sh` builds `test/host_bt.c` with the A2DP sink in every start: the existing 16 cases still pass with the new sizes (the fake phone opens no AVDTP channel, so nothing it sees changed apart from the SDP record now in the database and the L2CAP service for AVDTP). `test/check_bt_host.py` expects the three new `BT STATUS` fields in its field order; `test/check_bt_sim.py` (stage 1 command lines) expects the D1 sizes (`heap=22000`, `ring=.../4096`, the global heap in use). `host_bt.c` has small stand ins for `audio_play_source`, `audio_stop`, `audio_get_status`, `media_hold` and `mem_stats`; a scripted AVDTP source (discover, capabilities, configuration, open, start, 370 byte media packets, suspend, close, abort, link loss) against the real BTstack and pipeline is a separate test task (plan 3.3). `check.py` section 12 places the new BTstack code in `.bt_host`.

### Hardware steps (plan section 5; install with `update.py`, approval at the time; volume 10 per D4)

| Step | What | Look for |
|---|---|---|
| 4.3 | install; radio on; the Pixel (already bonded as `TimeBox-Dev`) connects; play music with the clock face on; `tbx.py volume 10` | the phone lists the unit as a speaker (media audio); `bt status`: `a2dp=streaming rate=44100 bitpool=53`, BTstack heap peak (about 3 KB) and BB heap peak against 22,000; the delay report line; then **10 minutes**: no audible dropout; the 30 s lines and `tbx.py audio` (`@@A2DP`): `underruns` 0 after the start, `lost` 0, `bad` 0, `frag` 0, ring `drops` 0, `qmin` well above 0, `ppm` within ±500, `dmagap` below 2 block periods (5.8 ms), IRQ stack below 600, `irq9 max`, `proc max` and heap free recorded |
| 4.4 | while streaming: `bt irqmask 100`; then pause the music, `BT HOLD OFF`, wait for `media: hold over` (5 s after the stream, the index is built), choose an animation (`tbx.py play gif <n>` or the keys), then play the music again for one minute with the animation running. `BT HOLD OFF` during a stream only takes effect after it: ending a hold builds the animation index (about 240 ms of flash reads), far longer than the DAC ring, and would put a dropout of the command's own into the measurement | the stream survives the mask (`qmin` and `underruns` recorded, link up); with the animation: dropouts by ear, `underruns`, `drops`, `dmagap`: decides whether D3's hold stays |
| 4.5 | on the phone: pause and play, skip tracks, disconnect audio, reconnect; on the unit during a stream: power off, `update.py --dry-run`, the charge page | `stream suspended` / `started` pairs, the hold over 5 s after a pause (not between tracks), no stuck DAC (`@@AUDIO state=` idle or hold after the end), no watchdog reset, heap free back to its idle value after each stream; after power on: who reconnects audio (the phone, or nothing until the user taps it) recorded |
| 4.6 | **1 hour** streaming with the display on (G3) | counters as in 4.3; rate controller within ±500 ppm; queue never empty (`underruns` 0) |

### Assumptions and risks, Bluetooth stage 4b (most important first)

1. **Partly tested on hardware** (step 4.3 with the Pixel 8a). Android's packet sizes against our MTU (F4, R4) turned out to matter: see "Media packet size" above; other phones may pack differently. The Pixel 8a accepts a sink without AVRCP (R9: it connected and streamed); BBLib2 with a streaming link showed no heap growth (18,696 of 22,000).
2. **BB heap at 22,000** (R7): its peak with a streaming link is not measured; `BT ON` fails at `bblib_init` or BBLib2 misbehaves if it runs out. Raise it back if the peak comes within about 1 KB.
3. **The main loop budget during a stream is the DAC ring, about 46 ms at 44.1 kHz and 43 ms at 48 kHz** (16 blocks of 128 frames, refilled only from the main loop, where the decoder also runs), not the 4 KiB receive ring (R5, about 87 ms, which only decides whether packets are lost for good: `drops`). Anything that blocks the main loop for longer underruns the player: a flash erase, an index build, a wait for the UART log. So while a stream plays the replies of `BT STATUS` and `AUDIO` (with the `@@A2DP` line) go out from the log ring without `log_flush` (about 32 ms of UART time for the AUDIO reply), the heartbeat block is replaced by two summary lines every 30 s, and `BT HOLD OFF` waits for the end of the stream. Remaining: a command reply while the log ring is nearly full waits for room.
4. **The DMA gap counter** measures completions, not the DMA start itself: a completion polled from the 2 ms timer (after a line 0 problem) shows larger gaps.
5. **Delay report** before the phone configured delay reporting is refused by BTstack and not retried.
6. **The hold is released by time** (5 s after the sink closed): a phone that pauses for more than 5 s between tracks gets one index build (240 ms) during the pause.
7. **Renamed `a2dp_sink_init`** to `a2dp_sink_setup` in our pipeline (a name clash with BTstack); analysis notes that name the old call refer to the same function.
8. **AVDTP Reconfigure** is not passed through the validator by BTstack (`avdtp_acceptor.c`, `AVDTP_SI_RECONFIGURE`): the configuration event is checked again in `a2dp_event`; one we cannot play (rate, bitpool) clears the rate so the next start is refused and logged (`fails`), with silence until the phone configures again. A malformed one (BTstack emits an empty event) is not seen at all. Android's SBC source does not reconfigure in practice.
9. **A sink closed from outside while the phone streams** (`AUDIO STOP`, a DMA stall `halt`, the player refusing the start) is not restarted: packets only count in `nosink` until the phone pauses and plays again (step 4.5 checks the normal paths).
10. **No idle timeout**: a phone that stops sending without a SUSPEND leaves the sink buffering silence (DAC and amplifier on, display held, tones refused) until the link or the stream ends. Android suspends after its audio standby.
11. **A stream start during `BT OFF`** (host_down's disconnect loop still runs BTstack) is ignored, and the sink is stopped again after the loop, so nothing can stay open after the radio is off.

## Bluetooth stage 5 (AVRCP: one volume, the keys control the music)

Plan: `analysis/bt/10-stage5-plan.md` (approved 2026-11-13 with every recommended option, D1 to D8, and D9 for the volume at connect), facts F1 to F15, risks R1 to R8. The first pass is plan section 3 without D7 and D6 (titles: not in stage 5); the second pass adds D7, the unit reconnecting the last phone at every radio start ("D7 reconnect" below). The phone and the unit share one volume, the phone's slider changes the loudness, the unit's plus and minus keys move the phone's slider, the play key pauses and plays the phone, the mode and animation keys skip tracks. **Nothing of this section has run on hardware.**

### Where the code is

* `bt/bt_host.c`, section "D7" (second pass): the reconnect at power on, `BT RECONNECT`, `recon=` ("D7 reconnect" below); `bt/bt_port.c`: the last phone tag `LPHN`.
* `bt/bt_host.c`, section "AVRCP (stage 5)": the two SDP records, the AVRCP connection (accept, open, release), the volume from the phone (D9 guard, echo guard), GetPlayStatus, the pass through queue and its timeout, the resend of a stranded CHANGED, the `avrcp=` `vol=` fields of `BT STATUS`, `BT AVRCP`, the `@@AVRCP` line, the `hb: avrcp` and 30 s `a2dp: avrcp` lines, the first bad input frame line; `bt_host_avrcp_up`, `_playing`, `_volume`, `_cmd` for the app (`bt/bt_host.h`). The deinit calls in `host_down` (F9).
* `app/volume.c` (new, built with BT=0 too): `volume_set(v, origin)`, the one entry point of the volume (origins phone, key, host, reset), used by AVRCP, the keys, `@@TBX VOLUME` (`app/audiocmd.c`) and the settings reset (`clock_settings_changed`).
* `drivers/hwlogic.c`, `drivers.h`: `key_action(code, type, held_ms, ctx)` (pure, host tested) returns what a key event does (`enum key_act`); `vol_key_step`; the key codes as `KEY_CODE_*`. `app/clock.c`: `on_key` does what `key_action` says; the volume overlay. `app/clockface.c`: `face_volume`. `app/media.c`: `media_pause`. `app/settings.c`: a quiet update (`why` NULL).
* `drivers/a2dp.c`, `a2dp.h`: the first bad input frame of each stream (`st.bad_in`, plan 3.6).
* `bt/bt_port.c`: `vsnprintf` for BTstack on the target (`btstack_util.c`'s snprintf helpers, which AVRCP uses; our formatter, no floating point).
* `build.sh`, `check.sh`: BTstack's `classic/avrcp.c`, `avrcp_controller.c`, `avrcp_target.c` in the BTstack group and in the host build of `test/host_bt.c` (still unmodified; no browsing, no cover art, `ENABLE_AVCTP_FRAGMENTATION` off); `app/volume.c` in the firmware and in `host_audio`, `host_bt`.
* `../tools/tbx.py`: `bt status` shows `AVRCP: <off|up>, volume <0..127> of 127`, `audio` decodes the `@@AVRCP` line, new `bt avrcp play|pause|next|prev`.

### Records and start (3.1)

* `avrcp_setup` right after `a2dp_setup` in `host_start` (after `gap_setup`: the L2CAP service of PSM 0x17 takes the security level set there): `avrcp_init`, `avrcp_controller_init`, `avrcp_target_init`, one event handler (`rc_event`) registered with all three (a missing one is a NULL call, BTstack's asserts are off), and the stock firmware's two records (F1) in static 128 byte buffers: target (0x110C) with supported features 0x0002 (category 2, amplifier), "AVRCP Target"; controller (0x110E, 0x110F) with 0x0001 (category 1, player), "AVRCP Controller"; no provider name; BTstack writes AVRCP 1.6 and AVCTP 1.4 (`avrcp.c:280, 292`).
* `host_down` calls `avrcp_target_deinit`, `avrcp_controller_deinit`, `avrcp_deinit` next to `a2dp_sink_deinit`: `avrcp_init` returns early while its static flag is set and only `avrcp_deinit` clears it (`avrcp.c:1127, 1251`), so without them the phone's AVRCP would be refused after any `BT OFF` / `ON` (F9). Our AVRCP state is cleared there too (the counters stay until the next boot).

### Connection (3.2, D1)

* The phone's connection is accepted (BTstack). If A2DP signalling is up and no AVRCP came within `BT_AVRCP_OPEN_MS` (3 s; the stock opens it after about 2 s), the unit calls `avrcp_connect` **once per A2DP connection** (an SDP query of the phone, then L2CAP PSM 0x17; a failure is logged, no retry). Glare is BTstack's (an incoming connection while ours is outgoing is declined and ours retried).
* On `CONNECTION_ESTABLISHED`: the target's event list (empty for every new connection, `avrcp_target.c:747`) gets volume changed (0x0D) only; `avrcp_target_adjust_absolute_volume(cid, our volume mapped)` so the phone's first INTERIM carries our volume; the controller registers playback status (0x01: BTstack asks the phone's capabilities first and registers again after each CHANGED).
* On `CONNECTION_RELEASED` or the link down: AVRCP off, a queued key dropped. A reopen after a press timeout is started from the next tick, never from the release event: BTstack frees the old connection only after that event, and `avrcp_connect` inside it answers COMMAND_DISALLOWED (`avrcp.c:1075-1077, 1173-1182`).
* A queued key waits while the controller is not idle (a registration, GetCapabilities): checked before calling BTstack, which logs an error line for each refused call (`avrcp_controller.c:789-791`). Until the phone has reported its play status, the play key pauses while our sink plays.

### One volume (3.3, D2, D9)

`volume_set(v, origin)` (`app/volume.c`): `audio_set_volume`; a **quiet** settings update (no settings line of about 200 characters: a slider drag sends dozens of changes a second, R2); one short line `volume: <v> (phone|key|host)` at most every `VOL_LOG_MS` (500 ms), the last value always logged by a one shot timer at the end of the window (none for the settings reset, which logs its own line); for every origin but the phone `bt_host_avrcp_volume` (the phone told: `avrcp_target_volume_changed`); the overlay hook (D5) except for the settings reset. Saves still wait while a link is up (`settings.c` `RADIO_BUSY`): the volume reaches flash when the link drops or at power off. The mapping is stage 3's: `a2dp_avrcp_to_volume(v) = (v x 100 + 63) / 127`, back `(vol x 127 + 50) / 100`.

| From | What happens |
|---|---|
| the phone: SetAbsoluteVolume v | BTstack stores v, calls us, then answers ACCEPTED with what it holds after our call (`avrcp_target.c:1438-1440`). Normally: `volume_set(a2dp_avrcp_to_volume(v), phone)`, ACCEPTED carries the phone's own value, no CHANGED back (as the stock, F3) |
| the phone, the first SetAbsoluteVolume within `BT_AVRCP_CONNECT_GUARD_MS` (2 s) of the connection (**D9**: the unit's volume wins at connect) | not applied: `avrcp_target_adjust_absolute_volume(cid, ours)`, so the ACCEPTED carries ours (with the SetAbsoluteVolume's own transaction label), and `rc.notify`: the next 250 ms tick, with the target idle, sends a CHANGED with ours if the phone registered for volume changes (counted in `notes=`). **Never send from inside a BTstack target callback**: L2CAP delivers CAN_SEND_NOW at once when an ACL slot is free (`l2cap.c:2909-2931`), so a CHANGED queued in the callback goes out before the ACCEPTED and leaves its own transaction label in `connection->transaction_id` (`avrcp_target.c:1458`), which the ACCEPTED then carries (`:558-566`; found in review 2026-11-13). One log line: `bt: avrcp: the phone's volume <v> of 127 at connect not applied, ours <n> (<m> of 127) kept`. No overlay |
| the phone, its first change after a volume it did not set (the app, `@@TBX VOLUME`, the settings, the boot) that lies between two key steps | **to the nearest key step** in the direction of the change, as a key press would (`volume_from_phone`, `vol_phone_step`): Android rounds our level to its own step first and then moves one step on, so from 41 the Pixel's minus key sends 46 of 127 (36), skipping 40. Unless the change goes more than `VOL_SNAP_MAX` (8, 4 dB) past that key step (a drag of the phone's slider: kept). When the value changes, `avrcp_target_adjust_absolute_volume(cid, ours)` and `rc.notify` as for D9, so the phone's slider moves to it. One log line: `volume: the phone's <v> after the fine <n> goes to the key step <k>` |
| the phone, a value within 1 of a volume we told it within `BT_AVRCP_ECHO_MS` (1 s) | an echo of our own CHANGED (the stock quirk of F3): ignored, `avrcp_target_adjust_absolute_volume(cid, ours)` so ACCEPTED carries ours without a CHANGED; counted (`echo=`) |
| a key, `@@TBX VOLUME`, the settings reset | the volume set, then `avrcp_target_volume_changed(cid, mapped)`: BTstack sends CHANGED at once if the phone registered, else stores it for the phone's next registration (F7) |

**A CHANGED queued behind a response** (checked in the source): when no ACL slot is free, or a response is pending (state `AVCTP_W2_SEND_RESPONSE`), the target sends the response first (`avrcp_target.c:1520-1555`) and builds a notification only when none is pending (`:1557`); after sending one packet it asks for no further CAN_SEND_NOW (`avrcp_request_next_avctp_segment`, `:1486, 1619`; `avrcp.c:1080-1098` delivers one event per request and clears `wait_to_send`), so **such a CHANGED would wait until something else asks**. The 250 ms tick of `bt_host.c` therefore asks again (`rc_kick`: the flag set, no request pending, the connection idle: `avrcp_request_can_send_now`), counted as `kicks=`. A key's CHANGED comes from the main loop, never from inside a BTstack callback.

**Key step** (plan 17; D2 had the 17 stock points round(i x 100 / 16)): 25 steps of 4 (0, 4, 8, .. 100), 2 dB each on the volume curve, as one phone step; plus goes to the next multiple of 4 strictly above the current volume, minus to the next strictly below (`vol_key_step`), clamped at 0 and 100, so the phone's slider keeps its own steps. The 25 steps are exactly the Pixel's media volume steps (25, `ro.config.media_vol_steps`) after both mappings. **Fine levels**: the app's slider sets any of the 101 levels (0.5 dB apart); from a level between two steps a key goes to the nearest step above or below, and so does the phone's first change (table above).

### Keys (3.4, D3, D4)

`key_action` (`drivers/hwlogic.c`) decides from the code, the event type, the time held and a context (AVRCP up, the phone's play status, the charge-off page); `on_key` (`app/clock.c`) does it. While AVRCP is up (D3: the phone connected for audio, playing or paused):

| Key (code) | Press | Long (2 s) | Repeat (every 250 ms after) | Short release |
|---|---|---|---|---|
| plus (3) | volume up one step | one step | one step | |
| minus (1) | volume down one step | one step | one step | |
| play (2) | | next clock colour (as today) | | pause if the phone reports playing, else play (pass through 0x46 / 0x44) |
| sun / animation (4) | | previous track (0x4C) | | next track (0x4B) |

D4 changed at step 5.3 (user, 2026-11-14): the plan put next track on the mode key (code 5), but this unit has no button there (notes, block 4: play 2, minus 1, clock 0, plus 3, sun 4, power 6). The sun key now does both: short next, held 2 s previous; its animation functions are back when AVRCP is down. Code 5 keeps the display modes (no AVRCP action).

The first repeat comes 250 ms after the long press, so a held key steps at the press, at 2 s and then four times a second, never twice at 2 s (`test/host_drv.c` runs the key state machine on its scan timeline). The clock key, the power key, every key while AVRCP is down and every key on the charge-off page are as before; key clicks too (a press, with the setting on; skipped while audio plays).

Pass through (`bt_host_avrcp_cmd`): one queued command, the latest key wins; it goes out when the controller is free (BTstack refuses another command, `COMMAND_DISALLOWED`, while one is pending: the tick tries again); BTstack sends the release after the press response (250 ms timeout on the release only). **A press without a response for `BT_AVRCP_PRESS_MS` (1 s) drops AVRCP and reopens it once** (once per A2DP connection; BTstack has no timeout there, F8, `avrcp_controller.c:745-774`), counted as `pttime=`.

### Target answers (3.5)

GetPlayStatus (BTstack passes it to us and does not answer, F7): `avrcp_target_play_status(cid, 0xFFFFFFFF, 0xFFFFFFFF, playing if our sink plays else paused)`. A pass through from the phone is answered by BTstack and logged (press only), no action.

### Volume overlay (D5)

Every volume change from a key, the phone or a host command (not the settings reset, not the D9 guard, not an echo) shows the volume for `VOL_OVERLAY_MS` (1.3 s, as the stock) after the last change, over whatever shows (the clock page, the status page, the boot page, the held clock face during music, or the running animation or text with `BT HOLD OFF`), then that again. The picture (`face_volume`, 16 x 16, from RAM only): the volume in the 3x5 font, white, centred on rows 2 to 6; a bar on rows 10 to 13 of (volume x 16 + 50) / 100 columns in the clock colour (the colour option, or the colour of the hour; white without a time), the rest dark grey. The first change draws at once (an `EV_FRAME`), later ones at most every 100 ms, else with the 4 Hz frame timer; the dedupe of `on_frame` sends nothing while the picture is unchanged. Meanwhile the animation player and the scrolling text send nothing (`media_pause`); afterwards the text goes on where it stood and the animation from the frame it reached, sent whole (the GD32's palette model is reset because the overlay frame replaced its palette).

### Status, counters and logging (3.6)

* `@@TBX BT STATUS`: `avrcp=<off|up> vol=<0..127>` right after `bitpool=` (`vol`: the phone's absolute volume as BTstack holds it while AVRCP is up, else ours mapped), then `recon=<off|paging|done|failed>` (D7, below) before `heap=`.
* `@@TBX AUDIO`: after `@@A2DP` one more line: `@@AVRCP avrcp=<off|up> vol= conns=<connections up> sets=<SetAbsoluteVolume from the phone> guard=<of them not applied at connect, D9> echo=<echoes ignored> keys=<our changes told to the phone: keys, host, reset> notes=<CHANGED queued for them> kicks=<stranded CHANGED sent on> queries=<GetPlayStatus answered> ptsent= ptok= ptfail= pttime=<pass through sent, accepted, failed or refused, without an answer for 1 s> play=<stopped|playing|paused|fwdseek|revseek|unknown>` (the phone's play status).
* Heartbeat `hb: avrcp ...` and, in speaker mode, a third 30 s line `a2dp: avrcp ...` with the same counters, once AVRCP has been up.
* `@@TBX BT AVRCP PLAY|PAUSE|NEXT|PREV` → `@@BT avrcp <play|pause|next|prev> rc=<hex>`: queued as a key would (00), 0c while AVRCP is down; for tests.
* **First bad input frame** (plan 3.6; a 6 hour run counted one `badin` without detail): the sink keeps the first one of each stream (`struct a2dp_bad_in`: RTP sequence, frames in the packet, the index of the bad one, packet length, the first 4 header bytes, parsed frame length and rate, reason `header` / `short` / `rate` / `queue`); the 250 ms tick of `bt_host.c` logs it once per stream, never from the media handler: `bt: a2dp: bad input frame (<why>): seq <n>, frame <i> of <n>, packet <n> bytes, header <4 bytes> (<n> bytes), length <n>, rate <Hz>`.

### RAM and code (3.7, D8)

| What | Stage 4b | Stage 5 |
|---|---|---|
| BTstack private heap (`BT_HOST_HEAP_BYTES`) | 7,000 (peak 4,000 streaming on the unit) | **8,000** (D8: AVRCP adds about 1 KB per link, F6) |
| heap (BT=1, `build.sh`'s `heap:` line) | 66,712 | **66,072**, floor 61,440 (4,632 above); BT=0 71,648 |
| `.bt_host` + `.bt_host_ro` | 86,672 + 12,368 | **102,724 + 14,104** (+17,788; `.bt_host_data` 48), stored up to 0x2B988C: **45,428 bytes left** below 0x2C4A00 |
| `.text` + `.rodata` (BT=1) | | end at 0x22D920: **2,920 bytes left** below the fixed section 0x22E488 (BT=0: 10,952) |
| BTstack `.bss` | | 3,000 bytes |
| global heap while the radio is on | 33,168 | 34,168 (the BTstack heap 1,000 more) |

**While a stream plays** about 1 KB less stays free than in stage 4b (about 11.6 KB *(inferred)*). BTstack's heap peak with AVRCP up is expected near 5,050 *(inferred, F6)*; `test/host_bt.c` reports it once its AVRCP peer exists (a separate test task; without it its peaks are unchanged: 3,792 with a link, 5,560 the most in the 20 on / off cycles). **The ordinary code region is nearly full** (2,920 bytes left below 0x22E488): more app code than this needs room made there, or a move of code into `.bt_host`.

### Tests without hardware

* `test/host_drv.c`: `key_action` for every key and event type with AVRCP up and down, playing or not, and on the charge-off page; a held plus key through the key state machine (steps at the press, 2 s, 2.25, 2.5, 2.75 s, brightness without AVRCP at the press and the repeats only); `vol_key_step` up and down from every volume (multiples of 4 since plan 17); `vol_phone_step` for every pair of volumes (the key step in the phone's direction, or the phone's own value past 4 dB).
* `test/host_sbc.c`: the first bad input frame's detail (other rate, cut short, bad header; only the first one kept; a new stream starts clean).
* `test/check_bt_host.py`: the new `BT STATUS` field order and the forms of `avrcp=` and `vol=`. `test/host_bt.c`: its scripted phone now answers an L2CAP Connection_Request from the unit with "PSM not supported" (the unit's own AVRCP connect after 3 s, D1, starts with an SDP query of the phone; unanswered, its channel and the AVRCP connections stayed on BTstack's heap and case 22's heap check failed). The AVRCP peer of the scripted phone and its cases (plan 3.8) are cases 27 to 35; D7's are 36 to 40 (below).
* `test/check_tbx_bt.py`: `bt status` with the AVRCP fields, `bt avrcp` (queued, AVRCP down, a bad word refused locally), the `@@AVRCP` line of `audio`.

### D7 reconnect (second pass, plan D7, R8, step 5.4)

**Why**: after a reboot (or `BT OFF` / `ON`) nothing reconnected the phone's audio: the Pixel does not page the unit, and a link from `bt connect` gets no profile from it (stage 4 step 4.5). The stock firmware pages the last phone after every start and the phone then opens its profiles.

**Stock evidence** (`analysis/bt/session/stock-bt-session-20261112-timed.log`, the unit's UART log, and the phone's HCI snoop `pixel9pro-btsnoop-20261112.log`; snoop time + 435.78 s = log time):

* The stock pages after boot, with the phone away: Create_Connection at 12.96 s, Connection Complete status 04 (page timeout, its page timeout 0x3E80 = 10.24 s) at 22.90 s, the next page 5 s later ("Start Delay Connect"), again and again for 2.5 min (about 68 % of the time paging, `analysis/bt/05-radio-power.md`). Page scan stays on: "write scan enable:3" before the page (434.53 s).
* The reconnect of 439.46 s: Connection Complete 00 at 440.42 s (0.95 s), then **"write scan enable:0", "single connect!"** (440.44 s), Authentication_Requested (440.48 s), encrypted at 440.87 s.
* **The phone opened everything itself**: SDP at 440.49 s, RFCOMM (HFP) at 441.18 s, **AVDTP signalling at 441.78 s (0.91 s after encryption)**, then Discover, Get_All_Capabilities, **Set_Configuration from the phone** (44.1 kHz joint, block length 16, 8 subbands, loudness, bitpool 2..53, delay reporting), Open (snoop 6.03 to 6.29 s). The stock opened **AVRCP itself at 443.75 s, 1.97 s after the signalling**.

**Design** (`bt/bt_host.c`, section "D7"; `bt/bt_port.c`):

* **When**: at every start that reaches the working state (boot and `BT ON`) with a classic key stored and no pairing mode; or `@@TBX BT RECONNECT`. Only with the setting auto connect on (plan 23, the default; section "Auto connect (plan 23)"): with it off neither runs. Not while `BT CONNECT` runs (and `BT CONNECT` answers `@@ERR bt busy` while the reconnect pages).
* **The last phone**: the bonded classic phone that last opened A2DP signalling (until plan 11: the one last encrypted; plan 11 F14: the PC, bonded for the update link, must never become the phone this pages). BTstack's link key store only knows the one stored last (its sequence number grows when a key is stored, not when it is used), so the port keeps its own tag **`LPHN`** (6 bytes, the address) in the key region: written when a classic device with a stored key opens A2DP signalling (from either side) and the tag names another phone (once per change of phone, never during a stream), deleted by `BT FORGET` / `BT NEWADDR`; the settings record is not touched. Without the tag, or when its phone has no key any more, the phone whose key was stored last (as before); with one key, that one. **Never the update host** (plan 11 R8, section "Bluetooth update"): when `LPHN` changes, the one it replaces is kept as **`LPH2`**, so the phone before can come back if the new one turns out to be the update host; the update host is skipped by both rules, and `recon_start` refuses to page it. `BT CONNECT` without an address uses the same phone.
* **Paging**: page timeout **0x2000 (5.12 s)** written at every start (`gap_set_page_timeout`; also `BT CONNECT`'s, which was BTstack's 15.36 s); the first page **1 s** after the start, then a page after each result with **2.5 s** of page scan alone between them; a page starts only if it can end within **30 s** of the start: pages at about 1.15, 8.9, 16.65 and 24.4 s (the 250 ms tick adds to each wait), the last ending at 29.5 s. Page scan and LE advertising stay on while paging (as the stock), so the phone can connect to us at any time. After 30 s: "no answer", `recon=failed`, nothing else changes; a page still under way then is cancelled (Create_Connection_Cancel, as the stock), its result or 3 s end it.
* **The phone connects first** (its Connection Request during the paging): paging stops, a page under way is cancelled, its link is used as any of the phone's (`recon=done`); the unit does not open A2DP on a link the phone made (a phone that pages us opens its profiles; no glare). Another device connecting first stops the paging too (`recon=off`).
* **Our page answered**: Write_Scan_Enable(0) and advertising off ("single connect", as the stock between Connection Complete and Authentication_Requested; `BT CONNECT`'s H1 rule, but after the page instead of before it). **BBLib2 refuses Write_Scan_Enable with 0x0D while a classic link is up** (stage 2, and the fake does the same), so in fact only advertising goes off and page scan stays on; whether that matters for the authentication (H1) is for step 5.4 to read from the trace. Then from the next tick security level 2 (the stored key, encryption); advertising back with the result (the rescan of stage 2 writes the scan state again after the link). A failed authentication or encryption, none within 20 s, or the link down before encryption: the link dropped where it is still up, and then **one more window of pages** or `recon=failed` (below).
* **Trying again** (plan 11 step 5.3 on unit 1: the first page after a reboot met the phone while its Bluetooth was still starting; the page was answered, the link was not encrypted within 20 s and D7 gave up, while a `BT OFF` / `ON` a minute later reconnected at once): when a link our page made fails before encryption for a reason other than the key, D7 pages again for a fresh 30 s (the first page 2.5 s after that decision, and not while the old link is still up), **once per start** (`recon_start` resets it). **The Disconnect can wait**: BBLib2 keeps Authentication_Requested in its 2 slot queue until its result (measured 2026-11-13) and Write_Scan_Enable(0) of the single connect takes the other credit, so with a phone that never answers the authentication our Disconnect goes out only when the controller ends it (in the fake: Authentication Complete 22 after the 30 s LMP response timeout, *(inferred)* for BBLib2); until then the link stays up and no page goes out. A link with no data from the phone is dropped by BTstack itself 10 s after it came up (`link down before encryption (16)`, also retried). Retried: `not encrypted in time` (no Encryption Change within 20 s), `link down before encryption` with any reason but 05 or 06, `not encrypted` (Encryption Change with a status other than 05 or 06, or encryption off). Not retried (`recon=failed`): `the stored key failed` (Authentication Complete with any error: the phone forgot the bond), and the two failures above with status or reason **05** (Authentication Failure) or **06** (PIN or Key Missing). `recon=` shows `paging` during the second window, `failed` if it ends without a link. A page answered after the reconnect was stopped (pairing mode, `BT DISCONNECT`, `BT FORGET`) is not adopted: that link is dropped and logged.
* **A page refused at once** (a non-zero Command Status for Create_Connection, from BBLib2 or the port's own for a refused send) gets no Connection Complete in BTstack (`hci.c:3599-3625`): logged (`page <n> refused (<status>)`), the next page after the usual 2.5 s.
* **Command slots during a page** (`bt/bt_port.c`): BBLib2 keeps Create_Connection in its 2 slot queue until its result (stage 2, *(inferred)*), and the port hands BTstack a "1 free" Command Complete when such a held command completes while BTstack was told 0. With page scan on during a page, a device can connect to us meanwhile; the Connection Complete of that Accept is not the page's end. So the port now remembers the paged address and the last ACL Connection Request, and frees a held Create_Connection only on a Connection Complete for the paged address that is not the Accept's (the page's own result: success, 04, 02 after a cancel, 0x0B after a collision); a failed Command Status still frees it. Before, the Accept's Connection Complete freed it, the page's later result found nothing, and BTstack could stay at 0 credits for good (case 41 reproduces that with the old rule: 9 failures). While such a page goes on, BTstack can wait for a slot until the page ends (case 41: up to the 5.12 s page timeout before the phone's link is encrypted).
* **Who opens A2DP**: the stock's phone opened AVDTP 0.91 s after encryption and configured the stream, but the Pixel opened nothing on a link the unit made (step 4.5). So the unit waits **`BT_RECON_A2DP_MS` = 2 s** after encryption (the stock phone's 0.91 s plus margin; any signalling from the phone meanwhile is used, logged "A2DP opened by the phone") and then opens it with BTstack's `a2dp_sink_establish_stream`: SDP query for the phone's A2DP source, signalling channel, Discover, Get_All_Capabilities, **Set_Configuration by the unit**, Open, media channel. Signalling alone is not available without changing BTstack: its sink starts the same discovery and configuration by itself 200 ms after any signalling channel on which the phone is silent (`a2dp.c:336-341`, `A2DP_SET_CONFIG_DELAY_MS`). BTstack chooses the configuration within both endpoints: **44.1 kHz preferred** (`avdtp_set_preferred_sampling_frequency`, as the phone chose itself; else the highest common rate, 48 kHz), the channel mode, block length, subbands and allocation it prefers, bitpool 2..53 within the phone's. That is exactly the stock phone's configuration. BTstack v1.8.3 would leave **delay reporting** out of its own configuration (it picks the configuration at the SBC capability event, before the delay reporting one: `avdtp_util.c:1077-1105`, `a2dp.c:491, 677`), so `a2dp_event` asks for it on our endpoint at that event; the delay report of D5 then goes out at the stream start as before. **No stream starts by itself**: the unit never sends Start; the phone's player does. The validator is not asked for a configuration the unit made (it only checks the phone's), the rate check at the stream start still applies; MTU 672 and everything of stage 4 are unchanged.
* **AVRCP**: the existing D1 rule (the unit opens it 3 s after A2DP signalling if the phone has not; the stock did so after 2 s), D9 (our volume kept at connect) as before.
* **A lost link**: plan 23's search (section "Auto connect (plan 23)"). Plan 20 M6.1 (`m6-plan.md` 9, the user's choice 2026-11-16) had our controller's branch page the last phone for 30 s after an encrypted link dropped with 0x08 or 0x22 (`recon_lost`); the merge of main with plan 23 (2026-11-18) replaced it with the search, the behaviour the user chose for the product, on both controllers.
* **Log** (short lines, none while streaming): `bt: reconnect: paging <addr> for 30 s (radio start|host command)`, `page <n>: no answer (<status>)`, `page <n> answered, link up after <ms> ms`, `link encrypted after <ms> ms`, `A2DP opened by the phone` or `no A2DP from the phone in 2000 ms, the unit opens it (<rc>)`, `the phone connected first, paging stopped`, `no answer in 30 s (<n> pages); the phone can still connect`, `stopped (pairing mode|BT DISCONNECT)`, `<the stored key failed|not encrypted|not encrypted in time> (<status>), link dropped`, `link down before encryption (<reason>)`, `trying again for 30 s (<why>)`.
* **Stops**: pairing mode (long press or `BT PAIR`), `BT DISCONNECT` and `BT FORGET` stop the paging (a page under way is cancelled); `BT OFF`, power off and the other shutdowns end it, the next start runs it again. No page goes out between another device's Connection Request and its Connection Complete. `BT CONNECT` and `BT RECONNECT` count as busy while a page of ours has no result yet.

| Host sends | Unit replies |
|---|---|
| `@@TBX BT RECONNECT` | `@@BT reconnect rc=<hex>`: 00 started (as at a start: the first page 1 s later, 30 s in all), 02 no stored phone, 0c not now (radio off, a classic link up, paging already, pairing mode, `BT CONNECT` running, auto connect off) |
| `@@TBX BT STATUS` | `recon=<off\|paging\|search\|done\|failed>` after `vol=`: off (not run since the start, no key, or stopped), paging, search (plan 23: the search after a drop), done (a link with the phone, from either side), failed (no answer in 30 s or 10 minutes, or the stored key failed) |

`../tools/tbx.py`: `bt reconnect`; `bt status` shows `reconnect at power on: <state>`.

**RAM and code**: `.bss` +112 bytes (the reconnect state, the endpoint pointer, the port's paged addresses): heap **65,960** (BT=0 71,648 unchanged); `.bt_host` + `.bt_host_ro` **105,212 + 14,892** (+3,196), **42,152 bytes left** below 0x2C4A00; `.text` + `.rodata` (BT=1) 2,856 bytes left below 0x22E488 (unchanged but for the build id). BTstack's heap during a page: one `hci_connection_t` (1,056 bytes), freed with the page's result.

**Tests** (`test/host_bt.c`, cases 36 to 40, on a flash with the phone paired in the boot before): the scripted phone answers the unit's pages after 0.6 s, or is away (the fake reports page timeout 04 after the page timeout the unit wrote), or connects itself; with `ph.accept_av` it also serves an A2DP source SDP record and plays the AVDTP acceptor (one SBC source endpoint with delay reporting). **36**: one page 1 s after the start, page scan on while paging, Write_Scan_Enable(0) between Connection Complete and Authentication_Requested refused with 0x0D (page scan stays 2), the stored key, no A2DP from the unit for 1.8 s, then SDP, both channels, Discover, capabilities, Set_Configuration (44.1 kHz, bitpool 2..53), Open, no Start, `a2dp=open`; AVRCP by D1; D9 keeps our volume; the phone starts the stream: packets, 0 lost, 0 underruns, delay report sent. **37**: away: 4 pages at 1.15, 8.9, 16.65, 24.4 s, each 5.12 s with 2.5 s (plus the tick) between, the give up, `recon=failed`, page scan still 2, no page in the next 30 s; the phone then connects itself (the unit opens no A2DP); `BT RECONNECT` refused with a link up, started without, refused while paging; `BT PAIR` stops it. **38**: the phone connects while a page is under way: accepted, one link, Create_Connection_Cancel, no more pages in 35 s, no A2DP of the unit's. **39**: three `BT OFF` / `ON` rounds, each pages and reconnects; `BT OFF` while paging, `ON`: pages again; the global heap back. **40**: no key: no page, `recon=off`, `BT RECONNECT` rc 0c (radio off) and 02; phone A paired, then phone B (stored last), then A connects again: the next start pages A. **41** (corners, review 2026-11-14): another device connects during a page to an away phone (the page ends with its timeout later, the port frees the slot, BTstack sends commands again); the paged phone connects during the page and the page ends only at our cancel, or (cancel ignored) at its timeout (the phone's link encrypted, commands flow); a page refused in its Command Status (logged, page 2 after 2.5 s); a page answered after `BT PAIR` stopped the reconnect (link dropped); the link down before encryption (reason 13: paging again, the second page answered and encrypted); `BT FORGET` while paging (stopped, no page in 30 s). **49** (the retry, plan 11 step 5.3; the fake phone can leave Authentication_Requested unanswered, `cp.auth_silent`, ended by the controller with 22 after 30 s, or fail the stored key, `cp.auth_fail`): the first link (one L2CAP Echo Request from the phone 1 s in) not encrypted, given up after 20 s, `trying again`, its Disconnect out at about 30 s once the authentication ended, page 2 then answered and encrypted, the unit opens A2DP; no link ever encrypted: exactly one retry, the second link (no data) dropped by BTstack after 10 s, `recon=failed`, no page in the next 60 s; the link down with reason 05: no retry; Authentication Complete 05 (the stored key failed): no retry. **36** also (plan 20 M6.1): the encrypted link lost with 0x08 while streaming: the unit pages again (`link lost, 08`), the phone answers, the stored key, encrypted, the unit opens A2DP; a disconnect by the phone (0x13): no page. Also `test/check_bt_host.py` (field order with `recon=`, its forms, the reply, cases 36 to 41 and 49, Create_Connection_Cancel listed as needing a phone) and `test/check_tbx_bt.py` (`bt status` with `recon=`, `bt reconnect`).

The fake controller changed with it: a page's result comes after its time (or at once, `cp.answer` with no `page_ms`, as `BT CONNECT`'s cases had it); Create_Connection_Cancel ends a page under way with 02 (as the stock's, log 59.36 to 59.57 s); a page to a phone that connects in meanwhile ends with 0x0B at the Accept *(inferred)*; the Connection Complete of an accepted connection no longer counts as the end of a held Create_Connection; and Set_Connection_Encryption on a link the phone has already encrypted is answered with Encryption Change (before, the fake kept it in its slot for good, so the next command on that link, here the cancel, got 0 free slots and BTstack stalled). Switches for case 41: a page that goes on after the phone's Accept (`cp.page_goes_on`), a cancel that is ignored (`cp.ignore_cancel`), one refused Command Status (`host_bblib_cs_fail_op`).

**Risks** (most important first):

1. **Not run on hardware** (step 5.4). Whether Android accepts a stream configured by the sink (the stock's phone configured it itself; car kits configure as sinks, so Android supports it *(inferred)*), and whether the Pixel opens A2DP itself on a link the unit made within 2 s (step 4.5 says no; then the unit's path is the one used).
2. **A phone and the unit both opening signalling** (glare): the unit opens only 2 s after encryption and not if a signalling connection from the phone exists (`avdtp_get_connection_for_bd_addr`); a phone whose channel is still being set up exactly then is joined by BTstack, which then configures as initiator too.
3. **BBLib2 during a page** *(inferred)*: whether it keeps Create_Connection in its 2 slot queue until the result (then a cancel waits for a free slot, at worst until the page timeout: cases 37, 41), what it does with a page when the same phone connects in (the fake ends it with 0x0B at the Accept; if BBLib2 sends no result at all for it, the port keeps it held and gives no "1 free" for it), and whether page scan answers between pages as expected. The stock's cancel worked (its log 59.36 s). **Step 5.4 must read from the trace** (`bt trace on`): the status of Write_Scan_Enable(0) after our page's Connection Complete (0x0D expected: page scan stays on during the authentication, stage 2's H1) and the time from Authentication_Requested to Authentication Complete; the free slots in the Command Status of Create_Connection and of the cancel; and the answer to Set_Connection_Encryption on a link the phone has already encrypted (the fake answers it with Encryption Change; no BBLib2 evidence).
4. **Paging an absent phone** (plan R8): 4 pages of 5.12 s in 30 s (about 70 % of the time paging, as the stock's 68 % but for 30 s instead of 2.5 min); page scan and advertising stay on, so a phone or an LE central can still connect; key presses, the display and audio do not wait for it (the pages run in the controller).
5. **The `LPHN` tag** is a key region write once per change of phone (16 bytes); it happens when the phone opens A2DP signalling (since plan 11; before at a link's encryption), not during a stream.
6. **The quiet window**: advertising is off from our page's Connection Complete until encryption (at most 20 s; page scan stays on, BBLib2 refuses the change with a link up); a `BT OFF` inside it clears the flag, so the next start's rescan is not blocked.
7. **The delay reporting request** is set on our endpoint at any delay reporting capability the phone lists, not only for the SBC endpoint BTstack picked; a phone with several source endpoints where only some report delay could get a Set_Configuration asking for it on one that does not (Android lists one SBC source with delay reporting).
8. **The retry** (plan 11 step 5.3) *(inferred)*: which statuses mean "the phone was not ready" is a guess from one hardware run (no Encryption Change in 20 s); a phone that keeps answering pages without encrypting costs at most two links of 20 s and two windows of 30 s per start. Authentication Complete with a status other than 05 or 06 (a link timeout, say) still ends D7 without a retry, as decided. While BBLib2 holds an unanswered Authentication_Requested, BTstack has no command credit, so the drop (and the second window) waits for the controller to end the authentication; that it does so (the Core's 30 s LMP response timeout, or a supervision timeout) is *(inferred)*: if BBLib2 never answers, the link stays until the phone drops it, as before this change. Check on hardware with `bt trace on` the next time the phone is caught while starting.

### Auto connect (plan 23)

Plan: `../analysis/app/23-auto-connect-plan.md` (approved 2026-11-16 with the user's answers in its section 5b). A saved setting, **auto connect**, on by default. **Not run on hardware yet.**

* **The setting**: `auto_connect` in the settings record, **version 11** (55 bytes, byte 54: 0 or 1). Records of version 10 (54 bytes) and older, stored ones at the boot and backups loaded with `SETTINGS LOAD`, load with it on. Out of range: the default (on), counted. The second settings log line ends with `auto connect <0|1>`.
* **On**: (1) D7 after every radio start as before (section "D7 reconnect"). (2) **The search**: when an encrypted classic link of the last phone (the phone D7 pages: key stored, never the update host) goes down because it **timed out** (reason **08** connection timeout or **22** LMP response timeout: the phone went out of range), the unit pages it once **5 s** after the drop and then **every 30 s** (from the start of one page to the next, `BT_SEARCH_EVERY_MS`) for **10 minutes** (`BT_SEARCH_MS`; a page starts only if it can end within that: 20 pages, the last at 575 s), then stops; the phone can still connect itself. Same pages as D7 (5.12 s, Create_Connection with page scan and advertising left on, so any phone and the PC can connect at any time), the same handling of the result (the stored key, the unit opens A2DP after 2 s if the phone has not, a link that fails before encryption retried once within the same 10 minutes, a refused key ends it).
* **No search** after a link that ended on purpose: 13 (the phone ended it: Disconnect tapped), 15 (its power off or Bluetooth switched off), 16 (ours) and every other reason; nor for a link that was never encrypted, another phone, the update host, in pairing mode, while D7 pages or `BT CONNECT` runs.
* **Stops**: a classic link coming up (that phone or any other device; its Connection Request stops the paging, a page under way is cancelled), pairing mode, `BT DISCONNECT`, `BT FORGET`, the radio going off or stopping, the setting turned off (checked at every tick, so `AUTOCONN OFF`, `SETTINGS LOAD` and `SETTINGS RESET` all count), the phone refusing the stored key (05, 06).
* **Off**: no paging at all: no D7 after a start, no search after a drop, `BT RECONNECT` answers rc 0c. Turning it off while D7 or the search pages stops it (`stopped (auto connect off)`). The unit stays connectable: page scan as always.
* **Never in MAINT builds** (as D7).
* **Log**: `bt: reconnect: <addr> out of range (<reason>): one page every 30 s for 10 min`, then D7's lines (`page <n>: no answer (04)`, `page <n> answered, link up after <ms> ms`, ...); `no answer in 600 s (<n> pages); the phone can still connect`; `searching on (<why>)` for the one retry; `stopped (auto connect off)`.
* **Code** (`bt/bt_host.c`): the search is D7's state `rp` with `rp.search` set (`recon_search` starts it, `recon_next` gives the next page time: D7 2.5 s after a result, the search 30 s after the last page went out); `rp.up` keeps the peer and the encryption of each classic link up, since the port's own table has dropped a link by the time its Disconnection Complete reaches the host. `BT STATUS` shows `recon=search` while it pages.
* **Commands**: `@@TBX AUTOCONN [ON|OFF]`, `@@AUTOCONN on|off` (saved; over the app link too); `INFO` has `autoconn=<0|1>` before `name=`. `tools/tbx.py autoconn [on|off]`; `tbx.py info` prints `info: auto connect on|off`. The app shows the switch "Auto connect" in the connected device's section of the Devices tab, only when `INFO` has the field.
* **Tests**: `test/host_bt.c` case 68 (the setting off at the start: no page, `BT RECONNECT` refused, no search after a timeout; `AUTOCONN OFF` while D7 pages; a drop with 08: 20 pages, the first 5 s after, then every 30 s, none after 10 minutes, page scan on; 22: the same rhythm, `BT OFF` ends it; 13 and 15: no search; a second device connecting, pairing mode and `AUTOCONN OFF` stop it; the phone connecting itself during the search, and its next timeout starting a new search; the phone answering the second page). `test/host_store_units.c` (version 11: layout, round trip, version 10 and older records load it on, wrong lengths, out of range), `test/check_tbx.py` (the command, INFO, a version 10 record through `SETTINGS LOAD`), `test/check_store.py` (the default record, the same with the real store). Cases 36 to 41 and 49 run with the setting on, unchanged.

### Assumptions and risks, Bluetooth stage 5 (most important first)

1. **Not run on hardware.** Whether Android uses absolute volume with these records (R1) and keeps our volume at connect (D9; if it pushes its own level again, the fallback is the phone's level, decided with the user) is step 5.0. The phone must pair again to see AVRCP (F14, R7).
2. **The resend of a stranded CHANGED** reads BTstack's connection fields (`target_notify_absolute_volume_changed`, `wait_to_send`, `state`) from our code: correct for v1.8.3 as vendored; a BTstack update must check it. The CHANGED after a D9 guard goes out up to 250 ms after the ACCEPTED.
3. **The echo guard** also ignores a genuine slider move to within 1 of what a key set less than 1 s before. The other way round (review 2026-11-13, check in step 5.2): if Android answers our CHANGED with a SetAbsoluteVolume rounded to its own steps (15 steps: 64 of 127 comes back as 68, which maps to 54, not within 1 of 50), a minus key could be undone; then compare on the 0..127 scale with about one phone step of tolerance.
4. **Our own connect** (D1) asks the phone's SDP first; a phone that answers neither SDP nor AVRCP gets no retry until its next A2DP connection. D7's risks: "D7 reconnect" below.
5. **The 1 s press timeout** is checked from the 250 ms tick (1.0 to 1.25 s), and the reopen happens once per A2DP connection; a phone that keeps not answering then leaves the keys without effect (logged).
6. **`vsnprintf`** for BTstack is our formatter (no floating point, no `%f`); BTstack's AVRCP uses only `%u`, `%x` and `PRIu32` with it.

## Bluetooth update (plan 11)

Our own firmware update over Bluetooth (`analysis/bt/11-bt-update-plan.md`, approved 2026-11-14 with D1 to D7 as recommended): the PC sends a new build over RFCOMM into the slot of ours that does not run, the unit verifies it, swaps two names in the file table and reboots into it on trial; a build that does not confirm itself within 3 boots is reverted automatically. **Nothing here has run on hardware**; the hardware steps are the plan's section 5. The PC side is `tools/update.py --bt` (section "Host side" below); the scripted the PC is in `test/host_bt.c`.

### Where the code is

| File | What |
|---|---|
| `platform/slottab.c` | pure: the file table operations SETUP and SWAP, the trial record parser and the boot decision, the change notes (host tested) |
| `platform/flash.c` | the guard: the trial sector, the inactive slot, the file table sector (`flash_table_rewrite`) |
| `app/slot.c` | the running slot at boot, the trial boot and its revert, the confirmation, plus at power on, the `SLOT` commands, the switch for the update link |
| `platform/updater.c`, `updproto.c` | the UART updater writes the running slot (A or B); the protocol's receiver and replies also serve the Bluetooth link (defer mode, `READY v2`) |
| `platform/updstep.c` | the protocol in pieces for the Bluetooth link (one piece per main loop pass) |
| `bt/bt_upd.c` | the RFCOMM transport: service, SPP record, accept rule, credits, the session on the heap, SWITCH and the reboot |
| `bt/bt_host.c` | RFCOMM started and stopped with the host, the loop hook, `upd=` and `uhost=` in `BT STATUS`, the D7 last phone rule, `bt_host_update_host` |
| `bt/bt_port.c` | the update host tag `UHST` and `LPH2`; the update host's AVDTP and AVCTP Connection Requests refused |

### Slots and the file table

* **Slot A** 0x7A0000 (PROG1 in the golden table; our firmware since the first install), **slot B** **0x9E0000..0xABEFFF** (D1: the end of LEAVE, erased in the golden dump, 64 KiB aligned, 0xDF000 bytes). The stock program at 0x6C0000 (PROG1 after our install) is never written; neither are the two BOARD copies (0x79F000, 0x87F000), stage 1 (0..0x5FFF) or the stale table copy at 0x7000.
* **Running slot**: stage 1 boots the entry named PROG and sets the XIP window register 0x440008 to its flash offset itself (`deepdive/00-overview.md` section 9 check b; chapters 01 and 07 say minus 0x200000, which is wrong). `upd_init` reads the register and the table's PROG (`upd: running slot ... (XIP window ..., table PROG ...)`): the register if it shows A or B, else the table's PROG if that is A or B, else none (the UART updater then refuses every change rather than guess: during a trial a wrong guess could overwrite the way back). The UART updater writes that slot; `@@READY v1 slot=` names it (007a0000 or 009e0000). `slot_boot` (right after `flash_init`) logs both again; only if the register and the table's PROG agree and are A or B does `flash.c` get an inactive slot: the other one, unless the stock program (found by its `PROGV1.0.0.8` header) lies in it. Set once per boot.
* **SETUP** (`@@TBX SLOT SETUP`, once, plan step 5.2): the table must be exactly the golden layout of 14 entries as our install leaves it (names, order, offsets, reserved sizes, used <= reserved, PROG at slot A and running, BOARD and BOAR1 one each, bytes 452..511 blank); then **byte 0 = 15**, **LEAVE reserved 1088 KiB (0x8D0000..0x9DFFFF, was 1984), used 0x10F000 (was 0x1EF000: the same 4 KiB below the end)**, and **entry 14 (bytes 452..479)** = bytes +0..+27 of the PROG entry (attributes 01 01, reserved 892 KiB, used 0xD26B0, the vendor's +20..+27) with the name `PROGB` and the offset 0x9E0000; bytes 480..511 stay 0xFF (a 16th entry's flag word; DIVM's flag word for entry 14, `01 0e 00 00`, is kept). No two entries overlap afterwards (checked by `test/host_store_units.c` with `app/assets.c`'s parser). Refused when anything differs, also a second SETUP.
* **SWAP**: the same layout with 15 entries, LEAVE shortened, PROGB at 0x9E0000, entry 4 PROG1 at 0x6C0000, one of entries 6 and 14 named PROG, the other PROGB, and PROG the running slot; only the 6 name bytes of entries 6 and 14 change (PROG <-> PROGB). BOARD stays where it is (our firmware does not read BOARD; stage 1 does not either).
* **Writing it** (`flash_table_rewrite`, the only caller `slot.c`'s `table_op`, `check.py` section 13): the 512 bytes read, bytes 0x200..0xFFF of the sector must be blank (as in the golden dump and after every vendor swap), the new table built by `slottab.c` from what was read (the caller passes only the operation and 1 KiB of scratch RAM), the entries of the stock files (0..5, 7, 10..13) compared unchanged as a second check, then the sector erased, the 2 pages written and read back; up to 3 times. **Power loss window**: one 4 KiB erase and 2 page writes (about 40 ms); a cut there leaves no table and stage 1 does not boot (plan F10, R2; unit 1: the flash socket). A write that fails 3 times leaves the same state; the firmware keeps running (no reboot) and logs it.

### Trial record (0xC17000)

One 4 KiB sector of MOVIE's erased tail right below the key region (same evidence as the settings region, section "Why the settings region is safe": erased in the golden dump, no vendor address in it). Page programs only between trials; the sector is erased when a trial starts (or when the change notes are full and no trial is open).

| Offset | Size | Field |
|---|---|---|
| 0 | 4 | magic `TBXT` (0x54584254): a trial from `SWITCH` (the update link); `TBXM` (0x4D584254): a trial from a swap by hand (plus key, `SLOT SWAP`) |
| 4 | 4 | the slot on trial |
| 8 | 4 | generation (the previous one + 1) |
| 12 | 4 | CRC32 of bytes 0..11 (the header is one page program) |
| 16 | 16 | one byte per boot of that slot: 0x00 = counted (any cleared bit counts) |
| 32 | 4 | confirmed: not 0xFFFFFFFF |
| 36 | 4 | closed: not 0xFFFFFFFF (the trial ended unconfirmed: the slot did not run) |
| 256 | 256 | change notes: u32 slot each, one per Bluetooth link that changed that slot |

States: blank header: none; a magic other than `TBXT` or `TBXM`, or a bad CRC (it covers the magic): damaged (a cut while the header was programmed: written before the swap, so no trial started); closed wins over confirmed wins over open.

**Boot** (`slot_boot`, before power, IRQs, settings, BBLib2 and the radio):

* an open trial of a slot that does not run: closed (a cut between the record and the swap, the automatic revert, a swap by hand that failed after its record);
* an open trial of the running slot with fewer than **3** boot marks: this boot marked (`slot: trial boot n of 3`);
* with 3 marks (3 boots without confirmation, D3): back to the other slot if it may start (below), then `power_soft_reset`; the next boot closes the record.

**Confirmation** (`slot_start`, a 5 s timer from 60 s of uptime): the self tests passed and, in a BT=1 build with the setting bt on, the Bluetooth host works (state on), also while music plays (D7 resumes it at every boot; the word is one page program, about 0.8 ms); then the confirmation word (`slot: trial of slot B (generation n) confirmed after 60 s`). The other slot stays as it is (the way back) until the next update overwrites it; while the running build is on trial, the update link refuses to change the other slot (`NAK trial`).

**May start** (the swap by hand, the automatic revert): the other slot is set, starts with our image header `TIMEBOX custom PROG ` and has no change note. A note is written before the first change of a slot on a Bluetooth link and erased with the next trial start, so a slot whose transfer stopped half way is never swapped to; `SWITCH` (which verifies the whole slot) is the way to start it.

### Ways back (D4)

* **Plus held at power on** (key code 3; checked after `audio_boot`, before the display shows anything): held for 3 s (read every 50 ms with `keys_held_now`), the **"up" beep** (three rising notes) then the swap and the reboot; if the other slot may not start, the **"error" beep** (300 Hz) and a normal boot; released earlier: a normal boot. The play key's stage 4a rule (no 240 MHz step) is unchanged.
* `@@TBX SLOT SWAP`: always allowed, also during a trial: `@@SLOT swap ok` and the reboot, or `@@SLOT swap err=<noslot|image|noted|flash|heap|trial|table:<reason>>`.
* **A swap by hand starts a trial** of the other slot (since plan 11 step 5.4 on unit 1: before, it only swapped the table, so a build the trial logic had rejected could be started by hand and was then never reverted): every check first (the slot may start; `flash_table_check` of the swap, no write), then the trial sector erased, the header with magic `TBXM`, the other slot and generation + 1, then the table swap (as `SWITCH`, `slot: trial of slot B (009e0000, generation n) by hand, file table swapped (<why>)`). The target then counts its boots, confirms itself after 60 s or is reverted after 3 boots without confirmation, like a build from an update. The erase also takes the change notes; that is safe: a noted target is refused before, and the running slot has no note (only the inactive slot gets notes, and no swap goes to a noted slot). **The automatic revert writes no new trial** (a plain table swap; the next boot closes the record), so two bad builds never swap back and forth.
* **The first boot after a swap by hand ignores plus** (record open, `TBXM`, its slot running, at most 1 boot mark): on unit 1 plus was still held 567 ms into the boot after a plus key swap, and held 3 s more it would have swapped straight back. `slot: plus ignored: first boot after a swap by hand`; the keys driver ignores a key held at boot until it is released. From the second boot of that trial plus leads back again (a target that misbehaves can be left by hand); `SLOT SWAP` works on every boot.
* Last resorts as before: the stock program (plan 08's revert), the flash socket on unit 1 (section "How to revert"; `make-flash-patch.py revert` restores the golden table, which has no PROGB and the long LEAVE).

| Host sends | Unit replies |
|---|---|
| `@@TBX SLOT` | `@@SLOT running=<A\|B\|?> off=<hex8> other=<hex8> progb=<yes\|no> trial=<none\|n/3\|confirmed\|closed\|damaged> gen=<n> build=<id> by=<hand\|update\|none>` (plan section 4; `trial=n/3` instead of "n of 3", no spaces; `by=`: the record's trial came from a swap by hand (`TBXM`) or an update (`TBXT`), none without a record) |
| `@@TBX SLOT SWAP` | as above |
| `@@TBX SLOT SETUP` | `@@SLOT setup ok` or `@@SLOT setup err=table:<op\|count\|names\|layout\|tail\|running\|done\|notset\|sector\|stock>` |

### Command link over Bluetooth (D6)

* **RFCOMM channel 7**, SPP record "TimeBox Update"; `rfcomm_init` after the GAP settings at every radio start (RFCOMM takes their security level 2: an encrypted link), `rfcomm_deinit` with BTstack's deinit at every stop. A connection is accepted only on an encrypted link of a bonded device (a stored link key) and only one at a time; others are declined and counted (`hb: bt update ...`). D5: any bonded device may update.
* **Flow control** (plan F12): manual credits, **4** to start, one more after each RFCOMM frame (at most 667 bytes) has been copied into the frame receiver; while a frame is worked on they are held and granted after its reply is queued, so at most 4 frames (about 2.7 KB of the 4 KiB receive ring) are ever in flight.
* **Session**: on the heap only while the link is open (the 4,120 byte frame buffer, the page buffer, the receiver and the replies: 5,008 bytes); a tone or voice prompt playing when the link opens is stopped. `@@READY v2 slot=<inactive> running=<running> size=000df000 page=4096 build=<id>` (slot 00000000: no inactive slot, every change refused with `noslot`), then the `TBXF` frames of section "Updater" with offsets into the inactive slot and the same replies, each line ended by `\n`:

| Type | Over Bluetooth |
|---|---|
| 1 PING | as over the UART |
| 2 ERASE | one 4 KiB erase per main loop pass (a 64 KiB range: 16 passes), each read back blank by `flash.c` |
| 3 WRITE | in one pass: blank check, the pages that are not blank programmed and read back |
| 4 CRC | 4 KiB read per pass |
| 5 REBOOT | refused (`type`): SWITCH takes its place |
| 6 ABORT | `@@ACK` if the slot was not changed on this link; no reboot (the host closes the link) |
| 7 SWITCH | arg = CRC32 of the whole slot: only after a whole slot CRC taken after the last change that equals arg (`nocrc`, `badcrc`); then the slot's header checked (`image`), the swap tried on the table read (`table`), the trial record written (sector erased, header programmed: `trial`), the table swapped (`table`; the record is then closed at the next boot), `@@ACK`, and 300 ms after the ACK was handed to RFCOMM the sound stopped and the pending settings saved (`settings_flush`, as the power key's reset: a once alarm that rang during the link stays off, 2026-11-20; its `bt_stop` closes the link cleanly), then `power_soft_reset`. The reset does not depend on the link: if it closes before the ACK left (link loss, BT OFF) the reset follows at the next main loop pass. After the table swap `flash.c` allows no slot write and no table change until the reset (the inactive slot is the next boot's program) |

  New refusals: `noslot`, `trial` (the running build is on trial: its way back is kept), `table`, `image`. Bytes that arrive while a frame is worked on are dropped (counted); a frame with a gap of 2 s is dropped. Everything runs in main context from the loop hook (`bt_upd_poll` before BTstack's run loop), never from BTstack's handlers or the BBLib2 process hook; BTstack and BBLib2 run between the pieces (plan F1, F2: a 4 KiB erase masks every IRQ for 34 to 38 ms).
* `@@TBX BT STATUS` ends with **`upd=<off|link|writing>`** (writing: the inactive slot was changed on the open link), then **`uhost=<addr|none>`** (the update host, below); `tools/tbx.py bt status` prints `update link (plan 11): closed|open|open, the inactive slot changed` and `update host (plan 11 R8, never the last phone, no audio from it): <addr|none>`.
* **D7 last phone** (F14): `LPHN` is written when a bonded device opens A2DP signalling (either side), no longer at every encryption: the PC, which only opens the update link, never becomes the phone D7 pages after the update's reboot (section "D7 reconnect").
* **The update host** (R8; seen on unit 1 once the PC was properly bonded: BlueZ and WirePlumber open A2DP signalling and AVRCP about 2 s after every update link, the PC became the last phone and D7 then paged the PC and opened A2DP to it, a "TimeBox-Dev" sound output on the PC; logs `15g-switchB.log`, `15g-d7race.log`). The unit remembers the device that opens the update link (`open_session` calls `bt_host_update_host`) as the **update host**, tag **`UHST`** in the key region (6 bytes, least significant byte first; one host, a new one replaces it; written only when it changes: one 16 byte entry the first time, nothing on later links). It is **never the last phone**: `bt_port_set_last_peer` ignores it, `bt_port_last_peer` skips it (the tag and the fallback by key order), `recon_start` refuses to page it. If `LPHN` names it when it is learned (it opened A2DP before its first update link), `LPHN` goes back to **`LPH2`**, the phone before (kept whenever `LPHN` changes), or is deleted if there is none (D7 then pages nobody until a phone opens A2DP). This check runs at every update link and before `UHST` is written, so a power cut in between is repaired by the next link. **No audio from it**: its L2CAP Connection Requests for AVDTP (PSM 0x19) and AVCTP (PSM 0x17) are refused with "PSM not supported", so A2DP and AVRCP never see them (no sink, no volume sync, no D1 connect of ours, no last phone); the ACL, SDP and the update link (RFCOMM, PSM 3) stay. The hook is in the port (`look_acl`), on the way up before BTstack: BTstack v1.8.3 has no per peer hook for incoming channels (its AVDTP and AVRCP services take every request of their PSM, their handlers are static), so the port rewrites the PSM of such a request to 0x0000, which no service has, and BTstack's `l2cap.c` answers the refusal itself. One log line per kind and 10 s, with the count (`bt: a2dp: refused from the update host <addr> (<n> so far)`, `bt: avrcp: ...`); no flash write for a refusal. An A2DP or AVRCP connection the update host opened before its update link is closed when the link opens (`bt: a2dp: closed, the update host's`). `BT FORGET` deletes `UHST` and `LPH2` with the keys and `LPHN`; the PC's audio is then accepted again until its next update link. BTstack v1.8.3's refusal named the requester's channel as DCID and 0 as SCID (seen in btmon on the PC, 2026-11-14); Linux then matched it by its identifier, which worked in every capture, but one update link dropped at the moment of a refusal (cause unproven, plan 12 section 10). Since 2026-11-14 our copy sends the Core spec form, DCID 0 and SCID = the requester's channel (`l2cap.c` `l2cap_run_signaling_response`, `tools/patches/btstack-l2cap-refusal-cids.patch`); the fake the PC in `test/host_bt.c` counts any refusal in another form and the refusal checks require none. How BlueZ reacts to the refusal *(inferred)*: its A2DP and AVRCP connect fails with "connection refused"; the policy plugin retries a few times, then gives up until the next connection.

### The app's update channel (plan 25)

`analysis/app/25-phone-update-plan.md` section 3.1, D2 and D3: the phone app updates over its own channel, so the phone is never taken for the PC. Normal BT=1 builds only (not MAINT, nothing in BT=0).

* **RFCOMM channel 8** (`BT_UPD_APP_CHANNEL`), registered beside channel 7 at every radio start with the same handler, frame size (667) and credits (4); its SPP record has its own 128 bit UUID **`b3e56df9-61f8-4b34-87b9-88932955813f`** and the name "TimeBox App Update", so Android's `createRfcommSocketToServiceRecord(UUID.fromString("b3e56df9-61f8-4b34-87b9-88932955813f"))` finds channel 8 by SDP. The UUID is in the record big endian (the Bluetooth byte order, as the SDP request carries it; `de_add_uuid128` copies the bytes as given): `1C b3 e5 6d f9 61 f8 4b 34 87 b9 88 93 29 55 81 3f`. The record (116 bytes) is built on the stack and kept on the heap while the radio runs (BTstack keeps a pointer to it), freed after `sdp_unregister_service` when the radio stops: no static RAM for it. The record names Serial Port in its profile list, as the channel 7 record does, so a search for the Serial Port UUID finds both.
* **Accept rules as channel 7**: an encrypted link of a bonded device, **one session at a time across both channels** (a second channel's SABM gets DM, `refused (one is open)`). The session keeps its channel; the open log line names it (`bt: update link open from <addr> (channel 8, cid ...)`).
* **The phone is not the update host**: no `UHST`, its A2DP and AVRCP are neither closed nor refused. **After a SWITCH it becomes the last phone** (finding 7, `bt_host_update_sender` from `bt_upd_poll` before the ACK goes out: `bt_port_set_last_peer`, so `LPHN` names it and the one before moves to `LPH2`; the update host or a device without a stored key is refused; logged `bt: app update from <addr>: the last phone, paged after the restart` or `... not stored as the last phone`), so D7 pages the phone that sent the update after the restart, not another one (device 2, 2026-11-17: the tablet's update restart paged the Pixel 8a, which took the one classic link). D7 opens A2DP to the phone it pages, which would make it the last phone anyway. The rest of the open is the same (a ringing alarm ends, a local sound stops, READY v2).
* **Music** (D3): at the session's **first ERASE or WRITE** (not at the open, not for PING, CRC or ABORT: a dry run leaves the music alone), before the step engine touches the flash, `bt_host_update_pause(handle, 1)`: the phone streaming on that ACL link is paused (AVRCP pause, as the play key; `bt: a2dp: an update writes: the phone paused (00)`) and our sink is closed, so its media packets are dropped (a flash erase masks interrupts longer than the DAC ring lasts); a stream start meanwhile is refused (`start refused: an update writes`) with another pause. It is kept apart from an alarm's pause (`bt_host_ring_stream`): an alarm ringing and ending during the session leaves the update's pause in place. When the session closes **without a SWITCH** (the app cancels and closes the channel, link loss, BT OFF) the pause ends: a stream the phone kept sending gets a sink again (`the update is over: the phone's stream plays again`), a phone that suspended plays when the user presses play; the unit never sends PLAY (and gives no sink to a link that is gone). After a SWITCH the restart ends it.
* Heap: BTstack's private heap about 96 bytes more for the second RFCOMM service (host_bt case 35: peak 6,528, case 59: 8,296 of 9,500); case 69's install with the stream, AVRCP and channel 8 peaks at 6,864.

### Host side: `tools/update.py --bt` and `tools/tbx.py slot`

**Bond the PC once** (the unit accepts the update link only from a bonded device on an encrypted link): with the phone's Bluetooth off, `bluetoothctl pairable on`, then `update.py --bt AA:BB:CC:DD:EE:FF --info` (the connect pairs, Just Works), then `bluetoothctl pairable off`; `bluetoothctl info AA:BB:CC:DD:EE:FF` must say `Bonded: yes`. Both are needed (btmon, 2026-11-14): `update.py` opens its RFCOMM socket with medium security (`BT_SECURITY` level 2), so Linux asks for General Bonding; with the adapter not pairable the kernel turns that into No Bonding, the unit mirrors it and the key is dropped after the link (every connect then paired again). After the bond every connect uses the stored key (no pairing, the PC can stay not pairable). **Since plan 13 step 13.1 (D5) the first bond needs the unit in pairing mode** (clock key held 6 s, or `tbx.py bt pair` over the serial link): outside it the unit refuses every new pairing (log `bt: classic pairing from <the PC> refused: not in pairing mode`). `trust` is not needed (the PC always starts the link). The phone must not be connected to the unit while the PC sends (one classic link at a time; after every boot the unit pages the last phone for 30 s, and the tool retries meanwhile).

```sh
python3 ~/divoom/tools/tbx.py slot                      # which slot runs, trial state; once: slot setup --yes
python3 ~/divoom/tools/update.py --bt AA:BB:CC:DD:EE:FF --info              # connect, print READY, close
python3 ~/divoom/tools/update.py ~/divoom/timebox/timebox.bin --bt AA:BB:CC:DD:EE:FF --dry-run
python3 ~/divoom/tools/update.py ~/divoom/timebox/timebox.bin --bt AA:BB:CC:DD:EE:FF
```

* `--bt ADDR` opens RFCOMM channel 7 (Linux BlueZ socket, no SDP) and expects `@@READY v2 slot=<inactive> running=<active> size=000df000 page=4096 build=<id>`. Everything goes to the slot that does not run. The same compare as over the UART (CRC32 per 64 KiB, then per 4 KiB), erase of the differing sectors, writes, whole slot CRC; then `SWITCH` (frame type 7, argument = that CRC32) instead of `REBOOT`. After the ACK the unit reboots about 300 ms later; the tool waits 5 s, reconnects (up to `--reconnect-wait`, default 60 s), reads READY again and checks that `running=` is the slot just written and `build=` is the image's build id (exit 1 if not: another build, or the old slot again after a revert). The build is confirmed after 60 s of running: `tbx.py slot` shows `trial=confirmed`.
* Flags: `--info` (READY, ABORT, close), `--dry-run` (compare and report, ABORT, nothing changed), `--no-reboot` (transfer and verify, no SWITCH: the link closes, the slot holds the image; the step 5.1 test), `--verify-reboot` (CRC of the inactive slot, SWITCH only if it equals the image), `--full` (no compare), `--connect-wait S`, `-v`. Timeouts fit Bluetooth: 4 s plus 0.4 s per sector for an ERASE frame (a 64 KiB range is 16 passes of about 36 ms), 6 s for a WRITE (7 RFCOMM packets), 4 s plus 0.1 s per sector for a CRC.
* A refusal is named: `trial` (the running build is not confirmed yet), `noslot` (no inactive slot: the running slot unknown, the table and the XIP window disagree, or a switch just happened), `table` (before the first switch: run `tbx.py slot setup --yes` once; slot B can be written before that, it lies in the unused end of LEAVE, which step 5.1 uses), `image`, `badcrc`, `nocrc`. A connect that fails prints the checks: phone disconnected, the PC paired, radio on. **A link lost mid transfer** ends with exit 1 and a message; run the same command again: the unit goes on running its own slot and the compare finds what is left.
* `tbx.py slot` prints the `@@SLOT` line and a summary; `tbx.py slot setup --yes` (the first file table change, adds slot B) and `tbx.py slot swap --yes` (the way back: swap and reboot) write the flash and are refused without `--yes`.

### Guard rules (platform/flash.c)

| Region | Functions | Rule |
|---|---|---|
| inactive slot | `flash_slot_erase` (4 KiB), `flash_slot_write` (page, read back) | only inside the other of 0x7A0000 / 0x9E0000, set once by `flash_slots_set` from the running slot (A or B, agreeing with the table) and the stock program's offset (none if the stock lies in it); never the running slot, the stock slot, a BOARD copy (compile time check); callers: `upds_hal_erase`, `upds_hal_write` only (`check.py` section 13) |
| trial record | `flash_trial_erase`, `flash_trial_program` (offset in the sector) | only 0xC17000..0xC17FFF |
| file table | `flash_table_rewrite(op)` | only content built by `slottab.c` from the table it just read, the stock entries unchanged, the rest of the sector blank; caller: `table_op` only |

The stage 1 erase and write routines are still reached only through the two RAM wrappers (section "Flash access rules").

### Code and RAM (F17)

* **Placement**: `.text` + `.rodata` of a BT=1 build had 2,856 bytes left below 0x22E488. `slottab.c`, `slot.c`, `updstep.c`, `bt_upd.c` and also `flash.c` (with its new guard code) are compiled apart into `build/bt/` in BT=1 builds and linked into `.bt_host` (`build.sh`, `timebox.ld`; `flash.c`'s RAM wrappers stay in `.flashram`); in BT=0 builds `slottab.c`, `slot.c` and `flash.c` are ordinary `.text` (no update link there; the slots, the trial and the ways back work the same).
* **Room** (this build): BT=1 `.text` + `.rodata` 4,032 bytes left below 0x22E488 (was 2,856); `.bt_host` + `.bt_host_ro` 119,148 + 18,348 (+13,936 + 3,456), 24,760 bytes left below 0x2C4A00 (was 42,152); BT=0 5,680 bytes left (was 10,888). RFCOMM and SPP: about 6,500 bytes of BTstack code.
* **RAM**: `.ramcode` + 104 bytes, `.ramdata` + 56 bytes (the READY v2 and reply strings), `.bss` 256 (BT=0: 104) bytes more (slot state, the SPP record 128 B, flash.c's slot guard); **heap 65,544 bytes** (BT=1, was 65,960; BT=0 71,392, was 71,656), floor 61,440. While the update link is open: the session 5,008 bytes from the heap, and BTstack's heap about 260 bytes for the RFCOMM channel and service (plan F11).

### Tests without hardware

* `test/host_upd_units.c`: the UART protocol with slot A, then slot B running (READY, every command and rule at the other base, nothing outside the slot changed), and with no slot (every change refused before any flash call, `SWITCH` refused over the UART); the step engine: READY v2, PING at once, ERASE 128 KiB as the note and 32 single erases in 33 steps (no second note on the link), WRITE 4 KiB in one step, the CRC of the whole slot in 223 steps of 4 KiB, cached repeats, every refusal (`notblank`, `bounds`, `align`, `len`, `patch` from `flash.c`, `type` for REBOOT, `dirty`, `nocrc`, `badcrc`, `table` from a failing switch, `trial` from a refused note, `noslot`), SWITCH accepted only after a whole slot CRC after the last change, bytes during a frame dropped, the 2 s gap, nothing outside the inactive slot changed.
* `test/check_updater.py` scenario 8: `host_upd --slot 0x9e0000`: READY names slot B, raw frames erase, write, CRC and REBOOT there; only slot B changed (`update.py` accepts either slot over the UART and says which one it writes).
* `test/host_updbt.c`, `test/check_updbt.py`: `tools/update.py --bt` end to end (its hidden `--bt-test-socket` takes a unix socket; the tests never open a Bluetooth socket). The simulator runs `updstep.c` and `updproto.c` on a simulated flash, bytes in chunks of 667, with a fake `slot.c`: full updates with slot A and with slot B running (the tool reconnects and finds the other slot running with the image's build id), a differential update (two sectors), `--dry-run`, `--no-reboot` then `--verify-reboot`, a link lost mid transfer then a resumed run, the unit closing the first connections after the reboot, `trial` and `noslot` refusals, a wrong build and a revert after the reboot, `--info`, no connection, bad arguments.
* `test/host_bt.c` cases 42 to 48 (the PC as a scripted classic peer speaking RFCOMM by hand; `check_bt_host.py` passes `build/timebox-ownhost.bin`, `build/timebox.bin` until plan 20 M8.4): the channel opens (READY v2 with slot B or A, `upd=link`, `upd=writing`), a full image into slot B in 667 byte packets with the credit limit kept, ring drops 0 and a ring peak of 2,732 bytes, SWITCH with the reset 299 ms after the ACK, the table and the trial record; a lost link and the resume; refusals; the PC never the last phone; a tone stopped; the reboot rules after SWITCH (a host closing right after the ACK: the reset still comes 300 ms after the ACK; a new link before it gets `slot=00000000`; a failed SWITCH then a write notes the slot again). Cases 50 to 55, the update host (R8): the PC's A2DP and AVRCP after its update link refused with "PSM not supported" (no sink, no channel of the unit's, the ACL and the session stay: PING and CRC answered), the last phone stays the phone and D7 pages it; the PC that opened A2DP and AVRCP before its first update link (the old rule makes it the last phone): both closed when the link opens, the last phone back to the phone before, or none without one (D7 pages nobody); 5 A2DP retries refused with no key store write and one log line, a sixth 10 s later logged with the count; the phone with an update host stored works as before; `BT FORGET` deletes the update host and the PC's A2DP is accepted again; a power cut before every key region program of the learning: the store opens, the PC is never the last phone, the next update link ends right. Cases 69 to 71, the app's channel 8 (plan 25): the SDP record found by its UUID in big endian order (not reversed) with RFCOMM channel 8 and its name; a phone streaming with AVRCP opens channel 8: not the update host, still the last phone, its stream untouched by a dry run (PING, CRC, ABORT); a full install: the first ERASE pauses it (AVRCP pause, packets dropped, before the change note), a start during the install refused, SWITCH, and after the restart D7 pages the phone and its A2DP is accepted; one session across channels 7 and 8 (either way), channel 8 refused for an unbonded or unencrypted peer; a cancelled session: a suspended phone's next start accepted, a phone that ignored the pause gets its sink back, no PLAY sent; an alarm during the session leaves the update's pause in place. Case 72 (finding 7): a tablet (the PC's address, never on channel 7) that is not the last phone switches to the image already in slot B over channel 8: it becomes the last phone, and after the restart D7 pages it, not the phone, and it encrypts with its key.
* `test/host_store_units.c`: SETUP and SWAP on the golden table as installed (exact bytes; nothing else changed; no overlaps; `assets.c` parses it; SWAP back gives the set up table byte for byte), every refusal; the slot guard (nothing before `flash_slots_set`, then only the inactive slot, every protected range, set once, slot B running, the stock in a slot of ours, a slot that is not ours), the trial sector bounds, `flash_table_rewrite` (only sector 0x6000 changes; refusals before any stage 1 call; verify and write failures retried 3 times; an erased table never written; the stock entries check); the trial record: states, the boot decision for 0 to 5 marks, half written marks, confirmation and close, a cut at every byte and bit of the header (open only when complete; both `TBXT` and `TBXM`) and of the confirmation, `TBXM` parsed as a trial by hand (counted, reverted, confirmed as any), a bad CRC or a magic swapped without its CRC damaged, change notes.
* `test/host_slot.c` group 8 (BT=0 and BT=1): a plus key swap writes a `TBXM` record of the target with generation + 1 before the table (the first two stage 1 operations are the trial sector's), the notes go with the sector, nothing else changes; the first boot counts mark 1 and ignores plus held 3 s (no beep, no write), the second boot honours it (back, a new trial by hand); a target that never confirms is reverted after 3 boots with the record untouched (no new trial) and closed by the next boot, then no more swaps; `SLOT SWAP` the same (also to a build whose trial was closed before: reverted again), allowed on the first boot; refusals before any write (table not set up, a stray byte in the table sector, a noted target: the record and its notes kept); the trial erase, the header or the table rewrite failing; power cuts after every stage 1 erase and program of a plus key swap and of `SLOT SWAP` (both directions; no record, confirmed, damaged): the old slot with no open trial of it, or the target on an open `TBXM` trial with one mark, its way back startable, plus ignored, confirmed after 60 s. Groups 4 and 6 now expect the record from a swap by hand; the `SLOT` line ends with `by=`.
* `test/check_bt_host.py`: `upd=`, then `uhost=` at the end of every `BT STATUS` line, cases 50 to 55; `test/host_bt.c` case 40 (the last phone) now opens A2DP signalling for the phone that must become the last phone; `test/check_tbx_bt.py`: `bt status` with `upd=` and `uhost=`.
* `check.py` section 13: the callers of `flash_slot_erase`, `flash_slot_write`, `flash_table_rewrite`; the compiled `slot_switch` and `swap_by_hand` (the swap by hand, in every build) call `flash_table_check`, `flash_trial_erase`, `flash_trial_program` and `table_op`; section 12 places the new objects in `.bt_host`.

### Assumptions and risks, plan 11 (most important first)

1. **The swap by hand as a trial and the first boot rule are not run on hardware yet** (steps 5.1 to 5.5 passed on unit 1 before them; plan section 10). A swap by hand now costs a trial sector erase and a header program before the table swap (about 40 ms more), and a target whose radio never starts is reverted after 3 boots like an update (risk 6).
2. **The table rewrite** (R2): a power cut inside one 4 KiB erase and 2 page writes leaves no table; stage 1 then does not boot. After 3 failed tries the table read at the start is written back once. Charger connected; unit 1 has the socket.
3. **The running slot from the XIP window** is *(inferred)* from the disassembly of `hw_xip_configure` 0x8043D4 (0x440008 = the PROG offset itself); the boot log line shows both sources (step 5.0 checks it reads 0x7A0000). If they disagree, the UART updater falls back as described and the Bluetooth update has no slot.
4. **The automatic revert and the plus key run inside the build on trial** (plan 11 R10, review M3): a build that faults or hangs before `slot_boot`, or a slot stage 1 cannot run, never counts a boot and is not reverted. `slot_boot` runs right after `flash_init`; on unit 1 the socket is the way back. After a swap by hand the plus key works only from the target's second boot, so a target that hangs after `slot_boot` on its first boot needs one more power on (its boot is counted, the revert comes after 3).
5. **The accept rule** trusts BTstack's level 2 and its link key store: a device that pairs with Just Works is then bonded and may update (D5 accepted for personal use). Until plan 13 step 13.1 that pairing worked at any time; since then only in pairing mode (the clock key held 6 s or `BT PAIR`, which needs the serial link), so a stranger needs the unit in hand.
6. **The confirmation** needs the radio host working when the setting bt is on: a build whose radio never starts reverts after 3 boots even if everything else works; a build that hangs before `slot_boot` never counts its boots (only the plus key, which also runs after `slot_boot`, or the socket help).
7. **Change notes** refuse a swap by hand to a slot whose Bluetooth transfer stopped half way, also when a later complete transfer without SWITCH filled it; SWITCH is the way.
8. **R4**: the stock firmware and a table with 15 entries and a shortened LEAVE (plan 08 checks it).

## Alarms (plan 12)

Plan: `analysis/app/12-alarm-plan.md` (decisions D1 to D10 approved 2026-11-14; default sound 8 chosen at step 12.0). Code: `app/alarm.c`; small parts in `app/clock.c` (keys, the overlay, the alarm dot, the display on the charge page), `drivers/hwlogic.c` (`key_action`), `app/store.c` and `settings.c` (version 6, the save rule), `bt/bt_host.c` (`bt_host_pause`, `bt_host_resume`; plan 18: `bt_host_ring_stream`, a stream start refused during a ring), `bt/bt_upd.c` (the update link ends a ring), `app/media.c` (plan 18: `media_hold_alarm`), `platform/cmdline.c` and `app/commands.c` (the `ALARM` word). Plan 18 (`analysis/app/18-ring-with-radio-plan.md`, R1 to R5): the ring with the radio on, `ALARM SNOOZE`, the mono decoder; not run on the unit yet.

**Alarms**: two (ten since plan 24, section "More alarms, snooze per alarm (plan 24)"), each with on / off, a time, its days (every day, Monday to Friday, Saturday and Sunday, once; a host command may set any mask), a sound and its own volume. Sound 0 is the built in beep 3 ("alarm", 0.7 s); sounds 1 to n come from the sound list in VOICE (section "Own alarm sounds (plan 15)"); without a list they are the 12 stock alarm tunes, VOICE 34, 35, 33, 36, 32, 37, 38, 39, 41, 40, 43, 42 (8 = VOICE 39 is the default). Volume default 15.

**When an alarm rings**: only with a valid time (after `tbx.py time-sync`, or the clock set with the keys). Once a second or more often the time is compared with each alarm that is on: the same hour and minute and one of its days. Each alarm remembers the minute it last rang, so the same minute never rings it twice (the time set back, an RTC resync) and a minute that was jumped over or missed (no valid time, the unit off) is not rung later. A once alarm turns itself off when it rings (saved). Two alarms at the same minute ring once (alarm 1). An alarm whose minute comes while another rings counts as rung; one whose minute comes during another's pause (a snooze) rings, and the paused alarm keeps its place: its pause goes on when the new ring is over (stopped, or unanswered into its own pause; the earlier of two pauses runs first), and it rings at once if its time came meanwhile. Turning an alarm off (the menu, `ALARM OFF`) ends its ring or pause. The check runs every 250 ms from the clock's frame timer (no software timer of its own). After a reboot inside the alarm minute it rings again; after the minute, on its next day.

**The ring**: the sound loops, the volume rises from 10 % of the alarm's volume to it in 60 s (the player's volume only: the music volume, the setting and the phone's slider stay; the music volume is back after the ring). **Plan 18: the radio stays on** (R2), so the phone and the app keep the unit and the app can snooze or stop the ring. At the ring start the animation index is released (`media_hold_alarm`, 6,980 bytes, built again when the ring stops or pauses, in the animation mode) and the sound playing is stopped with its audio ring freed at once (`audio_release`, no 2 s warm hold: a music stream's buffers go with it, and its ring left between them and the rest split the heap, unit 1 2026-11-15: largest 12,752 of 20,080 free). If the phone streams, it gets the AVRCP pause of the play key and the sound starts at once; a phone that streams on is not disconnected: its media packets are dropped while the sink is closed (`nosink`), its A2DP and AVRCP stay; while an alarm rings a stream start from the phone is refused (no sink, no memory; `bt: a2dp: start refused: an alarm rings`, the phone paused again). Then, if the largest free block of the heap holds the MP3 source (`MP3_SRC_HEAP`, 17,792 bytes, for a tune), the audio ring (8,200) and 512 bytes of margin, the sound plays beside the radio: 26,504 bytes for a tune, 28,272 free in clock mode with the radio on (unit 1), so 1,768 to spare. **Fallback (R3)**: if the heap is short, the radio is stopped for the ring as before plan 18 (an A2DP stream ends, the phone sees the speaker leave) and started again when the ring stops or pauses, without changing the setting `bt`; then the unit pages the phone again as after every radio start (D7). Music is not resumed after the ring (R5): the phone stays connected, its play key resumes it. While an update link is up (`update.py --bt`) the radio is never stopped: the alarm rings with the beep, so the update goes on. If a tune does not start, the beep rings for the rest of that ring. A ring lasts 5 min; unanswered it pauses 5, 5, 10, then 10 min and rings again, 5 rings in all (plan 16 D1). The picture: the time flashing and, in the dark half of each flash, the alarm number in red 3x5 digits at row 5 (plan 24; until then red dots in row 15, one pair for alarm 1, two for alarm 2), over any page; on the charge-off page the display is switched on for each ring and off for the pauses. Switching on repeats the boot order: GPIO15 low (as after a reset; the power down leaves it high), GPIO13 high, UART2 open, GPIO15 high, the 1 s wait, brightness, orientation, display on; the log shows `clock: display on for the alarm (charge-off page)`, `screen: GPIO15 low (as after a reset)`, `screen: GPIO13 high`, `screen: UART2 open 230400`, `screen: GPIO15 high`, `screen: GD32 had N ms since GPIO15`, and on the way off `clock: display off again (charge-off page)`. The power key on the charge page flushes the settings before its reset.

**Keys while ringing**: the clock key snoozes (9 min; since plan 24 the alarm's own snooze, and with its snooze off or used up the clock key stops it as any other key; `ALARM SNOOZE` from the app or the serial link does the same, plan 18 R4); any other key stops it (also the power key; held on to 2 s it then powers off). The rest of that press does nothing else. A snooze is not counted as a ring: after a snooze the 4 unanswered rings start again, so a snoozed alarm always rings again. During a pause (as the stock) the first press of any key but the clock key ends the alarm and does nothing else; the clock key keeps its normal use; the alarm dot blinks during a pause. An update link opening (`update.py --bt`) and a power off end the ring; the power key on the charge page during a pause resets the unit as before (the snooze is lost; the other keys do nothing there).

**The alarm menu** (the clock key held 2 s; held on to 6 s the menu closes and pairing mode starts). Minus and plus choose or change (held: repeated), a short press of the clock key enters or confirms, the sun key goes back, 20 s without a key closes it. Screens (3x5 letters and digits):

| Screen | Top (y 1..5) | Bottom |
|---|---|---|
| choose | `AL1` .. `AL10` (plan 24; `AL1`, `AL2` before) or `CLK` | the alarm's time `hh mm` (green on, grey off); for `CLK` the time now |
| on / off | `AL1` | `ON` (green) or `OFF` (grey) |
| hour, minute | `AL1` | `hh mm`, the part being set blinking |
| days | `ALL`, `M-F`, `S-S`, `ONCE` (`DAY` for another mask) | 7 pixels on row 11, Monday first: green rings, grey not |
| sound | `SND` | the number, `B` for the beep; each change previews it at volume 10 (the tune only with the radio off, else the beep; nothing while a stream plays; plan 18 left this as it was) |
| volume | `VOL` | the number, a bar on rows 14 and 15; each change previews the sound at that volume |
| clock hour, minute | `CLK` | `hh mm`, the part being set blinking |

An alarm's fields come in that order; each confirm applies the field at once (saved by the settings rules) and goes to the next, the last one back to the choose screen; the sun key leaves a field without applying it. `CLK`: the second confirm writes the RTC as `@@TBX TIME` does, seconds 0, the date kept (2026-01-01 without a valid time: set the date with `tbx.py time-sync`).

**The clock face**: a blue dot at x 0, y 7 while an alarm is on; it blinks when there is no valid time (no alarm can ring) and while an alarm pauses (a snooze).

**Where alarms work**: with the unit on, and on the charger after a power off (the charge-off page keeps the main loop running). Not when the unit is off on battery: the RTC alarm registers are not used (plan D9; step 12.1 tries whether they can switch the unit on).

**Saving**: an alarm change (also a once alarm turning itself off) is saved at the next second with no sound playing and no stream, link up or not, without the 5 s quiet time and the 30 s gap; while a sound or a stream plays it waits (the alarm in RAM rings anyway). A power off, the power key's reset on the charge page, and an update link's reboot after its SWITCH (2026-11-20) save it whatever the gap. Other settings keep their rules.

**Going back to an older build**: a build without alarms does not know the version 6 record and starts with all settings at their defaults (logged as a record of another version); the alarms are gone and must be set again after the next update. Since plan 24 a build reads the newest older record it knows instead (section "More alarms, snooze per alarm (plan 24)", "Downgrade").

**Host commands**:

| Line | Reply |
|---|---|
| `@@TBX ALARM` | per alarm `@@ALARM n=<1..10> on=<0\|1> time=<hh:mm> days=<mask> sound=<0..32> vol=<0..100> snooze=<0..60> times=<0..15> set=<0\|1>` (plan 24; before: `n=<1\|2>` and no snooze, times, set), then `@@ALARM state=<idle\|ringing <n>\|paused <n> until <hh:mm>> next=<n> <yyyy-mm-dd hh:mm>` (or `next=none`: no alarm on or no valid time), plan 24: ` snoozed=<k>` at its end while one rings or pauses |
| `@@TBX ALARM SET <n> <hh:mm> <days> <sound> <vol> [<snooze> <times>]` | the alarm on and in use with these values (an open menu closes; plan 24: the optional snooze pair, without it the snooze is kept): `@@ALARM ok`, `@@ALARM err args` |
| `@@TBX ALARM OFF <n>`, `RING <n>`, `CLEAR <n>`, `STOP` | `@@ALARM ok`; `OFF` also ends that alarm's ring or pause; `CLEAR` (plan 24) frees the alarm (its defaults, off) and ends its ring or pause; `STOP` with nothing ringing or paused: `@@ALARM err idle` |
| `@@TBX ALARM SNOOZE` | plan 18 R4: as the clock key on a ringing alarm (a pause of its snooze minutes, the unanswered count afresh): `@@ALARM ok`; nothing ringing (idle or in a pause): `@@ALARM err notringing`; plan 24: its snooze off or used up: `@@ALARM err nosnooze` (the ring goes on). Allowed over the app's LE link, as every `ALARM` word but `RTC`; the app reads the state from `@@ALARM state=` (`ringing <n>`, `paused <n> until <hh:mm>`) |
| `@@TBX ALARM RTC [<hh:mm> [1980] \| OFF]` | plan step 12.1 only: writes the RTC alarm registers 3 to 5 for the next such minute (bit 13 set, seconds 0, the year as the time registers keep it, minus 2000, or minus 1980 as the stock `FUN_0022e99e` writes it); `OFF` writes them 0; then (also without words) reads them back: `@@ALARM rtc ok regs=<r3>,<r4>,<r5> on=<bit 13> at=<yyyy-mm-dd hh:mm>`; `@@ALARM err notime` without a valid time. IRQ 17 is not attached, the alarms never use these registers |

`tools/tbx.py alarm [set N HH:MM DAYS SOUND VOL [SNOOZE TIMES] | off N | ring N | clear N | stop | snooze | rtc [HH:MM [--stock-year] | off]]`; DAYS may be `every`, `weekdays`, `weekend`, `once` or a mask; the list is decoded (days, sound with its VOICE prompt, the state, the next alarm).

**Code space**: `app/alarm.c` (no software timer of its own) is compiled apart into `build/bt/alarm.o` (`build/bt0/` for BT=0, with `-fno-jump-tables`) and linked into `.bt_host` at 0x29D000 in both builds until plan 21 (now ordinary `.text`, section "Plan 21 core"; check.py section 12). `cmd_handle` is built without a case table (one more command word made GCC build one).

**Expected log** (an alarm at its time): `alarm: 1 rings (its time): sound 8, volume 15, 0 unanswered so far`; with the radio on (plan 18) `alarm: ring with the radio on (largest free 28272, need 26504)`, `voice: prompt 39 at ... decoder 17716 bytes (heap 17792)`; a phone streaming first `audio: released: DAC closed, ring memory freed` and `bt: a2dp: an alarm rings: the phone paused (00)`; the fallback `alarm: radio paused for the ring: short of memory (largest free N, need M)`, then `bt: off (alarm) in N ms, 1 link(s) disconnected`, and after the ring `bt: start (alarm over)` and the D7 lines; a snooze `alarm: 1 snoozed: rings again in 9 min`; a stop `alarm: 1 over (key)`; unanswered `alarm: 1 not answered: rings again in 5 min` and at the end `alarm: 1 over (not answered)`; the menu `alarm: menu open`, `settings: key: alarm 1: ...`, `alarm: menu closed (sun key)`; the clock `alarm: clock set with the keys to 2026-11-16 07:30:00`.

**Tests without hardware**: `test/host_alarm.c` (BT=1 and BT=0) covers the pure helpers, settings version 6, the trigger on a fake clock (each day choice on each weekday, once, midnight, Sunday to Monday, the time set back and forward, two alarms at once, no valid time, a reboot during a ring), the ring sequence, snoozes, stops, the ramp, the VOICE fallback, plan 18 (BT=1: the ring with the radio on in clock and animation mode, the five rings with the radio on, a stream paused and the audio memory released at the ring start, the sound at once even when the phone streams on, the radio pause when the heap is short, and its restart), `ALARM SNOOZE`, the save rule (BT=1), the menu, the clock set, the host commands and the pictures; `test/host_drv.c` the key contexts (ring, menu, the 2 s and 6 s rule through the key state machine); `test/host_bt.c` case 47 ring (the update link ends a ring) and case 56 (plan 18: a ring while the phone streams: the phone paused, the tune with the radio on, a stream start refused, no PLAY after it; a phone ignoring the pause: the tune all the same, its packets dropped, A2DP and AVRCP stay); case 61 `ALARM SNOOZE` over LE and the serial link; `test/check_tbx.py` the commands through `tbx.py`.

**Risks**: plan 18: 1,768 bytes of margin in clock mode (the free heap during a ring is to be logged on the unit, step 18.4); flash writes of pairing during a ring may click; a phone that is not paused by AVRCP loses its A2DP connection for the ring (the play key or a reconnect brings it back). A missed alarm by a logic error (the tests above; the dot shows an armed alarm); the radio restart after a ring failing (logged by bt_host; the radio then stays off until the next boot or `tbx.py bt on`); the display switched on from the charge page by the boot sequence of `screen_power_on` (not run on the unit); the time lost after a full battery loss (the dot blinks, the menu sets the clock); the unit off on battery (no alarm).

## More alarms, snooze per alarm (plan 24)

Plan: `../analysis/app/24-more-alarms-plan.md` (approved 2026-11-16 with the answers of its section 6b). **Not run on hardware yet.** Code: `app/app.h`, `app/store.c` (version 12, `store_find`), `app/settings.c` (the boot, the log lines), `app/alarm.c`, `app/commands.c` (`INFO`), `platform/platform.h` (`CMD_LINE_MAX`), `bt/bt_host.h` (`BT_LE_LINE`, `BT_LE_OUT`), `tools/tbx.py`.

**Ten alarms** (`ALARMS` 10, as the stock), each **in use or free**: the app lists only the alarms in use; a free alarm is off and keeps its defaults. Defaults: alarms 1 and 2 in use (off, 07:00 Monday to Friday and 09:00 Saturday and Sunday as before), alarms 3 to 10 free (off, 07:00 Monday to Friday, sound 8, volume 39); every alarm a **9 min snooze, no limit**. `ALARM SET` puts an alarm in use; `ALARM CLEAR` frees it (its defaults, off; its ring, pause or kept pause ends; it leaves the holiday's alarms unless it is the only one there). The key menu walks `AL1` .. `AL10`, then `CLK` (`AL10` is 15 pixels wide); its fields are unchanged (the snooze is set in the app only); a change confirmed on a free alarm puts it in use with the default snooze (looking at one and confirming without a change leaves it free). Two or more alarms at the same minute ring once (the lowest number), as before.

**Settings version 12** (120 bytes, `SETTINGS_BYTES`; `STORE_PAYLOAD_MAX` 240 checked at build time). Bytes 0..54 are exactly those of version 11, so alarms 1 and 2 stay where they were; the sizes of the older versions are fixed numbers now (`SETTINGS_V6_BYTES` 29, V7 38, V9 44, V10 54, V11 55) instead of following `ALARMS`.

| byte | field |
|---|---|
| 0 | version 12 |
| 1..12 | brightness, mode, 12 h, (old colour, written 0), animation file and number, volume, key click, bt, clock, music display (as version 11) |
| 13..20 | alarm 1 (8 bytes, below) |
| 21..28 | alarm 2 |
| 29..37 | hour and minute colours, font (version 7) |
| 38..43 | automatic brightness (version 8) |
| 44..47 | holiday from, to (u16 each) |
| 48 | holiday alarm mask bits 0..7 (alarm 1 = bit 0) |
| 49..53 | visualiser style and colours, face, night face, loudness (version 10) |
| 54 | auto connect (version 11) |
| 55..118 | alarms 3..10, 8 bytes each (alarm n at 55 + (n - 3) x 8) |
| 119 | holiday alarm mask bits 8..15 (alarms 9 and 10 = bits 0 and 1 of this byte; the mask is 1..0x3FF) |

Each alarm: on (0, 1), hour (0..23), minute (0..59), days (bit 0 Monday .. bit 6 Sunday, 0 once), sound (0..32), volume (0..100), **byte 6**: bit 0 in use, bits 4..7 the snooze times (0 no limit, 1..15), bits 1..3 0; **byte 7**: the snooze minutes (0 off, 1..60). An alarm with a field out of range (also byte 6 bits 1..3 set, more than 60 minutes, or on but not in use) gets its defaults, counted once; a holiday mask of 0 or above 0x3FF gets the default (all ten).

**Older records**: versions 1..11 decode with alarms 1 and 2 in use, a 9 min snooze, no limit (their two spare bytes ignored), alarms 3..10 free; their holiday mask 1 or 2 stays (alarm 1 or 2), 3 (both: then every alarm, the default and the word `12`) loads as 0x3FF (every alarm; plan 24 review); a mask above 3 in a version 10 or 11 record is out of range there. A backup of 55 bytes (version 11) still restores with `SETTINGS LOAD`. In RAM `struct alarm_rec` keeps its 8 bytes: `use` (byte 6) and `snooze` (byte 7) replace `spare[2]`; `alarm_used(a)` and `alarm_times(a)` read them; `holiday_mask` is a `uint16_t`.

**Downgrade**: (1) the boot never writes: a version 11 record loads into RAM as version 12 and is saved as version 12 only with the next real change (a key, a command, a once alarm switching itself off, a holiday clearing itself). (2) While this build runs **on trial** (slot.c, plan 11: its trial open, not yet confirmed, `slot_on_trial()`) nothing is written at all: changes stay dirty in RAM (`settings: not saved while the trial runs (saved once it is confirmed)`, once per boot), the power off flush writes nothing either (`settings: changes of the last N s not saved: the trial runs`; such a change is lost, accepted), and at the confirmation (60 s and the radio up) the held changes are saved at the next second without a sound or a stream. So a trial that goes back always finds the older build's record. Only after the confirmation can a change write version 12; an older build then starts with its defaults (that is the older build's code, not changeable from here). Builds not on trial save as before. (3) From this build on, `settings_boot` falls back: when the newest record does not decode (an unknown, newer version, or a length that does not fit its version), `store_find` reads the region again for the newest record this build does decode and loads it, else the defaults; nothing is written then either, so the newer record stays the newest until the next save. Log: `settings: record of another version (130 bytes, version 13): looking for an older one`, then `settings: the older record seq 2 (120 bytes, version 12) loaded` or `settings: no older record of a version this build reads: defaults`.

**Snooze per alarm** (`app/alarm.c`): each snooze reads the ringing alarm's snooze minutes and times as they are at that moment (plan 24 review: a change from the app while it rings counts at once, so the app's "Snooze (k left)", worked out from the current settings and `snoozed=`, and the device agree); the snoozes used (`snoozed`) count for the ring sequence (its pauses and a kept pause) and are not reset by such a change. The clock key or `ALARM SNOOZE` pauses the ring for the alarm's minutes and counts a snooze; with the snooze off (0 min) or its times used up (`snoozed` reached a limit of 1..15), the clock key **stops** the ring as every other key (`alarm: <n> over (clock key, no snooze left)`) and `ALARM SNOOZE` answers `@@ALARM err nosnooze` (the ring goes on). Unanswered rings are unchanged (5 min rings, pauses 5, 5, 10, 10 min, 5 rings) and do not count as snoozes; a snooze still starts the unanswered count afresh. After the last allowed snooze the alarm rings again when the pause ends; from then on only the unanswered sequence and stop apply. Log: `alarm: <n> snoozed: rings again in <m> min`, with a limit also `alarm: <n>: snooze <k> of <t>`.

**One kept pause**: an alarm whose minute comes during another's pause rings, and the paused one is kept (`held`, with its snooze state) and goes on after the ring (as before). If a third alarm comes while one pause is kept and another pauses, the kept one **ends** (logged `alarm: <n>: its pause is over, missed (one interrupted pause is kept: <m>'s)`), the newer pause is kept.

**The ring picture**: the time flashes as before; in the dark half of each flash the alarm's number shows in red 3x5 digits centred at row 5 (1 to 10); the dots of row 15 are gone.

**Holiday**: the mask has 10 bits; `ALARM HOLIDAY <from> <to> [<n>[,<n>...]|all]`: no list or `all`: every alarm; a list of 1..10 separated by commas (no spaces); the old word `12` still means alarms 1 and 2 (there is no alarm 12). The reply lists the alarms ascending: `@@HOLIDAY from=<YYYY-MM-DD> to=<YYYY-MM-DD> alarms=<n>[,<n>...]`. A period that clears itself, and `HOLIDAY OFF`, set the mask back to all ten. The second settings log line prints the mask in hex (`alarms 3ff`).

**Commands** (also over the app link; the allow list passes every `ALARM` word but `RTC`, so `CLEAR` too):

| line | reply |
|---|---|
| `ALARM` | per alarm in number order `@@ALARM n=<n> on=<0\|1> time=<hh:mm> days=<mask> sound=<s> vol=<v> snooze=<0..60> times=<0..15> set=<0\|1>`, then the optional ` holiday=<YYYY-MM-DD>` as before; then `@@ALARM state=<idle\|ringing <n>\|paused <n> until <hh:mm>> next=<n> <date> <time>\|next=none` with ` holiday=<date>` as before and ` snoozed=<k>` at the very end while an alarm rings or pauses |
| `ALARM SET <n> <hh:mm> <days> <sound> <vol> [<snooze> <times>]` | n 1..10, the alarm on and in use; the pair (0 off or 1..60 min; 0 no limit or 1..15 times) sets the snooze, without it the alarm keeps its snooze: `@@ALARM ok`, `@@ALARM err args` |
| `ALARM CLEAR <n>` | `@@ALARM ok` (the alarm free, its defaults, off; its ring, pause or kept pause over; its bit out of the holiday mask unless that would leave none), `@@ALARM err args` |
| `SETTINGS` | `version=` is now the version of the record in the store (the one loaded at the boot, 0 when none, 12 after a save; plan 24 review), no longer the constant; `saved=` is the dirty flag as before |
| `ALARM OFF <n>`, `RING <n>` | as before, n 1..10 |
| `ALARM SNOOZE` | `@@ALARM ok`; `@@ALARM err notringing`; `@@ALARM err nosnooze` (snooze off or used up) |
| `ALARM HOLIDAY ...` | above |
| `INFO` | `alarms=` one digit per alarm, on or off (10 digits; its length is the count, so the app learns it; older builds give 2) |
| `SETTINGS DUMP`, `SETTINGS LOAD <hex>` | 240 hex digits for version 12; `err length` above 120 bytes |

`tools/tbx.py alarm set N HH:MM DAYS SOUND VOL [SNOOZE TIMES]` (N 1..10), `alarm off|ring|clear N`, `alarm holiday FROM TO [N[,N...]|all|12]`; the list prints `alarm <n>: free` for an alarm not in use and the snooze of the others, takes any number of alarm lines (2 from an older build), and exits 1 unless they are 1..k in order; `info` prints `10 alarms, on: <numbers>|none`.

**Link sizes**: `SETTINGS LOAD` of version 12 is `@@TBX SETTINGS LOAD ` and 240 digits, 260 bytes on the serial link and 254 over LE. `CMD_LINE_MAX` 152 -> **288** (the updater's line buffer, `updater.c` `cmd`, and the test buffers; a line of 287 characters is kept, 288 dropped); `BT_LE_LINE` 144 -> **280** (the link state's line and long write buffer `lk.line`, its `lk.cmd`, and `le_bridge`'s copy on the stack, 287 bytes); a phone at the default MTU sends it as a long write in 15 pieces (tested). `BT_LE_OUT` 640 -> **1152**: the longest alarm list (ten alarms in use with every field at its longest, a holiday today, alarm 10 paused with 15 snoozes) is **1,072 bytes** (`test/host_alarm.c`), plus the room `le_capture` keeps for `@@ERR full`; the plan's 1,024 was not enough. A single notification stays at most 512 bytes (`BT_LE_NOTE_MAX`); the list goes out in 3 notifications at MTU 517. `tools/ble.py` still limits its lines to 144 bytes (`MAX_LINE`), so a version 12 `SETTINGS LOAD` through it needs that raised.

**Log**: the settings line no longer carries the alarms; they follow on two lines of five (`settings: alarms 1 on 06:45 days 31 sound 8 vol 20 snooze 9x0, 2 off ..., 3 free, ...`, the snooze as minutes x times, 0 no limit), the longest 270 characters (with the time stamp under the 320 byte `LOG_LINE`); then the holiday line as before. `INFO` is 292 characters at its longest. The key menu logs `key: alarm <n>`.

**Cost** (`check.py`, BT=1 build): `.text` + `.rodata` 18,602 bytes left below 0x22E488 (20,194 before, 1,592 used); `.bt_host` 10,912 left (10,972); `.far` unchanged; `.bss` 31,272 bytes (30,248: +1,024: the reply buffer +512, the LE line and its command copy +272, the serial line +136, the settings and the alarm state about +100); heap **62,408** (63,440; floor 61,440). The stack: `struct settings` is 120 bytes now (56 before), copied on the stack by `set_rec`, the holiday command and the other `settings_update` callers; `log_alarms` uses a 300 byte buffer, `le_bridge` its 287 byte line; `settings_boot`'s fallback (once, at the boot) reads 256 byte pages with a 240 byte payload buffer as `store_open` already does.

**Tests**: `test/host_store_units.c` (the fixed sizes; version 12 layout byte by byte and round trip with every alarm and the 10 bit mask; out of range alarm fields; the mask range; version 11 migration with every field kept, the spare bytes ignored, saved again as version 12 with the same bytes 1..54; versions 10 to 5; the old masks 1, 2, 3 (3 as every alarm); wrong lengths and a version 13; `store_find`), `test/host_alarm.c` (`test_more_alarms`: alarm 10 rings and is next, three alarms at one minute, the menu over AL1..AL10 and CLK and AL10's label, a free alarm edited with the keys, the ring screen's number for 1, 2, 9 and 10, snoozes of 3 and 30 min, 2 times (the third press stops), 1 time after an unanswered ring, the snooze off, no limit (20 snoozes), the snooze changed while it rings (turned off, times 2 to 1 after one snooze: the next clock key stops it, times raised), `SET` with and without the pair, `CLEAR` (also of a kept pause, and the holiday mask), the holiday for alarms 3 and 10, the kept pause rule and its snoozes used, the longest list against `BT_LE_OUT`, the settings log lines; `test_boot_versions`: a version 11 record loads and is not written back, the first change saves version 12, a newer record on top (and two), only a newer record, 10 alarms in use over a reboot, `version=`; `test_trial_saves`: on trial nothing written (changes, a once alarm, a holiday clearing itself, the power off flush), saved at once when confirmed, a change then a power off lost, no trial as before), `test/host_bt.c` case 62 (`INFO`, `SETTINGS DUMP` and `LOAD` of the 254 byte line, also as a long write in pieces of 18, the list of 10 alarms over LE whole), case 66 (the reply longer than 1152 bytes), `test/check_tbx.py` (the new words, `nosnooze`, `clear`, the holiday lists, the longest line 260 and the 288 byte limit), `test/check_store.py` (the default record of version 12, a version 11 backup restored, `version=` 0, 12), `test/check_bt_sim.py` (a line over 287 bytes dropped).

## Own alarm sounds (plan 15)

Plan `../analysis/app/15-alarm-sounds-plan.md`. The user's sounds replace the stock prompts in the VOICE file (flash 0x12A000), in the stock container (52 entry index, sum32 and length at +0x1A0, data from +0x400) plus a **sound list at +0x1A8**: `"TBXS"`, version 1, count n (1..32), default (1..n), spare, n x `{entry, name[15]}`, CRC32 of the list. Entries 32..43 (the stock alarm entries) point at the sounds in turn, the other entries at a shared 0.2 s silent clip, so an older build (or the stock firmware) still rings one of the sounds.

* `app/voicefmt.c` (pure, host tested, also used by the helper): the index and list rules, `voicefmt_check`.
* `app/voice.c` parses the list at boot; no list (the golden VOICE) gives the stock list (12 sounds, default 8, names `stock N`); a damaged list falls back to it with the index kept.
* `app/alarm.c`: sound n plays the list's entry n; a saved sound above the count plays the list's default; the menu wraps over 0..count. `app/store.c` accepts sounds up to 32 (`ALARM_SOUNDS_MAX`), so a saved alarm is never switched off by a shorter list.
* Command `@@TBX ALARM SOUNDS`: `@@SOUNDS count=<n> default=<d> list=<tbxs|stock>`, then `@@SOUND n=<i> entry=<e> bytes=<b> name=<text>` per sound (allowed over the app link); `tbx.py alarm sounds`; the app's picker shows the names.
* The image: `tools/make-voice.py` from `../analysis/audio/sounds.tsv` (sources in `sounds/`, not in git): MPEG-2 Layer III 22,050 Hz mono CBR 64 kbps, no ID3 or Info frame, a gapless tag in front (below), one common loudness reached with plain gain only (the sound with the least true peak headroom sets it), output `~/divoom/timebox/voice/voice-region.bin` plus the encoded files to listen to. Written by the helper's WRITE VOICE (section "Maintenance helper (plan 14)").
* Tests: `test/host_voice.c` (list parse, every refusal, boot with a list), `test/host_alarm.c` `test_sounds`, `test/check_make_voice.py`, `test/check_updbt.py` `test_voice` (`update.py --write-voice` end to end), `test/host_slot.c` group 11.

### Gapless loops (plan 16 D6)

A ring loops its sound inside the player, without a gap: no drain, no lead in, and the encoder's delay and padding cut, so the last real sample of one pass is followed by the first of the next.

* **Tag**: `tools/make-voice.py` writes `TBXG skip=<s> n=<n>\n` (ASCII, no 0xFF) in front of each sound's first frame, inside the entry's bytes (the index, sum32 and list rules are unchanged; an older build skips the tag as junk before the first frame, as the stock prompts' 4..80 lead bytes). `n` is the processed source's length in samples, `s` LAME's encoder delay from its own Info frame (read, then cut off as before) plus the decoder delay 529: 1105 for every sound at these settings. The tool refuses a sound unless its frames hold exactly delay + n + padding samples and ffmpeg's decode lines up with the source at `s` (not a frame or a decoder delay either side). The silent clip has no tag. The `NN-name.mp3` files to listen to are written without it.
* **Player**: `voice_ring` (alarm.c `play()`) opens the entry in `mp3src.c`'s loop mode: the tag is read at open; when a pass has handed out samples `s .. s + n - 1` (or the data ends) the reader goes back to the first frame and decoding goes on into the same stream, with the Helix state kept (it only reaches the first ~1060 samples of a pass, inside `s`). One frame decoded per fill call as before. An entry without a tag (the stock VOICE) plays once and the 250 ms tick starts it again, as before; a tag whose trimming would give nothing is dropped (the loop goes on untrimmed); a pass without a frame ends the stream. `PLAY VOICE` and the menu preview (`voice_play`) are unchanged. Stop, snooze, the ramp and the radio rules are unchanged (plan 18 keeps the radio on for the ring when the heap has room, section "Alarms").
* **Log**: `alarm: sound S (voice E) loops gapless` after the usual `voice: prompt E ...` line (an untagged sound gives no such line and restarts as before); the heartbeat `hb: voice ...` counts the `loops`. (Kept short: `voice.c` and `mp3src.c` sit in the lower code region, which has little room below 0x22E488.)
* **Tests**: `test/host_voice.c` (tag parser; a tag in front of a golden prompt: three passes each equal to the reference decode bit for bit; no tag; n or skip beyond the data; a cut range; a stop in the loop frees everything), `test/check_make_voice.py` (each tag against ffmpeg and the source; `host_voice --loop`: three passes and the joins against the source; a ring through the player model `host_audio` with `@@SIM RING`: the played samples equal the loop decode times the gain over more than three passes, then `AUDIO STOP` drains cleanly), `test/host_alarm.c` (the ring uses the loop mode, a looping ring is stopped by the key and the snooze, the preview is not looped).

## Bluetooth stage 6 (plan 13): the app link

Plan: `analysis/bt/13-app-link-plan.md` (approved 2026-11-14, D1 to D8 as recommended). Step 13.0 was the experiment build for gate G6 (the LE GATT service in its final layout, PING and LESTAT, the log and status lines; **gate passed on unit 1, 2026-11-14**, plan section 11). **Step 13.1** (this build) makes it the app link: the text bridge to the serial commands with an allow list, the new commands `INFO`, `BRIGHT`, `HOUR12`, `COLOUR`, `ANIM` (both links), the pairing mode gate (D5) and Service Changed. All of it is behind `#if BT` (the new commands are in both builds). **Step 13.1 has not run on hardware.**

### Where the code is

* `bt/timebox.gatt`: the database (below).
* `bt/bt_host.c`, section "the app link over LE": the scan response, the ATT read and write callbacks (command lines, the two CCCDs, long writes), the reply buffer and its notifications, the bridge (`le_command` keeps a line, `le_bridge` runs it from the main loop hook, `le_allowed` is the allow list, `le_capture` the reply capture), Service Changed (`le_sc`, the indication in `le_send`, its confirmation in `le_att_event`), the LE event lines, `le_stat` (the `@@BTLE` line); section "the pairing mode gate" (`pair_gate`, `refuse_line`); `on_hci` and `on_sm` (the refusals, the Security Manager lines); `gap_setup` (scan response); `host_cmd` (`BT LE`).
* `bt/bt_port.c`: follows LE_Set_Advertise_Enable and its Command Complete (`adv`, `adv_req` in the port stats; an LE link up stops advertising); the database version per LE bond (tags `BTV0`..`BTV3`, `bt_port_gatt_version`); `BT FORGET` and `BT NEWADDR` also delete BTstack's CCCD tags (`BTC0`..`BTC19`, below) and the `BTV` tags.
* `platform/log.c`: `log_set_capture` (BT=1 builds): while set, every `log_bare` line also goes to the app link's reply buffer.
* `platform/cmdline.c`, `app/commands.c`, `app/clock.c` (`clock_set_bright`, `clock_set_face`, used by the keys too), `app/slot.c` (`slot_brief`): the new commands.
* `bt/bt_host.h`: `BT_LE_LINE` 96 (144 since plan 21, 280 since plan 24), `BT_LE_OUT` **640** (13.0: 384; 1152 since plan 24), `BT_LE_LOG_PER_S` 16, `BT_REFUSE_MS` 10,000, `BT_REFUSE_PEERS` 4, `BT_GATT_DB_VERSION` 1; `BT_HOST_HEAP_BYTES` **9,500** (was 8,000).
* `tools/tbx.py bt le`, `info`, `bright`, `hour12`, `colour`, `anim`; tests: `test/host_bt.c` cases 57 to 66, `test/check_bt_host.py`, `test/check_tbx_bt.py`, `test/check_tbx.py` (the new commands over the serial link).

### UUIDs and the database

| Handle | Attribute | Properties | Who may write |
|---|---|---|---|
| 1 to 5 | GAP service: device name (3) `MyTimeBox-XXXX`, appearance (5) 0 | read | |
| 6 | GATT service | | |
| 7, 8 | Service Changed (0x2A05) | indicate (value not readable) | |
| 9 | its CCCD | read, write | anybody |
| 10 | **app service `9464d100-3fef-428c-ba6d-bc2a21fc4aeb`** | | |
| 11, 12 | command `9464d101-3fef-428c-ba6d-bc2a21fc4aeb` | write, write without response | encrypted link, key size 16 |
| 13, 14 | reply `9464d102-3fef-428c-ba6d-bc2a21fc4aeb` | notify | |
| 15 | its CCCD | read, write | encrypted link, key size 16 (read: anybody) |

The layout stays from now on: a bonded phone keeps the handles (plan F10, R5). The encryption flags are `WRITE_ENCRYPTED | ENCRYPTION_KEY_SIZE_16`: BTstack v1.8.3 checks the encryption only when a key size is set (`att_db.c` `att_validate_security`), `WRITE_ENCRYPTED` alone checks nothing. Without encryption a Write Request to command or to the reply CCCD gets the ATT error 0x0F (insufficient encryption), which makes Android pair; a Write Command (no response) is dropped without a word. No Database Hash (`compile_gatt.py` needs no crypto package).

Advertising data unchanged (flags 1A, the name); the **scan response** carries the complete list of 128 bit service UUIDs with the app service: `11 07 eb 4a fc 21 2a bc 6d ba 8c 42 ef 3f 00 d1 64 94`, so the app can scan for the service instead of the name.

### Command lines (the bridge, step 13.1)

One line per write to command: a serial command **without** the `@@TBX ` prefix (`TIME 2026-11-14 18:00:00`, `ALARM SET 1 07:00 31 8 15`, `INFO`), up to 96 bytes; a CR, LF or spaces at the end are ignored; a long write (Prepare Write, Execute Write) is put together up to 96 bytes. The replies come as notifications of reply once its CCCD is on, the same `@@` lines as over the serial link, each ending with `\n`, cut into pieces of ATT MTU minus 3 bytes (20 at the default MTU 23, 514 at the Pixel's 517).

* **Where it runs**: BTstack's write callback only keeps the line (`@@TBX ` put in front, 103 bytes in the link state). The main loop hook (`host_loop`, after BTstack's pass, never inside a BTstack handler) parses it with `cmd_parse`, checks the allow list and hands it to `cmd_handle`, the serial link's own handler (`commands.c`, `alarm.c`, `audiocmd.c`, ...). `PING` and `LESTAT` are answered at once in the callback, as in 13.0.
* **Reply capture**: while the command runs, `log_set_capture` copies every `log_bare` line (with its newline) into the reply buffer; other log lines (time stamped, `cmd: ...`, the settings line) stay in the log only. The notifications start once the command is done, so a reply goes out in as few pieces as the MTU allows. A command that takes the link down (`ALARM RING` of a VOICE tune pauses the radio, plan 12 D3) gets no reply.
* **One at a time**: a line written while one waits for the main loop, or while its reply is still being sent, gets `@@ERR busy` (the waiting line still runs). The app writes the next line after the last reply line.
* **Buffers**: no allocation per command: the line (103 bytes) and the reply buffer (`BT_LE_OUT`, 640 bytes: `STATUS`, the longest allowed reply, is about 480 bytes on unit 1 with two `@@IRQ` lines) are in `.bss`; BTstack's heap is unchanged. **A reply longer than the buffer**: the lines that fit go out whole (room is kept for the end line), the first line that does not fit and every later line of that command are dropped, and the reply ends with `@@ERR full` (one drop counted, `bt: le: reply longer than 640 bytes: ended with @@ERR full`); no line is cut. A reply while the reply notifications are off is dropped and counted (`drops=`).
* **Bytes**: after the CR, LF and spaces at the end are taken off, a line with any byte below 0x20 (LF or CR in the middle, TAB, NUL, ESC) or 0x7F gets `@@ERR bad bytes`; it is neither logged as a command nor parsed (the log names the byte and its place).
* **Settings**: `VOLUME`, `BRIGHT`, `HOUR12`, `COLOUR`, `MODE`, `ANIM` and `ALARM SET|OFF` change the settings through `settings_update` as the keys do, saved by the settings rules (with a link up when no stream plays; the alarms at the next second without a stream).

| Write | Reply |
|---|---|
| `PING` | `@@PONG <uptime ms>` |
| `LESTAT` | the `@@BTLE` line below |
| an allowed command (below) | the serial link's `@@` lines, also `@@ERR args <word>` for its bad arguments |
| anything else | `@@ERR not over BLE` |
| more than 96 bytes | `@@ERR long` |
| a control byte in the line | `@@ERR bad bytes` |
| a line while one runs | `@@ERR busy` |
| a reply longer than `BT_LE_OUT` (640 bytes; 1152 since plan 24) | its whole lines that fit, then `@@ERR full` |

### Allow list (plan 3.2)

`TIME`, `GETTIME`, `STATUS`, `INFO`, `ALARM` (list, `SET`, `OFF`, `RING`, `STOP`; not `ALARM RTC`, the step 12.1 test of the RTC alarm registers), `VOLUME`, `BRIGHT`, `HOUR12`, `COLOUR`, `MODE`, `ANIM`, `SETTINGS` (the read only form), `POWER RESTART|OFF`, and `PING`, `LESTAT`. Everything else answers `@@ERR not over BLE` and never reaches `cmd_handle`: `UPDATE`, `BT ...`, `SLOT ...`, `SETTINGS RESET`, `CLOCK ...`, `FILES`, `PLAY`, `KEYLOG`, `KEYCLICK`, the sound and test commands (`TONE`, `BEEP`, `AUDIO`, `MP3BENCH`, `SBCBENCH`, `SBCPLAY`, `SCREENSLICE`, `LOOPGAP`, `BTDUMP`), unknown words, and lower case words (the parser is the serial link's: upper case only, `PING` and `LESTAT` excepted). New commands of both links in 13.1 (section "Host commands"): `INFO`, `BRIGHT <1..15>`, `HOUR12 <0|1>`, `COLOUR <0..6>`, `ANIM NEXT|PREV`.

**Power from the app** (`POWER RESTART|OFF`, `app/commands.c` `do_power`, `app/clock.c` `on_power`): the command answers at once, a 500 ms soft timer then posts `EV_POWER` (aux 1 restart, 0 off) and the handler runs at the top of the main loop, as a key press does (the timer callback does not do the work: `power_off` pumps the loop while its sound plays). Off is the power key's path, `power_off("POWER OFF")` (with the charger plugged in the display goes dark and charging goes on, without it the device powers off). Restart is the update link's sequence: `audio_stop`, `settings_flush` (closes the radio links), `power_soft_reset`. Expected log: `cmd: "@@TBX POWER RESTART"`, then 500 ms later `power: restart (POWER RESTART)`; or `power: off (POWER OFF): battery ...` followed by the lines of the power key's path. State: two words in `commands.c` (`power_pending`, `power_restart`); no new state in `bt_host.c`. Tests: `test/check_tbx.py` (both replies, bad forms, the pending refusal, the action after about 500 ms), `test/host_bt.c` case 61 (accepted over LE, the pending refusal, bad forms compared with the serial link; the harness does not run `EV_POWER`, so no soft reset there).

### Pairing mode gate (D5)

New bonds only in pairing mode (120 s after the clock key held 6 s, or `BT PAIR [s]`), classic and LE alike; a device with a stored key or LE bond reconnects as before (Link Key Request and LE re-encryption are not pairing).

* **Classic**: outside pairing mode BTstack's SSP IO capability is "unknown", so it answers the IO Capability Request with IO_Capability_Request_Negative_Reply, reason 0x18 (pairing not allowed); auto accept is off. If pairing mode ends between a phone's IO capabilities and its User Confirmation Request, BTstack declines the confirmation itself (User_Confirmation_Request_Negative_Reply, `hci.c`: no pairing is possible with IO capability "unknown"), and the event never reaches `on_hci`; the refusal is then logged at the failed Simple_Pairing_Complete. In pairing mode: NoInputNoOutput and auto accept, as before.
* **LE**: outside pairing mode the Security Manager accepts no STK method (`sm_set_accepted_stk_generation_methods(0)`), so a Pairing Request gets Pairing Failed, reason 0x03 (authentication requirements); a Just Works request (pairing mode ended during a pairing) is declined (`sm_bonding_decline`). In pairing mode: Just Works.
* **Log**: one line per peer per 10 s (4 peers remembered): `bt: classic pairing from <addr> refused: not in pairing mode (clock key 6 s, or BT PAIR)`, `bt: LE pairing from <addr> refused: ...`; the "pairing started" and failed status lines of a refused pairing are left out.
* **What it changes**: a fresh unit (no key) is still discoverable but pairs only in pairing mode; the PC's first bond for the update link and the phone's first bond need pairing mode (section "Bluetooth update", "Bond the PC once"; plan 11 risk 5). An Android phone that lost its bond and asks to pair again is refused until the unit is in pairing mode (plan R8).

### Service Changed (plan 3.1, R5)

`BT_GATT_DB_VERSION` (1) names the layout of `timebox.gatt`; raise it with every change of the database. For each LE bond the key region keeps the version that central last saw (tag `BTV` + BTstack's le_device_db index, 4 bytes, written only when it changes):

* a new bond (LE pairing complete) stores the current version: the central has just read this database; no indication;
* at a re-encryption with the stored key, a different (or no) stored version sends the Service Changed indication for handles 0x0001..0xFFFF, if the central turned its indications on (the CCCD comes back with the bond); the version is stored once the central confirms it (not confirmed: sent again at the next link); indications off: nothing is sent, the version is stored;
* `BT FORGET` and `BT NEWADDR` delete the versions with the bonds. A bond made by the 13.0 build has no version yet: its first reconnect with 13.1 gets one indication.

### Status line

`@@TBX BT LE` (also with the radio off), `tools/tbx.py bt le` (decoded, interval and timeout also in ms) and `LESTAT` over LE give one line:

`@@BTLE link=<up|none> handle=<hex4|none> peer=<addr|none> ptype=<public|random|publicid|randomid|none> enc=<0|1> bonded=<0|1> keysize=<n> mtu=<ATT MTU> interval=<x1.25 ms> latency=<events> timeout=<x10 ms> dlen=<octets out|none> sub=<0|1> adv=<on|off> bts=<BTstack heap in use>/<peak>/<size> heap=<global heap free> classic=<classic links> a2dp=<off|connected|open|streaming> pairs=<LE pairings ok> reenc=<re-encryptions with a stored key ok> notes=<notifications sent> drops=<replies dropped>`

The connection values are what the controller reported (LE Connection Complete, LE Connection Update Complete); `dlen` only after an LE Data Length Change (not expected: plan F5). The counters run from the boot.

### Log lines

At most 16 LE lines a second; the rest are counted and said in one line later. Example (values from `test/host_bt.c`):

```
bt: le: advertising on (no LE link); classic links 1, a2dp streaming
bt: LE link 0040 up, peer c2:00:00:08:9c:27, we are peripheral                  (bt_port.c, as before)
bt: le: connected, handle 0040, random address c2:00:00:08:9c:27, we are peripheral; interval 24 (x1.25 ms), latency 0, timeout 72 (x10 ms); classic links 1, a2dp streaming
bt: le: advertising off (LE link up); classic links 1, a2dp streaming
bt: le: ATT MTU 517 (replies in pieces of 514 bytes)
bt: le: Service Changed indications on (CCCD 0002)
bt: LE pairing started by c2:00:00:08:9c:27 (random address); classic links 1, a2dp streaming
bt: LE Just Works request, accepted
bt: le: encryption on (status 00), key size 16, bonded 0
bt: LE pairing: status 00 reason 00; keys 1/1, bonded 1                         (bonded 1: the bond is in the key store)
bt: le: reply notifications on (CCCD 0001)
bt: le: command "PING"
bt: le: "BT FORGET" refused: not over BLE
bt: le: command of 4 bytes refused: the last one is not done                   (@@ERR busy)
bt: LE pairing from c2:00:00:08:9c:27 refused: not in pairing mode (clock key 6 s, or BT PAIR)
bt: classic pairing from 02:00:00:05:d3:5e refused: not in pairing mode (clock key 6 s, or BT PAIR)
bt: le: database version 2, the central saw 1: Service Changed sent
bt: le: Service Changed confirmed, version stored (status 00)
bt: le: database version 3, the central saw 2; Service Changed indications off: not sent
bt: le: connection update: status 00, interval 36, latency 0, timeout 500
bt: le: disconnected, reason 13; 32 notifications, 0 replies dropped so far
bt: LE re-encryption with the stored key started
bt: LE re-encryption with the stored key: status 00                             (06: the phone has no key)
bt: le: advertising on refused (0c); classic links 1, a2dp streaming             (if BBLib2 refuses it, plan R3)
bt: le: reply dropped (reply notifications off)
bt: le: command of 97 bytes refused (at most 96)
bt: le: 12 log lines left out (more than 16 a second)
```

**CCCD values of a bonded phone**: BTstack's `att_server.c` stores them in the key region's TLV (tags `BTC0`..`BTC19`, one per bonded device and CCCD, written only when a value changes) and puts them back when the phone encrypts again, so a reconnected app gets its notifications without writing the CCCD again. `BT FORGET` and `BT NEWADDR` delete them with the bonds (a new bond at the same index would otherwise get them).

### Coexistence and BTstack's heap

* **Advertising stays on while a classic link or a stream is up**: BTstack enables it whatever the classic links do, and the fake controller accepts it; only `BT CONNECT` and the D7 page turn it off (`connect_quiet`), as before. Whether BBLib2 refuses it with a classic link up (plan R3) shows in the log (`advertising on refused`) and in `adv=`.
* **BTstack's heap**: an LE link takes about 1.8 KB of it (BTstack's connection structure with its 676 byte ATT request buffer; 2,176 bytes idle, 3,944 with the LE link, case 57). With a stream and AVRCP up (6,432 bytes) the LE connection did not fit in 8,000 bytes (case 59 before the change: with AVRCP from the phone the LE link got no connection structure; with the LE link first, the unit's own AVRCP connect 3 s after A2DP failed with "Not enough memory"); **raised to 9,500**: peak 8,200 with a stream, AVRCP, the LE link, pairing and notifications (case 59), 1,300 bytes of margin (case 35 asks 1,000). While the radio is on the global heap gives BTstack 1,500 bytes more: 10,640 bytes free while streaming with AVRCP and the LE link in the simulation (about 11.6 KB on the unit before, plan F7).
* **LE pairing with a classic link up** (plan F6, R2): works in the host tests, also while streaming (cases 59, 60). The stall after the first LE_Rand that case 24 noted came from the fake phone: it sent no Encryption Change for BTstack's Set_Connection_Encryption on a link it had encrypted itself, so the strict fake kept that command in a slot for good and the Command Complete of LE_Rand reported 0 free slots; BTstack then sent nothing more. The fake answers since stage 5 D7 (commit 11a6ac2). What the real BBLib2 does with such a Set_Connection_Encryption is not measured: if it held the slot the same way, every command would stop (AVRCP keys and LE pairing would go silent); the gate below watches for it.

### Code and RAM

| What | Before | Step 13.0 | Step 13.1 |
|---|---|---|---|
| `.bt_host` + `.bt_host_ro` | 126,008 + 20,304 | 129,264 + 21,952 (+3,256 code, +1,648 constants and the database): 11,040 bytes left below 0x2C4A00 | **130,968 + 22,720** (+1,704 code, +768 constants: the bridge, the allow list, the gate, Service Changed, the review fixes: `@@ERR full`, `@@ERR bad bytes`): **8,568 bytes left** |
| heap (BT=1, `build.sh`'s `heap:` line) | 65,416 | 64,808 (608 bytes more `.bss`: the reply buffer 384, the line 97, the link state) | **64,368** (440 bytes more `.bss`: the reply buffer 640 instead of 384, the kept command line 103, the refusal table 64, the flags), floor 61,440 |
| `.text` + `.rodata` (BT=1) | | unchanged (nothing new outside `.bt_host`) | **+928**: the new commands (parser, `INFO`, `BRIGHT`, `HOUR12`, `COLOUR`, `ANIM`), the clock setters, the log capture: **1,776 bytes left** below 0x22E488 |
| BTstack's private heap | 8,000 | **9,500** | 9,500 (the bridge takes nothing from it) |
| BT=0 build | | unchanged (`.bt_host` holds `alarm.o` alone, heap 71,296) | `.text` + `.rodata` +920 (the new commands; 2,656 bytes left), heap 71,296 unchanged (no capture, no bridge) |

The bridge allocates nothing per command (the line and the reply buffer are in `.bss`), so the global heap free while streaming with the LE link drops only by the 440 bytes of `.bss`: about **7,740 bytes** on unit 1 (8,184 measured with 13.0, plan section 11); the simulation's figure (case 59, a fixed heap) stays 10,640.

### Tests without hardware

`test/host_bt.c` cases 57 to 66 (the LE central plays an ATT client: discovery, writes, MTU exchange, Prepare and Execute Write, the notifications put together, indications confirmed or not; `app/commands.c` is linked for the bridge, with a made up unit behind it). Since 13.1 every case that makes a new bond puts the unit in pairing mode first (`BT PAIR 1`).

* 57: the scan response carries the UUID, the advertising data are unchanged; three services, Service Changed (indicate) with its CCCD, command (write, write without response) and reply (notify) with their UUIDs, handles and CCCDs; before pairing a write to command and to the reply CCCD get error 0x0F and a Write Command does nothing; the Service Changed CCCD is open; Just Works with bonding and its log lines; PING; LESTAT at MTU 23, 64 and 517, each notification at most MTU minus 3 bytes and all full but the last; an unknown line (`@@ERR not over BLE`), one of 97 and one of 96 bytes, a long write; `@@TBX BT LE` gives the same line.
* 58: a power cycle, then the stored key twice: encrypted without pairing, the re-encryption logged, PING answered without a CCCD write.
* 59: the same beside a classic A2DP stream with AVRCP up: advertising on with the stream, pairing, 22 lines answered, the stream clean, BTstack's heap peak (1,000 bytes or more below its size), the stored key again while the stream plays.
* 60: LE pairing beside a classic link alone (above).
* 61 (13.1): every allowed command (`TIME`, `GETTIME`, `STATUS`, `INFO`, `ALARM` list, `SET`, `RING`, `STOP`, `OFF`, `VOLUME`, `BRIGHT`, `HOUR12`, `COLOUR`, `MODE`, `ANIM NEXT|PREV`, `SETTINGS`) and eleven bad arguments of them, once over the serial link (`cmd_handle`) and once over LE: the same `@@` lines (the time values of `STATUS` and `GETTIME` masked), every reply in pieces of at most MTU minus 3, all full but the last; `STATUS` (4 lines, 364 bytes) in 19 notifications at MTU 23 and in one at MTU 517.
* 62: 32 refused lines (`UPDATE`, `BT ...`, `SLOT ...`, `SETTINGS RESET`, `ALARM RTC` in three forms, sounds, tests, flash, lower case, unknown, a line with `@@TBX `) answer `@@ERR not over BLE`, never reach `cmd_handle` and change nothing; two lines in one main loop pass: `@@ERR busy`, then the first one's reply; the `INFO` fields; `BRIGHT 13` over LE goes through `clock_set_bright` and one `settings_update` (saved by settings.c's rules, tested in `test/host_alarm.c`); a long write of `INFO`; the command's log lines stay out of the reply.
* 63: the pairing mode gate on a blank key region: an LE Pairing Request outside pairing mode gets Pairing Failed 03, no key, one log line; two more within 10 s refused without a line, one after 10 s logged again; a classic pairing gets IO_Capability_Request_Negative_Reply 18, no IO capabilities, no key, one log line; both work in pairing mode; pairing mode ending between a second phone's IO capabilities and its confirmation: BTstack's own negative confirmation, no key, one refusal line. 64: after a power cycle the stored key and the LE bond work outside pairing mode, no refusal.
* 65: Service Changed over six boots: the new bond stores version 1, no indication; version 1 again: quiet; version 2 (`bt_gatt_db_version`, a raised build): the indication for 0001..ffff, unconfirmed (the version stays 1), sent again at the next link and confirmed (version 2 stored); version 2 again: quiet; version 3 while another indication holds BTstack's one slot: `att_server_indicate` refused, retried at the next send slot once it is free (sent, confirmed, version 3 stored); version 4 with a second re-encryption while the indication waits for its confirmation: not started again, the late confirmation stores 4; version 5 with the central's indications off: nothing sent, version 5 stored; `BT FORGET` deletes the versions.
* 66: `STATUS` with 24 `@@IRQ` lines (995 bytes over the serial link): over LE its first 21 lines whole, then `@@ERR full`, one drop counted; the next `STATUS` whole again; lines with an LF in the middle (`x\n@@BRIGHT ok 3`), a TAB, 0x7F, a NUL in the middle and ESC: `@@ERR bad bytes`, never logged as a command nor parsed; CR LF at the end still taken off.

`test/check_bt_host.py` checks the `@@BTLE` form and lists LE_Set_Scan_Response_Data, IO_Capability_Request_Negative_Reply and User_Confirmation_Request_Negative_Reply among the commands not measured on the unit; `test/check_tbx_bt.py` checks `tbx.py bt le`; `test/check_tbx.py` runs `tbx.py info`, `bright`, `hour12`, `colour`, `anim` and their bad arguments over the serial link.

### Hardware step 13.1 (unit 1; install with `update.py`; the phone's bonds changed only with the user's OK)

| # | What | Pass |
|---|---|---|
| 1 | install, boot; the phone and the PC reconnect with their stored keys | no `refused: not in pairing mode` line for them; the phone's first LE reconnect logs `Service Changed sent` once (its 13.0 bond has no version), confirmed |
| 2 | `tools/ble.py cmd` from the PC (bonded over LE in pairing mode first): every allowed command, a few refused ones, `INFO` | the same lines as `tbx.py` over the serial link; `@@ERR not over BLE` for the others |
| 3 | a new pairing outside pairing mode (a second device, or the PC after `bluetoothctl remove`) | refused, one log line; works after the clock key held 6 s |
| 4 | the same commands while the phone streams music | stream clean, `heap=` in `bt le` about 440 bytes below 13.0's |
| 5 | **BBLib2 and IO_Capability_Request_Negative_Reply (0x0434)**: BBLib2 has never received it. With the unit out of pairing mode, a device without a bond (the PC after `bluetoothctl remove`, or the phone after Forget, with the user's OK) tries to pair 5 times in a row; then, with the phone connected: `tbx.py bt le`, an AVRCP volume change from the phone, an LE disconnect and advertising back on (`adv=on`), `tbx.py bt status` | each try refused (one log line per 10 s), no `@@BTNZ` line for 0434, no command slot held (the commands after it answer); if BBLib2 stalls on 0x0434, the fallback is to drop the phone's ACL link (`gap_disconnect`) instead of the negative reply (not built) |

### Hardware gate 13.0 (unit 1; install with `update.py`; the phone's bonds changed only with the user's OK)

| # | What | Pass / record |
|---|---|---|
| 1 | install, boot; `tbx.py bt status`, `tbx.py bt le` | radio on; `adv=on`; log `bt: le: advertising on (no LE link)` |
| 2 | nRF Connect: scan | `TimeBox-Dev` with the 128 bit service `9464d100-...` in its scan response |
| 3 | connect, discover | the database as above; `bt: le: connected ...` with the interval, latency, timeout; `bt le` link=up |
| 4 | write `PING` to command before bonding | Android asks to pair (error 0x0F), or record what it does instead (**R1, D6**: does Android bond LE on the shared dual mode address next to the classic bond?) |
| 5 | bond, then reply CCCD on, `PING`, `LESTAT` | `@@PONG`, the `@@BTLE` line with enc=1 bonded=1 keysize=16; record `mtu`, `interval`, `latency`, `timeout`, `dlen` |
| 6 | the same while the phone streams music (AVRCP up) | no `advertising on refused`, no `Not enough memory`, stream clean (`tbx.py audio`); record `bts=` peak and `heap=` free |
| 7 | disconnect, connect again (and once after a reboot of the unit) | `LE re-encryption with the stored key: status 00`, no new pairing, `PING` answered without writing the CCCD again |
| 8 | after 5 and 6: the unit's plus key, `tbx.py bt avrcp pause` | the phone follows: no command stall (R2) |
| 9 | 10 minutes connected with music | no `log lines left out` flood, heaps stable, drops 0 |

## Maintenance helper (plan 14)

Plan `../analysis/bt/14-unit2-plan.md`. A build variant for a closed unit (unit 2: no UART, no flash socket): the stock updater (`../tools/bt-ota.py`) installs it once; it then puts the flash layout right over the Bluetooth update link, and our normal firmware follows by a normal `update.py --bt`. The same helper is meant to rewrite the sound and animation regions later (a separate plan), because it never reads them.

**Build:** `MAINT=1 ./build.sh` (since plan 20 M8.4; the same as `env CTRL=own HOST=1 MAINT=1 ./build.sh`) -> `build/timebox-ownhost-maint.*`, the helper on our own controller (plan 20 M8.1). Until plan 20 M8.4 `BT=1 MAINT=1 ./build.sh` built the helper on BBLib2 (`build/timebox-maint.*`, build id suffix `-maint`, its BTstack objects in `build/btm/`; the last one is in `~/divoom/steps/bblib2-final/`). The helper on our controller: `build/timebox-ownhost-maint.*`, build id suffix `-ownhost-maint`, its objects in `build/own/` as the `CTRL=own HOST=1` build has them (the controller's still compiled with `-DMAINT=0`: nothing in `ctrl/` depends on the helper); `build.sh` refuses `MAINT=1` with `CTRL=own` alone. The two helpers have the same sources apart from the controller side (BBLib2 with the stage 1 glue of `bt/bt_hw.c`, or `ctrl/` with `drivers/mic.c`): device 2 is to move to the second, and BBLib2 is to leave the tree later. Both leave out clock, clock face, commands, media, font, voice, audio commands, SBC player, MP3 source and alarms and add `app/maint.c`; `check.py` section 14 proves the asset, audio profile and LE advertising functions are absent (for both helpers; sections 15 and 16 check the one on our controller as a `CTRL=own HOST=1` build, with classic set up without A2DP and AVRCP and without the `OWN` test commands: `own_cmd` and `ctrl_scan_setup` must be absent, `maint.c` answers `@@ERR maint OWN`), and in the helper `flash_read` refuses the asset ranges (0xE000..0x6BFFFF, 0xAC0000..0xC16FFF, 0xC20000..end). Figures of the helper on our controller (M8.1): 767,656 bytes; `.ctrl` + `.ctrl_ro` 53,472 + 12,000, 10,320 of 75,792 bytes left below 0x29B8B8 (no `ctrl_cmd.c` test commands); `.bt_host` + `.bt_host_ro` 103,056 + 21,488, `.bt_host_data` 40, 37,720 bytes left below 0x2C4A00; heap at link time 65,256 (floor 57,344). Without `.far` in that image, `check.py` section 3 lets three words of the controller's literal pools pass that are half a radio address (GCC computes a halfword register such as `TXF(b)` of `ctrl_link.c` as `(b + 0x278104) << 1`); in the other builds with our controller they happen to fall inside `.far_ro`.

**What runs:** stage 1 hooks, platform, screen, keys, power, flash layer and guard, BTstack with the RFCOMM update link only (A2DP and AVRCP refused, no LE advertising, no D7 reconnect), the trial confirmation of plan 11 (radio on whatever the setting; a helper installed by our updater must confirm or is reverted), the plus key slot swap at power on, the UART command line (STATUS, BTDUMP, KEYLOG, BT, SLOT; anything else `@@ERR maint`). Pairing: pairing mode (clock key 6 s), and while no classic key is stored during the first 10 minutes after the boot (`BT_MAINT_PAIR_MS`). Its `BT OFF` never changes the saved radio setting of the normal firmware. Screen: `MNT`, the slot letter (A, B, S for the stock slot 0x6C0000, ?), the last job letter with its two digit result (00 green, else the NAK number in red), a link mark and a moving radio dot.

**Jobs on the update link** (`platform/updstep.c` frame types 8..13, `app/slot.c` `slot_job`, one step per main loop pass):

| Job | `update.py --bt ADDR` | Build | What |
|---|---|---|---|
| LAYOUT | `--layout` | both | table entries, both table copies' CRC, XIP window, table PROG, PROGB, trial, what each program slot holds (stock id and CRC over 0xD26B0, ours and its build, blank, other) |
| SETUP | `--setup --yes` | both | as `@@TBX SLOT SETUP`: adds PROGB (slot B) and shortens LEAVE; refused (`why=leave`) unless LEAVE's used bytes are above 0x110000 (so BACK undoes it exactly); `done` if already set up |
| RELOCATE | `--relocate --yes` | helper | case B (the stock updater put the helper at 0x6C0000, golden names): copies the running image to slot A (any content there: the vendor's stock copy or an earlier partial copy, `was=` says which), reads both back, then one table op (the stock updater's name swap), reboot; a cut copy is retried by running it again |
| WRITE STOCK | `--write-stock GOLDEN.bin --yes` | helper | TARGET 1, the normal ERASE/WRITE/CRC frames into the PROG1 slot 0x6C0000 (not running), STOCK (CRC32 705f562a over 0xD26B0 bytes, `PROGV1.0.0.8`, 0xFF after), TARGET 0; `done` (nothing written) if the slot already holds the golden program |
| WRITE VOICE | `--write-voice IMAGE --yes` | helper | plan 15: TARGET 2 carries the new file's first 0x400 bytes, checked with `voicefmt_check` against the unit's VOICE table entry (golden offset and size; `update.py` reads it with LAYOUT first) before anything changes, and the unit keeps that header in RAM; then ERASE / WRITE / CRC go to 0x12A000 (bound 0x596000), **every WRITE below 0x400 is refused**: the host writes data only (sector 0 from 0x400); the VOICE job with arg 1 is the **commit**: the unit sums the data against the held header's sum and only then programs the header pages itself (last page first), reads them back and checks them (`sounds= default= list= head=written`, or `head=kept` when that header is there already); refusals `why=nohead\|sum\|head\|table`; arg 0 is a read only check (`--layout`). An interruption before the commit leaves the header pages blank: the normal firmware then shows the stock list and rings the beep (it also rings the beep when its background VOICE checksum is BAD) until the command is run again |
| BACK TO STOCK | `--back-to-stock --yes` | helper | from slot A or B: the golden 14 entry table (0x6C0000 must hold the golden program); from the stock slot (case B): only the name swap back, if slot A starts with the stock id (any version); reboot, stock runs |

Guards (`platform/flash.c`): the helper's write region is set once at boot (slot A while it runs from the stock slot, the stock slot while it runs from A or B) and dropped after any table write but SETUP; the table ops RELOCATE and BACK may change only the names of entries 4..7 (BACK also the count, entry 14 and LEAVE's size and used bytes, `maint_kept`); the normal build refuses both in `flash_table_check` and answers `maint` to the helper jobs before touching flash. NAK reasons added: `maint` 18, `stock` 19, `running` 20, `content` 21, `done` 22, `voice` 23 (plan 15). Plan 15: `flash_voice_erase` / `flash_voice_write` (helper only) are limited to [0x12A000, 0x6C0000), and the helper's asset read refusal has one exception: whole reads inside that range (the writers' verify, the update link's blank check and CRC, the VOICE check).

**Tests without hardware:** `test/host_slot.c` groups 9 and 10 (built for BT=0, BT=1 and the helper: every job and refusal, interrupted RELOCATE copies and their retry, byte exact tables against the golden dump), `test/host_store_units.c` `test_slot_table_maint` (the RELOCATE and BACK builders, SETUP/BACK round trips), `test/host_upd_units.c` `test_jobs`, `test/check_updbt.py` `test_maint` (`update.py` end to end through the whole case B route), `test/check_bt_ota.py` (the stock updater client against a device model); the helper on our controller: `test/host_ownhost.c` built with `-DMAINT=1` (`build/host_ownhost-maint`, with the real `platform/updstep.c` and `updproto.c`): the radio start at boot with the saved setting off, the random generator's first seed before it, no LE advertising, a new phone pairing in the window (no classic key stored, no pairing mode) and another refused once a key is stored, no Audio Sink SDP record, the update link's Serial Port record on channel 7, AVDTP and AVCTP refused, the update link opened by hand over RFCOMM from the bonded phone (READY v2 with both slots and the build, a PING answered, closed when the phone leaves), BT OFF and BT ON leaving the saved setting alone, and after `BT FORGET` the window's end at 10 minutes with a new phone refused. Not host tested: the BBLib2 helper's Bluetooth trims and its pairing window (`check.py` symbol checks only), `app/maint.c` screen and keys, the jobs over the link on our controller (they are the same code as on BBLib2, tested in `host_slot` and `check_updbt.py`).

## Sound effects (plan 16 D7)

Four short tone sequences, played through the beep path of block 6 (`drivers/audio_src.c`, beeps 8 to 11), so they work with the radio on: a beep needs only the 8 KiB ring (as the key click), while MP3 needs the decoder (28 KB, 17.8 KB with the mono decoder of plan 18, which leaves too little room for effects beside the radio). If the ring cannot be allocated the effect is skipped (`fx: <name> skipped (start failed)`). None of them is in the maintenance helper.

| Effect | Notes (22050 Hz mono, level 8000 before the volume) | Length | When |
|---|---|---|---|
| on | C5 523 Hz 100 ms, E5 659 Hz 100 ms, A5 880 Hz 220 ms (rising) | 420 ms | after the self tests at boot, only if they passed (`main.c`) |
| off | A5 880 Hz 100 ms, E5 659 Hz 100 ms, C5 523 Hz 220 ms (falling) | 420 ms | `clock.c` power_off, after the alarm and the player are stopped, before the screen and the power go |
| connect | E5 659 Hz 90 ms, B5 988 Hz 170 ms (rising) | 260 ms | a phone's classic link is encrypted |
| disconnect | B5 988 Hz 90 ms, E5 659 Hz 170 ms (falling) | 260 ms | that link goes down while the radio runs |

Each note has the 5 ms fade of every tone. The level is the volume setting through the player, as the key click. An update reboot also plays "on" (a normal boot).

**The gate** (`aud_fx_gate` in `drivers/audiologic.c`, host tested for all 64 input combinations; `app/effects.c` fills it in): the key click setting must be on (no new setting; it is off by default); and no alarm ringing, no alarm pause, not on the charge page (display dark), no A2DP stream (`bt_host_streaming`), the player not busy (`audio_busy`, which covers the key click, an alarm tune, a prompt, a tone). An effect that is refused is skipped, never queued; the log line says why (`fx: connect skipped (busy)`). `clock.c` power_off reads the alarm state before it stops the alarm, so the power key held during a ring makes no sound.

**Unit off** waits for its sound (`effect_off`, pumping the main loop because the ring is refilled from events): at most 1200 ms until the player is no longer busy, then 130 ms for the ring to play out (the ring holds up to 93 ms). With the key click off, or over an alarm, it does not wait at all. In the charger case (the unit stays on) the same sound plays, then the display goes off.

**Bluetooth** (`bt/bt_host.c`, `fx_link`, from `on_hci`, not in MAINT builds): *connect* at the first `Encryption_Change` (on, status 0) of a classic link while the radio is on, once per link (a key refresh sends the event again); *disconnect* at its Disconnection Complete, after the stream has been stopped by the same event (so a phone walking away during music gives the stream's fade, then the falling notes). Silent: the app's LE link (also its encryption event); the update host (`bt_port_is_update_host`: its links, and a device that became the update host while connected, which is silent on the way out; its very first link, before the unit knows it, is heard once on the way in); every link that ends because the radio goes off, which is the rule for "turned off on purpose": BT OFF, an alarm's radio pause, update mode, power off, a soft reset (`host_down` sets the state to stopping and forgets the link before the disconnections arrive). A link lost by the phone, the range or a supervision timeout is heard.

**Test command** (serial link only; not in the app's BLE allow list): `@@TBX EFFECT ON|OFF|CONNECT|DISCONNECT` answers `@@EFFECT ok <name>` or `@@EFFECT err <reason>` (`keyclick off`, `alarm ring`, `alarm pause`, `display off`, `streaming`, `busy`, `start failed`); `tools/tbx.py effect on|off|connect|disconnect`. It uses the same gate, so set `tbx.py keyclick 1` first. It plays the sound only (OFF does not power off).

Tests: `test/host_audio_units.c` (the notes, rising and falling, under 0.6 s, no rests, the 64 gate combinations); `test/check_audio.py` with `test/host_audio.c` (the command, each effect as its beep, a second effect refused while one plays, ring, pause, display off, a tone playing, bad words, the unit off wait bounded and absent with the key click off or over an alarm); `test/host_bt.c` case 67 (connected after the encryption and once, disconnected, key click off, player busy, alarm ring, LE link, BT OFF, stream playing, link lost under a stream, the update host).

## Hardware test procedure

Keep a verified backup of the chip before writing it. Setup as for hello (notes 3.6, 3.6.1): RP2040-Zero on the PC running pico-serprog, in-circuit wiring including **WP# to GP6 and HOLD# to GP7**, AK1052 RESET (pin 3) to GP1, battery and USB disconnected.

**State of the chip.** Since hello, the file table sector (0x6000) has PROG and PROG1 swapped, so stage 1 already boots whatever is in the PROG1 slot. Only the `prog1` region needs writing now. If unsure whether the table was reverted after hello, read it first (read only):

```sh
distrobox enter divoom-fw -- flashrom \
  -p serprog:dev=/dev/serial/by-id/usb-TinyUSB_TinyUSB_Device_123456-if00,spispeed=8M \
  -c FM25Q128 -l ~/divoom/timebox/flash-layout.txt -i filetable \
  -r ~/divoom/timebox/table-read.bin
dd if=~/divoom/timebox/table-read.bin bs=4096 skip=6 count=1 2>/dev/null | sha256sum
```

`make-flash-patch.py patch` prints both hashes: swapped (PROG = PROG1 slot) `7160eba2e452b4346133844825a0dfb64107c9c9093daa9c66da902abf6b4e81`, golden `8d2daa30a59be0ac94af67ed75ddba20279c71ff87723e5bfe7a21ed727e9ff3`.

1. Build and check here: `firmware/build.sh`, `firmware/check.sh`, `uv run --script tools/make-flash-patch.py patch firmware/build/timebox-ownhost.bin`.
2. Copy `flash-timebox-ownhost.bin` (as `flash-timebox.bin`, the name below), `flash-layout.txt` and `SHA256SUMS` to `~/divoom/timebox/` and run `sha256sum -c --ignore-missing SHA256SUMS` there (the file also lists other outputs of the build directory).
3. **Table swapped (normal case): write the program slot only.**
   ```sh
   distrobox enter divoom-fw -- flashrom \
     -p serprog:dev=/dev/serial/by-id/usb-TinyUSB_TinyUSB_Device_123456-if00,spispeed=8M \
     -c FM25Q128 -l ~/divoom/timebox/flash-layout.txt -i prog1 \
     -w ~/divoom/timebox/flash-timebox.bin
   ```
   flashrom verifies the whole chip against the image (without `-N`), which also proves the table is the swapped one and everything else is golden. Because the table already points at PROG1, there is no bootable fallback while this write runs: if it is interrupted or does not verify, write the `filetable` region from golden (step "How to revert"; the vendor PROG at 0x6C0000 is never touched, so the stock firmware boots), then repeat. The more cautious order (table to golden, then prog1, then table swapped) costs two extra sector writes and is not needed with this recovery path.
   **Table golden (reverted after hello):** write `prog1` first, then, only if it reported VERIFIED, `-i filetable` from the same image (the hello order).
4. Remove the programmer and the reset short. Bench supply on VBAT, 3.8 to 4.0 V, current limit about 500 mA.
5. UART0: AK1052 TX0 pad to the debugprobe UART RX (GP5), GND to GND, 115200 8N1. Attach after power on if the probe loads GPIO6 (boot strap).
6. Hold ONOFF, switch the supply on, release after the digits appear (the unit stays on, as with hello). Capture the log for at least 30 s.
7. Watchdog test (separate flash cycle, optional): build with `WDT_TEST=1`, `make-flash-patch.py patch firmware/build/timebox-wdttest.bin`, write `flash-timebox-wdttest.bin` the same way, capture the log across at least one reset. Afterwards write the normal image again.

## How to revert

File table first (one sector; this alone boots the vendor PROG again, because slot A at 0x6C0000 is never touched), then optionally the program slot:

```sh
# file table back to golden: stock firmware boots again
distrobox enter divoom-fw -- flashrom \
  -p serprog:dev=/dev/serial/by-id/usb-TinyUSB_TinyUSB_Device_123456-if00,spispeed=8M \
  -c FM25Q128 -l ~/divoom/timebox/flash-layout.txt -i filetable \
  -w ~/divoom/dumps/timebox-<date>-golden.bin
# optional: PROG1 slot back to golden too (makes the whole chip identical to golden)
distrobox enter divoom-fw -- flashrom \
  -p serprog:dev=/dev/serial/by-id/usb-TinyUSB_TinyUSB_Device_123456-if00,spispeed=8M \
  -c FM25Q128 -l ~/divoom/timebox/flash-layout.txt -i prog1 \
  -w ~/divoom/dumps/timebox-<date>-golden.bin
```

`build/flash-revert.bin` (identical to golden, made by `make-flash-patch.py revert`) can be used instead of the golden file. To go back to hello: `git checkout hello-v1`, build, and write `prog1` as above.

## Expected UART0 log

`x` = value not known in advance, `<id>` = build id, time stamps approximate. Values from the hello run are given where the same register is read. The stage 1 output before `INIT` is not known.

```
INIT000000a0
tb: hook 0x22F468 BOARD mapper (nothing to map)
tb: hook 0x22F378 heap init (own heap is set up later)
tb: hook 0x29B8B8 DrvLib init, timer A ctrl before=00000000
tb: timer A ctrl=4c1e8480
tb: timer A count=003ffffe then 001exxxx
tb: CHIPID=20150104
tb: hook 0x22E488 callback store, ignored cb=0023f0cd
[    0.000] TIMEBOX clock demo <id>
[    0.00x] cpu: cpsr=x0000053 sctlr=0005xxxx (V=0, vectors at 0x00000000), sp=0081ecxx
[    0.0xx] irq: at entry 0x401000=00000001 0x401004=00000000; all masked, FIQ off
[    0.0xx] wdt: at entry 0x400048=403exxxx; vendor start(6): 4xxxxxxx       (bit 30 set)
[    0.0xx] ram: .bss 00805ce8..0080be10, heap 0080be58..0081d000 (70056 bytes), svc stack 0081d008..0081ed00
[    0.0xx] upd: thunk 0x8011bc literal 00209e19 -> 00805011 (upd_s1_no_audio)      (address of the current build)
[    0.0xx] upd: UART0 0x430000=30xxxxxx +4=xxxxxxxx +8=xxxxxxxx +c=00000000, 0x400070=xxxxxxxx, RX L2 id 8: ok 1 slot x addr 0081fxxx size 128
[    0.0xx] upd: UART0 RX on (polled, IRQ line 2 masked): +0=30xxxxxx +4=14cxxxxx +8=02xxxxxx +c=0000081f, ring 0081fxxx index x; waiting for "@@TBX UPDATE"
[    0.0xx] flash: reads anywhere through stage 1 (IRQs off per 1024 byte chunk); erase/write only 00c1c000..00c1ffff (settings store), erase path patch in place
[    0.0xx] bt: image ok: 9 ranges, 166916 bytes of BBLib2 at their vendor addresses, 0 bad (CRC32 in xxxxx us); not initialised (stage 0)
                                                                     (BT=0 build: "bt: image off (BT=0 build, no BBLib2)")
[    0.0xx] power: PLL 0x400004=0802000f
[    0.0xx] power: 0x4000cc before=898b4188
[    0.0xx] power: 0x4000c8 before=2ea4005c
[    0.0xx] power: pmu init core, 0x4000cc=898b7188
[    0.0xx] power: pmu ldo33 select done, 0x4000cc=898b7188
[    0.0xx] power: sys regs init done, 0x4000c8=2f8f405c
[    0.0xx] power: power on check part done, 0x4000cc=898b718a
[    0.0xx] power: GPIO14 high, 0x401028=00004000
[    0.0xx] screen: GPIO13 high, 0x400074=80000000
[    0.0xx] screen: UART2 open 230400, result=00000001
[    0.0xx] screen: UART2 0x432000=00f40103
[    0.0xx] screen: pin mux 0x400074=80000140
[    0.0xx] screen: GPIO15 high, 0x401028=0000e000, GD32 booting
[    0.1xx] tick: preflight, reload 9, 20 pending flags in 20000 us, 0x400038=4c000009   (19..21 for 1 kHz)
[    0.1xx] tick: 0x401008 before=xxxxxxxx, at first flag=xxxxxxxx, after its ack=xxxxxxxx
[    0.1xx] tick: polled estimate 1000 Hz (expected 1000)
[    0.1xx] irq: vector page 0x00: xxxxxxxx xxxxxxxx xxxxxxxx xxxxxxxx
[    0.1xx] irq: vector page 0x10: xxxxxxxx xxxxxxxx xxxxxxxx xxxxxxxx
[    0.1xx] irq: CPU IRQ vector loads pc from 0xxx = 00800018            (only if the ROM uses ldr pc)
[    0.1xx] irq: redirect written: 0x800014=00201378 0x800018=e51ff00c 0x800af4=e51ff004 0x800af8=00201378
[    0.1xx] irq: lines 19, 20 enabled, 0x401000=00180000, first IRQ after xxx us   (at most about 1000)
           ... block 5 settings: lines, block 4 boot lines (keys:, battery:, rtc:), block 5
               media: lines (sections "Block 4 expected log", "Block 5 expected log");
               the time stamps below move by about 0.3 s plus the index scan
[    0.1xx] selftest: start
[    0.1xx] PASS irq-redirect: 0x800018=e51ff00c 0x800014=00201378 (irq_entry 0x00201378), x IRQ entries, tick mode irq
[    1.1xx] PASS tick-rate: 1000 ticks in 100xxxx us of timer A = 99x.xxx Hz (expected 1000 +-1%), reload 9
                                                                     (999..1001 ticks, 990.000..1010.000 Hz passes)
[    3.2xx] PASS uptime-wrap: x samples over 2100xxx us, 1 counter reloads, 1 wrap IRQs, 2100 ticks, 0 expected backwards: 0, largest step x us
                                                                     (1 or 2 reloads and wrap IRQs; ticks 2079..2121)
[    3.2xx] PASS evq-isr-post: posted in mode 12 at tick x, dispatched in mode 13 with arg x after x us
[    3.2xx] PASS timer-oneshot: 50000 us requested, fired after 50xxx us (allowed +0..3000), callback in mode 13
[    3.4xx] PASS timer-periodic: 10 of 10 firings every 20000 us, intervals 19xxx..20xxx us, last after 200xxx us (allowed 200000 +0..3000), callbacks in SVC mode only: yes
[    3.4xx] PASS heap: first fit reused the freed hole: yes, all merged back: free 70056 largest 70048 in 1 block, total 70056, peak 632, oversize refused, double free refused, check 0
[    3.4xx] PASS watchdog: 0x400048 4xxxxxxx, 5 ms later without feed 4xxxxxxx (counter x), after a feed 4xxxxxxx, x feeds so far
[    3.4xx] selftest: 8 of 8 passed
[    3.4xx] screen: GD32 had 3xxx ms since GPIO15
[    3.4xx] screen: cmd type 1 value 40
[    3.5xx] screen: cmd type 4 value 0
[    3.5xx] screen: cmd type 2 value 1
           ... rtc:, keys:, clock: lines of clock_start (section "Block 4 expected log")
[    3.5xx] main: display at 4 Hz, keys every 20 ms, battery every 2 s, RTC sync every 60 s, settings check every 1 s, heartbeat every 5 s, main loop
[    5.0xx] hb: up 5.000 s, ticks 48xx, irq19 2 irq20 48xx entries 48xx spurious 0 (lines 00000000)
                                                                     (ticks count from the IRQ start at about 0.15 s; irq19 2 or 3)
[    5.0xx] hb: events posted xxxx dispatched xxxx dropped 0 max depth x, loops xxxx idle xxxx, frames x, log drops 0
[    5.0xx] hb: heap used 0 free 70056 largest 70048, wdt feeds xxxx reg 4xxxxxxx, stack svc xxx/7416 irq xx/876 bytes, canaries ok
[    5.0xx] hb: upd rx on, bytes 0 ignored 0 magic 0 cmds 0, ring index x, status flags seen xxxxxxxx, status xxxxxxxx
[    5.0xx] hb: irq off max xxxx us (crit xxxx us at 00xxxxxx, flash xxxx us), isr max xx us line xx, entry max xx us; line:count/max us 19:x/xx 20:xxxx/xx
[    5.0xx] hb: bat xxxx mV (raw xxx) xx % level x, charger x, charging x, aux xxxx mV; adc timeouts 0
[    5.0xx] hb: keys adc xxxx mV raw xxxx class -1, onoff 0, events 0, learn xx s; page boot, bright 40 %, time <time or none>; ana reads xx writes x timeouts 0 errors 0
[    5.0xx] hb: flash reads xxx (xxxxxx bytes) erases 0 writes 0 retries 0 refused 0 errors 0, IRQs off max read xxx erase 0 write 0 us
[    5.0xx] hb: mode clock, anim 1 stopped, frames raw 0 encoded 0 bad 0 loops 0, index none; settings seq x saved
[   10.0xx] hb: up 10.000 s, ticks 98xx, ...                           (every 5 s; ticks and irq20 grow by 5000 +-1 %)
```

Addresses (0x00201378, .bss end, heap size) are those of the current build; `check.py` and `timebox.sym` give them for any build. `WDT_TEST` builds add ` (WDT_TEST: feeding stops at 20 s)` to the banner, then at 20 s:

```
[   20.0xx] wdt-test: feeding stopped, 0x400048=4xxxxxxx; the last wdt-test line before the stage 1 INIT line gives the timeout
[   20.1xx] wdt-test: 100 ms without feed, 0x400048=xxxxxxxx
[   20.2xx] wdt-test: 200 ms without feed, 0x400048=xxxxxxxx
...
INIT000000a0                                                            (watchdog reset)
```

Failure signs: `upd: ... NOT patched` or `updater off`, any `FAIL` line, `selftest: x of 8 passed, FAILURES above`, a `tick: WARNING`, `irq: ... refused`, `irq: no tick IRQ reached irq_entry`, `spurious` other than 0, `canaries BROKEN`, `pinmux:` lines, `tb: EXC` lines, or any line between the time stamped lines without a time stamp (it would come from stage 1 `boot_error_print` 0x802854).

## Expected display

Brightness 40 % (GD32 level 6 of 15), orientation 0 (x to the right, y down, as confirmed with hello). Black for about 3.8 s after power on (self tests, GD32 boot), then for 5 s the boot page:

* row 1: a green 4 pixel bar that steps left to right four times per second (quarter q at x = 4q..4q+3), restarting at the left on every new second;
* rows 3..7: the uptime in seconds, four white digits in a 3x5 font at x = 1, 5, 9, 13 (`0003`, `0004`, ...), counting once per second, wrapping at 9999;
* rows 9..13: the build number in blue, centred: the commits since the tag `platform-v1`, as in the build id (`platform-v1-273-g37815cc` shows `273`; the app shows the version as `1.273`); `build.sh` takes it from the build id (`BUILD_NUM`), and an id without it (a plain commit, `nogit`) shows nothing;
* row 15: a full green row if all 8 self tests passed, red if any failed.

Then the clock (section "Clock app"): `--` over `--` in red until the RTC holds a valid time (`tbx.py time-sync`), else HH over MM with the seconds bar on the bottom row.

Boot page frames are 118 bytes (5 colours, 3 bits per pixel), clock frames 83 (4 colours, 2 bits per pixel, faces 0, 1 and 5), each followed by at least 20 ms of idle line: 4 per second on the boot page, on the clock and status pages only when the picture changes (once per second at most for the clock) and at least every 5 s.

## What to check on hardware

1. The log matches the expected log; all 8 `PASS` lines; the green status row.
2. The `irq: vector page` lines and the `CPU IRQ vector loads pc from` line (how the ROM forwards the IRQ vector; closes 01-boot.md open question 1).
3. `tick:` preflight count and the `tick-rate` line: the real timer B rate (expected 1000 Hz). If the preflight rescaled the reload, note both numbers.
4. The `watchdog` self test line (counter direction and change in 5 ms) and the `reg` value in the heartbeat; with the `WDT_TEST` image, the time from `feeding stopped` to the reset.
5. The digits count at one per second against a stopwatch over 60 s; the bar steps four times per second.
6. Heartbeat: `spurious 0`, `dropped 0`, `canaries ok`, stack high water marks well below 7416 and 876 bytes, `idle` close to `loops` (WFI works), `ticks` growing by 5000 within 1 % from one heartbeat to the next.
7. The unit stays on after ONOFF is released and runs for several minutes without a reset (no `INIT` line after the first).
8. Updater, step by step (first install of this build with `tools/flash-prog1.sh`, then the battery back on):
   1. Boot log: the `upd: thunk` line shows `00209e19 -> 00805011` without `NOT patched`; the `upd: UART0` lines give `ok 1`, size 128 and the register values (record them: first readings of UART0 RX).
   2. RX alone, no update: `printf 'hello world
' > /dev/serial/by-id/usb-TinyUSB_TinyUSB_Device_123456-if02` (the port at 115200, e.g. after `stty -F ... 115200 raw`); the next heartbeat must show `bytes 12 ignored 12 magic 0` and a new ring index. If bytes stays 0, RX does not work: note `status flags seen` and the `+4` / `+8` / `+c` values, and do not try an update.
   3. `update.py --dry-run`: READY with the running build id, `the slot holds this image` (the slot holds the same build), ABORT, then a fresh boot of the same build: proves frames, CRC read back and the reset.
   4. A real update with a second build (e.g. `BUILD_ID=upd-test-2 firmware/build.sh`): the full output above, `-v` for the device times of every erase and write (`us=`).
9. Block 4: the steps of "Hardware test plan, block 4", in that order.
10. Block 5: the steps of "Hardware test plan, block 5", in that order (reads first, the first settings write in step 5).

## Assumptions and risks (most important first)

1. **IRQ vector forwarding by the boot ROM** (not dumped). The redirect assumes the CPU executes the word at 0x800018 (or a mirror of it) for an IRQ; the vendor's relative vector branches support that. If it is wrong, no IRQ reaches `irq_entry`: the firmware detects it within 20 ms, masks the lines, runs polled and logs the vector page; the display still counts, the status row is red.
2. **Timer B rate** (1 ms inferred, not measured before). Guarded by the preflight rescale and measured by the self test; deadlines do not depend on it.
3. **Timer B pending flag bit 29 and the ack** (timer A's layout assumed for B). The ack is the vendor's own (0x8020B0), so the IRQ status should clear. If it did not, the IRQ would storm: the log would stop after `irq: redirect written` and the watchdog would reset the unit in a loop.
4. **Watchdog semantics** (inferred from use and two readings). The feed is the vendor read modify write; t = 6 is the vendor value; the timeout is unknown but must exceed the stock firmware's longest blocking path. The longest gap without a feed here is one log line (about 17 ms) or the 5 ms pause in the self test. Before the firmware starts it, the ROM's watchdog is running with unknown settings (as with hello, which stopped it within a few log lines).
5. **Vector page probe** reads addresses 0x0..0x1C (and one ROM literal). A data abort there is caught and reported. A bus access that never completes would hang until the watchdog resets the unit (log stops after `tick: polled estimate`).
6. **WFI** with CPSR I set, as the vendor (plain `mcr c7, c0, 4`). Linux on some ARM926 parts disables the I cache around WFI as an erratum workaround; the vendor code does not, and neither does this firmware.
7. **Stage 1 time base not advanced** (0x803954): stage 1 internal 10 us poll steps can end early once per 2 s; harmless timeout shortening, as with hello.
8. **Torn reads of timer A** are filtered (two equal reads); a missed wrap would add 2 s, the `uptime-wrap` test and the tick comparison would show it.
9. **Stack fill**: the IRQ stack region 0x81FC94..0x81FFFF is filled at boot; it shares the page with unused entries of the stage 1 L2 page table (entries in use end at 0x81FC84, checked in `boot_mmu_setup`); the fill word has the low two bits clear (a fault entry).
10. **GD32 timing**: at least 1000 ms after GPIO15 before the first packet (about 3.5 s in practice), commands padded with 32 zeros, frames with 31, only flag 0 frames, type 5 only right before power off (as the vendor), at least 20 ms idle after each packet.
11. **Pin mux ports are reduced** to the vendor rows hello, block 4 and block 6 need (rows 19, 23, 24, 30, 35, 40, 45, 55; checked byte for byte by `check.py`); other pins log `pinmux:` and do nothing.
12. **UART0 probe on GPIO6** (boot strap): attach RX after power on if the unit does not boot with the probe attached.
13. **File table state**: writing only `prog1` assumes the table is still swapped from hello; check it first if unsure (above).
14. **UART0 RX path** (never used on this unit before; register steps copied from the vendor UART2 RX, inferred to hold for UART0): if bytes do not appear in the heartbeat the updater cannot be entered, nothing else is affected. If the RX DMA advances only in whole words or on a timeout flush, a magic line can sit unseen until more bytes arrive: `update.py` repeats the line up to 5 times, and frames are always a multiple of 4 bytes long.
15. **RX ring of 128 bytes, no overrun flag**: more than 128 bytes between two polls are lost (normal mode only while a log line or a self test blocks; update mode never, the host waits for each reply). Lost bytes only cost a retry.
16. **Erase wait limit**: `hw_flash_wait_ready` gives up after 100,000 status reads, possibly before a 64 KiB erase ends; the updater retries and reads back. If it still fails, ERASE answers `NAK flash`, the host retries the frame.
17. **Reset by `hw_wdt_start(0)`** (vendor soft reset, t = 0 immediate inferred): if t = 0 is not immediate the unit still resets by the watchdog, later.
18. **Exceptions in update mode** go to the flash resident handlers at 0x26EF34 / 0x26EE24 / 0x26EE5C (the stage 1 vectors are not redirected), which may be erased by then; the unit then hangs until the watchdog resets it, into a possibly broken slot (recovery: battery off flashrom). Update mode only runs code checked by `check.py` and tested on the host.
19. **Stage 1 `boot_print` clears CPSR I** in update mode (0x800C58); all lines stay masked in 0x401000 and the loop sets I and F again on every pass.

Block 4, most important first:

1. **Power off does not cut power, or cuts it in a way that matters** (0x4000CC bit 0 as the power down request is inferred; never run by this firmware before). Mitigated: the exact vendor register order; a log line before the write; after 2 s still running the firmware logs it and resets. If the cut were partial (rails half off), the watchdog (start(7)) still resets.
2. **Charger detection wrong** (GPIO20 level, its meaning from the vendor code only): a wrong 0 with USB plugged would power off instead of the offline charge page; the unit is then still charging through the PMU *(inferred: autonomous)* and the power key boots it. Step 5 of the test plan checks the pin before any power off.
3. **RTC latch semantics** (reg 0xD bit 4, inferred): if the time registers freeze after the first latch, the clock keeps the software time (logged `RTC NOT advancing`); the RTC set (`@@TBX TIME`) would still work through the apply bit.
4. **Analog bus enable** (0x400068 bit 24 inferred): the raw dump before the enable may time out (10 ms, logged); everything after the enable copies the vendor.
5. **`hw_rtc_init(0)` writes at boot** (reg 8 bit 0, reg 0xF bit 13): the stock firmware does both on every boot; meaning of reg 8 bit 0 not known.
6. **Key codes of the physical buttons** unknown except ONOFF = 6, code 3 = the button seen as `[KEY:60,n]`, code 0 = the mass boot button; the brightness down key (code 1) may not exist on this unit: then only up works until the mapping is changed (`app/clock.c` KEY_* defines).
7. **ADC side effects**: each reading switches the converter enables as the vendor does; the VBAT reading leaves 0x4000C8 bit 19 cleared (vendor too). The key scan does six conversions every 20 ms (the vendor scans on a pin IRQ), more converter activity than the stock firmware; no effect is known.
8. **Power key at boot**: the key held while switching on is ignored until released, so a power off cannot follow the power on hold; if ONOFF read stuck at 1, the power key would never work (visible as `onoff 1` in the heartbeat).
9. **Log load**: the learning log (first 60 s) can add up to about 10 lines per second while a button is moving; each line blocks the main loop for 5 to 9 ms. Host commands are retried by `tbx.py`.
10. **Command 5 on the offline charge path**: after it only a reset brings the display back (by design, as the vendor); the power key press resets.

Block 5, most important first:

1. **Returning into the flash window while the chip is busy.** The stage 1 erase and program routines give up after 100,000 status reads; the RAM wrappers retry up to 8 (erase) or 3 (program) times before they return. If the chip were still busy after all of them, the return would execute garbage and the watchdog would reset the unit (the old settings record stays valid). The vendor calls the same routines from flash code, so one wait normally covers an erase *(inferred)*; step 5 of the test plan measures the real times.
2. **The settings region** is chosen by the evidence above (no vendor code derives an address in it); if some vendor path not found statically wrote there, the store would only see invalid pages and fall back to older records or the defaults. After the first save the chip no longer equals golden in 0xC1C000..0xC1FFFF, so whole chip flashrom verifies report it.
3. **Animation boundaries in MOVIE** are inferred (time changes at flag 0 frames); an animation with varying frame times shows as several. Playback is correct either way: every animation starts at a flag 0 frame.
4. **The GD32 model** (palette capacity rule from the decompile) decides when frames go unchanged; if the real GD32 dropped an append the model accepts, the picture would be wrong until the next flag 0 frame (step 4 watches for it). In the golden dump every frame is a case the decompile handles.
5. **Interrupts off during flash calls**: lost ticks and late timers during an erase (once per 16 saves), possible UART0 RX loss during it; uptime exact below 2 s per call.
6. **Main loop blocking**: each frame send busy waits for its wire time plus the 20 ms GD32 gap (up to about 45 ms for the longest MOVIE frame), so the anim and text modes keep the main loop busy about a third of the time; host command bytes wait in the 128 byte RX ring meanwhile.
7. **Wear**: at most one write per 30 s, one erase per 16 writes; a stuck key or a host script changing settings continuously costs about 45 erases per sector per day.

Block 6, most important first:

1. **Amplifier pin and polarity** (BOARD gpio[3] = GPIO17, active high, from `hw_pa_enable` 0x204074; GPIO24 on the "variant" the vendor picks from ADC channel 2): if the rule's readings mean something else on battery, the wrong pin is driven (an output level on an unknown pin). The boot log shows the readings and the choice before any write; `AUDIO PA` switches without reflashing.
2. **Line 0 semantics** (the status bit clears when 0x410000 bit 16 is cleared, inferred from the vendor ISR; the vendor runs with line 0 enabled all the time): if it stays set or fires for UART activity, the storm guard masks the line after 1000 IRQs without a completion and the player polls (audible gaps at high rates while the main loop logs). If bit 16 were cleared by the hardware itself, the IRQ test would never see a completion: the 30 ms rule switches to polling, whose test only needs bit 13 clear.
3. **DAC bring up from a state stage 1 leaves** (the vendor runs it after its own boot path, which this firmware copies only in part; clock and reset of module 5 are done here as the vendor). A latch bit that never clears aborts the sound with a log line instead of hanging.
4. **Clicks**: HP ON with the output shorted, VCM pulses and the amplifier order are copied; the amplifier goes on 20 ms into the silence (the vendor: just before the first block). Step 6 of the test plan listens for it.
5. **Underruns during long main loop work** (frame sends up to 45 ms, a settings erase with every IRQ masked: the save waits while a sound plays, but the power off flush does not): at 48 kHz the ring (43 ms) can run dry; the DMA then plays silence. What the DAC outputs if its L2 buffer runs empty (only when IRQs are masked longer than a block) is not known.
6. **Write through RAM** (page flags 0xFFA): the DMA reads the ring after a write buffer drain only; if the pages were write back, blocks would play stale data (the vendor's whole cache clean would then be needed: one call in `aud_hal_dma_start`).
7. **0x480000 = 0x13 / 0x480004 = 0x2F** are copied without knowing their meaning (05-audio.md open question 1).

## The flash image (tools/make-flash-patch.py)

* `patch [bin]` (default `firmware/build/timebox-ownhost.bin`; `firmware/build/timebox.bin`, the BBLib2 build, until plan 20 M8.4): PROG1 slot 0x7A0000..0x87EFFF = the bin padded with 0xFF; file table sector 0x6000..0x6FFF with the vendor OTA swap `fs_ota_swap_slot_names` 0x2006A4 ported (4 bytes change: 0x608A, 0x60AA, 0x60CA, 0x60EA); writes `flash-<bin name>.bin`, `flash-layout.txt`, `SHA256SUMS`; prints the changed sectors (0x6000 and 0x7A0000..0x872FFF) and both table sector hashes.
* `revert [image]` (default `build/flash-timebox-ownhost.bin`, the default patch output): copies both regions back from golden and requires the result to equal golden.
* `check [bin]`: both in memory, nothing written. Every mode checks the golden SHA-256 and table entries and that every byte outside the two regions equals golden.

`build/flash-layout.txt`:

```
00006000:00006fff filetable
007a0000:0087efff prog1
```

## Clock colours and fonts (plan 16 D2, D3, D8)

Settings record version 7 (38 bytes: the 29 bytes of version 6, then hour colour auto flag and R, G, B, minute colour auto flag and R, G, B, font). Defaults: hour auto (the colour of the hour), minute white, font 0. A record of version 6 or older loads its clock colour (byte 4, written 0 from version 7) as the hour colour (0 auto, 1..6 the key menu preset's RGB), the minute white, font 0; the store's power cut rules are unchanged. The key menu still steps the hour colour through the presets (a custom colour counts as auto, so the next is white).

Commands (also over the app link): `COLOUR` (answers without a change), `COLOUR n` (0..6, the hour), `COLOUR HOUR|MINUTE AUTO|RRGGBB`, all answering `@@COLOUR ok hour=<auto|RRGGBB> minute=<auto|RRGGBB>` (hex upper case); `FONT [n]` answering `@@FONT font=<n> name=<name> count=5` (classic, bold, slim, rounded, segment). `INFO` ends with `hourc=<auto|RRGGBB> minc=<auto|RRGGBB> font=<n>` (`colour=` stays: the hour colour as a preset number, 0 for auto or a custom colour).

## Automatic brightness (plan 16 D9)

The unit has no light sensor, so the brightness goes by the time of day. Settings record version 8 (44 bytes: the 38 bytes of version 7, then `bright_auto` 0 or 1, the night level 1..15, `night_from` and `night_to` as u16 minutes of the day, each below 1440; out of range: the four fields default together). Defaults: off, night level 1, 22:00 to 07:00. A record of version 7 or older loads with it off.

With it on, the display heads for the night level from `night_from` (inclusive) to `night_to` (exclusive; the night may span midnight, equal times mean no night) and for the saved level `bright`, now the day level, otherwise; with no set clock the day level. `clock.c` moves one level every 2 s (the battery timer's tick) towards that level, so a change of period or a setting never jumps; a dark page (the charge page) just takes the level. `BRIGHT n`, the app's slider and the key menu (up and down) show the new level at once and save it as the level of the current period, night or day (`bright_set_level`; with auto off it is the saved level as before). The pure parts (`bright_is_night`, `bright_level`, `bright_set_level`, `bright_step_to`) are in `app/store.c`, tested in `test/host_store_units.c`; the commands in `test/host_clock.c` (parser), `test/check_tbx.py` (replies, the period at 23:30, 06:29, 06:30) and case 62 of `test/host_bt.c` (over LE).

Commands (also over the app link): `BRIGHT AUTO` (shows), `BRIGHT AUTO ON|OFF`, `BRIGHT NIGHT <1..15>`, `BRIGHT TIMES <HHMM> <HHMM>` (exactly four digits each), all answering `@@BRIGHT auto=<0|1> day=<n> night=<n> from=<HHMM> to=<HHMM> now=<n>` (`now`: the level the display heads for); bad arguments `@@ERR args BRIGHT`. `INFO` adds `bauto=<0|1> bnight=<n> bfrom=<HHMM> bto=<HHMM>` after `font=`, before `name=`; with that the longest `INFO` line is 273 characters, so `LOG_LINE` in `platform/log.c` went from 256 to 320. `tbx.py bright auto [on|off]`, `bright night N`, `bright times HHMM HHMM`. The app has a switch "Dim at night", a night level slider and two time pickers under the brightness slider (hidden when `INFO` has no `bauto`). Code space: about 1.3 KB of the ordinary region (748 bytes left below 0x22E488, `.bt_host` unchanged with 852 left).

The fonts are 7 rows high (struct clock_font in `app/clockface.c`); two digits per band, the right digit at x = 9, the left at x = 7 minus the width, so the pair stays centred. `app/clockface.c` is compiled apart into `.bt_host` in both builds (`build.sh`, `timebox.ld`): the ordinary code region had no room for the fonts.

## Clock faces (plan 21)

Six faces (`FACES`; the setting `face`, command `FACE`; `face_now()` gives the one to show: the chosen face, or the night face at night with the night flag and automatic brightness). `app/clockface.c` `face_draw` draws them, `app/clock.c` calls it for the clock page. Without a valid time every face shows face 0's red dashes. The font setting applies to faces 0 and 1 only; the others have fixed fonts. The alarm dot (0,7) and the Bluetooth dot (15,7) go over every face, in colour index 3 (blue; dim red on the night face), and the alarm ring picture draws over all of them as before.

| face | picture | frame sends |
|---|---|---|
| 0 digits | as always: HH over MM in the hour and minute colours, blue seconds bar on row 15 | when a pixel changes (the bar grows 16 times a minute, so about 17 a minute), and every 5 s anyway |
| 1 seconds | the digits of face 0 without the bar, one blue dot on the 60 border pixels, clockwise from the top middle (8,0); 15 s is (15,8), 30 s (7,15), 45 s (0,7); it covers a digit pixel for a second where they meet (row 0) | once a second |
| 2 date | HH:MM in the 3x5 font (y 2..6, x 0..14 with the colon at x 7), DD.MM below (y 8..12, the minute colour at 160/256), seven dots at y 14 (x 1, 3 .. 13, Monday first), today's in the minute colour, the others at 24/256 | once a minute |
| 3 analogue | 12 grey marks (the circle of radius 7.5 round (7.5, 7.5), every fifth of its 60 pixels), the hour hand (4 px, 30 degrees an hour plus half a degree a minute) and the minute hand (6 px, 6 degrees a minute plus a tenth of the seconds) as lines whose brightness is spread over the pixels they cross (three levels of the hand's colour; the minute hand wins a tie), the seconds as a blue dot on the circle | once a second |
| 4 binary | six BCD columns at x 1 3 \| 6 8 \| 11 13, bit 3 at the top, each bit 1 x 2 pixels (y 2..12); hour colour, minute colour, blue; lit full, unlit at 26/256; bits a digit cannot have are black | once a second |
| 5 night | the digits of face 0 in the classic font, red (48, 0, 0) only, no seconds; the hour and minute colours are ignored; the display brightness follows the setting as for every face | once a minute (and every 5 s anyway) |

The hour parts use the hour colour (the chosen RGB, or by the hour) and the minute parts the minute colour; the date and the unlit weekday dots are the minute colour dimmed. A frame has up to `FACE_MAXCOL` (16) colours: 4 for faces 0, 1 and 5 (83 bytes), 6 for the date (121), 9 for the analogue (183), 7 for the binary (124); `clock.c` sends the count `face_draw` returns. The frame is sent only when pixels or colours changed (or after 5 s), so the link carries at most one frame a second.

Tests: `test/host_faces.c` (guards round the buffers and palette at 24 x 9 x 20 times, the seconds dot at 0, 15, 30, 45 s and its 60 positions, the date row against the 3x5 font, the weekday, the binary bits for every time, the hands' tips, the colours from the settings, the night face red and dim, `face_show` at night). `tools/faces-preview.py` makes PNG pictures from the PPM files the test writes: `build/host_faces build/faces && tools/faces-preview.py build/faces` (20 x 20 pixels per LED; `build/faces/` is generated, not committed). Code space: about 2.2 KB; 32678 bytes left below 0x22E488 (BT=1).

## Volume curve (plan 17)

The vendor curve (linear in gain between the 17 steps of 0x2A2040) made the steps large at low volumes (one phone step of 4 units was +6.7, +3.7, +4.6 dB at the bottom, +1.2 dB at the top). Now every volume number is 0.5 dB louder than the one below: 0 is silent, volume v (1..100) has the gain 10^((v - 100) x 0.5 / 20), so 100 is unity (as loud as before) and 1 is -49.5 dB; one phone step (4 units) and one key step are 2 dB everywhere.

* `aud_gain(v)` (`drivers/audiologic.c`) returns a **Q15** gain (`AUD_GAIN_UNITY` 32768): Q30 unity times 10^(-0.5 / 20) in Q32 once per step below 100 (64 bit products), rounded to Q15. Volume 1 is 110 (-49.48 dB); `test/host_audio_units.c` checks every step 0.5 dB within 0.1 dB (worst 0.039 dB) and the whole curve within 0.2 dB of the ideal (worst 0.030 dB), strictly rising. No table, so nothing for `check.py`'s literal pool scan.
* `aud_convert` ramps the gain with 15 more bits of fraction (at most 2^30, so no overflow) from g0 at the first frame towards g1, never past it; a sample times the gain stays within int32 and the result within int16 (full scale at every gain 0..32768 and ramps both ways over 1 to 1000 frames are tested). The vendor "0 becomes 1" pass stays. The `@@VOLUME`, `@@AUDIO` and `audio: play` lines show the Q15 gain.
* **Settings version 9** (the same 44 bytes as version 8): a record of version 8 or older loads its volume and both alarm volumes converted to the number with the nearest gain in dB on the new curve (`aud_vol_from_v8`, the old table and interpolation exactly as before; each stored value is converted where it is read; a default that stands in for a missing or bad field is a number of the new curve already and is not converted): 12 -> 32, 15 -> 39, 30 -> 55, 44 -> 64, 80 -> 87, 100 -> 100, 0 -> 0; old 1..3 are quieter than the new minimum, 1 and 2 become 1 (never 0), 3 becomes 4. A version 9 record loads as it is, so a value is converted once; the next save writes version 9.
* **Defaults at the same loudness as before**: the volume 55 (was 30), the alarm volume 39 (was 15, also the app's default for a new alarm), the alarm menu's sound preview 28 (was 10).
* Unchanged: the phone's absolute volume mapping (0..127 to 0..100), the app protocol (`VOLUME 0..100`, alarm `VOL 0..100`), the alarm ramp (it ramps the number from a tenth, now an even rise in dB), the sound effects and key click (they play at the volume setting).

## Plan 21 core: settings version 10, holiday, music display, visualiser, faces, loudness, backup

The settings, commands and accessors of plan 21 (`analysis/app/21-features-plan.md`, sections 2, 5b, 5c). The faces, the loudness filter and the visualiser themselves come in later steps; this step stores the choices and answers the commands.

**Settings version 10** (`SETTINGS_VERSION`, `app/app.h`, `app/store.c`): 54 bytes (`SETTINGS_BYTES`), the 44 bytes of versions 8 and 9 (`SETTINGS_V9_BYTES`) and then

| byte | field | range, default |
|---|---|---|
| 44, 45 | holiday from, u16 little endian, days since 2000-01-01 | 0: no holiday |
| 46, 47 | holiday to, u16 | both 0, or from > 0 and to >= from (both ends included) |
| 48 | holiday alarm mask, bit 0 alarm 1, bit 1 alarm 2 | 1..3, default 3 (plan 24: bits 0..7 of a 10 bit mask, bits 8..15 at byte 119) |
| 49 | visualiser style | 0..5 (bars, mirror, meter, waterfall, pulse, wave), default 0 |
| 50 | visualiser colours | 0 clock colour, 1 rainbow, default 0 |
| 51 | face | 0..5 (digits, seconds, date, analogue, binary, night), default 0 |
| 52 | night face flag | 0 or 1, default 0 |
| 53 | loudness | 0 or 1, default 0 |

`music_anim` (byte 12) takes 2 (visualiser) in version 10 records; older records keep 0..1. Records of versions 9 and 8 (44 bytes) and older load as before, the new fields at their defaults; the volumes of version 8 and older convert once (`vol_in` tests for a version below 9, no longer below the current one). A field out of range goes to its default alone (the holiday: both days together) and is counted. The settings log line of `settings.c` is unchanged; a second line, `settings: holiday <from>..<to> alarms <mask>, visualiser <n> <rainbow|clock>, face <n> night <0|1>, loudness <0|1>`, follows it (the first one is near the log's 320 bytes). A holiday change is saved with the alarms (at the next timer second, without the quiet time).

**Commands** (all also over the app link; `INFO` is not extended):

| command | reply |
|---|---|
| `ALARM HOLIDAY <YYYY-MM-DD> <YYYY-MM-DD> [1\|2\|12]`, `ALARM HOLIDAY OFF`, `ALARM HOLIDAY` | `@@HOLIDAY from=<YYYY-MM-DD> to=<YYYY-MM-DD> alarms=<1\|2\|12>` or `@@HOLIDAY off`; errors `@@ALARM err args` (form), `err date` (not a date, before 2000-01-02, after 2127), `err order` (from after to), `err past` (to before today, when the time is known) |
| `MUSICDISP [CLOCK\|ANIM\|VIS]` | `@@MUSICDISP clock\|anim\|vis` (saved); `BT HOLD ON\|OFF` is CLOCK\|ANIM and keeps its `@@BT hold on\|off` reply (VIS reads as on) |
| `VIS [n] [RAINBOW\|CLOCK]` | `@@VIS style=<n> name=<name> count=6 colour=<rainbow\|clock>` |
| `FACE [n]`, `FACE NIGHT ON\|OFF` | `@@FACE face=<n> name=<name> count=6 night=<0\|1>` |
| `LOUDNESS [ON\|OFF]` | `@@LOUDNESS on\|off` |
| `SETTINGS DUMP` | `@@SETTINGS dump=<upper case hex of the encoded record, version byte first>` (108 digits; 110 since version 11, plan 23) |
| `SETTINGS LOAD <hex>` | `@@SETTINGS ok loaded version <n>`; `@@SETTINGS err hex` (not hex, odd count), `err length` (none, or more than 54 bytes; 55 since plan 23), `err record` (`settings_decode` refuses it) |

Bad arguments give `@@ERR args <word>` as everywhere. `tools/tbx.py`: `alarm holiday [FROM TO [1|2|12] | off]`, `musicdisp clock|anim|vis`, `vis [n] [rainbow|clock]`, `face [n]`, `face night on|off`, `loudness [on|off]`, `settings dump`, `settings load HEX`.

**Holiday** (`app/alarm.c`): an alarm in the mask does not trigger on the days from..to (the day of its minute, both ends included; `holiday_hits`); it stays on and triggers from the day after; a once alarm is not turned off by a skipped day. A ring that is snoozed or pausing when the period starts goes on (only the trigger looks at the period). A period that is over (`holiday_over`: today after to) clears itself at the first alarm tick with a valid time, once, with the mask back to 3 (`holiday_expire`, log `settings: alarm: the holiday is over: ...`); without a valid time nothing applies and nothing clears. `@@ALARM n=` lines get ` holiday=<last day>` while the holiday pauses that alarm today (an alarm that is on); the `@@ALARM state=` line gets the same field at its end while any alarm is paused (`... next=<n> <date> <time> holiday=<date>`), and its `next` skips the period (`alarm_next_h`, also for a period longer than the 8 day search). The clock face's alarm dot (`alarm_armed`, pixel (0,7)) is not shown when every alarm that is on is paused by the holiday. (The alarm number dots of row 15 belong to the ring picture `alarm_draw` and only a ringing alarm shows them.)

**Music display**: `bt_host_music_display(v, why)` in `bt/bt_host.c` is the one place that saves `music_anim` and holds or lets go of the display (BT HOLD and MUSICDISP both use it). With VIS (2) and a stream the display is held like the clock face choice and the visualiser draws (section "Music visualiser (plan 21)").

**Accessors for the later steps**: `face_show(s, known, minute)` and `face_now(s)` (`app/app.h`, `store.c`): the chosen face, or `FACE_NIGHT` (5) when the night flag is on and `bright_is_night` (automatic brightness on, time known, in the night); the clock face code calls `face_now` (until the faces exist only face 0 is drawn, whatever the choice). `loudness_on(s)`; `settings_get()->vis_style`, `vis_rainbow`, `music_anim == MUSIC_VIS`.

**Backup**: `SETTINGS LOAD` decodes with `settings_decode` (as a stored record: older versions convert, fields out of range get their defaults), then `settings_update` and `clock_settings_changed` (brightness, mode, volume with the AVRCP volume) and `alarm_settings_changed` (a ring or pause of an alarm the record turns off ends); saved by the save rule. The unit's own boot clock setting (`clock`) is kept (the `CLOCK BOOT` rule, 240 only after the step worked since this boot). Not applied at once: `bt` (read at boot), the animation choice while the mode runs.

**Command line limits** (raised again by plan 24: `CMD_LINE_MAX` 288, `BT_LE_LINE` 280, section "More alarms, snooze per alarm (plan 24)"): the serial line reader keeps `CMD_LINE_MAX` 152 bytes (151 characters with `@@TBX `; was 96); the LE command characteristic takes `BT_LE_LINE` 144 bytes (without the prefix; was 96), also as a long write. The longest `SETTINGS LOAD` is `SETTINGS LOAD ` and 110 digits since plan 23 (version 11), 124 bytes over LE (130 with `@@TBX ` on the serial link). UART0's hardware receive buffer is 128 bytes (`updater.c` `RING_SIZE`) drained by the main loop: `tbx.py` sends a byte at a time, 1 ms apart, so a long line is safe; a tool that writes a whole line at once relies on the main loop draining within about 11 ms. `tools/ble.py` (outside this step) still limits its lines to 96 bytes (`MAX_LINE`).

**Code placement**: `app/alarm.c`, `effects.c`, `clockface.c` and `drivers/mp3src.c` are ordinary `.text` and `.rodata` now (still compiled apart by `build.sh` into `build/bt/` or `build/bt0/` with `-fno-jump-tables`; `timebox.ld` no longer lists them; `check.py` section 12 checks that every function of the four objects lies in `.text`, and that a BT=0 build has an empty `.bt_host`). `.bt_host` had 404 bytes left; the low area (`.text` and `.rodata` below 0x22E488) had 49 KB.

**Tests**: `test/host_store_units.c` (version 10: layout, round trips, conversion from 9 and 8 with the volume converted once, every range check, the face to show), `test/host_alarm.c` (`test_holiday`: weekend, month, year and leap day ends, mask 1, 2 and 3, once alarms, a ring snoozed or pausing before the period, the period clearing itself once and saved, no valid time, the lines and the dot, the commands good and bad), `test/check_tbx.py` with `host_cmd.c` (every command and tool refusal, DUMP, LOAD round trip, version 9 and 8 records, refusals, the longest line), `test/check_store.py` (the backup with the real store), `test/host_bt.c` (case 61 compares the new commands over both links, case 62 the dump and load over LE, case 25 MUSICDISP with a stream).

## Loudness (plan 21)

With the setting `loudness` on (`LOUDNESS ON`, the app's Sound tab), every source's samples (music, VOICE prompts, alarm sounds, tones, effects) pass two shelving filters before the volume gain (`aud_loud_convert`, `drivers/audiologic.c`, called by `push_stage` in `drivers/audio.c` in place of `aud_convert`). Off, `aud_loud_convert` is `aud_convert`: the output is bit identical to before.

* **The curve**: the boost follows the volume's attenuation, (100 - v) x 0.5 dB: the bass gets 10 / 49.5 of it, the treble 4 / 49.5 (10 / 99 dB and 4 / 99 dB per volume step). Volume 100: none (the filters pass the sample through); volume 50: +5.0 dB bass, +2.0 dB treble; volume 1: +10 dB bass, +4 dB treble. Since the boost is always smaller than the attenuation, the total gain stays below unity at every frequency.
* **The filters**: a low shelf with poles at 150 Hz and a high shelf with poles at 6 kHz, both Q 0.707, as state variable filters (A. Simper's trapezoidal SVF, the bilinear transform of the analogue shelf) whose band pass and low pass outputs are mixed by the volume. |H|^2 = (V^2 f0^4 + f^4) / (f0^4 + f^4) for the low shelf (f and f0 swapped for the high one): monotonic, no overshoot; half the boost in dB lies at f0 x V^(1/4) (150 to 200 Hz for the bass). The filters' state does not depend on the volume, so a volume change only changes the mix: no transient, and the output is at once the new response to the past input. The high shelf is left out at rates where 6 kHz is above 0.45 x the rate (below 13.3 kHz). Samples in Q11 (int32), coefficients Q30 (filter, per rate) and Q29 (mix, per volume), 64 bit products (ARM `SMULL` / `SMLAL`).
* **Coefficients** are made only when the rate or the volume changes (`aud_loud_coefs`, Thumb, about 1 KB: sin and cos by their series, the boost by one multiply per volume step, 64 bit integers, no floating point). A volume ramp inside a block uses the coefficients of its louder end (the smaller boost), so no sample of the ramp gets more than full scale.
* **No clipping**: the largest output peak for any input is the gain times the sum of the impulse response's magnitudes, at most 0.963 of the input's peak below volume 100 (at volume 99, 48 kHz), so full scale input never clips or wraps; the output is still clamped to int16.
* **Main context only**: `aud_convert` and `aud_loud_convert` run in `push_stage`, from the main loop's refill (the DMA completion ISR only starts the next block and posts `EV_AUDIO`); `audio_set_loudness` (from `settings_update`, `settings_reset` and `settings_boot`) runs in the main loop too, so the filters and their coefficients are never touched by an ISR. A new source clears the filters' state (`aud_loud_start`); switching while a sound plays takes effect at the next block, which fades between the plain and the filtered samples over its 128 frames (as long as a volume ramp; on a 60 Hz sine at volume 40 the largest step between two samples at a switch was 11, at a 6 dB volume ramp 12).
* **Cost**: the inner loop (`loud_run`, ARM state, -O2, pieces of 32 frames per channel, one pass per shelf so coefficients and state stay in registers) is 84 instructions with 14 64 bit multiplies per sample and channel, about 130 to 150 cycles on the ARM926 *(estimate)*, so about 280 cycles per stereo frame: about 12 M cycles a second at 44.1 kHz stereo, **about 5 % of the 240 MHz core** *(estimate; SBC decoding is 7.5 %)*; mono VOICE at 22.05 kHz about 1.3 %. On the build host 13 ns per stereo frame against 1.5 ns off. Code: about 2.1 KB of the low area (30,874 bytes left below 0x22E488), 104 bytes of `.bss`, about 220 bytes of stack in `loud_run`.
* **Tests**: `test/host_loud.c` (in `check.sh`): off bit identical to a frozen copy of the old `aud_convert` at nine rates, one and two channels, random gains, ramps and block lengths, and again after a fade out; the coefficients against the design in double precision; sine in, RMS out at 50, 150, 1,000, 6,000 and 12,000 Hz, volumes 100, 80, 50, 20 and 1, at 22,050 (mono), 44,100 and 48,000 Hz, all within 0.03 dB of the design, 1 kHz within 0.03 dB of the plain volume; 16,300 full scale signals (sines, squares, white noise and each filter's worst case) at every volume 1..100 and nine rates: the peak never above the input's, every sample within 1 LSB of a double precision model; volume jumps between blocks against the same model; 60 s of silence and of +-3 LSB noise (no drift), the state cleared by a new source; the switch.

## Music visualiser (plan 21)

While the phone streams music (A2DP) and the music display is VIS (`MUSICDISP VIS`, the app's Sound tab), the main page shows a picture of the music instead of the clock face; when the stream closes the clock face is back at once. The alarm ring, the alarm menu, the volume overlay and the status page still go over it (they pause the main page: `media_free`). Only the music stream is analysed: a prompt, a tone or an effect that replaces the stream's source closes it, and blocks of any other source are not looked at. Not in the maintenance helper; in a BT=0 build nothing calls it and the linker drops it.

**Volume 0** (2026-11-22): at level 0 Android mutes its media stream and sends silence (the tablet's `dumpsys audio`: `Muted: true`, level 0 for `bt_a2dp`), and our volume follows the phone's, so at volume 0 the display went black (every style draws nothing for silence). Now the visualiser runs only while the volume is above 0 (`wanted` in `app/vis.c`); at 0 it stops and the clock face shows, as when the music pauses, and it starts again above 0. `volume.c` calls `vis_update` when the volume reaches or leaves 0; the frame tick also checks, for a volume changed by `SETTINGS LOAD`. `test/host_vis.c`: volume 0 during a stream (off, the clock face asked for at once), back to 1 (on), 0 by `SETTINGS LOAD` (off at the next tick), a stream starting at 0 (no visualiser until the volume goes up).

**Styles** (`VIS n`, setting `vis_style`), each in two colour modes (`VIS n CLOCK|RAINBOW`, setting `vis_rainbow`): the clock colour is the hour colour of the clock settings (the chosen RGB, or by the hour; `face_hour_rgb` in `app/clockface.c`) shaded by level; the rainbow runs red to violet across the bands (columns), or by level where a style has no bands.

| style | picture | clock colours | rainbow |
|---|---|---|---|
| 0 bars | 16 bands as columns (60 Hz left, 5 kHz right), up to 16 rows; a white peak dot that holds 8 frames (0.4 s), then falls half a row a frame | the hour colour from 25 % at the bottom to full at the top (8 steps) | a hue per band (14 hues) |
| 1 mirror | the 16 bands up and down from the middle rows (8 rows each way), white peak dots both ways | full in the middle, 25 % at the ends | a hue per band |
| 2 meter | left channel at rows 2..5, right at rows 10..13, 16 columns; a white peak column that holds 1 s; the unlit part dim grey | the hour colour rising in brightness, the last two columns red | green, yellow, red |
| 3 waterfall | the 16 bands as the top row, the rows below are the frames before (scrolling down one row a frame, 0.8 s of history) | 15 brightness steps by level | blue (low) to red (high) by level |
| 4 pulse | a ring from the centre at the radius of the bass (the loudest of bands 0..2, up to 8 pixels), the inside dim; every pixel fades one step of 7 a frame, so the beat leaves fading rings | 7 brightness steps | 5 hues outwards, 3 brightness steps each |
| 5 wave | the waveform across the 16 columns (each column the average of 4 samples at 11 kHz: 5.8 ms across), started at a rising zero crossing so a steady tone stands still; points joined by vertical lines; nothing for silence | the hour colour, the joins at 44 % | a hue per column |
| 6 sunburst | the 16 bands as rays from the centre, band k at k x 22.5 degrees clockwise from straight up, up to 8 pixels long; white peak dots | 25 % at the centre to full at 8 pixels (8 steps) | a hue per band |
| 7 fire | flames from the bottom: the bottom row gets a third of its column's band and two thirds of the bass (the loudest of bands 0..2), times 75..100 % at random; each row above is the mean of the three pixels below and the one two below, less 0..31 at random (so about 10 rows burn at full level); dark 2 s after the music stops | 8 brightness steps of the heat | black, red, orange, yellow, white (16 steps) |
| 8 sparks | on each beat 8 to 15 particles (more for a stronger beat) from near the centre in one of 16 directions at 0.4 to 0.9 pixels a frame, 12 frames each, fading; between beats a dim disc that follows the loudest band (up to 3 pixels) | 7 brightness steps | 5 hues outwards, 3 brightness steps each |
| 9 ripples | on each beat a ring from the centre, 0.75 pixels a frame outwards, fading over 16 frames (0.8 s); up to 4 at once, the brightest wins where they cross | 7 brightness steps | 5 hues outwards, 3 brightness steps each |
| 10 scope | left sample on x (left to right), right on y (bottom to top), 16 pairs a result (every 64th input frame, its own peak gain); new points full, every point fading a step a frame (7 frames); mono music is the diagonal from bottom left to top right, the wider the stereo the wider the cloud; nothing for silence | 7 brightness steps | 5 hues outwards, 3 brightness steps each |
| 11 equaliser | 8 bars 2 pixels wide (the louder of bands 2b and 2b + 1), 8 segments on the odd rows with a dark row between; white peak caps (they hold and fall as the bar peaks); unlit segments dim grey | the hour colour in 4 steps up the bar | green, yellow from the 6th segment, red at the 8th |

**Analysis** (`vis_an_feed`, pure; `drivers/audio.c` `push_stage` calls the tap with every block of the stream's samples before the volume and loudness, and with the frames queued in the DAC ring in front of it):

* **Timing**: each result is stamped with the time its last sample reaches the DAC (now + (frames in the ring ahead + its place in the block) / rate), waits in a queue of 6 and is shown by the first frame after that time less 10 ms (the frame's own time on the link). The picture is in step with the sound, not 46 ms ahead of it (the ring).
* **Mono and levels**: left plus right, halved; the left and right average magnitudes are summed for the meter.
* **Decimation**: a 48 tap low pass (Hamming windowed sinc, symmetric, Q15: -0.6 dB at 4 kHz, -6 dB at 5 kHz, -24 dB at 6 kHz, -46 dB or less from 6.5 kHz), every fourth output kept: 11,025 Hz (12,000 Hz for 48 kHz streams). Other rates are not analysed (A2DP only takes 44.1 and 48 kHz).
* **Bands**: 16 band pass filters (trapezoidal state variable filters as the loudness shelves, Q30 coefficients, 64 bit products), centres 60 x r^(k + 0.5) Hz with r = (5000 / 60)^(1/16) (69, 91, 120 .. 3,303, 4,355 Hz), Q 3.606 so that neighbours meet at -3 dB. The eight low bands run at a quarter of the rate (2,756 or 3,000 Hz) after a 1 2 3 4 3 2 1 triangle filter (-24 dB from 2.2 kHz): a quarter of the work and better precision at low frequencies. A band's level is its average magnitude over a hop of 276 samples (300 at 48 kHz): 25 ms, 40 results a second.
* **Levels in dB and the automatic gain**: the reference follows the loudest band (half way up each hop, 4 dB a second down, never below 45 dB under full scale); the 16 rows show the 36 dB below the reference plus 3 dB (2.25 dB a row). Quiet and loud music fill the display alike (a mix 24 dB quieter shows the same: host test), the volume setting plays no part (the samples are taken before it), and the floor keeps silence and noise of +-3 LSB dark. The meter has its own gain (30 dB shown, 2 dB above its reference, 3 dB a second down, floor 40 dB under full scale); the waveform its own peak gain (floor -50 dB peak: nothing below it).
* **Shown levels**: up at once, down 1.5 rows a frame (fast attack, slow release); the results due since the last frame are merged (the largest of each band), so a beat between two frames is not lost.
* **Beats** (`beat_of`, once a hop): the bass is the loudest of bands 0..2 in dB; its running average follows it by 1/8 a hop (about 0.2 s). A beat is the bass 6 dB or more over the average, above the gain's reference less 24 dB (and above its floor less 6 dB), at least 150 ms after the last beat; its strength 1..255 says how far over (18 dB over is full). A beat lifts the average to 6 dB under the bass at once, so a fading kick or a note that is held does not count again. In the music test signal every kick is a beat and nothing between them; steady music gives at most its start; silence and noise none. Sparks and ripples start on beats.
* **Scope samples**: every 64th input frame's left and right (689 or 750 Hz, no filter: the picture is the point, not the spectrum), 16 pairs a result, with a peak gain like the waveform's (nothing below -50 dB).

**Frame rate: 20 frames a second** (a periodic 50 ms software timer, main loop). A frame packet is 7 + 3 x colours + 32 x bits per pixel bytes plus 36 bytes of packet frame and padding (`screen.c`), and the GD32 needs 20 ms of idle link after each packet:

| style | colours | frame bytes | on the wire | link busy (wire + gap) |
|---|---|---|---|---|
| bars, mirror (clock) | 10 | 165 | 201 | 28.8 ms |
| bars, mirror (rainbow), waterfall, pulse (rainbow) | 16 | 183 | 219 | 29.6 ms |
| meter | 11 | 168 | 204 | 29.0 ms |
| pulse (clock) | 8 | 127 | 163 | 27.2 ms |
| wave (clock) | 3 | 80 | 116 | 25.1 ms |
| wave (rainbow) | 15 | 180 | 216 | 29.5 ms |
| sunburst (clock) | 10 | 165 | 201 | 28.8 ms |
| sunburst, fire, sparks, ripples, scope (rainbow) | 16 | 183 | 219 | 29.6 ms |
| fire, sparks, ripples, scope (clock) | 8 | 127 | 163 | 27.2 ms |
| equaliser (clock) | 7 | 124 | 160 | 27.0 ms |
| equaliser (rainbow) | 6 | 121 | 157 | 26.9 ms |

The gap, not the size, sets the pace: at 20 frames a second the link is busy at most 29.6 ms of each 50, so 20 ms are left for the brightness and other command packets (38 bytes, 21.7 ms with the gap); 25 frames a second would leave 10 ms and collide with every command. A frame is drawn every tick but sent only when the main page is free (no overlay), the picture changed (a hash of pixels and palette) or 1 s passed, and the link has nothing queued (else that frame is left out and counted: no backlog behind other packets). An overlay ending forces the next frame. Silence after music sends one frame a second once the peaks have fallen.

**Glue** (`app/vis.c`): `bt_host.c` calls `vis_stream(&sink.src)` when a stream has started and `vis_stream(NULL)` when the sink closed (`stream_closed`: suspend played out, stop, the radio off, an alarm's `audio_release`); `vis_update` when MUSICDISP changes (`bt_host_music_display`) and after SETTINGS LOAD (`clock_settings_changed`); a tick that finds the setting changed otherwise stops it. With a stream and VIS the state is allocated from the heap (2,360 bytes: analysis 1,144 with the scope's ring and 6 results of 89 bytes, picture state 912 with the distance of every pixel from the centre, 24 particles and 4 rings, pixels and palette 304), the tap set and the timer started; without either, nothing runs (no tap, no timer, no memory). Stopping frees the memory and posts `EV_FRAME` so the clock face is drawn at once. No room: `vis: no room (2360 bytes): the clock face shows`. `clock.c` leaves the main page to it while `vis_draws()` (as for the animation player). The hold of the animations during a stream (stage 4 D3) is unchanged. Log lines: `vis: on: style <n>, <rate> Hz, 20 frames a second, <bytes> bytes` and `vis: off: <frames> frames, <results> results` (one each at a stream's start and end).

**Cost** *(estimates from the instruction counts of the built image, ARM926 at 240 MHz; 44.1 kHz stereo)*. The analysis is in ARM state (`-marm` by attribute, -O2, as the loudness), the drawing in Thumb:

| part | per | instructions | cycles a second | of 240 MHz |
|---|---|---|---|---|
| left and right sums (`level_run`) | input frame | 14 | 0.75 M | 0.3 % |
| mono into the low pass ring (`dec_run`) | input frame | 21, a call every fourth | 1.0 M | 0.4 % |
| low pass (`dec_out`, unrolled: 7 MLA, the rest shifts and adds) | 11,025 a second | about 160 | 2.0 M | 0.85 % |
| 8 high bands | 11,025 a second | 30 a band, 4 of them 64 bit multiplies | 3.9 M | 1.6 % |
| 8 low bands and the triangle filter | 2,756 a second | about 270 | 1.1 M | 0.45 % |
| the rest of a decimated sample (waveform, counters, call) | 11,025 a second | about 30 | 0.45 M | 0.2 % |
| hop end (18 logarithms, gains, waveform, queue) | 40 a second | about 2,000 | 0.1 M | 0.05 % |
| a frame (merge, step, render, hash, colour, `screen_send_frame`'s packing, the queue) | 20 a second | about 20,000 cycles | 0.4 M | 0.2 % |
| the beat and the scope (40 a second: about 200 and 1,300 cycles; the scope's 2 samples a block) | | | 0.06 M | below 0.03 % |
| the second set's frame work, the largest: fire (15 x 16 means of 4 with a random cooling, about 10,000 cycles), ripples (4 rings x 256 pixels, about 10,000), the glow in rainbow colours (256 divisions by 5, about 10,000); sunburst, sparks, scope, equaliser 2,000 to 5,000 | 20 a second | up to 10,000 cycles more | up to 0.2 M | up to 0.1 % |
| **total** | | | **about 9.9 M** | **about 4.1 %** (48 kHz: about 4.5 %) |

On the build host the analysis takes 10.6 ns a stereo frame and a frame 0.36 us to draw (`host_vis`, run alone). **Main loop**: the tap adds about 27,000 cycles (110 us) to each 128 frame block pushed into the ring, so an ordinary refill pass gets about 0.1 ms longer and a refill of the whole ring after a long pass (16 blocks) about 1.8 ms; the frame tick is about 85 us, up to about 130 us for fire and ripples. Both are far below the ring's 46 ms *(estimates; `@@TBX LOOPGAP` reads it on the unit)*.

**Memory and code**: the heap block above only while it runs (the animation index, 6,980 bytes, is freed by the hold during a stream); `.bss` +48 bytes (the glue's state and the tap pointer; heap 63,544 bytes; the second set of styles added none). Code and tables: about 8.7 KB of the low area (22,138 bytes left below 0x22E488; the second set 2.5 KB); the tables (`vis_fir` 48 bytes, `vis_svf` 384 bytes, `vis_dir` 64 bytes) are in `check.py`'s list of number tables.

**Tests** (`test/host_vis.c`, in `check.sh`): the band filter coefficients against the design in double precision (within 0.5 of Q30) and the low pass's response; a sine at each of the 16 centres lands in its band at 44.1 and 48 kHz with the next band at least 40 levels (6 dB) lower; a sweep from 50 Hz to 6 kHz walks across all 16 bands in order and never back; the scale (a sine at the gain's floor shows 234 of 256: within 5 levels (0.7 dB) at bands 0 to 14, where the triangle filter takes 0.8 dB off band 7, and 11 levels lower at band 15, where the low pass takes 1.5 dB; 10 dB steps are 71 levels within 1); silence and +-3 LSB noise give no level, no wave and empty pictures; the gain (the loudest band reaches the top on the beat at -6 dBFS and 24 dB lower alike; after a 24 dB drop the display is full again in 3 to 7 s); the meter (panned left, right, centre); the timing (a result waits for its play time, the queue drops the oldest); the beats (the 16 kicks of 8 s of music give 15 or 16 beats, each at its kick, at least 150 ms apart, also 24 dB quieter; steady music at most 1; silence and noise none); the twelve styles in both colour modes and two hour colours over 200 random frames each (with random beats and scope points) (guards round the buffers, palette size, indices inside the palette, clock colours are shades of the hour colour or white, red and grey where the style says), and their shapes (the second set: a sunburst ray in its direction and length, the fire hot at the bottom, burning 5 to 14 rows and dark 2 s after the music; sparks dark without music, only the dim glow between beats, a beat's particles moving out and gone after 20 frames; a ripple's ring growing, two rings at once, faded after 20 frames; the scope's mono music on the diagonal and a left and right 90 degrees apart off it; the equaliser's bars, segments, colours, caps and gaps); the glue against fakes of the player, the link and the timers: nothing without a stream or without VIS, 76 to 80 frames in 4 s and never two within 50 ms, every style's frame at most 219 bytes on the wire, nothing during an overlay and the picture at once after it, frames left out while the link is busy, blocks of another source not analysed, an unchanged picture once a second, MUSICDISP CLOCK and VIS and SETTINGS LOAD during a stream, the stream's end (memory freed, the clock face posted), a 32 kHz stream refused; the cost. `test/host_bt.c` case 25: the stream's source goes to the visualiser at the start, NULL at the end, MUSICDISP tells it.

**Preview pictures**: `build/host_vis build/vis && tools/faces-preview.py build/vis` writes 72 strips (`build/vis/vis-<music|sweep|pan>-<n>-<style>-<clock|rainbow>.png`, generated, not committed): 8 frames side by side, every LED 12 pixels; "music" is a bass drum every 0.5 s with an A major chord and hi-hat noise (frames 2.0 to 2.7 s, every 0.1 s), "sweep" 50 Hz to 6 kHz in 4 s and "pan" the music moving from left to right in 4 s (frames 0.25 s to 3.75 s, every 0.5 s); the hour colour is the one of 18 h (blue).

## Own controller (plan 20 M2)

Plan: `../analysis/bt/ctrl/m2-plan.md` (approved 2026-11-15); scanning: `../analysis/bt/ctrl/m3-plan.md` (M3, approved 2026-11-15); the link layer: `../analysis/bt/ctrl/m4-plan.md` (M4.1, approved 2026-11-15). A build with **no vendor Bluetooth code at all** (no BBLib2, no BTstack) that brings the radio up with our own code on a command and sends non connectable LE advertisements (ADV_NONCONN_IND, name "TimeBox-Own") on channels 37, 38 and 39, or listens passively on them and reports the advertising packets it receives (section "Scanning (plan 20 M3)" below), or advertises connectable and holds an LE link as a peripheral with our own link layer (section "The link (plan 20 M4.1)"). **Advertising ran on unit 1 (M2); the scanner and the link layer have not run on hardware yet.**

**Clean room.** The code is written from `../analysis/bt/ctrl/m2-recipe.md` (the step IDs M1..M26, B.., C.., D.., E.. in the comments are its rows), `m3-scan-trace.md` and `m3-scan-unit.md` (scanning), `m4-conn-trace.md` and `m4-applink-unit.md` (the link), `registers.md`, the M0 notes (`m0-control.md`, `m0-timing.md`, `m0-ebram.md`), `m1-emulator.md` section 10 and the Bluetooth Core Specification (Vol 6, Part B: 1.3.2.1 the random static address, 2.3 the advertising PDUs, 4.4.2 advertising events and advDelay; for the link 2.3.3.1 CONNECT_IND, 2.4 the data channel PDU, 4.5 the connection state, channel selection algorithm 1, window widening, 5.1 the LL control procedures). Whoever works on `ctrl/` does not read the Ghidra export, decompiles, disassembly of `analysis/files/*` or BBLib2 itself; the emulator traces may be read as data (register, value, order). The vendor's RF register list, shaping table, TX configuration words and TX power code 0x37 are copied as data, nothing else.

### Build and install

`CTRL=own firmware/build.sh` gives `build/timebox-own.*` (build id suffix `-own`): a `BT=0` build plus `ctrl/*.c` and `bt/bt_peek.c` compiled with `-DCTRL_OWN=1`; `build.sh` refuses `MAINT=1` with `CTRL=own` unless `HOST=1` (and `BT=1` altogether since plan 20 M8.4) (the helper on our controller, section "Maintenance helper (plan 14)"). In every other build the `ctrl/` sources compile to nothing. `check.py timebox-own` applies the `BT=0` rules (no stage 1 or 2 code; `board_find_section` is allowed, the controller reads the BOARD trim; until plan 20 M8.4 also no BBLib2 section, no word into a BBLib2 range and 0xFF in every range the image covers) and its section 15: the controller and BT PEEK are linked, and **no 24 byte window of any BBLib2 range** (the dump bytes, looked for at every offset of the image; windows of fewer than 8 different byte values skipped) and none of the three thunks appears in the image (on a BT=1 image the same search finds every window). `check.sh` builds the variant (in the job of the helper build: both write `build/helix`) and checks it. Install it with `update.py` like any build; put the main build back the same way afterwards. Since M5.1 the controller is compiled apart into `build/own/`; since M5.2 the linker script puts it in `.ctrl` and `.ctrl_ro` in the gap 0x2890A8..0x29B8B8, as in the `HOST=1` build (`check.py` section 12 checks that every input section of `build/own/ctrl_*.o` lies there and nothing else does; `.bt_host` is empty again), and the heap floor is 56 KiB (section "Classic BTstack on our controller (plan 20 M5.2)").

### Commands

| Host sends | Unit replies |
|---|---|
| `@@TBX OWN START [skip=<ID,ID,...>]` | bring up (below) and a new random static address: `@@OWN start rc=1 ms=<n> trim=<RF 0x3C> c8=<0x4000C8> anaf=<reg 0xF before>-><after> adpll=<RF 0x66 at the first poll> tries=<polls> tab=<the 11 ADPLL table values> addr=<aa:bb:cc:dd:ee:ff>` or `@@OWN start rc=0 ms=<n> step=<irq\|board\|ana\|clock\|adpll\|timer>` (radio off again); `@@ERR own on`; with `skip=` the listed recipe rows are left out (section "Finding the needed steps (ablation)"), the reply ends with `skip=<IDs, or ->`; `@@ERR own skip <ID>` for an unknown or not skippable ID, before any register access |
| `@@TBX OWN STEPS` | the skippable rows, one `@@OWNSTEP id=<row> step=<M step> what=<text>` line each, then `@@OWN steps n=<count>` (no hardware access) |
| `@@TBX OWN ADV <ms> [2\|3\|conn]` | advertising every `<ms>` (100..10000) plus a random 0..10 ms, type value 3 (default) or 2, or connectable with `conn` (ADV_IND, type value 0, section "The link (plan 20 M4.1)"): `@@OWN adv rc=1 interval=<ms> ticks=<n> type=<0\|2\|3> addr= conn=<0\|1>`; `@@OWN adv rc=0 step=clock` (radio off) or `step=timer`; `@@ERR own off`, `@@ERR own adv` (already advertising: stop and start again), `@@ERR own scan` (scanning), `@@ERR own link` (a link is up), `@@ERR args OWN`. With `conn` the link reports follow (`@@OWNCONN`, `@@OWNLL`, `@@OWNDATA`) |
| `@@TBX OWN DISCONNECT` | ends the link with LL_TERMINATE_IND (reason 0x13): `@@OWN disconnect rc=1`, then `@@OWNCONN down ... reason=16 why=local` when the central acknowledged it (or after the supervision timeout); `@@ERR own off`, `@@ERR own nolink` |
| `@@TBX OWN SCAN <window ms> <interval ms> [addr=<aa:bb:cc:dd:ee:ff>\|name=<text>]` | passive scan (section "Scanning (plan 20 M3)"; window 10..1000, interval from the window to 10000): `@@OWN scan rc=1 window= interval= wticks= iticks=<ticks of 1.25 ms> addr=<ScanA> filter=<-\|addr=..\|name=..>`; `@@OWN scan rc=0 step=clock` (radio off) or `step=timer`; `@@ERR own off`, `@@ERR own adv` (advertising), `@@ERR own scan` (already scanning), `@@ERR own nomem` (no heap for the packet ring: since M8.2 its 768 bytes come from the heap from `OWN SCAN` to the stop), `@@ERR args OWN`. Then the `@@OWNRX` lines |
| `@@TBX OWN STOP` | `@@OWN stop ms=<n> irq= refills= events= received= reported=`; `@@ERR own off` |
| `@@TBX OWN STATUS` | `@@OWNSCAN scan=<0\|1> window= interval= filter= received= bad= dropped= filtered= reported= types=<counts of PDU types 0..7, then 8..15 together>`, `@@OWNLINK conn=<connectable advertising on> up=<0\|1> links= refused= peer= pt= interval= latency= timeout= win= offset= hop= sca= chans= ev= events= anchors= missed= skipped= trunc= stray= rx= rxctrl= rxdata= rxbad= rxdrop= tx= procs= maxtx= maxrx= a84= a88= lost= reason=<hex\|-> why=<word\|->` (the link up, or the last one; section "The link"), then `@@OWNSTATUS on= adv= interval= type= addr= up=<s> left=<s to the automatic stop> clk=<0x4F0808> rd= wr= lead=<ring indexes read from the hardware> irq= irqmax=<us> timer= ring= le= lec= seq= none=<handler runs per source> refills= late= events= st160= st164= st154=<status bits seen> st178= irqstk=<used>/<size> slot=<runs with a data slot 1 status> st142=<its bits seen> stop=<-\|cmd\|auto\|seq\|storm\|error\|ext>` (the last session's counters while off; clk, rd, wr, lead `-` while off) |
| `@@TBX BT PEEK ...` | as in section "Bluetooth stage 1" (`bt/bt_peek.c`, moved out of `bt_hci.c` unchanged); "radio on" means our controller has the baseband clock on |

`tools/tbx.py own start [--skip ID,ID]|stop|status|steps|disconnect`, `own adv MS [2|3]`, `own adv MS --conn [--seconds S]` and `own scan WINDOW INTERVAL [--addr A | --name N] [--seconds S]` send these and decode the replies (`--help`); an `@@ERR` reply prints a plain message and exits 1. Every other `@@TBX` command of a `BT=0` build works as usual. `events` counts scan windows while scanning.

### Bring up (`ctrl/ctrl_hw.c`): the minimum recipe M1..M23, one log line per phase

```
own: M1 BOARD trim 0x55, role 0; 0x4000C8 <after the pulse>; analog reg 0xF <before> -> <after>
own: M2..M9 clock on, reset pulse, shared RAM clear, pointers, LE defaults, RamBase <addr>, enables off, ring idle, IRQ 9 handler in (<n> ms)
own: M10..M13 command loop 0x7000..0x7700, timing block, 6 ticks (<n> ms)
own: M14..M15 RF list, ADPLL bit 2 clear at the first poll (RF 0x66 3600), locked after 1 poll(s)
own: ADPLL table <11 values; unit 1 under BBLib2: 03e7 03f2 03ea 03cc 03d5 03cd 03e1 03bd 03ba 03d3 03c3>
own: M16..M23 RF 0x64 0x0C, shaping table, RF power block, access address, TX power 0x37, counters: up in <n> ms
own: AdvA <aa:bb:cc:dd:ee:ff> (random static, new at every start)
```

M1 is our existing part (BOARD bt record, the 0x4000C8 RF clock pulse, the analog bus and analog register 0xF, as in `bt/bt_hw.c`); M2 the clock gate and **one** 20 ms reset pulse (the vendor makes two: recipe risk 2); M3..M8 shared RAM, pointer registers, LE defaults, RamBase (the address of our block of radio buffers, section "The link"), all 30 interrupt enables off, the ring idle; M9 our handler on IRQ 9; M10..M12 the unclear steps kept (command loop, timing block); M13..M19 the RF list, the ADPLL calibration (100 ticks, then RF 0x66 bit 2; up to 10 polls, then step `adpll`: the vendor's fallback sweep is not copied), RF 0x64 and 0x0C, the shaping table in its window, the RF power block; M20..M23 link masks, the LE access address, TX power 0x37, per slot counters. Writes are never verified by reading back (recipe risk 5); the reads that are in the vendor sequence are made and ignored. About 410 ms in the model.

### Advertising (`ctrl_adv.c`, `ctrl_ring.c`)

`OWN ADV` writes the advertiser of data slot 1 (M24 = D1..D12: crypto context clear, TX and RX flags, link mask bit 1, command 0x7100, LE link select 0x40, the 16 data bytes `02 01 06 0c 09 TimeBox-Own`, type value at 0x4F0A01, header 0x56 (6 + 16 with TxAdd 0x40), AdvA, 0x4F0A2E, 0x4F0A84, 0x4F0124 bit 8, 0x4F0A82 = 0x37) and starts timer 2 (D13, compare 2). One tick later the handler starts the ring (E1: read index 0, write index 4, lead 2, the refill enable 0x4F011C bit 0), then refills four entries per interrupt (E2..E5; no ring lock; lead 3, then 4), one interrupt every 4 ticks (5 ms, about 200 per second). An event is the lead entry `2801` and `2582`, `2682`, `2782` (channels 37, 38, 39, the only channel values written) with `2000` (data slot 1); the first at the first refill, then every interval plus a random 0..8 ticks (0..10 ms, the Core spec's advDelay); every other entry is padded as E4 (first halfword only, kind 1, its other bits kept). Per event nothing else is written (E7).

The handler reads 0x4F0178 first (bit 0, a sequencer end: line 9 masked, the poll stops the radio and logs `own: radio off (sequencer end status 0x....)`), then the timers, the ring, and 0x4F0164 and 0x4F0154.. (written back with the value read when they show bits: recipe risk 7). It counts per source and logs nothing; at most 26 register accesses per run in the model. `late` counts refills that found the read index already past the write index.

### Scanning (plan 20 M3: `ctrl_scan.c`, `ctrl_ring.c`, `ctrl_cmd.c`)

`OWN SCAN` sets up the scanner of data slot 1 in the order BBLib2 used in the emulator (`../analysis/bt/ctrl/m3-scan-trace.md` section 2, rows 1 to 14): D1..D5 as for advertising (crypto context, TX and RX flags, link mask bit 1, command 0x7100), 0x4F0A0E and 0x4F0A04 read and written 0 (passive), 0x4F0A05 = 1, ScanA at 0x4F101E (our random static address of `OWN START`; only a SCAN_REQ would use it), 0x4F0124 bit 1 (the only receive enable: bits 5 and 6, scan responses, stay off), 0x4F0A82 = 0x37, then timer 2 (compare 2) as for advertising. No 0x4F0A60, no TX header, no RF register. One log line: `own: M3 passive scanner in data slot 1, ScanA <addr>; ring through timer 2; windows of <w> ms (<n> ticks) every <i> ms (<n> ticks) on 37, 38, 39 in turn; filter <f>`.

The ring (section 3 of the trace, the same as unit 1 showed): every entry of a scan window is `2583`, `2683` or `2783` (kind 0x83, channel 37, 38, 39 in bits 8..14, the only channel values) with `2001` (data slot 1, low bits 1); a window is window / 1.25 ms entries on one channel, windows start interval / 1.25 ms apart and take the channels in turn; when the interval is longer, the entries between windows are padded as E4 (only the kind rewritten to 1). The first window starts at the first refill. Refills as advertising: four entries every 5 ms. Never a kind 0x82 entry (nothing is transmitted).

Receive, in the handler (section 4): on 0x4F0164 bit 1 (written back first, as every LE status) the enable 0x4F0124 bit 1 is cleared (one packet per arming), then the header byte 0x4F0A08, the length byte 0x4F0A09, AdvA (0x4F103C, 6 bytes), the data (0x4F1090, length minus 6 bytes, whole words) and the low byte of 0x4F0A2A (RSSI, taken as a signed dBm value as the vendor reports it, not calibrated) go into a ring of 16 packets in RAM; a length byte outside 6..37 counts as `bad` and is not copied, a full ring counts as `dropped`. Then it re arms at once (0x4F0A0E bits 0..1 cleared, the enable set again: the vendor's order; BBLib2 re arms 0.1 to 10 ms later from its process pass). More than 40 packets between two refills (they cannot fit in 5 ms of air) turn the enable off and mask the line (`stop=storm`, `own: radio off (receive storm: over 40 packets in 5 ms)`). The hardware holds only the last packet, so a packet arriving before the handler took the previous one replaces it *(inferred, `m3-scan-unit.md`)*.

Reports, from a 20 ms software timer in the main loop:

```
@@OWNRX t=<ms since the scan setup> type=<PDU type, header bits 0..3> at=<TxAdd, header bit 6: 0 public, 1 random> addr=<aa:bb:cc:dd:ee:ff> rssi=<dBm> data=<hex, length - 6 bytes>
```

Without a filter each address (with its type) is reported at most once per second (32 addresses remembered; the others count as `filtered`); with `addr=` only that address, with `name=` only packets whose Complete or Shortened Local Name starts with the text (case sensitive), each matching packet reported. `OWN STOP` (the radio fully off) ends a scan and reports what the handler had copied; `received` counts packets with a good length (copied or dropped), `types` those per PDU type. `tools/tbx.py own scan WINDOW INTERVAL` prints each report decoded (PDU type name, address type, address, RSSI, the AD structures with the local name as text, TargetA of an ADV_DIRECT_IND) for `--seconds` (default 10, at most 900), then sends `OWN STOP` and prints a summary per address (reports, PDU types, RSSI range, name).

Not done in M3: active scanning (SCAN_REQ, 0x4F0124 bits 5 and 6, scan responses), the channel and a time stamp of a packet, a CRC status (none found: the hardware probably drops bad packets itself *(inferred)*), scanning while advertising.

### The link (plan 20 M4.1: `ctrl_link.c`, `ctrl_ring.c`, `ctrl_cmd.c`)

`OWN ADV <ms> conn` sets the advertiser up as for M2 with the type value 0 (ADV_IND, the vendor's value for it, `m4-conn-trace.md` 3.1) and arms the connect path: 0x4F0124 bit 8 (D11) is the only enable, as the trace's. **Connect** (in the handler, 0x4F0164 bit 8, written back first): bit 8 cleared (one connect per arming), the capture pair (count = 0x4F0A48 >> 2, microseconds = 0x4F0A40 >> 2: the end of the CONNECT_IND), the header byte 0x4F0A0C (bit 6: InitA type), InitA (0x4F1036) and the 22 bytes of LLData (0x4F10E6) read. A field out of the Core spec's range (interval 6..3200, latency up to 499, timeout 10..3200 and longer than (1 + latency) x interval x 2, window 1..8 and below the interval, offset up to the interval, hop 5..16, at least two data channels, not the advertising access address, PDU type 5) refuses it silently: bit 8 set again, advertising goes on, `@@OWNCONN refused field=<name>`. Else the access address goes to 0x4F1008, the CRC init to 0x4F1714, the ring switches to the link (the advertising entries already handed to the hardware, the event's 38 and 39, made idle: one halfword each), and the setup of the trace (3.4) follows in its order, in the same handler run (the vendor does it in its next process pass): 0x4F0114 bit 2, 0x4F0A80 = 1, 0x4F0A8E = (offset + 6 x interval + 1) / 8 + 1, 0x4F0A86 = 0x64, 0x4F0114 bits 3, 0, 1, 5 (0x2F); data slot 1's TX and RX flags and lengths, 0x4F020C = 0, 0x4F020E = 1, the RX descriptor (our RX buffer, 0x90FF, 1), the RX flags 0 (armed); 0x4F0102 = 0xC0 then 0xD6; 0x4F0A82 = 0x37. No clock entry, no crypto context, no RF register is written (the trace writes none; slot 1's crypto context was cleared by D1).

**Radio buffers.** RamBase (M6) is now the address of one static block in `ctrl_link.c` (`ctrl_pool`): the RX buffer at offset 0x10 (260 bytes) and two TX buffers (32 bytes in M4.1, 252 since M4.2 for data PDUs of 251 bytes); the D cache is cleaned and invalidated (stage 1's routine, as the vendor's receive handler does) before the CPU reads what the radio wrote and before the radio gets what the CPU wrote.

**Events** (planned in the ring refill, which in link mode reads the clock with the read index: the entry at the write index runs in count clock + 1 + (write index - read index) modulo 40). Each event is a lead entry (`2B01 2001`; the first event's lead carries its channel, `0701 2001`) and 2 or 3 entries of kind 0x85 with the data channel in bits 8..14 and `2001`. The channel is channel selection algorithm 1 (`ctrl_csa1`: (last unmapped + hop) modulo 37, remapped through the used channels); a channel map update applies from its instant. The time: the newest anchor heard of an event at least two events back plus the intervals (before any anchor, the CONNECT_IND end + 1.25 ms + the window offset, with the transmit window; across a connection update, the old intervals to the instant, the window offset, the new ones after it, with the update's window), and the receive window opens the widening before it: (central's clock accuracy + 500 ppm) x the time since that anchor, rounded up, plus a 46 us guard except for event 0. The first 0x85 entry runs in the count where the window opens; 0x4F0A84 = 0x800 + the microseconds into that count, 0x4F0A88 = 0x8000 | field << 11 with field 2 (from 768 us on), 3 (earlier in the count) or 4 (the window opens in an earlier count); 3 entries when the field is not 2 or after LL_LENGTH allowed longer PDUs, 2 else, more when the window needs them (at most interval - 2); **plan 20 M8.2 S3** (`m8-plan.md` 10.6 to 10.9): once our PDUs may be longer than 27 bytes, enough entries to reach the expected anchor plus the central's empty PDU (80 us), T_IFS and our longest PDU with header, MIC and CRC, + 40 us (2,390 us for 251 bytes encrypted; before, 400 us after the anchor, and a window moved 240 us earlier into the count before took the third entry's place: device 1's idle app links whose anchor sat there held our long replies until the phone's supervision timeout; `test/host_ownhost.c` `t_room`, 25 anchor positions). This gives every value of the trace (0x0AED 0x9800, 0x0AAE 0x9800, then 0x0BD3 0x9000; at the update 0x0BD3, 0x0BC8, then 0x0BBD) *(inferred: what the two registers mean and the 500 ppm and 46 us are read from the vendor's values, not known)*. The pair is written in the refill that writes the lead; if the event before has not finished (short intervals), at its window closed status or the next refill instead. A window wider than half the interval minus 150 us ends the link (Core spec 4.5.7, reason 0x08). Slave latency is accepted but every event is listened to.

**Anchors and supervision** (0x4F0154, handled in the order 0, 1, 2, 5, 3): bit 0 (established) clears its enable, 0x4F0A8E = timeout x 4, 0x4F0A0E = 0; bit 2 (anchor) clears its enable, reads the capture pair, sets it again: the anchor is matched to the event whose entries hold that count; bit 5 (window closed) sets 0x4F0A80 bit 0, then the pending work below; bit 3 (the hardware supervision count ran out) ends the link (0x08, or 0x3E before the first event). Our own backstop in the refill: no anchor for the supervision timeout (0x08, `why=sup_sw`), none in 6 intervals after the transmit window (0x3E). After a connection update instant is heard, 0x4F0114 bit 3 is cleared, 0x4F0A8E reloaded with the new timeout x 4, bit 3 set (the trace's order).

**Data path** (data slot 1 status 0x4F0142, read only: it clears itself in the emulator's model; open on the unit). **Read in every handler run, link or not** (plan 20 M8.2 S3, `m8-plan.md` 10.7: on device 1 its TX status, bit 6, came in the handler run that ended the LE link at once on a MIC failure, and held line 9 with its enable 0x4F0102 already 0; read only while a link was up it stayed, and 32 runs later the interrupt storm rule stopped the radio and the phone's classic link; BBLib2 reads every link's status in every run); with no link up a status is only cleared. The host model now keeps this status pending whatever its enable, and clearing the enable no longer clears it (`test/host_ctrl.c` `pending`, the enable write); `test/host_ownhost.c` checks no stop after the MIC failures (`t_enc`, and `t_classic` beside the classic link with our PDU acknowledged by the bad one). Bits 1, 2, 4: the RX buffer holds header, length, payload PDUs up to the total at RX descriptor +6; only the LLID is used (SN, NESN, MD are the hardware's, `m4-conn-trace.md` 5.3); empty PDUs are skipped; LL control PDUs go to a queue of 8, data PDUs (LLID 1 and 2) are counted and their first 16 bytes reported; then +6 = 0 and 0x4F0404 = 0 re arm the buffer. TX, one LL control PDU at a time: 0x4F020C = 1, the buffer after the one 0x4F020E names (the trace's choice) if its flag reads 1 and its +6 0, else the other; payload into our TX buffer, the descriptor (type 0, flags max payload << 8 | 0x0F, offset, length), then its flag 0. Bits 6, 7: done when +6 reads 0. **The pending work** (received control PDUs answered, the next TX handed over, a received LL_TERMINATE_IND ending the link) runs at the window closed status or in a refill outside every event, so an answer goes out in the event after the request, as the vendor's.

**LL control** (Core spec 5.1; opcode and length checked, a wrong length or an unknown opcode gets LL_UNKNOWN_RSP): LL_VERSION_IND answered once with version 8 (Bluetooth 4.2: what we do), company 0xFFFF (none), subversion 0x2041; LL_FEATURE_REQ with LL_FEATURE_RSP, byte 0 = the central's features AND ours: Extended Reject Indication and LE Data Packet Length Extension only (no encryption, so no ping); LL_LENGTH_REQ with LL_LENGTH_RSP 251/2120/251/2120 (the RX buffer holds 255 payload bytes, 0x90FF), the new limits in force once it is acknowledged (TX flags 0xFB0F from then, as the trace); LL_PING_REQ with LL_PING_RSP; LL_CONNECTION_UPDATE_IND and LL_CHANNEL_MAP_IND applied at their instant (a second update received while the planner still needs the first one's instant is kept and follows it; an instant not after the last event already planned ends the link, 0x28); LL_TERMINATE_IND from the central ends the link after the event that acknowledged it (reason as received), ours (`OWN DISCONNECT`, reason 0x13) ends it when acknowledged (0x16); LL_ENC_REQ is refused with error 0x1A, Unsupported Remote Feature (Core spec 5.1.3.1: our features do not offer encryption; 0x06 "PIN or Key Missing" is for a peripheral that has encryption but whose host has no key), in LL_REJECT_EXT_IND (03 1a) when both sides have Extended Reject Indication, else LL_REJECT_IND (1a). Answers to procedures we never start are ignored. Nothing is initiated by us except the termination.

**Reports**, from a 20 ms timer in the main loop (the handler only fills a ring of 16):

```
@@OWNCONN up t=<ms since ADV> peer=<InitA> pt=<0 public, 1 random> interval= latency= timeout= win= offset= hop= sca= chans=
@@OWNLL t= ev=<event counter> dir=<rx|tx> pdu=<LL control PDU, hex>
@@OWNDATA t= ev= llid=<1|2> len= data=<the first 16 bytes>
@@OWNCONN down t= reason=<error code, hex> why=<peer|local|sup_hw|sup_sw|est|instant|widen|plan> events= anchors= missed= rx= tx= procs=
@@OWNCONN refused t= field=<interval|latency|timeout|window|offset|hop|map|aa|type>
```

plus `own: link up with ...` and `own: link down, reason 0x.. (...)` log lines. After a link ends the radio stays on (every ring entry padded) and `OWN ADV` (connectable or not) or `OWN SCAN` may follow. `tbx.py own adv MS --conn --seconds S` prints the reports decoded (LL PDU names, reasons) for S seconds; `tbx.py own disconnect` waits up to 5 s for the end; `tbx.py own status` adds a summary of the link.

**Not in M4.1:** no host (no HCI, no BTstack: data PDUs from the central are counted and shown, never answered, so a GATT client gives up after its own timeout), no encryption, no procedures started by us other than the termination, no connection parameter request procedure (LL_UNKNOWN_RSP), only one link, only the 1M PHY.

### Classic without a host (plan 20 M5.1: `ctrl_classic.c`, `ctrl_l2cap.c`, `ctrl_ring.c`, `ctrl_cmd.c`)

Plan: `../analysis/bt/ctrl/m5-plan.md` section 3 (M5.1, step S5). The `CTRL=own` build (`HOST=1` has classic too since M5.2) page scans as a slave, holds a basic rate link with our own link manager and answers L2CAP with a small test responder, so the PC (BlueZ) can page it, read its features, version and name, `l2ping` it and loop data through it (`tools/bench/classic_loop.py`). Clean room as above: written from `m5-classic-trace.md` (sections 3, 4, 8 to 14, 39 and the M5.1 additions of section 40), `m5-ring.md` and the Core spec (Vol 2 Part B 6.3.3.1 the sync word, Part C the link manager, Vol 3 Part A L2CAP). **Run on device 1 2026-11-16:** the PC found it by inquiry, paged it and looped 6,000 frames through L2CAP with 0 lost in 10 minutes (`analysis/bt/ctrl/m5-plan.md` 10). Supervision on the air is shown only in host tests.

**The classic test address.** `OWN START` makes a classic BD_ADDR of 48 random bits besides the LE address: the LAP outside the reserved inquiry codes 0x9E8B00..0x9E8B3F, never the unit's own addresses of `bt/bt_addr.h`. The phone has a bond with device 1's public address and must never page into this build; the `CLASSIC` reply shows the address to page.

**Commands** (`ctrl_cmd.c` header has every line):

```
@@TBX OWN CLASSIC <seconds 1..900> [disc]  ->  @@OWN classic rc=1 seconds= disc= addr=<BD_ADDR> name=TimeBox-Own cod=240414
@@TBX OWN CLASSIC STOP                     ->  @@OWN classic stop rc=1 link=<0|1>
@@TBX OWN DISCONNECT                       (a classic link: LMP_detach 0x13)
```

Refusals: `@@ERR own off`, `own classic` (on already; also `SCAN` and `ADV <ms> conn` while classic is on), `own scan` (LE scanning), `own link` (an LE link, or connectable advertising: not together with classic in M5.1), `own noclassic`, `own nomem` (the state comes from the heap), `args OWN`. Non connectable `OWN ADV` may run at the same time, in either order (the advertiser leaves data slot 1 alone while classic has it). The scans last the given time; once a master has paged us, the link holds until it ends, then classic is over (scanning does not restart; `@@OWNCL end why=<time|stop|link>`).

**Setup** (main context, the trace's order, 3.1): once per session the classic rows the M2 bring up leaves out (B16 the AFH reset of piconet 1, C10 its command 0x60A0 and fine counter, C13 our sync word entry at 0x4F1280 computed from our LAP with the Core spec's BCH code, B15 the class of device 0x240414 at 0x4F128C as two halfwords, C33 the GIAC entry at 0x4F1290, C14's scan mode word 0x4F0910 = 0, 4, 0x24); then data slot 1 (D1..D5); with `disc` the inquiry scan (0x4F08F4 = 0x10, 0x4F0916/18 = 0x2400, clock entry 1, 0x4F0910 bit 0, data slot 2 with the EIR `0c 09 "TimeBox-Own"` as DH1 in its TX buffer 0, handed over, 0x4F0122 bit 13); the page scan (clock entry 1 flags bit 0, 0x4F0910 bits 2..3 = 1 for R1, 0x4F0122 bit 7, the command 0x2800 for air slot 1, 0x4F091A = 0x1000). The Core spec's default activities: page scan window 0x12 slots every 0x800 (9 ring entries `6003 4001` every 1024 counts), inquiry scan window 0x12 every 0x1000 (9 entries `600A 4002` every 2048 counts, half a page scan interval after a page scan window); before each inquiry window 0x4F091A = 0x1000 and 0x4F0122 bits 0, 1, which the handler clears at the response (`@@OWNCL inq`).

**The ring with classic.** Every entry that is neither an advertising event's nor the LE link's gets classic's entry for its count, else padding: LE advertising takes its counts and classic the rest, as BBLib2 shares the ring on the unit (`m5-classic-trace.md` 39.2). Classic alone starts the ring itself.

**Page scan hit** (0x4F0162 bit 7, in the handler, 4.2 and 4.3 of the trace in one run): 0x4F0122 bits 7 and 13 cleared, RX flag B, clock entry 1 flags 0; the FHS block read (the master's sync entry at 0x4F12CC + 0xC P, its class of device, its clock at 0x4F12C4, the flags and the clock offset at 0x4F12C8/A as the unit holds them, 39.1); the LT_ADDR to clock entry 1 + 0x1C, the piconet clock event, the no receive limit 800; then clock entry 1 mode 1, the device state slot (0x4F0888 = 5, 0x3E80, 0x8000), both TX buffers free, our RX buffer armed (0x4F122E = 0x6000 | 260, the size of our buffer; BBLib2 writes 0x62A8 for its own 680 byte buffers: bits 0..12 read as a length, *inferred*), TX power 0x37, clock entry + 4 = 0x010A, the slot enables 0x00F7, 0x4F1314 = 0x0E00. The entries already handed to the hardware get the link's entry at once (`60L3 4001`, kind 3 with the LT_ADDR in bits 4..6), so the master's first POLL is heard; the scans stop. An FHS with LT_ADDR 0 is refused (`@@OWNCL refused`), scanning goes on. The master's BD_ADDR is rebuilt from its sync word (LAP in bits 34..57, UAP, NAP).

**The exchange** (data slot 1 status 0x4F0142, read only as for LE): bit 0 (a packet from the master, a one shot) clears its enable and clock entry + 4 back to 0x000A; bits 1, 2, 4 read the RX descriptor (+6 length, +8 type, +0xA LLID, the payload header's flow bit, the length): a length 0 is a POLL or NULL (the hardware writes those too, 39.1), a length that differs from the status word's or above 27 bytes is dropped and counted, the rest goes to a queue of 16 for the main loop, then +6 = 0 and 0x4F0404 = 0. With the queue full the buffer stays held, so the hardware does not acknowledge and the master sends again. TX one packet at a time (0x4F020C = 1, the buffer after the one 0x4F020E names, type, flags, offset, length, its flag 0): LMP as DM1 with 0x0707, L2CAP frames in pieces of at most 27 bytes (DM1 up to 17, DH1 above; 0x0506 for the first piece, 0x0505 for the others), only while the master's flow bit says go. Bits 6, 7: done when +6 reads 0. Single slot packets only (our features say so).

**Supervision**: the hardware's no receive counter of data slot 1 (0x4F1318, one step per count, cleared by the master's packets; limit 800 from the hit, then the supervision timeout halved: 0x7D00 slots by default or the master's LMP_supervision_timeout, 0 keeps the default). Bit 5 ends the link (0x08, `why=sup_hw`, or `est` if the master never sent). Every refill reads the counter: above 800 it arms bit 0 again (0x010A, L11). On the unit the counter goes back to 0 at its limit, and bit 5 is reported only in a count that runs the link's entry (plan 20 M6.1, `m6-plan.md` 9.1, read with `BT PEEK 4F1330 4` during `OWN MUTE 20`); our own backstop therefore ends the link (`why=sup_sw`) when the counter dropped from a value that the counts since the last refill would have brought to the limit: a wrap, not a packet heard (it used to wait for the limit plus 80 counts, which the counter never reaches). With `OWN MUTE` longer than the limit our side now ends at the limit, as a real loss.

**AFH as slave** (plan 20 M6.2, both `CTRL=own` builds; `analysis/bt/ctrl/m6-afh.md`, the Core spec Vol 2 Part B 2.6.2.5, Part C 4.1.4): our LMP features offer AFH capable slave (page 0 byte 4 bit 3; with a host page 0 is `3F 00 00 00 48 00 1B 80`), so the phone as master sends LMP_set_AFH (no answer on the air). The main loop writes the map the way BBLib2 does: the set the hardware does not use (0x4F0B00 + 0x10 P bits 12..13 name the set in use, `m6-afh.md` 10), + 0 with our EBRAM area 0x4F14F8, the set's instant, the map and the table of used channels (even channels up, then odd ones; an empty map gives 0, 2, .., 38), then the control word without and with bit 15 (N, the mode, (16 x CLK27..7 + E) mod N). An instant already passed (or more than 2^25 counts ahead) becomes the piconet clock plus 5 counts. The link's ring entries carry bit 12 (`70L3`) from the ring count of the instant on, exactly, not 7 to 16 counts late as BBLib2's; the instant is turned into a ring count through the offset of the piconet clock from our native clock (one count's phase is the only uncertainty, `ctrl_classic.c` `afh_install`). Mode 0 clears bit 12 from its instant and leaves the block as it is; mode 0 while AFH is off is ignored; a map with fewer than 20 channels is taken as sent. At the link's end with AFH on the block is reset (0x3200, 0x3200, bit 14), and when the piconet clock wraps past 2^26 with AFH on, the map is written again into the other set (BBLib2's rule). LMP_set_AFH as master: LMP_not_accepted 0x1A as before. Logs: `own: AFH map <N> channels (mode <m>) set <s>, instant <counts> (<ahead> counts ahead)` and `@@OWNCL afh t= n= mode= set= inst= ahead= late= src=peer|wrap map=<hex>`; `@@OWNCLASSIC ... afh=<maps taken> afhn=<N in use>`. Host tests (`host_ctrl` "classic AFH"): the table and the control word against every row of `m6-afh.md` 7 and the unit's 7 control words of its section 10; four maps in turn with the writes in order and the model's hardware taking each set at its instant (bits 12..13 = s + 1, bit 15 cleared, as the unit), bit 12 from the instant's count exactly, a passed instant, mode 0, the end with AFH on, the clock's wrap, a link without a map. Not yet run on a device.

**The piconet clock event** (0x4F016A bit 0, enabled at the hit as BBLib2 does; `m5-classic-trace.md` 40): the fine counter of clock entry 1 read; at exactly 0 or 4999, and no such shift in the last 0x2000 counts, the main loop writes 0x4F090E = 0x1386 or 1 and the command 0x4A00 or 0x4800 (`@@OWNCL pico`, `@@OWNCL shift`). What the commands do is inferred (a half count shift of the piconet's slots); the lines show whether the unit ever raises the event.

**Link manager** (main loop, Core spec Vol 2 Part C, as slave, the request's TID): features (page 0 `10 00 00 00 08 00 01 80`: timing accuracy, AFH capable slave (M6.2, below), EIR, extended features; page 1 all zero: no host bits; no 3 or 5 slot packets, no encryption, no SSP, no role switch, no sniff, no EDR, so a PC treats us as a basic device that needs no pairing at low security), version (8, 0xFFFF, 0x2041 as our LE link layer), name ("TimeBox-Own"), host connection request (accepted, then our LMP_setup_complete with TID 1), timing accuracy (250 ppm, 10 us), clock offset (our native clock minus the piconet clock, bits 16..2), max slot 1 accepted and more refused (0x1A), supervision timeout adopted, slot offset, quality of service, page (scan) mode noted or accepted, detach (the link ends with its reason). **LMP_au_rand ends the link with our LMP_detach 0x13, never LMP_not_accepted 0x06** (key missing: a phone may delete its bond; `why=guard`). Encryption, role switch, hold, sniff, park, power control, SCO, channel classification, SSP and the test mode: LMP_not_accepted 0x1A; LMP_in_rand (legacy pairing) 0x18; key PDUs outside a procedure 0x24; unknown opcodes 0x19; extended opcodes the same through LMP_not_accepted_ext.

**L2CAP responder** (`ctrl_l2cap.c`, main loop): frames reassembled from LLID 2 and 1 up to 680 bytes. Signalling: Information Request (extended features none, fixed channels signalling only, others not supported), Echo Request answered with the same data (`l2ping`), Connection Request: PSM 0x1001 accepted on CID 0x0040 (then our Configuration Request, MTU 672), every other PSM refused (0x0002), Configuration Request accepted as it is (its MTU kept), Disconnection answered, unknown codes Command Reject. Data on CID 0x0040 goes back unchanged on the master's CID (the loopback).

**Reports** (from the 20 ms timer; the handler only fills a ring of 16):

```
@@OWNCL up t=<ms since CLASSIC> peer=<BD_ADDR> lt= p= sr= psm= cod= clk=<master's clock> clkofs= flags=
@@OWNCL lmp t= dir=<rx|tx> op=<opcode, or 127/<extended>> tid= pdu=<hex>
@@OWNCL setup t= supto=<slots> limit=<counts>           @@OWNCL supto t= slots= limit=
@@OWNCL l2 t= dir= cid=1 code= id= len= data=<first 20 bytes>
@@OWNCL chan t= state=<open|closed> lcid= rcid= mtu=    @@OWNCL data t= n= len= sent=<1|0>
@@OWNCL inq t= n=      @@OWNCL refused t= flags=      @@OWNCL pico t= fine=      @@OWNCL shift t= fine= reload= cmd= rc=
@@OWNCL down t= reason=<hex> why=<peer|local|sup_hw|sup_sw|est|guard|stop|detach_to> rx= tx= lmprx= lmptx= frames= sent= echoed= bytes= bit0=
@@OWNCL end t= why=<time|stop|link>
```

`OWN STATUS` adds `@@OWNCLASSIC state=<off|scan|up|done> ...` (the counters of the current or last classic run; since M6.2 ending with `afh= afhn=`). `tbx.py own classic SECONDS [--disc] [--watch W]` prints the reports decoded (LMP and L2CAP names, reasons) until classic ends; `tbx.py own classic-stop`; `tbx.py own status` adds a classic summary.

**On the PC** (after `own start`, `own classic 120 --disc`, the address from the reply): `bluetoothctl scan on` shows "TimeBox-Own"; `hcitool info <addr>` reads the features, version and name; `sudo l2ping -c 20 <addr>`; `python3 tools/bench/classic_loop.py <addr> --seconds 600` loops payloads of 4 to 600 bytes every 100 ms on PSM 0x1001 and exits 1 on any loss or mismatch; switching the PC's Bluetooth off ends the link by supervision (0x08 after 20 s, or the timeout the PC set).

**Not in M5.1:** no host (no HCI), no pairing, no authentication, no encryption, no multi slot or EDR packets, no AFH, no role switch, no sniff, one link as slave only, no LE link at the same time (non connectable advertising only), no paging.

### Finding the needed steps (ablation)

The bring up keeps 38 rows of the recipe (`../analysis/bt/ctrl/m2-recipe.md`, Class column U) without knowing whether the hardware needs them. They can be left out one at a time on the unit. `ctrl/ctrl_hw.c` has one table, `ctrl_skip_tab` (ID, minimum recipe step, what it writes); the ID is the recipe row, and every write group of that row in `ctrl_hw.c`, `ctrl_adv.c` and `ctrl_ring.c` is wrapped in `CTRL_SKIPPED(SK_<ID>)`.

**27 rows can be skipped:** B4, B6, B8A, B8B, B8C (the three parts of recipe row B8), B9, B13, B19, B20, C8, C11, C14, C15, C16, C17, C22, C25, C32, C38, D1, D2, D3, D5, D9, D10, D11, D13 (`tbx.py own steps` lists them with what they write). C17, C22 and C25 are the three tick waits (no write). D13 is the timer 2 start: skipped, the ring is started at once (E1) instead of one tick later (the recipe's M25 allows both).

**Never skippable, even if marked U:** every RF register write (0x4F2000..0x4F23FF), the RF power block (M19, rows C26..C31, so C27, C29 and C31 are not offered), the interrupt enables off (M7), the ring initialisation (M8), the IRQ handler install (M9), the clock gate and reset pulse (M2), and the bounded waits and stops the safety rules need. U rows the own code does not have at all are not in the table either: B0, B14, B21, C1, C2, C4, C7, C12, C37 (never written, so already "skipped"); C21 only reads the RF table (a log line and the address seed) and stays.

`@@TBX OWN START skip=B4,C11` brings the radio up without those rows (an unknown or not skippable ID: `@@ERR own skip <ID>`, nothing touched). The set stays in force for the following `OWN ADV` and `OWN SCAN` (so the setup rows D1..D13 can be skipped too) until `OWN STOP` (or any stop of the radio) clears it; `OWN STATUS` shows it as `skip=`, the start reply ends with it, and one log line says which rows are skipped (`own: skipping recipe rows ...`). `tbx.py own start --skip B4,C11` and `tbx.py own steps` do the same from the host.

`tools/bench/ablate.py` runs the whole experiment (stdlib only, host `python3`; copy it flat into `~/divoom/tools/` next to `tbx.py` like the other bench helpers). Unit 1 runs the `CTRL=own` build; unit 2 advertises nearby; the host's Bluetooth is on and `bluetoothctl` works (the phone's Bluetooth is off, as for the PC Bluetooth updates). For the baseline (nothing skipped) and then each row it does: `own stop`, `own start --skip ID`, `own adv 200`, `bluetoothctl --timeout 12 scan le` in the background with `bluetoothctl info <our address>` after 6 s for the RSSI, `own status`, `own stop`; then `own start --skip ID`, `own scan 10 10 --name TimeBox-Dev --seconds 15` (packets of the named unit counted, never its address), `own status`, `own stop`. The table (ID, what it writes, start ok, adv seen, RSSI, unit 2 packets, late, none, notes) is printed and written to `analysis/bt/ctrl/traces/unit/ablate-<date>.md` and `.tsv` (gitignored), after every row. It stops at once, and tells the radio to stop, if the unit stops answering or on Ctrl-C.

```sh
python3 tools/bench/ablate.py --dry-run                   # the plan, nothing touched
python3 tools/bench/ablate.py                             # the baseline, then all 27 rows (about 17 minutes)
python3 tools/bench/ablate.py --ids B4,C11 --port <port>  # some rows; --name, --adv-seconds, --scan-seconds, --out
```

Tests without hardware: `test/host_ctrl.c` runs a session pair per row (START skip=ID, ADV, STOP; START, SCAN, STOP) and compares its writes with the baseline: exactly the row's writes are missing, nothing else changes, the checks still pass, the set is gone after STOP; all rows together; refusals of the IDs above (no register access); `STEPS`. `test/check_tbx_own.py` covers `own steps`, `own start --skip` and its refusals against the simulator, and `ablate.py --dry-run`.

### Safety (plan section 2.3)

* Only channels 37, 38, 39 (constants); the vendor's RF list, TX configuration and TX power code as data; interval at least 100 ms. A scan transmits nothing (kind 0x83 entries only, passive configuration, no scan response enables).
* The link (M4.1) transmits only on the data channel the algorithm or the channel map gives (0..36) and only in kind 0x85 entries planned for an event; the advertising channels stay constants. Every loop of the planner is bounded (at most 64 events skipped in a refill, else the link ends, `why=plan`); the handler logs nothing (the reports go through a ring) and makes at most 68 register accesses per run in the model (the connect). A link up counts as activity: the poll moves the automatic stop while it lasts, so the radio stops 15 minutes after the link ended.
* Classic (M5.1) transmits only in its ring entries (page scan, inquiry scan, the link), on the channels the hardware's hopping gives, with the vendor's RF settings and TX power code unchanged; its command writes (0x60A0, 0x7100, 0x7200, 0x2800, a shift) are the bounded command writer's (a stopped clock: `@@OWN classic rc=0 step=clock`, radio off); the handler logs nothing and makes at most 75 register accesses per run in the model (the hit with the setup). A classic link counts as activity like an LE link; after classic ends the 15 minutes start again.
* The radio stops by itself 15 minutes after `OWN START` or the last `OWN ADV` or `OWN SCAN` (`stop=auto`), at a sequencer end status (`stop=seq`), at an interrupt storm (more than 100 handler runs in one 100 ms poll, about 20 expected, runs that took a received packet not counted; or a receive storm as above: `stop=storm`), at update mode, power off, soft reset and a charger unplugged in offline charge (`stop=ext`, `own_stop`). Every stop: line 9 masked, the 30 enables off, the handler removed, the reset pulse, the clock gate off. No settings save (sector erase) runs while the controller is on.
* Every wait is bounded by the microsecond timer: a wait of n ticks gives up after (n + 2) ticks plus 2 ms, a command write after 3 ticks plus 2 ms (step `clock`, radio off); a clock read needs two equal reads of 0x4F0808.
* No RF register access of any kind after M19 (recipe section 5 item 1); BT PEEK keeps skipping 0x4F2060..0x4F23FF unless FORCE (which hangs the unit here: no link is ever up). No baseband access with the clock gated: the first one follows the clock gate and the reset release, none follows the stop.

### Tests without hardware

* `test/host_ctrl.c` (`check.sh`): the `ctrl/` sources against a recording register layer and a hardware model on virtual time (clock 1.25 ms, timer 2, the ring one entry per tick with the refill status latched when the entries left equal the lead, statuses and enables as `../analysis/bt/ctrl/m1-emulator.md` section 3, ADPLL bit 2, the unit's ADPLL table). Checks: every write of ours appears in BBLib2's emulator trace for the same phase with the same value (`test/ctrl-expected.txt`, made from `analysis/bt/ctrl/traces/adv-1250.log` by `test/ctrl_expected.py`: addresses, widths and values only, no device address; exceptions, checked against our own values: RamBase, AdvA, the data, the type value); the 252 writes of M2..M23 and the 36 of D1..D13 in the recipe's order; the waits (6, 100, 100, 8 ticks; command writes two ticks apart); no access with the clock gated, no RF access after M19; a stopped clock (from the start, or in the ADPLL wait) and an ADPLL that never locks end in `rc=0` with the radio off; BOARD and analog bus failures touch no baseband register; the stop sequence; the refusals; the sequencer end, the LE status write back, an interrupt storm, `own_stop`; BT PEEK; a 60 ms IRQ blackout the ring recovers from; an hour as four sessions of 15 minutes (100, 200, 1000, 10000 ms, types 3 and 2, the IRQ taken up to 1.5 ms late): no entry runs without having been rewritten since its last run, no late refill, events only as lead + 37, 38, 39 spaced by the interval plus 0..8 ticks (every value of the delay seen), padding as E4, the automatic stop at 15 minutes, about 200 interrupts per second, the handler silent and short.
* Scanning in `test/host_ctrl.c`: the model gets an air like the emulator's (`m3-scan-trace.md` section 7: advertisers of a chosen header, address, data, length byte and RSSI, each heard in the first kind 0x83 entry after it is due, latched only with the enable set, a packet over one not yet taken replaces it; a status still pending takes the handler again at once). Checks: the 30 setup writes in the trace's order and nothing else; every write of the scan against BBLib2's scan trace (phases `scan` and `scanring` of `test/ctrl-expected.txt`, from `traces/scan-1250.log`; ScanA left out and checked against our address); the ring for windows and intervals 10/10, 10/40, 25/30, 30/100, 1000/1000, 10/10000 (window / 1.25 ms entries of kind 0x83 with 2001 per window, channels 37, 38, 39 in turn, windows the interval apart, padding as E4, no stale entry, never kind 0x82); each handler run with a packet in the vendor's order (status back, enable cleared, header, length, AdvA, data, RSSI, 0x4F0A0E bits cleared, enable set); the report lines against the air for ADV_IND, ADV_DIRECT_IND, ADV_NONCONN_IND (no data, 31 bytes), ADV_SCAN_IND, a bad length; the once per second rule, the address and name filters (Complete and Shortened Local Name, prefix, case); a packet over one not yet taken; 200 ms without the main loop (16 kept, the rest `dropped`); a status that latches at every re arm (receive storm); the refusals and scanning and advertising refusing each other; 15 minutes of scanning (30/100, four advertisers, the IRQ up to 1.5 ms late) ending by the automatic stop, the counters agreeing with the air, the handler silent and at most 48 register accesses per run (42 seen).
* The link in `test/host_ctrl.c` (M4.1): the model gets a scripted central like the emulator's (`tools/bbemu/conn.py`): it connects after the second connectable advertising event on 37 (header, InitA, LLData, the capture pair, 0x4F0164 bit 8), sends one packet per event at its own anchors with its own channel selection algorithm 1 written apart from ours, keeps SN and NESN, and plays the hardware: heard only in a kind 0x85 entry with `2001` on its channel in the anchor's count, the capture pair and 0x4F0154 bits 0, 1, 2 at the anchor and 5 at the end of the exchange, TX acknowledgement and RX store into our buffers (0x4F0142 bits 6, 7, 1; the status clears when read), the supervision count loaded by 0x4F0A8E. Checks: `ctrl_csa1` against the test's algorithm for 2000 maps; BBLib2's scenario (version, feature, length, ATT request, update at its instant, terminate): the 32 writes of the connect and the setup in the trace's order in one handler run, every write of the link against the trace's link phase (`test/ctrl-expected.txt` phase `link`, from `traces/conn-1250.log`; our buffer offsets and the ring padding apart), all 35 events heard on the right channels, 0x4F0A84/0x4F0A88 equal to the trace's values at events 0, 1, 2 and around the update instant, spacing 24 then 40 counts, every answer in the event after its request with the right bytes, the TX descriptors (type 0, 0x1B0F, our buffers, alternating), the reports and STATUS; the channel map update, two connection updates (the second received in the first one's instant event), ping, an unknown opcode, a wrong length; LL_ENC_REQ refused both ways; data length 251 (0xFB0F, three entries per event) and data PDUs of LLID 2 and 1; a silent central (our timeout, then the hardware's with a faster count, then a central that never sends: 0x3E); `OWN DISCONNECT` three times in a row with connectable advertising again, the refusals while a link is up, STOP and `own_stop` during a link; five CONNECT_IND fields out of range refused, the next one taken; drift of -150..+150 ppm over 30 s, intervals of 7.5 ms (0x4F0A84 never written during an exchange), 50 ms and 1 s, window offsets down to 0; 16 minutes of a link (the radio stays on) and the automatic stop 15 minutes after it ended; no gated or RF access, the handler silent and at most 68 register accesses per run.
* Classic in `test/host_ctrl.c` (M5.1): the model gets a scripted classic master written from the notes, not from `ctrl_classic.c` (like the emulator's `tools/bbemu/classic.py` and `clink.py`): an inquirer answered only when the GIAC and our sync word entries are the Core spec's (the test computes them its own way, checked against the three values of the notes) with the EIR from TX buffer 0 of the entry's data slot; a page answered in a page scan entry of the commanded air slot with R1, filling the FHS block as the unit holds it (39.1) and latching 0x4F0162 bit 7; then one exchange per count in the link's entries only (the no receive counter, bit 0, acknowledgements, RX stores while 0x4F0404 is 0, else a NAK and a resend, POLLs that write the RX descriptor, the slave's descriptors checked: DM1/DH1 sizes, 0x0707 for LMP, 0x0504 | LLID for data), and an LMP and L2CAP script with checks of every answer. Checks: the classic prep and scan setup writes in the trace's order and against `ctrl-expected.txt` phase `classic` (from `traces/pagescan-1250.log` by `ctrl_expected.py`; our address, buffers and the page scan only values apart); the windows (9 entries, 1024 and 2048 counts apart, inquiry 512 after a page scan's), the inquiry responses and EIR; the hit and the setup in the trace's order in one handler run; every exchange heard; every LMP answer with its TID (features, extended pages 1 and 2, version, name, timing, clock offset, max slot, host connection, setup complete both ways, the refusals with 0x19, 0x1A, 0x18) and never 0x06; the supervision limits; every L2CAP answer and loopback of 10 to 672 bytes equal; a busy main loop (the buffer held, NAKs, nothing lost); an FHS with LT_ADDR 0 refused without a storm and the next page taken; supervision by bit 5, by our backstop, before the first packet; the au_rand guard; DISCONNECT, CLASSIC STOP and OWN STOP with a link; LE advertising every 100 ms before or after CLASSIC with every event on time and every missed exchange on an advertising entry; the piconet clock event (0x4F090E, the commands, the 0x2000 count hold off); the refusals; the handler silent, at most 75 register accesses per run, no gated access, the heap block freed.
* `test/check_tbx_own.py`: `tools/tbx.py own ...` and `bt peek` against `host_ctrl pty` (the same code as a simulator over a pseudo terminal); scanning with three advertisers in the simulator's air (`@@SIM AIR`): the decoded reports and the summary, the filters, status while and after scanning, the refusals; the link with the simulator's central (`@@SIM CENTRAL [script]`): `own adv --conn --seconds`, `own status`, `own disconnect`, the refusals, and a central's LL control exchange decoded.

### Open points (recipe section 4, open risks)

The link (M4.1), for the unit session: whether 0x4F0142 clears when read (else the receive storm guard stops the radio, `stop=storm`); the meaning of 0x4F0A84/0x4F0A88 (copied as the vendor's values; their effect on the receive window is inferred); the unit of the supervision count 0x4F0A8E (the vendor loads 20 before the first event and timeout x 4 after it; a count that runs out early ends the link with `why=sup_hw`); whether the hardware raises 0x4F0154 bit 0 and bit 5 as the model does (without bit 5 the pending work runs in the refills); the TX buffer choice through 0x4F020E and who sets the TX flag back; whether the capture pair stamps the packet start or the access address (the 46 us guard covers the 40 us of preamble and access address); the low bits of the ring entries' second halfword for the link (`2001` as the trace; unit 1 used data slot 2 and clock entry 1 with the vendor, we use slot 1 and write no clock entry, as the emulator trace); whether rewriting the advertising entries already handed over (the event's 38 and 39) at the connect is safe (the vendor leaves them).

Classic (M5.1), for the unit session with the PC: whether 0x4F0162 bits 0, 1 latch at an inquiry response and bit 13 never (an interrupt storm would stop the radio); whether the hardware answers the page with only our sync word, the scan registers and the ring's page scan entries (no FHS of ours is written: the hardware builds it); whether rewriting the entries already handed over at the hit (the link's from the next count) is safe (BBLib2 leaves them and loses the master's first polls); the RX descriptor's +2 field (ours 0x6104 for a 260 byte buffer, BBLib2's 0x62A8); whether a POLL latches 0x4F0142 bit 1 (both handled) and whether a POLL clears the no receive counter (if only data packets clear it, an idle link ends after the supervision timeout: BBLib2 relies on the same counter); whether and when 0x4F016A bit 0 comes and what the shift commands do; whether a classic link and LE advertising sharing data slot 1's setup disturb each other on the air.

The unclear steps are all kept for the first try; one reset pulse instead of two (risk 2); whether the hardware sends PDU type 2 for the value 3 (risk 8: `OWN ADV <ms> 2`); the refill rule and the padding rest on the vendor's software and the unit's final ring state (risk 6); extra interrupt sources on real hardware (risk 9) are counted and written back, or stop the radio.

## BTstack on our controller (plan 20 M4.2)

Plan: `../analysis/bt/ctrl/m4-plan.md` section 2 "M4.2" (approved 2026-11-15). **Part A**: the build, the HCI layer, the seam in `bt/bt_port.c`, BTstack LE only, the host tests. **Part B**: LE link encryption (section "Encryption" below), so that the app's command writes, which need an encrypted link, work. **Run on device 1 2026-11-16:** the app on the Pixel 8a connected over LE, encrypted with the stored key, wrote the time and stayed up for 10 minutes; missed connection events with the phone (12.5 %) were found there and cut to 1.1 % by the planner change (0.76 % over 20 minutes) (`analysis/bt/ctrl/m4-plan.md` 9, 9.3).

### Build

```sh
env CTRL=own HOST=1 firmware/build.sh      # build/timebox-ownhost.* (build id ...-ownhost)
env CTRL=own HOST=1 MAINT=1 firmware/build.sh   # the maintenance helper on it (plan 20 M8.1):
                                                 # build/timebox-ownhost-maint.* (...-ownhost-maint)
```

The BT=1 sources (every compile unit with `-DBT=1 -DCTRL_OWN=1 -DCTRL_HCI=1`) without BBLib2 (no dump needed, no spans, no thunks): BTstack v1.8.3 (LE only in M4.2; **with classic since M5.2**, section "Classic BTstack on our controller (plan 20 M5.2)" below), the app link (LE GATT server), the key store and the settings as in the normal build, our controller with its HCI layer (`ctrl/ctrl_hci.c`). BTstack's objects go to `build/own/btstack/`, ours and the controller's to `build/own/`; the linker script puts the host in `.bt_host` and, since M5.2, the controller (`build/own/ctrl_*.o`) in `.ctrl` and `.ctrl_ro` at 0x2890A8 (section "Classic BTstack on our controller"). The ring of 4 KiB and the link layer's four ACL buffers of 251 bytes come from the heap while the radio is on (BBLib2's private heap of 22,000 bytes is not taken in this build). `check.py timebox-ownhost` (section 16): no BBLib2 byte anywhere, classic BTstack and the update link linked and reached, the host in `.bt_host`, the controller in `.ctrl`, the port's transport calls our HCI layer.

In `bt/bt_host.c` the classic parts were guarded by `BT_CLASSIC` (from `ENABLE_CLASSIC`, which every build has since M5.2), with small stubs where shared code called them; `bt_hw.c` and `btimage.c` were left out by `CTRL_HCI`. Since plan 20 M8.4 (BBLib2 left the tree) both guards and the stubs are gone: every BT=1 build is this one. M4.2 kept the normal and BT=0 images byte for byte the same (checked with a `git archive` copy of the previous commit and the same `BUILD_ID`), and so does M5.2 for the normal, BT=0 and helper images.

### The seam

The port calls `ctrl_hci_cmd` and `ctrl_hci_acl` (`bt/hci_link.h` since plan 20 M8.4; until then `bt/bblib.h` mapped the port's two BBLib2 entries, `bblib_hci_cmd` and `bblib_acl`, to them), with BBLib2's return codes (0 queued). The port's shim (answers for 0x1002, 0x1003, 0x041B) was off here and left with BBLib2: our HCI layer answers honestly. Everything the controller passes up goes into the same RX ring, so BTstack sees command answers, events and ACL in the order they happened. `ctrl_hci.c` also implements `bt.h`'s `bt_hw_*` interface (bring up through `ctrl_hw_start`, the ring, the 10 ms process timer that runs the port's hook, the address of the key region, the stop), so `bt_host.c` and the raw mode of `bt_hci.c` (`BT INIT`, `BT CMD`, `BT PRESET`) run unchanged on our controller.

### HCI layer (`ctrl/ctrl_hci.c`)

Commands (each answered at once): Disconnect, Set Event Mask, Reset, Write LE Host Supported, Read Local Version (HCI and LL version 0x08, company 0xFFFF, subversion 0x2041), Read Local Supported Commands (exactly these bits), Read Local Supported Features (LE supported, BR/EDR not; since M5.2 the classic features, section "Classic on our controller" below), Read Buffer Size and LE Read Buffer Size (251 bytes x 4; since M5.2 Read Buffer Size gives the classic 339 x 3), Read BD_ADDR, LE Set Event Mask, LE Read Local Supported Features (LE Encryption, Extended Reject Indication, Data Length Extension; no LE Ping: no authenticated payload timeout), LE Set Random Address, LE Set Advertising Parameters (ADV_IND, ADV_SCAN_IND, ADV_NONCONN_IND; public or random own address; all three channels; no filter), Data, Scan Response Data, Advertise Enable (0x0C while the link is up), LE Encrypt, LE Rand, LE Long Term Key Request Reply and Negative Reply. **LE Connection Update** gets Command Status 0x1A: as peripheral it would need the Connection Parameters Request procedure (LL_CONNECTION_PARAM_REQ), which our link layer does not have; BTstack's peripheral asks over L2CAP instead, and the central's LL_CONNECTION_UPDATE_IND is applied as in M4.1. Anything else: Command Complete with status 0x01. BTstack's LE only init sends 0x0C03, 0x1001, 0x1002, 0x1009, 0x1005, 0x1003, 0x0C01, 0x2002, 0x0C6D, 0x2001, then LE Rand and LE Encrypt (the Security Manager's keys) and the advertising commands; LE Read Remote Features and the data length commands are not sent (their bits are clear).

Events: Command Complete and Status, LE Connection Complete (before the first connection event), Disconnection Complete, Number Of Completed Packets, LE Connection Update Complete (at the instant), LE Data Length Change (when our LL_LENGTH_RSP is acknowledged), LE Long Term Key Request, Encryption Change and Encryption Key Refresh Complete (when our LL_START_ENC_RSP is queued, as the vendor's); masked as the host's event masks say.

ACL: one link, handle 0x0001. Down: BTstack's packet (at most 251 bytes, four queued) is cut by the link layer to the payload length in force (27, or 251 after LL_LENGTH): LLID 2 for the first piece of an L2CAP start, LLID 1 for the rest; descriptor flags `max payload << 8 | 0x4 | LLID` (`m4-conn-trace.md` 5.2); LL control PDUs go first, one PDU in flight at a time. Number Of Completed Packets once all pieces of a packet are acknowledged; a link that ends drops its queue (BTstack takes the credits back with the Disconnection Complete). Up: LLID 2 becomes packet boundary 10, LLID 1 boundary 01, written from the handler straight into the ring.

LE Encrypt uses the AES engine (0x4F0D02, plaintext at 0x4F1780, key at 0x4F1790, least significant byte first as on HCI; which half is the key is the emulator's reading, not yet proven on the unit). LE Rand: the random generator (section "The random generator" below; until plan 20 M8.0 AES-128 of a counter and the uptime, not proven random).

### Encryption (part B: `ctrl_link.c`, `ctrl_hci.c`)

The encryption start of the Core spec (Vol 6, Part B, 5.1.3.1) with the hardware's part as BBLib2 does it in the emulator (`../analysis/bt/ctrl/m4-conn-trace.md` 5.4, trace `conn-1250-enc.log`):

1. **LL_ENC_REQ** (plain): Rand, EDIV, SKDm and IVm kept; host data stops. The 10 ms process timer gives the link layer our SKDs and IVs (12 bytes from LE Rand's source), the link layer queues **LL_ENC_RSP** (SKDs, IVs) and the host gets **LE Long Term Key Request** (Rand, EDIV).
2. **The host's key** (LE Long Term Key Request Reply, least significant byte first): **SK = e(LTK, SKD)**, SKD = SKDm || SKDs, on the AES engine as LE Encrypt runs it (SKD at 0x4F1780, the LTK at 0x4F1790; the trace's placement), in main context. Then the **crypto context of data slot 1** (0x4F13B8 + 0x28 = 0x4F13E0) in the trace's order: control word | 4 (hold), control 0, SK at +4..+0x13 and **IV = IVm || IVs** at +0x14..+0x1B as they are in memory (least significant byte first), the RX packet counter (+0x22, 6 bytes) cleared, **control 5** (RX decryption on), **0x4F0114 bit 4** set; **LL_START_ENC_REQ** queued (it goes out plain: the TX bit is off).
3. **The central's LL_START_ENC_RSP** (encrypted): control | 4, 0, SK and IV again, the TX counter (+0x1C) cleared, **control 7** (TX encryption on); our **LL_START_ENC_RSP** queued (encrypted) and **Encryption Change** (status 0, enabled 1) to the host; host data flows again.

**MIC**: a received encrypted PDU keeps the MIC in its length byte but not in the buffer (the trace's reading, *(inferred, strong)*), so while control bit 0 is set the RX walk takes 4 off every length that is not 0 (empty PDUs are never encrypted); a length of 1 to 4 then is counted as bad. TX descriptors carry the payload length without the MIC (FACT of the trace), and the flags keep the largest payload (251: the MIC is outside the 251 bytes of LE Data Length, the air length byte reaches 255; the RX descriptor's 0x90FF allows 255). **MIC failure**: **0x4F0154 bit 4** *(inferred: the vendor sets its enable when the key is loaded and masks it in the handler; on unit 1 it was still enabled after 36 s of an encrypted link, so it does not fire at the switch)*: the enable is cleared, the link ends at once with **0x3D**, nothing sent (Core spec 5.1.3.1).

**Pause and key refresh** (5.1.3.2): LL_PAUSE_ENC_REQ (encrypted): LL_PAUSE_ENC_RSP queued (still encrypted) and RX decryption off (control 7 then 6); the central's plain LL_PAUSE_ENC_RSP: TX off (6, 4) and bit 4 off; its new LL_ENC_REQ runs the start again, ending in **Encryption Key Refresh Complete** instead of Encryption Change. LL_ENC_REQ on an encrypted link that is not paused gets LL_REJECT_EXT_IND (or LL_REJECT_IND) with 0x0C. **LL_PING** is answered (encrypted like every PDU then); the LE Ping feature bit stays off (no authenticated payload timeout). At the end of a link both directions go off in the vendor's order (control 7, 6, 4); the next advertising setup (D1) clears the context.

**Logs and status**: `own: link encrypted (encryption start)` or `(key refresh)`; the link down line counts the starts and the bit 4 statuses (`own: link down, reason 0x3d (mic), ...`); plan 20 M8.2 S3 (the app's link lost by timeout after our long replies stalled, `m8-plan.md` 10.6) adds after it `own: link TX: <n> events with a PDU in flight, <k> short; least room <us> us, need <us>; held <m> at most` (least room: after the expected anchor with a PDU over 27 bytes in flight, 0 when there was none; need: the most a PDU in flight needed; held: the most events one PDU stayed unacknowledged): per event pushed with a PDU in flight, the room its entries leave after the expected anchor against the exchange it needs (the central's empty PDU 80 us, T_IFS, ours with header, MIC and CRC: 2,350 us for 251 bytes encrypted); `OWN STATUS` adds `enc=<state> encs=<starts> mic=<bit 4 seen>` to `@@OWNLINK` (`enc`: 0 off, 1 our random wanted, 2 waiting for the host's key, 3 RX on and LL_START_ENC_REQ queued, 4 on, 5 pausing, 6 paused).

**Bond safety guard** (kept until M8.3, `m8-plan.md` 2.3 D1a; since M8.3, 2026-11-20, the default is `CTRL_KEY_MISSING` 1, the Core spec's 0x06 answers below, and `CTRL_DEFS=-DCTRL_KEY_MISSING=0U` brings the guard back): the host's **negative reply** ends the link with **LL_TERMINATE_IND 0x13** (Disconnection Complete 0x16 to the host): the Core spec's answer would be LL_REJECT_EXT_IND with 0x06 (PIN or Key Missing), and Android may delete its bond with the unit on that. It is a development measure that keeps the phone's stored bond with unit 1 while our controller is being brought up; it logs `own: LTK negative reply from the host: link ended with LL_TERMINATE_IND 0x13 (bond safety guard: never LL_REJECT_EXT_IND 0x06)`. **The switch `CTRL_KEY_MISSING`** (`ctrl/ctrl.h`, default 0: the guards here and in the classic link manager below; build with `env CTRL=own HOST=1 CTRL_DEFS=-DCTRL_KEY_MISSING=1U firmware/build.sh`) gives at 1 the Core spec's answers (Vol 6 Part B 5.1.3.1): LL_REJECT_EXT_IND (LL_ENC_REQ, 0x06), or LL_REJECT_IND 0x06 for a central whose LL_FEATURE_REQ lacks Extended Reject Indication; the link goes on unencrypted, the host's data flows again after the reject, and the host sees nothing but the Command Complete of its negative reply (no Encryption Change: nothing changed). After a pause (a key refresh) the spec ends the link instead, with LL_TERMINATE_IND 0x06. Logs `own: LTK negative reply from the host: LL_REJECT(_EXT)_IND 0x06, the link stays` or `...: after a pause, LL_TERMINATE_IND 0x06`. If the AES engine fails on the key reply the link ends the same way (`own: LTK reply from the host: the AES engine failed, ...`).

**For the unit session** (all *(inferred)* from the emulator and the M0 notes): that the hardware takes the key and IV in this memory order and strips the MIC from the buffer (a wrong guess shows as a MIC failure, 0x3D, at the central's LL_START_ENC_RSP, or as `rxbad`); that 0x4F0154 bit 4 is the MIC failure (if it fires at the switch instead, links end with 0x3D right after Encryption Change: `mic=` in `OWN STATUS`); which input of the engine is the key (open since M2, registers.md point 3: the session key uses the same placement as LE Encrypt, so a wrong guess breaks both); whether the hardware counts the packet counters itself (the model does; software never writes them after the start).

### Commands

While BTstack has the radio: `OWN STATUS`, `OWN STEPS`, `BT PEEK` work; `OWN START`, `ADV`, `SCAN`, `STOP` and `DISCONNECT` answer `@@ERR own host`. An `OWN START` session keeps `BT ON` out (`bt: refused: an OWN session has the radio`). `BT STATUS`, `BT LE`, `BT ON`, `OFF`, `PAIR`, `FORGET`, `NEWADDR`, `ERASEKEYS`, `DISCONNECT`, `HOLD`, `TRACE` work as in the normal build (the classic fields of `BT STATUS` read off); `BT CONNECT`, `RECONNECT`, `IRQMASK` and `AVRCP` are unknown words here (`@@ERR args BT`).

**`OWN MISSES`** (also in the `CTRL=own` build): the last 32 missed anchors of the current or last link, `@@OWNMISS <event>:<channel>:<ms> ...` (eight per line, oldest first; ms from the anchor heard before), then `@@OWNMISSES n=<misses since the link setup> kept= chans=<different channels among them>`. Misses on a few channels point to interference, misses spread over all of them to our timing.

**`OWN MUTE <s>`** (plan 20 M6.1, both `CTRL=own` builds; `tbx.py own mute S`): the classic link's ring entries idle for 1..60 s, so neither side hears the other: a link loss without a detach. `@@OWN mute s=<s>`, `@@ERR own nolink`, `@@ERR args OWN`; at its end `@@OWNCL mute t= end cnt=<the no receive counter> limit=<its limit>` and `own: classic link mute over, the link still up (...)` if the link lasted, else the usual `@@OWNCL down ... reason=08 why=sup_hw|sup_sw` once the counter reaches the supervision limit (test `host_ctrl` "OWN MUTE").

**`OWN ENTROPY ADC|CLK <n>`, `OWN ENTROPY MIC <n> [gain]`** (plan 20 M8.0, both `CTRL=own` builds; read the capture with `tools/bench/entropy_est.py`): raw samples of a candidate noise source for the random generator, n of 1..999999, nothing mixed, from a 1 ms soft timer. **ADC**: one triple a tick, the raw 10 bit codes of the key ladder, VBAT and aux (`drivers/adc.c`), lines `@@OWNENT a`. **CLK** (radio on only, else `@@ERR own off`): one a tick, the phase of the radio clock against the 1 MHz uptime in quarter microseconds, lines `@@OWNENT c`. **MIC**: the microphone at 8000 Hz mono, gain 0..10 (default 5; the stock records at 10, its loopback test uses 5), through `drivers/mic.c` (written from `analysis/bt/ctrl/m8-mic.md`: the stock power up, divider and L2 DMA receive of DMA id 0, polled with interrupt line 0 masked, every wait with a timeout): blocks of 256 samples, each tick polls the running block, the first 4 (128 ms; the stock throws away 100 ms) are thrown away, a kept block goes out one line a tick and the next starts after its last line, so there are gaps between blocks (the link carries about 11 kB/s, not 8 kHz live); lines `@@OWNENT m` of signed 16 bit samples as 4 hex digits (two's complement). Refused with `@@ERR own busy` while the player has the DAC (a sound, its warm silence or hold, A2DP, an alarm); a player that starts during the capture stops it (`(mic audio)`). Every source: `@@OWN entropy src= n=` (MIC: ` gain=`), lines of 24 samples (ADC: 24 triples), at the end `@@OWNENT end n= ms= skipped=<clk reads without two equal counts>` (MIC: then ` gain= blocks=<captured, the thrown away ones included>` and ` (mic <error>)` if the driver stopped it: `timeout` for a block not done in 0.5 s, `audio`, `dma`); `OWN ENTROPY STOP` ends it early; `@@ERR own busy` while one runs, `@@ERR own mic <error>` if the microphone does not open (`l2`, `latch`, `rate`, `dma`), `@@ERR own nomem` (no heap for its state: since M8.2 its 192 bytes come from the heap while it runs), `@@ERR args OWN` (tests `host_ctrl` "OWN ENTROPY" and "OWN SCAN and OWN ENTROPY: their buffers from the heap", `host_mic`).

**`OWN RNG`**, **`OWN RNG RESEED MIC|VBAT`** (plan 20 M8.0, `CTRL=own HOST=1` only): the random generator's state, one line: `@@OWNRNG state=<off|collecting|ready|katfail|limit> job=<start|reseed|-> src=<mic|vbat|-> pools=<pools kept> rct=<mic>/<vbat> apt=<mic>/<vbat> low=<mic>/<vbat> micerr=<microphone errors> last=<the last one, or -> reseeds= reseedfail= draws=<requests since the last seed> age=<seconds since it> credit=<the last seed's credit, bits>` (`src` the last seed's source; `rct`, `apt`, `low` count the pools thrown away by the repetition count test, the adaptive proportion test or a credit below 320 bits). `RESEED` starts one reseed from that source in the background (the microphone falls back to VBAT on any error or failed pool): `@@OWNRNG reseed start src=`, at its end `@@OWNRNG reseed rc=<1|0> src=<the source used> credit= ms=`; `@@ERR own rng` before the first seed, `@@ERR args OWN`. While the generator has the microphone, `OWN ENTROPY MIC` answers `@@ERR own mic open` (they share the block buffer) (tests `host_rng`, `host_ownhost`).

### The random generator

Plan 20 M8.0 (`ctrl/ctrl_rng.c`, the design in `analysis/bt/ctrl/m8-plan.md` 8.2): every random value of this build (LE Rand, the SKDs and IVs, AU_RAND and EN_RAND, the Simple Pairing nonces, the P-192 private keys, the advertising delay's seed, the host's first addresses and `BT NEWADDR`) comes from one **HMAC_DRBG with SHA-256** (SP 800-90A Rev. 1, 10.1.2; security strength 256, at most 1024 bytes a request, 2^24 requests from one seed). At the boot (`bt_host_boot`, whatever the `bt` setting) a known answer test runs a NIST CAVP vector (`drbgvectors_pr_false`, `[SHA-256]` group 1, COUNT 0) through the same functions (`rng: known answer test passed`; a mismatch leaves the generator never ready), then the first seed is collected: 2 **pools** of consecutive samples, 512 from the **microphone** (gain 10, the symbol a sample's low 8 bits; 4 blocks of 32 ms thrown away first), or 1024 from **VBAT** (one reading a millisecond, the symbol the low 4 bits; about 1 s a pool) when the microphone is busy 4 times a second apart (the player or `OWN ENTROPY` has it), fails otherwise, or fails a test; both failing: again after 10 s. Each pool is hashed whole with SHA-256 (a source byte, each sample as 2 bytes, the uptime after each 256 samples) and passes SP 800-90B's health tests (false alarm rate 2^-20, NIST's H: repetition count cutoff 6 microphone, 26 VBAT; adaptive proportion in windows of 512 samples 55 and 342) and a credit of at least 320 bits at half of NIST's figures (2.125 and 0.415 bits a sample: a pool is 1088 or 424 bits; the microphone's H is NIST's 4.25, the lowest measured: its input unplugged and the radio off, as at the first seed; plugged in 6.31 to 6.52; VBAT's 0.83 on battery, 3.04 on USB power where the charger's ripple adds to it; `analysis/bt/ctrl/m8-plan.md` 8.5, 8.6), or it is thrown away whole. Entropy input the 2 digests, nonce the uptime and the RTC registers, personalization a label and the build id: `rng: ready: mic, 2 pools, credit 2176 bits, <ms> ms`. **Reseeds** (one pool): after each radio start (the microphone, else VBAT) and every 600 s (VBAT only, never in the audio's way), `rng: reseed (<why>): ...`; a failed one is logged and counted, the state kept. **The radio start** waits for the first seed (at most 5 s, the main loop blocked, the watchdog fed; `bt_hw_init` itself too, so the raw mode's `BT INIT` as well), else `@@BT on rc=0 step=entropy`; once the key region is open it draws 32 bytes with the stored seed (tag `RSED`, 32 bytes) as additional input and stores them as the new seed (`bt: random seed mixed in and replaced in the key region`), so each start depends on every earlier one. Should the generator refuse (in practice unreachable), LE Rand answers Hardware Failure (0x03) without a value, the other draws get zeros, it is logged once, and the radio stops at the next process pass as for the stop requests below. All of it runs in the main context. What a sound starting during a microphone block does: `mic_block_done` reports `audio` at the next millisecond tick, the collector closes the microphone (which waits up to the end of the 32 ms block for the DMA) and goes on with VBAT; the player's own start is not delayed (its DMA and interrupt line 0 are its own), only that wait of up to 32 ms of the main loop falls into its lead in silence. Tests: `host_rng` (the CAVP vectors, the tests at their cutoffs, the collector with fake sources), `host_crypto` (HMAC in pieces), `host_clhci` (a refusal stops the radio), the microphone reseed queued behind another (`host_rng`), `host_ownhost` (the saved seed, the reseed, `OWN RNG`).

### Safety

The controller's own stop requests (sequencer end, interrupt or receive storm; a refused random number) switch the radio off at once and stop the host (`bt: own controller: ...: radio off, host stopped`). An interrupt storm (`CTRL_NONE_MAX`, 32 handler runs in a row with no status we serve) also logs what the handler found (plan 20 M8.2 S3: device 1 stopped so 21 ms after an LE MIC failure, the source unknown): `own: storm statuses (address=status/enable): 4f0144=0040/0040 ...; LE link state <0 off|1 armed|2 up>, encryption <enum ctrl_enc>`, every nonzero status among the registers BBLib2's handler reads (data slots 0..6, the LE connection words, ring, timers, classic, LE, piconets 0..2, voice, the sequencer end; `m0-control.md` 2) with its enable, read once by the handler as the stop starts (8 kept, then `and N more`; ` none` if all read 0); the `OWN` session's storm stop logs the same line (with the LE link state). **AES in software** (plan 20 M8.2 S3, `m8-plan.md` 10.9 to 10.11): the one shot AES-128 runs (the LE session key, HCI LE Encrypt) use `ctrl/aes128.c` (FIPS-197, about 1 KB, linked outside the controller's flash window as `own/aes128.o`), not the hardware engine 0x4F0D02: on device 1 the engine hung busy (0x3780: start and busy, never done) when a run started during an A2DP stream, every later LE encryption failed (`own: LTK reply from the host: the AES engine failed`) until a radio restart, and clearing its start bit did not free it. The links' packet encryption (AES-CCM, E0) stays in hardware. A probe at each radio start had shown the start clears done either way (ours or the vendor's write), so no stale done. The link down line's `own: link TX:` ends with `aes <word>`, the engine word when it is logged. The 15 minute automatic stop of `OWN ADV` does not apply: BTstack drives the radio as the normal firmware does. Transmission as in M4.1 (advertising on 37, 38, 39; data only in planned events on the algorithm's channel).

### Tests without hardware

`test/host_ownhost.c` (`check.sh`): BTstack built LE only for the PC, `bt_port.c`, `bt_host.c`, `bt_hci.c` and the `ctrl/` sources with `ctrl_hci.c`, against the hardware model and scripted central of `test/host_ctrl.c` (included whole; the model got the AES engine, data PDUs of 251 bytes, `enc:<Rand><EDIV>[:<SKDm><IVm>]`, `pause`, `badmic`, `skip:N`, a hook for a small GATT client, and AES-CCM in the hardware and in the central, below); `ld --wrap` records every command, ACL packet and event and lets the test put the spec's sample keys into one encryption start. 130 checks: the init sequence (every command answered with status 0, none unknown, HCI_STATE_WORKING); the advertising with the host's parameters (public AdvA, bt_host.c's data and scan response, 250 ms); a central connects (LE Connection Complete, the app link up in bt_host.c); the GATT client's MTU exchange (517), service and characteristic discovery, device name read and command write (refused: the link is not encrypted); a notification cut to 27 byte PDUs (LLID 2, 1, 1), then after LL_LENGTH (LE Data Length Change to BTstack) a 400 byte one in two 251 byte PDUs and a 400 byte write put together by BTstack; Number Of Completed Packets equal to the ACL packets sent, every credit back; LE Connection Update Complete at the instant (and bt_host.c's log line); six silent events in `OWN MISSES`; the commands above; a disconnect from the host and advertising again; **the encryption**: the model's AES-CCM (Core spec Vol 6, Part E) against the spec's sample data (Vol 6, Part C: SK 99ad1b52...c2c666, LL_START_ENC_RSP 9f cda7f448 one way and a3 4c13a415 the other); a link with a Rand and EDIV as BTstack makes them (the central holds the key BTstack gives: its stored bond): LL_FEATURE_RSP with LE Encryption, our LL_ENC_RSP (plain), the LE Long Term Key Request and BTstack's reply, SK and IV in the context equal to the central's (and to SK computed apart), LL_START_ENC_REQ plain, LL_START_ENC_RSP encrypted both ways, every MIC good, Encryption Change, key size 16 in BTstack, the context writes in the trace's order (`C4 C0 K I R C5 E1 C5 C0 K I T C7`: control word values, key, IV, counters, bit 4); then **the app's command write accepted and its reply notification (`@@PONG ...`)**, LL_LENGTH with a 400 byte notification in two encrypted 251 byte PDUs and a 403 byte write in pieces (length byte 255 on air), the packet counters of the context equal to the central's, an encrypted LL_PING; a key refresh (pause both ways, a new key, Encryption Key Refresh Complete, the command again); a PDU with a bad MIC (Disconnection Complete 0x3D, nothing sent, control 7, 6, 4); a reconnect with the same Rand and EDIV (the same key from BTstack) and the command again; a central with a wrong key (0x3D at its LL_START_ENC_RSP); a link on the spec's sample keys (the context holds the sample SK and IV, both LL_START_ENC_RSP on air as the spec lists them); Rand and EDIV zero: BTstack's negative reply, LL_ENC_RSP then LL_TERMINATE_IND 0x13, never LL_START_ENC_REQ or a reject (the guard); a link the central ends; `BT OFF`; in the raw mode LE Encrypt against the AES zero vector and FIPS-197 C.1 (the engine and the HCI command) and an unknown command (status 0x01).

## Classic on our controller (plan 20 M5.2)

Plan: `../analysis/bt/ctrl/m5-plan.md` section 3 (M5.2, step S7), the controller half: classic HCI for BTstack and the link manager's security in the `CTRL=own HOST=1` build. This section's host test drives it with a scripted host; BTstack with classic runs on it since the BTstack half (section "Classic BTstack on our controller (plan 20 M5.2)" below). **Run on device 1 2026-11-16:** the PC authenticated with its stored key and started E0 encryption, the Pixel 8a reconnected the same way and music played on our controller, 14,628 packets, 0 lost (`analysis/bt/ctrl/m5-plan.md` 11). Clean room: written from `m5-classic-trace.md` (15 to 22 authentication and encryption, 39 the unit), `m5-ring.md` and the Core spec (Vol 4 Part E the commands and events, Vol 2 Part C the link manager, Vol 2 Part H the security functions through `ctrl/ctrl_crypto.c`).

### Where the code is

* `ctrl/ctrl_classic.c`: the M5.1 baseband (scans, the page scan hit, the exchange, supervision, LMP) now also in the `HOST=1` build, with the host's side behind `CTRL_HCI` (its header lists every procedure); the `CTRL=own` build keeps M5.1's behaviour (the test address, the L2CAP test responder, single slot packets).
* `ctrl/ctrl_hci.c`: the classic commands and events (its header lists every one, with the status codes).
* `ctrl/ctrl_crypto.c`: E1, E3 and the key length reduction (proven apart, `test/host_crypto.c`); since M5.3 also the Secure Simple Pairing functions, below.
* `ctrl/ctrl_ring.c`: classic entries and the classic data slot's status in both builds.
* `ctrl/ctrl_link.c`, `ctrl/ctrl_hw.c`: with a host the radio block (RamBase) comes from the heap at every bring up (M6) and goes back at the stop.

### Design

* **Data slots and buffers.** The LE link keeps data slot 1; the classic link (and its page scan) has data slot 3 with its own buffers: RX 340 bytes (a DH5's 339), two TX buffers of 28 (DH1) and the EIR packet, behind the LE buffers in one radio block. With a host that block (1,204 bytes) comes from the heap while the radio is on: in `.bss` it left less than the linker's 60 KiB heap floor. *(inferred: data slot 3 works as data slot 1 does; BBLib2 gives each link a slot of 1..7)*
* **Both links at once.** The LE link's events take their counts in the ring, classic the rest (as LE advertising and classic already share it, `m5-classic-trace.md` 39.2); the handler reads the classic slot's status (0x4F0146) apart from the LE link's (0x4F0142). LE advertising stays on while classic is up.
* **Scans.** Write Scan Enable: page scan (bit 1) and inquiry scan (bit 0); the EIR packet is the host's EIR cut to the whole structures that fit a DH1 (27 bytes). With a link up the setting is kept and the scans run again after it (one classic link).
* **Connection.** LMP_host_connection_req: HCI Connection Request; Accept: LMP_accepted and our setup complete (we stay slave whatever role the host asks: no role switch until M6); Reject: LMP_not_accepted with its reason and Connection Complete with it; no answer in 5 s: 0x10 (the default Connection Accept Timeout). Setup complete both ways: Connection Complete (handle 0x0002) and LMP_max_slot 5.
* **Data.** Up: each baseband payload (up to 339 bytes) as one HCI ACL packet (boundary 10 or 01), straight into the HCI ring from the handler; while the ring is full the packet stays in the RX buffer unacknowledged (the master sends it again). Down: Read Buffer Size gives 339 bytes x 3 (a host packet maps to one DH5 once we send DH5); we send DM1 up to 17 bytes and DH1 up to 27 (we send little: signalling and acknowledgements), Number Of Completed Packets per host packet. ACL pauses during an encryption procedure.
* **Authentication** (Core spec Vol 2 Part C 4.2.1): the master's LMP_au_rand: Link Key Request, the host's key, LMP_sres = E1(key, AU_RAND, our address). Authentication Requested: Link Key Request, our LMP_au_rand (TID 1, 16 bytes from LE Rand's source), the master's SRES checked: Authentication Complete 0 or 0x05 (the link stays). The ACO of the last authentication either way is kept for the encryption.
* **The bond safety guard** (`CTRL_KEY_MISSING` 0; the default until M8.3). The host's negative reply to the master's challenge (or no reply within the LMP response timeout) ends the link with LMP_detach 0x13, **never LMP_not_accepted 0x06** (key missing), on which a phone may delete its bond. With `CTRL_KEY_MISSING` 1 (the default since M8.3, 2026-11-20) the answer is the Core spec's (Vol 2 Part C 4.2.1.2): LMP_not_accepted (LMP_au_rand, 0x06) with the challenge's TID, and the link stays; the same in the CTRL=own build without a host, where every challenge finds no key. For the host's own challenge the negative reply starts Secure Simple Pairing as initiator (M5.3, below), or where it cannot run gives Authentication Complete 0x18 and nothing goes to the phone.
* **Encryption** (4.2.5): mode 1 (2 taken as 1) accepted after an authentication; key size 7..16 accepted, above 16 our own 16, below 7 refused with 0x20 (the Core spec's minimum of 7, which BBLib2 does not keep); the start: Kc = E3(key, EN_RAND, ACO), reduced to the agreed size, into the crypto context of data slot 3 in BBLib2's order (control 0, the key least significant byte first, control, 0x0002, 0x0003) before our LMP_accepted; then Encryption Change. Set Connection Encryption sends our mode request (TID 1) and the master goes on. The stop: control 0x0001, 0x0000. E0 is hardware *(inferred)*. The crypto runs in the main context (the HCI command or the 10 ms pass), never in the handler.
* **Refused.** Role switch 0x21 (since M5.4 the phone's switch is accepted in the connection setup: section "The role switch (plan 20 M5.4)" below), hold, sniff, park 0x1A; the phone's Secure Simple Pairing (LMP_IO_capability_req) goes to the host as IO Capability Response and Request, its negative reply's reason goes back to the phone and into Simple Pairing Complete (since M5.3 a yes pairs, below). Create Connection: until M5.4 no paging (Connection Complete 0x04 after the page timeout); since M5.4 we page and are the master (section "Device 1 as master (plan 20 M5.4)" below).

### Features and commands we report

* Read Local Supported Features `3f 00 00 00 48 00 1b 80` (`CL_FEAT0_B0` 0x3F since M5.4, byte 4 0x48 since M6.2; M5.2 had `17 00 00 00 40 00 1b 80`): 3 and 5 slot packets, encryption, role switch and slot offset (M5.4), timing accuracy, AFH capable slave (M6.2), LE supported, EIR, simultaneous LE and BR/EDR, SSP, encapsulated PDU (SSP's public keys travel in it), extended features; no EDR, eSCO, sniff, hold, park, power control, AFH as master, Secure Connections (`m5-plan.md` decision 2). Page 1 (LMP): the host's SSP, LE and simultaneous bits.
* Read Local Supported Commands: exactly the commands of `ctrl_hci.c` (octets 0, 1, 2, 5, 7, 9, 12, 14, 15, 17, 18, 19, 20, 24 to 28, checked against the Core spec table in the test); never Write Secure Connections Host Support, so BTstack keeps P-192 and E0.

### Budget

Heap with the radio on (the host test, at M5.2): 8,704 bytes with the HCI ring (4,096), the LE host packets (4 x 256), the radio block (1,204) and the classic state (about 2,300); the link adds nothing. Static RAM: the `HOST=1` build's heap grew from 61,656 to 62,152 bytes at M5.2's controller half, before classic BTstack (the radio block left `.bss`; the classic state and statistics and the HCI layer's classic fields joined it). The current figure is 57,936 with floor 57,344 (main merged in after M8.2's S1: `OWN SCAN`'s packet ring and `OWN ENTROPY`'s state moved to the heap to stay above the floor, `../analysis/bt/ctrl/m8-plan.md` section 10.2; 59,168 at M6.4, `604b633`; 59,392 at M5.4, section "Device 1 as master" below).

### Tests without hardware

`test/host_clhci.c` (`check.sh`): a scripted host that sends HCI as our BTstack does (init and GAP setup, then the per link steps in BTstack's order), against `test/host_ctrl.c`'s model and its classic master (extended for M5.2: its own challenge and answers to ours with E1 under its key, the encryption as master with the context key checked against E3 and the reduction at our LMP_accepted, every context write logged, data only while the context matches, DH3 and DH5 after our LMP_max_slot heard only when the ring entries of all their counts are the link's, the RX buffer's armed size checked) and the LE central: the supported commands bitmap and features, the read backs, inquiry with the host's EIR, a phone connecting (Connection Request, Accept with role 0 staying slave, Connection Complete), the master's authentication and encryption (SRES, the context key and its write order, Encryption Change, key size 16), 900 bytes in DH5 packets put together by the host, 600 bytes from the host in two packets, Number Of Completed Packets; BTstack's order (remote features at once, page 1, Authentication Requested with our TID 1 challenge, Set Connection Encryption with our mode request, the ACO of our challenge in the key); a wrong key both ways; no key (detach 0x13, never 0x06; 0x18 for the host's challenge; the master's 0x06 passed up); key sizes 5, 7, 17 and the stop; LE advertising and an LE link at the same time with its events on time; disconnect both ways and page scan again; Create Connection's page timeout and cancel; reject and no answer (0x10); role switch, sniff, hold, IO capability refused; the HCI ring full for 1.5 s with nothing lost; supervision (0x08); the handler's limits; the heap back to empty at the stop.

### Open points

* Data slot 3 for classic, the RX descriptor's armed size (+2, bits 0..12: 340) and DH3 and DH5 reception (type 0xB, 0xF in +8) are *(inferred)*: the first PC session with stored keys shows them.
* The order in which the hardware reads the context key (L18) is proven only when a real peer's encrypted packets decrypt.
* Settled: `ctrl_crypto.c`'s SAFER+ tables equal BBLib2's (the Core spec's arithmetic); from `5a6c6b6` to M5.3 they were made at run time (512 bytes of RAM), since M5.3 they are constants again, printed by `test/crypto_vectors.py --tables` and let through by `check.py` (below). The key reduction table (`cr_gpoly` since M5.3, the name `cr_g` went to the SSP function) is a byte table of numbers (`check.py` `BYTE_TABLES`). Two public tables of classic BTstack (RFCOMM's CRC-8 table, A2DP's AAC sampling frequencies) also equal bytes of BBLib2's data window; `check.py` lets them pass after checking them against their definitions (the user's decision, 2026-11-16).

### Secure Simple Pairing crypto (plan 20 M5.3)

`ctrl/ctrl_crypto.h`'s second half, P-192 as the stock controller (no Secure Connections), every value most significant byte first: `cr_sha256` and `cr_hmac_sha256` (ours, from FIPS 180-4 and RFC 2104; one block at a time, 64 bytes of message schedule), `cr_f1`, `cr_g`, `cr_f2`, `cr_f3` (Part H 7.7), `cr_p192_public` and `cr_p192_dhkey` on **micro-ecc** v1.2 (`third_party/micro-ecc/`, BSD 2-clause, unmodified, `tools/UPSTREAM.md`). Our `uecc_p192.c` sets micro-ecc up: secp192r1 only, its portable C code with 32 bit words (the same code in the host tests), fast reduction mod p and the square function, no RNG (the caller draws the private key; no random Z blinding). `build.sh` compiles it to `build/own/ctrl_uecc.o` in both own builds (in `.ctrl` with the controller) in **ARM state**: GCC makes UMULL and UMLAL of its 64 bit products, which Thumb-1 lacks.

* `cr_p192_dhkey` checks the peer's key first (`uECC_valid_public_key`: not all zeros, both coordinates below p, on the curve) and ours (1..n-1); on a refusal it returns 0 and writes nothing. micro-ecc's ladder also refuses (0, never a wrong point) the private keys 1, n-2, n-1 and a peer point with x = 0: 3 in 2^192 for a random key, the caller draws again.
* Cost (ARM state, counted in Unicorn on the target code, an estimate until measured on the unit): about **4.07 million instructions** per `cr_p192_public` and 4.08 million per `cr_p192_dhkey` (Thumb would be 9.65 million); at 240 MHz and 1 to 2 cycles per instruction about 17 to 34 ms each, so it runs in the main loop, never in the handler, and the caller should split it from other long work. f1, f2, f3: about 63,000 instructions. Deepest stack about 690 bytes (the DHKey).
* Size: linked into the `HOST=1` image (all six SSP functions kept with `-u`, as the pairing procedure will call them) `.ctrl` grows by 6,876 bytes of code and `.ctrl_ro` by 428, leaving 19,920 of 75,792 bytes below 0x29B8B8 (`ctrl_uecc.o` alone is 9,628 bytes of text before gc).
* `check.py` section 15: SHA-256's K and H(0), SAFER+'s e and l and micro-ecc's P-192 parameters (p, n, G, b, only those bytes of its curve structure) are the same standard numbers as BBLib2's; each is let through after it is recomputed (cube and square roots of the primes, 45^i mod 257, FIPS 186-4's P-192 checked: G on the curve, n G at infinity), and a window only if every place it occurs lies wholly inside them (the user's decision). `sha_start` reads H(0) through an empty asm: otherwise GCC put the eight words into its literal pool, outside the checked object, and section 15 failed.
* Tests: `test/host_crypto.c` (566 checks): SHA-256 (FIPS 180-4's three examples, every length up to 130 bytes), HMAC-SHA-256 (RFC 4231 cases 1 to 7, keys of 0 to 150 bytes), P-192 (Part G 7.1.1: public keys, DHKeys both ways; refused keys), f1, g, f2, f3 (Part G 7.2) and random inputs against `tools/bbemu/btcrypto.py`.

### Secure Simple Pairing in the link manager (plan 20 M5.3)

The controller half of the first pairing (`m5-plan.md` 3, M5.3): `ctrl/ctrl_classic.c` (its header, "pairing" and "P-192", lists every step and status) and the HCI side in `ctrl/ctrl_hci.c`. P-192 only, Numeric Comparison, which with our host's IO capability (NoInputNoOutput) is Just Works; written from the Core spec (Vol 2 Part C 4.2.7, Part H 7, Vol 4 Part E) and `m5-classic-trace.md` 23 to 30. **Run on device 1 2026-11-16:** the PC paired as a new device with Just Works, our controller the responder (Simple Pairing Complete 0 about 240 ms after the start, key type 4, encryption on), reconnected with the new key, and the key also worked with BBLib2 afterwards; P-192 took 26.8 ms (`analysis/bt/ctrl/m5-plan.md` 12). Still shown only in host tests: the failure paths, our controller as the initiator, and a phone pairing as a new device.

* **Both roles.** Responder: the phone's LMP_IO_capability_req gives IO Capability Response and Request; our host's reply goes back as LMP_IO_capability_res. Initiator: the host's Authentication Requested without a key (Link Key Request, negative reply) starts it when the host's Simple Pairing mode is on, the peer's SSP bits are set and the link is not encrypted: IO Capability Request, the host's reply, our LMP_IO_capability_req (TID 1). Then the public keys (encapsulated header and three payloads, the initiator's first, each accepted before the next), the responder's commitment, the nonces (the initiator checks the commitment), User Confirmation Request with g() mod 10^6, the DHKey checks (the initiator's first; the responder holds the initiator's until its own host said yes), the link key f2, Simple Pairing Complete 0 and **Link Key Notification**, then the mutual authentication under the new key without a Link Key Request (as initiator our Authentication Complete comes after the peer's half, at most 1 s later, so BTstack's encryption request never crosses the peer's challenge). Every PDU of a pairing carries the initiator's TID; byte order: least significant byte first on the air and in HCI, most significant first for `ctrl_crypto.h`, turned at the edges.
* **The key type: 0x04** (unauthenticated combination key from P-192; 0x05 only when both sides report DisplayYesNo). BBLib2 reported 0 (a legacy combination key). Tested against BTstack (`test/host_ownhost.c`): with 0x04 BTstack stores the key in its TLV store (both sides asked for general bonding, its bonding test passes), counts it as security level 2, which is what our host asks for (`gap_set_security_level(LEVEL_2)`), and the phone reconnects with it (Link Key Request answered from the store, authentication, E0, A2DP). Type 0 would make BTstack treat a Just Works key as MITM protected (level 3) and skip its bonding test: wrong, though it would also work.
* **Failures** (the link stays, Core spec 4.2.7.4.1): a wrong commitment or DHKey check value: LMP_not_accepted 0x05, Simple Pairing Complete 0x05 (and Authentication Complete 0x05 when the host asked); the peer's LMP_numeric_comparison_failed, or our host's negative confirmation (which sends it): 0x05; the host's IO Capability Negative Reply: its reason to the phone and in Simple Pairing Complete (0x06 sent as 0x18: **never key missing**, the bond safety guard; with `CTRL_KEY_MISSING` 1 the reason as given); **a peer public key off the curve**: `cr_p192_dhkey` refuses it (BBLib2 crashed on it, `m5-classic-trace.md` 25.4), there is no DHKey and the pairing fails at the DHKey check (as responder we refuse its Ea with 0x05, as initiator our Ea is random and the peer refuses it); our own public key sent back to us is treated the same way; Passkey Entry or OOB from the IO capabilities: LMP_passkey_failed or LMP_oob_failed, 0x05 (our host never asks for them); a pairing request while encrypted or during an encryption procedure: LMP_not_accepted_ext 0x24 *(our choice)*; nothing for 30 s: Simple Pairing Complete 0x22.
* **The elliptic curve work** (`m5-plan.md` 2.4) runs only in the main loop (the 10 ms pass, `sp_work`), never in the handler, at most one P-192 operation per pass; the handler keeps acknowledging and polling meanwhile. Our key pair (24 random bytes from LE Rand's source as the private key) is made at the radio start and again after a pairing used it, once LMP has been quiet for 1 s; so a pairing does one operation, the DHKey, when the peer's key is in. Each is reported with its time: `@@OWNCL p192 t=<ms> op=keypair us=<us> ok=1 tries=1 why=start|next|pairing` and `@@OWNCL p192 t=<ms> op=dhkey us=<us> ok=1`; a pairing logs `@@OWNCL ssp ... start role=... tid=... key=ready|due`, `value=NNNNNN` and `end status=..`.
* **Budget**: about 5.1 KB more code in `.ctrl` (ctrl_classic.o 12,174 to 17,119 bytes, ctrl_hci.o 8,511 to 8,655); no static RAM; the classic state block on the heap (radio on) grows from 2,328 to 2,568 bytes.
* **Tests** (`check.sh`): `test/host_clhci.c` with the classic master of `test/host_ctrl.c` pairing as a phone does (its values from `ctrl_crypto.h`'s functions, proven apart): both roles, every value checked by the other side, the link key equal on both sides and used on the next link, the failures above one by one, the key pair made ahead and one P-192 operation per pairing, never 0x06; `test/host_ownhost.c`: BTstack refusing a pairing outside pairing mode (bt_host.c ends the link at the IO Capability Request, no key), `BT PAIR`, the phone pairing Just Works, the key in BTstack's TLV store with type 0x04, the phone back with it up to A2DP. Not covered: the real cost of P-192 on the unit (the host test's times are the model's), a real phone's order of steps (Pixel 8a: whether it waits for our challenge back, `m5-classic-trace.md` 30), and Secure Connections (not offered).

### Device 1 as master (plan 20 M5.4)

The host's Create Connection now pages (`m5-plan.md` 3, M5.4): `ctrl/ctrl_classic.c` (its header, "As master", lists every step) and `ctrl/ctrl_hci.c`, written from `m5-classic-trace.md` 31 to 39 (BBLib2 paging in the emulator and on the unit) and 42 (one fact read for it, 0x4F0912, and every assumption of ours), and the Core spec (Vol 2 Part B 8.3, Part C, Vol 4 Part E 7.1.5, 7.1.7). **Run on device 1 2026-11-16:** at radio start it paged the phone, which answered within about 0.5 s; link up in 1.6 to 1.8 s, our encryption as master, A2DP opened. Music as master lost 1.9 % of the packets, which the role switch below fixed (`analysis/bt/ctrl/m5-plan.md` 13).

* **The page.** BBLib2's setup order with our data slot 3: the scans paused (no page scan or inquiry scan during the train), our own sync entry as the access code of piconet 0 (we are its master on our native clock), the paged device's sync entry at 0x4F12A8, its page scan repetition mode (0x4F0910 bits 2..3, 0x4F0912 bits 0..4: 5 for R1, 6 for R2), the clock offset estimate, clock entry 0 reset, the page response event (0x4F0122 bit 6); the ring gives the page entries `6013 0003` every count LE does not take (LE advertising and an LE link keep their timing); the page command 0x0100 once the first page entry is in the ring. The packet types of Create Connection are taken as given (we send DM1 and DH1, the phone may send up to DH5); its role switch flag lets the phone make us its slave during the setup (section "The role switch" below).
* **Its ends.** The page timeout (Write Page Timeout, a deadline in the 10 ms pass): Connection Complete 0x04 and the scans back. Create Connection Cancel: Command Complete 0, then Connection Complete 0x02 (after the answer but before Connection Complete also our LMP_detach); 0x0B once Connection Complete went up; 0x02 with none. The phone's own page made a link with us just before our Create Connection: Command Status 0 and Connection Complete 0x0B (a collision; BTstack ignores it, the phone's link goes on). A second page or a link with another device: 0x0C.
* **The master's link.** The page response (0x4F0162 bit 6) sets the link up in the handler as BBLib2 does (enables 0x00F6 without bit 0, device state 4, the no receive limit 0x3E80); the ring has `6013 0003` in 5 counts of every 6, the sixth idle (BBLib2's pattern; `CL_M_RUN` and `CL_M_PERIOD` in `ctrl_classic.c`). **Since M6.4 the 2 counts before each LE event (an advertising event's lead, the LE link's next lead) are idle too** (`ctrl_cl_guard`, `CTRL_LE_GUARD`; `CTRL_DEFS=-DCTRL_LE_GUARD=0` turns it off): an LE entry inside the slave's 5 slot reply cut it and the hardware still acknowledged it in our next packet, so the reply was lost (about 1 % of the slave's DH5 packets with advertising every 250 ms, BBLib2's master the same; `analysis/bt/ctrl/m6-plan.md` 11). **Plan 20 M8.2: as the classic slave too** (`m8-plan.md` 10.14): with the 8a streaming A2DP to us, its DH5 packets still coming in when an LE event began cost the LE event: 14 % of the app link's events missed during streams, and about 1 in 16 app connects never heard the phone's first events (0x3E; BBLib2 none in 29). With the 2 counts idle before each LE lead as slave too (the master sends again what we did not take): 40 of 40 app connects during streams good, 0.8 % of events missed, 51,791 media packets with none lost and no underrun. `test/host_ownhost.c` checks the guard counts as slave (`@@OWNCL down ... guard=`). `@@OWNCL down ... guard=<counts kept idle>`. The hardware polls the slave by itself *(inferred: BBLib2 never hands over a POLL)*. Supervision as for the slave (0x08).
* **LMP as pager.** LMP_features_req, LMP_version_req, LMP_features_req_ext page 1, LMP_host_connection_req, each after the answer to the one before, then our LMP_setup_complete; Connection Complete 0 when the phone's setup complete is in (no Connection Request: our host asked), then LMP_max_slot 5. A refused host connection: Connection Complete with the phone's reason. Every transaction we start carries TID 0 (as slave 1), every answer the TID of what it answers.
* **Security as master.** Authentication both ways as before (our challenge with TID 0). Encryption: the master always sends the key size (16) and the start, after our mode request or the phone's; the phone's smaller key size 7..16 is accepted, below 7 refused (0x20); the key goes into the context with receive on (0x0001) before LMP_start_encryption_req and transmit on (0x0003) after the phone's LMP_accepted (BBLib2's master order, `m5-classic-trace.md` 34.6); the stop receives plain but still transmits encrypted (0x0002) before LMP_stop_encryption_req and turns both off after the phone's LMP_accepted (Core spec Vol 2 Part C 4.2.5.4; until 2026-11-16 it turned transmit off first, and the phone never understood the request: `analysis/bt/ctrl/m5-plan.md` 13). Secure Simple Pairing in both pairing roles, LK = f2 with our nonce and address as the master's.
* **Refused from the phone.** Sniff, hold, park 0x1A; its clock offset, host connection, start and stop encryption requests 0x24 (only a master sends them). Its role switch request: section "The role switch" below.
* **Budget**: about 2.7 KB more code (`ctrl_classic.o` 17,119 to 20,016 bytes of text, `ctrl_hci.o` 8,655 to 8,407: its own page timeout left for the controller's); `HOST=1` `.ctrl` + `.ctrl_ro` 52,184 + 11,616, **11,992 bytes left** below 0x29B8B8; heap at link time 59,392 (floor 57,344); the classic state block on the heap about 20 bytes larger (radio on: 8,960 bytes in the host test).
* **Tests** (`check.sh`): `test/host_clhci.c` against a phone that page scans and answers our page, then runs the link as slave (`test/host_ctrl.c`'s model, `cp.slave`, written from the notes and the Core spec): the page setup in BBLib2's order from the recorded writes, the train, the answer, Connection Complete 0 with us master, LMP as pager with every TID checked, authentication and encryption as master (the context checked before the start and after), the phone's DH5 data, its refused requests, its own encryption with key sizes 5 and 7, page timeout, cancel during the train and after the answer, the phone's host refusing, both sides paging at once, the phone's page first, SSP as master in both roles, LE advertising during the train and an LE link beside the master's link, supervision as master. `test/host_ownhost.c`: BTstack's reconnect at radio start pages the phone, it answers, BTstack's stored key and encryption on our master link, A2DP from the phone up to a stream start and 140 media packets from it in DH5; the 30 s window ending when nobody answers (the app's LE advertising beside the trains). Not covered: how the real hardware polls and whether a DH5 may run over the idle sixth count (`m5-classic-trace.md` 42, model decision M2), the page train on the air (frequencies, the clock offset estimate).

### The role switch (plan 20 M5.4)

On device 1 music as master lost 1.9 % of the phone's media packets (`m5-plan.md` 13); the user decided that after our page we become the slave, as BBLib2 does: the phone asks for the switch during the connection setup when our features offer it (`m5-classic-trace.md` 43). `ctrl/ctrl_classic.c` (its header, "switch", lists every step), `ctrl_ring.c` (timer 3), `ctrl_hci.c` (Role Change, the link policy), written from `m5-classic-trace.md` 43 (BBLib2's conditions and its writes at the instant) and the Core spec (Vol 2 Part C 4.4.2, Part B 8.6.5, Vol 4 Part E 7.7.18). **Run on device 1 2026-11-16:** the phone asked for the switch 70 ms after the link came up, it completed at the first attempt 44 ms later, device 1 became the slave, and 22,000 media packets over more than 5 minutes lost 0 (`analysis/bt/ctrl/m5-plan.md` 13.1).

* **Offered.** LMP features page 0 byte 0 is now 0x3F (bit 5 role switch, and bit 3 slot offset: a switch begins with LMP_slot_offset, BBLib2 offers both, and on device 1 the phone did not ask us for a switch without bit 3, `analysis/bt/ctrl/m5-plan.md` 13), also in Read Local Supported Features.
* **When we accept.** The phone's LMP_switch_req while we are master: accepted when Create Connection allowed a role switch and the setup is not through yet (BBLib2's window; BTstack sends 1), after the setup only when Write Default Link Policy Settings has bit 0 (our BTstack writes 0: 0x21). Refused with 0x21 as slave and during a switch, 0x24 while E0 is on or an encryption or pairing procedure runs (our choice of code: we offer no encryption pause), 0x28 for an instant less than 6 counts ahead. The host's ACL data waits from our LMP_accepted to the end, LMP from about 13 counts before the instant.
* **At the instant.** Timer 3 (0x4F0120 bit 3, 0x4F1302 in half counts) runs out 2 counts before the instant; the handler takes back what was handed over, blocks reception, writes clock entries 1 and 0 as BBLib2 does, enables 0x4F0122 bits 2, 8, 9 and writes the switch command 0xC14B straight to 0x4F08A0 (the handler cannot wait for the command writer's two count spacing). From 5 counts before the instant the link has every count of the ring. Bit 8 (done): we are the slave of piconet 1, set up as after a page scan hit (enables 0x00F7, `6013 4003` in every count, the LT_ADDR from clock entry 1 + 0x1C), then from the main loop 0x6080, Role Change 0 role slave, ACL again, LMP_max_slot 5. Bit 9 (failed), or our own deadline about 32 counts after the instant (BBLib2 waits for ever): the master's link again, no Role Change.
* **After it.** The link manager runs as slave (our transactions TID 1, the phone's procedures answered), the pager's setup finishes as slave. Role Change comes before Connection Complete when the switch is inside the setup; BTstack takes that order (its connection exists from Create Connection on). `bt/bt_port.c`'s own log line still says "we are central" then (it takes a Role Change only for a link it knows); `BT STATUS` shows BTstack's role, peripheral.
* **Every hardware value is BBLib2's** (FACT from the emulator); what each means is *(inferred)* and each is one constant (`CL_SW_*`) or `sw_cmd` in `ctrl_classic.c`. Open until device 1 runs it: whether bits 2, 8 and 9 come as the model says (L47, L48, L50), whether the hardware writes the new LT_ADDR into clock entry 1 + 0x1C, what 0x09C4 and +4 0x0214 mean, whether 0x6080 resets entry 0 +4, and the command written without the two count spacing.
* **Budget**: about 2.1 KB more (`ctrl_classic.o` text 20,016 to 21,907 bytes, `ctrl_hci.o` 8,407 to 8,483); `HOST=1` `.ctrl` + `.ctrl_ro` 54,120 + 11,768, **9,904 bytes left** below 0x29B8B8; heap at link time 59,392 (floor 57,344), unchanged; the classic state block 20 bytes larger (radio on: 8,984 bytes in the host test).
* **Tests** (`check.sh`): `test/host_clhci.c` against the phone of `test/host_ctrl.c` that asks for the switch at our host connection request and plays the hardware's part at the instant as the notes' model decisions L44 to L51 say (its FHS, bit 2, its first POLL, bit 8; bit 9 without the FHS or without the POLL; nothing at all), then runs the link as master: timer 3 and the command 2 counts before the instant, the arming in BBLib2's order, the link in every count around the instant, Role Change before Connection Complete, the slave's setup and ring, the TIDs after the switch, BTstack's authentication and encryption as slave, the phone's challenge (TID 0), DH5 from the phone, its request to switch back (0x21); the failures with the master's link back and data both ways; with link policy 0 a late request (0x21); with policy 1 a request with E0 on (0x24), one too close (0x28), one accepted after the setup with host data held through it, a PDU taken back at the arming sent after the switch with TID 1, the phone's LT_ADDR 2, encryption after the switch. `test/host_ownhost.c`: BTstack's reconnect pages, the phone switches in the setup, Role Change, BTstack's role slave, the stored key, encryption, A2DP up to a stream start and 140 media packets from the phone (now master) in DH5. Not covered: our own request to become slave (BBLib2 asks after 500 ms when the link policy allows it; ours never asks: our host's policy is 0), a switch to master, the switch on the air.

## Classic BTstack on our controller (plan 20 M5.2)

Plan: `../analysis/bt/ctrl/m5-plan.md` section 3 (M5.2, step S7), the BTstack half: the `CTRL=own HOST=1` build runs the same host as the normal build, classic included: the A2DP sink with SBC, AVRCP, SDP, RFCOMM for the update link over Bluetooth (`update.py --bt`), the D7 reconnect, `BT CONNECT`, and the app's LE link, on our controller (section "Classic on our controller (plan 20 M5.2)" above). **Run on device 1 2026-11-16:** the update link over RFCOMM answered READY, the phone reconnected, and music played on our controller beside the app's LE link, 14,628 packets, 0 lost (`analysis/bt/ctrl/m5-plan.md` 11).

### What changed

* `bt/btstack_config.h`: `ENABLE_CLASSIC` in every build; `build.sh` builds the whole BTstack list for `HOST=1` (`src/classic/` was left out).
* `bt/bt_host.c`: the IRQ 9 mask test stays out on our controller (`BT_CLASSIC && !CTRL_HCI`: it is a BBLib2 probe; `BT IRQMASK` answers `@@ERR args BT`); everything else as in the normal build. `bt/bt_port.c` needs nothing new: its shim (0x1002, 0x1003, 0x041B) was already off for `CTRL_HCI`, our HCI layer answers Read Remote Supported Features itself, and the held command bookkeeping never steps in (our HCI layer always reports one free command slot).
* **The reconnect at radio start** (stage 5 D7) pages the last phone; until M5.4 our controller did not page, so each Create Connection ended with Connection Complete 0x04 after the page timeout (5.12 s). Since M5.4 it pages for real and is the master of the link the phone's answer makes (section "Device 1 as master (plan 20 M5.4)" below); with nobody answering the window still ends after 30 s (`bt: reconnect: no answer in 30 s`). Page scan now pauses during each page train (as BBLib2), so the phone's own page gets through between two of ours (`bt: reconnect: the phone connected first, paging stopped`).

### Layout and heap floor (the user's decisions, 2026-11-16)

Classic BTstack filled `.bt_host` up to BBLib2's data window at 0x2C4A00, so our controller (`build/own/ctrl_*.o`, code and constants) moved into its own sections **`.ctrl` and `.ctrl_ro` in the gap 0x2890A8..0x29B8B8**, between the last BBLib2 code span and `.fixed_0029b8b8`, outside every range of `bt/bb-spans.txt`, in both builds with our controller (`CTRL=own` and `CTRL=own HOST=1`); the linker asserts that it starts at or after 0x2890A8 and ends at or below 0x29B8B8; in every other build both sections are empty. Builds with our controller also get their own **heap floor of 56 KiB** (57,344 bytes; `timebox.ld` asserts 56 KiB when `.ctrl` is not empty, 60 KiB otherwise; `build.sh` prints the floor of the build): with the radio on, our build leaves about 40.6 KB of the heap free against about 27.9 KB for the BBLib2 build, because BBLib2's run time heap of about 22,000 bytes (and its 4 KiB ring) is absent; with the radio off it has about 4.6 KB less (its static RAM: the controller's `.bss`). Once our controller is finished and tested and BBLib2 is left behind (M8), this layout and the two floors are tidied up into one (`../analysis/bt/20-own-controller-plan.md`, "Layout tidy up at M8").

| | before (M5.2 controller half) | now |
|---|---|---|
| `HOST=1` heap at link time (`build.sh`'s `heap:` line) | 61,648 (floor 61,440) | **58,872**, floor 57,344 (1,528 above); `.bss` 34,800 (+2,736: classic BTstack's statics such as AVDTP's discovery list 920 and the SDP response buffer 672, the four SDP records of 128, the host's classic state) |
| `CTRL=own` heap | 65,352 (floor 61,440) | 65,352 (floor 57,344) |
| `HOST=1` `.ctrl` + `.ctrl_ro` | (in `.bt_host`) | 37,884 + 10,152 at 0x2890A8..0x294C4C: **27,756 of 75,792 bytes left** below 0x29B8B8 |
| `CTRL=own` `.ctrl` + `.ctrl_ro` | (in `.bt_host`) | 26,688 + 9,581: 39,523 left |
| `HOST=1` `.bt_host` + `.bt_host_ro` | 95,648 + 23,464 (with the controller) | 128,488 + 21,784, `.bt_host_data` 48: **11,984 bytes left** below 0x2C4A00 |
| `HOST=1` image | 762,180 bytes | 792,908 bytes (slot 913,408) |

**Heap at run time** (`test/host_ownhost.c`, the same structures as on the unit): `BT ON` takes 18,248 bytes of the global heap (the controller's 8,704: HCI ring 4,096, LE host packets, radio block, classic state; BTstack's private heap of 9,500); streaming with AVRCP up and the LE app link connected: 39,232 in use (with the sink and the player's 8 KiB ring), so **19,640 stay free** of 58,872. BTstack's private heap peaks at **8,376 of 9,500** there (8,200 in `test/host_bt.c` on the BBLib2 model): 1,124 bytes left.

### Tests without hardware

`test/host_ownhost.c` (`check.sh`), now with classic BTstack (the objects `check.sh` builds for `test/host_bt.c`), `bt_upd.c`, the A2DP sink pipeline (`drivers/a2dp.c`, `sbcdec.c`, the SBC decoder) and a small player model that pulls the samples; the phone is `test/host_ctrl.c`'s classic master with an L2CAP, SDP, AVDTP (SBC source) and AVRCP peer written in the test from the Core spec and the profiles: the init with BTstack's classic commands (all answered with status 0); a stored link key; the phone pages us, BTstack accepts (we stay slave), the phone authenticates with the stored key (Link Key Request, BTstack's reply, our SRES right) and starts E0 (the context key right, Encryption Change, LMP_max_slot 5); SDP finds our A2DP sink record; AVDTP Discover, Get Capabilities (bitpool up to 53), Set Configuration (44.1 kHz joint stereo, bitpool 2..53), Open, the media channel, Start; **140 media packets of 608 bytes, each in two DH5 pieces, all at the sink whole (lost 0, bad 0) and 700 SBC frames decoded** into the player; AVRCP from the phone, SetAbsoluteVolume answered with ours at connect (stage 5 D9) and applied later; an LE central with the app's GATT steps while the stream runs, 140 more packets with both links up; the LE link ends, the phone detaches, the stream and AVRCP close. The reconnect (since M5.4, section "Device 1 as master" below): pages ending with 0x04 and the 30 s window ending; the phone answering our first page (we are master, BTstack's stored key and encryption, A2DP and its media in DH5); the phone's own page getting through between two of ours (paging stopped, the link kept); a phone that opens AVDTP before encrypting is disconnected by BTstack with 0x05 after it read the remote features (pages 0 and 1; Core spec Vol 3 Part C 5.2.2.2), never with key missing; the phone again with its own authentication and encryption, A2DP and 70 packets. Since M5.3 also a new phone's pairing (section "Secure Simple Pairing in the link manager" above). Not covered here: the update link over RFCOMM (its slot side is a stub; `test/host_bt.c` runs it on the BBLib2 model); the same file built with `-DMAINT=1` opens it by hand and gets READY v2 and a PING answered (section "Maintenance helper (plan 14)").

### Open points

* **`check.py timebox-ownhost` and "no BBLib2 byte anywhere"** (section 15; settled, kept for the record): two constant tables of classic BTstack (unmodified, third party) hold the numbers of public standards that BBLib2's data window 0x2C4A00.. holds too: `rfcomm.c`'s `crc8table` (the FCS table of 3GPP TS 27.010, 256 bytes) and `avdtp_util.c`'s `aac_sampling_frequency_table` (the MPEG-2,4 AAC sampling frequencies, 48 bytes), 260 windows of 24 bytes in all. The normal build has the same tables. Since the user's decision of 2026-11-16 `check.py` lets these two tables pass after checking them against their definitions (see "Layout and heap floor" above and `m5-plan.md` 11 and 12), so this check no longer fails on them.
* As in "Classic on our controller": data slot 3, DH5 reception and the order in which the hardware reads the context key are *(inferred)* until the PC and then the phone run on it. In the host test a DH5 whose slots meet an LE advertising entry is not heard and is sent again (counted, as on air).
