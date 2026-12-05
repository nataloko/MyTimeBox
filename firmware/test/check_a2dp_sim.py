#!/usr/bin/env -S uv run --script
# /// script
# requires-python = ">=3.10"
# dependencies = []
# ///
"""End to end test of Bluetooth stage 3 without hardware: tools/tbx.py
talks over a pseudo terminal to build/host_a2dp (test/host_a2dp.c: the
player, the A2DP sink, the fake media channel and the commands of the
firmware, the sliced display send and the main loop timer, on virtual time
with models of the DMA, both UARTs, the SBC decode cost and an animation
sending a 255 colour frame (a 1064 byte packet) every 100 ms).

Scenarios:
  * sbcbench 50: four clips, 50 frames each, no error, the decode time is
    the model's
  * sbcplay 600 100 (ten minutes, +100 ppm, 10 ms jitter) with the
    animation running: no underrun in the sink or the player's ring, the
    queue level bounded, sample drops and no inserts, end-of-stream, and
    no main loop pass longer than GAP_MAX_US
  * sbcplay 600 -100 --jitter 40: the same with inserts
  * sbcplay 60 50 --clip 1: 48 kHz
  * before slicing: screenslice 0, sbcplay 20 0: the 1064 byte packets
    block the loop for about 66 ms, more than the ring holds (46 ms at
    44.1 kHz): underruns; then screenslice 1
  * loopgap and loopgap reset
At the end the model's counters: no hardware rule broken, every display
packet intact on the wire with its idle gap, no UART2 write while the UART
was busy, the largest step between two played samples no larger than the
clips' own (no click from an underrun fade or a sample drop or insert).

Usage: check_a2dp_sim.py   (after building build/host_a2dp and build/host_sbc)
"""
import array
import subprocess
import sys
import time
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
BUILD = ROOT / "firmware" / "build"
SIM = BUILD / "host_a2dp"
HOST_SBC = BUILD / "host_sbc"
EVENTS = BUILD / "a2dp-sim-events.txt"
CLIPS = ROOT / "firmware" / "app" / "sbc"
TBX = ROOT / "tools" / "tbx.py"
GAP_MAX_US = 5000          # the main loop bound with the display sliced
DECODE_US = 1000           # the model's decode time (host_a2dp.c default)

failures = 0


def check(cond, msg):
    global failures
    print(("ok   " if cond else "FAIL ") + msg, flush=True)
    if not cond:
        failures += 1


def tbx(pty, *args, timeout=300):
    r = subprocess.run([sys.executable, "-I", str(TBX), "--port", pty, *args],
                       capture_output=True, text=True, timeout=timeout)
    for line in (r.stdout + r.stderr).splitlines():
        print("     | " + line)
    return r.returncode, r.stdout + r.stderr


def fields(text, prefix):
    out = {}
    for line in text.splitlines():
        if line.startswith(prefix):
            out.update({k: v for k, eq, v in (w.partition("=") for w in line.split()) if eq})
    return out


def write_line(pty, line):
    with open(pty, "w") as f:
        f.write(line + "\n")


def clip_max_step():
    """The largest step between two samples of any clip, played in a loop."""
    worst = 0
    for f in sorted(CLIPS.glob("*.sbc")):
        out = BUILD / "a2dp-sim-clip.s16"
        subprocess.run([str(HOST_SBC), "decode", str(f), str(out)], check=True,
                       capture_output=True)
        a = array.array("h", out.read_bytes())
        a = a + a                                    # the loop seam
        for c in (0, 1):
            ch = a[c::2]
            worst = max(worst, max(abs(ch[i] - ch[i - 1]) for i in range(1, len(ch))))
    return worst


def play(pty, *args):
    rc, out = tbx(pty, "sbcplay", *args)
    f = fields(out, "@@SBCSTAT")
    f.update(fields(out, "@@SBCPLAY done"))
    return rc, f


