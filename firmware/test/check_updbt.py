#!/usr/bin/env -S uv run --script
# /// script
# requires-python = ">=3.9"
# dependencies = []
# ///
"""End to end test of tools/update.py --bt without hardware (plan 11). The
tool talks over a unix socket (its hidden option --bt-test-socket; it never
opens a Bluetooth socket) to build/host_updbt, which runs the firmware's own
step engine (platform/updstep.c, updproto.c) against a simulated 16 MiB flash,
the bytes fed in chunks of 667 (one RFCOMM frame), the reply lines as the
firmware queues them. The slot logic (app/slot.c) is a fake there; the real
one runs against the real flash code in test/host_bt.c.

Scenarios (the flash holds an old image in the running slot):

  1. full update with slot A running: READY v2 names slot B, compare, erase,
     write, whole slot CRC, SWITCH; the tool reconnects and finds slot B
     running with the image's build id; slot B equals the padded image, slot A
     and everything else unchanged
  2. the same with slot B running (target slot A)
  3. a differential update: the inactive slot holds an older image that
     differs in two sectors: exactly those are erased and written
  4. --dry-run: nothing changes, ABORT accepted, no switch
  5. --no-reboot (the transfer, no SWITCH, the unit keeps its slot), then
     --verify-reboot (SWITCH, reboot, new slot); --verify-reboot on a slot
     that does not hold the image refuses
  6. a link lost mid transfer: exit 1 with the resume message, the next run
     finds the sectors still to do and ends in the new build
  7. the unit pages the phone after the reboot: the first connections are
     closed at once, the tool retries and succeeds
  8. refusals reported plainly: NAK trial (running build on trial), NAK
     noslot, READY without a second slot
  9. after the reboot the unit runs another build (exit 1), or the old slot
     again (exit 1)
 10. --info; no connection (hint with the pairing steps); bad arguments
 11. constants: SWITCH is frame type 7, the update channel 7
 12. plan 14 (--layout, --setup, --relocate, --write-stock, --back-to-stock;
     the simulator's jobs are a fake of app/slot.c with the real table
     operations of platform/slottab.c): --layout on the normal firmware;
     --setup and again; the helper ops refused by the normal firmware
     (maint); case B of plan 14 end to end on the golden dump's table and
     stock program: the helper at 0x6C0000, RELOCATE (slot A is the helper,
     the table the stock updater's of a virgin unit), WRITE STOCK (the
     golden program and 0xFF in 0x6C0000), SETUP, --layout, BACK TO STOCK
     (the golden table byte for byte; the stock firmware has no update
     service); case B --back-to-stock (the table renamed, no copy, the stock
     program in slot A runs), refused after a RELOCATE began, then RELOCATE
     again over the partial copy; --write-stock over a golden stock slot:
     nothing to do; refusals: --relocate from slot A, --write-stock with a
     wrong file (before any link) and from the stock slot, --back-to-stock
     without the golden program, every write without --yes; --write-stock
     from Divoom's official update file (rebuilt from the dump: the program
     at 0x7000), then again (nothing to do), and a changed one refused
     before any link
 13. plan 15 (--write-voice; the simulator checks the header TARGET 2 carries
     and the written region with the real app/voicefmt.c): the image refused
     before any link (size, index, list CRC, data sum) and without --yes; the
     normal firmware: maint, nothing changed; the helper: --layout says
     whether VOICE checks; our image (tools/make-voice.py's build_region on
     synthetic data) over the golden VOICE, then again (nothing to write),
     then the golden VOICE back (the stock list); a header damaged on the way
     refused by the unit (TARGET 2, and a WRITE of another header after a
     good TARGET 2) with nothing changed; a link lost half way: the header
     sector is still blank (no valid VOICE), --layout says so, the same
     command again finishes it; the user's image
     (~/divoom/timebox/voice/voice-region.bin) when it exists

Usage: check_updbt.py   (after building build/host_updbt)
Exit code 0 when everything passes.
"""
import argparse
import importlib.util
import os
import signal
import subprocess
import sys
import tempfile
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
SIM = BUILD / "host_updbt"
IMAGE = BUILD / "timebox-ownhost.bin"
UPDATE = ROOT / "tools" / "update.py"
FLASH_SIZE = 16 << 20
SLOT_A, SLOT_B, SIZE = 0x7A0000, 0x9E0000, 0xDF000
SLOT_STOCK, STOCK_LEN, STOCK_CRC = 0x6C0000, 0xD26B0, 0x705F562A
GOLDEN = find_dump()
MAINT_IMAGE = BUILD / "timebox-ownhost-maint.bin"
VOICE_START, VOICE_SIZE, VOICE_HEAD = 0x12A000, 0x596000, 0x400
USER_VOICE = Path.home() / "divoom" / "timebox" / "voice" / "voice-region.bin"

failures = 0


def check(cond, msg):
    global failures
    print(("ok   " if cond else "FAIL ") + msg, flush=True)
    if not cond:
        failures += 1


spec = importlib.util.spec_from_file_location("update_tool", UPDATE)
up = importlib.util.module_from_spec(spec)
spec.loader.exec_module(up)
spec = importlib.util.spec_from_file_location("make_voice", ROOT / "tools" / "make-voice.py")
mv = importlib.util.module_from_spec(spec)
spec.loader.exec_module(mv)

work = Path(tempfile.mkdtemp(prefix="updbt"))
image = IMAGE.read_bytes()
padded = image + b"\xff" * (SIZE - len(image))
new_id = up.build_id_of(image)


def variant(tag, flips=()):
    """An older image: another build id, and bytes flipped at the offsets."""
    img = bytearray(image)
    old = new_id
    nid = tag + old[len(tag):]
    img[len(up.HEADER):len(up.HEADER) + len(nid)] = nid.encode()
    for o in flips:
        img[o] ^= 0xFF
    return bytes(img), nid


def flash_with(slots):
    f = bytearray(b"\xff" * FLASH_SIZE)
    f[0x6000:0x6010] = b"filetable stand-in"[:16]          # something outside the slots
    f[0xC17000:0xC17010] = b"trial record...."
    for base, img in slots.items():
        f[base:base + len(img)] = img
    return bytes(f)


