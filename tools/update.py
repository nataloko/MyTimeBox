#!/usr/bin/env -S uv run --script
# /// script
# requires-python = ">=3.9"
# dependencies = []
# ///
"""Install a timebox firmware build over the UART link or over Bluetooth,
with the battery and USB connected (firmware/README.md "Updater" and
"Bluetooth update (plan 11)").

    update.py [image] [--port PORT] [--dry-run | --verify-reboot | --full] [--no-reboot] [-v]
    update.py [image] --bt ADDR [--info | --dry-run | --verify-reboot | --full] [--no-reboot] [-v]
    update.py --bt ADDR --layout | --setup --yes | --relocate --yes |
              --write-stock DUMP_OR_OFFICIAL.bin --yes | --back-to-stock --yes |
              --write-voice VOICE.bin --yes

image defaults to firmware/build/timebox-ownhost.bin (linked at 0x200000, at most
0xDF000 bytes; padded with 0xFF to the slot).

UART path: the running firmware must have the updater. Steps: send
"@@TBX UPDATE", wait for READY (prints the running build and the slot it
writes: the running slot, A 0x7A0000 or B 0x9E0000); compare: ask the device
for the CRC32 of each 64 KiB block of the slot and, inside every block that
differs from the padded image, of each 4 KiB sector; erase only the sectors
that differ (one ERASE frame per run of them, at most one 64 KiB block per
frame) and write those of them that are not blank in the image; ask for the
CRC32 of the whole slot and compare it with the padded image, then REBOOT
(carrying that CRC32; the device refuses it otherwise) and report the new
boot: stage 1 "INIT", the banner with the build id, "selftest: N of N
passed". Sectors that do not change between builds (until plan 20 M8.4
also the BBLib2 ranges of a BT=1 image) are skipped after the first
install. The device side is the protocol v1 of the updater, unchanged:
compare uses its CRC command.

Bluetooth path (--bt ADDR, plan 11): RFCOMM channel 7 of the unit (Linux
BlueZ socket, no SDP), the unit keeps running normally. The same frames go
to the slot that does NOT run (READY v2 names it: slot=<inactive>
running=<active>); the same compare, erase, write and whole slot CRC; then
SWITCH (carrying that CRC32) instead of REBOOT: the unit swaps the two slot
names in its file table, starts the trial of the new build and reboots
about 300 ms after the ACK. The tool then reconnects (retries for up to 60 s:
after a boot the unit pages the last phone for 30 s and allows one link at a
time), reads READY again and checks that it now runs the slot just written
with the image's build id. The build is confirmed after 60 s of running;
"tbx.py slot" shows it. Needs: the phone disconnected from the unit, and
the PC paired once (pairing mode on the unit: clock key held 6 s; then
bluetoothctl: scan on, pair ADDR, trust ADDR).

    --info           (--bt) connect, print READY, ABORT, close
    --dry-run        READY, CRC32 of the slot compared with the image, the
                     sectors an update would erase and write, then ABORT
                     (UART: the device reboots its unchanged firmware;
                     Bluetooth: the link is closed, the unit goes on)
    --verify-reboot  no erase or write: CRC32 of the slot, REBOOT (SWITCH
                     over Bluetooth) if it equals the image (after an
                     earlier --no-reboot)
    --full           no compare: erase the whole slot (64 KiB frames) and
                     write every sector of the image that is not blank
    --no-reboot      transfer and verify, then no REBOOT / SWITCH (UART: the
                     device stays in update mode; Bluetooth: the link is
                     closed, the slot holds the image)
    --connect-wait S (--bt) seconds to try the first connection (default 20)
    --reconnect-wait S  (--bt) seconds to wait for the unit after the
                     SWITCH (default 60)

File table and program slots over Bluetooth (plan 14,
analysis/bt/14-unit2-plan.md; README "Maintenance helper"). Every write
needs --yes; each is one guarded operation on the unit, which refuses
anything but the layouts it knows:

    --layout         the file table (both copies' CRC32, every entry), the
                     running slot (XIP window), PROGB, the trial, and what
                     each program slot holds (stock: PROGV1.0.0.8 with the
                     golden CRC32 705f562a; ours: the build id; blank; other)
    --setup          add slot B to the table (PROGB, LEAVE shortened), as
                     tbx.py slot setup over the UART; the normal firmware too
    --relocate       helper only: the helper runs from 0x6C0000 (the stock
                     updater put it there): copy it to slot A 0x7A0000, make
                     that PROG, reboot; then reconnect and show the layout
    --write-stock GOLDEN.bin  helper only: the stock program (0x6C0000..
                     +0xD26B0 of the golden dump, or 0x7000..+0xD26B0 of
                     Divoom's official 21059 update file, `bt-ota.py fetch`;
                     its CRC32 and header checked first) into the stock
                     slot 0x6C0000 (PROG1, not running),
                     0xFF after it; differential like an update; the unit
                     checks the whole slot (STOCK) at the end. Nothing to do
                     when the slot holds the golden program already (any tail)
    --back-to-stock  helper only. Helper at slot A or B: the golden file
                     table (needs the golden stock program at 0x6C0000), the
                     stock firmware runs from 0x6C0000 after the reboot. Helper
                     at 0x6C0000 (the stock updater put it there; also when
                     --relocate is refused): the table named as before that
                     stock update, no copy (needs a stock program in slot A
                     0x7A0000, which the stock updater left there): the stock
                     firmware runs from slot A again and its own updater
                     works. Our update service is gone after either
    --write-voice VOICE.bin  helper only (plan 15,
                     analysis/app/15-alarm-sounds-plan.md 3.6): a VOICE
                     region image (0x596000 bytes, tools/make-voice.py's
                     voice-region.bin) into the VOICE region 0x12A000. The
                     image is checked here first (the firmware's rules: the
                     index of 52 entries, sum32 and length, the TBXS sound
                     list, the sum32 of the data); the unit checks its header
                     again (TARGET 2, against its own table's VOICE entry) and
                     keeps it before anything is erased; differential like an
                     update, the data only (sector 0, the header's, erased
                     first whenever anything differs); then the unit's commit
                     (VOICE arg 1): it sums the data against the header and
                     only then writes the header itself; then the whole
                     region's CRC32. A write that stops half way leaves no
                     valid VOICE (the normal firmware then rings the beep and
                     offers the stock list); the tool says how far it got,
                     and the same command again finishes it. --layout of the
                     helper also shows whether the VOICE region checks

If an update stops half way the slot is broken, but the running build is
not (UART: the device stays in update mode, watchdog fed, and this tool can
simply be run again; Bluetooth: the unit goes on running its own slot and
the inactive slot is only half written). Run the same command again: the
compare finds the sectors still to do. If a UART update was reset meanwhile,
recover with the battery-off flashrom path (tools/flash-prog1.sh,
firmware/README.md).

Exit code 0 on success (UART: new banner seen with the expected build id and
all self tests passed; Bluetooth: the unit runs the new slot and build), 1 on
any failure, 2 for bad arguments.
Stdlib only, Linux termios and BlueZ sockets; runs with uv or plain python3.
"""
import argparse
import os
import re
import select
import socket
import struct
import sys
import termios
import time
import zlib
from pathlib import Path

PORT = "/dev/serial/by-id/usb-TinyUSB_TinyUSB_Device_123456-if02"
DEFAULT_IMAGE = Path(__file__).resolve().parent.parent / "firmware" / "build" / "timebox-ownhost.bin"
SLOT_A = 0x7A0000
SLOT_B = 0x9E0000
SLOTS = (SLOT_A, SLOT_B)
SLOT_FLASH = SLOT_A                # slot A: the slot the UART updater wrote until plan 11
SLOT_SIZE = 0xDF000
SECTOR = 4096
BLOCK = 65536
MAX_DATA = 4096
SOL_BLUETOOTH, BT_SECURITY, BT_SECURITY_MEDIUM = 274, 4, 2   # <bluetooth/bluetooth.h>
BT_CHANNEL = 7                     # RFCOMM server channel of the update link (bt_host.h)
MAGIC_LINE = b"@@TBX UPDATE\n"
FRAME_MAGIC = b"TBXF"
HEADER = b"TIMEBOX custom PROG "
PING, ERASE, WRITE, CRC, REBOOT, ABORT, SWITCH = 1, 2, 3, 4, 5, 6, 7
LAYOUT, SETUP, TARGET, STOCK, RELOCATE, BACK = 8, 9, 10, 11, 12, 13     # plan 14
VOICE = 14                                                              # plan 15
NAMES = {PING: "PING", ERASE: "ERASE", WRITE: "WRITE", CRC: "CRC", REBOOT: "REBOOT",
         ABORT: "ABORT", SWITCH: "SWITCH", LAYOUT: "LAYOUT", SETUP: "SETUP", TARGET: "TARGET",
         STOCK: "STOCK", RELOCATE: "RELOCATE", BACK: "BACK", VOICE: "VOICE"}
