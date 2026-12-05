#!/bin/sh
# Build the timebox firmware (custom PROG for the AK1052) into firmware/build/.
# Runs the cross compiler in the divoom-fw container; when started on the
# host it re-runs itself there.
#   firmware/build.sh               -> build/timebox-ownhost.* (the default
#                                      since plan 20 M8.3: the same as CTRL=own
#                                      HOST=1 below, our own controller with
#                                      BTstack; neither CTRL nor BT is set)
#   WDT_TEST=1 firmware/build.sh    -> build/timebox-ownhost-wdttest.*
#                                      (watchdog feeding stops at 20 s of
#                                      uptime)
#   TRIAL_FAIL=1 firmware/build.sh  -> build/timebox-ownhost-trialfail.* (soft
#                                      reset at 20 s of uptime: a trial
#                                      that is never confirmed, plan 11 5.4)
#   MAINT=1 firmware/build.sh       -> build/timebox-ownhost-maint.* (the
#                                      maintenance helper of plan 14, README
#                                      "Maintenance helper": app/maint.c in
#                                      place of the clock app; no module that
#                                      reads the asset regions; plan 20 M8.1,
#                                      on our controller; build id suffix
#                                      -ownhost-maint; its objects in
#                                      build/own/ as the default build has them,
#                                      the controller's still with -DMAINT=0)
#   BT=0 firmware/build.sh          -> build/timebox-nobt.* (audio-only
#                                      firmware without Bluetooth)
#   CTRL=own firmware/build.sh      -> build/timebox-own.* (plan 20 M2, README
#                                      "Own controller (plan 20 M2)"): a BT=0
#                                      build plus our own controller,
#                                      ctrl/*.c with -DCTRL_OWN=1, without a
#                                      host; refused with MAINT=1 unless HOST=1
#   CTRL=own HOST=1 firmware/build.sh -> build/timebox-ownhost.* (plan 20
#                                      M4.2, M5.2, README "BTstack on our
#                                      controller"): BTstack (classic and LE
#                                      since M5.2) on our
#                                      controller (ctrl/ctrl_hci.c), the app
#                                      link, key store and settings;
#                                      every compile unit with -DBT=1
#                                      -DCTRL_OWN=1 -DCTRL_HCI=1, its
#                                      Bluetooth and controller objects in
#                                      build/own/; CTRL_DEFS (for example
#                                      "-DCL_M_RUN=6U") adds -D options to
#                                      the controller sources only, for
#                                      device experiments (give them their
#                                      own BUILD_ID); this is what the plain
#                                      command above builds
#   BT=1 (with or without MAINT=1) asked for the vendor controller BBLib2
#   until plan 20 M8.4, when it left the tree: refused, with a pointer to
#   its last images in ~/divoom/steps/bblib2-final/ (build
#   platform-v1-532-g90a55dc, timebox.bin and the helper timebox-maint.bin)
# Outputs: <name>.elf, <name>.bin (CPU 0x200000 onwards, gaps 0xFF),
# <name>.map, <name>.lst (disassembly), <name>.sym (symbols),
# <name>.bin.sha256
set -eu

if ! command -v arm-none-eabi-gcc >/dev/null 2>&1; then
	exec distrobox enter divoom-fw -- env WDT_TEST="${WDT_TEST:-0}" ${BT:+BT="$BT"} \
		TRIAL_FAIL="${TRIAL_FAIL:-0}" MAINT="${MAINT:-0}" ${CTRL:+CTRL="$CTRL"} ${HOST:+HOST="$HOST"} \
		${CTRL_DEFS:+CTRL_DEFS="$CTRL_DEFS"} \
		${BUILD_ID:+BUILD_ID="$BUILD_ID"} "$(readlink -f "$0")" "$@"
fi

HERE=$(cd "$(dirname "$0")" && pwd)
OUT=$HERE/build
mkdir -p "$OUT"

