#!/usr/bin/env -S uv run --script
# /// script
# requires-python = ">=3.10"
# dependencies = []
# ///
"""tools/make-voice.py on synthetic sources (tones made with ffmpeg): the image
layout as firmware/app/voice.c reads it, the sound list, the aliases, the silent
clips, decoding and loudness of every entry, and the refusals. Needs ffmpeg with
libmp3lame (run inside divoom-fw); does not need the user's sounds/.

Plan 16 D6 (gapless loops): every sound's tag (skip 1105, n = the processed
source's length, ASCII without 0xFF), ffmpeg's decode trimmed by it has the
source's length and lines up with the source; with --host-voice build/host_voice
the firmware's decoder in loop mode gives three passes each equal to the source
and joins that match the source's end followed by its start; with also
--host-audio build/host_audio --golden <dump> a ring through the player
(@@SIM VRING) plays the loop decode times the gain sample for sample over more
than three passes, and AUDIO STOP ends it cleanly.

Plan 18 R1 (mono decoder): with --host-voice-ref build/host_voice_ref (the same
program on the stereo build of Helix, MAX_NCHAN 2, as before plan 18) every
loop decode must be bit identical to it; a real stereo MP3 (ffmpeg, joint
stereo) is refused at open, and mono frames followed by stereo ones end the
stream at the first stereo frame before Helix sees it (the reference decodes
both)."""
import array
import hashlib
import importlib.util
import os
import re
import struct
import subprocess
import sys
import tempfile
import time
import zlib

HERE = os.path.dirname(os.path.abspath(__file__))
TOOL = os.path.join(HERE, "..", "..", "tools", "make-voice.py")
spec = importlib.util.spec_from_file_location("make_voice", TOOL)
mv = importlib.util.module_from_spec(spec)
spec.loader.exec_module(mv)

fails = 0


def check(name, ok, info=""):
    global fails
    print(("ok   " if ok else "FAIL ") + name + (f"  {info}" if info and not ok else ""))
    fails += 0 if ok else 1


def sh(cmd, text=True):
    r = subprocess.run(cmd, capture_output=True, text=text)
    if r.returncode:
        raise SystemExit(f"command failed: {' '.join(cmd)}\n{r.stderr}")
    return r


def make_source(path, expr, secs, rate=44100, ch=2):
    sh(["ffmpeg", "-hide_banner", "-loglevel", "error", "-y", "-f", "lavfi", "-i", expr,
        "-t", str(secs), "-ac", str(ch), "-ar", str(rate), path])


def sha(path):
    return hashlib.sha256(open(path, "rb").read()).hexdigest()


def row(i, name, src, digest, dflt=False, extra=("", "", "", "", "")):
    return "\t".join([str(i), name, src, digest, *extra, "*" if dflt else ""])


def run_tool(manifest, srcdir, out, *extra):
    return subprocess.run([sys.executable, TOOL, "--manifest", manifest, "--sounds", srcdir, "--out", out,
                           "--golden", os.path.join(out, "no-golden.bin"), *extra], capture_output=True, text=True)


def u32(b, o):
    return struct.unpack_from("<I", b, o)[0]


def loudness(path):
    return mv.measure("ffmpeg", path)


# plan 16 D6: the gapless tag, the firmware's loop decode and the player
def arg(name):
    return sys.argv[sys.argv.index(name) + 1] if name in sys.argv else None


HOST_VOICE, HOST_AUDIO, GOLDEN = arg("--host-voice"), arg("--host-audio"), arg("--golden")
HOST_VOICE_REF = arg("--host-voice-ref")


