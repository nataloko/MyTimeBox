#!/usr/bin/env -S uv run --script
# /// script
# requires-python = ">=3.10"
# dependencies = []
# ///
"""Parse the UART2 byte stream written by host_screen.c the way the stock
GD32 firmware does, and check what the panel would show.

host_screen.c runs drivers/screen.c and app/display.c; this script renders
every frame again from its own copy of the 3x5 font and layout and compares
pixel by pixel, so the encoder, the packet framing and the picture are all
checked.

Receiver model (analysis/gd32/deepdive/G2-link.md 5.1, 5.2, 4.3):
  * bytes reach the parser only in whole 32 byte DMA chunks; the chunk
    phase depends on when the GD32 armed its DMA, so all 32 phases are tried
  * parser: state 0 waits for AA, then len lo, len hi, type, payload[len],
    then BB dispatches (anything else drops the packet); type 0 allows
    len <= 0x44C, other types len <= 0x40
  * type 0 payload = Divoom frame: AA, u16 len, u16 time, flag, count,
    palette, indices with bpp bits LSB first (bpp rule of
    pix_bits_per_index 0x08000FBC), pixel n = y*16 + x, orientation 0
Usage: check_wire.py <stream.bin> <frames.txt>
"""
import sys

BLACK, RED, GREEN, WHITE, BLUE = (0, 0, 0), (255, 0, 0), (0, 255, 0), (255, 255, 255), (0, 128, 255)

# app/display.c, written out again: rows top first, "#" = lit
FONT = {
    0: ["###", "#.#", "#.#", "#.#", "###"], 1: [".#.", "##.", ".#.", ".#.", "###"],
    2: ["###", "..#", "###", "#..", "###"], 3: ["###", "..#", "###", "..#", "###"],
    4: ["#.#", "#.#", "###", "..#", "..#"], 5: ["###", "#..", "###", "..#", "###"],
    6: ["###", "#..", "###", "#.#", "###"], 7: ["###", "..#", "..#", "..#", "..#"],
    8: ["###", "#.#", "###", "#.#", "###"], 9: ["###", "#.#", "###", "..#", "###"],
}


def bpp(n):
    n &= 0xFF
    if n == 0:
        return 8
    bits = [i for i in range(9) if n >> i & 1]
    return bits[0] if len(bits) == 1 else bits[-1] + 1


def parse(stream, phase):
    """Return the dispatched packets as (type, payload)."""
    data = bytes(phase) + stream          # idle zeros shift the chunk phase
    usable = len(data) // 32 * 32         # a trailing partial chunk is never seen
    out, state, plen, ptype, payload = [], 0, 0, 0, bytearray()
    for b in data[:usable]:
        if state == 0:
            if b == 0xAA:
                state = 1
        elif state == 1:
            plen, state = b, 2
        elif state == 2:
            plen += b << 8
            payload = bytearray()
            state = 3
        elif state == 3:
            ptype = b
            limit = 0x44C if ptype == 0 else 0x40
            if plen > limit:
                state = 0
            else:
                state = 4 if plen else 5
        elif state == 4:
            payload.append(b)
            if len(payload) >= plen:
                state = 5
        else:
            state = 0
            if b == 0xBB:
                out.append((ptype, bytes(payload)))
    return out


def decode(frame):
    assert frame[0] == 0xAA, "frame must start with AA"
    ln = frame[1] | frame[2] << 8
    assert ln == len(frame), f"inner length {ln} != payload length {len(frame)}"
    flag, cnt = frame[5], frame[6]
    assert flag == 0, "the firmware sends only flag 0 frames"
    n = cnt or 256
    pal = [tuple(frame[7 + 3 * i:10 + 3 * i]) for i in range(n)]
    b = bpp(len(pal))
    p = 7 + 3 * n
    assert ln == p + (256 * b + 7) // 8, "frame length does not match bpp rule"
    px = []
    for i in range(256):
        v = 0
        for k in range(b):
            bit = b * i + k
            v |= (frame[p + (bit >> 3)] >> (bit & 7) & 1) << k
        assert v < len(pal), f"index {v} >= palette size {len(pal)}"
        px.append(pal[v])
    return px


def put_digits(px, text, x0, y0, colour):
    for i, ch in enumerate(text):
        for r, row in enumerate(FONT[int(ch)]):
            for c, cell in enumerate(row):
                if cell == "#":
                    px[(y0 + r) * 16 + x0 + 4 * i + c] = colour


def expected_picture(seconds, quarter, ok, build):
    """Layout of app/display.c: bar at y 1; digits at y 3..7, x 1, 5, 9, 13;
    the build number (modulo 10000, none if negative) centred at y 9..13 in
    blue; status row y 15."""
    px = [BLACK] * 256
    for i in range(4):
        px[1 * 16 + (quarter & 3) * 4 + i] = GREEN
    put_digits(px, f"{seconds % 10000:04d}", 1, 3, WHITE)
    if build >= 0:
        text = str(build % 10000)
        put_digits(px, text, (16 - (4 * len(text) - 1)) // 2, 9, BLUE)
    for x in range(16):
        px[15 * 16 + x] = GREEN if ok else RED
    return px


def main():
    stream = open(sys.argv[1], "rb").read()
    cases = [tuple(int(v) for v in line.split()) for line in open(sys.argv[2]) if line.strip()]
    for phase in range(32):
        pk = parse(stream, phase)
        assert [t for t, _ in pk[:3]] == [1, 4, 2], f"phase {phase}: first packets {pk[:3]}"
        assert pk[0][1] == bytes([40]) and pk[1][1] == bytes([0]) and pk[2][1] == bytes([1])
        frames = pk[3:]
        assert len(frames) == len(cases), \
            f"phase {phase}: {len(frames)} frames dispatched, expected {len(cases)}"
        for (t, f), (sec, q, ok, build) in zip(frames, cases):
            assert t == 0, "frame packet type"
            assert decode(f) == expected_picture(sec, q, ok, build), f"frame {sec} {q} {ok} {build} differs"
    print(f"wire stream {len(stream)} bytes: brightness 40, orientation 0, display on, "
          f"{len(cases)} uptime frames dispatched intact and equal to the expected "
          "pictures for all 32 chunk phases")
    print(f"frame {len(parse(stream, 0)[3][1])} bytes (5 colours, 3 bits per pixel)")


if __name__ == "__main__":
    main()
