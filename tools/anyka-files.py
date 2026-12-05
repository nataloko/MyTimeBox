#!/usr/bin/env -S uv run --script
# /// script
# requires-python = ">=3.10"
# dependencies = []
# ///
"""List and extract the files in an Anyka AK10xx SPI flash image.

The bootloader keeps a file table at 0x6000 (copy at 0x7000):
  entry 0 byte 0 = number of entries, then 32-byte entries:
    +0x00 u8  flag  (meaning unknown; entry 0 holds the count here)
    +0x01 u8  index
    +0x04 u8,u8 attributes (meaning unknown)
    +0x06 char[6] name
    +0x0C u32 space reserved, in KiB
    +0x10 u32 flash offset
    +0x14 u32 bytes used
    +0x18 u32 (always 0 so far)
    +0x1C u32 (always 0xFFFFFFFF so far)

Usage: anyka-files.py IMAGE [--table 0x6000] [--extract OUTDIR]
"""
import argparse
import hashlib
import os
import struct


def parse(data: bytes, table: int) -> list[dict]:
    count = data[table]
    files = []
    for i in range(count):
        e = data[table + 32 * i: table + 32 * (i + 1)]
        flag, idx = e[0], e[1]
        a1, a2 = e[4], e[5]
        name = e[6:12].split(b"\0")[0].decode("ascii", "replace")
        kib, off, used, r18, r1c = struct.unpack_from("<5I", e, 12)
        files.append(dict(i=i, flag=flag if i else None, idx=idx, attr=(a1, a2),
                          name=name, off=off, alloc=kib * 1024, used=used,
                          r18=r18, r1c=r1c))
    return files


def main() -> None:
    ap = argparse.ArgumentParser()
    ap.add_argument("image")
    ap.add_argument("--table", type=lambda s: int(s, 0), default=0x6000)
    ap.add_argument("--extract", metavar="OUTDIR")
    a = ap.parse_args()

    data = open(a.image, "rb").read()
    files = parse(data, a.table)

    print(f"{'#':>2} {'name':6} {'flag':>4} {'attr':>5} {'offset':>10} {'reserved':>10} "
          f"{'used':>10} {'end':>10}  sha256[:12]  first bytes")
    for f in files:
        blob = data[f["off"]:f["off"] + f["used"]]
        flag = "-" if f["flag"] is None else f["flag"]
        print(f"{f['idx']:>2} {f['name']:6} {flag:>4} {f['attr'][0]},{f['attr'][1]:<3} "
              f"0x{f['off']:08X} 0x{f['alloc']:08X} 0x{f['used']:08X} 0x{f['off'] + f['alloc']:08X}"
              f"  {hashlib.sha256(blob).hexdigest()[:12]}  {blob[:12].hex(' ')}")
        if (f["r18"], f["r1c"]) != (0, 0xFFFFFFFF):
            print(f"   note: +0x18=0x{f['r18']:08X} +0x1C=0x{f['r1c']:08X}")
        if a.extract:
            os.makedirs(a.extract, exist_ok=True)
            path = os.path.join(a.extract, f"{f['idx']:02d}_{f['name']}.bin")
            with open(path, "wb") as fh:
                fh.write(blob)
    if a.extract:
        print(f"extracted {len(files)} files to {a.extract}")


if __name__ == "__main__":
    main()
