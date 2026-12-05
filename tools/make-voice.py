#!/usr/bin/env -S uv run --script
# /// script
# requires-python = ">=3.10"
# dependencies = []
# ///
"""Builds the VOICE region image (our alarm sounds) from a manifest.

Format: analysis/app/15-alarm-sounds-plan.md 3.2, parsed by firmware/app/voice.c
(52 index entries, sum32 and length at +0x1A0, data from +0x400) plus the
TBXS sound list at +0x1A8.

Gapless tag (plan 16 D6): every sound's entry starts with the ASCII line
"TBXG skip=<s> n=<n>\\n" in front of its first frame (no 0xFF byte, so an older
build's frame sync skips it as junk). n is the length of the processed source
in samples; s the samples to drop at the start of a decode: the encoder delay
from LAME's own tag (the Info frame, read and then cut off) plus the decoder
delay of 529 (576 + 529 = 1105 with these settings). Both are checked: the
frames hold exactly delay + n + padding samples (LAME's numbers), and ffmpeg's
decode of the entry matches the processed source at offset s and not a frame or
a decoder delay either side. The firmware loops a ring by handing out samples
s .. s + n - 1 of each pass (firmware/drivers/mp3src.h). The silent clip has no
tag.

Run inside the container (ffmpeg with libmp3lame):
  distrobox enter divoom-fw -- uv run --script tools/make-voice.py \
      --manifest analysis/audio/sounds.tsv

Outputs in --out (default ~/divoom/timebox/voice/): voice-region.bin (0x596000
bytes), NN-name.mp3 per sound, report.txt, flash-with-voice.bin (golden with the
new region) and flash-layout-voice.txt (flashrom layout for flash-socket.sh).
Never writes into dumps/.
"""
import argparse
import array
import hashlib
import glob
import os
import re
import struct
import subprocess
import sys
import tempfile
import zlib

ENTRIES = 52
SUM_AT = 0x1A0
LIST_AT = 0x1A8
DATA_AT = 0x400
USED_MAX = 0x586700            # file table "used" field: must not change
REGION_BASE = 0x12A000
REGION_SIZE = 0x596000
MAX_SOUNDS = 32
MAX_NAME = 15
MAX_SECONDS = 300.0
SILENCE_SECONDS = 0.2
TP_LIMIT = -2.0                # true peak ceiling of every encoded sound, dBTP
# Margin kept below TP_LIMIT when choosing the common target: the MP3 encoder
# raises the true peak by a few tenths of a dB. If it still overshoots, the
# target is lowered by the overshoot and every sound is encoded again.
MARGIN = 0.5
STOCK_LUFS = -23.5             # stock sound 8 (VOICE 39), plan 15 F13
PASSES = 4
RATE = 22050
KBPS = 64
ALIAS_FIRST, ALIAS_COUNT = 32, 12   # the stock alarm entries 32..43
FRAME_SAMPLES = 576            # MPEG-2 Layer III
DECODER_DELAY = 529            # samples every standard decoder adds (LAME's documented 528 + 1)
TAG_MAX = 40                   # firmware MP3_TAG_MAX
SKIP_MAX = 0x10000             # firmware MP3_TAG_SKIP_MAX


class Refuse(Exception):
    pass


def run(cmd, **kw):
    return subprocess.run(cmd, capture_output=True, text=True, **kw)


def probe_duration(ffprobe, path):
    r = run([ffprobe, "-v", "error", "-show_entries", "format=duration", "-of", "csv=p=0", path])
    if r.returncode or not r.stdout.strip():
        raise Refuse(f"ffprobe failed on {path}: {r.stderr.strip()}")
    return float(r.stdout.strip())


def measure(ffmpeg, path):
    """Integrated loudness (LUFS) and true peak (dBTP) of a file."""
    r = run([ffmpeg, "-hide_banner", "-nostats", "-i", path, "-af", "ebur128=peak=true", "-f", "null", "-"])
    s = r.stderr
    k = s.rfind("Summary:")
    if k < 0:
        raise Refuse(f"loudness measurement failed on {path}")
    s = s[k:]
    i = re.search(r"\bI:\s+(-?[\d.]+|-inf)\s+LUFS", s)
    p = re.search(r"True peak:\s+Peak:\s+(-?[\d.]+|-inf)\s+dBFS", s)
    if not i or not p:
        raise Refuse(f"cannot parse loudness of {path}")
    return float(i.group(1)), float(p.group(1))