# Build id: git commit plus "-dirty" for uncommitted changes, or BUILD_ID
# from the environment. The SHA-256 of the .bin identifies the content.
if [ -z "${BUILD_ID:-}" ]; then
	BUILD_ID=$(git -C "$HERE" describe --always --dirty 2>/dev/null || echo nogit)
	# A public snapshot (tools/public/export.py in the private repo) has no tags and
	# only its own commits: its VERSION file at the top names the build it was made
	# from (platform-v1-<n>-g<commit>); "-dirty" still marks local changes
	case "$BUILD_ID" in
	platform-v*) ;;
	*)	if [ -f "$HERE/../VERSION" ]; then
			v=$(head -n 1 "$HERE/../VERSION")
			case "$BUILD_ID" in *-dirty) v="$v-dirty" ;; esac
			BUILD_ID=$v
		fi ;;
	esac
fi
# Build number: the commits since the tag platform-v1 (platform-v1-273-g37815cc
# gives 273, the tag itself 0), shown on the boot page (app/display.c); -1
# for an id without it
BUILD_NUM=$(printf '%s\n' "$BUILD_ID" | sed -n \
	-e 's/^platform-v[0-9]*-\([0-9][0-9]*\)-g[0-9a-f]*.*$/\1/p' \
	-e 's/^platform-v[0-9]*\(-dirty\)\{0,1\}$/0/p')
BUILD_NUM=${BUILD_NUM:--1}

NAME=timebox
# plan 20 M8.4: the vendor controller BBLib2 (BT=1, the build until M8.3)
# left the tree
if [ "${BT:-}" = 1 ]; then
	echo "build.sh: BT=1 asked for the vendor controller BBLib2, which left the tree at plan 20 M8.4;" >&2
	echo "build.sh: its last images (platform-v1-532-g90a55dc, timebox.bin and timebox-maint.bin) are in" >&2
	echo "build.sh: ~/divoom/steps/bblib2-final/. The plain build.sh builds our own controller with BTstack" >&2
	echo "build.sh: (MAINT=1 build.sh: the helper on it)" >&2
	exit 2
fi
# plan 20 M8.3: with neither CTRL nor BT in the environment the build is
# CTRL=own HOST=1 (our controller)
if [ -z "${CTRL:-}" ] && [ -z "${BT:-}" ]; then
	CTRL=own
	HOST=1
fi
WDT_TEST=${WDT_TEST:-0}
TRIAL_FAIL=${TRIAL_FAIL:-0}
MAINT=${MAINT:-0}
CTRL=${CTRL:-}
CTRL_OWN=0
CTRL_HCI=0
if [ -n "$CTRL" ] && [ "$CTRL" != own ]; then
	echo "build.sh: CTRL=$CTRL unknown (CTRL=own is the only value)" >&2
	exit 2
fi
if [ -n "${HOST:-}" ] && { [ "$HOST" != 1 ] || [ "$CTRL" != own ]; }; then
	echo "build.sh: HOST=$HOST: only HOST=1, and only with CTRL=own" >&2
	exit 2
fi
if [ "$CTRL" = own ]; then
	if [ "$MAINT" = 1 ] && [ "${HOST:-}" != 1 ]; then
		echo "build.sh: the helper needs HOST=1 (MAINT=1 only with CTRL=own HOST=1)" >&2
		exit 2
	fi
	BT=0
	CTRL_OWN=1
	if [ "${HOST:-}" = 1 ]; then
		CTRL_HCI=1
	fi
fi
BT=${BT:-0}
if [ "$MAINT" = 1 ] && [ "$CTRL_HCI" != 1 ]; then
	echo "build.sh: MAINT=1 needs CTRL=own HOST=1, the default (the helper's update link is Bluetooth)" >&2
	exit 2
fi
if [ "$MAINT" != 1 ]; then
	MAINT=0
fi
if [ "$CTRL_HCI" = 1 ]; then
	# plan 20 M4.2: the BT=1 sources (BTstack, bt_host.c, the app link;
	# classic since M5.2) on our own controller
	BT=1
	NAME=$NAME-ownhost
	BUILD_ID="$BUILD_ID-ownhost"