class Sim:
    def __init__(self, name, flash, *args):
        self.sock = str(work / f"{name}.sock")
        self.fin = work / f"{name}.in"
        self.fout = work / f"{name}.out"
        self.fin.write_bytes(flash)
        self.initial = flash
        self.p = subprocess.Popen([str(SIM), str(self.fin), str(self.fout), self.sock,
                                   *map(str, args)], stdout=subprocess.PIPE,
                                  stderr=subprocess.PIPE, text=True)
        first = self.p.stdout.readline().split()
        if first[:1] != ["SOCK"]:
            self.p.kill()
            raise SystemExit(f"host_updbt did not start: {first}")

    def update(self, *args, img=None, timeout=300):
        cmd = [sys.executable, "-I", str(UPDATE), str(img or IMAGE), "--bt-test-socket",
               self.sock, "--settle", "0.3", "--reconnect-wait", "10", "--connect-wait", "2",
               *args]
        r = subprocess.run(cmd, capture_output=True, text=True, timeout=timeout)
        for line in r.stdout.splitlines():
            print("     | " + line)
        return r

    def stop(self):
        self.p.send_signal(signal.SIGTERM)
        _, err = self.p.communicate(timeout=30)
        for line in err.splitlines():
            print("     " + line)
        self.err = err
        self.flash = self.fout.read_bytes() if self.fout.exists() else None
        self.rc = self.p.returncode
        return self.flash

    def num(self, key):
        """a counter of the simulator's end line: '<key> <n>'"""
        end = [ln for ln in self.err.splitlines() if ln.startswith("sim: end;")][-1]
        for part in end.split(","):
            part = part.strip().replace("sim: end; ", "")
            if part.startswith(key + " "):
                return int(part[len(key) + 1:].split()[0])
        return None

    def running(self):
        end = [ln for ln in self.err.splitlines() if ln.startswith("sim: end;")][-1]
        return int(end.rsplit("running ", 1)[1], 16)


def unchanged_outside(sim, *slots):
    f = bytearray(sim.flash)
    i = bytearray(sim.initial)
    for base in slots:
        f[base:base + SIZE] = b"\0" * SIZE
        i[base:base + SIZE] = b"\0" * SIZE
    return f == i


def changed_sectors(a, b):
    return [o for o in range(0, SIZE, 4096) if a[o:o + 4096] != b[o:o + 4096]]


def test_full(running_slot):
    target = SLOT_B if running_slot == SLOT_A else SLOT_A
    name = "A" if running_slot == SLOT_A else "B"
    tname = "B" if running_slot == SLOT_A else "A"
    print(f"== full update, slot {name} running, target slot {tname}")
    old, old_id = variant("o")
    sim = Sim("full" + name, flash_with({running_slot: old}),
              "--running", name, "--refuse", 0)
    r = sim.update()
    sim.stop()
    out = r.stdout
    check(r.returncode == 0, f"update.py --bt exit code {r.returncode}")
    check(f"target the inactive slot {tname} ({target:08x})" in out and
          f"from slot {name} ({running_slot:08x})" in out,
          f"READY v2 read: runs slot {name}, target slot {tname}")
    check("verify: slot CRC32" in out and "SWITCH accepted" in out and
          "REBOOT" not in out, "slot CRC verified, SWITCH accepted (no REBOOT)")
    check(f"READY after the reboot: the unit runs slot {tname}" in out and
          f"build {new_id}" in out and "the new build runs from slot " + tname in out,
          "reconnected: the unit runs the written slot with the image's build id")
    check(sim.flash is not None and sim.flash[target:target + SIZE] == padded,
          f"slot {tname} equals the padded image")
    check(sim.flash is not None and sim.flash[running_slot:running_slot + SIZE] ==
          flash_with({running_slot: old})[running_slot:running_slot + SIZE] and
          unchanged_outside(sim, target), f"slot {name} and every byte outside slot {tname} "
          "unchanged")
    check(sim.rc == 0 and sim.num("switches") == 1 and sim.num("notes") == 1 and
          sim.running() == target, f"the simulated unit switched once, runs {tname} "
          f"(rc {sim.rc}, notes {sim.num('notes')})")
    check(sim.num("refused flash calls") == 0, "no flash call outside the inactive slot")


def test_differential():
    print("== differential update: the inactive slot holds an older image")
    old_run, _ = variant("r")
    old_inact, _ = variant("i", flips=(0x15000,))
    sim = Sim("diff", flash_with({SLOT_A: old_run, SLOT_B: old_inact}), "--running", "A")
    r = sim.update()
    sim.stop()
    diff = changed_sectors(old_inact + b"\xff" * (SIZE - len(old_inact)), padded)
    check(r.returncode == 0, f"exit code {r.returncode}")
    check(f"{len(diff)} of {SIZE // 4096} sectors differ" in r.stdout,
          f"compare found the {len(diff)} sectors that differ ({diff and [hex(x) for x in diff]})")
    check(sim.num("erase 4 KiB") == len(diff) and sim.flash[SLOT_B:SLOT_B + SIZE] == padded,
          f"only those sectors erased ({sim.num('erase 4 KiB')}), slot B equals the image")


def test_dry_run():
    print("== --dry-run")
    old, _ = variant("d")
    flash = flash_with({SLOT_A: old})
    sim = Sim("dry", flash, "--running", "A")
    r = sim.update("--dry-run")
    sim.stop()
    check(r.returncode == 0 and "an update would erase" in r.stdout and
          "ABORT accepted" in r.stdout and "SWITCH" not in r.stdout,
          f"dry run: compared, ABORT accepted (exit {r.returncode})")
    check(sim.flash == flash and sim.num("switches") == 0 and sim.num("erase 4 KiB") == 0,
          "flash unchanged, no switch")


def test_no_reboot():
    print("== --no-reboot, then --verify-reboot")
    old, _ = variant("n")
    flash = flash_with({SLOT_A: old})
    sim = Sim("nore", flash, "--running", "A")
    r = sim.update("--no-reboot")
    check(r.returncode == 0 and "--no-reboot: slot B holds the image, no SWITCH" in r.stdout and
          "SWITCH accepted" not in r.stdout, f"--no-reboot: transfer and verify, no SWITCH "
          f"(exit {r.returncode})")
    r = sim.update("--verify-reboot")
    check(r.returncode == 0 and "the slot holds this image" in r.stdout and
          "erase:" not in r.stdout and "write:" not in r.stdout and
          "SWITCH accepted" in r.stdout and "the new build runs from slot B" in r.stdout,
          f"--verify-reboot: CRC equal, SWITCH, new slot (exit {r.returncode})")
    sim.stop()
    check(sim.flash[SLOT_B:SLOT_B + SIZE] == padded and sim.num("switches") == 1 and
          sim.num("erase 4 KiB") > 0 and sim.running() == SLOT_B,
          "slot B equals the image, one switch")
    # a slot that does not hold the image: --verify-reboot refuses, nothing switches
    sim = Sim("nore2", flash, "--running", "A")
    r = sim.update("--verify-reboot")
    sim.stop()
    check(r.returncode == 1 and "does not hold this image" in r.stdout and
          sim.num("switches") == 0 and sim.flash == flash,
          f"--verify-reboot on another image refuses (exit {r.returncode}), no switch, flash unchanged")