def encode(ffmpeg, src, dst, filt=None, extra_in=(), info=False):
    """info: keep LAME's Info frame (its tag has the encoder delay and padding)."""
    cmd = [ffmpeg, "-hide_banner", "-loglevel", "error", "-y", *extra_in, "-i", src]
    if filt:
        cmd += ["-af", filt]
    cmd += ["-ac", "1", "-ar", str(RATE), "-c:a", "libmp3lame", "-b:a", f"{KBPS}k",
            "-write_xing", "1" if info else "0", "-id3v2_version", "0", "-write_id3v1", "0", "-f", "mp3", dst]
    r = run(cmd)
    if r.returncode:
        raise Refuse(f"ffmpeg encode failed: {r.stderr.strip()}")


def frame_len(b, o=0):
    """Bytes of the MPEG-2 Layer III 22,050 Hz frame at b[o]."""
    kbps = (0, 8, 16, 24, 32, 40, 48, 56, 64, 80, 96, 112, 128, 144, 160, 0)[b[o + 2] >> 4]
    return 72 * kbps * 1000 // RATE + ((b[o + 2] >> 1) & 1)


def count_frames(data, what):
    o = n = 0
    while o < len(data):
        check_mp3(data[o:o + 4], f"{what} frame {n}")
        o += frame_len(data, o)
        n += 1
    if o != len(data):
        raise Refuse(f"{what}: the last frame runs past the end")
    return n


def strip_info(data, what):
    """Cut LAME's Info frame off the front. Returns (frames, encoder delay, padding)."""
    check_mp3(data, what)
    fl = frame_len(data)
    k = max(data.find(b"Info", 0, fl), data.find(b"Xing", 0, fl))
    if k < 0 or k + 144 > fl:
        raise Refuse(f"{what}: no LAME Info frame with the encoder delay")
    d = data[k + 141:k + 144]
    delay, pad = d[0] << 4 | d[1] >> 4, (d[1] & 15) << 8 | d[2]
    return data[fl:], delay, pad


def wav_samples(path):
    """Samples of a mono 32 bit float WAV (ffmpeg's pcm_f32le output)."""
    b = open(path, "rb").read()
    o = 12
    while o + 8 <= len(b):
        cid, size = b[o:o + 4], struct.unpack_from("<I", b, o + 4)[0]
        if cid == b"data":
            return min(size, len(b) - o - 8) // 4
        o += 8 + size + (size & 1)
    raise Refuse(f"{path}: no data chunk")


