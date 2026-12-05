#!/usr/bin/env -S uv run --script
# /// script
# requires-python = ">=3.10"
# dependencies = []
# ///
"""End to end test of the asset reader, the display modes and the settings
store without hardware: tools/tbx.py talks over a pseudo terminal to
build/host_store, which runs the firmware's flash access layer, asset
reader, player, settings store and command code on a simulated 16 MiB
flash (test/host_store.c).

The flash image is the one tools/make-flash-patch.py makes for the unit:
the golden dump, build/timebox-ownhost.bin in the PROG1 slot, the file table with
PROG and PROG1 swapped.

Run 1: FILES (14 entries as in the golden table, the swapped table's
CRC32, 164 animations), SETTINGS (defaults, nothing stored), PLAY of
three animations (MOVIE 5, GIF 0, ALARM 0) with refusals in between
(no such animation, no such file, a file without animations), MODE text,
MODE clock, a bad mode, the settings saved once the (shortened) save
rules allow it, SETTINGS RESET, raw command lines with bad arguments.
After it:
  * the flash image: every byte outside the settings region
    0xC1C000..0xC1FFFF equals the image before; the region holds valid
    records (parsed here independently) whose newest equals the defaults
  * the UART2 stream, parsed like the GD32 (test/check_wire.py) and every
    frame decoded with a model of the GD32 decoder that drops appends
    beyond its palette capacity: the animation frames on the wire show,
    in order and looping, the pictures of the three animations as decoded
    here from the golden dump with an independent copy of the split rule;
    then the scrolling text frames
  * the stage 1 stubs saw IRQs off at the CPU and in 0x401000 on every
    call and no bad arguments
  * the animation index (on the heap only in the anim mode): built at
    boot and freed (mode clock), built again for PLAY, kept for the next
    PLAYs, freed for MODE text: two allocations, none left at the end
Run 2 on the image run 1 left: SETTINGS shows the saved record (seq,
values), FILES the same table: the settings survive a restart; MODE anim
builds the index again (two allocations, one left at the end).
Run 3 on the image run 1 left with the heap refusing everything after the
boot: FILES still counts 164 animations (kept from the boot build), PLAY
answers "@@PLAY err noroom", no animation frame is sent.

Usage: check_store.py   (after building build/host_store and the firmware)
Exit code 0 when everything passes.
"""
import importlib.util
import os
import struct
import subprocess
import sys
import tempfile
import time
import zlib
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
SIM = ROOT / "firmware" / "build" / "host_store"
TBX = ROOT / "tools" / "tbx.py"
BIN = ROOT / "firmware" / "build" / "timebox-ownhost.bin"
STORE_LO, STORE_HI = 0xC1C000, 0xC20000

failures = 0


# the settings record of the defaults (version 12, plan 24: alarms 1 and 2 in use with a 9 min
# snooze, 3..10 free at 55..118, the holiday mask 0x3FF with its high byte at 119)
DEFAULT_RECORD = bytes([12, 6, 0, 0, 0, 1, 0, 0, 55, 0, 1, 240, 0,
                        0, 7, 0, 0x1F, 8, 39, 1, 9, 0, 9, 0, 0x60, 8, 39, 1, 9,
                        1, 0, 0, 0, 0, 255, 255, 255, 0,
                        0, 1, 0x28, 0x05, 0xA4, 0x01,
                        0, 0, 0, 0, 0xFF, 0, 0, 0, 0, 0,
                        1] + [0, 7, 0, 0x1F, 8, 39, 0, 9] * 8 + [3])
# the same defaults as a version 11 record (55 bytes, a backup of older firmware)
DEFAULT_V11 = bytes([11, 6, 0, 0, 0, 1, 0, 0, 55, 0, 1, 240, 0,
                     0, 7, 0, 0x1F, 8, 39, 0, 0, 0, 9, 0, 0x60, 8, 39, 0, 0,
                     1, 0, 0, 0, 0, 255, 255, 255, 0,
                     0, 1, 0x28, 0x05, 0xA4, 0x01,
                     0, 0, 0, 0, 3, 0, 0, 0, 0, 0,
                     1])

def check(cond, msg):
    global failures
    print(("ok   " if cond else "FAIL ") + msg, flush=True)
    if not cond:
        failures += 1


