#!/usr/bin/env -S uv run --script
# /// script
# requires-python = ">=3.9"
# dependencies = []
# ///
"""Hold the AK1052 RESET (pin 3, via the RP2040-Zero's GP1) low for a while
without touching the SPI flash lines, using our pico-serprog's local pin
state 2 ("reset only"). Meant for measuring whether the reset line works while
the unit runs on its own battery (notes 3.6.1).

    target-reset.py [seconds] [--port /dev/serial/by-id/...-if00]

Sends NOPs every second to keep the session alive (serprog releases the pins
after 5 s of host silence), then releases everything (pin state 0).
Runs with plain python3 too (stdlib only, Linux termios).
"""
import argparse
import os
import termios
import time

PORT = "/dev/serial/by-id/usb-TinyUSB_TinyUSB_Device_123456-if00"
S_ACK, S_NAK = 0x06, 0x15
S_CMD_NOP, S_CMD_SYNCNOP, S_CMD_S_PIN_STATE = 0x00, 0x10, 0x15


def open_raw(path: str) -> int:
    fd = os.open(path, os.O_RDWR | os.O_NOCTTY)
    attrs = termios.tcgetattr(fd)
    attrs[0] = 0                      # iflag
    attrs[1] = 0                      # oflag
    attrs[2] = termios.CS8 | termios.CREAD | termios.CLOCAL
    attrs[3] = 0                      # lflag: raw
    attrs[6][termios.VMIN] = 0
    attrs[6][termios.VTIME] = 10      # 1 s read timeout
    termios.tcsetattr(fd, termios.TCSANOW, attrs)
    termios.tcflush(fd, termios.TCIOFLUSH)
    return fd


def cmd(fd: int, data: bytes, want: int = 1) -> bytes:
    os.write(fd, data)
    got = b""
    deadline = time.time() + 2
    while len(got) < want and time.time() < deadline:
        got += os.read(fd, want - len(got))
    return got


def main() -> None:
    ap = argparse.ArgumentParser()
    ap.add_argument("seconds", nargs="?", type=float, default=30)
    ap.add_argument("--port", default=PORT)
    a = ap.parse_args()

    fd = open_raw(a.port)
    if cmd(fd, bytes([S_CMD_SYNCNOP]), 2) != bytes([S_NAK, S_ACK]):
        raise SystemExit("no serprog sync on " + a.port)
    if cmd(fd, bytes([S_CMD_S_PIN_STATE, 2])) != bytes([S_ACK]):
        raise SystemExit("pin state 2 not accepted (old serprog firmware?)")
    print(f"reset held low (GP1), SPI pins released, for {a.seconds:.0f} s", flush=True)
    try:
        end = time.time() + a.seconds
        while time.time() < end:
            time.sleep(1)
            if cmd(fd, bytes([S_CMD_NOP])) != bytes([S_ACK]):
                print("warning: no ACK to keep-alive NOP", flush=True)
    finally:
        r = cmd(fd, bytes([S_CMD_S_PIN_STATE, 0]))
        print("released" if r == bytes([S_ACK]) else f"release reply {r!r}", flush=True)
        os.close(fd)


if __name__ == "__main__":
    main()
