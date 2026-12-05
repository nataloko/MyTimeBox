#!/usr/bin/env -S uv run --script
# /// script
# requires-python = ">=3.9"
# dependencies = []
# ///
"""Extract the 52 MP3 prompts from the Timebox VOICE file.

VOICE container (analysis/deepdive/07-storage-app.md):
  0x000: 52 x { u32 offset_from_file_start, u32 size }
  0x1A0: u32 sum32 of bytes [0x400 .. end)
  0x1A4: u32 payload length
  0x400: audio data

    extract-voice.py [VOICE.bin] [OUTDIR]

Writes OUTDIR/NN.mp3 (the exact stored bytes, including the few junk bytes
some entries have before the first frame sync; players skip them) and
OUTDIR/index.md (id, size, frames, duration, bitrates, junk lead bytes).
"""
import os
import struct
import sys
from collections import Counter

BR = {1: [0, 32, 40, 48, 56, 64, 80, 96, 112, 128, 160, 192, 224, 256, 320],
      2: [0, 8, 16, 24, 32, 40, 48, 56, 64, 80, 96, 112, 128, 144, 160]}
SR = {3: [44100, 48000, 32000], 2: [22050, 24000, 16000], 0: [11025, 12000, 8000]}


def frame(d: bytes, i: int):
    """Return (bitrate_kbps, sample_rate, samples, size) of a Layer III frame at i, or None."""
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
    samples = 1152 if ver == 3 else 576
    size = (144 if ver == 3 else 72) * br * 1000 // sr + pad
    return br, sr, samples, size


def scan(d: bytes):
    """Find the first 3-frame chain, then walk frames. Returns (lead, frames, seconds, bitrates, rate)."""
    for lead in range(min(len(d), 4096)):
        f = frame(d, lead)
        if f and frame(d, lead + f[3]):
            break
    else:
        return None
    i, n, secs, brs, rate = lead, 0, 0.0, Counter(), None
    while True:
        f = frame(d, i)
        if not f:
            break
        n += 1
        secs += f[2] / f[1]
        brs[f[0]] += 1
        rate = f[1]
        i += f[3]
    return lead, n, secs, brs, rate


def main() -> None:
    src = sys.argv[1] if len(sys.argv) > 1 else "analysis/files/03_VOICE.bin"
    out = sys.argv[2] if len(sys.argv) > 2 else "analysis/audio/voice"
    d = open(src, "rb").read()
    entries = [struct.unpack_from("<II", d, 8 * k) for k in range(52)]
    sum_stored, length = struct.unpack_from("<II", d, 0x1A0)
    sum_calc = sum(d[0x400:0x400 + length]) & 0xFFFFFFFF
    print(f"VOICE {src}: {len(d)} bytes, checksum {'ok' if sum_calc == sum_stored else 'MISMATCH'} "
          f"(stored {sum_stored:08x}, computed {sum_calc:08x})")
    os.makedirs(out, exist_ok=True)
    rows, total = [], 0.0
    for k, (off, size) in enumerate(entries):
        blob = d[off:off + size]
        with open(os.path.join(out, f"{k:02d}.mp3"), "wb") as fh:
            fh.write(blob)
        s = scan(blob)
        if s is None:
            rows.append(f"| {k:02d} | {size} | - | - | - | - | no MP3 frames found |")
            continue
        lead, n, secs, brs, rate = s
        total += secs
        main_br = brs.most_common(1)[0][0]
        others = ", ".join(f"{b}" for b in sorted(brs) if b != main_br)
        rows.append(f"| {k:02d} | {size} | {n} | {secs:.1f} | {main_br}{' (+' + others + ' first frame)' if others else ''} | "
                    f"{rate} | {lead or ''} |")
    with open(os.path.join(out, "index.md"), "w") as fh:
        fh.write("# VOICE prompts (extracted by tools/extract-voice.py)\n\n")
        fh.write(f"Source `{src}`; all MPEG-2 Layer III mono unless noted. Total {total / 60:.1f} min.\n\n")
        fh.write("| id | bytes | frames | seconds | kbps | Hz | junk lead bytes |\n|---|---|---|---|---|---|---|\n")
        fh.write("\n".join(rows) + "\n")
    print(f"wrote {len(entries)} files to {out}/ (total {total / 60:.1f} min) and {out}/index.md")


if __name__ == "__main__":
    main()