else
	BT=0
	if [ "$CTRL_OWN" = 1 ]; then
		NAME=$NAME-own
		BUILD_ID="$BUILD_ID-own"
	else
		NAME=$NAME-nobt
		BUILD_ID="$BUILD_ID-nobt"
	fi
fi
if [ "$WDT_TEST" = 1 ]; then
	NAME=$NAME-wdttest
	BUILD_ID="$BUILD_ID-wdttest"
fi
if [ "$TRIAL_FAIL" = 1 ]; then
	NAME=$NAME-trialfail
	BUILD_ID="$BUILD_ID-trialfail"
fi
if [ "$MAINT" = 1 ]; then
	NAME=$NAME-maint
	BUILD_ID="$BUILD_ID-maint"
fi
# the updater's READY line (72 characters and the id) fits its 128 byte buffer
if [ "${#BUILD_ID}" -gt 48 ]; then
	echo "build.sh: build id '$BUILD_ID' is ${#BUILD_ID} characters, at most 48" >&2
	exit 2
fi

CFLAGS="-mcpu=arm926ej-s -mthumb -mthumb-interwork -mlittle-endian
	-ffreestanding -nostdlib -Os -g
	-Wall -Wextra -Werror
	-ffunction-sections -fdata-sections -fno-common
	-fno-exceptions -fno-unwind-tables -fno-asynchronous-unwind-tables
	-I$HERE/platform -I$HERE/drivers -I$HERE/app -I$HERE/bt -I$HERE/ctrl -I$HERE/third_party/helix-mp3/pub
	-I$HERE/third_party/sbc-bluedroid/include"

# Helix MP3 decoder (third_party/helix-mp3, block 7), its own compile unit
# group: ARM state (-marm; Thumb-1 has no SMULL / SMLAL, which its
# MULSHIFT32 and MADD64 need), its GCC ARM path in real/assembly.h (-DARM),
# the C polyphase filter (real/arm/asmpoly_gcc.S puts its code in .data),
# -O2 for speed. Its malloc and free are drivers/mp3src.c's mp3_malloc and
# mp3_free (our heap). Warnings stay errors except two it has by design:
#   -Wno-unused-parameter         stproc.c (mixFlag), scalfact.c (gr):
#                                 parameters of a common signature
#   -Wno-unused-but-set-variable  subband.c (hi), scalfact.c (iipTest),
#                                 huffman.c (sfi), dqchan.c (cbStartL):
#                                 values kept for symmetry with sibling code
HELIX=$HERE/third_party/helix-mp3
HELIX_CFLAGS="-mcpu=arm926ej-s -marm -mthumb-interwork -mlittle-endian
	-ffreestanding -O2 -g
	-Wall -Wextra -Werror -Wno-unused-parameter -Wno-unused-but-set-variable
	-ffunction-sections -fdata-sections -fno-common
	-fno-exceptions -fno-unwind-tables -fno-asynchronous-unwind-tables
	-DARM -Dmalloc=mp3_malloc -Dfree=mp3_free -I$HELIX/pub -I$HELIX/real"
HELIX_SRCS="$HELIX/mp3dec.c $HELIX/mp3tabs.c $HELIX/real/bitstream.c
	$HELIX/real/buffers.c $HELIX/real/dct32.c $HELIX/real/dequant.c
	$HELIX/real/dqchan.c $HELIX/real/huffman.c $HELIX/real/hufftabs.c
	$HELIX/real/imdct.c $HELIX/real/polyphase.c $HELIX/real/scalfact.c
	$HELIX/real/stproc.c $HELIX/real/subband.c $HELIX/real/trigtabs.c"

# Bluedroid SBC decoder (third_party/sbc-bluedroid, Bluetooth stage 3), its
# own compile unit group like Helix: ARM state (its 16 x 32 bit multiplies
# and the many loads per sample are shorter in ARM code), -O2 for speed,
# warnings stay errors with no exception (it builds clean). drivers/sbcdec.c
# is the only file of ours that includes its header. oi_codec_version.c is
# not built (a version string, unused).
SBC=$HERE/third_party/sbc-bluedroid
SBC_CFLAGS="-mcpu=arm926ej-s -marm -mthumb-interwork -mlittle-endian
	-ffreestanding -O2 -g
	-Wall -Wextra -Werror
	-ffunction-sections -fdata-sections -fno-common
	-fno-exceptions -fno-unwind-tables -fno-asynchronous-unwind-tables
	-I$SBC/include"
