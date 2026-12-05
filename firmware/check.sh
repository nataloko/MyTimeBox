#!/bin/sh
# Check the built timebox firmware (it builds the default build itself,
# build.sh -> build/timebox-ownhost.*, log build/build-ownhost.log: our own
# controller with BTstack, plan 20 M8.3; until plan 20 M8.4 BBLib2's BT=1
# build came first; the other builds as below):
#   1. fixed entry points, size, RAM, absolute references, copied vendor
#      tables, IRQ redirect encoding, no BBLib2 byte in the image
#      (firmware/check.py, needs the arm-none-eabi tools); also for
#      build/timebox-nobt.elf (BT=0) and the WDT_TEST builds if present;
#      plan 14: the maintenance helper is built here (plan 20 M8.1: on our
#      controller, see 14) and checked the same way, with check.py's helper
#      rules (no asset reader linked, the helper's flash region callers; it
#      must fit the slot)
#   2. unit tests of the pure platform modules on the host (fmt, uptime,
#      swtimer, evq, heap: firmware/test/host_units.c)
#      and of the clock step's RAM code (platform/cpuclk.c: UART divisors,
#      the stock register sequence recorded through a model, bounded busy
#      waits: firmware/test/host_cpuclk.c), and of the microphone driver
#      (drivers/mic.c, plan 20 M8.0: its register sequence against the
#      study note through a recording model: firmware/test/host_mic.c)
#   3. screen.c and display.c compiled for the host with stage 1 stubbed;
#      their UART2 byte stream is parsed like the stock GD32 firmware and
#      every frame compared with the expected picture (firmware/test/)
#   4. the updater protocol (platform/updproto.c) on the host: unit tests
#      (frames, CRC32, commands, bounds, with slot A or B running or none;
#      the Bluetooth step engine platform/updstep.c of plan 11;
#      firmware/test/host_upd_units.c),
#      then tools/update.py end to end against the simulator
#      firmware/test/host_upd.c over a pseudo terminal, with link faults
#      (firmware/test/check_updater.py); plan 11: tools/update.py --bt against
#      firmware/test/host_updbt.c (the step engine behind a unix socket: full,
#      differential, dry run, no reboot then verify, a lost link and its
#      resume, refusals, a wrong build after the reboot; check_updbt.py);
#      plan 14: the new frames and the stock slot target in the unit tests,
#      update.py --layout, --setup, --relocate, --write-stock, --back-to-stock
#      end to end (the table operations of platform/slottab.c in the
#      simulator, the golden dump's table and stock program)
#   5. block 4 logic on the host: drivers/hwlogic.c (CRC4 of the analog
#      bus, RTC fields, BOARD key section and classification, key states,
#      battery; firmware/test/host_drv.c), the CRC4 against the vendor
#      machine code run in a Thumb interpreter (test/check_crc4.py), the
#      calendar, command lines and clock face pictures (test/host_clock.c)
#   5a. plan 21, the music visualiser: app/vis.c's analysis, styles and glue
#      against fakes of the player, the display link and the timers
#      (firmware/test/host_vis.c)
#   5a2. the clock to the RTC's tick: app/rtcedge.c, the search for the
#      moment the RTC's seconds change (firmware/test/host_rtcedge.c)
#   5a3. the clock faces as reference frames for the Android app's port:
#      firmware/test/host_faceref.c output must equal
#      app/android/app/src/test/resources/faces-ref.txt (regenerate it after
#      a face change: build/host_faceref > that file)
#   5b. plan 12, the alarms: app/alarm.c with app/settings.c and store.c on
#      a fake clock and a simulated settings region (test/host_alarm.c, BT=1
#      and BT=0): every day choice and weekday, once alarms, midnight, the
#      time set back and forward, two alarms at once, no valid time, a
#      reboot during a ring, the ring and pause sequence with snoozes and
#      stops, the ramp, the VOICE fallback, the radio pause and restart, the
#      save rule, the key menu, the host commands, the pictures
#   6. host commands end to end: tools/tbx.py against the firmware's
#      command code with an emulated RTC (test/host_cmd.c, check_tbx.py);
#      Bluetooth stage 1: the raw "@@TBX BT" lines against bt/bt_hci.c on
#      the fake of our own controller's HCI layer, built as the shipped
#      firmware (CTRL_HCI; test/host_hcictl.c, check_bt_sim.py)
#   7. block 5 (storage and assets): the file table, the animation index
#      and every frame of the golden dump, the GD32 decoder model and the
#      FONT glyphs (test/host_assets.c); the settings store with power cuts
#      at every byte of every erase and write, wear, and flash.c's
#      refusals; plan 11: the file table setup and swap, the slot guard,
#      the trial record (test/host_store_units.c); tools/tbx.py against the
#      firmware's flash, asset, player, settings and command code on a
#      simulated 16 MiB flash (test/host_store.c, check_store.py)
#   8. block 6 (audio): the pure audio code (sample rate computation,
#      volume, conversion, sine, tone, beeps, block ring with interleaving
#      and timed DMA models: test/host_audio_units.c), the sample rate
#      computation against the vendor machine code run in a Thumb
#      interpreter (test/check_dacsr.py), the player and tools/tbx.py's
#      audio commands against a model of the DAC, DMA and amplifier
#      (test/host_audio.c, check_audio.py); plan 21 loudness compensation
#      (test/host_loud.c: off bit identical, response, no clipping, cost)
#   9. block 7 (MP3 playback of the VOICE prompts): the Helix decoder built
#      for the host; test/host_voice.c (VOICE index parser, chunked reader,
#      frame headers and resync, damaged prompts, then all 52 prompts
#      decoded through app/voice.c, drivers/mp3src.c and platform/flash.c
#      on the golden dump); test/check_voice.py compares every prompt with
#      ffmpeg (skipped with a message if ffmpeg is missing);
#      test/check_voice_sim.py: tools/tbx.py play voice / mp3bench against
#      the player and hardware model with the golden dump as its flash;
#      plan 16 D6: the loop mode and gapless tag in host_voice.c, and
#      test/check_make_voice.py: the tags of tools/make-voice.py, the loop
#      decode and a ring through the player on synthetic sounds; plan 18
#      R1: Helix mono only (MAX_NCHAN 1): host_voice's stereo refusals, and
#      the 52 prompts and the loop decodes bit identical to the stereo
#      build (host_voice_ref)
#  10. Bluetooth stage 3 (SBC and the A2DP sink pipeline): the Bluedroid
#      SBC decoder built for the host; test/host_sbc.c (frame headers, the
#      decoder on the canned clips, RTP, the jitter queue, the rate
#      controller over 2 h at -300..+300 ppm with jitter, sample drop and
#      insert, fades, AVRCP volume, the sink end to end on virtual time);
#      test/check_sbc.py compares the decoder with ffmpeg on 16 streams
#      (skipped with a message if ffmpeg is missing); test/check_a2dp_sim.py:
#      tools/tbx.py sbcbench, sbcplay 600 100 and more against the firmware
#      on virtual time (test/host_a2dp.c) with display traffic, sliced and
#      blocking
#  11. Bluetooth stage 2 (BTstack): the real BTstack v1.8.3 with bt/bt_port.c,
#      bt_host.c, bt_hci.c and platform/flash.c on the host, built as the
#      shipped firmware (CTRL_HCI), against the fake of our own controller's
#      HCI layer (test/host_hcictl.c; until plan 20 M8.4 a fake BBLib2 with
#      bt_hw.c) and a scripted phone and LE central (test/host_bt.c): start up,
#      classic Just Works pairing and key storage, restart on the same
#      simulated flash, ACL credits, key bank migration, bt off/on 20 times,
#      shutdown with links, LE pairing and reconnect, addresses, start
#      failures, pairing mode, the BT STATUS line (test/check_bt_host.py);
#      plan 11 cases 42 to 48: the update link with a scripted PC that
#      speaks RFCOMM by hand (full transfer of build/timebox-ownhost.bin into slot B,
#      credits, SWITCH, lost link and resume, refusals, the last phone)
#  12. the flash image recipe (tools/make-flash-patch.py check: nothing is
#      written, every byte outside the layout regions must equal golden,
#      revert must give golden back)
#  13. plan 20 M2, our own controller: the CTRL=own build (build/timebox-own.*,
#      log build/build-own.log, in the job of the helper build: both write
#      build/helix, build/sbc) and check.py on it (no BBLib2 bytes in the
#      image); the ctrl/ sources on the host against a recording register
#      layer and a hardware model (test/host_ctrl.c: the bring up against
#      the recipe and BBLib2's emulator trace, test/ctrl-expected.txt, the
#      waits, stopped clock and ADPLL errors, the stops, an hour of
#      advertising; the ablation: each skippable recipe row left out alone
#      omits exactly its writes, refusals, OWN STEPS); tools/tbx.py own
#      against the same code as a simulator (test/check_tbx_own.py, with
#      own steps, own start --skip and tools/bench/ablate.py --dry-run)
#  14. plan 20 M4.2 and M5.2, BTstack on our own controller: the CTRL=own
#      HOST=1 build (build/timebox-ownhost.*, the default build of 1; M8.1:
#      the helper on our controller, CTRL=own HOST=1 MAINT=1,
#      build/timebox-ownhost-maint.*, log build/build-ownhost-maint.log, in
#      the same job as 13 after it, and check.py on it with the helper
#      rules) and check.py on both (section 16: no BBLib2,
#      classic BTstack and the update link linked and reached, the host in
#      .bt_host, the controller in .ctrl, the port calls our HCI layer);
#      BTstack with classic for the host (the objects of 11) with bt_port.c,
#      bt_host.c, bt_hci.c, bt_upd.c, the A2DP sink pipeline and the ctrl/
#      sources with ctrl_hci.c against test/host_ctrl.c's model, its
#      scripted central with a GATT client and its classic master as a phone
#      (test/host_ownhost.c: the init sequence, advertising with the host's
#      data, connect, ATT end to end with 27 and 251 byte PDUs both ways,
#      Number Of Completed Packets, the update, the missed anchors,
#      disconnect and reconnect, the encryption (AES-CCM against the Core
#      spec's sample data, the start, the app's command and reply on the
#      encrypted link, 251 byte PDUs, a key refresh, a MIC failure, a
#      reconnect with the stored key), the bond safety guard, LE Encrypt
#      against the AES zero vector and FIPS-197; M5.2: a phone with a stored
#      link key (its authentication and encryption), SDP, AVDTP up to a
#      stream start, 608 byte media packets in DH5 pieces through the SBC
#      decoder, AVRCP and its volume, the LE app link beside the stream; M5.3:
#      pairing in pairing mode and the reconnect with the new key; M5.4: the
#      reconnect at radio start paging the phone (we are master: the stored
#      key, our encryption, A2DP with media from the phone in DH5), the window
#      ending after 30 s when nobody answers, the phone paging between ours);
#      M8.1: the same file with -DMAINT=1 (build/host_ownhost-maint, the
#      helper on our controller, with platform/updstep.c and updproto.c):
#      the radio at boot with the setting off, the generator's seed first,
#      no LE advertising, the pairing window while no key is stored and its
#      end, A2DP and AVRCP refused, the update link from the bonded phone
#      (RFCOMM channel 7 by hand, READY v2, a PING), BT OFF and ON leaving
#      the saved setting alone)
#  15. plan 20 M5.2: the controller's crypto alone (test/host_crypto.c: SAFER+,
#      E1, E3 and the key reduction against the Core spec sample data; M8.0:
#      HMAC in pieces); M8.0, the random generator (test/host_rng.c: HMAC_DRBG
#      against NIST CAVP vectors, test/drbg-vectors.h, the health tests at
#      their cutoffs, the start and the reseeds with fake microphone and VBAT
#      sources, the reseed limit, the known answer test failing); the
#      classic HCI of our controller with a scripted host sending HCI as our
#      BTstack does, against test/host_ctrl.c's model and its classic master
#      (test/host_clhci.c: init and GAP setup, page and inquiry scan, the
#      connection request, authentication both ways with the stored key, a
#      wrong key, no key (the bond safety guard), encryption with the context
#      key against E3 and the reduction, key sizes, stop, DH5 data both ways,
#      Number Of Completed Packets, an LE link at the same time, disconnect
#      both ways, the refusals (M8.0: host_ownhost and host_clhci again, and
#      host_ctrl's au_rand session, with CTRL_KEY_MISSING 1, the Core spec's
#      0x06 answers in place of the bond safety guard); M5.3: Secure Simple Pairing in both roles and
#      its failures; M5.4: Create Connection paging a phone model, the page
#      train, the master link and LMP as pager, authentication, encryption
#      and pairing as master, DH5 from the slave, page timeout, cancel, both
#      sides paging, an LE link beside the master link; M8.0: the random
#      generator refusing, LE Rand zeros and the radio stopped by the safety
#      path)
# Runs in the divoom-fw container; when started on the host it re-runs
# itself there.
# The slow end to end checks (the simulators driven by tools/*.py, the
# ffmpeg comparisons, the helper build) run as parallel background jobs,
# logs in build/check-logs/; their output is printed in start order at the
# end and any failing job fails the run (2026-11-15: 223 s down to 58 s).
# The stock flash dump: TIMEBOX_DUMP if set, else the one
# dumps/timebox-*-golden.bin (the name tools/dump-flash.sh gives it). The
# stages that read it, or the files extracted from it into analysis/files/,
# say SKIPPED without them, the rest runs, and the last line counts them.
set -eu

