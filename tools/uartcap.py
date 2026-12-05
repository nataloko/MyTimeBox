#!/usr/bin/env -S uv run --script
# /// script
# requires-python = ">=3.9"
# dependencies = []
# ///
"""Passive raw capture of the Timebox UART0 log port: prints each line with a
timestamp, plus the raw hex of any early bytes, and keeps a copy in a file.

    uartcap.py [seconds] [outfile]
"""
import os
import select
import sys
import termios
import time

PORT = "/dev/serial/by-id/usb-TinyUSB_TinyUSB_Device_123456-if02"


def main() -> int:
    secs = float(sys.argv[1]) if len(sys.argv) > 1 else 300.0
    out = sys.argv[2] if len(sys.argv) > 2 else f"uartcap-{int(time.time())}.log"
    fd = os.open(PORT, os.O_RDWR | os.O_NOCTTY)
    a = termios.tcgetattr(fd)
    a[0] = a[1] = a[3] = 0
    a[2] = termios.CS8 | termios.CREAD | termios.CLOCAL
    a[4] = a[5] = termios.B115200
    a[6][termios.VMIN] = 0
    a[6][termios.VTIME] = 0
    termios.tcsetattr(fd, termios.TCSANOW, a)
    print(f"listening {secs:.0f} s on {PORT}, copy in {out}", flush=True)
    t0 = time.monotonic()
    total = 0
    line = b""
    with open(out, "wb") as log:
        while time.monotonic() - t0 < secs:
            r, _, _ = select.select([fd], [], [], 0.2)
            if not r:
                continue
            d = os.read(fd, 4096)
            if not d:
                continue
            log.write(d)
            log.flush()
            if total < 64:
                print(f"{time.monotonic() - t0:7.2f} raw {d[:64].hex()}", flush=True)
            total += len(d)
            for c in d:
                if c == 10:
                    print(f"{time.monotonic() - t0:7.2f} | {line.decode('latin1')}", flush=True)
                    line = b""
                elif c != 13:
                    line += bytes([c])
    os.close(fd)
    if line:
        print(f"partial: {line.decode('latin1')}")
    print(f"total bytes {total}")
    return 0


if __name__ == "__main__":
    sys.exit(main())
