#!/usr/bin/env -S uv run --script
# /// script
# requires-python = ">=3.10"
# dependencies = []
# ///
"""Split a flash image into regions by content type.

Each 4 KiB block is classed by Shannon entropy and fill bytes, then runs of
the same class are merged. Short runs (< --min blocks) are absorbed into the
neighbouring region so the map stays readable.

Usage: region-map.py IMAGE [--block 4096] [--min 4]
"""
import argparse
import math
import re
from collections import Counter


def entropy(b: bytes) -> float:
    n = len(b)
    return -sum(c / n * math.log2(c / n) for c in Counter(b).values())


def classify(b: bytes) -> str:
    if b.count(0xFF) == len(b):
        return "erased"
    if b.count(0x00) == len(b):
        return "zero"
    e = entropy(b)
    if e >= 7.6:
        return "high (compressed/encoded)"
    if e >= 4.5:
        return "mid (code/tables)"
    return "low (sparse/padded data)"


def main() -> None:
    ap = argparse.ArgumentParser()
    ap.add_argument("image")
    ap.add_argument("--block", type=int, default=4096)
    ap.add_argument("--min", type=int, default=4, help="min run length in blocks")
    a = ap.parse_args()

    data = open(a.image, "rb").read()
    bs = a.block
    classes = [classify(data[i:i + bs]) for i in range(0, len(data), bs)]

    # merge runs
    runs: list[list] = []
    for i, c in enumerate(classes):
        if runs and runs[-1][0] == c:
            runs[-1][2] = i + 1
        else:
            runs.append([c, i, i + 1])
    # absorb short runs into the previous run
    merged: list[list] = []
    for r in runs:
        if merged and (r[2] - r[1] < a.min or merged[-1][0] == r[0]):
            merged[-1][2] = r[2]
        else:
            merged.append(r)

    print(f"{'start':>10} {'end':>10} {'size':>9}  {'entropy':>7}  class / sample strings")
    for c, s, e in merged:
        chunk = data[s * bs:e * bs]
        ent = entropy(chunk)
        strs = [m.decode() for m in re.findall(rb"[ -~]{8,}", chunk)[:200]]
        strs = [x for x in strs if len(set(x)) > 4][:3]
        sample = "  | " + " | ".join(x[:40] for x in strs) if strs else ""
        print(f"0x{s * bs:08X} 0x{e * bs:08X} {(e - s) * bs // 1024:>7}K  {ent:7.2f}  {c}{sample}")


if __name__ == "__main__":
    main()