ITEM_ENTRY, ITEM_SLOT = 0x10, 0x20  # LAYOUT items: 0 summary, 0x10 + entry, 0x20 + program slot
SLOT_STOCK = 0x6C0000              # the stock program's slot (PROG in the golden table)
PROG_SLOTS = (SLOT_STOCK, SLOT_A, SLOT_B)
STOCK_ID = b"PROGV1.0.0.8"
STOCK_LEN = 0xD26B0                # the stock program's used bytes (golden table)
STOCK_CRC = 0x705F562A             # their CRC32 in the golden dump
OFFICIAL_PROG = 0x7000             # the stock program in Divoom's official update file
RELOCATE_S = 240.0                 # copying 0xDF000 bytes, 4 KiB per main loop pass, and the checks
TGT_VOICE = 2                      # TARGET arg: the VOICE region (plan 15), the header as payload
VOICE_START = 0x12A000             # the VOICE file (golden table entry 3)
VOICE_SIZE = 0x596000              # its reserved size, up to the stock slot
VOICE_USED = 0x586700              # its used bytes in the table (our images keep them)
VOICE_HEAD = 0x400                 # index, sum32 and length, sound list; then the data
VOICE_ENTRIES, VOICE_SUM_AT, VOICE_LIST_AT = 52, 0x1A0, 0x1A8
VOICE_STOCK_SOUNDS, VOICE_STOCK_DEFAULT, VOICE_LIST_MAX = 12, 8, 32
VOICE_S = 300.0                    # the unit's VOICE check: up to 5.5 MiB summed, 4 KiB per pass
RETRY_REASONS = {"crc", "flash"}   # link or flash hiccup: send the same frame again
BYTE_GAP_S = 0.3                   # > the device's 0.2 s frame gap timeout
BT_READY_WAIT_S = 10.0             # connected, then READY must follow
BT_CONNECT_S = 10.0                # one connection attempt
BT_RETRY_GAP_S = 2.0
BT_SETTLE_S = 5.0                  # after the SWITCH ACK: the unit resets 300 ms later, boots in about 5 s
# what a refusal of the Bluetooth link means (plain words, after "refused by the device: <reason>")
HINTS = {
    "trial": "the running build is still on trial (not confirmed): wait until tbx.py slot says "
             "trial=confirmed (60 s of running), or go back with tbx.py slot swap",
    "noslot": "the unit has no second slot to write: the running slot is unknown or the file "
              "table and the XIP window disagree (tbx.py slot and the boot log show both)",
    "table": "the unit cannot change its file table (why= says why): before the first switch "
             "add slot B once (update.py --bt ADDR --setup --yes, or tbx.py slot setup --yes "
             "over the UART); update.py --bt ADDR --layout shows the table",
    "maint": "a maintenance helper operation: the unit runs the normal firmware; install "
             "build/timebox-ownhost-maint.bin first (MAINT=1 build.sh; README \"Maintenance helper\")",
    "stock": "the stock slot 0x6C0000 does not hold the golden stock program (PROGV1.0.0.8, "
             "CRC32 705f562a of 0xD26B0 bytes, 0xFF after it), or the data sent is not it; "
             "--layout shows what the unit has",
    "running": "the operation is not for the slot that runs (xip= is the running slot): "
               "--relocate needs the helper at 0x6C0000, --write-stock and --back-to-stock "
               "the helper at slot A or B; --layout shows it",
    "content": "slot A 0x7A0000 holds no stock program (a --relocate began to copy the helper "
               "there?): --back-to-stock cannot start it; run --relocate --yes again to finish",
    "done": "the stock slot holds the golden stock program already: nothing to write",
    "voice": "the VOICE header (index, sum32 and length, TBXS list) or the VOICE region does not "
             "check on the unit (why= says what); why=table: the file table's VOICE entry is not "
             "the golden one (0x12A000, 0x596000 bytes)",
    "image": "the slot does not start with a timebox image header",
    "nocrc": "the whole slot CRC was not taken after the last change",
    "badcrc": "the whole slot CRC differs from the one sent",
}


class Fail(Exception):
    pass


class LinkLost(Fail):
    """The other end closed the link or it broke."""


class Refused(Fail):
    """A NAK the tool does not retry: .reason and the fields after it."""

    def __init__(self, text, reason, fields):
        super().__init__(text)
        self.reason = reason
        self.fields = fields


def fields_of(words) -> dict:
    """['a=1', 'b=x'] -> {'a': '1', 'b': 'x'}"""
    return dict(w.partition("=")[::2] for w in words if "=" in w)


def crc32(data: bytes, crc: int = 0) -> int:
    return zlib.crc32(data, crc) & 0xFFFFFFFF


def encode_frame(ftype: int, seq: int, off: int = 0, length: int = 0, arg: int = 0,
                 payload: bytes = b"", flags: int = 0) -> bytes:
    body = FRAME_MAGIC + struct.pack("<BBHIII", ftype, flags, seq & 0xFFFF, off, length,
                                     arg) + payload
    return body + struct.pack("<I", crc32(body))


def build_id_of(image: bytes) -> str:
    """The build id from the image header at 0x200000 ("TIMEBOX custom PROG <id>")."""
    if not image.startswith(HEADER):
        return "?"
    return image[len(HEADER):image.index(b"\0", len(HEADER))].decode("ascii", "replace")


def parse_ready(line: str) -> dict:
    """'@@READY v1 slot=007a0000 size=000df000 page=4096 build=<id>' -> fields
    (v2, Bluetooth: also running=<hex>)."""
    parts = line.split()
    out = {"version": parts[1] if len(parts) > 1 else ""}
    for p in parts[2:]:
        k, _, v = p.partition("=")
        out[k] = v
    return out


def slot_of(text):
    try:
        return int(text, 16)
    except (TypeError, ValueError):
        return None


def slot_name(addr) -> str:
    return {SLOT_A: "A", SLOT_B: "B"}.get(addr, "?")


class Link:
    """Raw serial port (or pseudo terminal) or a stream socket (RFCOMM, or the
    test's unix socket), lines from the device."""

    def __init__(self, path: str, baud: int, verbose: bool, t0: float, sock=None):
        self.sock = sock
        self.stream = sock is not None
        self.eof = False
        if sock is not None:
            self.fd = sock.fileno()
        else:
            self.fd = os.open(path, os.O_RDWR | os.O_NOCTTY)
            attrs = termios.tcgetattr(self.fd)
            speed = getattr(termios, f"B{baud}", None)
            if speed is None:
                raise Fail(f"unsupported baud rate {baud}")
            attrs[0] = 0                      # iflag
            attrs[1] = 0                      # oflag
            attrs[2] = termios.CS8 | termios.CREAD | termios.CLOCAL
            attrs[3] = 0                      # lflag: raw
            attrs[4] = attrs[5] = speed
            attrs[6][termios.VMIN] = 0
            attrs[6][termios.VTIME] = 0
            termios.tcsetattr(self.fd, termios.TCSANOW, attrs)
            termios.tcflush(self.fd, termios.TCIOFLUSH)
        self.buf = b""
        self.verbose = verbose
        self.t0 = t0
        self.log = []                     # (time, line) of device log lines
        self.sent = self.received = 0     # bytes on the link

    def close(self):
        if self.sock is not None:
            self.sock.close()
        else:
            os.close(self.fd)

    def write(self, data: bytes):
        view = memoryview(data)
        while view:
            try:
                n = os.write(self.fd, view)
            except OSError as e:
                if self.stream:
                    raise LinkLost(f"cannot send: {e}")
                raise
            self.sent += n
            view = view[n:]

    def _fill(self, timeout: float) -> bool:
        r, _, _ = select.select([self.fd], [], [], max(0.0, timeout))
        if not r:
            return False
        try:
            data = os.read(self.fd, 4096)
        except OSError:
            data = b""
        if not data:
            if self.stream:
                self.eof = True
                return False
            time.sleep(min(0.05, max(0.0, timeout)))
            return False
        self.buf += data
        self.received += len(data)
        return True

    def line(self, deadline: float):
        """Next line (without CR/LF) or None at the deadline. A stream that
        was closed raises LinkLost once its last whole line was returned."""
        while b"\n" not in self.buf:
            if self.eof:
                raise LinkLost("the link was closed by the unit")
            if not self._fill(deadline - time.monotonic()) and time.monotonic() >= deadline \
                    and not self.eof:
                return None
        raw, _, self.buf = self.buf.partition(b"\n")
        text = raw.replace(b"\0", b"").decode("ascii", "replace").rstrip("\r")
        if not text.startswith("@@"):
            self.log.append((time.monotonic() - self.t0, text))
            if self.verbose:
                say(self.t0, f"device: {text}")
        return text

    def drain(self, quiet: float = 0.1):
        """Read and keep lines until the line is quiet for `quiet` s."""
        end = time.monotonic() + quiet
        while self._fill(end - time.monotonic()):
            end = time.monotonic() + quiet
        while b"\n" in self.buf:
            self.line(time.monotonic())
        self.buf = b""