def test_link_lost():
    print("== a link lost mid transfer, then a resumed run")
    old, _ = variant("l")
    flash = flash_with({SLOT_A: old})
    sim = Sim("lost", flash, "--running", "A", "--drop-after-pages", 1000)
    r = sim.update()
    out1 = r.stdout
    check(r.returncode == 1 and "FAILED" in out1 and "link" in out1 and
          "run the same command again" in out1, f"first run: exit 1, resume message "
          f"(exit {r.returncode})")
    r = sim.update()
    out2 = r.stdout
    sim.stop()
    check(r.returncode == 0 and "the new build runs from slot B" in out2,
          f"second run ends in the new build (exit {r.returncode})")

    def written(text):
        for ln in text.splitlines():
            if "] write: " in ln:
                return int(ln.split("write: ")[1].split()[0])
        return 0
    n1, n2 = written(out1), written(out2)
    check(0 < n2 < n1, f"the resumed run had less to write ({n2} sectors, the first run planned {n1})")
    check(sim.flash[SLOT_B:SLOT_B + SIZE] == padded and sim.num("switches") == 1 and
          sim.num("drops") == 1, "slot B equals the image, one drop, one switch")


def test_reconnect():
    print("== the unit pages the phone after the reboot: connections closed at once")
    old, _ = variant("p")
    sim = Sim("page", flash_with({SLOT_A: old}), "--running", "A", "--refuse", 2)
    r = sim.update()
    sim.stop()
    check(r.returncode == 0 and r.stdout.count("trying again") >= 2 and
          "the new build runs from slot B" in r.stdout,
          f"{r.stdout.count('trying again')} retries, then connected (exit {r.returncode})")
    check(sim.num("refused") == 2, f"the unit closed 2 connections (counted {sim.num('refused')})")


def test_refusals():
    print("== refusals reported plainly")
    old, _ = variant("f")
    flash = flash_with({SLOT_A: old})
    sim = Sim("trial", flash, "--running", "A", "--note-nak", "trial")
    r = sim.update()
    sim.stop()
    check(r.returncode == 1 and "refused by the device: trial" in r.stdout and
          "still on trial" in r.stdout and "tbx.py slot" in r.stdout,
          "NAK trial: exit 1, says the running build is on trial and what to do")
    check(sim.flash == flash and sim.num("switches") == 0, "nothing was written")
    sim = Sim("nakslot", flash, "--running", "A", "--note-nak", "noslot")
    r = sim.update()
    sim.stop()
    check(r.returncode == 1 and "refused by the device: noslot" in r.stdout and
          "tbx.py slot" in r.stdout, "NAK noslot on the first change: exit 1, names tbx.py slot")
    sim = Sim("noslot", flash, "--running", "A", "--noslot")
    r = sim.update()
    sim.stop()
    check(r.returncode == 1 and "no second slot" in r.stdout and "tbx.py slot" in r.stdout and
          sim.flash == flash, "READY slot=00000000: refused before any change, names tbx.py slot")


def test_wrong_boot():
    print("== after the reboot the unit runs another build, or the old slot")
    old, _ = variant("w")
    sim = Sim("wrong", flash_with({SLOT_A: old}), "--running", "A", "--run-build", "wrong-1")
    r = sim.update()
    sim.stop()
    check(r.returncode == 1 and "FAILED" in r.stdout and "build wrong-1" in r.stdout and
          f"expected {new_id}" in r.stdout, f"wrong build: exit {r.returncode}, named")
    sim = Sim("revert", flash_with({SLOT_A: old}), "--running", "A", "--revert")
    r = sim.update()
    sim.stop()
    check(r.returncode == 1 and "runs slot A again" in r.stdout and "tbx.py slot" in r.stdout,
          f"the unit went back to slot A: exit {r.returncode}, named")


def test_misc():
    print("== --info, no connection, arguments")
    old, _ = variant("m")
    flash = flash_with({SLOT_A: old})
    sim = Sim("info", flash, "--running", "B")
    r = sim.update("--info", img="/nonexistent/no-image.bin")      # --info needs no image
    sim.stop()
    check(r.returncode == 0 and "target the inactive slot A (007a0000)" in r.stdout and
          "ABORT accepted" in r.stdout and sim.flash == flash and sim.num("links") == 1,
          f"--info: READY printed, ABORT, one link, nothing changed (exit {r.returncode})")
    cmd = [sys.executable, "-I", str(UPDATE), str(IMAGE), "--bt-test-socket",
           str(work / "none.sock"), "--connect-wait", "0.5"]
    r = subprocess.run(cmd, capture_output=True, text=True, timeout=60)
    check(r.returncode == 1 and "cannot connect" in r.stdout and "bluetoothctl" in r.stdout and
          "disconnected from the unit" in r.stdout, "no connection: exit 1 with the pairing hint")
    for args, what in ((["--info"], "--info without --bt"),
                       (["--bt", "not-an-address"], "a bad address"),
                       (["--bt", "aa:bb:cc:dd:ee:ff", "--full", "--dry-run"], "two modes")):
        r = subprocess.run([sys.executable, "-I", str(UPDATE), str(IMAGE), *args],
                           capture_output=True, text=True, timeout=60)
        check(r.returncode == 2, f"{what}: exit code 2 ({r.returncode})")


def test_constants():
    print("== constants")
    check(up.SWITCH == 7 and up.NAMES[7] == "SWITCH" and up.BT_CHANNEL == 7,
          "SWITCH is frame type 7, channel 7")
    f = up.encode_frame(up.SWITCH, 5, 0, 0, 0x12345678)
    check(f[4] == 7 and f[16:20] == bytes.fromhex("78563412"), "SWITCH frame carries the CRC in arg")


# ---- plan 14 --------------------------------------------------------------------------------


def set_name(t, i, name):
    t[4 + 32 * i + 2:4 + 32 * i + 8] = name.encode().ljust(6, b"\0")


def golden_parts():
    """(the golden table sector's first 512 bytes, the stock slot) from the dump, read only"""
    with open(GOLDEN, "rb") as f:
        f.seek(0x6000)
        table = f.read(512)
        f.seek(SLOT_STOCK)
        stock = f.read(SIZE)
    return table, stock


