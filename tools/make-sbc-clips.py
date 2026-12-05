#!/usr/bin/env -S uv run --script
# /// script
# requires-python = ">=3.10"
# dependencies = []
# ///
"""Make the canned SBC clips of Bluetooth stage 3 (firmware/README.md
"Bluetooth stage 3"): firmware/app/sbc/*.sbc, linked into the image by
firmware/app/sbcclips.S.

Every clip is one period of a synthesized, periodic stereo signal (no
recorded material), encoded with ffmpeg's SBC encoder (8 subbands, 16
blocks, loudness allocation; the bitpool follows from the bit rate, so the
bit rate is searched for the wanted bitpool). The signal is encoded over
four periods and the frames of the second period are kept; they must equal
the frames of the third period byte for byte, which proves the encoder was
in its steady state: played in a loop, the clip continues seamlessly (the
decoder's filter state at the end of the clip is the one its first frame
expects).

ffmpeg codes two channels as plain stereo from 180 to 420 kbit/s and as
joint stereo outside that range (where it joins subbands whose mid and
side code cheaper). Joint stereo at the A2DP bitpools 32 to 53 (what
phones send) is therefore made from stereo frames ("joint0"): the mode
field becomes joint stereo, an all zero join byte is inserted after the
header and the CRC is recomputed. Joint stereo with no joined subband
codes the same samples with the same bit allocation, so it is a valid
joint stereo frame. A clip with real joined subbands ("joint") is encoded
below 180 kbit/s (bitpool 26).

Needs ffmpeg with the sbc encoder (divoom-fw container: ffmpeg-free).
Usage: make-sbc-clips.py [outdir]   (default firmware/app/sbc)
"""
import math
import struct
import subprocess
import sys
import tempfile
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
OUT = Path(sys.argv[1]) if len(sys.argv) > 1 else ROOT / "firmware" / "app" / "sbc"
SAMPLES = 128  # per frame: 16 blocks x 8 subbands

RATE_CODE = {16000: 0, 32000: 1, 44100: 2, 48000: 3}
MODES = ("mono", "dual", "stereo", "joint")


def crc8(data_bits):
    """SBC CRC: x^8 + x^4 + x^3 + x^2 + 1, initial value 0x0F, over a bit list."""
    crc = 0x0F
    for b in data_bits:
        top = (crc >> 7) & 1
        crc = (crc << 1) & 0xFF
        if top ^ b:
            crc ^= 0x1D
    return crc


def bits_of(data, nbits):
    return [(data[i >> 3] >> (7 - (i & 7))) & 1 for i in range(nbits)]


def header(f):
    rate = (16000, 32000, 44100, 48000)[f[1] >> 6]
    blocks = 4 * (((f[1] >> 4) & 3) + 1)
    mode = MODES[(f[1] >> 2) & 3]
    subbands = 8 if f[1] & 1 else 4
    bitpool = f[2]
    ch = 1 if mode == "mono" else 2
    n = 4 + 4 * subbands * ch // 8
    if mode in ("mono", "dual"):
        n += (blocks * ch * bitpool + 7) // 8
    elif mode == "stereo":
        n += (blocks * bitpool + 7) // 8
    else:
        n += (subbands + blocks * bitpool + 7) // 8
    return {"rate": rate, "blocks": blocks, "mode": mode, "subbands": subbands,
            "bitpool": bitpool, "channels": ch, "len": n}


def crc_of(frame, h):
    """CRC over bytes 1, 2 and the join bits plus scale factors after byte 3."""
    nbits = 4 * h["subbands"] * h["channels"] + (h["subbands"] if h["mode"] == "joint" else 0)
    return crc8(bits_of(frame[1:3], 16) + bits_of(frame[4:], nbits))


def split(data):
    frames, p = [], 0
    while p < len(data):
        assert data[p] == 0x9C, f"no sync word at {p}"
        h = header(data[p:p + 4])
        frames.append(data[p:p + h["len"]])
        p += h["len"]
    return frames


def to_joint0(frame):
    """Stereo frame -> joint stereo frame with no joined subband."""
    h = header(frame)
    assert h["mode"] == "stereo" and h["subbands"] == 8
    out = bytearray(frame[:4]) + b"\0" + frame[4:]
    out[1] = (out[1] & ~0x0C) | (MODES.index("joint") << 2)
    hh = header(out)
    out[3] = crc_of(out, hh)
    assert len(out) == hh["len"]
    return bytes(out)


def note(t, f, amp):
    """A plucked note: fundamental and two harmonics, 5 ms attack, decay."""
    if t < 0:
        return 0.0
    env = min(1.0, t / 0.005) * math.exp(-t * 6.0)
    w = 2 * math.pi * f * t
    return amp * env * (math.sin(w) + 0.35 * math.sin(2 * w) + 0.15 * math.sin(3 * w))