def say(t0: float, text: str):
    print(f"[{time.monotonic() - t0:6.1f} s] {text}", flush=True)


class Device:
    def __init__(self, link: Link, t0: float, retries: int, baud: int, bt: bool = False):
        self.link = link
        self.t0 = t0
        self.retries = retries
        self.baud = baud
        self.bt = bt
        self.seq = 0
        self.changed = False               # an ERASE or WRITE was sent on this link
        self.stats = {"retries": 0, "naks": 0, "timeouts": 0}

    def enter(self, attempts: int = 15) -> dict:
        # While the unit plays audio its UART0 receiver samples late and loses
        # many lines (analysis/uart/rx-loss.md): the request goes out one byte
        # at a time, 1 ms apart, and up to 15 times. Update mode itself (audio
        # stopped) receives without errors, so frames are not paced.
        self.link.drain()
        for a in range(1, attempts + 1):
            say(self.t0, f'sending "@@TBX UPDATE" (attempt {a} of {attempts})')
            for b in MAGIC_LINE:
                self.link.write(bytes([b]))
                time.sleep(0.001)
            deadline = time.monotonic() + 2.0
            while True:
                line = self.link.line(deadline)
                if line is None:
                    break
                if line.startswith("@@READY"):
                    self.link.drain(0.2)   # a second READY if an earlier line got through late
                    return parse_ready(line)
        raise Fail("no @@READY: is a firmware with the updater running, the unit on, "
                   "GP8 wired to RX0 and the port right?")

    def read_ready(self, wait: float = BT_READY_WAIT_S) -> dict:
        """Bluetooth: the unit sends READY by itself when the link opens."""
        deadline = time.monotonic() + wait
        while True:
            line = self.link.line(deadline)
            if line is None:
                raise Fail(f"connected, but no @@READY in {wait:.0f} s: is this the update "
                           f"service (RFCOMM channel {BT_CHANNEL}) of a firmware with the "
                           "update link?")
            if line.startswith("@@READY"):
                return parse_ready(line)

    def wire_s(self, nbytes: int) -> float:
        return 0.0 if self.bt else nbytes * 10 / self.baud

    def transact(self, ftype: int, off: int = 0, length: int = 0, arg: int = 0,
                 payload: bytes = b"", timeout: float = 2.0) -> list:
        """Send one frame (stop and wait), retry on timeout and on link NAKs.
        Returns the reply line split into words."""
        self.seq = (self.seq + 1) & 0xFFFF or 1
        seq = self.seq
        if ftype in (ERASE, WRITE):
            self.changed = True
        frame = encode_frame(ftype, seq, off, length, arg, payload)
        what = f"{NAMES.get(ftype, ftype)} seq {seq:04x} off {off:#x} len {length:#x}"
        timeout += self.wire_s(len(frame))
        for attempt in range(1, self.retries + 1):
            if attempt > 1:
                self.stats["retries"] += 1
            self.link.write(frame)
            deadline = time.monotonic() + timeout
            while True:
                line = self.link.line(deadline)
                if line is None:
                    self.stats["timeouts"] += 1
                    say(self.t0, f"{what}: no answer in {timeout:.1f} s (attempt {attempt}), "
                        "retrying")
                    if not self.bt:
                        # the Bluetooth link is reliable and the unit may still be working: a
                        # late answer to this seq is still taken after the frame is sent again
                        time.sleep(BYTE_GAP_S)
                        self.link.drain()
                    break
                words = line.split()
                if len(words) < 2 or words[0] not in ("@@ACK", "@@NAK", "@@CRC"):
                    continue
                if words[1] != f"{seq:04x}":
                    continue               # late answer to an earlier attempt
                if words[0] != "@@NAK":
                    if self.link.verbose:
                        say(self.t0, f"{what}: {line}")
                    return words
                self.stats["naks"] += 1
                reason = words[2] if len(words) > 2 else "?"
                if reason not in RETRY_REASONS:
                    hint = HINTS.get(reason) if self.bt else None
                    extra = " ".join(words[3:])
                    raise Refused(f"{what}: refused by the device: {reason}"
                                  + (f" {extra}" if extra else "")
                                  + (f" ({hint})" if hint else ""), reason, fields_of(words[3:]))
                say(self.t0, f"{what}: NAK {reason} (attempt {attempt}), retrying")
                time.sleep(BYTE_GAP_S)
                self.link.drain()
                break
        raise Fail(f"{what}: no success after {self.retries} attempts")

    def ping(self) -> str:
        return " ".join(self.transact(PING, timeout=3.0 if self.bt else 1.0)[2:])

    def erase(self, off: int, length: int):
        n = length / SECTOR
        # Bluetooth: one 4 KiB sector (36 ms) per main loop pass, the radio served between
        return self.transact(ERASE, off, length, timeout=(4.0 if self.bt else 2.0) + 0.4 * n)

    def write(self, off: int, data: bytes):
        # Bluetooth: 7 RFCOMM packets, credits give the unit time to copy them
        return self.transact(WRITE, off, len(data), payload=data,
                             timeout=6.0 if self.bt else 1.0)

    def job(self, ftype: int, off: int = 0, arg: int = 0, timeout: float = 15.0) -> dict:
        """A plan 14 frame: the fields of its ACK."""
        return fields_of(self.transact(ftype, off, 0, arg, timeout=timeout)[2:])

    def crc(self, off: int, length: int) -> int:
        if self.bt:
            t = 4.0 + 0.1 * length / SECTOR       # 4 KiB read per main loop pass
        else:
            t = 2.0 + 0.6 * length / BLOCK
        words = self.transact(CRC, off, length, timeout=t)
        return int(words[2], 16)


def differing_sectors(dev, t0: float, padded: bytes, size: int = SLOT_SIZE) -> list:
    """Slot (or region, size bytes) offsets of the 4 KiB sectors whose content
    on the device differs from the padded image: CRC32 of every 64 KiB block
    (the last one of a slot is 60 KiB), then of every sector inside a block
    that differs."""
    t = time.monotonic()
    out = []
    blocks = frames = 0
    for b in range(0, size, BLOCK):
        n = min(BLOCK, size - b)
        frames += 1
        if dev.crc(b, n) == crc32(padded[b:b + n]):
            continue
        blocks += 1
        for o in range(b, b + n, SECTOR):
            frames += 1
            if dev.crc(o, SECTOR) != crc32(padded[o:o + SECTOR]):
                out.append(o)
    say(t0, f"compare: {blocks} of {(size + BLOCK - 1) // BLOCK} blocks and {len(out)} "
        f"of {size // SECTOR} sectors differ ({frames} CRC frames, "
        f"{time.monotonic() - t:.1f} s)")
    return out


def erase_runs(sectors: list) -> list:
    """(offset, length) of the ERASE frames for these sectors: runs of
    consecutive sectors, a new frame at every 64 KiB boundary (the device
    erases a whole aligned block at once where a frame covers it)."""
    runs = []
    for o in sorted(sectors):
        if runs and runs[-1][0] + runs[-1][1] == o and o % BLOCK:
            runs[-1][1] += SECTOR
        else:
            runs.append([o, SECTOR])
    return [(o, n) for o, n in runs]


def us_of(words: list) -> int:
    for w in words:
        if w.startswith("us="):
            return int(w[3:])
    return 0