SBC_SRCS="$SBC/srce/alloc.c $SBC/srce/bitalloc.c $SBC/srce/bitalloc-sbc.c
	$SBC/srce/bitstream-decode.c $SBC/srce/decoder-oina.c $SBC/srce/decoder-private.c
	$SBC/srce/decoder-sbc.c $SBC/srce/dequant.c $SBC/srce/framing.c
	$SBC/srce/framing-sbc.c $SBC/srce/synthesis-sbc.c $SBC/srce/synthesis-dct8.c
	$SBC/srce/synthesis-8-generated.c"

SRCS="$HERE/platform/fixed.c $HERE/platform/cpu.S $HERE/platform/platform.c
	$HERE/platform/irq.c $HERE/platform/time.c $HERE/platform/wdt.c
	$HERE/platform/log.c $HERE/platform/fmt.c $HERE/platform/uptime.c
	$HERE/platform/swtimer.c $HERE/platform/evq.c $HERE/platform/heap.c
	$HERE/platform/updater.c $HERE/platform/updproto.c $HERE/platform/loopgap.c
	$HERE/platform/logring.c
	$HERE/platform/caltime.c $HERE/platform/cmdline.c
	$HERE/platform/cpuclk.c
	$HERE/drivers/pinmux.c $HERE/drivers/power.c $HERE/drivers/screen.c
	$HERE/drivers/board.c $HERE/drivers/hwlogic.c $HERE/drivers/adc.c
	$HERE/drivers/keys.c $HERE/drivers/battery.c $HERE/drivers/anabus.c
	$HERE/drivers/rtc.c $HERE/drivers/audio.c $HERE/drivers/audio_hw.c
	$HERE/drivers/audiologic.c $HERE/drivers/audio_src.c $HERE/drivers/mp3src.c
	$HERE/app/main.c $HERE/app/selftest.c $HERE/app/display.c
	$HERE/app/clock.c $HERE/app/rtcedge.c $HERE/app/commands.c
	$HERE/app/assets.c $HERE/app/font.c $HERE/app/store.c $HERE/app/settings.c
	$HERE/app/media.c $HERE/app/vis.c $HERE/app/audiocmd.c $HERE/app/voice.c $HERE/app/voicefmt.c $HERE/app/volume.c
	$HERE/app/diagcmd.c $HERE/platform/diag.c
	$HERE/drivers/sbcdec.c $HERE/drivers/a2dp.c $HERE/app/sbcplay.c
	$HERE/bt/bt_hci.c"

# Plan 14, the maintenance helper (MAINT=1): app/maint.c in place of the
# clock app and every module that reads the asset regions or plays them
# (clock.c, rtcedge.c, clockface.c, commands.c, media.c, vis.c, font.c, voice.c, audiocmd.c,
# sbcplay.c, drivers/mp3src.c, and app/alarm.c below); the rest as in the
# normal build, every compile unit of ours with -DMAINT=1 (check.py checks
# that the left out modules are not in the image).
if [ "$MAINT" = 1 ]; then
	S=
	for f in $SRCS; do
		case $f in
		*/app/clock.c | */app/rtcedge.c | */app/clockface.c | */app/commands.c | */app/media.c | \
		*/app/vis.c | */app/font.c | */app/voice.c | */app/audiocmd.c | */app/sbcplay.c | \
		*/drivers/mp3src.c) ;;
		*) S="$S $f" ;;
		esac
	done
	SRCS="$S $HERE/app/maint.c"
fi

