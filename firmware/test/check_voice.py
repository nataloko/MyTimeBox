#!/usr/bin/env -S uv run --script
# /// script
# requires-python = ">=3.10"
# dependencies = ["numpy"]
# ///
"""Compare the firmware's decode of the 52 VOICE prompts with ffmpeg.

build/host_voice (test/host_voice.c) decodes every prompt through the
firmware's own path (app/voice.c, drivers/mp3src.c, the Helix decoder,
platform/flash.c on a simulated flash loaded with the golden dump) into
build/voice-pcm/NN.s16 and writes build/voice-pcm/summary.txt. This
script, independently of the C code:

  1. reads the VOICE file from the golden dump (file table at 0x6000, the
     52 entry index), checks each entry against analysis/audio/voice/NN.mp3
     when that exists (else writes build/voice-mp3/NN.mp3 from the dump;
     tools/extract-voice.py makes the same files);
  2. walks each entry's frame chain (as tools/extract-voice.py): the bytes
     before the first frame and the frame count, which must equal the
     firmware's lead and its decoded frames (silence frames for the bit
     reservoir underflows included), so the junk lead prompts decode
     completely;
  3. decodes each entry with ffmpeg (-f s16le -ac 1 -ar 22050) and aligns
     the two: ffmpeg drops the LAME / Xing "Info" frame (576 samples) and
     the encoder plus decoder delay it assumes for such files (576 + 529),
     1681 samples in all, and nothing for a file without that frame. The
     offset is measured by cross correlation and must be that expected
     value; after it, both have the same number of samples;
  4. requires per prompt SNR >= 60 dB (signal = the ffmpeg decode, noise =
     the difference) and a largest sample difference <= 4 (16 bit). The
     two decoders differ in arithmetic (Helix 32 bit fixed point, ffmpeg
     floating point), so a few LSB are expected.

Skips with a message (exit 0) when ffmpeg is not installed.

Usage: check_voice.py [golden dump]   (default: TIMEBOX_DUMP, else the one
dumps/timebox-*-golden.bin)
"""
import os
import shutil
import struct
import subprocess
import sys
from pathlib import Path

import numpy as np

ROOT = Path(__file__).resolve().parents[2]


def find_dump():
    """the stock flash dump: TIMEBOX_DUMP if set, else the one dumps/timebox-*-golden.bin
    (the name tools/dump-flash.sh gives it); a path that does not exist when there is none"""
    if os.environ.get("TIMEBOX_DUMP"):
        return Path(os.environ["TIMEBOX_DUMP"])
    found = sorted((ROOT / "dumps").glob("timebox-*-golden.bin"))
    return found[0] if len(found) == 1 else ROOT / "dumps" / "timebox-*-golden.bin"


GOLDEN = Path(sys.argv[1]) if len(sys.argv) > 1 else find_dump()
PCM = ROOT / "firmware" / "build" / "voice-pcm"
MP3_OUT = ROOT / "firmware" / "build" / "voice-mp3"
EXTRACTED = ROOT / "analysis" / "audio" / "voice"
SNR_MIN = 60.0
MAXERR = 4
INFO_SKIP = 576 + 576 + 529     # Info frame, encoder delay, decoder delay

BR = {1: [0, 32, 40, 48, 56, 64, 80, 96, 112, 128, 160, 192, 224, 256, 320],
      2: [0, 8, 16, 24, 32, 40, 48, 56, 64, 80, 96, 112, 128, 144, 160]}
SR = {3: [44100, 48000, 32000], 2: [22050, 24000, 16000], 0: [11025, 12000, 8000]}

failures = 0


def check(cond, msg):
    global failures
    print(("ok   " if cond else "FAIL ") + msg, flush=True)
    if not cond:
        failures += 1


def frame(d, i):
    """(size, samples) of a Layer III frame at i, or None."""
    if i + 4 > len(d):
        return None
    h = int.from_bytes(d[i:i + 4], "big")
    if (h >> 21) & 0x7FF != 0x7FF:
        return None
    ver, lay, bri, sri, pad = (h >> 19) & 3, (h >> 17) & 3, (h >> 12) & 15, (h >> 10) & 3, (h >> 9) & 1
    if ver == 1 or lay != 1 or bri in (0, 15) or sri == 3:
        return None
    br = BR[1 if ver == 3 else 2][bri]
    sr = SR[ver][sri]
    return (144 if ver == 3 else 72) * br * 1000 // sr + pad, 1152 if ver == 3 else 576


def walk(d):
    """Lead bytes (first 3 frame chain), frames, Info frame first."""
    for lead in range(min(len(d), 4096)):
        f = frame(d, lead)
        if f and frame(d, lead + f[0]) and frame(d, lead + f[0] + frame(d, lead + f[0])[0]):
            break
    else:
        return None
    i, n = lead, 0
    first = d[lead:lead + frame(d, lead)[0]]
    while i < len(d) and frame(d, i) and i + frame(d, i)[0] <= len(d):
        i += frame(d, i)[0]
        n += 1
    return lead, n, b"Info" in first[:64] or b"Xing" in first[:64]