def watch_boot(link: Link, t0: float, expect_build: str, seconds: float) -> bool:
    """Report the new boot; True if the banner has the expected build and
    all self tests passed."""
    deadline = time.monotonic() + seconds
    seen_init = banner = None
    tests = None
    while time.monotonic() < deadline and tests is None:
        line = link.line(deadline)
        if line is None:
            break
        if "INIT" in line and seen_init is None:
            seen_init = line
            say(t0, f"boot: stage 1 {line.strip()}")
        elif "TIMEBOX" in line and " demo " in line and banner is None:
            banner = line.split(" demo ", 1)[1].split()[0]
            say(t0, f"boot: banner build {banner} "
                f"({'as expected' if banner == expect_build else 'EXPECTED ' + expect_build})")
        elif "selftest:" in line and " of " in line and "passed" in line:
            tests = line.split("selftest:", 1)[1].strip()
            say(t0, f"boot: selftest: {tests}")
        elif "FAIL" in line or "EXC" in line:
            say(t0, f"boot: {line.strip()}")
    if seen_init is None:
        say(t0, "boot: no stage 1 INIT line seen")
    if banner is None:
        say(t0, "boot: no TIMEBOX banner seen")
        return False
    if tests is None:
        say(t0, "boot: no selftest summary seen")
        return False
    parts = tests.split()
    all_passed = len(parts) >= 3 and parts[0] == parts[2] and "FAILURES" not in tests
    return banner == expect_build and all_passed


def report_slot(dev, t0: float, img_crc: int) -> bool:
    """CRC32 of the whole slot against the image; True if equal."""
    t = time.monotonic()
    dev_crc = dev.crc(0, SLOT_SIZE)
    same = dev_crc == img_crc
    say(t0, f"slot CRC32 {dev_crc:08x}, image {img_crc:08x}: "
        f"{'the slot holds this image' if same else 'different'} "
        f"(read in {time.monotonic() - t:.1f} s)")
    return same


def transfer(dev, t0: float, a, padded: bytes, sectors: list, img_crc: int, blank: bytes,
             size: int = SLOT_SIZE, voice: dict = None):
    """Compare (or --full), erase, write, whole slot CRC; the same on both
    transports. Raises Fail if the slot does not equal the image at the end.
    size: of the slot or region. voice (the VOICE region, plan 15): the
    header (the first VOICE_HEAD bytes) is never written here (the unit's
    commit writes it): when anything differs sector 0 is erased too, first;
    its data pages are written from VOICE_HEAD on; the CRC covers the data
    only. voice["phase"] follows the unit's state: erasing (the first ERASE,
    sector 0's, sent), erased (it answered), data (written and verified)."""
    head = VOICE_HEAD if voice is not None else 0
    if a.full:
        runs = [(off, min(BLOCK, size - off)) for off in range(0, size, BLOCK)]
        what = "whole slot"
    else:
        diff = differing_sectors(dev, t0, padded, size)
        if voice is not None and diff and 0 not in diff:
            diff = [0] + diff
        runs = erase_runs(diff)
        sectors = [o for o in diff if padded[max(o, head):o + SECTOR] != blank[max(o, head) - o:]]
        what = f"{len(diff)} sectors that differ"
    t = time.monotonic()
    if not runs:
        say(t0, "erase: nothing, the slot already holds this image")
    else:
        say(t0, f"erase: {what}, {len(runs)} frames")
    dev_us = 0
    for off, n in runs:
        if voice is not None and voice["phase"] == "unchanged":
            voice["phase"] = "erasing"
        dev_us += us_of(dev.erase(off, n))
        if voice is not None:
            voice["phase"] = "erased"
    if runs:
        say(t0, f"erase done in {time.monotonic() - t:.1f} s (device time "
            f"{dev_us / 1e6:.1f} s)")

    t = time.monotonic()
    say(t0, f"write: {len(sectors)} sectors, {len(sectors) * SECTOR} bytes")
    tty = sys.stdout.isatty()
    dev_us = 0
    last_pct = -10
    for i, off in enumerate(sectors, 1):
        start = max(off, head)              # sector 0 of VOICE: its data pages only
        data = padded[start:off + SECTOR]
        for attempt in range(3):
            try:
                dev_us += us_of(dev.write(start, data))
                break
            except Fail as e:
                # a half written sector reads back wrong: erase it again
                if isinstance(e, LinkLost) or attempt == 2 or \
                        not any(r in str(e) for r in ("verify", "notblank")):
                    raise
                say(t0, f"{e}; erasing sector {off:#x} again")
                dev.erase(off, SECTOR)
        el = time.monotonic() - t
        rate = i * SECTOR / el if el else 0
        pct = i * 100 // len(sectors)
        msg = (f"write {i}/{len(sectors)} sectors, {pct}%, {rate / 1000:.1f} kB/s, "
               f"ETA {(len(sectors) - i) * SECTOR / rate if rate else 0:.0f} s, "
               f"retries {dev.stats['retries']}")
        if tty:
            print("\r           " + msg + "   ", end="", flush=True)
        elif pct >= last_pct + 10 or i == len(sectors):
            last_pct = pct
            say(t0, msg)
    if tty:
        print()
    el = time.monotonic() - t
    if sectors:
        say(t0, f"write done in {el:.1f} s, {len(sectors) * SECTOR / el / 1000:.1f} "
            f"kB/s (device programming and verify time {dev_us / 1e6:.1f} s)")

    t = time.monotonic()
    if voice is not None:
        img_crc = crc32(padded[head:])
    dev_crc = dev.crc(head, size - head)
    if dev_crc != img_crc:
        raise Fail(f"verify: slot CRC32 {dev_crc:08x} != image {img_crc:08x}. "
                   + ("" if voice is not None else
                      "The unit goes on running its own slot: run update.py again"
                      if dev.bt else
                      "The device stays in update mode: run update.py again"))
    if voice is not None:
        voice["phase"] = "data"
    say(t0, f"verify: {'data' if voice is not None else 'slot'} CRC32 {dev_crc:08x} = image CRC32 "
        f"(read in {time.monotonic() - t:.1f} s)")


# ---- the UART path -------------------------------------------------------------------------


def run_uart(a, t0, padded, sectors, img_crc, new_build, blank) -> int:
    try:
        link = Link(a.port, a.baud, a.verbose, t0)
    except OSError as e:
        print(f"update.py: cannot open {a.port}: {e}")
        return 1
    dev = Device(link, t0, a.retries, a.baud)
    try:
        ready = dev.enter()
        say(t0, f"READY: device runs build {ready.get('build', '?')}, protocol "
            f"{ready.get('version')}, writes slot {ready.get('slot')} "
            f"({slot_name(slot_of(ready.get('slot')))}, the running one) size "
            f"{ready.get('size')} page {ready.get('page')}")
        if (ready.get("version"), ready.get("size"), ready.get("page")) != \
                ("v1", f"{SLOT_SIZE:08x}", str(MAX_DATA)) or \
                ready.get("slot") not in {f"{s:08x}" for s in SLOTS}:
            raise Fail("device protocol or slot differs from this tool's (slot A "
                       f"{SLOT_A:08x} or B {SLOT_B:08x}): refusing")
        say(t0, f"device counters: {dev.ping()}")

        if a.dry_run or a.verify_reboot:
            same = report_slot(dev, t0, img_crc)
            if a.dry_run and not same:
                diff = differing_sectors(dev, t0, padded)
                say(t0, f"an update would erase {len(diff)} sectors in "
                    f"{len(erase_runs(diff))} frames and write "
                    f"{sum(padded[o:o + SECTOR] != blank for o in diff)}")
            if a.dry_run:
                dev.transact(ABORT, timeout=2.0)
                say(t0, "ABORT accepted: the device reboots its unchanged firmware")
                ok = watch_boot(link, t0, ready.get("build", "?"), a.boot_wait)
                return 0 if ok else 1
            if not same:
                raise Fail("the slot does not hold this image: not rebooting (run without "
                           "--verify-reboot to install it)")
        else:
            transfer(dev, t0, a, padded, sectors, img_crc, blank)
        say(t0, f"device counters: {dev.ping()}")
        if a.no_reboot:
            say(t0, "--no-reboot: the device stays in update mode; finish with "
                "update.py --verify-reboot")
            return 0
        dev.transact(REBOOT, arg=img_crc, timeout=2.0)
        say(t0, "REBOOT accepted")
        say(t0, f"link: {link.sent} bytes sent, {link.received} received in update mode "
            f"and before: {(link.sent + link.received) * 10 / a.baud:.1f} s of wire time "
            f"at {a.baud} baud")
        ok = watch_boot(link, t0, new_build, a.boot_wait)
        say(t0, f"done, host retries {dev.stats['retries']}, NAKs {dev.stats['naks']}, "
            f"timeouts {dev.stats['timeouts']}")
        return 0 if ok else 1
    except Fail as e:
        say(t0, f"FAILED: {e}")
        return 1
    finally:
        link.close()