if [ -n "${TIMEBOX_DUMP:-}" ]; then
	TIMEBOX_DUMP=$(readlink -f "$TIMEBOX_DUMP" || echo "$TIMEBOX_DUMP")
fi
if ! command -v arm-none-eabi-nm >/dev/null 2>&1; then
	# the container does not see the host's environment
	exec distrobox enter divoom-fw -- env TIMEBOX_DUMP="${TIMEBOX_DUMP:-}" "$(readlink -f "$0")" "$@"
fi

HERE=$(cd "$(dirname "$0")" && pwd)
ROOT=$(dirname "$HERE")
OUT=$HERE/build
HELIX=$HERE/third_party/helix-mp3
SBC=$HERE/third_party/sbc-bluedroid
# plan 20 M5.3: micro-ecc as the controller builds it, in every host test that links ctrl_crypto.c
UECC=$HERE/third_party/micro-ecc/uecc_p192.c
HOSTCC="gcc -std=gnu11 -Wall -Wextra -Werror -O1 -I$HERE/platform -I$HERE/drivers -I$HERE/app -I$HERE/bt
	-I$HELIX/pub"

FILES=$ROOT/analysis/files
if [ -n "${TIMEBOX_DUMP:-}" ]; then
	DUMP=$TIMEBOX_DUMP
	if [ ! -f "$DUMP" ]; then
		echo "check.sh: TIMEBOX_DUMP=$DUMP is not a file"
		exit 1
	fi
