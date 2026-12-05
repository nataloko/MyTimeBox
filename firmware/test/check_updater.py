#!/usr/bin/env -S uv run --script
# /// script
# requires-python = ">=3.9"
# dependencies = []
# ///
"""End to end test of the updater without hardware: tools/update.py talks
over a pseudo terminal to build/host_upd, which runs the firmware's own
protocol code (platform/updproto.c) on a simulated 16 MiB flash.

The simulated flash starts as the golden dump (read only, never written;
its PROG1 slot holds the vendor program, so the update really changes the
slot), or as pseudo random bytes if the dump is not there. Scenarios:

  1. codec: update.py's frame encoder and CRC32 against fixed bytes
  2. --dry-run: READY, slot CRC, the sectors an update would write, ABORT;
     the flash must be unchanged
  3. update of build/timebox-ownhost.bin (compare first, the default): only the
     sectors whose CRC32 differs are erased and written (until plan 20
     M8.4, with the golden slot, which holds the stock PROG, the sectors
     inside the BBLib2 ranges of a BT=1 image already matched); slot =
     padded image, the rest of the flash unchanged, new banner reported
  4. --full update with link faults: a corrupted byte in an ERASE frame
     and in a WRITE payload (NAK crc, retry) and a lost byte in a WRITE
     frame (frame gap timeout, host timeout, retry); same results
  5. skip path: the same image again on the flash of 4: no ERASE, no
     WRITE, whole slot CRC and REBOOT; flash unchanged
  6. changed image (two sectors differ: the build id in the header and
     one byte further on) with a corrupted byte in a CRC frame: exactly
     those two sectors erased and written
  7. protocol rules with raw frames: out of bounds and unaligned ranges
     refused, REBOOT without or with a wrong CRC refused, ABORT after a
     change refused, a repeated sequence number answered without running
     again; only the one erased sector changed
  8. slot independence (plan 11): the simulator with slot B (0x9E0000)
     running; READY names it, raw frames erase, write and CRC there, the
     whole slot CRC and REBOOT; only slot B changed, slot A and the rest
     of the flash as before (update.py itself is the separate --bt task)
Each update reports the bytes it moved over the link; the 115200 baud
wire time of those bytes is printed as the timing estimate.

Usage: check_updater.py   (after build.sh and building build/host_upd)
Exit code 0 when everything passes.
"""
import importlib.util
import os
import random
import re
import struct
import subprocess
import sys
import time
import zlib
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
SIM = BUILD / "host_upd"
IMAGE = BUILD / "timebox-ownhost.bin"
IMAGE2 = BUILD / "sim-image2.bin"
GOLDEN = find_dump()
UPDATE = ROOT / "tools" / "update.py"
FLASH_IN = BUILD / "sim-flash-in.bin"
FLASH_OUT = BUILD / "sim-flash-out.bin"
FLASH_SIZE = 16 << 20

failures = 0


def check(cond, msg):
    global failures
    print(("ok   " if cond else "FAIL ") + msg, flush=True)
    if not cond:
        failures += 1


def load_update():
    spec = importlib.util.spec_from_file_location("update_tool", UPDATE)
    mod = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(mod)
    return mod


up = load_update()
S0, SN = up.SLOT_FLASH, up.SLOT_FLASH + up.SLOT_SIZE


def initial_flash() -> bytes:
    if GOLDEN.exists() and GOLDEN.stat().st_size == FLASH_SIZE:
        print(f"     simulated flash: {GOLDEN} (read only)")
        return GOLDEN.read_bytes()
    print("     simulated flash: pseudo random bytes (golden dump not found)")
    rnd = random.Random(1052)
    return bytes(rnd.getrandbits(8) for _ in range(FLASH_SIZE))


def start_sim(*args, flash_in=None):
    if flash_in is not None:
        FLASH_IN.write_bytes(flash_in)
    if FLASH_OUT.exists():
        FLASH_OUT.unlink()
    p = subprocess.Popen([str(SIM), str(FLASH_IN), str(FLASH_OUT), *map(str, args)],
                         stdout=subprocess.PIPE, stderr=subprocess.PIPE, text=True)
    first = p.stdout.readline().split()
    if len(first) != 2 or first[0] != "PTY":
        p.kill()
        raise SystemExit(f"host_upd did not start: {first}")
    return p, first[1]


sim_ops = {}   # counters of the last reset: erase64, erase4, writes, reads