def load(name, path):
    spec = importlib.util.spec_from_file_location(name, path)
    mod = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(mod)
    return mod


mfp = load("mfp", ROOT / "tools" / "make-flash-patch.py")
wire = load("check_wire", ROOT / "firmware" / "test" / "check_wire.py")


def tbx(pty, *args, timeout=40):
    r = subprocess.run([sys.executable, "-I", str(TBX), "--port", pty, *args],
                       capture_output=True, text=True, timeout=timeout)
    for line in (r.stdout + r.stderr).splitlines():
        print("     | " + line)
    return r.returncode, r.stdout + r.stderr


def raw_lines(pty, lines, wait=1.0):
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


def fields(text):
    out = {}
    for w in text.split():
        k, eq, v = w.partition("=")
        if eq:
            out[k] = v
    return out


def reply(out, prefix):
    return next((ln.strip() for ln in out.splitlines() if ln.startswith(prefix)), "")


def start(image_in, image_out, stream_out, env=None):
    sim = subprocess.Popen([str(SIM), image_in, image_out, stream_out], stdin=subprocess.PIPE,
                           stdout=subprocess.PIPE, stderr=subprocess.PIPE, text=True,
                           env=None if env is None else {**os.environ, **env})
    first = sim.stdout.readline().split()
    if len(first) != 2 or first[0] != "PTY":
        sim.kill()
        raise SystemExit(f"host_store did not start: {first} {sim.stderr.read()}")
    return sim, first[1]


def stop(sim, pty):
    fd = os.open(pty, os.O_WRONLY | os.O_NOCTTY)
    os.write(fd, b"@@SIM END")
    os.close(fd)
    out, err = sim.communicate(timeout=20)
    print("     " + out.strip())
    if err.strip():
        print("     stderr: " + err.strip())
    return fields(out)


# ---- independent decoding of the golden animations ----------------------------------------

def bpp(n):
    return wire.bpp(n)


def stream_frames(img, hdr):
    """Frames (offset, bytes) of the stream whose header page is at hdr
    (only the 'u32 end, frames from +0x100' flavour occurs in the dump)."""
    end = hdr + struct.unpack_from("<I", img, hdr)[0]
    a, out = hdr + 0x100, []
    while a < end:
        ln = img[a + 1] | img[a + 2] << 8
        out.append((a, bytes(img[a:a + ln])))
        a += ln
    return out


def split(frames):
    """README "Animations": a new one at the first flag 0 frame and at
    every flag 0 frame whose time differs from the previous frame's."""
    anims, prev_t = [], None
    for a, f in frames:
        t = (f[3] | f[4] << 8) or 500
        if f[5] == 0 and (not anims or t != prev_t):
            anims.append([])
        if anims:
            anims[-1].append(f)
        prev_t = t
    return anims


def pictures(frames):
    """RGB pictures of an animation's frames, palette kept across frames."""
    out, pal = [], []
    for f in frames:
        n = f[6] if f[5] else (f[6] or 256)
        cols = [tuple(f[7 + 3 * i:10 + 3 * i]) for i in range(n)]
        pal = cols if f[5] == 0 else pal + cols
        b, p = bpp(len(pal)), 7 + 3 * n
        px = []
        for i in range(256):
            v = 0
            for k in range(b):
                bit = b * i + k
                v |= (f[p + (bit >> 3)] >> (bit & 7) & 1) << k
            px.append(pal[v])
        out.append(tuple(px))
    return out


class GD32:
    """pix_decode_divoom_frame 0x08000E10: replace or append, capacity 2n
    (64 below 16 colours, 256 at most), an append beyond it is dropped."""

    def __init__(self):
        self.pal, self.cap, self.dropped = None, 0, 0

    def decode(self, f):
        n = f[6]
        if f[5] == 0:
            n = n or 256
            self.pal = [tuple(f[7 + 3 * i:10 + 3 * i]) for i in range(n)]
            self.cap = 0x40 if 2 * n < 0x20 else min(0x100, 2 * n)
        else:
            if self.pal is None or len(self.pal) + n > self.cap:
                self.dropped += 1
                return None
            self.pal = self.pal + [tuple(f[7 + 3 * i:10 + 3 * i]) for i in range(n)]
        b, p = bpp(len(self.pal)), 7 + 3 * n
        px = []
        for i in range(256):
            v = 0
            for k in range(b):
                bit = b * i + k
                v |= (f[p + (bit >> 3)] >> (bit & 7) & 1) << k
            px.append(self.pal[v] if v < len(self.pal) else None)
        return tuple(px)