def main():
    step_bound = clip_max_step()
    print(f"clips: largest step between two samples {step_bound}")
    sim = subprocess.Popen([str(SIM), str(EVENTS)], stdin=subprocess.PIPE,
                           stdout=subprocess.PIPE, stderr=subprocess.PIPE, text=True)
    first = sim.stdout.readline().split()
    if len(first) != 2 or first[0] != "PTY":
        sim.kill()
        raise SystemExit(f"host_a2dp did not start: {first}")
    pty = first[1]
    try:
        print("== sbcbench")
        rc, out = tbx(pty, "sbcbench", "50")
        rows = [fields(line, "@@SBCBENCH clip=") for line in out.splitlines()
                if line.startswith("@@SBCBENCH clip=")]
        ok = fields(out, "@@SBCBENCH ok")
        check(rc == 0 and len(rows) == 4 and ok.get("clips") == "4", "4 clips benchmarked")
        check(all(r.get("frames") == "50" and r.get("errors") == "0" and
                  all(DECODE_US <= int(v) <= DECODE_US + 5 for v in r.get("warm", "").split("/"))
                  for r in rows),
              f"50 frames each, no error, warm {DECODE_US} us (the model's decode time, plus "
              "the timer reads)")
        check(ok.get("asic") == "120000000" and int(ok.get("ram", "0")) > 2000,
              f"asic 120 MHz, decoder RAM {ok.get('ram')} bytes")

        print("== sbcplay 600 100, the animation running, display sliced")
        rc, f = play(pty, "600", "100")
        check(rc == 0 and f.get("underruns") == "0" and f.get("plunderruns") == "0" and
              f.get("end") == "end-of-stream", "ten minutes at +100 ppm: no underrun")
        check(int(f.get("drops", 0)) > 1500 and int(f.get("inserts", 1)) < 20,
              f"{f.get('drops')} sample drops, {f.get('inserts')} inserts")
        check(30000 <= int(f.get("qmin", 0)) and int(f.get("qmax", 999999)) <= 150000,
              f"queue {f.get('qmin')}..{f.get('qmax')} us")
        check(f.get("overruns") == "0" and f.get("dropped") == "0" and f.get("lost") == "0" and
              f.get("badframes") == "0", "no overrun, loss or bad frame")
        # The player starts cold: AUDIO_AMP_WAKE_MS = 250 ms of lead in silence play before
        # the sink is asked for its first samples, longer than the queue holds (191 ms):
        # the sink trims the oldest frames to the target once, before playback, and counts
        # them as prestart (not an overrun). At most what arrives during the lead in.
        rate = int(f.get("rate", 44100))
        lead_frames = (250 + 20) * rate // 1000 // 128 + 1
        check(int(f.get("prestart", 9999)) <= lead_frames,
              f"start up trim {f.get('prestart')} frames <= {lead_frames} (the 250 ms lead in)")
        check(int(f.get("gap", 999999)) <= GAP_MAX_US and f.get("gap5") == "0",
              f"longest main loop pass {f.get('gap')} us <= {GAP_MAX_US} us "
              f"({f.get('passes')} passes)")
        gap_sliced = int(f.get("gap", 0))

        print("== sbcplay 600 -100 --jitter 40")
        rc, f = play(pty, "600", "-100", "--jitter", "40")
        check(rc == 0 and f.get("underruns") == "0" and f.get("plunderruns") == "0",
              "ten minutes at -100 ppm, 40 ms jitter: no underrun")
        check(int(f.get("inserts", 0)) > 1500 and int(f.get("drops", 1)) < 20,
              f"{f.get('inserts')} sample inserts, {f.get('drops')} drops")
        check(int(f.get("gap", 999999)) <= GAP_MAX_US, f"longest pass {f.get('gap')} us")

        print("== sbcplay 60 50 --clip 1 (48 kHz)")
        rc, f = play(pty, "60", "50", "--clip", "1")
        check(rc == 0 and f.get("rate") == "48000" and f.get("underruns") == "0" and
              f.get("plunderruns") == "0", "48 kHz: no underrun")

        print("== before slicing: screenslice 0, sbcplay 20 0")
        rc, out = tbx(pty, "screenslice", "0")
        check(rc == 0 and "@@SCREENSLICE ok 0" in out, "display sends blocking")
        rc, f = play(pty, "20", "0")
        gap_blocking = int(f.get("gap", 0))
        check(rc == 1 and int(f.get("plunderruns", 0)) > 0 and gap_blocking > 60000,
              f"blocking: {f.get('plunderruns')} player underruns, longest pass "
              f"{gap_blocking} us")
        rc, out = tbx(pty, "screenslice", "1")
        check(rc == 0 and "@@SCREENSLICE ok 1" in out and fields(out, "@@SCREENSLICE")
              .get("waits") == "0", "display sends sliced again, no send waited for room")
        print(f"main loop: longest pass {gap_blocking} us with blocking display sends, "
              f"{gap_sliced} us sliced")

        print("== loopgap")
        rc, out = tbx(pty, "loopgap", "reset")
        check(rc == 0 and "@@LOOPGAP reset max=" in out, "loopgap reset")
        rc, out = tbx(pty, "loopgap")
        check(rc == 0 and int(fields(out, "@@LOOPGAP").get("max", 999999)) < 60000,
              "loopgap after the reset")
        # after the last sound the player keeps the amplifier on for the warm silence (2 s),
        # then the DAC open for AUDIO_HOLD_MS (2 s): real time when idle
        time.sleep(4.6)
    finally:
        try:
            write_line(pty, "@@SIM END")
            out, err = sim.communicate(timeout=60)
        except Exception:
            sim.kill()
            out, err = sim.communicate()
    print(out.strip())
    if err.strip():
        print(err.strip())
    check(sim.returncode == 0, f"host_a2dp exit status {sim.returncode}")
    s = fields(out, "SIM ")
    check(s.get("errors") == "0" and s.get("ev_drops") == "0",
          "the hardware model saw no rule broken, no event dropped")
    check(s.get("packets_bad") == "0" and s.get("gap_short") == "0" and
          int(s.get("packets_ok", 0)) > 1000 and s.get("u2_waits") == "0",
          f"{s.get('packets_ok')} display packets intact, each 15 ms after the last, no "
          f"UART2 write while it was busy; longest write {s.get('u2_max_write')} bytes")
    check(int(s.get("max_step", 999999)) <= step_bound + step_bound // 8,
          f"largest step between two played samples {s.get('max_step')} (clips "
          f"{step_bound})")
    check(s.get("dac") == "0" and s.get("amp") == "0" and s.get("heap_used") == "0",
          "DAC closed, amplifier off, heap empty at the end")
    if failures:
        print(f"check_a2dp_sim: {failures} check(s) FAILED")
        return 1
    print("check_a2dp_sim: all checks passed")
    return 0


if __name__ == "__main__":
    sys.exit(main())
