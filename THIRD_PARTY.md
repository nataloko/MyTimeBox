# Third party code

The project's own code is under the MIT licence (`LICENSE`). These parts are not ours and keep their own licences.

## Included in this repository

| Folder | What | Upstream | Licence | Local changes |
|---|---|---|---|---|
| `firmware/third_party/btstack/` | Bluetooth host stack (L2CAP, SDP, RFCOMM, AVDTP, AVRCP, ATT/GATT, Security Manager) | [bluekitchen/btstack](https://github.com/bluekitchen/btstack) tag `v1.8.3` (vendored subset) | BlueKitchen licence (`LICENSE` there): BSD style, **plus clause 4: any redistribution, use or modification must be solely for personal benefit and not for any commercial purpose or monetary gain**. Commercial licences: BlueKitchen | one: `src/l2cap.c`, the CIDs of a refused connection response: `tools/patches/btstack-l2cap-refusal-cids.patch` |
| `firmware/third_party/helix-mp3/` | MP3 decoder (alarm sounds and voice prompts) | [ultraembedded/libhelix-mp3](https://github.com/ultraembedded/libhelix-mp3) `0a0e067`, the RealNetworks Helix DNA decoder | RealNetworks Public Source License (RPSL) or the RealNetworks Community Source License (`LICENSE.txt`, `RPSL.txt`, `RCSL.txt` there). Modified source must stay available when the firmware is shared: it is, here | `tools/patches/helix-mp3-local.patch` (a GCC ARM branch in `real/assembly.h`, mono only; explained in its `UPSTREAM.md`) |
| `firmware/third_party/sbc-bluedroid/` | SBC decoder (music over A2DP) | BTstack `v1.8.3`, `3rd-party/bluedroid/decoder/` (from Android) | Apache License 2.0 (`LICENSE` there; every source header) | `tools/patches/sbc-bluedroid-local.patch` (explained in its `UPSTREAM.md`) |
| `firmware/third_party/micro-ecc/` | P-192 elliptic curve arithmetic (Secure Simple Pairing) | [kmackay/micro-ecc](https://github.com/kmackay/micro-ecc) tag `v1.2` | BSD 2-clause (`LICENSE.txt` there) | none (our configuration is `uecc_p192.c` beside it) |

**Exactly what we changed:** each folder is the pinned upstream commit plus the patches in `tools/patches/`, nothing else. `tools/vendored.py check` (part of `firmware/check.sh`) proves it offline against the upstream files' SHA-256 in `tools/patches/vendored-upstream.sha256`, and `tools/vendored.py upstream` checks that list against the real upstream on GitHub.

**What this means for the firmware.** Every firmware image built from this repository links BTstack, so an image (and the Android app, which carries one to install) may be used and shared only for personal, non commercial purposes. Our own code is MIT and can be reused elsewhere under that licence.

## Fetched by the tools, not included

These are downloaded by the build scripts or by hand (exact commits in `tools/UPSTREAM.md`); see their own licences.

| Folder (after fetching) | Upstream | Used for |
|---|---|---|
| `tools/pico-serprog-kukrimate/` | [kukrimate/pico-serprog](https://github.com/kukrimate/pico-serprog) `5e8af1b`, with `tools/patches/pico-serprog-kukrimate-wp-hold.patch` | the RP2040-Zero flash programmer and UART bridge |
| `tools/pico-sdk/` | [raspberrypi/pico-sdk](https://github.com/raspberrypi/pico-sdk) tag `2.3.1` | building that programmer |
| `tools/debugprobe/` | [raspberrypi/debugprobe](https://github.com/raspberrypi/debugprobe) | the RP2040-Zero as an SWD probe for the display board's GD32 (read only backup) |
| `tools/dongle/deps/` | [hathach/tinyusb](https://github.com/hathach/tinyusb), [NordicSemiconductor/nrfx](https://github.com/NordicSemiconductor/nrfx), [ARM-software/CMSIS_5](https://github.com/ARM-software/CMSIS_5) (`tools/dongle/get-deps.sh`) | the optional nRF52840 band monitor |
| Android libraries | AndroidX, Jetpack Compose, Material 3, Kotlin, Gradle (fetched by Gradle) | the Android app |

## Not included, and never to be shared

The clock's own firmware (the stock program, its boot code "stage 1", the Bluetooth library, sounds, fonts and animations) belongs to its makers. Nothing of it is in this repository. Our firmware runs on top of the stage 1 boot code already in your clock's flash and reads the fonts, sounds and animations from there; the build and some checks need a dump of **your own** clock's flash (see the README).
