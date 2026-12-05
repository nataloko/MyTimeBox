#!/usr/bin/env -S uv run --script
# /// script
# requires-python = ">=3.10"
# dependencies = []
# ///
"""Build a full flash image that boots a custom PROG from the PROG1 slot.

The vendor stage 1 (flash 0x0..0x7FFF) stays byte for byte. The custom
program goes into the PROG1 slot (flash 0x7A0000, 0xDF000 bytes), and the
file table sector at 0x6000 gets the names swapped PROG <-> PROG1 and
BOARD <-> BOAR1 exactly as the vendor OTA does (fs_ota_swap_slot_names
0x2006A4, ported in swap_slot_names below). BOAR1 (0x87F000) directly
follows PROG1 and equals BOARD, so the swapped BOARD is still valid.

Modes (the positional argument is optional)
  patch  [bin]    golden + firmware bin (default firmware/build/timebox-ownhost.bin, the plain build.sh's build)
                  -> flash-<bin name>.bin, flash-layout.txt, SHA256SUMS in
                  the output directory
  revert [image]  golden + a full image (default: flash-timebox-ownhost.bin,
                  the default patch output, in the output directory)
                  -> flash-revert.bin, the image with the two regions
                  copied back from golden; it must equal golden
  check  [bin]    both of the above in memory, nothing written

Every mode asserts that the bytes outside the two regions equal the golden
dump, prints the changed 4 KiB sectors and the SHA-256 of what it made.
Stdlib only.
"""
import argparse
import hashlib
import os
import struct
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
# The stock flash dump: TIMEBOX_DUMP if set, else the one dumps/timebox-*-golden.bin
# (the name tools/dump-flash.sh gives a dump after two matching reads, with its
# SHA-256 in <dump>.sha256 next to it).
DUMP_GLOB = "dumps/timebox-*-golden.bin"
FIRMWARE = ROOT / "firmware" / "build" / "timebox-ownhost.bin"
OUT_DIR = ROOT / "firmware" / "build"

FLASH_SIZE = 0x1000000
SECTOR = 0x1000
TABLE = 0x6000           # file table sector (SPIP +0x1B = 6 sectors)
TABLE_READ = 0x200       # the vendor swap reads and writes 2 pages of 256
PROG1 = 0x7A0000
SLOT = 0xDF000
BOAR1 = 0x87F000
BOARD = 0x79F000
PROG = 0x6C0000

# flashrom layout regions: (start, end inclusive, name)
REGIONS = [
    (TABLE, TABLE + SECTOR - 1, "filetable"),
    (PROG1, PROG1 + SLOT - 1, "prog1"),
]


def sha256(data):
    return hashlib.sha256(data).hexdigest()


def die(msg):
    print("ERROR: " + msg)
    sys.exit(1)


def find_dump():
    """the stock dump's path, or None when TIMEBOX_DUMP is unset and dumps/ does not
    hold exactly one dump"""
    if os.environ.get("TIMEBOX_DUMP"):
        return Path(os.environ["TIMEBOX_DUMP"])
    found = sorted(ROOT.glob(DUMP_GLOB))
    return found[0] if len(found) == 1 else None


def no_dump_reason():
    found = sorted(ROOT.glob(DUMP_GLOB))
    what = f"{len(found)} files match {DUMP_GLOB}" if found else f"no {DUMP_GLOB}"
    return (f"{what} and TIMEBOX_DUMP is not set; set TIMEBOX_DUMP to the stock 16 MiB "
            f"flash dump, or keep exactly one dump made by tools/dump-flash.sh in dumps/")


GOLDEN = find_dump()


def cstr(b):
    return bytes(b).split(b"\0", 1)[0]


def table_entries(img):
    """(name, flash offset, reserved bytes, used bytes) per file table entry.
    Layout as stage 1 fs_find_file_in_table 0x8005F4 reads it: count in
    byte 0, 32 byte entries from +4, name at entry+2 (6 bytes), reserved
    KiB at entry+8, flash offset at entry+12 (0x800664), used bytes at
    entry+16 (0x800666, returned; 0 means "not found")."""
    count = img[TABLE]
    out = []
    for i in range(count):
        e = TABLE + 4 + 32 * i
        name = cstr(img[e + 2:e + 8]).decode("ascii", "replace")
        resv_kib, off, used = struct.unpack_from("<III", img, e + 8)
        out.append((name, off, resv_kib * 1024, used))
    return out


