#!/usr/bin/env -S uv run --script
# /// script
# requires-python = ">=3.10"
# dependencies = []
# ///
"""Our SBC decoder (drivers/sbcdec.c on the vendored Bluedroid decoder,
built for the host as build/host_sbc) against ffmpeg's SBC decoder.

Streams (8 subbands, 16 blocks, loudness allocation, about 2 s of a
synthesized signal: a 440 Hz tone with two harmonics and a quiet 3 kHz
tone on the left, low passed noise and a 1 kHz tone on the right, so the
channels differ; made here, fixed seed), each at 44.1 and 48 kHz:
  * stereo, bitpool 32 and 53 (ffmpeg codes 180..420 kbit/s as stereo)
  * joint stereo, bitpool 32 and 53, made from those frames with an all
    zero join byte (tools/make-sbc-clips.py: what phones send, framing
    and allocation of joint stereo)
  * joint stereo with joined subbands, bitpool 26 (ffmpeg below 180 kbit/s)
  * mono, bitpool 32
plus the four canned clips of the image (app/sbc/*.sbc).

Each stream is decoded by `host_sbc decode` (always two channels, mono
copied to both) and by ffmpeg (-f s16le, its own channel count: its mono to
stereo would mix the channel in at -3 dB); for mono our two channels must
be equal and the left one is compared. Both decode in fixed point with
their own rounding, so the comparison is not sample exact; the thresholds
are: the same number of samples and no time offset, a largest difference
of at most MAX_LSB, an RMS difference of at most RMS_LSB, and an SNR of at
least SNR_DB against ffmpeg's output. Skipped with a message if ffmpeg (or
its sbc encoder) is missing.

Usage: check_sbc.py   (after building build/host_sbc)
"""
import array
import importlib.util
import math
import shutil
import subprocess
import sys
import tempfile
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
BUILD = ROOT / "firmware" / "build"
HOST = BUILD / "host_sbc"
CLIPS = ROOT / "firmware" / "app" / "sbc"
MAX_LSB = 8
RMS_LSB = 2.0
SNR_DB = 60.0

spec = importlib.util.spec_from_file_location("clips", ROOT / "tools" / "make-sbc-clips.py")
clips = importlib.util.module_from_spec(spec)
spec.loader.exec_module(clips)


def ffmpeg(*args):
    subprocess.run(["ffmpeg", "-loglevel", "error", "-y", *args], check=True)


def source(rate, path):
    """2 s: left a 440 Hz tone with two harmonics and a quiet 3 kHz tone,
    right low passed noise (fixed seed) and a 1 kHz tone."""
    out = array.array("h")
    x = 12345
    lp = 0.0
    for i in range(2 * rate):
        t = i / rate
        w = 2 * math.pi * 440 * t
        left = 0.45 * math.sin(w) + 0.15 * math.sin(2 * w) + 0.08 * math.sin(3 * w) + \
            0.05 * math.sin(2 * math.pi * 3000 * t)
        x = (x * 1103515245 + 12345) & 0x7FFFFFFF
        lp += 0.2 * ((x / 0x3FFFFFFF - 1.0) - lp)
        right = 0.6 * lp + 0.2 * math.sin(2 * math.pi * 1000 * t)
        out.append(max(-32768, min(32767, round(left * 32767))))
        out.append(max(-32768, min(32767, round(right * 32767))))
    path.write_bytes(out.tobytes())