# bt/bt_hci.c (Bluetooth stage 1) is empty unless BT=1.
# bt/bt_peek.c (BT PEEK) is built with BT=1 or CTRL=own, the ctrl/ sources
# (plan 20 M2, our own controller) with CTRL=own only, compiled apart into
# build/own/ below (since M5.1 they no longer fit below 0x22E488; since M5.2
# the linker script puts build/own/ctrl_*.o in .ctrl and .ctrl_ro at
# 0x2890A8, check.py sections 15 and 16). A BT=0
# build keeps its source list, so its image stays byte for byte the same.
# drivers/mic.c (the microphone, OWN ENTROPY MIC, plan 20 M8.0) with
# CTRL=own only, likewise.
if [ "$BT" = 1 ] || [ "$CTRL_OWN" = 1 ]; then
	SRCS="$SRCS $HERE/bt/bt_peek.c"
fi
if [ "$CTRL_OWN" = 1 ]; then
	SRCS="$SRCS $HERE/drivers/mic.c"
fi
#
# Bluetooth stage 2 (BT=1, README "Bluetooth stage 2"): BTstack v1.8.3
# (third_party/btstack, unmodified) as its own compile unit group like
# Helix: Thumb, -Os, its own sections, no -Werror (its warnings are not
# ours to fix), the configuration bt/btstack_config.h, malloc and free
# renamed to bt/bt_port.c's private heap. bt/bt_port.c and bt/bt_host.c
# with our full flags as separate objects (build/own/*.o), so the linker
# script can place them with BTstack in .bt_host at 0x29D000; bt_host.c
# includes build/own/timebox_gatt.h, made from bt/timebox.gatt by BTstack's
# tool/compile_gatt.py (python3 -I; the database has no Database Hash, so
# no crypto package is needed). bt_port.c and bt_host.c are built with
# -fno-jump-tables: a Thumb switch table (__gnu_thumb1_case_uhi) is data in
# the code whose halfword offsets read as PROG window words to check.py's
# literal pool scan (it happened to a2dp_event, stage 4b).
#
# Plan 11 (README "Bluetooth update"): platform/slottab.c and app/slot.c
# (the slots, the file table operations, the trial record) and
# platform/flash.c (with its guard for them) are in every build; in BT=1
# builds they are compiled apart into build/own/ like bt_port.c, with
# platform/updstep.c and bt/bt_upd.c (the update link), so the linker
# script places them in .bt_host: ordinary .text and .rodata have little
# room left below 0x22E488 (plan F17). flash.c's RAM wrappers still go to
# .flashram (their section attribute). In BT=0 builds the three are
# ordinary sources and there is no update link.
#
# Plan 12 (README "Alarms"), plan 16 (clock colours and fonts, D6, D7):
# app/alarm.c, app/effects.c, app/clockface.c (with the five digit fonts) and
# drivers/mp3src.c (the MP3 source with the gapless loop) are compiled apart
# in both builds (build/own/, build/bt0/ for BT=0) with -fno-jump-tables, as
# bt_host.c. Until plan 21 the linker script placed them in .bt_host; they
# are ordinary .text and .rodata now (the plan 19 areas left room below
# 0x22E488, .bt_host had 404 bytes left); the apart objects stay so their
# functions are easy to name in check.py. The helper has none of them.
if [ "$MAINT" != 1 ]; then
	S=
	for f in $SRCS; do
		case $f in
		*/drivers/mp3src.c) ;;
		*) S="$S $f" ;;
		esac
	done
	SRCS=$S
fi
BTS=$HERE/third_party/btstack
BTS_INC="-I$HERE/bt -I$BTS/src -I$BTS/src/ble -I$BTS/src/classic -I$BTS/platform/embedded"
BTS_CFLAGS="-mcpu=arm926ej-s -mthumb -mthumb-interwork -mlittle-endian
	-ffreestanding -Os -g -Wall
	-ffunction-sections -fdata-sections -fno-common
	-fno-exceptions -fno-unwind-tables -fno-asynchronous-unwind-tables
	-Dmalloc=bt_malloc -Dfree=bt_free $BTS_INC"