def arpeggio(rate, n):
    """Four notes per period in each channel (A major: A4 C#5 E5 A5 rising
    on the left, falling on the right), each note faded to 0 before the next
    starts, so the signal is periodic with n samples."""
    seg = n // 4
    up = (440.0, 554.37, 659.26, 880.0)
    fade = int(rate * 0.004)
    out = []
    for i in range(n):
        k, j = divmod(i, seg)
        g = min(1.0, (seg - j) / fade)  # 4 ms fade out at the end of each note
        t = j / rate
        out.append((note(t, up[k], 0.22) * g, note(t, up[3 - k], 0.22) * g))
    return out


def tones(rate, n, left, right):
    """Steady sines on whole cycles per period: periodic with n samples."""
    out = []
    for i in range(n):
        l = sum(a * math.sin(2 * math.pi * k * i / n) for k, a in left)
        r = sum(a * math.sin(2 * math.pi * k * i / n) for k, a in right)
        out.append((l, r))
    return out


# name, rate, frames per period, bitpool, mode (joint0, stereo, joint),
# signal(rate, samples). The first clip is the one SBCPLAY plays.
CLIPS = [
    ("a441j53", 44100, 320, 53, "joint0", arpeggio),
    ("t480j53", 48000, 32, 53, "joint0",
     lambda r, n: tones(r, n, [(38, 0.30), (56, 0.15)], [(28, 0.30), (75, 0.15)])),
    ("t441s32", 44100, 32, 32, "stereo",
     lambda r, n: tones(r, n, [(41, 0.30), (61, 0.15)], [(31, 0.30), (82, 0.15)])),
    ("t441j26", 44100, 32, 26, "joint",
     lambda r, n: tones(r, n, [(41, 0.30), (123, 0.10)], [(41, 0.28), (123, 0.12)])),
]


def encode(pcm, rate, br, tmp):
    raw = Path(tmp) / "in.s16"
    sbc = Path(tmp) / "out.sbc"
    raw.write_bytes(b"".join(struct.pack("<hh", *(max(-32768, min(32767, round(v * 32767)))
                                                  for v in s)) for s in pcm))
    subprocess.run(["ffmpeg", "-loglevel", "error", "-y", "-f", "s16le", "-ar", str(rate),
                    "-ac", "2", "-i", str(raw), "-c:a", "sbc", "-b:a", str(br), str(sbc)],
                   check=True)
    return sbc.read_bytes()


def make(name, rate, period, bitpool, mode, signal, tmp):
    n = period * SAMPLES
    one = signal(rate, n)
    pcm = one * 4
    coded = "joint" if mode == "joint" else "stereo"
    flen = 4 + 8 + ((8 if coded == "joint" else 0) + 16 * bitpool + 7) // 8
    est = flen * 8 * rate // SAMPLES
    for d in sorted(range(-6000, 6001, 250), key=abs):
        data = encode(pcm, rate, est + d, tmp)
        h = header(data[:4])
        if h["bitpool"] == bitpool and h["mode"] == coded:
            break
    else:
        raise SystemExit(f"{name}: no bit rate gives {coded} bitpool {bitpool}")
    frames = split(data)
    for f in frames:
        hh = header(f)
        assert (hh["rate"], hh["blocks"], hh["subbands"], hh["mode"], hh["bitpool"]) == \
            (rate, 16, 8, coded, bitpool), f"{name}: unexpected frame {hh}"
        assert crc_of(f, hh) == f[3], f"{name}: ffmpeg frame CRC differs from crc8()"
    assert len(frames) >= 3 * period, f"{name}: only {len(frames)} frames"
    clip, nxt = frames[period:2 * period], frames[2 * period:3 * period]
    assert clip == nxt, f"{name}: the encoder is not periodic: no seamless loop"
    joined = sum(1 for f in clip if coded == "joint" and f[4])
    if mode == "joint":
        assert joined, f"{name}: no frame joins a subband"
    if mode == "joint0":
        clip = [to_joint0(f) for f in clip]
    out = b"".join(clip)
    OUT.mkdir(parents=True, exist_ok=True)
    (OUT / f"{name}.sbc").write_bytes(out)
    h = header(clip[0])
    print(f"{name}.sbc: {rate} Hz, {h['mode']}, bitpool {bitpool}, {period} frames of "
          f"{h['len']} bytes = {len(out)} bytes, {period * SAMPLES / rate * 1000:.1f} ms "
          f"(ffmpeg bit rate {est + d}{f', {joined} frames join subbands' if joined else ''})")
    return len(out)


def main():
    total = 0
    with tempfile.TemporaryDirectory() as tmp:
        for c in CLIPS:
            total += make(*c, tmp)
    print(f"total {total} bytes (budget 65536)")
    assert total <= 65536


if __name__ == "__main__":
    main()