def finish_sim(p, what):
    sim_ops.clear()
    try:
        _, err = p.communicate(timeout=20)
    except subprocess.TimeoutExpired:
        p.kill()
        _, err = p.communicate()
        check(False, f"{what}: simulator did not end (no reset)")
        return None
    for line in err.splitlines():
        print("     " + line)
        m = re.match(r"sim: reset; erase 64 KiB (\d+), 4 KiB (\d+), page writes (\d+), "
                     r"reads (\d+)", line)
        if m:
            sim_ops.update(zip(("erase64", "erase4", "writes", "reads"), map(int, m.groups())))
    check(p.returncode == 0, f"{what}: simulator exit code {p.returncode} (0 = reset, "
          "nothing outside the slot touched)")
    return FLASH_OUT.read_bytes() if FLASH_OUT.exists() else None


def wire_s(stdout):
    """the 115200 baud wire time update.py reports for the bytes it moved"""
    for line in stdout.splitlines():
        if "s of wire time" in line:
            return float(line.split("received in update mode and before: ")[1].split()[0])
    return None


def run_update(pty, *args, timeout=180, image=IMAGE):
    cmd = [sys.executable, "-I", str(UPDATE), str(image), "--port", pty, "--boot-wait", "5",
           *args]
    r = subprocess.run(cmd, capture_output=True, text=True, timeout=timeout)
    for line in r.stdout.splitlines():
        print("     | " + line)
    return r


def test_codec():
    print("== codec")
    f = up.encode_frame(up.WRITE, 0x1234, 0x1000, 4, 0, b"\x01\x02\x03\x04")
    body = b"TBXF" + bytes([3, 0, 0x34, 0x12]) + struct.pack("<III", 0x1000, 4, 0) + \
        b"\x01\x02\x03\x04"
    check(f[:-4] == body and f[-4:] == struct.pack("<I", zlib.crc32(body)),
          "WRITE frame layout: magic, type, flags, seq, off, len, arg, payload, CRC32 LE")
    check(up.crc32(b"123456789") == 0xCBF43926, "CRC32('123456789') = cbf43926")
    check(len(up.encode_frame(up.PING, 1)) == 24, "PING frame is 24 bytes")
    r = up.parse_ready("@@READY v1 slot=007a0000 size=000df000 page=4096 build=x-1")
    check(r == {"version": "v1", "slot": "007a0000", "size": "000df000", "page": "4096",
                "build": "x-1"}, f"READY parse {r}")
    img = IMAGE.read_bytes()
    check(up.build_id_of(img) != "?", f"image header build id {up.build_id_of(img)}")


def test_dry_run(flash0):
    print("== --dry-run")
    p, pty = start_sim(flash_in=flash0)
    r = run_update(pty, "--dry-run")
    out = finish_sim(p, "dry run")
    check(r.returncode == 0, f"update.py --dry-run exit code {r.returncode}")
    check("different" in r.stdout and "an update would erase" in r.stdout and
          "ABORT accepted" in r.stdout,
          "dry run reports the slot differs, what an update would do, ABORT accepted")
    check(out == flash0, "flash unchanged by a dry run")


def padded_of(image):
    return image + b"\xff" * (up.SLOT_SIZE - len(image))


def changed_sectors(a, b):
    return [o for o in range(0, up.SLOT_SIZE, up.SECTOR) if a[o:o + up.SECTOR] != b[o:o + up.SECTOR]]


def check_result(r, out, flash0, image, what, el):
    check(r.returncode == 0, f"{what}: update.py exit code {r.returncode} ({el:.1f} s in the "
          f"simulator, {wire_s(r.stdout)} s of wire time at 115200 baud)")
    check("verify: slot CRC32" in r.stdout and "REBOOT accepted" in r.stdout,
          f"{what}: slot CRC verified, REBOOT accepted")
    check(f"banner build {up.build_id_of(image)} (as expected)" in r.stdout and
          "selftest: 8 of 8 passed" in r.stdout, f"{what}: new boot reported with the expected build")
    if out is not None:
        check(out[S0:SN] == padded_of(image), f"{what}: slot equals the padded image")
        check(out[:S0] == flash0[:S0] and out[SN:] == flash0[SN:],
              f"{what}: every byte outside the slot unchanged")


