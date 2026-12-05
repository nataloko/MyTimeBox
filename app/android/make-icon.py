# /// script
# requires-python = ">=3.10"
# dependencies = []
# ///
"""The app's launcher icon: a pixel alarm clock of lit LEDs on navy, written as the vector
drawables of an adaptive icon (background, foreground, and a monochrome layer for themed
icons) plus a PNG preview of the visible circle.

Usage (from app/android): python3 -I make-icon.py app/src/main/res PREVIEW.png
"""
import math
import struct
import sys
import zlib

COLS, ROWS = 15, 16   # grid cells
CELL = 3.3            # dp per cell
GAP = 0.45            # dp of dark gap around each lit cell (the LED look)
OX = 54 - COLS * CELL / 2   # the grid centred in the 108 dp layer
OY = 54 - ROWS * CELL / 2
CC, CR = 7, 8               # clock centre cell

BG_TOP, BG_BOTTOM = "#1B2F70", "#0A1433"
COL = {"ring": "#FFB300", "bell": "#FF5A36", "hand": "#FFFFFF", "dot": "#FF5A36", "led": "#22367A"}

cells = {}  # (col, row) -> kind


def put(c, r, kind):
    if 0 <= c < COLS and 0 <= r < ROWS:
        cells[(c, r)] = kind


def circle(radius):
    """Midpoint circle: the cell offsets of a one cell thick pixel circle."""
    pts, x, y, d = set(), 0, radius, 1 - radius
    while x <= y:
        for a, b in ((x, y), (y, x)):
            for sa in (1, -1):
                for sb in (1, -1):
                    pts.add((sa * a, sb * b))
        if d < 0:
            d += 2 * x + 3
        else:
            d += 2 * (x - y) + 5
            y -= 1
        x += 1
    return pts


ring = circle(6) | circle(5)          # two cells thick
for dx, dy in ring:
    put(CC + dx, CR + dy, "ring")
for r in range(ROWS):                 # the face: unlit LEDs
    for c in range(COLS):
        if (c - CC) ** 2 + (r - CR) ** 2 <= 4.4 ** 2 and (c, r) not in cells:
            put(c, r, "led")
BELL = [(2, 0), (3, 0), (1, 1), (2, 1), (3, 1), (0, 2), (1, 2), (2, 2), (0, 3), (1, 3)]
for c, r in BELL:
    put(c, r, "bell")
    put(COLS - 1 - c, r, "bell")
for k in range(1, 5):                 # minute hand to 12
    put(CC, CR - k, "hand")
for k in range(1, 4):                 # hour hand to 3
    put(CC + k, CR, "hand")
put(CC, CR, "dot")
for c, r in [(3, 15), (4, 15), (4, 14)]:   # feet
    put(c, r, "ring")
    put(COLS - 1 - c, r, "ring")


def rect(c, r):
    x = OX + c * CELL + GAP
    y = OY + r * CELL + GAP
    s = CELL - 2 * GAP
    return x, y, s


def path_for(kinds):
    parts = []
    for (c, r), k in sorted(cells.items()):
        if k in kinds:
            x, y, s = rect(c, r)
            parts.append(f"M{x:.2f},{y:.2f}h{s:.2f}v{s:.2f}h{-s:.2f}z")
    return "".join(parts)


def vector(body):
    return ('<?xml version="1.0" encoding="utf-8"?>\n'
            '<vector xmlns:android="http://schemas.android.com/apk/res/android"\n'
            '    xmlns:aapt="http://schemas.android.com/aapt"\n'
            '    android:width="108dp"\n    android:height="108dp"\n'
            '    android:viewportWidth="108"\n    android:viewportHeight="108">\n' + body + '</vector>\n')


def fill_path(data, color):
    return f'    <path\n        android:fillColor="{color}"\n        android:pathData="{data}" />\n'