def swap_slot_names(table):
    """Port of fs_ota_swap_slot_names 0x2006A4..0x200758 on the 512 bytes
    read from the table sector. Names are compared as C strings (stage 1
    boot_name_cmp 0x8001EC) and written with 0x200680: copy up to 6 chars
    while non zero, then a 0 if fewer than 6 were copied."""
    t = bytearray(table)
    pairs = [(b"PROG", b"PROG1"), (b"PROG1", b"PROG"),
             (b"BOARD", b"BOAR1"), (b"BOAR1", b"BOARD")]
    for i in range(t[0]):
        n = 4 + 32 * i + 2
        cur = cstr(t[n:n + 6])
        for old, new in pairs:
            if cur == old:
                for k, ch in enumerate(new[:6]):
                    t[n + k] = ch
                if len(new) < 6:
                    t[n + len(new)] = 0
                break
    return bytes(t)


def in_regions(addr):
    return any(lo <= addr <= hi for lo, hi, _ in REGIONS)


def assert_outside_equal(img, golden, what):
    for lo, hi in [(0, TABLE), (TABLE + SECTOR, PROG1), (PROG1 + SLOT, FLASH_SIZE)]:
        if img[lo:hi] != golden[lo:hi]:
            first = next(i for i in range(lo, hi) if img[i] != golden[i])
            die(f"{what}: byte {first:#x} outside the layout regions differs from golden")
    print(f"{what}: every byte outside {', '.join(n for *_, n in REGIONS)} equals golden")


def changed_sectors(img, golden):
    return [s for s in range(0, FLASH_SIZE, SECTOR) if img[s:s + SECTOR] != golden[s:s + SECTOR]]


def report_sectors(img, golden, what):
    secs = changed_sectors(img, golden)
    for s in secs:
        if not in_regions(s):
            die(f"{what}: changed sector {s:#x} is outside the layout regions")
    print(f"{what}: {len(secs)} changed 4 KiB sector(s)")
    # print as runs to keep it short
    runs, start, prev = [], None, None
    for s in secs:
        if start is None:
            start = prev = s
        elif s == prev + SECTOR:
            prev = s
        else:
            runs.append((start, prev))
            start = prev = s
    if start is not None:
        runs.append((start, prev))
    for a, b in runs:
        n = (b - a) // SECTOR + 1
        print(f"  {a:#08x}..{b + SECTOR - 1:#08x}  ({n} sector{'s' if n > 1 else ''})")
    return secs


def load_golden(path):
    """the dump, checked against the SHA-256 that tools/dump-flash.sh wrote next to it"""
    if path is None:
        die(no_dump_reason())
    path = Path(path)
    if not path.is_file():
        die(f"golden {path} not found")
    g = path.read_bytes()
    if len(g) != FLASH_SIZE:
        die(f"golden is {len(g)} bytes, expected {FLASH_SIZE}")
    sums = Path(str(path) + ".sha256")
    if not sums.is_file():
        die(f"{sums.name} missing next to the golden dump (tools/dump-flash.sh writes it after "
            f"two matching reads; for a dump made otherwise: sha256sum {path.name} > {sums.name})")
    want = (sums.read_text().split() or [""])[0].lower()
    if sha256(g) != want:
        die(f"golden SHA-256 {sha256(g)} is not the verified dump {want} ({sums.name})")
    return g


def check_golden_layout(g):
    ents = {n: (o, r, u) for n, o, r, u in table_entries(g)}
    want = {"PROG": (PROG, SLOT), "BOARD": (BOARD, SECTOR),
            "PROG1": (PROG1, SLOT), "BOAR1": (BOAR1, SECTOR)}
    for n, (o, r) in want.items():
        if n not in ents or ents[n][:2] != (o, r):
            die(f"golden file table entry {n} is {ents.get(n)}, expected offset {o:#x} size {r:#x}")
    if PROG1 + SLOT != BOAR1:
        die("BOAR1 does not directly follow PROG1")
    if g[BOAR1:BOAR1 + SECTOR] != g[BOARD:BOARD + SECTOR]:
        die("BOAR1 differs from BOARD in golden")
    if g[TABLE + TABLE_READ:TABLE + SECTOR] != b"\xff" * (SECTOR - TABLE_READ):
        die("golden table sector is not erased after the 512 bytes the swap rewrites")
    for n in ("PROG", "PROG1", "BOARD", "BOAR1"):
        if ents[n][2] == 0:
            die(f"{n} used size is 0: stage 1 0x800690 refuses a file with used = 0")
    print("golden: file table PROG 0x6c0000, BOARD 0x79f000, PROG1 0x7a0000, "
          "BOAR1 0x87f000 (= BOARD), table sector erased after 0x200")


