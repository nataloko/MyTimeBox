#!/usr/bin/env -S uv run --script
# /// script
# requires-python = ">=3.9"
# dependencies = []
# ///
"""End to end test of the audio player and tools/tbx.py without hardware:
tbx.py talks over a pseudo terminal to build/host_audio, which runs the
firmware's player (drivers/audio.c), its pure parts and the audio
commands (app/audiocmd.c) against a model of the DAC, the L2 DMA (a block
takes 128 frames of real time at the DAC rate) and the amplifier pin
(test/host_audio.c). The model logs every DAC, amplifier and IRQ change
and writes every block the DMA "played"; this script reads both.

Order of a sound (drivers/audio.c, audio.h):
  cold start (amplifier off): DAC open and rate, DMA start, and the amplifier
    on right with that first DMA start (before the first block completed:
    the model counts amplifier on without a running DMA as a violation);
    AUDIO_AMP_WAKE_MS = 250 ms of lead in silence (value 1) before the
    sound, fed through refill() because the ring holds only 16 blocks.
  warm phase: when the source is over (or after audio stop) AUDIO_WARM_MS =
    2000 ms of silence keeps the DMA running with the amplifier on (state
    "drain"); then the ring drains, the amplifier goes off once and the DMA
    stops (state "hold"), and AUDIO_HOLD_MS = 2000 ms after the amplifier
    went off the DAC closes (idle): about 4 s after a sound.
  warm start: a new sound at the same rate while the DMA runs with the
    amplifier on (state play or drain) fades and drops the queued blocks and
    takes over without a new amplifier switch, without a lead in and without
    the DMA stopping. A new sound at another rate halts (amplifier off, DMA
    stopped) and starts cold.
Because the warm silence fills the gaps, consecutive sounds are not
separated by DMA gaps any more. The played stream is therefore cut into
"streams" at the amplifier on events of the model (one per cold start; the
blocks of a stream are those played from its amplifier on until the next
one), and inside a stream the sounds are told apart by the time of the
commands in the event log. The model also logs "dma_run 1" (first DMA start
after a stop) and "dma_stop" (the player stopped the DMA).

Scenarios: status at boot; volume; a 1 kHz tone (replies, then the
stream: 250 ms lead in and 2 s warm silence of value 1, L = R, frequency by
zero crossings, peak = amplitude x volume gain, no step larger than the
sine's slope, i.e. no click; order: DAC open and rate before the first DMA
start, amplifier on with it, off once after the warm silence, DMA stop, DAC
closed AUDIO_HOLD_MS after the amplifier went off); a sample rate sweep
(8000..48000: the divider values logged, every block at the right rate, the
tone's frequency right at each rate, each change of rate halts and restarts
cold: DMA stopped between, lead in of 250 ms again); every beep (in a row:
one stream, warm starts) and a beep number too high; a main loop blocked
longer than the ring (underruns played as silence, the DMA never stops,
playback ends normally); stop in the middle (fade, then the warm silence,
amplifier off after it); a beep replacing a tone; warm starts (tone after a
beep, tone after a tone, a beep pair: the second sound starts within 60 ms
of its command, one amplifier on, the DMA never stops, no click); a rate
change from the warm phase; bad arguments; a rate without an exact divider;
the amplifier pin command; key click; a line 0 that never fires (the player
must notice and poll). The model counts violations (amplifier on without a
running DMA, a rate change while a block is in flight, a DAC closed with the
amplifier on): there must be none.

Usage: check_audio.py   (after building build/host_audio)
Exit code 0 when everything passes.
"""
import os
import struct
import subprocess
import sys
import time
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
BUILD = ROOT / "firmware" / "build"
SIM = BUILD / "host_audio"
EVENTS = BUILD / "audio-sim-events.txt"
PCM = BUILD / "audio-sim-pcm.bin"
TBX = ROOT / "tools" / "tbx.py"
BLOCK = 512
FRAMES = 128
TONE_AMP = 8192

failures = 0


def check(cond, msg):
    global failures
    print(("ok   " if cond else "FAIL ") + msg, flush=True)
    if not cond:
        failures += 1


def tbx(pty, *args, timeout=30):
    r = subprocess.run([sys.executable, "-I", str(TBX), "--port", pty, *args],
                       capture_output=True, text=True, timeout=timeout)
    for line in (r.stdout + r.stderr).splitlines():
        print("     | " + line)
    return r.returncode, r.stdout + r.stderr


def fields(text, prefix):
    for line in text.splitlines():
        if line.startswith(prefix):
            out = {}
            for w in line.split():
                k, eq, v = w.partition("=")
                if eq:
                    out[k] = v
            return out
    return {}