BTS_SRCS="$BTS/src/hci.c $BTS/src/hci_cmd.c $BTS/src/hci_dump.c $BTS/src/hci_event.c
	$BTS/src/l2cap.c $BTS/src/l2cap_signaling.c $BTS/src/btstack_util.c
	$BTS/src/btstack_linked_list.c $BTS/src/btstack_memory.c $BTS/src/btstack_run_loop.c
	$BTS/src/btstack_run_loop_base.c $BTS/src/btstack_tlv.c $BTS/src/btstack_crypto.c
	$BTS/src/ad_parser.c $BTS/src/ble/sm.c $BTS/src/ble/att_server.c $BTS/src/ble/att_db.c
	$BTS/src/ble/att_dispatch.c $BTS/src/ble/le_device_db_tlv.c
	$BTS/src/classic/sdp_server.c $BTS/src/classic/sdp_util.c
	$BTS/src/classic/btstack_link_key_db_tlv.c
	$BTS/src/classic/a2dp.c $BTS/src/classic/a2dp_sink.c $BTS/src/classic/avdtp.c
	$BTS/src/classic/avdtp_acceptor.c $BTS/src/classic/avdtp_initiator.c
	$BTS/src/classic/avdtp_sink.c $BTS/src/classic/avdtp_util.c $BTS/src/classic/sdp_client.c
	$BTS/src/classic/avrcp.c $BTS/src/classic/avrcp_controller.c $BTS/src/classic/avrcp_target.c
	$BTS/src/classic/rfcomm.c $BTS/src/classic/spp_server.c
	$BTS/platform/embedded/btstack_run_loop_embedded.c
	$BTS/platform/embedded/btstack_tlv_flash_bank.c"