def make_patch(golden, fw):
    if len(fw) > SLOT:
        die(f"firmware is {len(fw):#x} bytes, slot is {SLOT:#x}")
    img = bytearray(golden)
    img[PROG1:PROG1 + SLOT] = fw + b"\xff" * (SLOT - len(fw))
    # vendor swap: read 2 pages, rename, erase sector 6, write 2 pages
    new_table = swap_slot_names(golden[TABLE:TABLE + TABLE_READ])
    img[TABLE:TABLE + SECTOR] = new_table + b"\xff" * (SECTOR - TABLE_READ)
    img = bytes(img)

    diff = [i for i in range(TABLE, TABLE + SECTOR) if img[i] != golden[i]]
    names = {n: o for n, o, _, _ in table_entries(img)}
    print("patched file table:", ", ".join(f"{n}@{o:#x}" for n, o in names.items()
                                           if n in ("PROG", "PROG1", "BOARD", "BOAR1")))
    if names.get("PROG") != PROG1 or names.get("BOARD") != BOAR1 \
            or names.get("PROG1") != PROG or names.get("BOAR1") != BOARD:
        die("swap did not produce PROG@0x7a0000, BOARD@0x87f000")
    name_fields = set()
    for i in range(golden[TABLE]):
        n = TABLE + 4 + 32 * i + 2
        name_fields.update(range(n, n + 6))
    if any(d not in name_fields for d in diff):
        die("the swap changed bytes outside name fields")
    print(f"file table: {len(diff)} bytes changed, all inside name fields "
          f"({', '.join(f'{d:#x}' for d in diff)}); flag, size, offset fields unchanged; "
          "copy at 0x7000 untouched (stage 1 reads only 0x6000)")
    assert_outside_equal(img, golden, "patch")
    return img


def make_revert(golden, img):
    out = bytearray(img)
    for lo, hi, _ in REGIONS:
        out[lo:hi + 1] = golden[lo:hi + 1]
    out = bytes(out)
    assert_outside_equal(img, golden, "revert input")
    if out != golden:
        die("revert image differs from golden")
    print(f"revert: image equals golden, SHA-256 {sha256(out)}")
    return out


def layout_text():
    return "".join(f"{lo:08x}:{hi:08x} {name}\n" for lo, hi, name in REGIONS)


def write_outputs(out_dir, files):
    out_dir.mkdir(parents=True, exist_ok=True)
    sums = out_dir / "SHA256SUMS"
    lines = {}
    if sums.exists():
        for line in sums.read_text().splitlines():
            h, _, n = line.partition("  ")
            lines[n] = h
    for name, data in files.items():
        (out_dir / name).write_bytes(data)
        lines[name] = sha256(data)
        print(f"wrote {out_dir / name}  sha256 {lines[name]}")
    sums.write_text("".join(f"{h}  {n}\n" for n, h in sorted(lines.items())))
    print(f"wrote {sums}")


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("mode", choices=["patch", "revert", "check"])
    ap.add_argument("path", nargs="?",
                    help=f"patch, check: custom PROG bin (default {FIRMWARE}); "
                         f"revert: full flash image (default <out-dir>/flash-{FIRMWARE.stem}.bin)")
    ap.add_argument("--golden", default=None,
                    help=f"the stock flash dump (default: TIMEBOX_DUMP, else the one {DUMP_GLOB})")
    ap.add_argument("--out-dir", default=str(OUT_DIR))
    a = ap.parse_args()

    golden_path = a.golden or GOLDEN
    golden = load_golden(golden_path)
    print(f"golden: {golden_path}  sha256 {sha256(golden)} (verified)")
    check_golden_layout(golden)
    out_dir = Path(a.out_dir)

    if a.mode in ("patch", "check"):
        fw_path = Path(a.path) if a.path else FIRMWARE
        fw = fw_path.read_bytes()
        print(f"firmware: {fw_path}  {len(fw):#x} bytes  sha256 {sha256(fw)}")
        img = make_patch(golden, fw)
        report_sectors(img, golden, "patch")
        print(f"file table sector 0x6000..0x6fff sha256: golden {sha256(golden[TABLE:TABLE + SECTOR])}, "
              f"swapped (PROG = PROG1 slot) {sha256(img[TABLE:TABLE + SECTOR])}")
        print(f"patch image sha256 {sha256(img)}")
        print("layout:\n" + layout_text(), end="")
        if a.mode == "patch":
            write_outputs(out_dir, {f"flash-{fw_path.stem}.bin": img,
                                    "flash-layout.txt": layout_text().encode()})
        else:
            rev = make_revert(golden, img)
            report_sectors(rev, golden, "revert")
            print("check passed")
    else:
        src = Path(a.path) if a.path else out_dir / f"flash-{FIRMWARE.stem}.bin"
        img = src.read_bytes()
        if len(img) != FLASH_SIZE:
            die(f"{src} is {len(img)} bytes, expected {FLASH_SIZE}")
        print(f"revert input: {src}  sha256 {sha256(img)}")
        report_sectors(img, golden, "revert input")
        rev = make_revert(golden, img)
        write_outputs(out_dir, {"flash-revert.bin": rev,
                                "flash-layout.txt": layout_text().encode()})


if __name__ == "__main__":
    main()