# ---- the Bluetooth path --------------------------------------------------------------------

CONNECT_HINT = ("check: the phone is disconnected from the unit (it allows one link at a "
                "time and pages the phone for 30 s after a start); the PC is paired with the "
                "unit once (bluetoothctl pairable on; update.py --bt ADDR --info; "
                "bluetoothctl pairable off; then bluetoothctl info ADDR says Bonded: yes); "
                "the unit is on and its radio is on (tbx.py bt status shows "
                "upd=off|link|writing)")


def bt_socket(a):
    """A connected stream socket: RFCOMM channel 7 of a.bt, or (tests only) the unix socket."""
    if a.bt_test_socket:
        s = socket.socket(socket.AF_UNIX, socket.SOCK_STREAM)
        target = a.bt_test_socket
    else:
        if not hasattr(socket, "AF_BLUETOOTH") or not hasattr(socket, "BTPROTO_RFCOMM"):
            raise Fail("this Python has no Bluetooth sockets (Linux with BlueZ needed)")
        s = socket.socket(socket.AF_BLUETOOTH, socket.SOCK_STREAM, socket.BTPROTO_RFCOMM)
        # Medium security: Linux then pairs with "General Bonding" and keeps
        # the key. The default (low) pairs with "No Bonding": the key was
        # dropped after every link and each connect paired again (plan 11,
        # 5.0 finding; btmon 2026-11-14). The PC must be pairable for the
        # first bond (README "Bluetooth update", host side).
        s.setsockopt(SOL_BLUETOOTH, BT_SECURITY, struct.pack("BB", BT_SECURITY_MEDIUM, 0))
        target = (a.bt, BT_CHANNEL)
    try:
        s.settimeout(BT_CONNECT_S)
        s.connect(target)
        s.settimeout(None)
    except BaseException:
        s.close()
        raise
    return s


def bt_open(a, t0, wait: float, what: str):
    """Connect and read READY, trying again for up to `wait` s: (Device, ready)."""
    end = time.monotonic() + wait
    while True:
        link = None
        try:
            sock = bt_socket(a)
            link = Link("", 0, a.verbose, t0, sock=sock)
            dev = Device(link, t0, a.retries, 0, bt=True)
            return dev, dev.read_ready()
        except (OSError, LinkLost) as e:
            problem = f"{type(e).__name__}: {e}" if not isinstance(e, LinkLost) else str(e)
            if link is not None:
                link.close()
        except Fail as e:
            if link is not None:
                link.close()
            if time.monotonic() >= end:
                raise
            problem = str(e)
        if time.monotonic() >= end:
            target = a.bt if not a.bt_test_socket else a.bt_test_socket
            raise Fail(f"{what}: cannot connect to {target} channel {BT_CHANNEL} ({problem}); "
                       + CONNECT_HINT.replace("ADDR", str(a.bt)))
        say(t0, f"{what}: {problem}; trying again")
        time.sleep(max(0.0, min(BT_RETRY_GAP_S, end - time.monotonic())))


def check_ready_bt(ready: dict) -> tuple:
    """(target slot, running slot) from READY v2, or Fail."""
    if (ready.get("version"), ready.get("size"), ready.get("page")) != \
            ("v2", f"{SLOT_SIZE:08x}", str(MAX_DATA)):
        raise Fail(f"the unit's protocol is not this tool's (READY {ready}): refusing")
    try:
        slot, running = int(ready["slot"], 16), int(ready["running"], 16)
    except (KeyError, ValueError):
        raise Fail(f"READY has no slot= and running= (READY {ready}): refusing")
    if slot == 0:
        raise Fail("the unit has no second slot to write (slot=00000000): the running slot is "
                   "unknown, the file table and the XIP window disagree, or a switch just "
                   "happened and the unit is about to reboot; tbx.py slot shows the state")
    if slot not in SLOTS or running not in SLOTS or slot == running:
        raise Fail(f"the slots in READY are not slot A and B (slot {slot:08x}, running "
                   f"{running:08x}): refusing")
    return slot, running


def bt_close(dev, abort=True):
    """Leave a link that changed nothing the polite way (ABORT acks without a reboot)."""
    try:
        if abort and not dev.changed:
            dev.transact(ABORT, timeout=3.0)
    except Fail:
        pass
    finally:
        dev.link.close()


def after_switch(a, t0, written: int, new_build: str) -> int:
    """The unit reboots: wait, reconnect, check which slot and build run now."""
    say(t0, f"waiting {a.settle:.0f} s for the unit to reboot, then reconnecting "
        f"(up to {a.reconnect_wait:.0f} s: it pages the last phone for 30 s after a boot and "
        "allows one link at a time)")
    time.sleep(a.settle)
    dev, ready = bt_open(a, t0, a.reconnect_wait, "reconnect")
    try:
        running = int(ready.get("running", "0"), 16)
        build = ready.get("build", "?")
        say(t0, f"READY after the reboot: the unit runs slot {slot_name(running)} "
            f"({running:08x}), build {build}")
        if running != written:
            say(t0, f"FAILED: the unit runs slot {slot_name(running)} again, not the slot just "
                f"written ({slot_name(written)}): the new build did not start, or the unit "
                "went back to the old slot (3 boots without a confirmation); tbx.py slot "
                "shows the state")
            return 1
        if build != new_build:
            say(t0, f"FAILED: the unit runs slot {slot_name(running)} but build {build}, "
                f"expected {new_build}")
            return 1
        say(t0, f"the new build runs from slot {slot_name(running)}: its trial has started. It "
            "is confirmed after 60 s of running with the self tests passed and the radio "
            "working; tbx.py slot shows trial=confirmed then")
        return 0
    finally:
        bt_close(dev)


def run_bt(a, t0, padded, sectors, img_crc, new_build, blank) -> int:
    dev = None
    resume = ("the link was lost; run the same command again: the compare finds what is "
              "left and the unit goes on running its own slot")
    try:
        dev, ready = bt_open(a, t0, a.connect_wait, "connect")
        slot, running = check_ready_bt(ready)
        say(t0, f"READY: the unit runs build {ready.get('build', '?')} from slot "
            f"{slot_name(running)} ({running:08x}); target the inactive slot "
            f"{slot_name(slot)} ({slot:08x}), protocol {ready.get('version')} size "
            f"{ready.get('size')} page {ready.get('page')}")
        if a.info:
            dev.transact(ABORT, timeout=3.0)
            say(t0, "--info: ABORT accepted, closing the link")
            return 0
        say(t0, f"device counters: {dev.ping()}")
        if a.dry_run or a.verify_reboot:
            same = report_slot(dev, t0, img_crc)
            if a.dry_run and not same:
                diff = differing_sectors(dev, t0, padded)
                say(t0, f"an update would erase {len(diff)} sectors in "
                    f"{len(erase_runs(diff))} frames and write "
                    f"{sum(padded[o:o + SECTOR] != blank for o in diff)}")
            if a.dry_run:
                dev.transact(ABORT, timeout=3.0)
                say(t0, "ABORT accepted: nothing was changed, closing the link; the unit "
                    "goes on running")
                return 0
            if not same:
                raise Fail("the slot does not hold this image: not switching (run without "
                           "--verify-reboot to send it)")
        else:
            transfer(dev, t0, a, padded, sectors, img_crc, blank)
        say(t0, f"device counters: {dev.ping()}")
        if a.no_reboot:
            say(t0, f"--no-reboot: slot {slot_name(slot)} holds the image, no SWITCH; the unit "
                "goes on running slot " + slot_name(running) + ". Finish with update.py "
                "--bt ... --verify-reboot")
            dev.link.close()
            return 0
        try:
            dev.transact(SWITCH, arg=img_crc, timeout=10.0)
            say(t0, f"SWITCH accepted: the unit swaps its slot names, starts the trial of slot "
                f"{slot_name(slot)} and reboots about 300 ms later")
        except LinkLost:
            say(t0, "the link closed while waiting for the SWITCH reply: the unit may have "
                "switched already; checking after its reboot")
        dev.link.close()
        say(t0, f"link: {dev.link.sent} bytes sent, {dev.link.received} received; host "
            f"retries {dev.stats['retries']}, NAKs {dev.stats['naks']}, timeouts "
            f"{dev.stats['timeouts']}")
        ok = after_switch(a, t0, slot, new_build) == 0
        return 0 if ok else 1
    except LinkLost as e:
        say(t0, f"FAILED: {e}. " + resume)
        return 1
    except Fail as e:
        extra = ""
        if dev is not None and dev.changed and "refused by the device" not in str(e):
            extra = ". " + resume.replace("the link was lost; run", "run")
        say(t0, f"FAILED: {e}{extra}")
        return 1
    finally:
        if dev is not None:
            try:
                dev.link.close()
            except OSError:
                pass