def installed(gtable):
    """the table the stock updater leaves on a virgin unit (case A): names swapped"""
    t = bytearray(gtable)
    for i, n in ((4, "PROG1"), (5, "BOAR1"), (6, "PROG"), (7, "BOARD")):
        set_name(t, i, n)
    return bytes(t)


def flash_table(slots, table):
    f = bytearray(flash_with(slots))
    f[0x6000:0x7000] = table + b"\xff" * (0x1000 - len(table))
    f[0x7000:0x7000 + len(table)] = table
    return bytes(f)


def helper_image():
    if MAINT_IMAGE.exists():
        return MAINT_IMAGE.read_bytes()
    img, _ = variant("h")
    return img


def test_maint():
    print("== plan 14: layout, setup, the helper's operations")
    if not GOLDEN.exists():
        print(f"     {GOLDEN} missing: plan 14 checks skipped")
        return
    gtable, gstock = golden_parts()
    inst = installed(gtable)
    old, _ = variant("y")
    # --layout on the normal firmware, slot A running
    flash = flash_table({SLOT_A: old, SLOT_STOCK: gstock}, inst)
    sim = Sim("layout", flash, "--running", "A")
    r = sim.update("--layout")
    sim.stop()
    out = r.stdout
    check(r.returncode == 0 and "table: 14 entries" in out and "the same" in out and
          "XIP window 007a0000 (slot A), table PROG 007a0000 (slot A), PROGB no" in out and
          "the normal firmware" in out, f"--layout: summary (exit {r.returncode})")
    check(" 6 PROG   off 007a0000 reserved   892 KiB used 000d26b0" in out and
          " 4 PROG1  off 006c0000" in out and "13 DIVM" in out, "--layout: the entries")
    check("006c0000 (the stock slot): the golden stock program PROGV1.0.0.8 (CRC32 705f562a; 0xFF "
          "after it: no)" in out and "007a0000 (slot A): our image, build " in out and
          "009e0000 (slot B): something else" not in out, "--layout: what the slots hold")
    check(sim.flash == flash and sim.num("tables") == 0, "--layout changes nothing")
    # --setup: without --yes, then twice
    r = subprocess.run([sys.executable, "-I", str(UPDATE), "--bt", "aa:bb:cc:dd:ee:ff", "--setup"],
                       capture_output=True, text=True, timeout=60)
    check(r.returncode == 2 and "--yes" in r.stderr, "--setup without --yes: exit 2, names --yes")
    sim = Sim("setup", flash, "--running", "A")
    r = sim.update("--setup", "--yes")
    r2 = sim.update("--setup", "--yes")
    sim.stop()
    check(r.returncode == 0 and "SETUP done" in r.stdout and "table: 15 entries" in r.stdout and
          "PROGB yes" in r.stdout and "14 PROGB  off 009e0000" in r.stdout,
          f"--setup --yes: PROGB added (exit {r.returncode})")
    check(r2.returncode == 0 and "nothing to do" in r2.stdout, "--setup again: nothing to do, exit 0")
    check(sim.flash[0x6000] == 15 and sim.num("tables") == 1 and
          sim.flash[SLOT_A:SLOT_A + SIZE] == flash[SLOT_A:SLOT_A + SIZE], "one table write, slots unchanged")
    # the helper's operations on the normal firmware: maint
    nostock = flash_table({SLOT_A: old}, inst)      # 0x6C0000 without the golden program
    for args, what in ((["--back-to-stock", "--yes"], "--back-to-stock"),
                       (["--write-stock", str(GOLDEN), "--yes"], "--write-stock")):
        flash = nostock
        sim = Sim("normal", flash, "--running", "A")
        r = sim.update(*args)
        sim.stop()
        check(r.returncode == 1 and "refused by the device: maint" in r.stdout and
              "timebox-ownhost-maint.bin" in r.stdout and sim.flash == flash,
              f"{what} on the normal firmware: maint, the hint, nothing changed (exit {r.returncode})")

    # case B: the stock updater put the helper at 0x6C0000, the golden table, golden stock at A
    helper = helper_image()
    hpad = helper + b"\xff" * (SIZE - len(helper))
    flash = flash_table({SLOT_STOCK: helper, SLOT_A: gstock}, gtable)
    sim = Sim("caseb", flash, "--running", "S", "--maint")
    r = sim.update("--layout")
    check(r.returncode == 0 and "XIP window 006c0000 (the stock slot), table PROG 006c0000" in r.stdout
          and "the maintenance helper" in r.stdout and
          "007a0000 (slot A): the golden stock program" in r.stdout,
          f"case B --layout: the helper at the stock slot, slot A golden stock (exit {r.returncode})")
    r = sim.update("--relocate")
    check(r.returncode == 2, "--relocate without --yes: exit 2")
    r = sim.update("--write-stock", str(GOLDEN), "--yes")
    check(r.returncode == 1 and "refused by the device: running" in r.stdout,
          f"--write-stock while the helper runs from the stock slot: running (exit {r.returncode})")
    r = sim.update("--relocate", "--yes")
    check(r.returncode == 0 and "RELOCATE accepted" in r.stdout and
          "before the copy it held stock" in r.stdout and
          "XIP window 007a0000 (slot A), table PROG 007a0000 (slot A)" in r.stdout and
          "the helper runs from slot A now" in r.stdout,
          f"--relocate --yes: copied, rebooted, slot A runs (exit {r.returncode})")
    r = sim.update("--relocate", "--yes")
    check(r.returncode == 1 and "not the stock slot" in r.stdout,
          "--relocate again (slot A runs): refused by the tool")
    r = sim.update("--write-stock", str(GOLDEN), "--yes")
    check(r.returncode == 0 and "TARGET: ERASE, WRITE and CRC go to the stock slot" in r.stdout and
          "STOCK: the unit finds the golden stock program" in r.stdout,
          f"--write-stock --yes: written and checked (exit {r.returncode})")
    r = sim.update("--write-stock", str(GOLDEN), "--yes")
    check(r.returncode == 0 and "nothing to do: 006c0000 holds the golden stock program already"
          in r.stdout and "TARGET" not in r.stdout, "--write-stock again: nothing to do, no TARGET")
    r = sim.update("--setup", "--yes")
    check(r.returncode == 0 and "SETUP done" in r.stdout, "--setup --yes after RELOCATE")
    r = sim.update("--layout")
    check(r.returncode == 0 and "006c0000 (the stock slot): the golden stock program PROGV1.0.0.8 "
          "(CRC32 705f562a; 0xFF after it: yes)" in r.stdout and
          "007a0000 (slot A): our image" in r.stdout and "009e0000 (slot B): nothing" not in r.stdout,
          "--layout: stock at 0x6C0000, the helper at slot A")
    r = sim.update("--back-to-stock", "--yes")
    check(r.returncode == 0 and "BACK accepted" in r.stdout and "bt-ota.py info" in r.stdout,
          f"--back-to-stock --yes (exit {r.returncode})")
    r = sim.update("--layout")
    sim.stop()
    check(r.returncode == 1 and "cannot connect" in r.stdout,
          "after BACK the stock firmware runs: no update service")
    f = sim.flash
    check(f[0x6000:0x6200] == gtable, "the table is the golden one byte for byte again")
    check(f[SLOT_A:SLOT_A + SIZE] == hpad, "slot A holds the helper")
    check(f[SLOT_STOCK:SLOT_STOCK + STOCK_LEN] == gstock[:STOCK_LEN] and
          f[SLOT_STOCK + STOCK_LEN:SLOT_STOCK + SIZE] == b"\xff" * (SIZE - STOCK_LEN),
          "the stock slot: the golden program, 0xFF after it")
    check(sim.rc == 0 and sim.num("refused flash calls") == 0 and sim.num("tables") == 3,
          f"three table writes (RELOCATE, SETUP, BACK), no flash call refused (rc {sim.rc})")

    # case B, the way out without RELOCATE: BACK renames the table, no copy; the stock in slot A runs
    flash = flash_table({SLOT_STOCK: helper, SLOT_A: gstock}, gtable)
    sim = Sim("backb", flash, "--running", "S", "--maint")
    r = sim.update("--back-to-stock", "--yes")
    r2 = sim.update("--layout")
    sim.stop()
    check(r.returncode == 0 and "the helper runs from 006c0000" in r.stdout and
          "slot A 007a0000" in r.stdout and "BACK accepted" in r.stdout,
          f"case B --back-to-stock --yes: table renamed, stock in slot A (exit {r.returncode})")
    check(sim.flash[0x6000:0x6200] == inst and sim.flash[SLOT_A:SLOT_A + SIZE] == gstock and
          sim.flash[SLOT_STOCK:SLOT_STOCK + SIZE] == hpad and r2.returncode == 1,
          "case B BACK: the table as before the stock update, no slot written, no update service")
    # case B after a RELOCATE began (slot A no stock program): BACK refused, RELOCATE again works
    partial = bytearray(gstock)
    partial[0:0x1000] = b"\xff" * 0x1000
    flash = flash_table({SLOT_STOCK: helper, SLOT_A: bytes(partial)}, gtable)
    sim = Sim("backb2", flash, "--running", "S", "--maint")
    r = sim.update("--back-to-stock", "--yes")
    check(r.returncode == 1 and "refused by the device: content" in r.stdout and
          "--relocate --yes again" in r.stdout,
          f"case B BACK with slot A partly copied: content, the hint to relocate again")
    r = sim.update("--relocate", "--yes")
    sim.stop()
    check(r.returncode == 0 and "before the copy it held other" in r.stdout and
          sim.flash[SLOT_A:SLOT_A + SIZE] == hpad and sim.flash[0x6000:0x6200] == inst,
          f"RELOCATE over a partial copy: done, slot A the helper, the case A table (exit {r.returncode})")
    # --write-stock when 0x6C0000 holds the golden program as in the dump (zeros after it)
    flash = flash_table({SLOT_A: helper, SLOT_STOCK: gstock}, inst)
    sim = Sim("stockok", flash, "--running", "A", "--maint")
    r = sim.update("--write-stock", str(GOLDEN), "--yes")
    sim.stop()
    check(r.returncode == 0 and "nothing to do" in r.stdout and "0xFF after it: no" in r.stdout and
          sim.flash == flash, "--write-stock over the dump's own stock slot: nothing to do, nothing written")

    # refusals
    flash = flash_table({SLOT_A: old}, inst)
    sim = Sim("nostock", flash, "--running", "A", "--maint")
    r = sim.update("--back-to-stock", "--yes")
    sim.stop()
    check(r.returncode == 1 and "refused by the device: stock" in r.stdout and sim.flash == flash,
          "--back-to-stock without the golden program at 0x6C0000: stock, nothing changed")
    bad = work / "notstock.bin"
    data = bytearray(gstock[:STOCK_LEN])
    data[0x1000] ^= 1
    bad.write_bytes(bytes(data))
    sim = Sim("badfile", flash, "--running", "A", "--maint")
    r = sim.update("--write-stock", str(bad), "--yes")
    sim.stop()
    check(r.returncode == 2 and "not the golden stock program" in r.stdout and sim.num("links") == 0,
          "--write-stock with a wrong file: exit 2 before any link")
    r = subprocess.run([sys.executable, "-I", str(UPDATE), "--layout"], capture_output=True, text=True,
                       timeout=60)
    check(r.returncode == 2, "--layout without --bt: exit 2")


