#!/usr/bin/env -S uv run --script
# /// script
# requires-python = ">=3.9"
# dependencies = []
# ///
"""End to end test of VOICE playback (block 7) without hardware:
tools/tbx.py talks over a pseudo terminal to build/host_audio started
with the golden dump as its flash: the firmware's player, the audio
commands, app/voice.c, drivers/mp3src.c with the Helix decoder and
platform/flash.c on the simulated flash, the DAC, L2 DMA (a block takes
128 frames of real time at the DAC rate) and amplifier model
(test/host_audio.c).

Scenarios: refusals (prompt 52, MP3BENCH of prompt 52); MP3BENCH of prompt
3 (frames, RAM, timing fields); "tbx.py play voice 9 --wait" (80 junk
bytes before the first frame); "tbx.py play voice 3 --wait" (25.7 s)
while the main loop is blocked for 45 ms every 150 ms (as the display's
frame sends do on the unit): it plays to completion with 0 underruns.
The blocks the DMA model played for prompt 3 are then checked: the cold
start's lead in of AUDIO_AMP_WAKE_MS = 250 ms (44 blocks at 22050 Hz),
ceil(566,208 / 128) = 4424 blocks of the prompt and the warm silence of
AUDIO_WARM_MS = 2000 ms after it (345 blocks, the amplifier stays on for
it; "tbx.py play --wait" returns when the player is in hold, after it),
4813 blocks in all; the stream is the one that began with the last
amplifier on of the model's event log (DMA gaps no longer separate
playbacks); L = R, and at volume 100 (gain 32768, unity) every sample
equals the decode of the same prompt by test/host_voice.c
(build/voice-pcm/03.s16; a 0 becomes 1 as in the vendor feeder). The
model's violation counter and the stage 1 IRQ check must stay 0.

Usage: check_voice_sim.py   (after building build/host_audio and running
build/host_voice, which writes build/voice-pcm/)
"""
import os
import struct
import subprocess
import sys
import threading
import time
from pathlib import Path


def find_dump():
    """the stock flash dump: TIMEBOX_DUMP if set, else the one dumps/timebox-*-golden.bin
    (the name tools/dump-flash.sh gives it); a path that does not exist when there is none"""
    if os.environ.get("TIMEBOX_DUMP"):
        return Path(os.environ["TIMEBOX_DUMP"])
    found = sorted((ROOT / "dumps").glob("timebox-*-golden.bin"))
    return found[0] if len(found) == 1 else ROOT / "dumps" / "timebox-*-golden.bin"