def encode(raw, rate, ch, bitpool, mode, out):
    """ffmpeg SBC at the bit rate that gives bitpool in mode (stereo, joint
    or mono)."""
    hdr_len = 4 + 4 * 8 * ch // 8
    bits = 16 * bitpool * (1 if mode == "mono" else 1) + (8 if mode == "joint" else 0)
    est = (hdr_len + (bits + 7) // 8) * 8 * rate // 128
    for d in sorted(range(-8000, 8001, 250), key=abs):
        ffmpeg("-f", "s16le", "-ar", str(rate), "-ac", "2", "-i", str(raw), "-ac", str(ch),
               "-c:a", "sbc", "-b:a", str(est + d), str(out))
        data = out.read_bytes()
        h = clips.header(data[:4])
        if h["bitpool"] == bitpool and h["mode"] == mode and h["subbands"] == 8 and \
                h["blocks"] == 16:
            return data
    raise SystemExit(f"no bit rate gives {mode} bitpool {bitpool} at {rate} Hz")


def compare(name, sbc_path, tmp):
    ours, ref = tmp / "ours.s16", tmp / "ref.s16"
    r = subprocess.run([str(HOST), "decode", str(sbc_path), str(ours)], capture_output=True,
                       text=True)
    if r.returncode:
        print(f"FAIL {name}: host_sbc decode: {r.stdout}{r.stderr}")
        return False
    mono = clips.header(sbc_path.read_bytes()[:4])["mode"] == "mono"
    # mono: ffmpeg's own output (its -ac 2 would mix the channel in at -3 dB);
    # ours must have L = R, and L is compared
    ffmpeg("-f", "sbc", "-i", str(sbc_path), "-f", "s16le", "-ac", "1" if mono else "2",
           str(ref))
    a = array.array("h", ours.read_bytes())
    b = array.array("h", ref.read_bytes())
    if mono:
        if a[0::2] != a[1::2]:
            print(f"FAIL {name}: mono decoded with L != R")
            return False
        a = a[0::2]
    if len(a) != len(b) or not a:
        print(f"FAIL {name}: {len(a)} samples, ffmpeg {len(b)}")
        return False
    mx = err = sig = 0
    for x, y in zip(a, b):
        d = x - y
        if d < 0:
            d = -d
        if d > mx:
            mx = d
        err += d * d
        sig += y * y
    rms = math.sqrt(err / len(a))
    snr = 10 * math.log10(sig / err) if err else float("inf")
    ok = mx <= MAX_LSB and rms <= RMS_LSB and snr >= SNR_DB
    print(f"{'ok  ' if ok else 'FAIL'} {name}: {len(a)} samples, largest difference {mx} "
          f"LSB, RMS {rms:.2f} LSB, SNR {snr:.1f} dB")
    return ok, mx, rms, snr, len(a)


def main():
    if not shutil.which("ffmpeg"):
        print("check_sbc: ffmpeg not installed, comparison SKIPPED "
              "(divoom-fw: sudo dnf install -y ffmpeg-free)")
        return 0
    enc = subprocess.run(["ffmpeg", "-hide_banner", "-encoders"], capture_output=True, text=True)
    if " sbc " not in enc.stdout:
        print("check_sbc: ffmpeg has no sbc encoder, comparison SKIPPED")
        return 0
    results = []
    with tempfile.TemporaryDirectory() as t:
        tmp = Path(t)
        for rate in (44100, 48000):
            raw = tmp / f"src{rate}.s16"
            source(rate, raw)
            for bp in (32, 53):
                st = encode(raw, rate, 2, bp, "stereo", tmp / "st.sbc")
                p = tmp / f"s{rate}_{bp}.sbc"
                p.write_bytes(st)
                results.append(compare(f"{rate} Hz stereo bitpool {bp}", p, tmp))
                jp = tmp / f"j{rate}_{bp}.sbc"
                jp.write_bytes(b"".join(clips.to_joint0(f) for f in clips.split(st)))
                results.append(compare(f"{rate} Hz joint stereo bitpool {bp} (no joined "
                                       "subband)", jp, tmp))
            jn = tmp / f"jn{rate}.sbc"
            data = encode(raw, rate, 2, 26 if rate == 44100 else 22, "joint", jn)
            joined = sum(1 for f in clips.split(data) if f[4])
            results.append(compare(f"{rate} Hz joint stereo bitpool {data[2]} ({joined} of "
                                   f"{len(clips.split(data))} frames join subbands)", jn, tmp))
            mp = tmp / f"m{rate}.sbc"
            encode(raw, rate, 1, 32, "mono", mp)
            results.append(compare(f"{rate} Hz mono bitpool 32", mp, tmp))
        for f in sorted(CLIPS.glob("*.sbc")):
            results.append(compare(f"clip {f.name}", f, tmp))
    bad = [r for r in results if not r or not r[0]]
    good = [r for r in results if r and r[0]]
    if good:
        print(f"{len(good)} streams, {sum(r[4] for r in good)} samples: largest difference "
              f"{max(r[1] for r in good)} LSB, worst RMS {max(r[2] for r in good):.2f} LSB, "
              f"worst SNR {min(r[3] for r in good):.1f} dB (thresholds {MAX_LSB} LSB, "
              f"{RMS_LSB} LSB, {SNR_DB} dB)")
    if bad:
        print(f"check_sbc: {len(bad)} stream(s) FAILED")
        return 1
    print("check_sbc: all streams within the thresholds")
    return 0


if __name__ == "__main__":
    sys.exit(main())