# Plan 20 M5.2 (CTRL=own HOST=1): the same list, classic included (LE only
# in M4.2), with -DCTRL_HCI=1 (BT=1 builds are all on our controller)
#
# Until plan 20 M8.4 the BT=1 build carried the vendor controller BBLib2:
# its ranges from the user's dump at their vendor addresses
# (tools/bt-assemble.py, bt/bb_thunks.S; README "Bluetooth stage 0").
#
# Plan 20 M4.2 (CTRL=own HOST=1): no BBLib2 (no dump, no spans, no thunks);
# BTstack's objects in build/own/btstack/ (the linker script's */btstack/
# patterns), ours in build/own/ with -DCTRL_OWN=1 -DCTRL_HCI=1, the
# controller (ctrl/*.c, with ctrl_hci.c) compiled apart there too, so the
# linker script places it in .ctrl and .ctrl_ro (M5.2: .bt_host is full
# with classic BTstack).
#
# Plan 20 M5.3 (both own controller builds): micro-ecc (third_party/micro-ecc,
# unmodified; uecc_p192.c, ours, sets it up: P-192 only, the portable C code,
# no RNG) as build/own/ctrl_uecc.o, so the linker script places it in .ctrl
# with the controller; ARM state (-marm): GCC turns its 32 x 32 -> 64 bit
# products into UMULL and UMLAL, which Thumb-1 lacks (as Helix)
UECC_CFLAGS="$CFLAGS -marm -fno-jump-tables"
if [ "$BT" = 1 ]; then
	BTS_CFLAGS="$BTS_CFLAGS -DCTRL_HCI=1"
	BTD=$OUT/own/btstack
	GATT=$OUT/own
	mkdir -p "$GATT"
	python3 -I "$BTS/tool/compile_gatt.py" "$HERE/bt/timebox.gatt" "$GATT/timebox_gatt.h" \
		>/dev/null
	mkdir -p "$BTD"
	rm -f "$BTD"/*.o
	BT_OBJS=
	for f in $BTS_SRCS; do
		o=$BTD/$(basename "$f" .c).o
		# shellcheck disable=SC2086
		arm-none-eabi-gcc $BTS_CFLAGS -c "$f" -o "$o"
		BT_OBJS="$BT_OBJS $o"
	done
	# no app/alarm.c in the helper. The helper on our controller (plan 20
	# M8.1) keeps build/own/ (the linker script's */own/ctrl_*.o
	# patterns), as the CTRL=own HOST=1 build
	BTO=$OUT/own
	ALARM="app/alarm app/effects"
	FACE="app/clockface drivers/mp3src"
	OWNF="-DCTRL_OWN=1 -DCTRL_HCI=1"
	if [ "$MAINT" = 1 ]; then
		ALARM=
		FACE=
	fi
	rm -f "$BTO"/*.o
	# M5.2: the classic link manager and its crypto join the HCI layer
	# M8.0: the random generator beside the crypto it uses
	# M8.2 S3: aes128 (software AES-128) outside the controller's window: not ctrl_*.o
	for f in ctrl/ctrl_hw ctrl/ctrl_adv ctrl/ctrl_ring ctrl/ctrl_scan ctrl/ctrl_link \
		ctrl/ctrl_cmd ctrl/ctrl_hci ctrl/ctrl_classic ctrl/ctrl_crypto ctrl/ctrl_rng ctrl/aes128; do
		o=$BTO/$(basename "$f").o
		# shellcheck disable=SC2086
		arm-none-eabi-gcc $CFLAGS -fno-jump-tables -DBUILD_ID="\"$BUILD_ID\"" \
			-DWDT_TEST="$WDT_TEST" -DBT=1 -DMAINT=0 $OWNF ${CTRL_DEFS:-} -c "$HERE/$f.c" -o "$o"
		BT_OBJS="$BT_OBJS $o"
	done
	# shellcheck disable=SC2086
	arm-none-eabi-gcc $UECC_CFLAGS -c "$HERE/third_party/micro-ecc/uecc_p192.c" -o "$BTO/ctrl_uecc.o"
	BT_OBJS="$BT_OBJS $BTO/ctrl_uecc.o"
	for f in bt/bt_port bt/bt_host bt/bt_upd platform/updstep platform/slottab app/slot \
		platform/flash $ALARM $FACE; do
		o=$BTO/$(basename "$f").o
		# shellcheck disable=SC2086
		arm-none-eabi-gcc $CFLAGS -fno-jump-tables $BTS_INC -I"$GATT" -DBUILD_ID="\"$BUILD_ID\"" -DBUILD_NUM="$BUILD_NUM" \
			-DWDT_TEST="$WDT_TEST" -DBT=1 -DMAINT="$MAINT" $OWNF -c "$HERE/$f.c" -o "$o"
		BT_OBJS="$BT_OBJS $o"
	done
else
	mkdir -p "$OUT/bt0"
	BT_OBJS=
	if [ "$CTRL_OWN" = 1 ]; then
		# plan 20 M5.1: our controller compiled apart (M5.2: in .ctrl), as CTRL=own HOST=1 has it
		mkdir -p "$OUT/own"
		rm -f "$OUT"/own/*.o
		for f in ctrl/ctrl_hw ctrl/ctrl_adv ctrl/ctrl_ring ctrl/ctrl_scan ctrl/ctrl_link ctrl/ctrl_cmd \
			ctrl/ctrl_classic ctrl/ctrl_l2cap; do
			o=$OUT/own/$(basename "$f").o
			# shellcheck disable=SC2086
			arm-none-eabi-gcc $CFLAGS -fno-jump-tables -DBUILD_ID="\"$BUILD_ID\"" -DWDT_TEST="$WDT_TEST" \
				-DBT=0 -DMAINT="$MAINT" -DCTRL_OWN=1 -DCTRL_HCI=0 -c "$HERE/$f.c" -o "$o"
			BT_OBJS="$BT_OBJS $o"
		done
		# shellcheck disable=SC2086
		arm-none-eabi-gcc $UECC_CFLAGS -c "$HERE/third_party/micro-ecc/uecc_p192.c" -o "$OUT/own/ctrl_uecc.o"
		BT_OBJS="$BT_OBJS $OUT/own/ctrl_uecc.o"
	fi
	for f in app/alarm app/effects; do
		# shellcheck disable=SC2086
		arm-none-eabi-gcc $CFLAGS -fno-jump-tables -DBUILD_ID="\"$BUILD_ID\"" -DBUILD_NUM="$BUILD_NUM" -DWDT_TEST="$WDT_TEST" \
			-DBT=0 -c "$HERE/$f.c" -o "$OUT/bt0/$(basename "$f").o"
		BT_OBJS="$BT_OBJS $OUT/bt0/$(basename "$f").o"
	done
	SRCS="$SRCS $HERE/platform/slottab.c $HERE/app/slot.c $HERE/platform/flash.c"
	if [ "$MAINT" != 1 ]; then
		for f in app/clockface drivers/mp3src; do
			BT_OBJS="$BT_OBJS $OUT/bt0/$(basename "$f").o"
			# shellcheck disable=SC2086
			arm-none-eabi-gcc $CFLAGS -fno-jump-tables -DBUILD_ID="\"$BUILD_ID\"" -DBUILD_NUM="$BUILD_NUM" \
				-DWDT_TEST="$WDT_TEST" -DBT=0 -c "$HERE/$f.c" -o "$OUT/bt0/$(basename "$f").o"
		done
	fi
fi

mkdir -p "$OUT/helix"
HELIX_OBJS=
for f in $HELIX_SRCS; do
	o=$OUT/helix/$(basename "$f" .c).o
	# shellcheck disable=SC2086
	arm-none-eabi-gcc $HELIX_CFLAGS -c "$f" -o "$o"
	HELIX_OBJS="$HELIX_OBJS $o"
done

mkdir -p "$OUT/sbc"
SBC_OBJS=
for f in $SBC_SRCS; do
	o=$OUT/sbc/$(basename "$f" .c).o
	# shellcheck disable=SC2086
	arm-none-eabi-gcc $SBC_CFLAGS -c "$f" -o "$o"
	SBC_OBJS="$SBC_OBJS $o"
done
# the canned SBC clips (app/sbc/*.sbc) as .rodata objects
arm-none-eabi-gcc -mcpu=arm926ej-s -Wa,-I"$HERE/app" -c "$HERE/app/sbcclips.S" \
	-o "$OUT/sbcclips.o"

# libgcc (the thumb/nofp multilib, ARMv4T code, runs on the ARM926) only
# provides the division helpers (__aeabi_uidiv, __aeabi_uldivmod).
# shellcheck disable=SC2086
arm-none-eabi-gcc $CFLAGS -DBUILD_ID="\"$BUILD_ID\"" -DBUILD_NUM="$BUILD_NUM" -DWDT_TEST="$WDT_TEST" -DBT="$BT" \
	-DTRIAL_FAIL="$TRIAL_FAIL" -DMAINT="$MAINT" -DCTRL_OWN="$CTRL_OWN" -DCTRL_HCI="$CTRL_HCI" -T "$HERE/platform/timebox.ld" -Wl,--gc-sections -Wl,--fatal-warnings -Wl,--use-blx \
	-Wl,-Map="$OUT/$NAME.map" \
	-o "$OUT/$NAME.elf" $SRCS $HELIX_OBJS $SBC_OBJS "$OUT/sbcclips.o" $BT_OBJS -lgcc

arm-none-eabi-objcopy -O binary --gap-fill 0xff "$OUT/$NAME.elf" "$OUT/$NAME.bin"
arm-none-eabi-objdump -d -S "$OUT/$NAME.elf" > "$OUT/$NAME.lst"
arm-none-eabi-nm -n -S --special-syms "$OUT/$NAME.elf" > "$OUT/$NAME.sym"
(cd "$OUT" && sha256sum "$NAME.bin" > "$NAME.bin.sha256")

echo "build id: $BUILD_ID (build number $BUILD_NUM)"
arm-none-eabi-size -A "$OUT/$NAME.elf" | grep -v '^\.debug'
printf '%s.bin: %d bytes (slot limit %d)\n' "$NAME" "$(stat -c %s "$OUT/$NAME.bin")" $((0xDF000))
heap=$(arm-none-eabi-nm "$OUT/$NAME.elf" | awk '$3 == "__heap_start" { print $1 }')
# the linker script's heap floor: 56 KiB in every build since plan 20 M8.4's layout tidy
floor=57344
printf 'heap: %d bytes (from 0x%s to 0x81d000; floor %d)\n' $((0x81D000 - 0x$heap)) "$heap" "$floor"
cat "$OUT/$NAME.bin.sha256"
