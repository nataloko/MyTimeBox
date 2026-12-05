#!/usr/bin/env -S uv run --script
# /// script
# requires-python = ">=3.9"
# dependencies = []
# ///
"""Compare flash reads with each other and with the golden dump.

    readcmp.py GOLDEN READ [READ...]

Regions our work changed on purpose (file table, PROG1, settings store) are
reported separately; everywhere else a read must equal golden.
"""
import sys
from collections import Counter

CHANGED = [(0x6000, 0x7000, "filetable"), (0x7A0000, 0x87F000, "prog1"),
           (0xC1C000, 0xC20000, "settings")]


def region(off):
    for lo, hi, name in CHANGED:
        if lo <= off < hi:
            return name
    return "other"


def diff(x, y, cap=None):
    out = []
    n = min(len(x), len(y))
    step = 1 << 16
    for base in range(0, n, step):
        if x[base:base + step] == y[base:base + step]:
            continue
        for i in range(base, min(base + step, n)):
            if x[i] != y[i]:
                out.append(i)
    return out


def summary(tag, x, y):
    d = diff(x, y)
    by = Counter(region(i) for i in d)
    print(f"{tag}: {len(d)} differing bytes; by region {dict(by)}")
    other = [i for i in d if region(i) == "other"]
    if other:
        bits = Counter()
        for i in other:
            v = x[i] ^ y[i]
            for b in range(8):
                if v >> b & 1:
                    bits[b] += 1
        print(f"   outside changed regions: first {other[0]:#x} last {other[-1]:#x}, "
              f"flipped bit counts {dict(sorted(bits.items()))}")
        for i in other[:8]:
            print(f"     {i:#08x}: {x[i]:02x} vs {y[i]:02x}")
    return d


def main() -> int:
    gold = open(sys.argv[1], "rb").read()
    reads = [open(p, "rb").read() for p in sys.argv[2:]]
    for p, r in zip(sys.argv[2:], reads):
        print(f"{p}: {len(r)} bytes")
        summary("  vs golden", gold, r)
    if len(reads) >= 2:
        summary("read a vs read b", reads[0], reads[1])
    return 0


if __name__ == "__main__":
    sys.exit(main())