# ---- plan 14: the file table and the program slots over Bluetooth -----------------------------


def check_ready_maint(ready: dict):
    """READY of a unit whose slots may be anything: v2, or v1 with slot 0, which is what
    the helper at the stock slot 0x6C0000 says (its running slot is neither A nor B, so
    the step engine has none; plan 14 step 5 on unit 1)."""
    v = ready.get("version")
    if v == "v1" and ready.get("slot") == "00000000":
        v = "v2"
    if (v, ready.get("size"), ready.get("page")) != ("v2", f"{SLOT_SIZE:08x}", str(MAX_DATA)):
        raise Fail(f"the unit's protocol is not this tool's (READY {ready}): refusing")


def slot_label(addr) -> str:
    return {SLOT_STOCK: "the stock slot", SLOT_A: "slot A", SLOT_B: "slot B"}.get(addr, "?")


def read_layout(dev, t0, slots=True) -> dict:
    """LAYOUT items: the summary, every entry, (slots) what each program slot holds."""
    out = {"summary": dev.job(LAYOUT, 0), "entries": [], "slots": []}
    n = int(out["summary"].get("n", "0"))
    for i in range(min(n, 15)):
        out["entries"].append(dev.job(LAYOUT, ITEM_ENTRY + i))
    for k in range(len(PROG_SLOTS) if slots else 0):
        # 4 KiB per main loop pass on the unit: 223 passes
        out["slots"].append(dev.job(LAYOUT, ITEM_SLOT + k, timeout=60.0))
    return out


def show_layout(t0, lay: dict):
    s = lay["summary"]
    xip, prog = slot_of(s.get("xip")), slot_of(s.get("prog"))
    say(t0, f"table: {s.get('n')} entries, CRC32 of 0x6000 {s.get('t6000')}, of the copy at "
        f"0x7000 {s.get('t7000')} ({'the same' if s.get('t6000') == s.get('t7000') else 'they differ'})")
    say(t0, f"runs: XIP window {s.get('xip')} ({slot_label(xip)}), table PROG {s.get('prog')} "
        f"({slot_label(prog)}), PROGB {'yes' if s.get('progb') == '1' else 'no'}, trial "
        f"{s.get('trial')}, {'the maintenance helper' if s.get('maint') == '1' else 'the normal firmware'}")
    for e in lay["entries"]:
        say(t0, f"  {e.get('e', '?'):>2} {e.get('name', '?'):<6} off {e.get('off')} "
            f"reserved {int(e.get('resv', '0')):>5} KiB used {e.get('used')}")
    for sl in lay["slots"]:
        a = slot_of(sl.get("slot"))
        what = sl.get("holds", "?")
        if what == "stock":
            what = (f"the golden stock program {sl.get('id')} (CRC32 {sl.get('crc')}; 0xFF after "
                    f"it: {'yes' if sl.get('ff') == '1' else 'no'})")
        elif what == "ours":
            what = f"our image, build {sl.get('id')}"
        elif what == "other":
            what = f"something else (CRC32 of 0xD26B0 bytes {sl.get('crc')})"
        say(t0, f"  {sl.get('slot')} ({slot_label(a)}): {what}")


def stock_image(path) -> bytes:
    """The golden stock program from a dump, Divoom's official update file (the
    program at 0x7000, after BIOS1 and BOAR1) or a file that starts with it, checked."""
    data = Path(path).read_bytes()
    if len(data) >= SLOT_STOCK + STOCK_LEN:
        prog = data[SLOT_STOCK:SLOT_STOCK + STOCK_LEN]
    elif data[OFFICIAL_PROG:OFFICIAL_PROG + len(STOCK_ID)] == STOCK_ID:
        prog = data[OFFICIAL_PROG:OFFICIAL_PROG + STOCK_LEN]
    else:
        prog = data[:STOCK_LEN]
    if len(prog) != STOCK_LEN or not prog.startswith(STOCK_ID) or crc32(prog) != STOCK_CRC:
        raise Fail(f"{path}: 0x{SLOT_STOCK:X}..+0x{STOCK_LEN:X} (or 0x{OFFICIAL_PROG:X}.. of an official "
                   f"update file, or its start) is not the golden "
                   f"stock program ({STOCK_ID.decode()}, CRC32 {STOCK_CRC:08x}; got "
                   f"{crc32(prog):08x})")
    return prog


def voice_parse(raw: bytes, used: int = VOICE_USED) -> dict:
    """The rules of firmware/app/voicefmt.c (voicefmt_check) on a VOICE header
    (VOICE_HEAD bytes): the index, sum32 and length, the TBXS sound list. Fail
    with the code voicefmt_check would give."""
    def u32(o):
        return struct.unpack_from("<I", raw, o)[0]
    if len(raw) < VOICE_HEAD or used < VOICE_HEAD:
        raise Fail("index: the file is shorter than its header (code -1)")
    for i in range(VOICE_ENTRIES):
        off, size = u32(8 * i), u32(8 * i + 4)
        if off < VOICE_HEAD or off >= used or not size or size > used - off:
            raise Fail(f"index entry {i}: offset {off:#x} size {size:#x} not inside the data "
                       f"(0x400..{used:#x}) (code -2)")
    vsum, length = u32(VOICE_SUM_AT), u32(VOICE_SUM_AT + 4)
    if length > used - VOICE_HEAD:
        raise Fail(f"index: data length {length:#x} past the used bytes {used:#x} (code -3)")
    for i in range(VOICE_ENTRIES):
        off, size = u32(8 * i), u32(8 * i + 4)
        if off + size > VOICE_HEAD + length:
            raise Fail(f"index entry {i}: offset {off:#x} size {size:#x} past the summed data "
                       f"(0x400..{VOICE_HEAD + length:#x}) (code -2)")
    out = {"sum": vsum, "length": length}
    p = raw[VOICE_LIST_AT:VOICE_HEAD]
    if not any(p):
        out.update(sounds=VOICE_STOCK_SOUNDS, default=VOICE_STOCK_DEFAULT, list="stock",
                   names=[f"stock {i}" for i in range(1, VOICE_STOCK_SOUNDS + 1)])
        return out
    if p[:4] != b"TBXS":
        raise Fail("sound list: no TBXS magic at +0x1A8 (code -11)")
    if p[4] != 1:
        raise Fail(f"sound list: version {p[4]} (code -12)")
    n, default = p[5], p[6]
    if not 1 <= n <= VOICE_LIST_MAX:
        raise Fail(f"sound list: {n} sounds, 1..{VOICE_LIST_MAX} allowed (code -13)")
    if not 1 <= default <= n:
        raise Fail(f"sound list: default {default} not 1..{n} (code -14)")
    names = []
    for i in range(n):
        e = p[8 + 16 * i:8 + 16 * (i + 1)]
        if e[0] >= VOICE_ENTRIES:
            raise Fail(f"sound list: sound {i + 1} plays entry {e[0]} (code -15)")
        name = e[1:].split(b"\0", 1)[0]
        if any(c < 0x20 or c > 0x7E for c in name) or any(e[1 + len(name):]):
            raise Fail(f"sound list: sound {i + 1}'s name is not ASCII padded with NUL (code -16)")
        names.append(name.decode())
    k = 8 + 16 * n
    if crc32(p[:k]) != struct.unpack_from("<I", p, k)[0]:
        raise Fail("sound list: CRC32 differs (code -17)")
    out.update(sounds=n, default=default, list="tbxs", names=names)
    return out


def voice_image(path, used: int = VOICE_USED, data: bytes = None) -> tuple:
    """(region, parse) of a VOICE region image: VOICE_SIZE bytes, the header by
    voice_parse with used (the file table's used bytes), the sum32 of its data
    equal to the stored one."""
    if data is None:
        data = Path(path).read_bytes()
    if len(data) != VOICE_SIZE:
        raise Fail(f"{path}: {len(data):#x} bytes, a VOICE region image has {VOICE_SIZE:#x} "
                   "(tools/make-voice.py's voice-region.bin; the stock file padded with 0xFF)")
    try:
        v = voice_parse(data, used)
    except Fail as e:
        raise Fail(f"{path}: not a VOICE file the firmware takes: {e}")
    got = sum(data[VOICE_HEAD:VOICE_HEAD + v["length"]]) & 0xFFFFFFFF
    if got != v["sum"]:
        raise Fail(f"{path}: sum32 of the {v['length']} data bytes {got:08x}, stored {v['sum']:08x}")
    return data, v