def official_file():
    """Divoom's official 21059 update file rebuilt from the dump (the vendor file
    is never in the repository): BIOS1, BOAR1 with 0x340..0x3FF as 0xFF, the
    stock program, the trailer; check_bt_ota.py proves it matches the real one"""
    with open(GOLDEN, "rb") as f:
        g = f.read()
    boar = bytearray(g[0x87F000:0x880000])
    boar[0x340:0x400] = b"\xff" * 0xC0
    return (g[0x8000:0xE000] + bytes(boar) + g[SLOT_STOCK:SLOT_STOCK + STOCK_LEN]
            + bytes.fromhex("11435200004449564f4f4d5550444154458349df04"))


def test_write_stock_official():
    print("== plan 14: --write-stock from Divoom's official update file")
    if not GOLDEN.exists():
        print(f"     {GOLDEN} missing: official file checks skipped")
        return
    gtable, gstock = golden_parts()
    off = work / "official.bin"
    off.write_bytes(official_file())
    check(up.stock_image(off) == gstock[:STOCK_LEN], "stock_image: the official file's program at 0x7000")
    # the helper at slot A, the stock slot holding something else: written from the official file
    helper = helper_image()
    old, _ = variant("y")
    flash = flash_table({SLOT_A: helper, SLOT_STOCK: old}, installed(gtable))
    sim = Sim("official", flash, "--running", "A", "--maint")
    r = sim.update("--write-stock", str(off), "--yes")
    r2 = sim.update("--write-stock", str(off), "--yes")
    sim.stop()
    check(r.returncode == 0 and "the golden stock program, 861872 bytes, CRC32 705f562a" in r.stdout and
          "TARGET: ERASE, WRITE and CRC go to the stock slot" in r.stdout and
          "STOCK: the unit finds the golden stock program" in r.stdout,
          f"--write-stock OFFICIAL --yes: written and checked (exit {r.returncode})")
    check(r2.returncode == 0 and "nothing to do" in r2.stdout, "--write-stock OFFICIAL again: nothing to do")
    f = sim.flash
    check(f[SLOT_STOCK:SLOT_STOCK + STOCK_LEN] == gstock[:STOCK_LEN] and
          f[SLOT_STOCK + STOCK_LEN:SLOT_STOCK + SIZE] == b"\xff" * (SIZE - STOCK_LEN) and
          f[:SLOT_STOCK] == flash[:SLOT_STOCK] and f[SLOT_STOCK + SIZE:] == flash[SLOT_STOCK + SIZE:],
          "the stock slot: the golden program, 0xFF after it; nothing else changed")
    # a wrong byte in the official file's program: refused before any link
    bad = bytearray(off.read_bytes())
    bad[0x7000 + 0x1000] ^= 1
    badf = work / "official-bad.bin"
    badf.write_bytes(bytes(bad))
    sim = Sim("officialbad", flash, "--running", "A", "--maint")
    r = sim.update("--write-stock", str(badf), "--yes")
    sim.stop()
    check(r.returncode == 2 and "not the golden stock program" in r.stdout and sim.num("links") == 0,
          "--write-stock with a changed official file: exit 2 before any link")