def parse_store(img):
    """Records of the settings region: (seq, payload) of the valid ones."""
    recs = []
    for p in range(STORE_LO, STORE_HI, 256):
        b = img[p:p + 256]
        magic, seq, ln, inv = struct.unpack_from("<IIHH", b, 0)
        if magic != 0x31534254 or ln ^ inv != 0xFFFF or ln > 240 or not seq:
            continue
        if zlib.crc32(b[:12 + ln]) != struct.unpack_from("<I", b, 12 + ln)[0]:
            continue
        recs.append((seq, bytes(b[12:12 + ln])))
    return sorted(recs)


def main():
    golden = mfp.load_golden(mfp.GOLDEN)
    img0 = mfp.make_patch(golden, BIN.read_bytes())
    movie = split(stream_frames(img0, 0xAC0000))
    gif = split(stream_frames(img0, 0xE000))
    alarm = split(stream_frames(img0, 0xC60000 + 0x2B0000))
    check(len(movie) == 162 and len(gif) == 1 and len(alarm) == 1,
          f"independent split: MOVIE {len(movie)}, GIF {len(gif)}, ALARM {len(alarm)} animations")
    expect = [("MOVIE 5", pictures(movie[5])), ("GIF 0", pictures(gif[0])),
              ("ALARM 0", pictures(alarm[0]))]

    with tempfile.TemporaryDirectory() as tmp:
        f_in, f_out, f_wire = (os.path.join(tmp, n) for n in ("in.bin", "out.bin", "uart2.bin"))
        Path(f_in).write_bytes(img0)

        print("== run 1")
        sim, pty = start(f_in, f_out, f_wire)
        try:
            rc, out = tbx(pty, "log", "--seconds", "0.5")
            rc, out = tbx(pty, "files")
            r = reply(out, "@@FILES ")
            f = fields(r)
            rows = [ln for ln in out.splitlines() if ln.startswith("@@FILE ")]
            check(rc == 0 and f.get("n") == "14" and f.get("crc") == "3779be99" and
                  f.get("anims") == "164" and f.get("frames") == "3839" and
                  f.get("streams") == "3" and f.get("longest") == "480",
                  "files: 14 entries, swapped table CRC32 3779be99, 164 animations, "
                  "3839 frames, longest 480 bytes")
            want_rows = {
                "MOVIE": "off=00ac0000 resv=00160000 used=00160000 flag=1 anims=162",
                # the swap renames; the flag bytes stay with the slots
                "PROG": "off=007a0000 resv=000df000 used=000d26b0 flag=1 anims=0",
                "PROG1": "off=006c0000 resv=000df000 used=000d26b0 flag=0 anims=0",
                "GIF": "off=0000e000 resv=00008000 used=00008000 flag=0 anims=1",
                "ALARM": "off=00c60000 resv=00300000 used=00300000 flag=1 anims=1",
                "DIVM": "off=00f60000 resv=000a0000 used=00080000 flag=1 anims=0",
            }
            got_rows = {ln.split()[2]: " ".join(ln.split()[3:]) for ln in rows}
            check(len(rows) == 14 and all(got_rows.get(k) == v for k, v in want_rows.items()),
                  "file rows as in the swapped golden table")
            rc, out = tbx(pty, "settings")
            f = fields(reply(out, "@@SETTINGS"))
            check(rc == 0 and f.get("bright") == "6" and f.get("mode") == "clock" and
                  f.get("seq") == "0" and f.get("anim") == "MOVIE:0" and f.get("saved") == "yes" and
                  f.get("musicdisp") == "clock" and f.get("version") == "0",
                  "settings: defaults, nothing stored yet (version=0), music display clock")

            rc, out = tbx(pty, "play", "MOVIE", "5")
            f = fields(reply(out, "@@PLAY"))
            check(rc == 0 and "@@PLAY ok MOVIE 5" in out and
                  f.get("frames") == str(len(movie[5])), "play MOVIE 5")
            time.sleep(2.5)
            rc, out = tbx(pty, "play", "MOVIE", "999")
            check(rc == 1 and "@@PLAY err noanim MOVIE 999 count=162" in out, "no MOVIE 999")
            rc, out = tbx(pty, "play", "PIC", "0")
            check(rc == 1 and "@@PLAY err noanim PIC 0 count=0" in out, "PIC has none")
            rc, out = tbx(pty, "play", "GIF", "0")
            check(rc == 0 and "@@PLAY ok GIF 0" in out, "play GIF 0")
            time.sleep(1.5)
            rc, out = tbx(pty, "play", "ALARM", "0")
            check(rc == 0 and "@@PLAY ok ALARM 0" in out, "play ALARM 0")
            time.sleep(3.0)
            rc, out = tbx(pty, "mode", "text")
            check(rc == 0 and "@@MODE ok text" in out, "mode text")
            time.sleep(1.5)
            rc, out = tbx(pty, "-v", "status")
            check(rc == 0 and "page=text" in out, "status: page text")
            rc, out = tbx(pty, "mode", "clock")
            check(rc == 0 and "@@MODE ok clock" in out, "mode clock")
            got = raw_lines(pty, ["@@TBX MODE bogus", "@@TBX PLAY FOO 1", "@@TBX PLAY MOVIE",
                                  "@@TBX PLAY MOVIE x", "@@TBX MODE", "@@TBX SETTINGS NOW",
                                  "@@TBX FILES all"])
            check(got == ["@@MODE err unknown bogus", "@@PLAY err nofile FOO",
                          "@@ERR args PLAY", "@@ERR args PLAY", "@@ERR args MODE",
                          "@@ERR args SETTINGS", "@@ERR args FILES"], f"error replies: {got}")
            time.sleep(3.0)
            rc, out = tbx(pty, "settings")
            f = fields(reply(out, "@@SETTINGS"))
            check(rc == 0 and f.get("mode") == "clock" and f.get("anim") == "ALARM:0" and
                  f.get("saved") == "yes" and int(f.get("seq", "0")) >= 1 and f.get("version") == "12",
                  f"settings saved: seq {f.get('seq')}, mode clock, anim ALARM:0, version=12 (the stored record's)")
            seq_before = int(f.get("seq", "0"))
            rc, out = tbx(pty, "settings", "reset")
            f = fields(reply(out, "@@SETTINGS"))
            check(rc == 0 and "@@SETTINGS reset " in out and f.get("mode") == "clock" and
                  f.get("anim") == "MOVIE:0" and f.get("saved") == "no", "settings reset")
            time.sleep(3.5)
            rc, out = tbx(pty, "settings")
            f = fields(reply(out, "@@SETTINGS"))
            seq1 = int(f.get("seq", "0"))
            check(rc == 0 and f.get("saved") == "yes" and seq1 > seq_before,
                  f"defaults saved: seq {seq1}")
            # plan 21: the backup with the real settings and store: dump the defaults, change two
            # settings, load the dump back: the defaults again, applied and saved by the save rule
            rc, out = tbx(pty, "settings", "dump")
            hex_d = next((ln.strip() for ln in out.splitlines() if ln.startswith("@@SETTINGS dump=")),
                         "").partition("=")[2]
            check(rc == 0 and hex_d == DEFAULT_RECORD.hex().upper(), f"settings dump: the default record: {hex_d}")
            tbx(pty, "face", "3")
            tbx(pty, "vis", "4", "rainbow")
            rc, out = tbx(pty, "face")
            check("@@FACE face=3 name=analogue count=6 night=0" in out, "face 3 set")
            rc, out = tbx(pty, "settings", "load", hex_d)
            check(rc == 0 and "@@SETTINGS ok loaded version 12" in out and len(hex_d) == 240,
                  "settings load: the defaults back (120 bytes)")
            rc, out = tbx(pty, "face")
            check("@@FACE face=0 name=digits count=6 night=0" in out, "settings load: face 0 again")
            rc, out = tbx(pty, "vis")
            check("@@VIS style=0 name=bars count=12 colour=clock" in out, "settings load: visualiser defaults again")
            rc, out = tbx(pty, "settings", "load", "09" + hex_d[2:88])
            check(rc == 0 and "@@SETTINGS ok loaded version 9" in out, "settings load: a version 9 record (44 bytes)")
            # plan 23: auto connect off, then a version 10 backup (54 bytes): it loads with auto connect on
            rc, out = tbx(pty, "autoconn", "off")
            check(rc == 0 and "@@AUTOCONN off" in out, "autoconn off")
            rc, out = tbx(pty, "settings", "dump")
            check(rc == 0 and "@@SETTINGS dump=" + hex_d[:108] + "00" + hex_d[110:] in out,
                  "settings dump: auto connect 0 at byte 54")
            rc, out = tbx(pty, "settings", "load", "0A" + hex_d[2:108])
            check(rc == 0 and "@@SETTINGS ok loaded version 10" in out, "settings load: a version 10 record (54 bytes)")
            rc, out = tbx(pty, "autoconn")
            check(rc == 0 and "@@AUTOCONN on" in out, "settings load: a version 10 record turns auto connect on")
            # plan 24: a backup of older firmware (version 11, 55 bytes) restores; dumped again it is version 12
            # with alarms 1 and 2 in use, the backup's mask 3 (then every alarm) as 0x3FF: the defaults
            rc, out = tbx(pty, "settings", "load", DEFAULT_V11.hex())
            check(rc == 0 and "@@SETTINGS ok loaded version 11" in out, "settings load: a version 11 backup (55 bytes)")
            rc, out = tbx(pty, "settings", "dump")
            check(rc == 0 and "@@SETTINGS dump=" + hex_d in out,
                  "settings dump after it: the version 12 defaults (the backup's holiday mask 3 is every alarm)")
            rc, out = tbx(pty, "settings", "load", hex_d)
            check(rc == 0 and "@@SETTINGS ok loaded version 12" in out, "settings load: the version 12 defaults again")
            rc, out = tbx(pty, "settings", "load", "0A00")
            check(rc == 1 and "@@SETTINGS err record" in out, "settings load: a short record refused")
            time.sleep(3.5)
            rc, out = tbx(pty, "settings")
            f = fields(reply(out, "@@SETTINGS"))
            check(rc == 0 and f.get("saved") == "yes" and int(f.get("seq", "0")) > seq1,
                  f"the loaded settings are saved: seq {f.get('seq')} after {seq1}")
            seq1 = int(f.get("seq", "0"))
            rc, out = tbx(pty, "log", "--seconds", "1.2")
            check("hb: sim up" in out, "log")
        finally:
            if sim.poll() is None:
                stats = stop(sim, pty)
            else:
                stats = {}
        check(stats.get("bad_irq") == "0" and stats.get("bad_args") == "0" and
              stats.get("irq_mask") == "00180000" and stats.get("cpsr_i") == "0",
              "every stage 1 call with IRQs off at the CPU and in 0x401000, restored after")
        check(stats.get("frames_bad") == "0" and stats.get("frames_encoded") == "0" and
              stats.get("refused") == "0" and stats.get("errors") == "0",
              "no bad, re-encoded or refused frames, no flash errors")
        check(stats.get("heap_allocs") == "2" and stats.get("heap_blocks") == "0",
              f"animation index: built at boot and for PLAY, freed after "
              f"(allocations {stats.get('heap_allocs')}, left {stats.get('heap_blocks')})")

        img1 = Path(f_out).read_bytes()
        diff = [i for i in range(0, len(img0), 4096) if img0[i:i + 4096] != img1[i:i + 4096]]
        outside = [i for i in diff if not STORE_LO <= i < STORE_HI]
        check(len(img1) == len(img0) and not outside,
              f"only the settings region changed (sectors {[hex(i) for i in diff]})")
        check(img1[:STORE_LO] == img0[:STORE_LO] and img1[STORE_HI:] == img0[STORE_HI:],
              "every byte outside 0xC1C000..0xC1FFFF equals the image before")
        recs = parse_store(img1)
        newest = recs[-1] if recs else (0, b"")
        check(len(recs) == seq1 and newest[0] == seq1 and newest[1] == DEFAULT_RECORD,
              f"store parsed here: {len(recs)} records, newest seq {newest[0]} = defaults "
              f"{newest[1].hex()}")

        # the UART2 stream
        stream = Path(f_wire).read_bytes()
        packets = wire.parse(stream, 0)
        gd, shown = GD32(), []
        for t, payload in packets:
            if t == 0:
                shown.append((payload, gd.decode(payload)))
        check(gd.dropped == 0 and all(p is not None and None not in p for _, p in shown),
              f"{len(shown)} frames on the wire, the GD32 model decodes every one")
        seg, k, counts, other, stray = 0, 0, [0, 0, 0], 0, 0
        for payload, pic in shown:
            if seg < 3 and pic == expect[seg][1][k % len(expect[seg][1])]:
                counts[seg] += 1
                k += 1
            elif seg + 1 < 3 and pic == expect[seg + 1][1][0] and counts[seg]:
                seg, k = seg + 1, 1
                counts[seg] += 1
            elif payload[6] in (2, 4) and payload[5] == 0 and len(payload) in (45, 83):
                other += 1
                seg = 3 if counts[2] else seg
            else:
                stray += 1
        names = ", ".join(f"{expect[i][0]} {counts[i]}" for i in range(3))
        check(stray == 0 and all(c >= 2 for c in counts) and counts[0] >= len(expect[0][1]),
              f"animation frames in order and looping: {names}; then {other} text / clock "
              f"frames; {stray} unexpected")

        print("== run 2: restart on the flash run 1 left")
        f_out2 = os.path.join(tmp, "out2.bin")
        sim, pty = start(f_out, f_out2, f_wire)
        try:
            rc, out = tbx(pty, "settings")
            f = fields(reply(out, "@@SETTINGS"))
            check(rc == 0 and f.get("seq") == str(seq1) and f.get("mode") == "clock" and
                  f.get("bright") == "6" and f.get("anim") == "MOVIE:0" and f.get("saved") == "yes" and
                  f.get("version") == "12",
                  f"settings read back after the restart: seq {f.get('seq')}, version=12 (the loaded record's)")
            rc, out = tbx(pty, "mode", "anim")
            check(rc == 0 and "@@MODE ok anim" in out, "mode anim")
            time.sleep(3.0)
            rc, out = tbx(pty, "settings")
            f = fields(reply(out, "@@SETTINGS"))
            check(f.get("mode") == "anim" and f.get("seq") == str(seq1 + 1),
                  "mode anim saved as the next record")
        finally:
            if sim.poll() is None:
                stats = stop(sim, pty)
        check(stats.get("heap_allocs") == "2" and stats.get("heap_blocks") == "1",
              f"run 2: index built at boot, freed, built for MODE anim "
              f"(allocations {stats.get('heap_allocs')}, left {stats.get('heap_blocks')})")
        img2 = Path(f_out2).read_bytes()
        check(img2[:STORE_LO] == img0[:STORE_LO] and img2[STORE_HI:] == img0[STORE_HI:],
              "run 2: every byte outside the settings region still equals the image")
        recs = parse_store(img2)
        check(recs and recs[-1][0] == seq1 + 1 and recs[-1][1][2] == 1,
              "run 2: newest record mode anim")

        print("== run 3: no heap for the animation index after the boot")
        f_out3 = os.path.join(tmp, "out3.bin")
        sim, pty = start(f_out, f_out3, f_wire, {"HOST_STORE_HEAP_REFUSE": "1"})
        stats = {}
        try:
            rc, out = tbx(pty, "files")
            f = fields(reply(out, "@@FILES "))
            check(rc == 0 and f.get("anims") == "164" and f.get("frames") == "3839",
                  "run 3: files counts 164 animations without the index")
            rc, out = tbx(pty, "play", "MOVIE", "5")
            check(rc == 1 and "@@PLAY err noroom MOVIE 5" in out, "run 3: play refused: noroom")
            time.sleep(1.0)
        finally:
            if sim.poll() is None:
                stats = stop(sim, pty)
        check(stats.get("frames_raw") == "0" and stats.get("frames_encoded") == "0" and
              stats.get("heap_blocks") == "0" and stats.get("heap_allocs") == "1" and
              stats.get("heap_refused") == "1",
              f"run 3: no frame sent, nothing left on the heap (allocations "
              f"{stats.get('heap_allocs')}, refused {stats.get('heap_refused')})")

    print()
    if failures:
        print(f"check_store: {failures} check(s) FAILED")
        sys.exit(1)
    print("check_store: assets, display modes and the settings store work end to end")


if __name__ == "__main__":
    main()