def test_compare(flash0):
    print("== update, compare first (default), from the golden slot")
    image = IMAGE.read_bytes()
    padded = padded_of(image)
    diff = changed_sectors(flash0[S0:SN], padded)
    blank = b"\xff" * up.SECTOR
    nonblank = [o for o in range(0, up.SLOT_SIZE, up.SECTOR) if padded[o:o + up.SECTOR] != blank]
    p, pty = start_sim(flash_in=flash0)
    t = time.monotonic()
    r = run_update(pty)
    el = time.monotonic() - t
    out = finish_sim(p, "compare update")
    check_result(r, out, flash0, image, "compare update", el)
    check(f"and {len(diff)} of {up.SLOT_SIZE // up.SECTOR} sectors differ" in r.stdout,
          f"compare found the {len(diff)} sectors that differ ({len(nonblank)} not blank "
          f"in the image, {len(set(nonblank) - set(diff))} of them already equal)")
    check(sim_ops.get("erase64", -1) + sim_ops.get("erase4", -1) <= len(diff) and
          sim_ops.get("erase4", 0) + 16 * sim_ops.get("erase64", 0) == len(diff),
          f"only those sectors erased: {sim_ops}")
    return out


def test_update(flash0):
    print("== --full update with link faults")
    image = IMAGE.read_bytes()
    # bytes after READY: PING 24, then 14 ERASE frames of 24 (25..360),
    # then WRITE frames of 4120: 361..4480, 4481..8600, 8601..
    p, pty = start_sim("--corrupt", 40, "--corrupt", 2000, "--drop", 10000, flash_in=flash0)
    t = time.monotonic()
    r = run_update(pty, "--full")
    el = time.monotonic() - t
    out = finish_sim(p, "full update")
    check(r.stdout.count("NAK crc") >= 2, "two corrupted frames answered NAK crc and retried")
    check("no answer" in r.stdout, "the frame with a lost byte timed out and was retried")
    check("erase: whole slot, 14 frames" in r.stdout and sim_ops.get("erase64") == 13 and
          sim_ops.get("erase4") == 15, f"--full erases the whole slot: {sim_ops}")
    check_result(r, out, flash0, image, "full update", el)
    return out


def test_skip(flash1):
    print("== skip path: the same image again")
    image = IMAGE.read_bytes()
    p, pty = start_sim(flash_in=flash1)
    t = time.monotonic()
    r = run_update(pty)
    el = time.monotonic() - t
    out = finish_sim(p, "skip")
    check_result(r, out, flash1, image, "skip", el)
    check("0 of 14 blocks and 0 of 223 sectors differ" in r.stdout and
          "erase: nothing, the slot already holds this image" in r.stdout,
          "every block equal: nothing to erase or write")
    check(sim_ops.get("erase64") == 0 and sim_ops.get("erase4") == 0 and
          sim_ops.get("writes") == 0, f"no erase, no page write on the device: {sim_ops}")
    check(out == flash1, "flash unchanged")


def test_changed(flash1):
    print("== changed image: two sectors differ, a corrupted CRC frame")
    image = bytearray(IMAGE.read_bytes())
    old_id = up.build_id_of(bytes(image))
    new_id = ("x" + old_id[1:]) if old_id[0] != "x" else ("y" + old_id[1:])
    image[len(up.HEADER):len(up.HEADER) + len(new_id)] = new_id.encode()
    image[0x15000] ^= 0xFF
    IMAGE2.write_bytes(bytes(image))
    # bytes after READY: PING 24, then the first block CRC frame 25..48
    p, pty = start_sim("--corrupt", 30, flash_in=flash1)
    t = time.monotonic()
    r = run_update(pty, image=IMAGE2)
    el = time.monotonic() - t
    out = finish_sim(p, "changed")
    check("NAK crc" in r.stdout, "corrupted CRC frame answered NAK crc and retried")
    check_result(r, out, flash1, bytes(image), "changed", el)
    check("2 of 14 blocks and 2 of 223 sectors differ" in r.stdout and
          "erase: 2 sectors that differ, 2 frames" in r.stdout and
          "write: 2 sectors, 8192 bytes" in r.stdout, "two sectors erased and written")
    check(sim_ops.get("erase4") == 2 and sim_ops.get("erase64") == 0,
          f"device erased two 4 KiB sectors: {sim_ops}")