else
	DUMP=
	n=0
	for f in "$ROOT"/dumps/timebox-*-golden.bin; do
		[ -f "$f" ] || continue
		DUMP=$f
		n=$((n + 1))
	done
	if [ "$n" -gt 1 ]; then
		echo "check.sh: $n files match dumps/timebox-*-golden.bin: set TIMEBOX_DUMP to the one to use"
		exit 1
	fi
fi
# NODUMP: why the stages that read the dump are skipped; NOFILES: the same for
# the stages that read analysis/files/ (empty: they run)
NODUMP=
NOFILES=
if [ -z "$DUMP" ]; then
	unset TIMEBOX_DUMP
	NODUMP="no dump: TIMEBOX_DUMP is not set and dumps/ holds no timebox-*-golden.bin; set TIMEBOX_DUMP"
	NODUMP="$NODUMP to the stock 16 MiB flash dump (tools/dump-flash.sh reads one from the chip)"
	NOFILES=$NODUMP
else
	export TIMEBOX_DUMP=$DUMP
	echo "stock flash dump: $DUMP"
	for f in boot0.bin 04_PROG.bin 05_BOARD.bin; do
		if [ ! -f "$FILES/$f" ]; then
			NOFILES="no dump: analysis/files/$f missing; extract the dump's files: uv run --script"
			NOFILES="$NOFILES tools/anyka-files.py $DUMP --extract analysis/files;"
			NOFILES="$NOFILES head -c 20480 $DUMP > analysis/files/boot0.bin"
			break
		fi
	done
fi
SKIPPED=0
skip() {	# a stage that cannot run: why (NODUMP or NOFILES)
	echo "SKIPPED ($1)"
	SKIPPED=$((SKIPPED + 1))
}

if command -v uv >/dev/null 2>&1; then
	PY="uv run --script"
else
	PY="python3 -I"
fi

# The slow end to end checks run as background jobs, each started as soon as
# its program is built, with its output in build/check-logs/<name>.log and
# its exit code in <name>.rc; finish_jobs at the end waits for them, prints
# their logs in start order and fails if one failed. Jobs still running when
# the script stops early are ended (no simulator is left behind).
LOGS=$OUT/check-logs
rm -rf "$LOGS"
mkdir -p "$LOGS"
JOBS=
JOBPIDS=
job() {
	name=$1
	shift
	(
		rc=0
		"$@" > "$LOGS/$name.log" 2>&1 || rc=$?
		echo "$rc" > "$LOGS/$name.rc"
	) &
	JOBS="$JOBS $name"
	JOBPIDS="$JOBPIDS $!"
}
kill_tree() {	# a job and everything it started (scripts start simulators)
	for c in $(pgrep -P "$1" 2>/dev/null); do
		kill_tree "$c"
	done
	kill -TERM "$1" 2>/dev/null || true
}
stop_jobs() {
	for p in $JOBPIDS; do
		kill_tree "$p"
	done
}
trap stop_jobs EXIT INT TERM
finish_jobs() {
	wait
	failed=
	for name in $JOBS; do
		echo
		echo "### (job $name)"
		cat "$LOGS/$name.log"
		rc=$(cat "$LOGS/$name.rc" 2>/dev/null || echo "none")
		if [ "$rc" != 0 ]; then
			echo "check.sh: job $name failed (exit $rc, log build/check-logs/$name.log)"
			failed="$failed $name"
		fi
	done
	JOBPIDS=
	if [ -n "$failed" ]; then
		echo "check.sh: FAILED jobs:$failed"
		exit 1
	fi
}

echo "### third party code: firmware/third_party/ is the pinned upstream plus tools/patches/ (tools/vendored.py)"
$PY "$ROOT/tools/vendored.py" check
echo
echo "### firmware checks: timebox-ownhost (build.sh, the default: our controller with BTstack, plan 20 M4.2, M5.2)"
if ! "$HERE/build.sh" > "$OUT/build-ownhost.log" 2>&1; then
	tail -20 "$OUT/build-ownhost.log"
	echo "check.sh: build.sh failed (build/build-ownhost.log)"
	exit 1
fi
grep "build id\|timebox-ownhost.bin:\|^heap" "$OUT/build-ownhost.log"
# check.py reads analysis/files/ and the dump
if [ -n "$NOFILES" ]; then skip "$NOFILES"; else $PY "$HERE/check.py" timebox-ownhost; fi
for v in timebox-nobt timebox-ownhost-wdttest timebox-nobt-wdttest; do
	if [ -f "$OUT/$v.elf" ]; then
		echo
		echo "### firmware checks: $v"
		if [ -n "$NOFILES" ]; then skip "$NOFILES"; else $PY "$HERE/check.py" $v; fi
	fi
done
echo
echo "### plan 20 M2: CTRL=own build.sh and its firmware checks, then the maintenance helper (plan 14) on"
echo "### our controller (M8.1: MAINT=1 build.sh) and its firmware checks (job maint: the builds share"
echo "### build/helix and build/own, which the default build's check.py above has read already)"
maint_check() {
	echo "### firmware checks: timebox-own (plan 20 M2)"
	if ! env CTRL=own "$HERE/build.sh" > "$OUT/build-own.log" 2>&1; then
		tail -20 "$OUT/build-own.log"
		echo "check.sh: CTRL=own build.sh failed (build/build-own.log)"
		return 1
	fi
	grep "build id\|timebox-own.bin:\|^heap" "$OUT/build-own.log"
	if [ -n "$NOFILES" ]; then
		echo "SKIPPED ($NOFILES)"
	else
		$PY "$HERE/check.py" timebox-own || return 1
	fi
	echo
	echo "### firmware checks: timebox-ownhost-maint (plan 20 M8.1: the helper on our controller)"
	# each build empties build/own/ first; every build's check.py runs right after it
	if ! env MAINT=1 "$HERE/build.sh" > "$OUT/build-ownhost-maint.log" 2>&1; then
		tail -20 "$OUT/build-ownhost-maint.log"
		echo "check.sh: MAINT=1 build.sh failed (build/build-ownhost-maint.log)"
		return 1
	fi
	grep "build id\|timebox-ownhost-maint.bin:\|^heap" "$OUT/build-ownhost-maint.log"
	if [ -n "$NOFILES" ]; then
		echo "SKIPPED ($NOFILES)"
	else
		$PY "$HERE/check.py" timebox-ownhost-maint
	fi
}
job maint maint_check
# the job's two check.py runs, counted here (a job cannot change SKIPPED)
[ -z "$NOFILES" ] || SKIPPED=$((SKIPPED + 2))
echo
echo "### platform unit tests on the host"
# shellcheck disable=SC2086
$HOSTCC -o "$OUT/host_units" "$HERE/test/host_units.c" \
	"$HERE/platform/fmt.c" "$HERE/platform/uptime.c" \
	"$HERE/platform/swtimer.c" "$HERE/platform/evq.c" "$HERE/platform/heap.c"