def voice_says(v: dict) -> str:
    return (f"{v['sounds']} sounds, default {v['default']}, list {v['list']}, data {v['length']} "
            f"bytes, sum32 {v['sum']:08x}")


# what the unit holds after a --write-voice stopped, by how far it got (review L2)
VOICE_STATE = {
    "unchanged": "nothing was changed on the unit: its VOICE is as before",
    "erasing": "the link broke during the first ERASE (sector 0, the VOICE header): the header may "
               "be erased, so VOICE may not be valid; --layout says whether it checks; run the same "
               "command again to finish",
    "erased": "the VOICE header sector is erased: the unit has no valid VOICE (the normal firmware "
              "rings the beep and offers the stock list) until the same command runs to the end: "
              "run it again, it writes what is left",
    "data": "the data is written and verified, the header not yet (the commit did not run): no "
            "valid VOICE until the same command runs again (it then only commits)",
    "committing": "the commit was sent but its answer did not arrive: the unit may or may not have "
                  "written the header; --layout says whether VOICE checks; the same command again "
                  "finishes it or finds nothing to do",
    "committed": "VOICE is committed: the unit checked the data and wrote and checked the header; "
                 "only a later step failed",
}


def voice_same(fields: dict, v: dict) -> bool:
    """the unit's reply fields describe the parsed image v"""
    return fields.get("sounds") == str(v["sounds"]) and fields.get("default") == str(v["default"]) \
        and fields.get("list") == v["list"] and fields.get("length") == str(v["length"]) \
        and fields.get("sum") == f"{v['sum']:08x}"


def show_voice(dev, t0):
    """the helper's VOICE check of the VOICE region (read only)"""
    try:
        f = dev.job(VOICE, timeout=VOICE_S)
        say(t0, f"VOICE {VOICE_START:08x}: checks: {f.get('sounds')} sounds, default "
            f"{f.get('default')}, list {f.get('list')}, data {f.get('length')} bytes, sum32 "
            f"{f.get('sum')} ok")
    except Refused as e:
        say(t0, f"VOICE {VOICE_START:08x}: does NOT check ({e.reason} "
            + " ".join(f"{k}={v}" for k, v in e.fields.items()) + "): the normal firmware rings "
            "the beep and offers the stock list; --write-voice IMAGE --yes writes one")


def run_maint(a, t0) -> int:
    """--layout, --setup, --relocate, --write-stock, --back-to-stock, --write-voice"""
    dev = None
    vstate = {"phase": "unchanged"}        # --write-voice: how far the unit got
    try:
        dev, ready = bt_open(a, t0, a.connect_wait, "connect")
        check_ready_maint(ready)
        say(t0, f"READY: the unit runs build {ready.get('build', '?')}, inactive slot "
            f"{ready.get('slot')}, running {ready.get('running', 'neither slot A nor B')}")
        if a.layout:
            lay = read_layout(dev, t0)
            show_layout(t0, lay)
            if lay["summary"].get("maint") == "1":
                show_voice(dev, t0)
            dev.transact(ABORT, timeout=3.0)
            return 0
        if a.setup:
            try:
                dev.job(SETUP, timeout=10.0)
                say(t0, "SETUP done: PROGB (slot B 0x9E0000) added, LEAVE shortened")
            except Refused as e:
                if e.reason == "table" and e.fields.get("why") == "leave":
                    raise Fail(f"{e}. LEAVE (entry 9, --layout) has 0x110000 used bytes or "
                               "fewer: shortening it could not be undone exactly by "
                               "--back-to-stock, so the unit refuses SETUP")
                if e.reason != "table" or e.fields.get("why") != "done":
                    raise
                say(t0, "SETUP: nothing to do, the table has PROGB already")
            show_layout(t0, read_layout(dev, t0, slots=False))
            dev.transact(ABORT, timeout=3.0)
            return 0
        if a.relocate:
            s = dev.job(LAYOUT, 0)
            if slot_of(s.get("xip")) != SLOT_STOCK:
                raise Fail(f"the unit runs {s.get('xip')}, not the stock slot 006c0000: nothing to "
                           "relocate (" + HINTS["running"] + ")")
            say(t0, f"RELOCATE: the unit copies itself from 006c0000 to slot A 007a0000, checks the "
                f"copy, makes slot A PROG and reboots (up to {RELOCATE_S:.0f} s)")
            r = dev.job(RELOCATE, timeout=RELOCATE_S)
            say(t0, f"RELOCATE accepted (slot A CRC32 {r.get('crc')}; before the copy it held "
                f"{r.get('was', '?')}): the unit reboots")
            dev.link.close()
            time.sleep(a.settle)
            dev, ready = bt_open(a, t0, a.reconnect_wait, "reconnect")
            lay = read_layout(dev, t0, slots=False)
            show_layout(t0, lay)
            dev.transact(ABORT, timeout=3.0)
            if slot_of(lay["summary"].get("xip")) != SLOT_A:
                say(t0, "FAILED: the unit does not run slot A after RELOCATE")
                return 1
            say(t0, "the helper runs from slot A now. Next: --write-stock GOLDEN.bin --yes, then "
                "--setup --yes")
            return 0
        if a.write_stock:
            sl = dev.job(LAYOUT, ITEM_SLOT, timeout=60.0)
            if sl.get("holds") == "stock":
                say(t0, f"nothing to do: 006c0000 holds the golden stock program already (CRC32 "
                    f"{sl.get('crc')}, 0xFF after it: {'yes' if sl.get('ff') == '1' else 'no'})")
                dev.transact(ABORT, timeout=3.0)
                return 0
            try:
                dev.job(TARGET, arg=1, timeout=60.0)
            except Refused as e:
                if e.reason != "done":
                    raise
                say(t0, "nothing to do: the unit finds the golden stock program in 006c0000")
                dev.transact(ABORT, timeout=3.0)
                return 0
            say(t0, "TARGET: ERASE, WRITE and CRC go to the stock slot 006c0000 (PROG1)")
            padded = a.stock_prog + b"\xff" * (SLOT_SIZE - len(a.stock_prog))
            blank = b"\xff" * SECTOR
            sectors = [o for o in range(0, SLOT_SIZE, SECTOR) if padded[o:o + SECTOR] != blank]
            transfer(dev, t0, a, padded, sectors, crc32(padded), blank)
            r = dev.job(STOCK, timeout=60.0)
            say(t0, f"STOCK: the unit finds the golden stock program in 006c0000 (CRC32 "
                f"{r.get('crc')}, 0xFF after it)")
            dev.job(TARGET, arg=0)
            dev.link.close()
            say(t0, "done; --layout shows it, --back-to-stock would start it")
            return 0
        if a.write_voice:
            # the unit's own VOICE entry (review L5): offset and size must be the golden ones,
            # the used bytes are what the image is checked against
            lay = read_layout(dev, t0, slots=False)
            e = next((x for x in lay["entries"] if x.get("name") == "VOICE"), None)
            if e is None or slot_of(e.get("off")) != VOICE_START or \
                    int(e.get("resv", "0")) * 1024 != VOICE_SIZE:
                raise Fail(f"the unit's file table differs from the golden one: its VOICE entry is "
                           f"{e} (golden: off {VOICE_START:08x}, reserved {VOICE_SIZE // 1024} KiB); "
                           "the unit would refuse it too (voice why=table); nothing changed")
            used = slot_of(e.get("used"))
            if used != VOICE_USED:
                say(t0, f"NOTE: the unit's table gives VOICE {used:#x} used bytes, the golden "
                    f"table {VOICE_USED:#x}: the image is checked against the unit's")
            region, v = voice_image(a.write_voice, used, a.voice_region)
            head = region[:VOICE_HEAD]
            f = fields_of(dev.transact(TARGET, 0, VOICE_HEAD, TGT_VOICE, payload=head,
                                       timeout=15.0)[2:])
            if not voice_same(f, v):
                raise Fail(f"TARGET 2: the unit reads the header as {f}, this tool as "
                           f"{voice_says(v)}: stopping before any change")
            say(t0, f"TARGET 2: the unit checked the header ({voice_says(v)}) and keeps it; ERASE, "
                f"WRITE and CRC go to the VOICE region {VOICE_START:08x} (0x{VOICE_SIZE:X} bytes), "
                "the data only")
            transfer(dev, t0, a, region, [], 0, b"\xff" * SECTOR, size=VOICE_SIZE, voice=vstate)
            vstate["phase"] = "committing"
            f = dev.job(VOICE, arg=1, timeout=VOICE_S)
            vstate["phase"] = "committed"
            if not voice_same(f, v):
                raise Fail(f"VOICE commit: the unit finds {f} in the region, the image is "
                           f"{voice_says(v)}")
            say(t0, "VOICE commit: the unit summed the data, " +
                ("wrote the header" if f.get("head") == "written" else
                 "found the header there already (nothing to do)") +
                f" and checked it: {voice_says(v)}")
            dev_crc = dev.crc(0, VOICE_SIZE)
            if dev_crc != crc32(region):
                raise Fail(f"verify: VOICE region CRC32 {dev_crc:08x} != image {crc32(region):08x}")
            say(t0, f"verify: VOICE region CRC32 {dev_crc:08x} = image CRC32")
            dev.job(TARGET, arg=0)
            dev.link.close()
            for i, name in enumerate(v["names"], 1):
                say(t0, f"  sound {i:>2}: {name}" + ("  (default)" if i == v["default"] else ""))
            say(t0, "done; the normal firmware reads the new list at its next boot "
                "(tbx.py alarm sounds)")
            return 0
        if a.back_to_stock:
            s = dev.job(LAYOUT, 0)
            if slot_of(s.get("xip")) == SLOT_STOCK:
                say(t0, "BACK: the helper runs from 006c0000: the file table named as before the "
                    "stock update (no copy), then the stock firmware in slot A 007a0000 runs "
                    "again and its own updater works")
                where = "slot A 007a0000"
            else:
                say(t0, f"BACK: the golden file table, then the stock firmware runs from 006c0000 "
                    f"(the unit now runs {s.get('xip')})")
                where = "006c0000"
            dev.job(BACK, timeout=60.0)
            say(t0, f"BACK accepted: the unit reboots into the stock firmware ({where}); its "
                "update service (channel 7) is gone, the stock firmware answers bt-ota.py info")
            dev.link.close()
            return 0
        raise Fail("no operation")
    except Fail as e:                   # LinkLost too
        say(t0, f"FAILED: {e}")
        if a.write_voice and dev is not None:
            say(t0, "VOICE on the unit: " + VOICE_STATE[vstate["phase"]])
        return 1
    finally:
        if dev is not None:
            try:
                dev.link.close()
            except OSError:
                pass