def f32(raw):
    a = array.array("f")
    a.frombytes(raw[:len(raw) // 4 * 4])
    return list(a)


def processed(path):
    """The source as the tool prepares it before the gain: mono, 22,050 Hz, float."""
    return f32(sh(["ffmpeg", "-hide_banner", "-loglevel", "error", "-i", path, "-vn", "-af",
                   "aformat=sample_fmts=fltp:sample_rates=22050:channel_layouts=mono", "-ac", "1",
                   "-ar", "22050", "-f", "f32le", "-"], text=False).stdout)


def decode_f32(path):
    return f32(sh(["ffmpeg", "-hide_banner", "-loglevel", "error", "-i", path, "-ac", "1", "-f", "f32le", "-"],
                  text=False).stdout)


def read_s16(path):
    a = array.array("h")
    a.frombytes(open(path, "rb").read())
    return list(a)


def scale(a, b):
    """Least squares g for a ~ g * b."""
    bb = sum(x * x for x in b)
    return sum(x * y for x, y in zip(a, b)) / bb if bb else 0.0


def rel_err(a, b, g=None):
    """Energy of a - g * b relative to the energy of a (g fitted when not given)."""
    if len(a) != len(b) or not a:
        return float("inf")
    if g is None:
        g = scale(a, b)
    aa = sum(x * x for x in a)
    return sum((x - g * y) ** 2 for x, y in zip(a, b)) / aa if aa else float("inf")


def raw_lines(pty, lines, wait):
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


def stereo_checks(tmpdir):
    """plan 18 R1: a joint stereo MP3 (MPEG-2, 22,050 Hz, 64 kbps) refused at open; a mono one followed
    by it ends at the first stereo frame; the reference build (MAX_NCHAN 2) decodes both"""
    st, mo = os.path.join(tmpdir, "stereo.mp3"), os.path.join(tmpdir, "mono.mp3")
    for path, ch in ((st, 2), (mo, 1)):
        sh(["ffmpeg", "-hide_banner", "-loglevel", "error", "-y", "-f", "lavfi", "-i",
            "sine=frequency=440:sample_rate=22050", "-t", "2", "-ac", str(ch), "-ar", "22050",
            "-c:a", "libmp3lame", "-b:a", "64k", "-write_xing", "0", "-id3v2_version", "0", path])
    both = os.path.join(tmpdir, "mono-stereo.mp3")
    mono = open(mo, "rb").read()
    open(both, "wb").write(mono + open(st, "rb").read())

    def run(prog, path, frames):
        outp = os.path.join(tmpdir, "st.s16")
        r = subprocess.run([prog, "--loop", path, "0", str(os.path.getsize(path)), str(frames), outp],
                           capture_output=True, text=True)
        return r.returncode, r.stdout.strip(), read_s16(outp) if r.returncode == 0 else []

    rc, out, pcm = run(HOST_VOICE, st, 100000)
    check(f"plan 18 R1: a stereo MP3 is refused at open, nothing decoded ({out})",
          rc == 0 and "frames=0" in out and "end=stereo" in out and not pcm)
    rc, out, pcm = run(HOST_VOICE_REF, st, 100000)
    check(f"plan 18 R1: the stereo build decodes it (the file is good stereo: {out})",
          rc == 0 and "end=end-of-data" in out and len(pcm) > 40000)
    rc, out, pcm = run(HOST_VOICE, both, 200000)
    rc2, out2, ref = run(HOST_VOICE_REF, mo, 200000)
    check(f"plan 18 R1: mono frames then stereo ones: the mono part decodes as alone, the stream ends at the "
          f"first stereo frame ({out}; mono alone {out2})", rc == 0 and rc2 == 0 and "end=format-change" in out
          and pcm == ref[:len(pcm)] and len(ref) - len(pcm) <= 1152 and len(pcm) > 40000)


def player_ring(img, entry, cnt, tmpdir):
    """host_audio with the golden dump and this VOICE: @@SIM VRING 0 (voice_ring, as an alarm),
    three passes and a half, AUDIO STOP. The played blocks before the stop must be the lead in,
    then the loop decode times the volume gain sample for sample (aud_convert: (s * g) >> 15,
    0 -> 1)."""
    gold = open(GOLDEN, "rb").read()
    flash = os.path.join(tmpdir, "flash.bin")
    open(flash, "wb").write(gold[:0x12A000] + img + gold[0x6C0000:])
    evp, pcmp = os.path.join(tmpdir, "ring-events.txt"), os.path.join(tmpdir, "ring-pcm.bin")
    want = 4 * cnt
    lp = os.path.join(tmpdir, "ring-loop.s16")
    r = subprocess.run([HOST_VOICE, "--loop", os.path.join(tmpdir, "voice-region.bin"), str(entry[0]), str(entry[1]),
                        str(want), lp], capture_output=True, text=True)
    ref = read_s16(lp) if r.returncode == 0 else []
    proc = subprocess.Popen([HOST_AUDIO, evp, pcmp, flash], stdout=subprocess.PIPE, text=True)
    try:
        pty = proc.stdout.readline().split()[1]
        raw_lines(pty, ["@@SIM VRING 0"], 0.3)
        time.sleep(3.5 * cnt / 22050)
        stop = raw_lines(pty, ["@@TBX AUDIO STOP"], 1.0)
        time.sleep(4.5)
        st = raw_lines(pty, ["@@TBX AUDIO"], 1.0)
        raw_lines(pty, ["@@SIM END"], 0.3)
        proc.wait(timeout=20)
    finally:
        if proc.poll() is None:
            proc.kill()
    ev = [ln.split(" ", 1) for ln in open(evp).read().splitlines()]
    t_stop = [int(t) for t, w in ev if w == "cmd @@TBX AUDIO STOP"]
    rang = [w for _, w in ev if w.startswith("ring ")]
    data = open(pcmp, "rb").read()
    left = []
    for o in range(0, len(data) - 12 - 512 + 1, 12 + 512):
        t = struct.unpack_from("<I", data, o)[0]
        if t_stop and t <= t_stop[0]:
            left += struct.unpack_from("<256h", data, o + 12)[0::2]
    fa = {k: v for w in (" ".join(st)).split() for k, _, v in [w.partition("=")] if _}
    g = int(fa.get("gain", "0"))
    exp = [(s * g) >> 15 or 1 for s in ref]
    at = next((o for o in range(0, 20000) if left[o:o + 2000] == exp[:2000]), -1) if exp else -1
    k = len(left) - at if at >= 0 else 0
    lead_ok = at > 0 and all(x == 1 for x in left[:at])
    check(f"player ring: @@SIM VRING 0 started looping gapless (voice_ring 1: {rang}); the lead in ({at} "
          f"frames of silence) then the loop decode x gain {g}/32768", rang == ["ring 0 1"] and lead_ok)
    check(f"player ring: {k} frames before the stop ({k / cnt:.2f} passes) equal the loop decode "
          f"x gain sample for sample (no gap, nothing lost at the {int(k // cnt)} joins)",
          at >= 0 and k > 3 * cnt and k <= len(exp) and left[at:] == exp[:k])
    check(f"player ring: AUDIO STOP ends it cleanly ({stop}; {[x for x in st if x.startswith('@@MP3')]})",
          any("@@AUDIO stop" in x for x in stop) and fa.get("underruns") == "0" and fa.get("errors") == "0"
          and "end=closed" in " ".join(st) and fa.get("state") in ("hold", "idle"),
          " ".join(st))
    check("player ring: the amplifier off and the DMA stopped after the stop",
          any(w.startswith("amp ") and w.endswith(" 0") for t, w in ev if t_stop and int(t) > t_stop[0])
          and any(w == "dma_stop" for t, w in ev if t_stop and int(t) > t_stop[0]))


with tempfile.TemporaryDirectory() as tmp:
    src = os.path.join(tmp, "src")
    os.makedirs(src)
    files = {
        "a.wav": ("sine=f=440:r=44100", 3, 44100, 2),
        "b.wav": ("sine=f=880:r=48000,volume=-25dB", 4, 48000, 2),
        "c.wav": ("sine=f=220:r=22050,volume=-8dB", 2, 22050, 1),
        # sparse loud clicks over a quiet tone: the least headroom, so it sets the common target
        "d.wav": ("aevalsrc='if(lt(mod(t,0.5),0.004),0.9,0.01*sin(2*PI*300*t))':s=44100", 4, 44100, 2),
    }
    for f, (e, s, r, c) in files.items():
        make_source(os.path.join(src, f), e, s, r, c)
    dig = {f: sha(os.path.join(src, f)) for f in files}
    names = ["Alpha", "Bravo", "Charlie", "Delta"]
    man = os.path.join(tmp, "m.tsv")
    with open(man, "w") as f:
        f.write("# test\n")
        for i, (fn, nm) in enumerate(zip(files, names), 1):
            f.write(row(i, nm, fn, dig[fn], dflt=(i == 3)) + "\n")
    out = os.path.join(tmp, "out")
    r = run_tool(man, src, out)
    check("tool runs on the synthetic manifest", r.returncode == 0, r.stderr)
    img = open(os.path.join(out, "voice-region.bin"), "rb").read()
    check("region is 0x596000 bytes", len(img) == 0x596000)
    check("manifest file outputs exist", all(os.path.exists(os.path.join(out, x)) for x in
          ("01-Alpha.mp3", "04-Delta.mp3", "report.txt")))
    check("no golden: no flash image written, no crash", not os.path.exists(os.path.join(out, "flash-with-voice.bin")))

    # index rules as voice_index_parse applies them
    n = 4
    used = 0x586700
    sum_len = u32(img, 0x1A4)
    ent = [(u32(img, 8 * i), u32(img, 8 * i + 4)) for i in range(52)]
    check("every entry: offset >= 0x400, < used, size > 0, inside used",
          all(o >= 0x400 and o < used and s and s <= used - o for o, s in ent))
    check("length field fits the used size", sum_len <= used - 0x400)
    pad_at = 0x400 + sum_len
    check("length covers the data, the rest is 0xFF", img[pad_at:] == b"\xff" * (len(img) - pad_at))
    check("sum32 of the data", u32(img, 0x1A0) == sum(img[0x400:pad_at]) & 0xFFFFFFFF)
    check("data size within the file table's used field", pad_at <= used)
    check("zero bytes between the CRC and +0x400",
          img[0x1A8 + 8 + 16 * n + 4:0x400] == bytes(0x400 - (0x1A8 + 8 + 16 * n + 4)))
    check("index area +0x1A0..: nothing in the 0x1B8 tail overlaps the entries", 8 * 52 <= 0x1A0)

    # list
    lst = img[0x1A8:0x1A8 + 8 + 16 * n + 4]
    check("list magic, version, count, default, spare", lst[:8] == b"TBXS" + bytes([1, n, 3, 0]))
    ok = True
    for i in range(n):
        e = lst[8 + 16 * i:8 + 16 * i + 16]
        ok &= e[0] == i and e[1:] == names[i].encode().ljust(15, b"\0")
    check("list entries (entry number, zero padded name)", ok)
    check("list CRC32 over TBXS..last entry", u32(lst, 8 + 16 * n) == zlib.crc32(lst[:8 + 16 * n]) & 0xFFFFFFFF)

    # aliases and silent clips
    check("entries 0..n-1 are distinct sounds in order", len({ent[i] for i in range(n)}) == n and
          all(ent[i][0] < ent[i + 1][0] for i in range(n - 1)))
    check("entries 32..43 alias the sounds in turn", all(ent[32 + i] == ent[i % n] for i in range(12)))
    other = [i for i in range(52) if i >= n and not 32 <= i < 44]
    sil = ent[other[0]]
    check("every other entry is one shared silent clip", all(ent[i] == sil for i in other))
    check("silent clip is 0.2 s of audio and small", 500 < sil[1] < 4000)

    # decoding and loudness
    allok = True
    lufs_ok = tp_ok = True
    lufs_list = []
    detail = ""
    tags = {}
    for i in range(n):
        o, s = ent[i]
        m = re.match(rb"TBXG skip=(\d+) n=(\d+)\n", img[o:o + 40])
        if m:
            tags[i] = (len(m.group(0)), int(m.group(1)), int(m.group(2)))
        data = img[o + (tags[i][0] if m else 0):o + s]
        p = os.path.join(tmp, f"e{i}.mp3")
        open(p, "wb").write(data)
        b = data[:4]
        hdr = (b[0] == 0xFF and (b[1] & 0xFE) == 0xF2 and (b[2] >> 2) & 3 == 0 and b[3] >> 6 == 3
               and data[:3] != b"ID3" and b"Xing" not in data[:200] and b"Info" not in data[:200])
        pr = sh(["ffprobe", "-v", "error", "-show_entries", "stream=codec_name,sample_rate,channels",
                 "-of", "csv=p=0", p]).stdout.strip()
        allok &= hdr and pr == "mp3,22050,1"
        l, t = loudness(p)
        lufs_list.append(l)
        tp_ok &= t <= -2.0
        detail += f" [{names[i]} {l:.1f} LUFS {t:.1f} dBTP]"
    check("every sound: the gapless tag, then the first frame, MPEG-2 L3, 22,050 Hz mono, no ID3/Info",
          allok and len(tags) == n)

    # plan 16 D6: the gapless tag of every sound, against ffmpeg and the processed source
    srcs = [processed(os.path.join(src, fn)) for fn in files]
    for i in range(n):
        o, s = ent[i]
        tl, skip, cnt = tags.get(i, (0, 0, 0))
        head = img[o:o + tl]
        check(f"{names[i]}: tag {head!r}: ASCII, no 0xFF, at most 40 bytes, skip 1105 (LAME 576 + decoder 529)",
              tl and tl <= 40 and b"\xff" not in head and head.isascii() and skip == 1105)
        check(f"{names[i]}: tag n {cnt} = the processed source's length {len(srcs[i])}", cnt == len(srcs[i]))
        dec = decode_f32(os.path.join(tmp, f"e{i}.mp3"))
        extra = len(dec) - skip - cnt
        check(f"{names[i]}: ffmpeg's decode trimmed by the tag has the source's length "
              f"({len(dec)} - {skip} = {cnt} + {extra}, under a frame)", 0 <= extra < 576 and len(dec[skip:skip + cnt]) == cnt)
        errs = {d: rel_err(dec[skip + d:skip + d + cnt], srcs[i]) for d in (-576, -529, -1, 0, 1, 529, 576)}
        check(f"{names[i]}: the trimmed decode lines up with the source (error {errs[0]:.4f}; "
              + ", ".join(f"{d:+d}: {e:.3f}" for d, e in errs.items() if d) + ")",
              errs[0] < 0.02 and all(errs[0] < e for d, e in errs.items() if d))
    o, s = sil
    check("silent clip: no tag (starts with a frame)", img[o] == 0xFF)

    # the firmware's decoder in loop mode (host_voice --loop: drivers/mp3src.c, Helix): three
    # passes, each the processed source, and around every join the end of the source followed
    # by its start (no silence, nothing doubled or lost)
    if HOST_VOICE:
        for i in range(n):
            o, s = ent[i]
            cnt = tags.get(i, (0, 0, 1))[2]
            want = 3 * cnt + 2000
            outp = os.path.join(tmp, f"loop{i}.s16")
            r = subprocess.run([HOST_VOICE, "--loop", os.path.join(out, "voice-region.bin"), str(o), str(s),
                                str(want), outp], capture_output=True, text=True)
            pcm = read_s16(outp) if r.returncode == 0 else []
            check(f"{names[i]}: loop decode of {want} frames ({r.stdout.strip()})", len(pcm) == want
                  and "loop=1" in r.stdout and "errors=0 resyncs=0 lead=0" in r.stdout, r.stderr)
            if HOST_VOICE_REF:
                refp = os.path.join(tmp, f"loop{i}-ref.s16")
                rr = subprocess.run([HOST_VOICE_REF, "--loop", os.path.join(out, "voice-region.bin"), str(o), str(s),
                                     str(want), refp], capture_output=True, text=True)
                check(f"{names[i]}: plan 18 R1: the loop decode is bit identical to the stereo build's",
                      rr.returncode == 0 and r.returncode == 0 and open(outp, "rb").read() == open(refp, "rb").read()
                      and rr.stdout == r.stdout, rr.stdout + r.stdout)
            if len(pcm) != want:
                continue
            ref = srcs[i]
            g = scale(pcm[:cnt], ref)
            passes = [rel_err(pcm[k * cnt:(k + 1) * cnt], ref, g) for k in range(3)]
            joins = [rel_err(pcm[k * cnt - 256:k * cnt + 256], ref[-256:] + ref[:256], g) for k in (1, 2, 3)]
            gaps = [rel_err(pcm[k * cnt - 256:k * cnt + 256], ref[-256:] + [0.0] * 256, g) for k in (1, 2, 3)]
            check(f"{names[i]}: 3 passes each match the source (errors "
                  + ", ".join(f"{e:.4f}" for e in passes) + ")", max(passes) < 0.02)
            check(f"{names[i]}: the 3 joins match the source's end then its start (errors "
                  + ", ".join(f"{e:.4f}" for e in joins) + "; a gap there would give "
                  + ", ".join(f"{e:.2f}" for e in gaps) + ")",
                  max(joins) < 0.05 and all(j * 10 < q for j, q in zip(joins, gaps)))
        if HOST_VOICE_REF:
            stereo_checks(tmp)
    else:
        print("skip loop decode checks: no --host-voice given")

    # the player (host_audio: drivers/audio.c and app/voice.c on a flash image with this VOICE):
    # a ring of sound 1 runs three passes and more without a gap, each sample as the loop decode
    # times the volume, then AUDIO STOP ends it cleanly
    if HOST_AUDIO and GOLDEN and HOST_VOICE:
        player_ring(img, ent[0], tags.get(0, (0, 0, 1))[2], out)
    else:
        print("skip the player ring check: no --host-audio, --golden or --host-voice given")
    m = re.search(r"common target (-?[\d.]+) LUFS \(automatic\); limiting sound: (\w+)", open(
        os.path.join(out, "report.txt")).read())
    target = float(m.group(1)) if m else None
    lufs_ok = m is not None and all(abs(l - target) <= 0.5 for l in lufs_list)
    check("report names the common target and the limiting sound (the click source Delta)",
          m is not None and m.group(2) == "Delta", open(os.path.join(out, "report.txt")).read())
    check("every sound within 0.5 LU of the common target" + detail, lufs_ok, detail)
    check("every sound true peak <= -2 dBTP", tp_ok, detail)
    o, s = sil
    p = os.path.join(tmp, "sil.mp3")
    open(p, "wb").write(img[o:o + s])
    check("silent clip decodes as mp3 22,050 Hz mono", sh(["ffprobe", "-v", "error", "-show_entries",
          "stream=codec_name,sample_rate,channels", "-of", "csv=p=0", p]).stdout.strip() == "mp3,22050,1")
    rep = open(os.path.join(out, "report.txt")).read()
    heads = {nm: float(h) for nm, h in re.findall(r"^\s*\d+ (\w+)\s+.*\s(-?[\d.]+)$", rep, re.M)}
    check("report lists the headroom of every sound; the limiting sound has the least",
          len(heads) == 4 and min(heads, key=heads.get) == "Delta" and heads["Delta"] >= 0, rep)
    src_text = open(TOOL).read()
    check("tool source has no limiter, compressor or loudnorm",
          not re.search(r"alimiter|acompressor|loudnorm|dynaudnorm|compand", src_text))
    check("report compares with stock sound 8 (-23.5 LUFS)", "stock sound 8" in rep and "-23.5" in rep)
    # --target: lowering works, every sound follows; raising is refused
    auto = target
    out3 = os.path.join(tmp, "out3")
    r3 = run_tool(man, src, out3, "--target", str(auto - 3))
    rep3 = open(os.path.join(out3, "report.txt")).read() if r3.returncode == 0 else ""
    m3 = re.search(r"common target (-?[\d.]+) LUFS", rep3)
    check("--target below the automatic one is accepted", r3.returncode == 0 and m3 and abs(float(m3.group(1)) - (auto - 3)) < 0.01, r3.stderr)
    if r3.returncode == 0:
        ll = [loudness(os.path.join(out3, f"{i + 1:02d}-{names[i]}.mp3")) for i in range(4)]
        check("--target lowered: all sounds follow within 0.5 LU, peaks <= -2 dBTP",
              all(abs(l - (auto - 3)) <= 0.5 and t <= -2.0 for l, t in ll), str(ll))
    r4 = run_tool(man, src, os.path.join(tmp, "out4"), "--target", str(auto + 1))
    check("--target above the automatic one is refused (would need limiting)",
          r4.returncode != 0 and "needs limiting" not in r4.stderr and "would need limiting" in r4.stderr, r4.stderr)
    r5 = run_tool(man, src, os.path.join(tmp, "out5"), "--target", f"{auto:.2f}")
    check("--target equal to the automatic one (rounded) is accepted or refused only by rounding",
          r5.returncode == 0 or "would need limiting" in r5.stderr)

    # full flash image from a fake golden, other bytes unchanged
    gold = os.path.join(tmp, "gold.bin")
    g = os.urandom(0x1000000)
    open(gold, "wb").write(g)
    out2 = os.path.join(tmp, "out2")
    r = subprocess.run([sys.executable, TOOL, "--manifest", man, "--sounds", src, "--out", out2, "--golden", gold],
                       capture_output=True, text=True)
    fl = open(os.path.join(out2, "flash-with-voice.bin"), "rb").read()
    check("flash image: region replaced, every other byte as golden",
          r.returncode == 0 and len(fl) == len(g) and fl[:0x12A000] == g[:0x12A000]
          and fl[0x12A000:0x6C0000] == img and fl[0x6C0000:] == g[0x6C0000:])
    check("flashrom layout has the single VOICE region",
          open(os.path.join(out2, "flash-layout-voice.txt")).read() == "0012a000:006bffff VOICE\n")
    check("golden file untouched", open(gold, "rb").read() == g)

    # refusals
    def refuse(name, rows, text_ok=None, srcdir=src):
        m = os.path.join(tmp, "r.tsv")
        open(m, "w").write("\n".join(rows) + ("\n" if rows else ""))
        rr = run_tool(m, srcdir, os.path.join(tmp, "rout"))
        check("refuses " + name, rr.returncode != 0 and "REFUSED" in rr.stderr
              and (text_ok is None or text_ok in rr.stderr), rr.stderr)

    A = ("a.wav", dig["a.wav"])
    refuse("a wrong SHA-256", [row(1, "X", "a.wav", "0" * 64, True)], "SHA-256")
    refuse("a name over 15 bytes", [row(1, "A" * 16, *A, True)], "at most 15")
    refuse("a non ASCII name", [row(1, "café", *A, True)], "ASCII")
    refuse("count 0", ["# nothing"], "need 1..32")
    refuse("count 33", [row(i, f"S{i}", *A, i == 1) for i in range(1, 34)], "need 1..32")
    refuse("no default", [row(1, "X", *A), row(2, "Y", *A)], "need exactly one")
    refuse("two defaults", [row(1, "X", *A, True), row(2, "Y", *A, True)], "need exactly one")
    # sound over 5 minutes (low rate mono source keeps the file small)
    make_source(os.path.join(src, "long.wav"), "sine=f=300:r=8000", 301, 8000, 1)
    refuse("a sound over 5 min", [row(1, "Long", "long.wav", sha(os.path.join(src, "long.wav")), True)], "limit")
    # total too big (build_region directly with synthetic frames)
    fake = bytes([0xFF, 0xF3, 0xA0, 0xC0]) + bytes(200000)
    try:
        mv.build_region([(f"S{i}", fake) for i in range(32)], fake, 1)
        check("refuses a total over 0x586700", False)
    except mv.Refuse as e:
        check("refuses a total over 0x586700", "over" in str(e), str(e))
    # exactly at the limit is accepted
    room = 0x586700 - 0x400
    sil_b = bytes([0xFF, 0xF3, 0xA0, 0xC0]) + bytes(100)
    snd = bytes([0xFF, 0xF3, 0xA0, 0xC0]) + bytes(room - len(sil_b) - 4)
    try:
        edge = mv.build_region([("Edge", snd)], sil_b, 1)
        check("accepts a file of exactly 0x586700 bytes", len(edge) == 0x596000 and u32(edge, 0x1A4) == room)
    except mv.Refuse as e:
        check("accepts a file of exactly 0x586700 bytes", False, str(e))

if fails:
    print(f"check_make_voice: {fails} FAILED")
    sys.exit(1)
print("check_make_voice: all passed")