"$OUT/host_units"
echo
echo "### clock step (Bluetooth stage 4a) on the host: UART divisors, the stock register"
echo "### sequence through a recording model, bounded busy waits"
# shellcheck disable=SC2086
$HOSTCC -o "$OUT/host_cpuclk" "$HERE/test/host_cpuclk.c"
"$OUT/host_cpuclk"
echo
echo "### the microphone (plan 20 M8.0) on the host: drivers/mic.c's register sequence against"
echo "### the study note through a recording model, line 0 around a block, refusals, timeouts"
# shellcheck disable=SC2086
$HOSTCC -o "$OUT/host_mic" "$HERE/test/host_mic.c"
"$OUT/host_mic"
echo
echo "### screen encoder and display on the host, parsed like the GD32 does"
# shellcheck disable=SC2086
$HOSTCC -o "$OUT/host_screen" "$HERE/test/host_screen.c"
"$OUT/host_screen" "$OUT/uart2-stream.bin" "$OUT/uart2-frames.txt" > "$OUT/host_screen.log"
$PY "$HERE/test/check_wire.py" "$OUT/uart2-stream.bin" "$OUT/uart2-frames.txt"
echo
echo "### updater protocol unit tests on the host"
# shellcheck disable=SC2086
$HOSTCC -DUPD_HOST -o "$OUT/host_upd_units" "$HERE/test/host_upd_units.c" \
	"$HERE/platform/updproto.c" "$HERE/platform/updstep.c"
"$OUT/host_upd_units"
echo
echo "### updater end to end: tools/update.py against the simulator"
# shellcheck disable=SC2086
$HOSTCC -DUPD_HOST -o "$OUT/host_upd" "$HERE/test/host_upd.c" "$HERE/platform/updproto.c"
job updater $PY "$HERE/test/check_updater.py"
echo
echo "### updater over Bluetooth end to end (plan 11): tools/update.py --bt against the step engine"
echo "### (platform/updstep.c, updproto.c) behind a unix socket, 667 byte chunks, slot A or B running"
# shellcheck disable=SC2086
$HOSTCC -DUPD_HOST -o "$OUT/host_updbt" "$HERE/test/host_updbt.c" "$HERE/platform/updproto.c" \
	"$HERE/platform/updstep.c" "$HERE/platform/slottab.c" "$HERE/app/voicefmt.c"
job updbt $PY "$HERE/test/check_updbt.py"
echo
echo "### block 4 driver logic on the host (crc4, rtc fields, keys, battery)"
# shellcheck disable=SC2086
$HOSTCC -DBT=1 -o "$OUT/host_drv" "$HERE/test/host_drv.c" "$HERE/drivers/hwlogic.c" \
	"$HERE/drivers/board.c" "$HERE/platform/caltime.c" "$HERE/platform/fmt.c"
if [ -n "$NOFILES" ]; then
	skip "$NOFILES"
else
	"$OUT/host_drv" "$FILES/05_BOARD.bin" "$OUT/crc4-vectors.txt"
	$PY "$HERE/test/check_crc4.py" "$OUT/crc4-vectors.txt"
fi
echo
echo "### calendar, command lines and clock face on the host"
# shellcheck disable=SC2086
$HOSTCC -o "$OUT/host_clock" "$HERE/test/host_clock.c" "$HERE/platform/caltime.c" \
	"$HERE/platform/cmdline.c" "$HERE/platform/fmt.c" "$HERE/app/clockface.c" "$HERE/app/store.c" \
	"$HERE/drivers/audiologic.c"
"$OUT/host_clock"
echo
echo "### the clock faces of plan 21 on the host (test/host_faces.c)"
# shellcheck disable=SC2086
$HOSTCC -o "$OUT/host_faces" "$HERE/test/host_faces.c" "$HERE/platform/caltime.c" \
	"$HERE/platform/cmdline.c" "$HERE/platform/fmt.c" "$HERE/app/clockface.c" "$HERE/app/store.c" \
	"$HERE/drivers/audiologic.c"
"$OUT/host_faces"
echo
echo "### the music visualiser of plan 21 on the host (test/host_vis.c): bands, scale, gain,"
echo "### meter, timing, the six styles, the glue (stream, setting, frame pacing), the cost"
# shellcheck disable=SC2086
$HOSTCC -o "$OUT/host_vis" "$HERE/test/host_vis.c" "$HERE/app/vis.c" "$HERE/app/clockface.c" \
	"$HERE/platform/swtimer.c" -lm
"$OUT/host_vis"
echo
echo "### the search for the RTC's tick on the host (test/host_rtcedge.c): good and bad guesses,"
echo "### no guess, an RTC whole seconds away, a stopped RTC; reads that wait for the tick"
$HOSTCC -o "$OUT/host_rtcedge" "$HERE/test/host_rtcedge.c" "$HERE/app/rtcedge.c"
"$OUT/host_rtcedge"
echo
echo "### the clock faces as reference frames for the app (test/host_faceref.c) equal the app's faces-ref.txt"
# shellcheck disable=SC2086
$HOSTCC -o "$OUT/host_faceref" "$HERE/test/host_faceref.c" "$HERE/platform/caltime.c" \
	"$HERE/platform/fmt.c" "$HERE/app/clockface.c"
"$OUT/host_faceref" > "$OUT/faces-ref.txt"
cmp "$OUT/faces-ref.txt" "$ROOT/app/android/app/src/test/resources/faces-ref.txt"
echo "faces-ref.txt matches"
echo
echo "### alarms (plan 12) on the host: app/alarm.c with the real settings on a fake clock; trigger,"
echo "### ring sequence, radio pause, save rule, menu, host commands; built for BT=1 and BT=0"
for BTV in 1 0; do
	# BT=1 as the shipped build compiles settings.c: on our controller (CTRL_OWN, CTRL_HCI)
	DEFS="-DBT=$BTV"
	[ "$BTV" = 0 ] || DEFS="-DBT=1 -DCTRL_OWN=1 -DCTRL_HCI=1 -I$HERE/ctrl"
	# shellcheck disable=SC2086
	$HOSTCC $DEFS -o "$OUT/host_alarm_bt$BTV" "$HERE/test/host_alarm.c" "$HERE/app/store.c" \
		"$HERE/app/clockface.c" "$HERE/drivers/hwlogic.c" "$HERE/platform/caltime.c" \
		"$HERE/platform/fmt.c" "$HERE/platform/swtimer.c" "$HERE/app/assets.c" \
		"$HERE/app/voicefmt.c" "$HERE/drivers/audiologic.c"
	"$OUT/host_alarm_bt$BTV"
