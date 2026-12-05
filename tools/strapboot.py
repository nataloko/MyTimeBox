#!/usr/bin/env -S uv run --script
# /// script
# requires-python = ">=3.9"
# dependencies = []
# ///
"""Reset the AK1052 with its TX0 / GPIO6 boot strap held low, to try the
boot ROM's USB mass boot (notes 3.6.1; the strap level is inferred from the
pin's pull-up, the datasheet does not give it).

    strapboot.py [--port-log PORT] [--port-prog PORT] [--listen S]

Runs on the bench host (the PC) with the RP2040-Zero on serprog built with pin state 3
(tools/patches/pico-serprog-kukrimate-wp-hold.patch): state 3 drives GP9
(wired to TX0) low at 2 mA for 400 ms, then releases it.

Steps: put the running firmware in update mode as update.py does (paced
request, wait for @@READY); set pin state 3 on the serprog port; send the
updater's ABORT frame blind (GP9 cannot receive while it drives the line),
so the unit resets with the strap low; wait for the release; listen on the
log port. Stage 1 printing "INIT" means a normal boot (strap not taken);
silence suggests the ROM USB mode: look for a new USB device on the PC the
Timebox USB is plugged into (never a Raspberry Pi bench host). Nothing is written to flash.
From the ROM mode the unit may need a battery disconnect to come back.
"""
import argparse
import importlib.util
import os
import select
import sys
import termios
import time
from pathlib import Path

LOG = "/dev/serial/by-id/usb-TinyUSB_TinyUSB_Device_123456-if02"
PROG = "/dev/serial/by-id/usb-TinyUSB_TinyUSB_Device_123456-if00"
S_CMD_S_PIN_STATE, S_ACK = 0x15, 0x06


def load_update():
    spec = importlib.util.spec_from_file_location("update", Path(__file__).with_name("update.py"))
    mod = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(mod)
    return mod


def raw(fd):
    a = termios.tcgetattr(fd)
    a[0] = a[1] = a[3] = 0
    a[2] = termios.CS8 | termios.CREAD | termios.CLOCAL
    a[6][termios.VMIN] = 0
    a[6][termios.VTIME] = 0
    termios.tcsetattr(fd, termios.TCSANOW, a)
    termios.tcflush(fd, termios.TCIOFLUSH)


def main() -> int:
    ap = argparse.ArgumentParser()
    ap.add_argument("--port-log", default=LOG)
    ap.add_argument("--port-prog", default=PROG)
    ap.add_argument("--listen", type=float, default=5.0)
    a = ap.parse_args()
    up = load_update()
    t0 = time.monotonic()
    link = up.Link(a.port_log, 115200, False, t0)
    dev = up.Device(link, t0, 3, 115200)
    ready = dev.enter()
    up.say(t0, f"READY: device runs build {ready.get('build', '?')}")

    prog = os.open(a.port_prog, os.O_RDWR | os.O_NOCTTY)
    raw(prog)
    os.write(prog, bytes([S_CMD_S_PIN_STATE, 3]))
    deadline = time.monotonic() + 1.0
    ack = b""
    while not ack and time.monotonic() < deadline:
        r, _, _ = select.select([prog], [], [], 0.05)
        if r:
            ack = os.read(prog, 1)
    if ack != bytes([S_ACK]):
        up.say(t0, f"serprog did not ACK pin state 3 ({ack!r}): is the Zero running the build "
               "with it? Leaving the unit in update mode (run update.py --dry-run to leave it)")
        os.close(prog)
        return 1
    up.say(t0, "GP9 (TX0 strap) low for 400 ms; sending ABORT blind: the unit resets")
    link.write(up.encode_frame(up.ABORT, (dev.seq + 1) & 0xFFFF or 1))
    time.sleep(0.6)
    os.close(prog)
    up.say(t0, f"strap released; listening {a.listen:.0f} s on the log port")
    link.drain()
    seen = []
    end = time.monotonic() + a.listen
    while time.monotonic() < end:
        line = link.line(end)
        if line is None:
            break
        seen.append(line)
        print(f"  | {line}")
    if any("INIT" in s for s in seen):
        up.say(t0, "stage 1 INIT: a normal boot, the strap was not taken (wrong level, or the "
               "ROM does not sample it on a watchdog reset)")
        return 2
    if seen:
        up.say(t0, "output but no INIT: see the lines above")
        return 3
    up.say(t0, "silent: possibly the ROM USB mass boot. Look for a new USB device on the PC "
           "(dmesg -w / lsusb). To come back: battery (and USB) off, then on")
    return 0


if __name__ == "__main__":
    sys.exit(main())