# ---- plan 15 --------------------------------------------------------------------------------


def our_voice():
    """a VOICE region of ours: make-voice.py's container on synthetic data (the unit's check
    does not decode the sounds), 3 sounds, default 2"""
    sounds = [(f"Test {i + 1}", bytes((k * (i + 3) + (k >> 7)) & 0xFF for k in range(n)))
              for i, n in enumerate((20000, 30011, 9001))]
    return mv.build_region(sounds, b"\x5a" * 1000, 2)


def with_voice(flash, region):
    f = bytearray(flash)
    f[VOICE_START:VOICE_START + VOICE_SIZE] = region
    return bytes(f)


def raw_link(sim):
    """a Device of update.py on the simulator, past READY (for frames the tool would not send)"""
    a = argparse.Namespace(bt="test", bt_test_socket=sim.sock, verbose=False, retries=2)
    dev, _ = up.bt_open(a, time.monotonic(), 3.0, "connect")
    return dev


def test_voice():
    print("== plan 15: --write-voice")
    if not GOLDEN.exists():
        print(f"     {GOLDEN} missing: plan 15 checks skipped")
        return
    gtable, gstock = golden_parts()
    with open(GOLDEN, "rb") as f:
        f.seek(VOICE_START)
        gvoice = f.read(VOICE_SIZE)
    inst = installed(gtable)
    helper = helper_image()
    ours = our_voice()
    vo = up.voice_parse(ours)
    base = with_voice(flash_table({SLOT_A: helper, SLOT_STOCK: gstock}, inst), gvoice)
    ours_f, gold_f = work / "ours-voice.bin", work / "gold-voice.bin"
    ours_f.write_bytes(ours)
    gold_f.write_bytes(gvoice)
    check(vo["sounds"] == 3 and vo["default"] == 2 and vo["list"] == "tbxs" and
          up.voice_parse(gvoice)["list"] == "stock", "update.py's parse: our image 3 sounds default 2, "
          "the golden VOICE no list (stock)")

    # refused before any link: size, index, list, data sum; without --yes
    bad = []
    b = bytearray(ours)
    b[VOICE_HEAD - 600 + 10] ^= 1                    # a character of sound 1's name
    bad.append(("a list byte changed", bytes(b), "CRC32 differs"))
    b = bytearray(ours)
    b[8 * 7 + 4:8 * 7 + 8] = b"\0\0\0\0"          # entry 7 size 0
    bad.append(("an index entry of size 0", bytes(b), "code -2"))
    b = bytearray(ours)
    b[VOICE_HEAD + 5000] ^= 0x40
    bad.append(("a data byte changed", bytes(b), "stored"))
    bad.append(("a short file", ours[:-1], "bytes"))
    sim = Sim("voicebad", base, "--running", "A", "--maint")
    for what, data, says in bad:
        p = work / "bad-voice.bin"
        p.write_bytes(data)
        r = sim.update("--write-voice", str(p), "--yes")
        check(r.returncode == 2 and says in r.stdout, f"--write-voice, {what}: exit 2 before any link "
              f"({r.returncode})")
    r = sim.update("--write-voice", str(ours_f))
    sim.stop()
    check(r.returncode == 2 and sim.num("links") == 0 and sim.flash == base,
          "--write-voice without --yes: exit 2; no link at all so far, nothing changed")

    # the normal firmware: maint
    sim = Sim("voicenormal", base, "--running", "A")
    r = sim.update("--write-voice", str(ours_f), "--yes")
    sim.stop()
    check(r.returncode == 1 and "refused by the device: maint" in r.stdout and sim.flash == base and
          sim.num("erase 4 KiB") == 0, f"--write-voice on the normal firmware: maint, nothing changed "
          f"(exit {r.returncode})")

    # the helper: --layout, our image, again, the golden one back
    sim = Sim("voice", base, "--running", "A", "--maint")
    r = sim.update("--layout")
    check(r.returncode == 0 and "VOICE 0012a000: checks: 12 sounds, default 8, list stock" in r.stdout,
          f"--layout of the helper: the golden VOICE checks, the stock list (exit {r.returncode})")
    r = sim.update("--write-voice", str(ours_f), "--yes")
    out = r.stdout
    check(r.returncode == 0 and "TARGET 2: the unit checked the header (3 sounds, default 2, list tbxs"
          in out and "VOICE commit: the unit summed the data, wrote the header and checked it: 3 "
          "sounds, default 2" in out and "sound  2: Test 2  (default)" in out and
          "verify: data CRC32" in out and "verify: VOICE region CRC32" in out,
          f"--write-voice --yes: header checked, data written and verified, "
          f"committed by the unit, region verified (exit {r.returncode})")
    r2 = sim.update("--write-voice", str(ours_f), "--yes")
    check(r2.returncode == 0 and "erase: nothing" in r2.stdout and "write: 0 sectors" in r2.stdout and
          "found the header there already (nothing to do)" in r2.stdout,
          f"--write-voice again: nothing to erase or write, the commit finds the header (exit "
          f"{r2.returncode})")
    # the same header, other data (two data bytes swapped: the same sum32): sector 0 erased too,
    # the header written by the commit again
    o2 = bytearray(ours)
    a_, b_ = VOICE_HEAD + 0x2345, VOICE_HEAD + 0x9876
    o2[a_], o2[b_] = o2[b_], o2[a_]
    check(o2 != ours and o2[:VOICE_HEAD] == ours[:VOICE_HEAD], "test image: the same header, other data")
    o2_f = work / "ours2-voice.bin"
    o2_f.write_bytes(bytes(o2))
    r4 = sim.update("--write-voice", str(o2_f), "--yes")
    check(r4.returncode == 0 and "wrote the header" in r4.stdout,
          f"the same header with other data: sector 0 erased, the data written, the header written "
          f"again by the commit (exit {r4.returncode})")
    r5 = sim.update("--write-voice", str(ours_f), "--yes")
    check(r5.returncode == 0 and "wrote the header" in r5.stdout, "and back to our image")
    r3 = sim.update("--layout")
    sim.stop()
    check("VOICE 0012a000: checks: 3 sounds, default 2, list tbxs" in r3.stdout,
          "--layout afterwards: our VOICE checks")
    f = sim.flash
    check(f[VOICE_START:VOICE_START + VOICE_SIZE] == ours, "the VOICE region equals our image")
    check(f[:VOICE_START] == base[:VOICE_START] and f[VOICE_START + VOICE_SIZE:] == base[VOICE_START + VOICE_SIZE:],
          "every byte outside the VOICE region unchanged (the table, the slots)")
    check(sim.rc == 0 and sim.num("refused flash calls") == 0 and sim.num("tables") == 0 and
          sim.num("notes") == 0 and sim.num("switches") == 0 and sim.num("commits") == 3,
          f"no flash call refused, no table write, no change note, no switch; the header written by "
          f"3 commits (ours, the other data, ours again; the second run's found it) (rc {sim.rc})")
    sim = Sim("voiceback", f, "--running", "A", "--maint")
    r = sim.update("--write-voice", str(gold_f), "--yes")
    sim.stop()
    check(r.returncode == 0 and "12 sounds, default 8, list stock" in r.stdout and
          sim.flash == base, f"the golden VOICE back: the stock list, the flash as at the start "
          f"(exit {r.returncode})")

    # refused by the unit: a damaged header (the tool would not send it), another header written
    sim = Sim("voicedev", base, "--running", "A", "--maint")
    dev = raw_link(sim)
    h = bytearray(ours[:VOICE_HEAD])
    h[VOICE_HEAD - 600 + 9] ^= 1                     # a name byte: the list CRC
    try:
        dev.transact(up.TARGET, 0, VOICE_HEAD, up.TGT_VOICE, payload=bytes(h))
        refused = None
    except up.Refused as e:
        refused = e
    check(refused is not None and refused.reason == "voice" and refused.fields.get("why") == "list" and
          refused.fields.get("code") == "-7", f"the unit refuses a header with a bad list: "
          f"{refused and (refused.reason, refused.fields)}")
    try:
        dev.transact(up.TARGET, 0, 0x200, up.TGT_VOICE, payload=ours[:0x200])
        refused = None
    except up.Refused as e:
        refused = e
    check(refused is not None and refused.reason == "len", "TARGET 2 with half a header: len")
    dev.transact(up.TARGET, 0, VOICE_HEAD, up.TGT_VOICE, payload=ours[:VOICE_HEAD])
    dev.erase(0, 0x1000)
    refused = []
    for off, data in ((0, ours[:0x1000]), (0, ours[:VOICE_HEAD]), (0x300, ours[0x300:0x400]),
                      (0, gvoice[:0x1000])):
        try:
            dev.write(off, data)
        except up.Refused as e:
            refused.append(e.reason)
    check(refused == ["voice"] * 4, f"after TARGET 2 every header WRITE is refused, even of exactly "
          f"the checked header: {refused}")
    try:
        dev.erase(VOICE_SIZE, 0x1000)
        refused = None
    except up.Refused as e:
        refused = e
    check(refused is not None and refused.reason == "bounds", "ERASE past the VOICE region: bounds")
    dev.write(VOICE_HEAD, ours[VOICE_HEAD:0x1000])     # sector 0's data; the rest is still golden
    try:
        dev.job(up.VOICE, arg=1, timeout=60.0)
        refused = None
    except up.Refused as e:
        refused = e
    check(refused is not None and refused.reason == "voice" and refused.fields.get("why") == "sum",
          f"the commit with the data not ours: voice why=sum "
          f"({refused and (refused.reason, refused.fields)})")
    dev.link.close()
    sim.stop()
    check(sim.flash[VOICE_START:VOICE_START + VOICE_HEAD] == b"\xff" * VOICE_HEAD and
          sim.flash[VOICE_START + VOICE_HEAD:VOICE_START + 0x1000] == ours[VOICE_HEAD:0x1000] and
          sim.flash[VOICE_START + 0x1000:] == base[VOICE_START + 0x1000:] and
          sim.flash[:VOICE_START] == base[:VOICE_START] and sim.num("refused flash calls") == 0 and
          sim.num("commits") == 0, "only sector 0 changed: its data written, the header still blank "
          "(the refused commit wrote nothing)")
    # a commit on a link without TARGET 2: refused before the job
    sim = Sim("voicenot2", base, "--running", "A", "--maint")
    dev = raw_link(sim)
    try:
        dev.job(up.VOICE, arg=1)
        refused = None
    except up.Refused as e:
        refused = e
    dev.link.close()
    sim.stop()
    check(refused is not None and refused.reason == "voice" and sim.flash == base,
          "a commit without TARGET 2 on the link: voice, nothing changed")

    # a link lost half way: no valid VOICE until the same command runs again
    sim = Sim("voicelost", base, "--running", "A", "--maint", "--drop-after-pages", 40)
    r = sim.update("--write-voice", str(ours_f), "--yes")
    check(r.returncode == 1 and "VOICE on the unit: the VOICE header sector is erased" in r.stdout and
          "run it again" in r.stdout,
          f"link lost while writing the data: exit 1, says the header is erased (exit {r.returncode})")
    r2 = sim.update("--layout")
    sim.stop()
    check(sim.flash[VOICE_START:VOICE_START + VOICE_HEAD] == b"\xff" * VOICE_HEAD and
          sim.flash[VOICE_START + VOICE_HEAD:VOICE_START + 0x2000] == ours[VOICE_HEAD:0x2000] and
          sim.num("commits") == 0,
          "after the cut the header pages are blank, the data of sectors 0 and 1 written: no valid VOICE")
    check("VOICE 0012a000: does NOT check (voice why=index code=-2)" in r2.stdout,
          "--layout after the cut: VOICE does not check")
    sim = Sim("voicelost2", sim.flash, "--running", "A", "--maint")
    r = sim.update("--write-voice", str(ours_f), "--yes")
    sim.stop()
    check(r.returncode == 0 and "wrote the header" in r.stdout and
          sim.flash[VOICE_START:VOICE_START + VOICE_SIZE] == ours,
          f"the same command again: finished, the region equals our image (exit {r.returncode})")

    # a link lost in the erase phase (after 3 sector erases, sector 0's the first)
    sim = Sim("voiceerase", base, "--running", "A", "--maint", "--drop-after-erases", 3)
    r = sim.update("--write-voice", str(ours_f), "--yes")
    sim.stop()
    check(r.returncode == 1 and ("the VOICE header sector is erased" in r.stdout or
                                 "may be erased" in r.stdout) and
          sim.flash[VOICE_START:VOICE_START + 0x1000] == b"\xff" * 0x1000 and
          sim.num("page writes") == 0, f"link lost while erasing: exit 1, says so; sector 0 erased, "
          f"nothing written (exit {r.returncode})")
    sim = Sim("voiceerase2", sim.flash, "--running", "A", "--maint")
    r = sim.update("--write-voice", str(ours_f), "--yes")
    sim.stop()
    check(r.returncode == 0 and sim.flash[VOICE_START:VOICE_START + VOICE_SIZE] == ours,
          f"... the same command again: finished (exit {r.returncode})")

    # a link lost after the data, at the commit (before it runs)
    sim = Sim("voicecommit", base, "--running", "A", "--maint", "--drop-at-commit")
    r = sim.update("--write-voice", str(ours_f), "--yes")
    r2 = sim.update("--layout")
    sim.stop()
    check(r.returncode == 1 and "verify: data CRC32" in r.stdout and
          "the commit was sent but its answer did not arrive" in r.stdout,
          f"link lost at the commit: exit 1, says the commit's outcome is unknown (exit {r.returncode})")
    check(sim.flash[VOICE_START:VOICE_START + VOICE_HEAD] == b"\xff" * VOICE_HEAD and
          sim.flash[VOICE_START + VOICE_HEAD:VOICE_START + VOICE_SIZE] == ours[VOICE_HEAD:] and
          sim.num("commits") == 0 and "VOICE 0012a000: does NOT check" in r2.stdout,
          "... the data all written, the header blank, --layout: does not check")
    sim = Sim("voicecommit2", sim.flash, "--running", "A", "--maint")
    r = sim.update("--write-voice", str(ours_f), "--yes")
    sim.stop()
    check(r.returncode == 0 and "wrote the header" in r.stdout and
          sim.flash[VOICE_START:VOICE_START + VOICE_SIZE] == ours,
          f"... the same command again: sector 0 again, the commit, done (exit {r.returncode})")

    # a TARGET 2 refused by the tool's own check of the unit's table (review L5)
    t = bytearray(base)
    t[0x6000 + 4 + 32 * 3 + 12:0x6000 + 4 + 32 * 3 + 16] = (VOICE_START + 0x1000).to_bytes(4, "little")
    sim = Sim("voicetable", bytes(t), "--running", "A", "--maint")
    r = sim.update("--write-voice", str(ours_f), "--yes")
    sim.stop()
    check(r.returncode == 1 and "differs from the golden one" in r.stdout and
          "VOICE on the unit: nothing was changed" in r.stdout and sim.flash == bytes(t) and
          sim.num("voice heads") == 0, f"the unit's VOICE entry moved: refused before TARGET 2, "
          f"nothing changed (exit {r.returncode})")
    t = bytearray(base)
    t[0x6000 + 4 + 32 * 3 + 16:0x6000 + 4 + 32 * 3 + 20] = (0x500000).to_bytes(4, "little")
    sim = Sim("voiceused", bytes(t), "--running", "A", "--maint")
    r = sim.update("--write-voice", str(ours_f), "--yes")
    sim.stop()
    check(r.returncode == 0 and "the unit's table gives VOICE 0x500000 used bytes" in r.stdout,
          f"the unit's VOICE used bytes differ from golden: said, the image checked against them "
          f"(exit {r.returncode})")
    sim = Sim("voiceused2", bytes(t), "--running", "A", "--maint")
    r = sim.update("--write-voice", str(gold_f), "--yes")
    sim.stop()
    check(r.returncode == 1 and "not a VOICE file the firmware takes" in r.stdout and
          sim.num("voice heads") == 0 and sim.flash == bytes(t),
          f"... the golden VOICE does not fit those used bytes: refused before TARGET 2 (exit "
          f"{r.returncode})")

    # the user's image, when it is there
    if USER_VOICE.exists():
        uv = up.voice_parse(USER_VOICE.read_bytes())
        sim = Sim("voiceuser", base, "--running", "A", "--maint")
        r = sim.update("--write-voice", str(USER_VOICE), "--yes")
        sim.stop()
        check(r.returncode == 0 and f"{uv['sounds']} sounds, default {uv['default']}, list tbxs" in r.stdout
              and sim.flash[VOICE_START:VOICE_START + VOICE_SIZE] == USER_VOICE.read_bytes(),
              f"the user's image {USER_VOICE}: written and checked (exit {r.returncode})")
    else:
        print(f"     {USER_VOICE} missing: the user's image skipped")


def main():
    if not SIM.exists() or not IMAGE.exists():
        raise SystemExit("build firmware/build/timebox-ownhost.bin and firmware/build/host_updbt first")
    try:
        test_constants()
        test_full(SLOT_A)
        test_full(SLOT_B)
        test_differential()
        test_dry_run()
        test_no_reboot()
        test_link_lost()
        test_reconnect()
        test_refusals()
        test_wrong_boot()
        test_misc()
        test_maint()
        test_write_stock_official()
        test_voice()
    finally:
        for f in work.iterdir():
            f.unlink()
        work.rmdir()
    print()
    if failures:
        print(f"check_updbt: {failures} check(s) FAILED")
        sys.exit(1)
    print("check_updbt: all passed")


if __name__ == "__main__":
    main()
