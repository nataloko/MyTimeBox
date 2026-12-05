# MyTimeBox app (Android)

The Android app for the MyTimeBox firmware (see the top level README): native Kotlin with Jetpack Compose and Material 3, minSdk 31 (Android 12), target and compile SDK 37.

Build (needs JDK 25 and the Android SDK with `platforms;android-37.0` and `build-tools;36.0.0`; `local.properties` names the SDK as `sdk.dir=...`; on the development PC all of it lives in the Distrobox container `divoom-app`, which `build.sh` uses when it exists):

    ./build.sh            # debug APK: app/build/outputs/apk/debug/app-debug.apk
    ./build.sh release    # release APK: app/build/outputs/apk/release/, signed when MYTIMEBOX_KEYSTORE,
                          # MYTIMEBOX_KEYSTORE_PASSWORD, MYTIMEBOX_KEY_ALIAS and MYTIMEBOX_KEY_PASSWORD are set

`build.sh` builds the firmware first (`firmware/build.sh`) and the app carries that image for its firmware update.

Install with the phone connected: `adb install -r app/build/outputs/apk/debug/app-debug.apk` (a release build and a debug build are signed with different keys: uninstall one before installing the other).

Permissions: `BLUETOOTH_SCAN` (flag `neverForLocation`, so no location permission) and `BLUETOOTH_CONNECT`, requested at runtime on the first connect or scan. Legacy `BLUETOOTH` and `BLUETOOTH_ADMIN` apply to Android 11 and older only.

The scan filters on the speaker service UUID (`BleLink.kt`). Test with `./test.sh` (JUnit: `ProtocolTest` for `Protocol.kt`, `UnitStoreTest` for the reply handling and the screen texts).

## Code

| File | What it holds |
|---|---|
| `Protocol.kt` | The unit's text protocol: reply parsers, command builders, known units and backups (pure Kotlin) |
| `BleLink.kt` | The BLE link: bonding, MTU, the command queue, disconnect |
| `FwImage.kt`, `FwUpdater.kt`, `FwUi.kt` | Firmware update from the phone (plan 25), pure Kotlin: image checks and CRC, the install of `tools/update.py --bt` over streams, the screen state and texts |
| `ClassicLink.kt` | The classic Bluetooth RFCOMM socket (service UUID `b3e56df9-...`) to the bonded device, found by `INFO bd=` or by name |
| `UnitStore.kt` | `UnitState` (what the screens show, filled only from replies), `UnitStore` (feeds replies into it; feature queries an older unit does not answer stay quiet; confirmations for the user's commands) and `Texts` (screen texts); pure Kotlin |
| `TimeboxViewModel.kt` | Holds the link, the store, known units, backups and the scan; exposes `StateFlow`s and one method per command; lets go of the link in `onStop` and reconnects in `onStart` (not during pairing); polls `ALARM` every 5 s while in view |
| `MainActivity.kt` | Hosts the UI, asks for the Bluetooth permissions, passes start and stop to the view model |
| `ui/TimeboxApp.kt` | Top bar (unit menu, connection light, battery), the not connected banner, the ringing card, bottom navigation, snackbars, pull to refresh |
| `ui/HomeScreen.kt`, `AlarmsScreen.kt`, `DisplayScreen.kt`, `UnitsScreen.kt` | The four tabs (the alarm editor and the holiday card are in `AlarmsScreen.kt`) |
| `ui/Components.kt`, `Icons.kt`, `Theme.kt` | Shared pieces (sliders that wait for the unit's reply, colour swatches and the custom colour dialog, clock face previews, battery glyph), hand drawn icons, the dark theme (wallpaper colours, else deep blue) |

## Dependencies

Pinned in `build.gradle.kts` and `app/build.gradle.kts` (Google Maven and Maven Central only):

| Artifact | Version |
|---|---|
| Kotlin (AGP's built in Kotlin, pinned by `org.jetbrains.kotlin.android`) and the Compose compiler plugin `org.jetbrains.kotlin.plugin.compose` | 2.3.21 |
| `androidx.compose:compose-bom` | 2026.09.00 (material3 1.4.0, ui 1.12.1, material-icons-core 1.7.8) |
| `androidx.activity:activity-compose` | 1.13.0 |
| `androidx.lifecycle:lifecycle-viewmodel-compose`, `lifecycle-runtime-compose` | 2.11.0 |

Firmware update (Devices tab): the app installs only the firmware built into it (no file picking, the user's choice 2026-11-17). `build.sh` builds the firmware from the same tree first, and `app/build.gradle.kts` copies `../../firmware/build/timebox-ownhost.bin` (our own controller, the default build since plan 20 M8.3; until plan 20 M8.4 `BT=1 ./build.sh` copied the stock controller's `timebox.bin` instead, through the Gradle property `fwImage`) into the APK assets as `firmware/timebox.bin` (no file, no bundled image; the Gradle build alone still works). The end to end tests (`FwSimTest`) run the install against `firmware/build/host_updbt` and are skipped when it is not built.

The debug APK is about 30 MB (Compose, not shrunk).

Icon: an adaptive icon (a pixel alarm clock of lit LEDs on navy, with a monochrome layer for themed icons) in `app/src/main/res/drawable/ic_launcher_*.xml` and `mipmap-anydpi-v26/ic_launcher.xml`, written by `python3 -I make-icon.py app/src/main/res PREVIEW.png` (stdlib only; the preview shows the visible circle). Edit the script, not the XML.