def raw(pty, lines, wait=0.8):
    fd = os.open(pty, os.O_RDWR | os.O_NOCTTY | os.O_NONBLOCK)
    try:
        for ln in lines:
            os.write(fd, ln.encode() + b"\n")
        buf = b""
        end = time.monotonic() + wait
        while time.monotonic() < end:
            try:
                buf += os.read(fd, 4096)
            except BlockingIOError:
                time.sleep(0.02)
        return [ln for ln in buf.decode("ascii", "replace").splitlines() if ln.startswith("@@")]
    finally:
        os.close(fd)


def gain_q15(vol):
    """aud_gain: 0 silent, else (vol - 100) x 0.5 dB, 32768 = unity (Q30 steps, rounded)"""
    if not vol:
        return 0
    g = 1 << 30
    for _ in range(vol, 100):
        g = g * 0xF1ADF93D >> 32
    return (g + (1 << 14)) >> 15


def read_blocks():
    data = PCM.read_bytes()
    out = []
    for o in range(0, len(data) - 12 - BLOCK + 1, 12 + BLOCK):
        t, rate, seq = struct.unpack_from("<III", data, o)
        s = struct.unpack_from(f"<{FRAMES * 2}h", data, o + 12)
        out.append((t, rate, seq, s))
    return out


def read_events():
    ev = []
    for line in EVENTS.read_text().splitlines():
        t, _, what = line.partition(" ")
        ev.append((int(t), what))
    return ev


WAKE_MS = 250			# AUDIO_AMP_WAKE_MS
WARM_MS = 2000			# AUDIO_WARM_MS
HOLD_MS = 2000			# AUDIO_HOLD_MS