def raw_f32(ffmpeg, path, filt=None):
    cmd = [ffmpeg, "-hide_banner", "-loglevel", "error", "-i", path]
    if filt:
        cmd += ["-af", filt]
    r = subprocess.run(cmd + ["-ac", "1", "-f", "f32le", "-"], capture_output=True)
    if r.returncode:
        raise Refuse(f"ffmpeg decode of {path} failed: {r.stderr.decode(errors='replace').strip()}")
    a = array.array("f")
    a.frombytes(r.stdout[:len(r.stdout) // 4 * 4])
    if sys.byteorder != "little":
        a.byteswap()
    return a


def check_gapless(ffmpeg, mp3_path, wav, gain, skip, n, what):
    """ffmpeg's decode of the entry (no Info frame, so nothing trimmed) against the
    processed source: at least skip + n samples, less than a frame more, and the
    source sits at offset skip, not a decoder delay or a frame either side."""
    dec = raw_f32(ffmpeg, mp3_path)
    src = raw_f32(ffmpeg, wav, f"volume={gain:.3f}dB")
    if len(src) != n:
        raise Refuse(f"{what}: the processed source has {len(src)} samples, the WAV {n}")
    extra = len(dec) - skip - n
    if not 0 <= extra < FRAME_SAMPLES:
        raise Refuse(f"{what}: decode has {len(dec)} samples, want {skip + n} + less than a frame")
    w = min(RATE, n)
    best, at = -1.0, 0
    step = max(w // 2, 1)
    for o in range(0, n - w + 1, step):         # the loudest stretch of the source
        e = sum(x * x for x in src[o:o + w])
        if e > best:
            best, at = e, o
    if best <= 0:
        return None
    errs = {}
    for d in (-FRAME_SAMPLES, -DECODER_DELAY, 0, DECODER_DELAY, FRAME_SAMPLES):
        lo = skip + at + d
        if lo < 0 or lo + w > len(dec):
            continue
        errs[d] = sum((dec[lo + i] - src[at + i]) ** 2 for i in range(w)) / best
    if min(errs, key=errs.get) != 0 or errs[0] > 0.1:
        raise Refuse(f"{what}: the decode does not line up with the source at skip {skip}: "
                     + ", ".join(f"{d:+d}: {e:.4f}" for d, e in sorted(errs.items())))
    return errs[0]


def check_mp3(data, what):
    """First byte is the first frame, MPEG-2 Layer III 22,050 Hz mono."""
    if len(data) < 4 or data[0] != 0xFF or (data[1] & 0xFE) != 0xF2:
        raise Refuse(f"{what}: does not start with an MPEG-2 Layer III frame")
    if (data[2] >> 2) & 3 != 0 or (data[3] >> 6) != 3:
        raise Refuse(f"{what}: not 22,050 Hz mono")


def sha256_file(path):
    h = hashlib.sha256()
    with open(path, "rb") as f:
        for b in iter(lambda: f.read(1 << 20), b""):
            h.update(b)
    return h.hexdigest()


def parse_manifest(path):
    rows = []
    with open(path, encoding="utf-8") as f:
        for ln, line in enumerate(f, 1):
            line = line.rstrip("\r\n")
            if not line.strip() or line.lstrip().startswith("#"):
                continue
            c = line.split("\t")
            c += [""] * (10 - len(c))
            if len(c) > 10:
                raise Refuse(f"manifest line {ln}: more than 10 columns")
            order, name, src, sha, t0, t1, fi, fo, hp, dflt = [x.strip() for x in c[:10]]
            try:
                row = dict(order=int(order), name=name, src=src, sha=sha.lower(),
                           t0=float(t0) if t0 else None, t1=float(t1) if t1 else None,
                           fi=float(fi) if fi else 0.0, fo=float(fo) if fo else 0.0,
                           hp=float(hp) if hp else None, default=dflt not in ("", "0", "-"), line=ln)
            except ValueError as e:
                raise Refuse(f"manifest line {ln}: {e}")
            rows.append(row)
    rows.sort(key=lambda r: r["order"])
    if not 1 <= len(rows) <= MAX_SOUNDS:
        raise Refuse(f"{len(rows)} sounds: need 1..{MAX_SOUNDS}")
    if len({r["order"] for r in rows}) != len(rows):
        raise Refuse("duplicate order numbers")
    for r in rows:
        nb = r["name"].encode("ascii", "replace")
        if not r["name"] or any(not 0x20 <= ord(ch) <= 0x7E for ch in r["name"]):
            raise Refuse(f"line {r['line']}: name {r['name']!r} must be printable ASCII (0x20..0x7E)")
        if len(nb) > MAX_NAME:
            raise Refuse(f"line {r['line']}: name {r['name']!r} is {len(nb)} bytes, at most {MAX_NAME}")
        if not re.fullmatch(r"[0-9a-f]{64}", r["sha"]):
            raise Refuse(f"line {r['line']}: SHA-256 must be 64 hex digits")
    nd = sum(r["default"] for r in rows)
    if nd != 1:
        raise Refuse(f"{nd} default markers: need exactly one")
    return rows


def process_sound(ffmpeg, ffprobe, r, srcdir, tmp, idx):
    """Returns (mp3 bytes, stats dict)."""
    path = os.path.join(srcdir, r["src"])
    if not os.path.isfile(path):
        raise Refuse(f"{r['name']}: source {path} not found")
    got = sha256_file(path)
    if got != r["sha"]:
        raise Refuse(f"{r['name']}: SHA-256 mismatch for {r['src']} (manifest {r['sha']}, file {got})")
    # pre-gain: trim, mono, 22,050 Hz, high pass, fades -> float wav
    full = probe_duration(ffprobe, path)
    t0 = r["t0"] or 0.0
    t1 = r["t1"] if r["t1"] is not None else full
    t1 = min(t1, full)
    dur = t1 - t0
    if dur <= 0:
        raise Refuse(f"{r['name']}: trim leaves no audio")
    if dur > MAX_SECONDS + 0.001:
        raise Refuse(f"{r['name']}: {dur:.1f} s is over the {MAX_SECONDS:.0f} s limit")
    chain = [f"aformat=sample_fmts=fltp:sample_rates={RATE}:channel_layouts=mono"]
    if r["t0"] is not None or r["t1"] is not None:
        chain.append(f"atrim=start={t0}:end={t1}")
        chain.append("asetpts=PTS-STARTPTS")
    if r["hp"]:
        chain.append(f"highpass=f={r['hp']}")
    if r["fi"]:
        chain.append(f"afade=t=in:st=0:d={r['fi']}")
    if r["fo"]:
        chain.append(f"afade=t=out:st={max(dur - r['fo'], 0)}:d={r['fo']}")
    wav = os.path.join(tmp, f"pre{idx}.wav")
    cmd = [ffmpeg, "-hide_banner", "-loglevel", "error", "-y", "-i", path, "-vn", "-af", ",".join(chain),
           "-ac", "1", "-ar", str(RATE), "-c:a", "pcm_f32le", wav]
    p = run(cmd)
    if p.returncode:
        raise Refuse(f"{r['name']}: ffmpeg failed: {p.stderr.strip()}")
    lufs0, tp0 = measure(ffmpeg, wav)
    if lufs0 == float("-inf"):
        raise Refuse(f"{r['name']}: the source is silent")
    return dict(name=r["name"], secs=dur, wav=wav, lufs0=lufs0, tp0=tp0)


def encode_at(ffmpeg, prep, target, tmp, idx):
    """Plain gain to the target loudness, then encode. Returns (entry bytes: the
    gapless tag and the frames, stats)."""
    gain = target - prep["lufs0"]
    out = os.path.join(tmp, f"enc{idx}.mp3")
    bare = os.path.join(tmp, f"bare{idx}.mp3")
    for _ in range(3):
        encode(ffmpeg, prep["wav"], out, f"volume={gain:.3f}dB", info=True)
        data, delay, pad = strip_info(open(out, "rb").read(), prep["name"])
        with open(bare, "wb") as f:
            f.write(data)
        # measured without the Info frame, as the entry is stored (and as before the tags:
        # ffmpeg gives a file with the Info frame a few tenths of a dB more)
        lufs, tp = measure(ffmpeg, bare)
        # the encoder itself shifts the loudness a little: trim the plain gain to hit the target
        if abs(target - lufs) <= 0.1:
            break
        gain += target - lufs
    check_mp3(data, prep["name"])
    frames = count_frames(data, prep["name"])
    n = wav_samples(prep["wav"])
    if frames * FRAME_SAMPLES != delay + n + pad:
        raise Refuse(f"{prep['name']}: {frames} frames hold {frames * FRAME_SAMPLES} samples, LAME says "
                     f"delay {delay} + {n} + padding {pad}")
    skip = delay + DECODER_DELAY
    if skip > SKIP_MAX:
        raise Refuse(f"{prep['name']}: skip {skip} over {SKIP_MAX}")
    err = check_gapless(ffmpeg, bare, prep["wav"], gain, skip, n, prep["name"])
    tag = f"TBXG skip={skip} n={n}\n".encode("ascii")
    assert len(tag) <= TAG_MAX and b"\xff" not in tag
    return tag + data, dict(name=prep["name"], secs=prep["secs"], nbytes=len(tag) + len(data), lufs=lufs, tp=tp,
                            gain=gain, skip=skip, n=n, delay=delay, pad=pad, frames=frames, align=err)


def choose_target(preps, ceiling=TP_LIMIT - MARGIN):
    """Highest loudness every sound reaches with plain gain: the lowest of
    lufs0 + (ceiling - tp0). Returns (target, index of the limiting sound)."""
    reach = [p["lufs0"] + ceiling - p["tp0"] for p in preps]
    k = min(range(len(reach)), key=reach.__getitem__)
    return reach[k], k


def encode_all(ffmpeg, preps, target, tmp):
    """Encode every sound at the common target; lower it by any true peak
    overshoot and redo all of them, so they stay equally loud."""
    for _ in range(PASSES):
        res = [encode_at(ffmpeg, p, target, tmp, i) for i, p in enumerate(preps)]
        over = max(st["tp"] for _, st in res) - TP_LIMIT
        if over <= 0:
            return target, res
        target -= over + 0.05
    raise Refuse(f"true peak still above {TP_LIMIT} dBTP after {PASSES} passes")


def silent_clip(ffmpeg, tmp):
    out = os.path.join(tmp, "silence.mp3")
    encode(ffmpeg, f"anullsrc=r={RATE}:cl=mono", out, extra_in=("-f", "lavfi", "-t", str(SILENCE_SECONDS)))
    data = open(out, "rb").read()
    check_mp3(data, "silent clip")
    return data


def build_region(sounds, silence, default):
    """sounds: list of (name, mp3 bytes) in menu order; default 1-based. Returns the padded region."""
    n = len(sounds)
    if not 1 <= n <= MAX_SOUNDS:
        raise Refuse(f"{n} sounds: need 1..{MAX_SOUNDS}")
    if not 1 <= default <= n:
        raise Refuse("default out of range")
    data = bytearray()
    ent = [None] * ENTRIES
    for i, (_, mp3) in enumerate(sounds):
        ent[i] = (DATA_AT + len(data), len(mp3))
        data += mp3
    sil = (DATA_AT + len(data), len(silence))
    data += silence
    for i in range(ALIAS_COUNT):
        ent[ALIAS_FIRST + i] = ent[i % n]
    ent = [e if e else sil for e in ent]
    if DATA_AT + len(data) > USED_MAX:
        raise Refuse(f"data {len(data)} bytes: file would be {DATA_AT + len(data):#x}, over {USED_MAX:#x}")
    img = bytearray(DATA_AT)
    for i, (o, s) in enumerate(ent):
        struct.pack_into("<II", img, 8 * i, o, s)
    struct.pack_into("<II", img, SUM_AT, sum(data) & 0xFFFFFFFF, len(data))
    lst = bytearray(b"TBXS" + bytes([1, n, default, 0]))
    for i, (name, _) in enumerate(sounds):
        b = name.encode("ascii")
        if len(b) > MAX_NAME:
            raise Refuse(f"name {name!r} over {MAX_NAME} bytes")
        lst += bytes([i]) + b.ljust(MAX_NAME, b"\0")
    lst += struct.pack("<I", zlib.crc32(bytes(lst)) & 0xFFFFFFFF)
    img[LIST_AT:LIST_AT + len(lst)] = lst
    img += data
    return bytes(img).ljust(REGION_SIZE, b"\xff")


def slug(s):
    return re.sub(r"[^A-Za-z0-9]+", "-", s).strip("-") or "sound"


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    root = os.path.join(os.path.dirname(os.path.abspath(__file__)), "..")
    ap.add_argument("--manifest", default=os.path.join(root, "analysis", "audio", "sounds.tsv"))
    ap.add_argument("--sounds", default=os.path.join(root, "sounds"), help="folder of the source files")
    ap.add_argument("--out", default=os.path.expanduser("~/divoom/timebox/voice"))
    env_dump = os.environ.get("TIMEBOX_DUMP")
    dumps = sorted(glob.glob(os.path.join(root, "dumps", "timebox-*-golden.bin")))
    ap.add_argument("--golden", default=env_dump or (dumps[0] if len(dumps) == 1 else None),
                    help="the clock's flash dump (default: $TIMEBOX_DUMP or the one dumps/timebox-*-golden.bin)")
    ap.add_argument("--target", type=float, default=None, metavar="LUFS",
                    help="common loudness; may only lower the automatic one")
    ap.add_argument("--ffmpeg", default="ffmpeg")
    ap.add_argument("--ffprobe", default="ffprobe")
    a = ap.parse_args()
    try:
        rows = parse_manifest(a.manifest)
        os.makedirs(a.out, exist_ok=True)
        if not a.golden:
            raise Refuse("no flash dump: give --golden, set TIMEBOX_DUMP, or keep exactly one "
                         "dumps/timebox-*-golden.bin (tools/dump-flash.sh)")
        golden = os.path.realpath(a.golden)
        if os.path.realpath(a.out).startswith(os.path.join(os.path.realpath(root), "dumps")):
            raise Refuse("refusing to write into dumps/")
        results, stats = [], []
        with tempfile.TemporaryDirectory() as tmp:
            preps = [process_sound(a.ffmpeg, a.ffprobe, r, a.sounds, tmp, i) for i, r in enumerate(rows)]
            auto, k = choose_target(preps)
            target = auto
            if a.target is not None:
                if a.target > auto + 1e-9:
                    raise Refuse(f"--target {a.target} is above the highest common loudness {auto:.2f} LUFS "
                                 f"(limited by {preps[k]['name']}); it would need limiting")
                target = a.target
            target, res = encode_all(a.ffmpeg, preps, target, tmp)
            for r, (data, st) in zip(rows, res):
                results.append((r["name"], data))
                stats.append(st)
            silence = silent_clip(a.ffmpeg, tmp)
        lim_name = preps[k]["name"]
        default = [r["default"] for r in rows].index(True) + 1
        region = build_region(results, silence, default)
        assert len(region) == REGION_SIZE
        for i, (name, data) in enumerate(results):
            with open(os.path.join(a.out, f"{i + 1:02d}-{slug(name)}.mp3"), "wb") as f:
                f.write(data[data.index(b"\n") + 1:])     # to listen to: without the gapless tag
        with open(os.path.join(a.out, "voice-region.bin"), "wb") as f:
            f.write(region)
        flash_note = ""
        if os.path.isfile(golden):
            g = bytearray(open(golden, "rb").read())
            g[REGION_BASE:REGION_BASE + REGION_SIZE] = region
            with open(os.path.join(a.out, "flash-with-voice.bin"), "wb") as f:
                f.write(g)
            with open(os.path.join(a.out, "flash-layout-voice.txt"), "w") as f:
                f.write(f"{REGION_BASE:08x}:{REGION_BASE + REGION_SIZE - 1:08x} VOICE\n")
        else:
            flash_note = f"golden {golden} not found: no full flash image written\n"
        tot = sum(s["nbytes"] for s in stats)
        used = DATA_AT + tot + len(silence)
        how = f"lowered by --target from the automatic {auto:.2f}" if a.target is not None else "automatic"
        lines = [f"manifest {a.manifest}", f"default sound: {default} ({rows[default - 1]['name']})", "",
                 f"common target {target:.2f} LUFS ({how}); limiting sound: {lim_name} "
                 f"(its highest plain gain loudness is {auto + MARGIN:.2f} LUFS at the {TP_LIMIT} dBTP ceiling; "
                 f"{MARGIN} dB margin kept for encoder overshoot)",
                 "no limiter or compressor: every sound has a plain gain only",
                 f"stock sound 8 (VOICE 39) is {STOCK_LUFS} LUFS: ours are {target - STOCK_LUFS:+.1f} dB "
                 f"(about {10 ** ((target - STOCK_LUFS) / 20):.2f}x the amplitude) at the same volume setting", "",
                 f"{'#':>2} {'name':<15} {'secs':>6} {'bytes':>8} {'LUFS':>6} {'TP dBTP':>8} {'gain dB':>8} {'headroom':>8}"]
        for i, s in enumerate(stats, 1):
            lines.append(f"{i:>2} {s['name']:<15} {s['secs']:>6.1f} {s['nbytes']:>8} {s['lufs']:>6.1f} "
                         f"{s['tp']:>8.1f} {s['gain']:>+8.1f} {TP_LIMIT - s['tp']:>8.1f}")
        lines += ["", "gapless tags (skip = LAME's encoder delay + the decoder's 529; n = samples of the processed "
                  "source; align = error of ffmpeg's decode at skip against the source, relative to its energy):"]
        for i, s in enumerate(stats, 1):
            al = "-" if s["align"] is None else f"{s['align']:.5f}"
            lines.append(f"tag {i:>2} {s['name']:<15} skip={s['skip']} n={s['n']} frames={s['frames']} "
                         f"delay={s['delay']} padding={s['pad']} align={al}")
        lines += ["", f"sounds {sum(s['secs'] for s in stats):.1f} s, {tot} bytes; silent clip {len(silence)} bytes",
                  f"file {used} bytes of {USED_MAX} allowed; room left {USED_MAX - used} bytes "
                  f"(about {(USED_MAX - used) * 8 / (KBPS * 1000):.0f} s at {KBPS} kbps)",
                  f"region {REGION_SIZE:#x} bytes for flash {REGION_BASE:#x}..{REGION_BASE + REGION_SIZE - 1:#x}"]
        if flash_note:
            lines.append(flash_note.strip())
        for s in stats:
            if abs(s["lufs"] - target) > 0.5:
                lines.append(f"WARNING {s['name']}: {s['lufs']:.1f} LUFS is more than 0.5 LU from {target:.2f}")
        rep = "\n".join(lines) + "\n"
        with open(os.path.join(a.out, "report.txt"), "w") as f:
            f.write(rep)
        print(rep, end="")
        print(f"wrote {a.out}")
    except Refuse as e:
        print(f"make-voice: REFUSED: {e}", file=sys.stderr)
        return 1
    return 0


if __name__ == "__main__":
    sys.exit(main())