def main(argv=None) -> int:
    ap = argparse.ArgumentParser(description=__doc__.split("\n\n")[0])
    ap.add_argument("image", nargs="?", default=str(DEFAULT_IMAGE))
    ap.add_argument("--port", default=PORT)
    ap.add_argument("--baud", type=int, default=115200)
    ap.add_argument("--bt", metavar="ADDR", default=None,
                    help="update over Bluetooth: the unit's address aa:bb:cc:dd:ee:ff "
                    "(RFCOMM channel 7)")
    mode = ap.add_mutually_exclusive_group()
    mode.add_argument("--dry-run", action="store_true")
    mode.add_argument("--verify-reboot", action="store_true")
    mode.add_argument("--full", action="store_true",
                      help="erase the whole slot and write every sector (no compare)")
    mode.add_argument("--info", action="store_true",
                      help="(--bt) connect, print READY, ABORT, close")
    mode.add_argument("--layout", action="store_true",
                      help="(--bt) the file table and what each program slot holds")
    mode.add_argument("--setup", action="store_true",
                      help="(--bt, --yes) add slot B to the file table (PROGB)")
    mode.add_argument("--relocate", action="store_true",
                      help="(--bt, --yes, helper) copy the helper from 0x6C0000 to slot A")
    mode.add_argument("--write-stock", metavar="GOLDEN.bin", default=None,
                      help="(--bt, --yes, helper) the golden stock program into 0x6C0000, from "
                      "the dump or Divoom's official update file")
    mode.add_argument("--back-to-stock", action="store_true",
                      help="(--bt, --yes, helper) the golden file table: the stock firmware runs")
    mode.add_argument("--write-voice", metavar="VOICE.bin", default=None,
                      help="(--bt, --yes, helper) a VOICE region image into 0x12A000 (plan 15)")
    ap.add_argument("--yes", action="store_true",
                    help="really change the file table, a program slot or the VOICE region "
                    "(plan 14 and 15 operations)")
    ap.add_argument("--no-reboot", action="store_true")
    ap.add_argument("--retries", type=int, default=5)
    ap.add_argument("--boot-wait", type=float, default=30.0,
                    help="seconds to watch the new boot over the UART (default 30)")
    ap.add_argument("--connect-wait", type=float, default=20.0,
                    help="(--bt) seconds to try the first connection (default 20)")
    ap.add_argument("--reconnect-wait", type=float, default=60.0,
                    help="(--bt) seconds to wait for the unit after the SWITCH (default 60)")
    ap.add_argument("--settle", type=float, default=BT_SETTLE_S, help=argparse.SUPPRESS)
    ap.add_argument("--bt-test-socket", metavar="PATH", default=None, help=argparse.SUPPRESS)
    ap.add_argument("-v", "--verbose", action="store_true",
                    help="show device log lines and every reply")
    a = ap.parse_args(argv)
    if a.bt is None and a.bt_test_socket:
        a.bt = "test"
    maint = a.layout or a.setup or a.relocate or a.write_stock or a.back_to_stock or a.write_voice
    if (a.info or maint) and a.bt is None:
        ap.error("--info, --layout, --setup, --relocate, --write-stock, --back-to-stock and "
                 "--write-voice need --bt ADDR")
    if maint and not a.layout and not a.yes:
        ap.error("this changes the unit's file table, a program slot or the VOICE region: add "
                 "--yes (update.py --bt ADDR --layout shows what is there first)")
    if a.bt is not None and not a.bt_test_socket and \
            not re.fullmatch(r"[0-9a-fA-F]{2}(:[0-9a-fA-F]{2}){5}", a.bt):
        ap.error("--bt: ADDR as aa:bb:cc:dd:ee:ff")

    t0 = time.monotonic()
    if a.info:                         # no image needed: connect, READY, ABORT
        return run_bt(a, t0, b"", [], 0, "?", b"")
    if a.write_stock:                  # checked before any link
        try:
            a.stock_prog = stock_image(a.write_stock)
        except (OSError, Fail) as e:
            print(f"update.py: {e}")
            return 2
        print(f"update.py: {a.write_stock}: the golden stock program, {len(a.stock_prog)} bytes, "
              f"CRC32 {crc32(a.stock_prog):08x}, starts with {STOCK_ID.decode()}")
    if a.write_voice:                  # checked before any link
        try:
            a.voice_region, a.voice = voice_image(a.write_voice)
        except (OSError, Fail) as e:
            print(f"update.py: {e}")
            return 2
        print(f"update.py: {a.write_voice}: a VOICE region image, {voice_says(a.voice)}, CRC32 "
              f"{crc32(a.voice_region):08x}")
    if maint:                          # plan 14: no image either
        return run_maint(a, t0)
    try:
        image = Path(a.image).read_bytes()
    except OSError as e:
        print(f"update.py: cannot read the image: {e}")
        return 2
    if len(image) > SLOT_SIZE:
        print(f"update.py: {a.image} is {len(image):#x} bytes, the slot holds {SLOT_SIZE:#x}")
        return 2
    padded = image + b"\xff" * (SLOT_SIZE - len(image))
    new_build = build_id_of(image)
    if new_build == "?":
        print(f"update.py: {a.image} does not start with '{HEADER.decode()}': not a timebox "
              "image linked at 0x200000")
        return 2
    blank = b"\xff" * SECTOR
    sectors = [o for o in range(0, SLOT_SIZE, SECTOR) if padded[o:o + SECTOR] != blank]
    img_crc = crc32(padded)
    print(f"update.py: image {a.image}: {len(image)} bytes, build {new_build}, CRC32 of the "
          f"padded slot {img_crc:08x}")
    how = "--full: all written" if a.full else "only those that differ are written"
    via = f"Bluetooth {a.bt} channel {BT_CHANNEL}" if a.bt is not None else \
        f"port {a.port} at {a.baud}"
    print(f"update.py: slot size {SLOT_SIZE:#x} (slot A {SLOT_A:#x} or B {SLOT_B:#x}, "
          f"the device says which), {len(sectors)} of {SLOT_SIZE // SECTOR} sectors not blank "
          f"({how}); {via}")
    if a.bt is not None:
        return run_bt(a, t0, padded, sectors, img_crc, new_build, blank)
    return run_uart(a, t0, padded, sectors, img_crc, new_build, blank)


if __name__ == "__main__":
    sys.exit(main())