def voice_entries(img):
    for k in range(img[0x6000]):
        e = 0x6000 + 4 + 32 * k
        name = img[e + 2:e + 8].split(b"\0")[0].decode("ascii", "replace")
        if name == "VOICE":
            base, used = struct.unpack_from("<II", img, e + 12)
            break
    else:
        raise SystemExit("FAIL no VOICE in the file table")
    out = []
    for k in range(52):
        off, size = struct.unpack_from("<II", img, base + 8 * k)
        out.append(img[base + off:base + off + size])
    return base, out


def summary():
    rows = {}
    for line in (PCM / "summary.txt").read_text().splitlines():
        n, *kv = line.split()
        rows[int(n)] = {k: v for k, _, v in (w.partition("=") for w in kv)}
    return rows


def ffmpeg_pcm(path):
    r = subprocess.run(["ffmpeg", "-v", "error", "-i", str(path), "-f", "s16le", "-ac", "1",
                        "-ar", "22050", "-"], capture_output=True, check=True)
    return np.frombuffer(r.stdout, dtype="<i2").astype(np.int64)


def best_lag(ours, ref, span=4000):
    n = min(len(ref), 200000)
    a = ours[:n + span].astype(np.float64)
    b = ref[:n].astype(np.float64)
    size = 1 << int(np.ceil(np.log2(len(a) + len(b))))
    c = np.fft.irfft(np.fft.rfft(a, size) * np.conj(np.fft.rfft(b, size)), size)
    return int(np.argmax(c[:span + 1]))


def main():
    if not shutil.which("ffmpeg"):
        print("SKIP check_voice.py: ffmpeg is not installed (in the divoom-fw container: "
              "sudo dnf install -y ffmpeg-free); the 52 prompt comparison did not run")
        return 0
    if not GOLDEN.is_file():
        print(f"FAIL no stock flash dump ({GOLDEN}): set TIMEBOX_DUMP to it, or keep exactly one "
              f"dump made by tools/dump-flash.sh in dumps/")
        return 1
    img = GOLDEN.read_bytes()
    base, entries = voice_entries(img)
    rows = summary()
    MP3_OUT.mkdir(parents=True, exist_ok=True)
    print(f"VOICE at {base:#x}; ffmpeg: {subprocess.run(['ffmpeg', '-version'], capture_output=True, text=True).stdout.split(chr(10))[0]}")
    print(" id   bytes lead frames err   ours samples  ffmpeg  diff  lag  SNR dB  maxerr")
    worst_snr, worst_err, total = 1e9, 0, 0
    for k, data in enumerate(entries):
        src = EXTRACTED / f"{k:02d}.mp3"
        if src.exists():
            check(src.read_bytes() == data, f"{k:02d}: analysis/audio/voice/{k:02d}.mp3 equals the dump")
        else:
            src = MP3_OUT / f"{k:02d}.mp3"
            src.write_bytes(data)
        w = walk(data)
        r = rows.get(k)
        if w is None or r is None:
            check(False, f"{k:02d}: frame walk {w}, summary row {r}")
            continue
        lead, nframes, info = w
        frames, errors = int(r["frames"]), int(r["errors"])
        check(int(r["lead"]) == lead and frames + errors == nframes and r["end"] == "end-of-data",
              f"{k:02d}: lead {r['lead']} (walk {lead}), {frames} frames + {errors} silence "
              f"(walk {nframes}), end {r['end']}")
        ours = np.fromfile(PCM / f"{k:02d}.s16", dtype="<i2").astype(np.int64)
        ref = ffmpeg_pcm(src)
        want_lag = INFO_SKIP if info else 0
        lag = best_lag(ours, ref)
        same_len = len(ours) - lag == len(ref)
        m = min(len(ours) - lag, len(ref))
        err = ours[lag:lag + m] - ref[:m]
        sig = float(np.sum(ref[:m].astype(np.float64) ** 2))
        noise = float(np.sum(err.astype(np.float64) ** 2))
        snr = 10 * np.log10(sig / noise) if noise else 200.0
        maxerr = int(np.max(np.abs(err))) if m else 0
        worst_snr, worst_err, total = min(worst_snr, snr), max(worst_err, maxerr), total + m
        print(f" {k:02d} {len(data):7d} {lead:4d} {frames:6d} {errors:3d} {len(ours):9d} "
              f"{len(ref):8d} {len(ours) - len(ref):5d} {lag:4d} {snr:7.1f} {maxerr:6d}")
        ok = lag == want_lag and same_len and snr >= SNR_MIN and maxerr <= MAXERR
        if not ok:
            check(False, f"{k:02d}: offset {lag} (want {want_lag}: {'Info frame' if info else 'none'}), "
                  f"same length after it {same_len}, SNR {snr:.1f} dB (>= {SNR_MIN}), largest "
                  f"difference {maxerr} (<= {MAXERR})")
    check(failures == 0, f"52 prompts against ffmpeg: offset as expected (1681 after an Info "
          f"frame, else 0), same length after it, worst SNR {worst_snr:.1f} dB (>= {SNR_MIN}), "
          f"largest difference {worst_err} LSB (<= {MAXERR}), {total} samples compared")
    return 1 if failures else 0


if __name__ == "__main__":
    sys.exit(main())