ROOT = Path(__file__).resolve().parents[2]
BUILD = ROOT / "firmware" / "build"
SIM = BUILD / "host_audio"
EVENTS = BUILD / "voice-sim-events.txt"
PCM = BUILD / "voice-sim-pcm.bin"
REF = BUILD / "voice-pcm" / "03.s16"
GOLDEN = find_dump()
TBX = ROOT / "tools" / "tbx.py"
BLOCK = 512
FRAMES = 128
LEAD_BLOCKS = -(-(250 * 22050 // 1000) // FRAMES)	# AUDIO_AMP_WAKE_MS
WARM_BLOCKS = -(-(2000 * 22050 // 1000) // FRAMES)	# AUDIO_WARM_MS
PROMPT_BLOCKS = 4424
TOTAL_BLOCKS = LEAD_BLOCKS + PROMPT_BLOCKS + WARM_BLOCKS

failures = 0


def check(cond, msg):
    global failures
    print(("ok   " if cond else "FAIL ") + msg, flush=True)
    if not cond:
        failures += 1


def tbx(pty, *args, timeout=120):
    r = subprocess.run([sys.executable, "-I", str(TBX), "--port", pty, *args],
                       capture_output=True, text=True, timeout=timeout)
    for line in (r.stdout + r.stderr).splitlines():
        print("     | " + line)
    return r.returncode, r.stdout + r.stderr


def fields(text, prefix):
    for line in text.splitlines():
        if line.startswith(prefix):
            return {k: v for k, eq, v in (w.partition("=") for w in line.split()) if eq}
    return {}


def write_only(pty, line):
    """A line to the simulator without reading (tbx.py may be reading)."""
    fd = os.open(pty, os.O_WRONLY | os.O_NOCTTY)
    try:
        os.write(fd, line.encode() + b"\n")
    finally:
        os.close(fd)


def read_blocks():
    data = PCM.read_bytes()
    out = []
    for o in range(0, len(data) - 12 - BLOCK + 1, 12 + BLOCK):
        t, rate, seq = struct.unpack_from("<III", data, o)
        out.append((t, rate, seq, struct.unpack_from(f"<{FRAMES * 2}h", data, o + 12)))
    return out


def last_stream(blocks):
    """The blocks played from the last amplifier on of the event log (one per
    cold start; the warm silence leaves no DMA gaps between sounds)."""
    ons = [int(l.split()[0]) for l in EVENTS.read_text().splitlines()
           if l.split()[1:3] == ["amp", "17"] and l.endswith(" 1")]
    return [b for b in blocks if ons and b[0] >= ons[-1]]


def main():
    if not GOLDEN.is_file():
        raise SystemExit(f"no stock flash dump ({GOLDEN}): set TIMEBOX_DUMP to it, or keep exactly one "
                         f"dump made by tools/dump-flash.sh in dumps/")
    sim = subprocess.Popen([str(SIM), str(EVENTS), str(PCM), str(GOLDEN)],
                           stdin=subprocess.PIPE, stdout=subprocess.PIPE,
                           stderr=subprocess.PIPE, text=True)
    first = sim.stdout.readline().split()
    if len(first) != 2 or first[0] != "PTY":
        sim.kill()
        raise SystemExit(f"host_audio did not start: {first}")
    pty = first[1]
    try:
        print("== refusals")
        rc, out = tbx(pty, "play", "voice", "52")
        check(rc == 1 and "@@PLAY err noentry VOICE 52 count=52" in out, "play voice 52: no entry")
        rc, out = tbx(pty, "mp3bench", "52")
        check(rc == 1 and "@@MP3BENCH err noentry n=52 count=52" in out, "mp3bench 52: no entry")

        print("== mp3bench")
        rc, out = tbx(pty, "mp3bench", "3", "50")
        f = fields(out, "@@MP3BENCH ok")
        check(rc == 0 and f.get("frames") == "50" and f.get("errors") == "0" and
              f.get("rate") == "22050" and f.get("ch") == "1" and f.get("kbps") == "32-48" and
              f.get("lead") == "0" and f.get("end") == "frames" and
              f.get("cold", "").count("/") == 2 and f.get("warm", "").count("/") == 2,
              "mp3bench 3 50: 50 frames, 22050 Hz mono, 48 kbps Info frame then 32 kbps, "
              "cold and warm min/avg/max")
        ram = int(f.get("ram", "0"))
        check(17716 <= ram <= 17716 + 64 and int(f.get("heap", "0")) >= ram,
              f"decoder RAM {ram} bytes (heap {f.get('heap')}; the mono decoder of plan 18, 17,716 on the ARM "
              f"build; host pointers are 8 bytes)")
        rc, out = tbx(pty, "mp3bench", "49")
        f = fields(out, "@@MP3BENCH ok")
        check(rc == 0 and f.get("frames") == "57" and f.get("end") == "end-of-data" and
              f.get("kbps") == "96-96", "mp3bench 49 (96 kbps): all 57 frames, then the end")

        print("== volume 100, prompt 9 (80 junk bytes first)")
        rc, out = tbx(pty, "volume", "100")
        check(rc == 0, "volume 100")
        rc, out = tbx(pty, "play", "voice", "9", "--wait")
        p = fields(out, "@@PLAY ok")
        m = fields(out, "@@MP3")
        a = fields(out, "@@AUDIO")
        check(rc == 0 and p.get("lead") == "80" and p.get("kbps") == "64" and
              m.get("frames") == "33" and m.get("errors") == "0" and
              a.get("underruns") == "0", "play voice 9: lead 80, 33 frames, no underrun")

        print("== prompt 3 (25.7 s) with the main loop blocked 45 ms every 150 ms")
        done = threading.Event()

        def blocker():
            while not done.wait(0.15):
                write_only(pty, "@@SIM BLOCK 45")

        th = threading.Thread(target=blocker)
        th.start()
        t0 = time.monotonic()
        try:
            rc, out = tbx(pty, "play", "voice", "3", "--wait", timeout=120)
        finally:
            done.set()
            th.join()
        dt = time.monotonic() - t0
        p = fields(out, "@@PLAY ok")
        m = fields(out, "@@MP3")
        a = fields(out, "@@AUDIO")
        check(rc == 0 and p.get("addr") == "00133900" and p.get("bytes") == "102765" and
              p.get("rate") == "22050" and p.get("ch") == "1" and p.get("kbps") == "48",
              "@@PLAY ok VOICE 3 at 0x133900, 102765 bytes, 22050 Hz mono, Info frame 48 kbps")
        check(m.get("frames") == "983" and m.get("errors") == "0" and m.get("resyncs") == "0" and
              m.get("samples") == "566208" and m.get("end") == "end-of-data",
              "decoder: 983 frames, no error, 566,208 samples, end of data")
        check(a.get("underruns") == "0" and a.get("blocks") == str(TOTAL_BLOCKS) and
              a.get("stalls") == "0" and a.get("errors") == "0",
              f"player: {a.get('blocks')} blocks ({LEAD_BLOCKS} lead in + {PROMPT_BLOCKS} + "
              f"{WARM_BLOCKS} warm silence), 0 underruns, in {dt:.1f} s")
        time.sleep(0.3)
        write_only(pty, "@@SIM END")
        sim_out, _ = sim.communicate(timeout=10)
    finally:
        if sim.poll() is None:
            sim.kill()
    s = fields(sim_out, "SIM")
    print("     | " + sim_out.strip())
    check(s.get("errors") == "0" and s.get("s1_bad_irq") == "0" and int(s.get("s1_reads", 0)) > 0,
          "model: no violation (amplifier, DMA, DAC order), every stage 1 read with IRQs off")

    print("== the blocks played for prompt 3")
    v3 = last_stream(read_blocks())
    check(len(v3) == TOTAL_BLOCKS, f"last playback: {len(v3)} blocks")
    if len(v3) == TOTAL_BLOCKS:
        left = [s for b in v3 for s in b[3][0::2]]
        right = [s for b in v3 for s in b[3][1::2]]
        check(left == right, "L = R (mono duplicated)")
        ref = list(struct.unpack(f"<{REF.stat().st_size // 2}h", REF.read_bytes()))
        want = [1] * (LEAD_BLOCKS * FRAMES) + [x or 1 for x in ref]
        want += [1] * (len(left) - len(want))
        bad = sum(1 for x, y in zip(left, want) if x != y)
        check(len(ref) == 566208 and bad == 0,
              f"{LEAD_BLOCKS} blocks (250 ms) of lead in silence, the {len(ref)} samples of "
              f"build/voice-pcm/03.s16 (0 -> 1), then {WARM_BLOCKS} blocks (2 s) of warm silence: "
              f"{bad} samples differ")
        ev = [l.split(" ", 1) for l in EVENTS.read_text().splitlines()]
        ons = [int(t) for t, w in ev if w == "amp 17 1"]
        offs = [int(t) for t, w in ev if w == "amp 17 0" and int(t) > ons[-1]]
        check(ons[-1] < v3[0][0] and len(offs) == 1 and v3[-1][0] <= offs[0] < v3[-1][0] + 100000,
              "amplifier on with the first DMA start (before the first block completed), "
              "off once right after the last block of the warm silence")
    return 1 if failures else 0


if __name__ == "__main__":
    sys.exit(main())