def blocks_ms(ms, rate):
    """aud_blocks_for_ms: whole blocks that cover ms at rate."""
    return -(-(ms * rate // 1000) // FRAMES)


def is_silence(s):
    return all(x == 1 for x in s)


def streams(blocks, ev):
    """Cut the played blocks into streams, one per cold start: from the
    amplifier on event up to the next one (a halted stream's last block
    completes after its amplifier off, before the next on)."""
    ons = [t for t, w in ev if w.startswith("amp ") and w.endswith(" 1")]
    out = []
    for k, on in enumerate(ons):
        end = ons[k + 1] if k + 1 < len(ons) else float("inf")
        offs = [t for t, w in ev if w.startswith("amp ") and w.endswith(" 0") and on < t < end]
        runs = [t for t, w in ev if w == "dma_run 1" and t <= on]
        out.append({"on": on, "end": end, "offs": offs, "off": offs[0] if offs else None,
                    "dma_start": runs[-1] if runs else None,
                    "blocks": [b for b in blocks if on <= b[0] < end]})
    return out


def cmd_times(ev, text):
    return [t for t, w in ev if w == "cmd @@TBX " + text]


def stream_of(sts, ev, text, nth=0):
    """The stream the nth command with this text started (cold)."""
    ts = cmd_times(ev, text)
    if len(ts) <= nth:
        return None
    later = [st for st in sts if st["on"] >= ts[nth]]
    return later[0] if later else None


def sound_cmds(ev, st):
    """The TONE and BEEP commands of a stream: (time, text)."""
    out = []
    for t, w in ev:
        if w.startswith("cmd @@TBX TONE ") or w.startswith("cmd @@TBX BEEP "):
            if st["on"] - 50000 <= t <= (st["off"] or st["on"]):
                out.append((t, w[len("cmd @@TBX "):]))
    return out


def first_loud(blocks, t_from):
    for b in blocks:
        if b[0] >= t_from and not is_silence(b[3]):
            return b
    return None


def analyse(run, hz, amp, label, lead_min_ms=0, lead_max_ms=None, out_min_ms=0):
    rate = run[0][1]
    left = [x for b in run for x in b[3][0::2]]
    right = [x for b in run for x in b[3][1::2]]
    check(left == right, f"{label}: L = R (mono duplicated)")
    lead_in = 0
    while lead_in < len(run) and is_silence(run[lead_in][3]):
        lead_in += 1
    lead_out = 0
    while lead_out < len(run) and is_silence(run[-1 - lead_out][3]):
        lead_out += 1
    lo, hi, outm = blocks_ms(lead_min_ms, rate), None, blocks_ms(out_min_ms, rate)
    ok = lead_in >= max(1, lo) if lead_min_ms else True
    want = f">= {lead_min_ms} ms" if lead_min_ms else ""
    if lead_max_ms is not None:
        hi = blocks_ms(lead_max_ms, rate)
        ok = ok and lead_in <= hi
        want = f"<= {lead_max_ms} ms (warm start: no lead in)"
    check(ok and lead_out >= max(2, outm),
          f"{label}: {lead_in} blocks of silence (value 1) before ({want} at {rate} Hz), "
          f"{lead_out} after (>= {max(out_min_ms, 1)} ms)")
    body = left[lead_in * FRAMES: len(left) - lead_out * FRAMES]
    # for the click check one silence sample on each side belongs to the sound
    a = max(0, lead_in * FRAMES - 1)
    edge = left[a: len(left) - lead_out * FRAMES + 1]
    cross = [i for i in range(1, len(body)) if body[i - 1] < 0 <= body[i]]
    f = (len(cross) - 1) * rate / (cross[-1] - cross[0]) if len(cross) > 2 else 0
    peak = max(abs(x) for x in body) if body else 0
    step = max(abs(edge[i] - edge[i - 1]) for i in range(1, len(edge))) if len(edge) > 1 else 0
    slope = amp * 2 * 3.14159265 * hz / rate + amp / (rate * 0.005) + 3
    check(abs(f - hz) <= hz * 0.005 + 1, f"{label}: {f:.1f} Hz by zero crossings")
    check(abs(peak - amp) <= max(3, amp * 0.02), f"{label}: peak {peak}, expected {amp}")
    check(step <= slope, f"{label}: largest step {step} <= {slope:.1f} (no click)")
    return lead_in, lead_out


def order_cold(st, label, natural):
    """Order of one cold start: DMA start, amplifier on with it (before the
    first block completed), amplifier off once, then the DMA stop; for a
    stream that ended by itself the amplifier goes off right after the last
    block (which came after the warm silence)."""
    bl = st["blocks"]
    first, last = bl[0][0], bl[-1][0]
    ds, on = st["dma_start"], st["on"]
    check(ds is not None and ds <= on < first,
          f"{label}: amplifier on once, with the first DMA start ({(on - ds) / 1000 if ds else -1:.2f} "
          f"ms after it), {(first - on) / 1000:.1f} ms before the first block completed")
    check(len(st["offs"]) == 1, f"{label}: amplifier off once ({len(st['offs'])} off events)")
    if not st["off"]:
        return
    if natural:
        check(last <= st["off"] < last + 100000,
              f"{label}: amplifier off {(st['off'] - last) / 1000:.1f} ms after the last block "
              f"(end of the warm phase)")
    stops = [t for t, w in EV_ALL if w == "dma_stop" and t >= st["off"]]
    check(bool(stops) and stops[0] - st["off"] < 150000,
          f"{label}: DMA stopped {(stops[0] - st['off']) / 1000 if stops else -1:.1f} ms after "
          f"the amplifier off")
    inside = [w for t, w in EV_ALL if st["on"] < t < st["off"] and
              (w == "dma_stop" or w.startswith("dma_run"))]
    check(not inside, f"{label}: DMA never stopped while the amplifier was on")


EV_ALL = []


def main():
    sim = subprocess.Popen([str(SIM), str(EVENTS), str(PCM)], stdin=subprocess.PIPE,
                           stdout=subprocess.PIPE, stderr=subprocess.PIPE, text=True)
    first = sim.stdout.readline().split()
    if len(first) != 2 or first[0] != "PTY":
        sim.kill()
        raise SystemExit(f"host_audio did not start: {first}")
    pty = first[1]
    marks = {}
    try:
        print("== at boot")
        rc, out = tbx(pty, "audio")
        f = fields(out, "@@AUDIO")
        check(rc == 0 and f.get("state") == "hold" and f.get("dac") == "1" and
              f.get("amp") == "0" and f.get("pa") == "17" and f.get("variant") == "0" and
              f.get("vol") == "55",
              "the DAC's first power up at boot, amplifier off (hold), GPIO17, volume 55 (the default)")
        time.sleep(HOLD_MS / 1000 + 0.3)
        rc, out = tbx(pty, "audio")
        f = fields(out, "@@AUDIO")
        check(rc == 0 and f.get("state") == "idle" and f.get("dac") == "0" and f.get("amp") == "0",
              f"after the hold ({HOLD_MS} ms): idle, DAC off, amplifier off")

        print("== volume and a 1 kHz tone at 22050 Hz")
        rc, out = tbx(pty, "volume", "20")
        check(rc == 0 and f"@@VOLUME ok 20 gain={gain_q15(20)}" in out, "volume 20")
        marks["tone"] = time.monotonic()
        rc, out = tbx(pty, "tone", "1000", "1000")
        check(rc == 0 and "@@TONE ok hz=1000 ms=1000 rate=22050 setsr=22050 amp=8192 vol=20"
              in out, "tone 1000 Hz 1000 ms")
        # the sound is over 1.25 s after the command (250 ms lead in + 1 s)
        time.sleep(1.6)
        rc, out = tbx(pty, "audio")
        f = fields(out, "@@AUDIO")
        check(f.get("state") == "drain" and f.get("amp") == "1" and f.get("dac") == "1" and
              f.get("underruns") == "0" and f.get("polled") == "0",
              "after the tone: warm silence (drain), amplifier still on, DAC on, no underrun, "
              "IRQ driven")
        # the warm phase ends 2 s after the sound: amplifier off, DMA stopped (hold)
        time.sleep(2.1)
        rc, out = tbx(pty, "audio")
        f = fields(out, "@@AUDIO")
        n = int(f.get("blocks", "0"))
        want = blocks_ms(WAKE_MS, 22050) + -(-22050 // FRAMES) + blocks_ms(WARM_MS, 22050)
        check(f.get("state") == "hold" and f.get("amp") == "0" and f.get("dac") == "1" and
              f.get("underruns") == "0" and abs(n - want) <= 1 and f.get("polled") == "0",
              f"after the warm phase: hold, amplifier off, DAC on, {n} blocks (~{want}: lead in, "
              "tone, warm silence), no underrun, IRQ driven")
        time.sleep(2.0)
        rc, out = tbx(pty, "audio")
        f = fields(out, "@@AUDIO")
        check(f.get("state") == "idle" and f.get("dac") == "0",
              "2 s after the hold began: DAC closed, idle")

        print("== sample rate sweep")
        for rate in (8000, 11025, 16000, 32000, 44100, 48000):
            rc, out = tbx(pty, "tone", "1000", "300", "--rate", str(rate))
            check(rc == 0 and f"rate={rate} setsr={rate}" in out, f"tone at {rate} Hz")
            # 250 ms lead in + 300 ms tone, then some warm silence; the next rate cuts it
            time.sleep(1.0)

        print("== beeps")
        for i, name in enumerate(("click", "beep", "double", "alarm", "chime", "up", "down",
                                  "error", "fx-on", "fx-off", "fx-connect", "fx-disconnect")):
            rc, out = tbx(pty, "beep", str(i))
            check(rc == 0 and f"@@BEEP ok n={i} name={name}" in out, f"beep {i} {name}")
            time.sleep(0.05)
        time.sleep(1.2)		# in the warm phase of the last beep
        rc, out = tbx(pty, "beep", "12")
        check(rc == 1 and "@@BEEP err n=12 count=12" in out, "beep 12: no such sound")

        print("== sound effects (plan 16 D7): the gate through the command")
        time.sleep(2.2)
        got = raw(pty, ["@@TBX EFFECT ON"], wait=0.4)
        check(got == ["@@EFFECT err keyclick off"], f"key click off: effects silent: {got}")
        rc, out = tbx(pty, "keyclick", "1")
        check(rc == 0 and "@@KEYCLICK ok 1" in out, "key click on (the effects' switch)")
        for name in ("ON", "OFF", "CONNECT", "DISCONNECT"):
            got = raw(pty, [f"@@TBX EFFECT {name}"], wait=0.3)
            check(got == [f"@@EFFECT ok {name.lower()}"], f"effect {name}: {got}")
            rc, out = tbx(pty, "audio")
            f = fields(out, "@@AUDIO")
            check(f.get("src") == f"fx-{name.lower()}" and f.get("state") in ("play", "drain"),
                  f"effect {name} plays as beep fx-{name.lower()}: src={f.get('src')} "
                  f"state={f.get('state')}")
            if name == "ON":
                got = raw(pty, ["@@TBX EFFECT OFF"], wait=0.3)
                check(got == ["@@EFFECT err busy"], f"a second effect while one plays is "
                      f"skipped, not queued: {got}")
            time.sleep(1.2)
        for what, why in (("RING", "alarm ring"), ("PAUSE", "alarm pause"),
                          ("DISPLAYOFF", "display off")):
            got = raw(pty, [f"@@SIM {what} 1", "@@TBX EFFECT CONNECT", f"@@SIM {what} 0"],
                      wait=0.4)
            check(got == [f"@@EFFECT err {why}"], f"{what.lower()}: effect skipped ({why}): {got}")
        rc, out = tbx(pty, "tone", "1000", "900")
        time.sleep(0.2)
        got = raw(pty, ["@@TBX EFFECT DISCONNECT"], wait=0.3)
        check(got == ["@@EFFECT err busy"], f"a tone plays: effect skipped: {got}")
        time.sleep(1.0)
        got = raw(pty, ["@@TBX EFFECT", "@@TBX EFFECT SIDEWAYS", "@@TBX EFFECT ON OFF",
                        "@@TBX EFFECT on"], wait=0.4)
        check(got == ["@@ERR args EFFECT"] * 4, f"bad effect words refused: {got}")
        raw(pty, ["@@SIM FXOFF 0", "@@SIM FXOFF 1", "@@TBX KEYCLICK 0", "@@SIM FXOFF 0",
                  "@@TBX KEYCLICK 1"], wait=3.5)

        print("== main loop blocked longer than the ring (48 kHz: 42.7 ms)")
        time.sleep(0.2)
        marks["under"] = time.monotonic()
        rc, out = tbx(pty, "tone", "1000", "1500", "--rate", "48000")
        time.sleep(0.4)
        raw(pty, ["@@SIM BLOCK 250"], wait=0.6)
        time.sleep(1.6)
        rc, out = tbx(pty, "audio")
        f = fields(out, "@@AUDIO")
        u = int(f.get("underruns", "0"))
        # the source is over (drain = its warm silence) after 250 + 1500 ms + the 250 ms stall
        check(u >= 50 and f.get("stalls") == "0" and f.get("state") == "drain" and
              f.get("amp") == "1",
              f"{u} underruns played as silence, no stall, playback ended normally (warm "
              "silence, amplifier on)")

        print("== stop in the middle")
        rc, out = tbx(pty, "tone", "700", "5000")
        time.sleep(0.5)
        rc, out = tbx(pty, "audio", "stop")
        f = fields(out, "@@AUDIO")
        check(rc == 0 and f.get("state") == "drain", "audio stop: warm silence (drain)")
        time.sleep(0.4)
        rc, out = tbx(pty, "audio")
        f = fields(out, "@@AUDIO")
        check(f.get("state") == "drain" and f.get("amp") == "1",
              "0.4 s after stop: still the warm silence, amplifier on")
        time.sleep(2.0)
        rc, out = tbx(pty, "audio")
        f = fields(out, "@@AUDIO")
        check(f.get("state") == "hold" and f.get("amp") == "0",
              "stopped, warm phase over: hold, amplifier off")

        print("== a beep replaces a tone")
        rc, out = tbx(pty, "tone", "500", "3000")
        time.sleep(0.4)
        rc, out = tbx(pty, "beep", "1")
        check(rc == 0, "beep 1 while the tone plays")
        time.sleep(0.6)
        rc, out = tbx(pty, "audio")
        f = fields(out, "@@AUDIO")
        check(f.get("src") == "beep" and f.get("state") == "drain" and f.get("amp") == "1",
              "the beep played and ended (warm silence, amplifier on)")

        print("== warm starts (same rate, amplifier on, DMA running)")
        # the player is in the warm silence after the beep; every sound below takes over
        # from it without a lead in, an amplifier switch or a DMA stop
        marks["warm"] = time.monotonic()
        rc, out = tbx(pty, "tone", "1000", "300")
        check(rc == 0 and "@@TONE ok hz=1000 ms=300 rate=22050" in out, "tone 1000 Hz after a beep")
        time.sleep(0.8)
        rc, out = tbx(pty, "tone", "2000", "300")
        check(rc == 0 and "@@TONE ok hz=2000 ms=300 rate=22050" in out, "tone 2000 Hz after a tone")
        time.sleep(0.8)
        rc, out = tbx(pty, "beep", "1")
        check(rc == 0, "beep 1 after a tone")
        time.sleep(0.5)
        rc, out = tbx(pty, "beep", "1")
        check(rc == 0, "beep 1 after a beep")
        time.sleep(0.5)
        rc, out = tbx(pty, "audio")
        f = fields(out, "@@AUDIO")
        check(f.get("state") == "drain" and f.get("amp") == "1" and f.get("dac") == "1" and
              f.get("underruns") == "0", "after the warm starts: warm silence, amplifier on")

        print("== a rate change from the warm phase halts and starts cold")
        rc, out = tbx(pty, "tone", "1000", "300", "--rate", "16000")
        check(rc == 0 and "rate=16000 setsr=16000" in out, "tone at 16000 Hz in the warm phase")
        time.sleep(1.0)
        rc, out = tbx(pty, "tone", "1000", "300")
        check(rc == 0 and "rate=22050 setsr=22050" in out, "tone at 22050 Hz again")
        time.sleep(1.0)

        print("== errors, pin, key click")
        rc, out = tbx(pty, "tone", "15000", "100")
        check(rc == 1 and "@@TONE err hz 15000 rate 22050" in out, "15 kHz at 22050 refused")
        got = raw(pty, ["@@TBX TONE 1000 100 22051", "@@TBX TONE 1000", "@@TBX VOLUME 101",
                        "@@TBX AUDIO PA 18", "@@TBX KEYCLICK 2", "@@TBX BEEP"])
        check(got == ["@@TONE err start rate 22051", "@@ERR args TONE", "@@ERR args VOLUME",
                      "@@ERR args AUDIO", "@@ERR args KEYCLICK", "@@ERR args BEEP"],
              f"error replies: {got}")
        time.sleep(2.2)
        rc, out = tbx(pty, "audio", "pa", "24")
        check(rc == 0 and fields(out, "@@AUDIO").get("pa") == "24", "amplifier pin 24")
        rc, out = tbx(pty, "audio", "pa", "17")
        check(rc == 0 and fields(out, "@@AUDIO").get("pa") == "17", "amplifier pin 17 again")
        rc, out = tbx(pty, "audio", "dump")
        check(rc == 0 and "@@AUDIO dump state=" in out, "register dump requested")
        rc, out = tbx(pty, "keyclick", "1")
        check(rc == 0 and "@@KEYCLICK ok 1" in out, "key click on")

        print("== line 0 never fires")
        raw(pty, ["@@SIM NOIRQ 1"], wait=0.2)
        marks["noirq"] = time.monotonic()
        rc, out = tbx(pty, "tone", "1000", "400")
        time.sleep(0.9)		# the sound is over (250 + 400 ms): the warm silence
        rc, out = tbx(pty, "audio")
        f = fields(out, "@@AUDIO")
        check(f.get("polled") == "1" and f.get("state") == "drain" and f.get("amp") == "1" and
              int(f.get("blocks", "0")) >= blocks_ms(WAKE_MS + 400, 22050) - 1,
              f"polled: {f.get('blocks')} blocks, ended (warm silence)")
        # polled, the model plays slower than real time (a block starts when the poll timer
        # sees the last one done): the warm phase is over after about 4 s
        time.sleep(3.2)
        rc, out = tbx(pty, "audio")
        f = fields(out, "@@AUDIO")
        check(f.get("polled") == "1" and f.get("state") == "hold" and f.get("amp") == "0",
              "polled: warm phase over, hold, amplifier off")
        raw(pty, ["@@SIM END"], wait=0.0)
        summary = sim.stdout.read()
        print("     " + summary.strip())
        s = fields(summary, "SIM")
        check(s.get("errors") == "0" and s.get("ev_drops") == "0" and s.get("refused") == "0",
              "model: no violation (amplifier without DMA, rate change mid block, close with "
              "the amplifier on), no event drop, no start while busy")
        check(s.get("volume") == "20" and s.get("keyclick") == "1",
              "settings got volume 20 and key click 1")
        fo = [fields(ln, "FXOFF") for ln in summary.splitlines() if ln.startswith("FXOFF")]
        check(len(fo) == 3 and fo[0].get("quiet") == "0" and 400 <= int(fo[0]["ms"]) <= 1400 and
              fo[0].get("busy") == "0",
              f"unit off: waits for the effect, bounded (no longer than 1.33 s): {fo[:1]}")
        check(len(fo) == 3 and fo[1].get("quiet") == "1" and int(fo[1]["ms"]) < 100,
              f"unit off during an alarm: no effect, no wait: {fo[1:2]}")
        check(len(fo) == 3 and fo[2].get("quiet") == "0" and int(fo[2]["ms"]) < 100,
              f"unit off with the key click off: no effect, no wait: {fo[2:3]}")
    finally:
        if sim.poll() is None:
            sim.kill()

    print("== the played stream and the order of events")
    blocks = read_blocks()
    ev = read_events()
    EV_ALL[:] = ev
    sts = streams(blocks, ev)
    check(len(sts) >= 14, f"{len(blocks)} blocks in {len(sts)} streams (one per cold start)")
    gain = gain_q15(20)
    amp = TONE_AMP * gain >> 15
    # every stream after the first starts cold: the DMA was stopped in between
    for k in range(1, len(sts)):
        stops = [t for t, w in ev if w == "dma_stop" and sts[k - 1]["on"] < t < sts[k]["dma_start"]]
        if not stops:
            check(False, f"stream {k}: DMA stopped before the cold start")
            break
    else:
        check(True, f"all {len(sts) - 1} later streams started cold: the DMA was stopped before each")
    # 1: the first tone: cold start, warm phase, amplifier off, DAC close
    st = stream_of(sts, ev, "TONE 1000 1000")
    r = st["blocks"]
    analyse(r, 1000, amp, "tone 1000 Hz 22050", lead_min_ms=WAKE_MS, out_min_ms=WARM_MS)
    opens = [t for t, w in ev if w == "dac_open" and t < st["dma_start"]]	# the boot's first, then the tone's
    rates = [(t, w) for t, w in ev if w.startswith("dac_rate")]
    check(len(opens) == 2 and rates and opens[-1] < rates[0][0] < st["dma_start"],
          "DAC open, then the rate, then the first DMA start")
    check("r28 0b7cf424 r2c_lo 05ee idx 0 src 0" in rates[0][1],
          "22050 Hz: 0x400028 = 0x0b7cf424, 0x40002c[15:0] = 0x05ee (num 62500, den 2940)")
    order_cold(st, "tone 1000 Hz 22050", True)
    loud = [b for b in r if not is_silence(b[3])]
    check(st["off"] is not None and st["off"] - loud[-1][0] >= WARM_MS * 1000,
          f"tone 1000 Hz 22050: amplifier off {(st['off'] - loud[-1][0]) / 1e6:.2f} s after the "
          f"last sound block (warm silence {WARM_MS} ms first)")
    closes = [t for t, w in ev if w == "dac_close" and st["off"] and t > st["off"]]	# not the boot's
    d = closes[0] - st["off"] if closes and st["off"] else 0
    check(closes and HOLD_MS * 1000 <= d < (HOLD_MS + 300) * 1000,
          f"DAC closed {d / 1e6:.2f} s after the amplifier went off (AUDIO_HOLD_MS {HOLD_MS} ms)")
    # 2..7: the sweep: every rate change halts and starts cold
    prev = st
    for rate in (8000, 11025, 16000, 32000, 44100, 48000):
        st = stream_of(sts, ev, f"TONE 1000 300 {rate}")
        r = st["blocks"]
        check({b[1] for b in r} == {rate}, f"sweep {rate}: all {len(r)} blocks played at {rate} Hz")
        analyse(r, 1000, amp, f"tone 1000 Hz {rate}", lead_min_ms=WAKE_MS, out_min_ms=250)
        order_cold(st, f"tone 1000 Hz {rate}", False)
        if prev is not st:
            check(prev["off"] is not None and prev["off"] < st["dma_start"],
                  f"sweep {rate}: the old stream halted (amplifier off) before the new DMA start")
        prev = st
    check(sorted({int(w.split()[1]) for t, w in rates}) ==
          [8000, 11025, 16000, 22050, 32000, 44100, 48000], "every rate programmed")
    # beeps in a row: one stream, the first starts cold, the others warm
    st = stream_of(sts, ev, "BEEP 0")
    cmds = sound_cmds(ev, st)
    check([c[1] for c in cmds][:8] == [f"BEEP {i}" for i in range(8)],
          "beeps 0..7 in one stream, one amplifier on")
    order_cold(st, "beeps in a row", False)
    # each beep cuts the one before about 110 ms in, while that is still in the lead in or
    # playing: a warm start sounds at once, a cold one would not make a sound in 250 ms
    for k in range(1, 7):
        t, text = cmds[k]
        n_loud = sum(1 for b in st["blocks"] if t <= b[0] < cmds[k + 1][0] and not is_silence(b[3]))
        check(n_loud >= 10, f"{text} (number {k}) took over at once: {n_loud} blocks of sound in "
              f"the {(cmds[k + 1][0] - t) / 1000:.0f} ms before the next one")
    # underrun run: a long silence in the middle, DMA never stopped
    st = stream_of(sts, ev, "TONE 1000 1500 48000")
    r = st["blocks"]
    loud = [i for i, b in enumerate(r) if not is_silence(b[3])]
    check(loud and loud[0] >= blocks_ms(WAKE_MS, 48000),
          f"underrun: {loud[0] if loud else -1} blocks of lead in (>= {blocks_ms(WAKE_MS, 48000)})")
    gaps = [r[i][0] - r[i - 1][0] for i in range(1, len(r))]
    mid = [is_silence(b[3]) for b in r[loud[0]:loud[-1]]] if loud else []
    check(max(gaps) < 15000, f"underrun: DMA kept running (largest gap {max(gaps) / 1000:.1f} ms)")
    check(sum(mid) >= 50, f"underrun: {sum(mid)} silence blocks in the middle of the tone")
    # stop: after "cmd @@TBX AUDIO STOP" at most the block in flight and one faded block
    stop_t = [t for t, w in ev if w == "cmd @@TBX AUDIO STOP"]
    if stop_t:
        st = stream_of(sts, ev, "TONE 700 5000")
        order_cold(st, "stopped tone", False)
        after = [b for b in blocks if stop_t[0] < b[0] < stop_t[0] + 150000]
        loud = [i for i, b in enumerate(after) if not is_silence(b[3])]
        check(loud and max(loud) <= 2 and max(abs(x) for x in after[max(loud)][3][-8:]) <= amp // 16,
              f"stop: {len(loud)} blocks of tone after the command, the last faded to "
              f"{max(abs(x) for x in after[max(loud)][3][-8:]) if loud else 0}")
        d = st["off"] - stop_t[0] if st["off"] else 0
        check(WARM_MS * 1000 - 50000 <= d < (WARM_MS + 300) * 1000,
              f"stop: amplifier off {d / 1000:.0f} ms after the command (warm silence "
              f"{WARM_MS} ms first, not at once)")
        tail = [b for b in st["blocks"] if b[0] > stop_t[0] + 150000]
        check(tail and all(is_silence(b[3]) for b in tail),
              f"stop: {len(tail)} blocks of silence after the fade")
    # warm starts: one stream from the tone 500 (cold) to the rate change
    st = stream_of(sts, ev, "TONE 500 3000")
    cmds = sound_cmds(ev, st)
    want = ["TONE 500 3000", "BEEP 1", "TONE 1000 300", "TONE 2000 300", "BEEP 1", "BEEP 1"]
    check([c[1] for c in cmds][:6] == want and len(cmds) == 7,
          f"warm stream: {[c[1] for c in cmds]} in one stream with one amplifier on")
    r = st["blocks"]
    order_cold(st, "warm stream", False)
    gaps = [r[i][0] - r[i - 1][0] for i in range(1, len(r))]
    check(max(gaps) < 15000 and {b[1] for b in r} == {22050},
          f"warm stream: DMA never stopped (largest gap {max(gaps) / 1000:.1f} ms), all at 22050 Hz")
    check(sum(1 for t, w in ev if w.startswith("amp ") and w.endswith(" 1") and
              cmds[0][0] <= t <= st["off"]) == 1, "warm stream: the amplifier was switched on once")
    first = first_loud(r, cmds[0][0])
    check(first[0] - cmds[0][0] >= WAKE_MS * 1000,
          f"warm stream: the first (cold) sound after {(first[0] - cmds[0][0]) / 1000:.0f} ms "
          f"(>= {WAKE_MS} ms lead in)")
    for k in range(1, 6):
        (t, text), t_next = cmds[k], cmds[k + 1][0]
        sl = [b for b in r if t <= b[0] < t_next]
        b = first_loud(sl, t)
        # the tail of a sound this one cut ends within 2 blocks: from 20 ms on it is the new one
        n_new = sum(1 for x in sl if t + 20000 <= x[0] < t + 100000 and not is_silence(x[3]))
        check(b is not None and b[0] - t < 60000 and n_new >= 8,
              f"warm start {text}: sounds {(b[0] - t) / 1000 if b else -1:.1f} ms after its "
              f"command, {n_new} blocks of it within 100 ms (cold would take >= {WAKE_MS} ms)")
        if text.startswith("TONE"):
            hz = int(text.split()[1])
            analyse(sl, hz, amp, f"warm start {text}", lead_max_ms=50, out_min_ms=300)
    # the rate change from the warm phase: halts (amplifier off, DMA stop) and starts cold
    st2 = stream_of(sts, ev, "TONE 1000 300 16000", 1)
    check(st["off"] is not None and st["off"] - cmds[-1][0] < 5000 and
          st["off"] < st2["dma_start"],
          "rate change: the warm stream halted at once (amplifier off), then a new DMA start")
    r = st2["blocks"]
    check({b[1] for b in r} == {16000}, f"rate change: all {len(r)} blocks at 16000 Hz")
    analyse(r, 1000, amp, "tone 1000 Hz 16000 after the warm phase", lead_min_ms=WAKE_MS,
            out_min_ms=250)
    order_cold(st2, "tone 1000 Hz 16000 after the warm phase", False)
    st3 = stream_of(sts, ev, "TONE 1000 300", 1)
    analyse(st3["blocks"], 1000, amp, "tone 1000 Hz 22050 after 16000", lead_min_ms=WAKE_MS,
            out_min_ms=250)
    order_cold(st3, "tone 1000 Hz 22050 after 16000", False)
    # line 0 never fires: polled, same order, ended by itself
    st = stream_of(sts, ev, "TONE 1000 400")
    analyse(st["blocks"], 1000, amp, "polled tone 1000 Hz 22050", lead_min_ms=WAKE_MS,
            out_min_ms=WARM_MS)
    order_cold(st, "polled tone", True)
    # the model's own violation counter covers amplifier / DMA order for every run
    on = sum(1 for t, w in ev if w.startswith("amp ") and w.endswith(" 1"))
    off = sum(1 for t, w in ev if w.startswith("amp ") and w.endswith(" 0"))
    check(off == on + 1, f"amplifier switched on {on} and off {off} times (one more off: the boot's)")
    # the boot: the amplifier pin driven low, then the DAC's first power up and its close by the
    # hold, the amplifier never on in between (its click unheard)
    opens = [t for t, w in ev if w == "dac_open"]
    closes = [t for t, w in ev if w == "dac_close"]
    boot_off = [t for t, w in ev if w.startswith("amp ") and w.endswith(" 0") and opens and t <= opens[0]]
    boot_on = [t for t, w in ev if w.startswith("amp ") and w.endswith(" 1") and opens and closes and
               opens[0] <= t <= closes[0]]
    dma_boot = [t for t, w in ev if w.startswith("dma_run") and opens and closes and opens[0] <= t <= closes[0]]
    check(bool(opens) and bool(closes) and len(boot_off) == 1 and not boot_on and not dma_boot and
          closes[0] - opens[0] >= HOLD_MS * 1000 * 0.9,
          f"boot: amplifier off, the DAC's first power up, closed {(closes[0] - opens[0]) / 1000 if opens and closes else 0:.0f} ms later, "
          f"no amplifier on and no DMA in between ({len(boot_off)} off before, {len(boot_on)} on, {len(dma_boot)} DMA)")
    noirq = [t for t, w in ev if w == "noirq 1"]
    irq_off = [t for t, w in ev if w == "irq 0" and noirq and t > noirq[0]]
    check(bool(irq_off), "line 0 masked once the player noticed the missing IRQ")

    if failures:
        print(f"check_audio: {failures} check(s) FAILED")
        sys.exit(1)
    print("check_audio: the player, its order and timing, and tools/tbx.py audio commands work "
          "against the model")


if __name__ == "__main__":
    main()