def test_rules(flash0):
    print("== protocol rules (raw frames)")
    p, pty = start_sim(flash_in=flash0)
    link = up.Link(pty, 115200, False, time.monotonic())
    dev = up.Device(link, link.t0, 2, 115200)
    ready = dev.enter()
    check(ready.get("version") == "v1", f"READY {ready}")

    def refused(reason, *args, **kw):
        try:
            dev.transact(*args, **kw)
        except up.Fail as e:
            return f"refused by the device: {reason}" in str(e)
        return False

    S = up.SLOT_SIZE
    check(refused("bounds", up.ERASE, S - 0x1000, 0x2000), "ERASE across the slot end refused")
    check(refused("bounds", up.ERASE, 0xFFFFF000, 0x2000), "ERASE with a wrapping offset refused")
    check(refused("bounds", up.WRITE, S, 256, payload=b"\0" * 256), "WRITE after the slot refused")
    check(refused("bounds", up.CRC, 0, S + 0x1000), "CRC beyond the slot refused")
    check(refused("align", up.ERASE, 0x800, 0x1000), "unaligned ERASE refused")
    check(refused("align", up.WRITE, 0x80, 256, payload=b"\0" * 256), "unaligned WRITE refused")
    check(refused("nocrc", up.REBOOT, arg=0), "REBOOT without a CRC refused")
    check(refused("type", 9), "unknown frame type refused")
    words = dev.transact(up.ERASE, 0, 0x1000)
    check(words[0] == "@@ACK", "ERASE of the first sector")
    check(refused("dirty", up.ABORT), "ABORT after a change refused")
    # a repeated sequence number is answered from the cache, not run again
    data = bytes(range(256))
    dev.transact(up.WRITE, 0, 256, payload=data)
    frame = up.encode_frame(up.WRITE, dev.seq, 0, 256, 0, data)
    link.write(frame)
    line = link.line(time.monotonic() + 2)
    check(line is not None and line.startswith(f"@@ACK {dev.seq:04x}"),
          f"repeated WRITE answered from the cache: {line}")
    check(refused("notblank", up.WRITE, 0, 256, payload=data), "WRITE over data refused")
    crc = dev.crc(0, S)
    check(refused("badcrc", up.REBOOT, arg=crc ^ 1), "REBOOT with a wrong CRC refused")
    dev.transact(up.REBOOT, arg=crc)
    link.close()
    out = finish_sim(p, "rules")
    if out is not None:
        expect = bytearray(flash0)
        expect[S0:S0 + 0x1000] = b"\xff" * 0x1000
        expect[S0:S0 + 256] = data
        check(out == bytes(expect), "only the erased sector changed (and the one page written)")


def test_slot_b(flash0):
    print("== slot independence: slot B running (plan 11)")
    B = 0x9E0000
    p, pty = start_sim("--slot", hex(B), flash_in=flash0)
    link = up.Link(pty, 115200, False, time.monotonic())
    dev = up.Device(link, link.t0, 2, 115200)
    ready = dev.enter()
    check(ready.get("version") == "v1" and ready.get("slot") == f"{B:08x}" and
          ready.get("size") == f"{up.SLOT_SIZE:08x}", f"READY names slot B: {ready}")
    S = up.SLOT_SIZE
    words = dev.transact(up.ERASE, 0, 0x1000)
    check(words[0] == "@@ACK", "ERASE of slot B's first sector")
    data = bytes((i * 11 + 5) & 0xFF for i in range(512))
    dev.transact(up.WRITE, 0, 512, payload=data)
    try:
        dev.transact(up.ERASE, S - 0x1000, 0x2000)
        refused = False
    except up.Fail as e:
        refused = "bounds" in str(e)
    check(refused, "ERASE across slot B's end refused")
    expect = bytearray(flash0)
    expect[B:B + 0x1000] = b"\xff" * 0x1000
    expect[B:B + 512] = data
    crc = dev.crc(0, S)
    check(crc == zlib.crc32(bytes(expect[B:B + S])), f"whole slot CRC {crc:08x} is slot B's")
    dev.transact(up.REBOOT, arg=crc)
    link.close()
    out = finish_sim(p, "slot B")
    if out is not None:
        check(out == bytes(expect), "only slot B changed; slot A and the rest as before")


def main():
    if not SIM.exists() or not IMAGE.exists():
        raise SystemExit("build firmware/build/timebox-ownhost.bin and firmware/build/host_upd first")
    flash0 = initial_flash()
    FLASH_IN.write_bytes(flash0)
    try:
        test_codec()
        test_dry_run(flash0)
        test_compare(flash0)
        flash1 = test_update(flash0)
        if flash1 is not None:
            test_skip(flash1)
            test_changed(flash1)
        test_rules(flash0)
        test_slot_b(flash0)
    finally:
        for f in (FLASH_IN, FLASH_OUT, IMAGE2):
            if f.exists():
                f.unlink()
    print()
    if failures:
        print(f"check_updater: {failures} check(s) FAILED")
        sys.exit(1)
    print("check_updater: all passed")


if __name__ == "__main__":
    main()