done
echo
echo "### host commands end to end: tools/tbx.py against the simulator"
# built as the shipped firmware (CTRL_HCI, CTRL_OWN: BTstack's configuration on our own
# controller); the raw BT commands of bt_hci.c run on the fake of our controller's HCI
# layer (test/host_hcictl.c), since plan 20 M8.4 in place of the fake BBLib2 and bt_hw.c
# shellcheck disable=SC2086
$HOSTCC -DBT=1 -DBT_HOST -DCTRL_OWN=1 -DCTRL_HCI=1 -I"$HERE/ctrl" \
	-o "$OUT/host_cmd" "$HERE/test/host_cmd.c" "$HERE/platform/caltime.c" \
	"$HERE/platform/cmdline.c" "$HERE/platform/fmt.c" "$HERE/drivers/hwlogic.c" \
	"$HERE/app/assets.c" "$HERE/platform/heap.c" "$HERE/platform/swtimer.c" \
	"$HERE/drivers/board.c" "$HERE/bt/bt_hci.c" "$HERE/bt/bt_peek.c" "$HERE/test/host_hcictl.c" \
	"$HERE/app/alarm.c" "$HERE/app/clockface.c" "$HERE/app/voicefmt.c" "$HERE/app/store.c" \
	"$HERE/drivers/audiologic.c"
job tbx $PY "$HERE/test/check_tbx.py"
job tbx_bt $PY "$HERE/test/check_tbx_bt.py"
job ble_tool $PY "$HERE/test/check_ble_tool.py"
job bt_ota $PY "$HERE/test/check_bt_ota.py"
echo
echo "### Bluetooth stage 1: the BT command lines against the firmware's bt/ code and the"
echo "### fake of our own controller's HCI layer (raw line protocol)"
job bt_sim $PY "$HERE/test/check_bt_sim.py"
echo
echo "### assets on the host: file table, animation index and every frame of"
echo "### the golden dump, the GD32 model, FONT glyphs"
# shellcheck disable=SC2086
$HOSTCC -o "$OUT/host_assets" "$HERE/test/host_assets.c" "$HERE/app/assets.c" \
	"$HERE/app/font.c" "$HERE/app/store.c" "$HERE/drivers/audiologic.c"
if [ -n "$NOFILES" ]; then
	skip "$NOFILES"
else
	"$OUT/host_assets" "$DUMP" "$FILES/04_PROG.bin"
fi
echo
echo "### settings store on the host: power cuts, wear, flash.c refusals"
# shellcheck disable=SC2086
$HOSTCC -o "$OUT/host_store_units" "$HERE/test/host_store_units.c" "$HERE/app/store.c" \
	"$HERE/platform/slottab.c" "$HERE/app/assets.c" "$HERE/drivers/audiologic.c"
"$OUT/host_store_units"
echo
echo "### slot logic on the host (plan 11): app/slot.c with flash.c and slottab.c on a fake flash;"
echo "### trial boot, revert, ways back, confirmation, power cuts in a switch; plan 14: the update"
echo "### link's jobs; built for BT=0, BT=1 and the helper (BT=1 MAINT=1: RELOCATE, WRITE STOCK, BACK)"
for BTV in 0 1 maint; do
	if [ "$BTV" = maint ]; then
		DEFS="-DBT=1 -DMAINT=1"
	else
		DEFS="-DBT=$BTV"
	fi
	# shellcheck disable=SC2086
	$HOSTCC $DEFS -o "$OUT/host_slot_bt$BTV" "$HERE/test/host_slot.c" "$HERE/platform/slottab.c" \
		"$HERE/app/voicefmt.c"
	# without the dump host_slot leaves out its checks with the stock program and says so
	"$OUT/host_slot_bt$BTV" ${DUMP:+"$DUMP"}
done
echo
echo "### assets, display modes and settings end to end: tools/tbx.py against"
echo "### the simulator on a 16 MiB flash image"
# shellcheck disable=SC2086
$HOSTCC -DSAVE_QUIET_MS=500U -DSAVE_MIN_GAP_MS=2000U -o "$OUT/host_store" \
	"$HERE/test/host_store.c" "$HERE/platform/cmdline.c" "$HERE/platform/caltime.c" \
	"$HERE/platform/fmt.c" "$HERE/platform/swtimer.c" "$HERE/app/assets.c" \
	"$HERE/app/font.c" "$HERE/app/store.c" "$HERE/app/settings.c" "$HERE/app/media.c" \
	"$HERE/platform/slottab.c" "$HERE/app/clockface.c" "$HERE/drivers/audiologic.c"
if [ -n "$NODUMP" ]; then skip "$NODUMP"; else job store $PY "$HERE/test/check_store.py"; fi
echo
echo "### audio on the host: sample rate, volume, sources, ring and DMA models"
# shellcheck disable=SC2086
$HOSTCC -o "$OUT/host_audio_units" "$HERE/test/host_audio_units.c" \
	"$HERE/drivers/audiologic.c" "$HERE/drivers/audio_src.c" -lm
