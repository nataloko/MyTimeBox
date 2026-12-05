#!/usr/bin/env bash
# Build the app's APK: app/android/build.sh (debug) or app/android/build.sh release.
# Plan 25: the app carries the firmware it installs (no manual upload), so the firmware is built first from the
# same source tree and bundled by the Gradle task copyFirmware<Variant>.
# Plan 20 M8.3: that is our own controller's build (build/timebox-ownhost.bin). Until plan 20 M8.4, BT=1
# app/android/build.sh built an app that carried the stock controller's build (BBLib2), which left the tree then.
#
# Where the tools come from: with Distrobox and the containers divoom-fw (the ARM toolchain) and divoom-app
# (JDK 25 and the Android SDK) the steps run in them, as on the development PC; without Distrobox (or with
# NO_DISTROBOX=1) they run directly, so arm-none-eabi-gcc must be on the PATH, JAVA_HOME must point to a JDK 25
# and app/android/local.properties must name the Android SDK (sdk.dir=...).
#
# A release build is signed when the environment names the key (app/build.gradle.kts):
# MYTIMEBOX_KEYSTORE, MYTIMEBOX_KEYSTORE_PASSWORD, MYTIMEBOX_KEY_ALIAS, MYTIMEBOX_KEY_PASSWORD; without them
# Gradle leaves it unsigned (app-release-unsigned.apk).
set -euo pipefail
here="$(cd "$(dirname "$0")" && pwd)"
fw="$(cd "$here/../../firmware" && pwd)"
if [ -n "${BT:-}" ]; then
	echo "build.sh: BT=${BT}: the app carries our own controller's build only (BBLib2 left the tree at plan 20 M8.4)" >&2
	exit 1
fi
variant=debug
case "${1:-}" in
"" | debug) ;;
release) variant=release ;;
*) echo "usage: app/android/build.sh [debug|release]" >&2; exit 2 ;;
esac

# in_box CONTAINER COMMAND...: in that Distrobox container if there is one, else here
in_box() {
	local box=$1 boxes=""
	shift
	# the listing read whole first: with pipefail, grep -q stopping early would fail the pipe
	if [ "${NO_DISTROBOX:-0}" != 1 ] && command -v distrobox >/dev/null 2>&1; then
		boxes=$(distrobox list 2>/dev/null || true)
	fi
	if grep -q "| $box " <<<"$boxes"; then
		distrobox enter "$box" -- "$@"
	else
		"$@"
	fi
}

image=timebox-ownhost.bin
mkdir -p "$fw/build"
in_box divoom-fw "$fw/build.sh" > "$fw/build/app-firmware-build.log" 2>&1 || {
	echo "build.sh: the firmware build failed ($fw/build/app-firmware-build.log)" >&2
	exit 1
}
grep -m1 "^build id:" "$fw/build/app-firmware-build.log" || true
[ -f "$fw/build/$image" ] || { echo "build.sh: no $fw/build/$image after the firmware build" >&2; exit 1; }
echo "bundles: $image"
task=assembleDebug
[ "$variant" = release ] && task=assembleRelease
# the signing variables pass through env (distrobox does not pass the host environment in)
sign=()
for v in MYTIMEBOX_KEYSTORE MYTIMEBOX_KEYSTORE_PASSWORD MYTIMEBOX_KEY_ALIAS MYTIMEBOX_KEY_PASSWORD; do
	[ -n "${!v:-}" ] && sign+=("$v=${!v}")
done
java_home=${JAVA_HOME:-/usr/lib/jvm/java-25-openjdk}
in_box divoom-app env JAVA_HOME="$java_home" "${sign[@]}" \
	bash -c "cd '$here' && ./gradlew --console=plain -PfwImage=$image $task"
if [ "$variant" = release ]; then
	ls -l "$here"/app/build/outputs/apk/release/*.apk
else
	ls -l "$here/app/build/outputs/apk/debug/app-debug.apk"
fi
