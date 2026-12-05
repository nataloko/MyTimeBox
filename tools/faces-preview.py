#!/usr/bin/env -S uv run --script
# /// script
# requires-python = ">=3.9"
# dependencies = []
# ///
"""Turn the PPM pictures of firmware/test/host_faces.c (and host_vis.c) into PNG files.

Usage: faces-preview.py DIR   (every DIR/*.ppm gets a DIR/*.png next to it)
"""
import struct
import sys
import zlib
from pathlib import Path


def png(path, w, h, rgb):
    raw = b"".join(b"\0" + rgb[y * w * 3:(y + 1) * w * 3] for y in range(h))

    def chunk(tag, data):
        c = struct.pack(">I", len(data)) + tag + data
        return c + struct.pack(">I", zlib.crc32(tag + data))

    path.write_bytes(b"\x89PNG\r\n\x1a\n" + chunk(b"IHDR", struct.pack(">IIBBBBB", w, h, 8, 2, 0, 0, 0))
                     + chunk(b"IDAT", zlib.compress(raw, 9)) + chunk(b"IEND", b""))


def main():
    for f in sorted(Path(sys.argv[1]).glob("*.ppm")):
        parts = f.read_bytes().split(b"\n", 3)
        w, h = map(int, parts[1].split())
        png(f.with_suffix(".png"), w, h, parts[3])
        print(f.with_suffix(".png"))


main()