"$OUT/host_audio_units" "$OUT/dacsr-vectors.txt"
# check_dacsr.py runs the stock code of analysis/files/04_PROG.bin
if [ -n "$NOFILES" ]; then skip "$NOFILES"; else $PY "$HERE/test/check_dacsr.py" "$OUT/dacsr-vectors.txt"; fi
echo
echo "### loudness compensation (plan 21) on the host: off bit identical, the response, no"
echo "### clipping at any volume and rate, stability, switching, the cost (test/host_loud.c)"
# shellcheck disable=SC2086
$HOSTCC -o "$OUT/host_loud" "$HERE/test/host_loud.c" "$HERE/drivers/audiologic.c" -lm
"$OUT/host_loud"
echo
echo "### the Helix MP3 decoder for the host (flags as build.sh, portable C path); plan 18 R1:"
echo "### also its stereo build (MAX_NCHAN 2, as before plan 18) as the reference of the mono one"
mkdir -p "$OUT/helix-host" "$OUT/helix-host-ref"
HELIX_HOST=
HELIX_REF=
for f in "$HELIX"/mp3dec.c "$HELIX"/mp3tabs.c "$HELIX"/real/*.c; do
	for v in 1 2; do
		d=$OUT/helix-host
		[ "$v" = 2 ] && d=$OUT/helix-host-ref
		o=$d/$(basename "$f" .c).o
		gcc -std=gnu11 -O2 -Wall -Wextra -Werror -Wno-unused-parameter \
			-Wno-unused-but-set-variable -Dmalloc=mp3_malloc -Dfree=mp3_free \
			-DMAX_NCHAN=$v -I"$HELIX/pub" -I"$HELIX/real" -c "$f" -o "$o"
		if [ "$v" = 1 ]; then HELIX_HOST="$HELIX_HOST $o"; else HELIX_REF="$HELIX_REF $o"; fi
	done
done
echo "built $(echo $HELIX_HOST | wc -w) objects (and the reference's)"
echo
echo "### audio player end to end: tools/tbx.py against the player and a hardware model"
# shellcheck disable=SC2086
$HOSTCC -o "$OUT/host_audio" "$HERE/test/host_audio.c" "$HERE/drivers/audiologic.c" \
	"$HERE/drivers/audio_src.c" "$HERE/app/audiocmd.c" "$HERE/app/volume.c" "$HERE/drivers/hwlogic.c" "$HERE/platform/cmdline.c" \
	"$HERE/platform/caltime.c" "$HERE/platform/swtimer.c" "$HERE/platform/fmt.c" \
	"$HERE/app/store.c" "$HERE/app/voice.c" "$HERE/app/voicefmt.c" "$HERE/drivers/mp3src.c" "$HERE/app/assets.c" \
	"$HERE/platform/slottab.c" "$HERE/app/effects.c" $HELIX_HOST
job audio $PY "$HERE/test/check_audio.py"
echo
echo "### block 7: VOICE index, chunked reader, resync, all 52 prompts through the flash layer"
# shellcheck disable=SC2086
$HOSTCC -o "$OUT/host_voice" "$HERE/test/host_voice.c" "$HERE/drivers/mp3src.c" \
	"$HERE/app/voice.c" "$HERE/app/voicefmt.c" "$HERE/app/assets.c" "$HERE/platform/heap.c" \
	"$HERE/platform/swtimer.c" "$HERE/platform/slottab.c" $HELIX_HOST
mkdir -p "$OUT/voice-pcm"
if [ -n "$NODUMP" ]; then skip "$NODUMP"; else "$OUT/host_voice" "$DUMP" "$OUT/voice-pcm"; fi
echo
echo "### plan 18 R1: the same on the stereo build of Helix; the 52 prompts' PCM byte for byte equal"
# shellcheck disable=SC2086
$HOSTCC -DMAX_NCHAN=2 -o "$OUT/host_voice_ref" "$HERE/test/host_voice.c" "$HERE/drivers/mp3src.c" \
	"$HERE/app/voice.c" "$HERE/app/voicefmt.c" "$HERE/app/assets.c" "$HERE/platform/heap.c" \
	"$HERE/platform/swtimer.c" "$HERE/platform/slottab.c" $HELIX_REF
mkdir -p "$OUT/voice-pcm-ref"
if [ -n "$NODUMP" ]; then
	skip "$NODUMP"
else
	"$OUT/host_voice_ref" "$DUMP" "$OUT/voice-pcm-ref" | tail -n 1
	n=0
	for f in "$OUT"/voice-pcm-ref/*.s16; do
		if ! cmp -s "$f" "$OUT/voice-pcm/$(basename "$f")"; then
			echo "FAIL plan 18 R1: $(basename "$f") differs between the mono and the stereo build"
			exit 1
		fi
		n=$((n + 1))
	done
	[ "$n" = 52 ] || { echo "FAIL plan 18 R1: $n prompts compared, 52 expected"; exit 1; }
	echo "ok   plan 18 R1: the 52 prompts decode bit identical on the mono and the stereo build"
fi
echo
echo "### tools/make-voice.py on synthetic sounds; plan 16 D6: the gapless tags, the loop decode"
echo "### (host_voice --loop) and a ring through the player (host_audio); plan 18 R1: the loop"
echo "### decodes against the stereo build, a real stereo MP3 refused"
job make_voice $PY "$HERE/test/check_make_voice.py" --host-voice "$OUT/host_voice" \
	--host-voice-ref "$OUT/host_voice_ref" \
	--host-audio "$OUT/host_audio" ${DUMP:+--golden "$DUMP"}
echo
echo "### block 7: the 52 prompts against ffmpeg"
if [ -n "$NODUMP" ]; then skip "$NODUMP"; else job voice $PY "$HERE/test/check_voice.py"; fi
echo
echo "### block 7 end to end: tools/tbx.py play voice, mp3bench against the player model"
if [ -n "$NODUMP" ]; then skip "$NODUMP"; else job voice_sim $PY "$HERE/test/check_voice_sim.py"; fi
echo
echo "### Bluetooth stage 3: the SBC decoder for the host (flags as build.sh)"
mkdir -p "$OUT/sbc-host"
SBC_HOST=
for f in alloc bitalloc bitalloc-sbc bitstream-decode decoder-oina decoder-private \
	decoder-sbc dequant framing framing-sbc synthesis-sbc synthesis-dct8 \
	synthesis-8-generated; do
	o=$OUT/sbc-host/$f.o
	gcc -std=gnu11 -O2 -Wall -Wextra -Werror -I"$SBC/include" -c "$SBC/srce/$f.c" -o "$o"
	SBC_HOST="$SBC_HOST $o"
done
echo "built $(echo $SBC_HOST | wc -w) objects"
echo
echo "### Bluetooth stage 3: headers, decoder, RTP, jitter queue, rate controller,"
echo "### drop and insert, volume, the sink end to end"
# shellcheck disable=SC2086
$HOSTCC -I"$SBC/include" -o "$OUT/host_sbc" "$HERE/test/host_sbc.c" "$HERE/drivers/sbcdec.c" \
	"$HERE/drivers/a2dp.c" "$HERE/drivers/audiologic.c" "$HERE/platform/heap.c" \
	$SBC_HOST -lm
"$OUT/host_sbc" "$HERE/app/sbc"
echo
echo "### Bluetooth stage 3: the SBC decoder against ffmpeg"
job sbc $PY "$HERE/test/check_sbc.py"
echo
echo "### Bluetooth stage 3 end to end: tools/tbx.py sbcbench, sbcplay against the firmware"
echo "### on virtual time, with display traffic"
gcc -c -Wa,-I"$HERE/app" "$HERE/app/sbcclips.S" -o "$OUT/sbcclips-host.o"
# shellcheck disable=SC2086
$HOSTCC -I"$SBC/include" -o "$OUT/host_a2dp" "$HERE/test/host_a2dp.c" \
	"$HERE/drivers/audiologic.c" "$HERE/drivers/audio_src.c" "$HERE/drivers/sbcdec.c" \
	"$HERE/platform/cmdline.c" "$HERE/platform/caltime.c" "$HERE/platform/fmt.c" \
	"$HERE/platform/swtimer.c" "$HERE/platform/heap.c" "$HERE/platform/loopgap.c" \
	"$OUT/sbcclips-host.o" $SBC_HOST
job a2dp_sim $PY "$HERE/test/check_a2dp_sim.py"
echo
echo "### Bluetooth stage 2: BTstack v1.8.3 (unmodified, as build.sh's list of sources) built for"
echo "### the host with bt/bt_port.c, bt_host.c, bt_hci.c and platform/flash.c, and the"
echo "### stage 4 A2DP sink pipeline (drivers/a2dp.c, sbcdec.c)"
BTS=$HERE/third_party/btstack
BTS_INC="-I$BTS/src -I$BTS/src/ble -I$BTS/src/classic -I$BTS/platform/embedded"
mkdir -p "$OUT/btstack-host" "$OUT/bt-host"
python3 -I "$BTS/tool/compile_gatt.py" "$HERE/bt/timebox.gatt" "$OUT/bt-host/timebox_gatt.h" >/dev/null
rm -f "$OUT"/btstack-host/*.o
BTS_HOST=
for f in src/hci.c src/hci_cmd.c src/hci_dump.c src/hci_event.c src/l2cap.c \
	src/l2cap_signaling.c src/btstack_util.c src/btstack_linked_list.c \
	src/btstack_memory.c src/btstack_run_loop.c src/btstack_run_loop_base.c \
	src/btstack_tlv.c src/btstack_crypto.c src/ad_parser.c src/ble/sm.c \
	src/ble/att_server.c src/ble/att_db.c src/ble/att_dispatch.c \
	src/ble/le_device_db_tlv.c src/classic/sdp_server.c src/classic/sdp_util.c \
	src/classic/btstack_link_key_db_tlv.c src/classic/a2dp.c src/classic/a2dp_sink.c \
	src/classic/avdtp.c src/classic/avdtp_acceptor.c src/classic/avdtp_initiator.c \
	src/classic/avdtp_sink.c src/classic/avdtp_util.c src/classic/sdp_client.c \
	src/classic/avrcp.c src/classic/avrcp_controller.c src/classic/avrcp_target.c \
	src/classic/rfcomm.c src/classic/spp_server.c platform/embedded/btstack_run_loop_embedded.c platform/embedded/btstack_tlv_flash_bank.c; do
	o=$OUT/btstack-host/$(basename "$f" .c).o
	# shellcheck disable=SC2086
	gcc -std=gnu11 -O1 -w -Dmalloc=bt_malloc -Dfree=bt_free -I"$HERE/bt" $BTS_INC \
		-c "$BTS/$f" -o "$o"
	BTS_HOST="$BTS_HOST $o"
done
echo "built $(echo $BTS_HOST | wc -w) BTstack objects"
echo
echo "### Bluetooth stage 2: nine test cases of plan 3.11 and the device words against the fake"
echo "### of our own controller's HCI layer and a scripted phone (host_bt), then their evaluation;"
echo "### stage 4b: the phone as an A2DP source (cases 17 to 24, with the canned stage 3 clip and"
echo "### app/audiocmd.c)"
# built as the shipped firmware (CTRL_HCI, CTRL_OWN); test/host_hcictl.c stands where
# ctrl/ctrl_hci.c runs (since plan 20 M8.4 in place of the fake BBLib2 and bt_hw.c)
# shellcheck disable=SC2086
$HOSTCC -DBT=1 -DBT_HOST -DCTRL_OWN=1 -DCTRL_HCI=1 -I"$HERE/ctrl" $BTS_INC -I"$OUT/bt-host" -I"$SBC/include" \
	-o "$OUT/host_bt" "$HERE/test/host_bt.c" "$HERE/test/host_hcictl.c" \
	"$HERE/bt/bt_port.c" "$HERE/bt/bt_host.c" "$HERE/bt/bt_hci.c" "$HERE/bt/bt_peek.c" \
	"$HERE/bt/bt_upd.c" "$HERE/platform/updstep.c" "$HERE/platform/updproto.c" \
	"$HERE/app/slot.c" "$HERE/platform/slottab.c" "$HERE/app/store.c" \
	"$HERE/platform/heap.c" "$HERE/platform/swtimer.c" "$HERE/platform/fmt.c" \
	"$HERE/platform/caltime.c" "$HERE/drivers/board.c" "$HERE/drivers/hwlogic.c" \
	"$HERE/app/assets.c" "$HERE/drivers/a2dp.c" "$HERE/drivers/sbcdec.c" "$HERE/app/audiocmd.c" \
	"$HERE/app/volume.c" "$HERE/app/alarm.c" "$HERE/app/effects.c" "$HERE/app/clockface.c" "$HERE/app/voicefmt.c" \
	"$HERE/drivers/audio_src.c" "$HERE/drivers/audiologic.c" "$HERE/platform/cmdline.c" \
	"$OUT/sbcclips-host.o" $SBC_HOST $BTS_HOST
$PY "$HERE/test/check_bt_host.py"
# the fake copies four private things of the controller: they must still match (plan 20 M8.4)
$PY "$HERE/test/check_hcictl.py"
echo
echo "### plan 20 M2, M3: our own controller on the host (test/host_ctrl.c): bring up against the recipe"
echo "### and BBLib2's traces, waits, errors, stops, scanning, an hour of advertising; tbx.py own (job tbx_own)"
# KM 1: CTRL_KEY_MISSING 1 (the Core spec's 0x06 answers instead of the bond
# safety guard, ctrl.h): only the checks it changes (the au_rand session)
for KM in 0 1; do
	KS=
	[ "$KM" = 0 ] || KS=-km
	# shellcheck disable=SC2086
	$HOSTCC -DCTRL_OWN=1 -DCTRL_HOST -DCTRL_KEY_MISSING=${KM}U -I"$HERE/ctrl" -o "$OUT/host_ctrl$KS" \
		"$HERE/test/host_ctrl.c" \
		"$HERE/ctrl/ctrl_hw.c" "$HERE/ctrl/ctrl_adv.c" "$HERE/ctrl/ctrl_ring.c" "$HERE/ctrl/ctrl_scan.c" "$HERE/ctrl/ctrl_link.c" \
		"$HERE/ctrl/ctrl_cmd.c" "$HERE/ctrl/ctrl_classic.c" "$HERE/ctrl/ctrl_l2cap.c" "$HERE/ctrl/ctrl_crypto.c" "$UECC" \
		"$HERE/bt/bt_peek.c" "$HERE/platform/cmdline.c" "$HERE/platform/caltime.c" \
		"$HERE/platform/fmt.c" "$HERE/platform/swtimer.c"
	"$OUT/host_ctrl$KS" test "$HERE/test/ctrl-expected.txt"
done
job tbx_own $PY "$HERE/test/check_tbx_own.py"
echo
echo "### plan 20 M4.2, M5.2: BTstack on our own controller on the host (test/host_ownhost.c): LE:"
echo "### init, advertising, connect, ATT through our link layer both ways, flow control, the update,"
echo "### missed anchors, disconnect and reconnect, encryption (start, app command, refresh, MIC),"
echo "### the bond safety guard, AES; classic: a phone with a stored key (authentication, encryption),"
echo "### SDP, AVDTP to a stream start, 608 byte media packets in DH5 through the SBC decoder, AVRCP,"
echo "### the LE link beside the stream, the reconnect pages ending cleanly"
mkdir -p "$OUT/bt-ownhost"
python3 -I "$BTS/tool/compile_gatt.py" "$HERE/bt/timebox.gatt" "$OUT/bt-ownhost/timebox_gatt.h" >/dev/null
# BTstack as for host_bt above (the same configuration since M5.2: classic and LE);
# host_ctrl.c is included whole for its model, central and classic master: its own
# checks are unused there (-Wno-unused-function); ld --wrap records the HCI traffic
# and lets the test give the spec's sample keys to the encryption start
# KM 1: the same run with CTRL_KEY_MISSING 1 (the LTK negative reply as the Core spec)
for KM in 0 1; do
	KS=
	[ "$KM" = 0 ] || KS=-km
	# shellcheck disable=SC2086
	$HOSTCC -DBT=1 -DBT_HOST -DCTRL_OWN=1 -DCTRL_HCI=1 -DCTRL_HOST -DCTRL_KEY_MISSING=${KM}U \
		-Wno-unused-function -I"$HERE/ctrl" $BTS_INC -I"$OUT/bt-ownhost" -I"$SBC/include" \
		-Wl,--wrap=ctrl_hci_cmd -Wl,--wrap=ctrl_hci_acl -Wl,--wrap=bt_ring_get \
		-Wl,--wrap=ctrl_link_enc_rand -Wl,--wrap=ctrl_link_ltk_reply \
		-o "$OUT/host_ownhost$KS" "$HERE/test/host_ownhost.c" \
		"$HERE/bt/bt_port.c" "$HERE/bt/bt_host.c" "$HERE/bt/bt_hci.c" \
		"$HERE/bt/bt_peek.c" "$HERE/bt/bt_upd.c" \
		"$HERE/ctrl/ctrl_hw.c" "$HERE/ctrl/ctrl_adv.c" "$HERE/ctrl/ctrl_ring.c" "$HERE/ctrl/ctrl_scan.c" \
		"$HERE/ctrl/ctrl_link.c" "$HERE/ctrl/ctrl_cmd.c" "$HERE/ctrl/ctrl_hci.c" "$HERE/ctrl/aes128.c" \
		"$HERE/ctrl/ctrl_classic.c" "$HERE/ctrl/ctrl_crypto.c" "$HERE/ctrl/ctrl_rng.c" "$UECC" \
		"$HERE/platform/cmdline.c" "$HERE/platform/caltime.c" "$HERE/platform/fmt.c" \
		"$HERE/platform/swtimer.c" "$HERE/platform/heap.c" \
		"$HERE/drivers/a2dp.c" "$HERE/drivers/sbcdec.c" "$HERE/drivers/audiologic.c" \
		"$OUT/sbcclips-host.o" $SBC_HOST $BTS_HOST
	"$OUT/host_ownhost$KS"
done
echo
echo "### plan 20 M8.1: the maintenance helper on our controller (host_ownhost.c with -DMAINT=1): the radio"
echo "### at boot whatever the setting, the seed first, no LE advertising, the pairing window and its end,"
echo "### A2DP and AVRCP refused, the update link (RFCOMM channel 7, READY v2, a PING), BT OFF / ON"
# the same compile units as above, MAINT=1, with the update link's real step engine
# shellcheck disable=SC2086
$HOSTCC -DBT=1 -DBT_HOST -DCTRL_OWN=1 -DCTRL_HCI=1 -DCTRL_HOST -DCTRL_KEY_MISSING=0U -DMAINT=1 \
	-Wno-unused-function -I"$HERE/ctrl" $BTS_INC -I"$OUT/bt-ownhost" -I"$SBC/include" \
	-Wl,--wrap=ctrl_hci_cmd -Wl,--wrap=ctrl_hci_acl -Wl,--wrap=bt_ring_get \
	-Wl,--wrap=ctrl_link_enc_rand -Wl,--wrap=ctrl_link_ltk_reply \
	-o "$OUT/host_ownhost-maint" "$HERE/test/host_ownhost.c" \
	"$HERE/bt/bt_port.c" "$HERE/bt/bt_host.c" "$HERE/bt/bt_hci.c" \
	"$HERE/bt/bt_peek.c" "$HERE/bt/bt_upd.c" "$HERE/platform/updstep.c" "$HERE/platform/updproto.c" \
	"$HERE/ctrl/ctrl_hw.c" "$HERE/ctrl/ctrl_adv.c" "$HERE/ctrl/ctrl_ring.c" "$HERE/ctrl/ctrl_scan.c" \
	"$HERE/ctrl/ctrl_link.c" "$HERE/ctrl/ctrl_cmd.c" "$HERE/ctrl/ctrl_hci.c" "$HERE/ctrl/aes128.c" \
	"$HERE/ctrl/ctrl_classic.c" "$HERE/ctrl/ctrl_crypto.c" "$HERE/ctrl/ctrl_rng.c" "$UECC" \
	"$HERE/platform/cmdline.c" "$HERE/platform/caltime.c" "$HERE/platform/fmt.c" \
	"$HERE/platform/swtimer.c" "$HERE/platform/heap.c" \
	"$HERE/drivers/a2dp.c" "$HERE/drivers/sbcdec.c" "$HERE/drivers/audiologic.c" \
	"$OUT/sbcclips-host.o" $SBC_HOST $BTS_HOST
"$OUT/host_ownhost-maint"
echo
echo "### plan 20 M5.2: the controller's crypto (test/host_crypto.c): SAFER+, E1, E3, the key"
echo "### reduction against the Core spec sample data"
$HOSTCC -I"$HERE/ctrl" -o "$OUT/host_crypto" "$HERE/test/host_crypto.c" "$UECC"
"$OUT/host_crypto"
echo
echo "### plan 20 M8.0: the controller's random generator (test/host_rng.c): HMAC_DRBG against NIST"
echo "### CAVP, the health tests at their cutoffs, the collector with fake sources, reseeds, the limit"
# RNG_RESEED_MAX lowered so the test reaches the reseed counter's limit
$HOSTCC -DCTRL_OWN=1 -DCTRL_HCI=1 -DCTRL_HOST -DRNG_RESEED_MAX=16U -I"$HERE/ctrl" -o "$OUT/host_rng" \
	"$HERE/test/host_rng.c" "$HERE/ctrl/ctrl_crypto.c" "$UECC" "$HERE/platform/swtimer.c"
"$OUT/host_rng"
echo
echo "### plan 20 M5.2: classic HCI on our own controller (test/host_clhci.c): a scripted host as our"
echo "### BTstack, the classic master of test/host_ctrl.c: connect, authentication, encryption, DH5"
echo "### data, an LE link at the same time, the bond safety guard, Create Connection, refusals"
# KM 1: the same run with CTRL_KEY_MISSING 1 (no key: LMP_not_accepted 0x06, the host's reason as given)
for KM in 0 1; do
	KS=
	[ "$KM" = 0 ] || KS=-km
	# shellcheck disable=SC2086
	$HOSTCC -DBT=1 -DCTRL_OWN=1 -DCTRL_HCI=1 -DCTRL_HOST -DCTRL_KEY_MISSING=${KM}U -Wno-unused-function \
		-I"$HERE/ctrl" -Wl,--wrap=ctrl_rng_generate \
		-o "$OUT/host_clhci$KS" "$HERE/test/host_clhci.c" \
		"$HERE/ctrl/ctrl_hw.c" "$HERE/ctrl/ctrl_adv.c" "$HERE/ctrl/ctrl_ring.c" "$HERE/ctrl/ctrl_scan.c" \
		"$HERE/ctrl/ctrl_link.c" "$HERE/ctrl/ctrl_cmd.c" "$HERE/ctrl/ctrl_hci.c" "$HERE/ctrl/aes128.c" \
		"$HERE/ctrl/ctrl_classic.c" "$HERE/ctrl/ctrl_crypto.c" "$HERE/ctrl/ctrl_rng.c" "$UECC" "$HERE/bt/bt_peek.c" \
		"$HERE/platform/cmdline.c" "$HERE/platform/caltime.c" "$HERE/platform/fmt.c" \
		"$HERE/platform/swtimer.c" "$HERE/platform/heap.c"
	"$OUT/host_clhci$KS"
done
echo
echo "### flash image check"
if [ -n "$NODUMP" ]; then skip "$NODUMP"; else $PY "$ROOT/tools/make-flash-patch.py" check "$OUT/timebox-ownhost.bin"; fi
echo
echo "### the background jobs (started above), in start order"
finish_jobs
echo
if [ "$SKIPPED" = 0 ]; then
	echo "check.sh: all checks passed"
else
	echo "check.sh: all checks that ran passed; $SKIPPED stages SKIPPED (${NOFILES:-$NODUMP})"
fi
