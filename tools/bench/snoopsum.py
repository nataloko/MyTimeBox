#!/usr/bin/env -S uv run --script
# /// script
# requires-python = ">=3.9"
# dependencies = []
# ///
"""Quick summary of btsnoop files: format, packet counts, time range, and
whether the clock appears (its classic address, given with --unit or in
TIMEBOX_UNIT_ADDR; default the stand in 11:75:58:00:bd:2d).

    snoopsum.py [--unit AA:BB:CC:DD:EE:FF] FILE...
"""
import datetime
import os
import struct
import sys
from collections import Counter

EPOCH_DELTA_US = 0x00DCDDB30F2F8000          # btsnoop time zero (year 0) to 1970
UNIT = os.environ.get("TIMEBOX_UNIT_ADDR", "11:75:58:00:bd:2d")


def when(ts):
    return datetime.datetime.fromtimestamp((ts - EPOCH_DELTA_US) / 1e6, datetime.timezone.utc)


def summary(path):
    data = open(path, "rb").read()
    magic, ver, link = data[:8], *struct.unpack(">II", data[8:16])
    print(f"{path}\n  header {magic!r} version {ver} datalink {link} "
          f"({'H4 / UART' if link == 1002 else 'other'})")
    if magic != b"btsnoop\0":
        print("  NOT a btsnoop file")
        return
    off, n, kinds, first, last, tb, sizes = 16, 0, Counter(), None, None, 0, Counter()
    while off + 24 <= len(data):
        olen, ilen, flags, drops, ts = struct.unpack(">IIIIq", data[off:off + 24])
        pkt = data[off + 24:off + 24 + ilen]
        off += 24 + ilen
        n += 1
        first = first or ts
        last = ts
        t = pkt[0] if pkt else -1
        kinds[{1: "cmd", 2: "acl", 3: "sco", 4: "evt", 5: "iso"}.get(t, f"type{t}")] += 1
        if TIMEBOX in pkt:
            tb += 1
        if t == 2:
            sizes["acl truncated" if ilen < olen else "acl full"] += 1
    print(f"  {n} packets {dict(kinds)}; {dict(sizes)}")
    if first:
        print(f"  {when(first):%Y-%m-%d %H:%M:%S} .. {when(last):%H:%M:%S} UTC")
    print(f"  packets naming the Timebox address: {tb}")


args = sys.argv[1:]
if args[:1] == ["--unit"] and len(args) > 1:
    UNIT, args = args[1], args[2:]
TIMEBOX = bytes.fromhex(UNIT.replace(":", ""))[::-1]   # BD_ADDR as sent over HCI (little endian)
for p in args:
    summary(p)