def write(outdir, preview):
    import os
    os.makedirs(f"{outdir}/drawable", exist_ok=True)
    os.makedirs(f"{outdir}/mipmap-anydpi-v26", exist_ok=True)
    fg = "".join(fill_path(path_for({k}), COL[k]) for k in ("led", "ring", "bell", "hand", "dot"))
    open(f"{outdir}/drawable/ic_launcher_foreground.xml", "w").write(vector(fg))
    bg = ('    <path android:pathData="M0,0h108v108h-108z">\n'
          '        <aapt:attr name="android:fillColor">\n'
          '            <gradient android:type="linear" android:startX="54" android:startY="0"\n'
          '                android:endX="54" android:endY="108"\n'
          f'                android:startColor="{BG_TOP}" android:endColor="{BG_BOTTOM}" />\n'
          '        </aapt:attr>\n    </path>\n')
    open(f"{outdir}/drawable/ic_launcher_background.xml", "w").write(vector(bg))
    # themed icons: the lit pixels in one colour (the system tints them)
    mono = fill_path(path_for({"ring", "bell", "hand", "dot"}), "#FFFFFFFF")
    open(f"{outdir}/drawable/ic_launcher_monochrome.xml", "w").write(vector(mono))
    open(f"{outdir}/mipmap-anydpi-v26/ic_launcher.xml", "w").write(
        '<?xml version="1.0" encoding="utf-8"?>\n'
        '<adaptive-icon xmlns:android="http://schemas.android.com/apk/res/android">\n'
        '    <background android:drawable="@drawable/ic_launcher_background" />\n'
        '    <foreground android:drawable="@drawable/ic_launcher_foreground" />\n'
        '    <monochrome android:drawable="@drawable/ic_launcher_monochrome" />\n'
        '</adaptive-icon>\n')
    # preview: the 72 dp visible area under a circle mask, 4 px per dp, plus the 66 dp safe zone check
    S = 4
    W = 72 * S
    off = 18  # dp of the layer cut off on each side
    img = bytearray()

    def hexrgb(h):
        h = h.lstrip("#")
        return tuple(int(h[i:i + 2], 16) for i in (0, 2, 4))
    top, bot = hexrgb(BG_TOP), hexrgb(BG_BOTTOM)
    lit = {}
    for (c, r), k in cells.items():
        x, y, s = rect(c, r)
        lit[(c, r)] = (x, y, s, hexrgb(COL[k]))
    worst = 0.0
    for (c, r), k in cells.items():
        if k == "led":
            continue
        x, y, s = rect(c, r)
        for px, py in ((x, y), (x + s, y), (x, y + s), (x + s, y + s)):
            worst = max(worst, math.hypot(px - 54, py - 54))
    for py in range(W):
        img.append(0)
        for px in range(W):
            X = off + (px + 0.5) / S
            Y = off + (py + 0.5) / S
            if math.hypot(X - 54, Y - 54) > 36:
                img += bytes((255, 255, 255))
                continue
            t = Y / 108
            col = tuple(int(top[i] * (1 - t) + bot[i] * t) for i in range(3))
            c, r = int((X - OX) // CELL), int((Y - OY) // CELL)
            if (c, r) in lit:
                x, y, s, rgb = lit[(c, r)]
                if x <= X <= x + s and y <= Y <= y + s:
                    col = rgb
            img += bytes(col)
    raw = zlib.compress(bytes(img), 9)

    def chunk(t, d):
        return struct.pack(">I", len(d)) + t + d + struct.pack(">I", zlib.crc32(t + d) & 0xFFFFFFFF)
    png = b"\x89PNG\r\n\x1a\n" + chunk(b"IHDR", struct.pack(">IIBBBBB", W, W, 8, 2, 0, 0, 0)) + \
        chunk(b"IDAT", raw) + chunk(b"IEND", b"")
    open(preview, "wb").write(png)
    print(f"lit pixels reach {worst:.1f} dp from the centre (safe zone 33, visible circle 36)")


if __name__ == "__main__":
    write(sys.argv[1], sys.argv[2])
