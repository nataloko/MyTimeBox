#!/usr/bin/env -S uv run --script
# /// script
# requires-python = ">=3.10"
# dependencies = []
# ///
"""Talk to the STOCK Divoom Timebox Evo firmware's own Bluetooth updater over
classic SPP (RFCOMM channel 1, no SDP), to install our firmware on a closed
unit (analysis/bt/14-unit2-plan.md 4.1; protocol: analysis/bt/08-ota-plan.md 3).

    bt-ota.py info    --addr AA:BB:CC:DD:EE:FF
    bt-ota.py image   (--prog PATH | --stock) [--golden DUMP | --official FILE] --out IMAGE
                      [--expect-out SLOTIMG]
    bt-ota.py fetch   --out FILE [--hardware 21]
    bt-ota.py install --addr AA:BB:CC:DD:EE:FF IMAGE [--ver 21060] [--pace-ms 20] [--log FILE] --yes
    bt-ota.py abort   --addr AA:BB:CC:DD:EE:FF

info     connect, send `97 00`, print the version, the resume flag and the
         address. Read only.
image    offline, no radio. Builds the update image: BIOS1 (golden
         0x8000..0xDFFF), BOAR1 (golden 0x87F000..0x87FFFF), then PROG: our
         build (must start with "TIMEBOX custom PROG ") or with --stock the
         golden stock program (used size 0xD26B0). Trailing 0xFF of PROG is
         trimmed, then 0xFF is appended until the TOTAL size is not a multiple
         of 256 (the stock updater zeroes the last page and copies only
         size % 256 bytes: a multiple of 256 would write that page all zero).
         Prints size, pages and the byte sum. --expect-out writes the PROG
         slot as it will be after the install: PROG, 0x00 to the end of its
         last 256 byte page, 0xFF up to 0xDF000 (what update.py --dry-run
         compares against).
         --official FILE instead of a dump: BIOS1, BOAR1 and the stock PROG
         come from Divoom's own update file (version 21059, see `fetch`),
         so the clock need not be opened. Its layout is our image's:
         BIOS1 0x0000..0x5FFF, BOAR1 0x6000..0x6FFF, the stock PROG from
         0x7000 (0xD26B0 bytes), then a 21 byte trailer with
         "DIVOOMUPDATE". The file is checked first: its size, the trailer,
         the PROG header and CRC32, and the SHA-256 of BIOS1 and BOAR1
         against the known 21059 values (our firmware is built and checked
         against that BIOS1; any other file is refused). Its SHA-1 is
         printed, known or not. The image equals the dump's except BOAR1
         0x340..0x3FF, unread filler (0xFF in the file, 0x00 in a dump).
fetch    asks Divoom's update service which file the app would install
         (POST <api>/GetUpdateFileV3, {"Hardware": 21, ...}, no login),
         prints the answer (version, file id, SHA-1, the explain text),
         downloads <files>/<FileId>, checks its SHA-1 against the answer,
         saves it to --out (never over an existing file), then checks the
         parts as `image --official` does and says whether `image` can use
         it. Exit 0 only for a usable file. The two hosts are printed
         before they are contacted; base URLs from $BT_OTA_API (default
         https://app.divoom-gz.com) and $BT_OTA_FILES (default
         http://f.divoom-gz.com), so the tests can use a local server.
         The vendor file is the user's own download: it is never kept in
         this repository or redistributed, only its hashes are.
install  refuses without --yes. On one link: `97 00` must report 21059 (or
         20001 with a 200xx --ver); name and address are printed; `98` (flag
         0, ver, size, sum) and up to 30 s for the reply (the unit erases
         first); then the pages `99 page u16 + 256 bytes`, paced; every page
         request of the unit (`99 {00,00,page}`) is answered by sending that
         page again. Success is `99 {00,01}` (the link then drops: that is
         success). It stops on `99 {00,02}` (sum wrong), `48` (session ended),
         a refusal, or a link drop, and says what happened. After a drop,
         run the same command again with the SAME image and --ver: the unit
         resumes (a different image under the same --ver is refused here; use
         another --ver to force a fresh erase). Every frame both ways is
         logged with a time stamp (--log).
abort    sends `BA 00`.

Exit code 0 on success, 1 on any failure, 2 for bad arguments.
Stdlib only, BlueZ sockets (fetch: urllib); runs with uv or plain python3.
The unit must be paired with the PC first (phone Bluetooth off; the stock
unit allows one link).
"""
import argparse
import base64
import hashlib
import json
import re
import select
import socket
import struct
import subprocess
import sys
import time
import os
import zlib
from collections import deque
from pathlib import Path

HERE = Path(__file__).resolve().parent
def find_dump():
    """the clock's flash dump: $TIMEBOX_DUMP, else the one dumps/timebox-*-golden.bin (what
    tools/dump-flash.sh names a dump); None when there is no single one"""
    env = os.environ.get("TIMEBOX_DUMP")
    if env:
        return Path(env)
    found = sorted((Path(__file__).resolve().parent.parent / "dumps").glob("timebox-*-golden.bin"))
    return found[0] if len(found) == 1 else None


DEFAULT_GOLDEN = find_dump()

SPP_CHANNEL = 1                    # plan 08 F1
SOL_BLUETOOTH, BT_SECURITY, BT_SECURITY_MEDIUM = 274, 4, 2   # <bluetooth/bluetooth.h>
CONNECT_S = 10.0

CMD_VERSION, CMD_START, CMD_PAGE, CMD_ENDED, CMD_ABORT = 0x97, 0x98, 0x99, 0x48, 0xBA
PAGE = 256
MAX_FRAME = 0x800                  # L is at most 0x800
MAX_IMAGE = 0xE6000                # BIOS1 + BOAR1 + PROG1 reserved sizes
BIOS1_OFF, BIOS1_SIZE = 0x8000, 0x6000
BOAR1_OFF, BOAR1_SIZE = 0x87F000, 0x1000
STOCK_OFF, STOCK_USED, STOCK_CRC = 0x6C0000, 0xD26B0, 0x705F562A
STOCK_HEADER = b"PROGV1.0.0.8"
OUR_HEADER = b"TIMEBOX custom PROG "
PROG_MAX = 0xDF000
BIOS_KEPT = ((0x20, 0x3C), (0x48, 0x84))      # ranges the update keeps from the old page 0
STOCK_VER, VARIANT_VER = 21059, 20001
GOLDEN_SIZE = 0x1000000

# Divoom's official update file (analysis/bt/14-unit2-plan.md 10): hashes only,
# the vendor bytes are read from the user's own download
OFFICIAL_PROG_OFF = BIOS1_SIZE + BOAR1_SIZE
OFFICIAL_TRAILER = 21
OFFICIAL_SIZE = OFFICIAL_PROG_OFF + STOCK_USED + OFFICIAL_TRAILER     # 890,565 bytes
OFFICIAL_MAGIC = b"DIVOOMUPDATE"
OFFICIAL_SHA1 = {"eb52e6a691bd22dbd6a33247cf0c52560b4ea6b0": 21059}
OFFICIAL_BIOS1_SHA256 = "9bb2a1217b07889091b39cb067f3b9418594fcbda3b19cd30a6579e6cb4e7d13"
OFFICIAL_BOAR1_SHA256 = "8ebe4a24ac0afbb18c49d951be3468b1e013661eda55eaf92fa18d8d90c7d103"
API_BASE, FILES_BASE = "https://app.divoom-gz.com", "http://f.divoom-gz.com"
USER_AGENT = "update-client/1.0"   # generic on purpose: nothing about us or the user
FETCH_MAX = 0x400000               # an update file is under 1 MiB; stop reading well past that
HTTP_TIMEOUT = 30.0


class OtaError(Exception):
    """A problem to report to the user (bad frame, bad image, refusal)."""


class LinkDropped(Exception):
    """The Bluetooth link is gone (EOF, reset, broken pipe)."""


# ---------------------------------------------------------------- frames

def encode_host(cmd: int, args: bytes = b"") -> bytes:
    """01 | L_lo L_hi | cmd args | S_lo S_hi | 02, L = 1 + len(args) + 2,
    S = (L_lo + L_hi + sum(cmd, args)) & 0xFFFF (plan 08 3.1)."""
    body = bytes([cmd]) + bytes(args)
    length = len(body) + 2
    if length > MAX_FRAME:
        raise OtaError(f"frame too long: L={length:#x}")
    lo, hi = length & 0xFF, length >> 8
    s = (lo + hi + sum(body)) & 0xFFFF
    return bytes([0x01, lo, hi]) + body + struct.pack("<H", s) + b"\x02"


def encode_device(cmd: int, payload: bytes = b"") -> bytes:
    """01 | N_lo N_hi | 04 cmd 55 payload | S_lo S_hi | 02, N = len(payload) + 5,
    S = sum from N_lo to the last payload byte. (Device side, for the tests.)"""
    n = len(payload) + 5
    head = bytes([n & 0xFF, n >> 8, 0x04, cmd, 0x55]) + bytes(payload)
    return b"\x01" + head + struct.pack("<H", sum(head) & 0xFFFF) + b"\x02"


class Frame:
    """A decoded frame: cmd, args (host) or payload (device), and whether
    its checksum matched."""
    __slots__ = ("cmd", "data", "ok", "raw")

    def __init__(self, cmd, data, ok, raw):
        self.cmd, self.data, self.ok, self.raw = cmd, data, ok, raw

    def __repr__(self):
        return f"Frame({self.cmd:#04x}, {self.data.hex()}, ok={self.ok})"


def decode_host(raw: bytes) -> Frame:
    if len(raw) < 7 or raw[0] != 0x01:
        raise OtaError("not a host frame")
    length = raw[1] | raw[2] << 8
    if length < 3 or length > MAX_FRAME or len(raw) < 3 + length:
        raise OtaError("bad host frame length")
    body = raw[3:3 + length - 2]
    s = raw[3 + length - 2] | raw[3 + length - 1] << 8
    ok = s == (raw[1] + raw[2] + sum(body)) & 0xFFFF
    return Frame(body[0], bytes(body[1:]), ok, bytes(raw))


def decode_device(raw: bytes) -> Frame:
    if len(raw) < 8 or raw[0] != 0x01:
        raise OtaError("not a device frame")
    n = raw[1] | raw[2] << 8
    if n < 5 or n > MAX_FRAME + 5 or len(raw) < 3 + n:
        raise OtaError("bad device frame length")
    head = raw[1:3 + n - 2]
    s = raw[3 + n - 2] | raw[3 + n - 1] << 8
    ok = s == sum(head) & 0xFFFF and raw[3] == 0x04 and raw[5] == 0x55
    return Frame(raw[4], bytes(raw[6:3 + n - 2]), ok, bytes(raw))


class FrameParser:
    """Cuts a byte stream into frames. kind 'device' (what the host reads) or
    'host' (what the device model reads). A frame with a bad checksum is
    returned with ok=False and the parser goes on after it; bytes before a
    0x01 start byte are skipped."""

    def __init__(self, kind: str):
        assert kind in ("device", "host")
        self.kind, self.buf = kind, bytearray()
        self.skipped = 0

    def feed(self, data: bytes) -> list:
        self.buf += data
        out = []
        while True:
            while self.buf and self.buf[0] != 0x01:
                del self.buf[0]
                self.skipped += 1
            if len(self.buf) < 3:
                break
            n = self.buf[1] | self.buf[2] << 8
            lo, hi = (3, MAX_FRAME) if self.kind == "host" else (5, MAX_FRAME + 5)
            if n < lo or n > hi:               # not a frame start: resync
                del self.buf[0]
                self.skipped += 1
                continue
            total = 3 + n + 1                  # start, length, body, end byte
            if len(self.buf) < total:
                break
            raw = bytes(self.buf[:total])
            del self.buf[:total]
            try:
                out.append((decode_host if self.kind == "host" else decode_device)(raw))
            except OtaError:
                self.skipped += total
        return out


def parse_version_reply(payload: bytes):
    """97 reply payload {00, ver_lo, ver_hi, resume} -> (version, resume)."""
    if len(payload) != 4 or payload[0] != 0x00 or payload[3] > 1:
        raise OtaError(f"unexpected 97 reply payload {payload.hex()}")
    return payload[1] | payload[2] << 8, payload[3]


def encode_start(ver: int, size: int, total: int, flag: int = 0) -> bytes:
    return bytes([flag]) + struct.pack("<HII", ver, size, total & 0xFFFFFFFF)


START_REFUSALS = {
    bytes([0, 2]): "version rule failed or out of memory ({00,02})",
    bytes([0, 1]): "size too large ({00,01})",
    bytes([0, 0]): "a session is already open ({00,00})",
}


def parse_start_reply(payload: bytes):
    """98 reply payload -> ("accepted", next_page) or ("refused", text)."""
    if len(payload) == 4 and payload[0] == 0 and payload[1] == 0:
        return "accepted", payload[2] | payload[3] << 8
    if payload in START_REFUSALS:
        return "refused", START_REFUSALS[payload]
    return "refused", f"unknown 98 reply {payload.hex()}"


def byte_sum(data: bytes) -> int:
    return sum(data) & 0xFFFFFFFF


def pages_of(size: int) -> int:
    return (size + PAGE - 1) // PAGE


def page_frame(image: bytes, page: int) -> bytes:
    """99 page u16 + exactly 256 bytes (the last page padded with 0xFF; the unit
    copies only size % 256 of it and the sum covers `size` bytes)."""
    chunk = image[page * PAGE:(page + 1) * PAGE]
    chunk = chunk + b"\xff" * (PAGE - len(chunk))
    return encode_host(CMD_PAGE, struct.pack("<H", page) + chunk)


def expected_current(ver: int):
    """The version a unit must report before an update to `ver`, or None."""
    return {21: STOCK_VER, 20: VARIANT_VER}.get(ver // 1000)


# ---------------------------------------------------------------- image

def check_bios_rule(golden: bytes):
    """Plan 08 F5: golden BIOS1 vs flash 0..0x5FFF differ only in the ranges
    the update keeps from the old page 0."""
    a = golden[BIOS1_OFF:BIOS1_OFF + BIOS1_SIZE]
    b = golden[:BIOS1_SIZE]
    bad = [i for i in range(BIOS1_SIZE) if a[i] != b[i]
           and not any(lo <= i < hi for lo, hi in BIOS_KEPT)]
    if bad:
        raise OtaError(f"golden BIOS1 differs from flash 0..0x5FFF outside 0x20..0x3B and "
                       f"0x48..0x83 (first at {bad[0]:#x}): refusing")


def build_image(golden: bytes, prog: bytes | None = None, stock: bool = False):
    """(image, prog_bytes) per plan 08 4.2. prog: our build; stock: golden PROG."""
    if len(golden) != GOLDEN_SIZE:
        raise OtaError(f"golden dump is {len(golden):#x} bytes, expected {GOLDEN_SIZE:#x}")
    if stock == (prog is not None):
        raise OtaError("give exactly one of a PROG file and --stock")
    check_bios_rule(golden)
    bios1 = golden[BIOS1_OFF:BIOS1_OFF + BIOS1_SIZE]
    boar1 = golden[BOAR1_OFF:BOAR1_OFF + BOAR1_SIZE]
    if stock:
        p = golden[STOCK_OFF:STOCK_OFF + STOCK_USED]
        if not p.startswith(STOCK_HEADER):
            raise OtaError(f"golden {STOCK_OFF:#x} does not start with {STOCK_HEADER.decode()}")
        if zlib.crc32(p) != STOCK_CRC:
            raise OtaError(f"golden stock PROG CRC32 {zlib.crc32(p):#010x}, expected {STOCK_CRC:#010x}")
        return assemble(bios1, boar1, p, ours=False)
    return assemble(bios1, boar1, prog, ours=True)


def official_parts(data: bytes):
    """(bios1, boar1, stock_prog) from Divoom's official update file, after
    checking it is the known 21059 layout and content; OtaError otherwise."""
    if len(data) != OFFICIAL_SIZE:
        raise OtaError(f"official file is {len(data)} bytes, expected {OFFICIAL_SIZE} (version 21059): "
                       f"truncated, or another file")
    trailer = data[-OFFICIAL_TRAILER:]
    if trailer[5:5 + len(OFFICIAL_MAGIC)] != OFFICIAL_MAGIC:
        raise OtaError(f"official file has no {OFFICIAL_MAGIC.decode()} trailer: not a Divoom update file")
    bios1 = data[:BIOS1_SIZE]
    boar1 = data[BIOS1_SIZE:OFFICIAL_PROG_OFF]
    p = data[OFFICIAL_PROG_OFF:OFFICIAL_PROG_OFF + STOCK_USED]
    if not p.startswith(STOCK_HEADER):
        raise OtaError(f"official file {OFFICIAL_PROG_OFF:#x} does not start with {STOCK_HEADER.decode()}")
    if zlib.crc32(p) != STOCK_CRC:
        raise OtaError(f"official file stock PROG CRC32 {zlib.crc32(p):#010x}, expected {STOCK_CRC:#010x}")
    # the stock updater rewrites stage 1 from this BIOS1 and our firmware is
    # built and checked against exactly this one: refuse any other
    got = hashlib.sha256(bios1).hexdigest()
    if got != OFFICIAL_BIOS1_SHA256:
        raise OtaError(f"official file BIOS1 SHA-256 {got} is not the known 21059 BIOS1 "
                       f"{OFFICIAL_BIOS1_SHA256}: our firmware is only checked against that one; refusing")
    got = hashlib.sha256(boar1).hexdigest()
    if got != OFFICIAL_BOAR1_SHA256:
        raise OtaError(f"official file BOAR1 SHA-256 {got} is not the known 21059 BOAR1 "
                       f"{OFFICIAL_BOAR1_SHA256}; refusing")
    return bios1, boar1, p


def official_version(data: bytes):
    """The version in the trailer (u16 after its first byte), or None."""
    if len(data) < OFFICIAL_TRAILER:
        return None
    return struct.unpack_from("<H", data, len(data) - OFFICIAL_TRAILER + 1)[0]


def build_image_official(official: bytes, prog: bytes | None = None, stock: bool = False):
    """build_image with BIOS1, BOAR1 and the stock PROG from the official file."""
    if stock == (prog is not None):
        raise OtaError("give exactly one of a PROG file and --stock")
    bios1, boar1, p = official_parts(official)
    return assemble(bios1, boar1, p, ours=False) if stock else assemble(bios1, boar1, prog, ours=True)


def assemble(bios1: bytes, boar1: bytes, p: bytes, ours: bool):
    """BIOS1 + BOAR1 + PROG with the size rules; ours: p is one of our builds."""
    if ours:
        if not p.startswith(OUR_HEADER):
            raise OtaError(f"PROG does not start with '{OUR_HEADER.decode()}': not one of our builds")
        # never trimmed: the stock updater zeroes the rest of the last page,
        # so a build whose real last bytes are 0xFF would change (review
        # 2026-11-14); our builds end in BTstack's initialised data, padded with
        # 0x00 to 8 bytes (timebox-ownhost.bin; until plan 20 M8.4 in BBLib2's
        # data window), or in the clock RAM code (BT=0), not 0xFF; checked here
        if p.endswith(b"\xff"):
            raise OtaError("PROG ends with 0xFF: the stock updater would write 0x00 over those "
                           "bytes up to the page end; refusing (an unpadded build/timebox*.bin "
                           "never ends in 0xFF)")
    # else the stock program: its used size is fixed (the golden slot holds
    # 0x00 after it, up to the page end), so it is not trimmed
    # the last page quirk: total size % 256 must not be 0
    if (len(bios1) + len(boar1) + len(p)) % PAGE == 0:
        p = p + b"\xff"
    if len(p) > PROG_MAX:
        raise OtaError(f"PROG is {len(p):#x} bytes, the slot holds {PROG_MAX:#x}")
    image = bios1 + boar1 + p
    if len(image) > MAX_IMAGE:
        raise OtaError(f"image {len(image):#x} bytes exceeds {MAX_IMAGE:#x}")
    return image, p


def expected_slot(prog: bytes) -> bytes:
    """The PROG slot after the install: the program, 0x00 to the end of its last
    page (the unit zeroes it), 0xFF to 0xDF000."""
    pad = (-len(prog)) % PAGE
    return prog + b"\x00" * pad + b"\xff" * (PROG_MAX - len(prog) - pad)


# ---------------------------------------------------------------- install

class Result:
    """Outcome of install(). status: ok, refused, wrong-sum, session-ended,
    link-dropped-before-98-reply, link-dropped-after-98, link-dropped, timeout,
    version, bad-reply, resume-refused, too-many-requests, bad-image."""

    def __init__(self, status, detail="", pages_sent=0, requests=0):
        self.status, self.detail = status, detail
        self.pages_sent, self.requests = pages_sent, requests

    @property
    def ok(self):
        return self.status == "ok"

    def __repr__(self):
        return f"Result({self.status}: {self.detail})"


class Session:
    """Frames over a link (send(bytes), recv(timeout) -> bytes, b"" on timeout,
    raises LinkDropped), with the log and a clock (time(), sleep(s))."""

    def __init__(self, link, clock, log=None):
        self.link, self.clock, self.log = link, clock, log
        self.parser = FrameParser("device")
        self.t0 = clock.time()
        self.pending: deque = deque()

    def _log(self, direction, raw, note=""):
        if self.log:
            self.log(f"{self.clock.time() - self.t0:9.3f} {direction} {raw.hex()}{note}")

    def _send(self, raw, logged, note=""):
        self._log("->", logged, note)
        try:
            self.link.send(raw)
        except OSError as e:
            raise LinkDropped(str(e))

    def send(self, cmd: int, args: bytes = b""):
        raw = encode_host(cmd, args)
        self._send(raw, raw)

    def send_page(self, image, page):
        raw = page_frame(image, page)
        self._send(raw, raw[:8], f" ...(page {page}, {len(raw)} bytes)")

    def poll(self, timeout: float):
        """Next valid device frame, or None after `timeout` s. Frames with a bad
        checksum are logged and dropped."""
        end = self.clock.time() + timeout
        while True:
            if self.pending:
                return self.pending.popleft()
            data = self.link.recv(max(0.0, end - self.clock.time()))
            if data:
                for f in self.parser.feed(data):
                    self._log("<-", f.raw, "" if f.ok else "  BAD CHECKSUM, dropped")
                    if f.ok:
                        self.pending.append(f)
                continue
            if self.clock.time() >= end:
                return None


def query_version(sess: Session, tries: int = 3, wait: float = 3.0):
    for _ in range(tries):
        sess.send(CMD_VERSION, b"\x00")
        end = sess.clock.time() + wait
        while True:
            f = sess.poll(max(0.0, end - sess.clock.time()))
            if f is None:
                break
            if f.cmd == CMD_VERSION:
                return parse_version_reply(f.data)
    raise OtaError(f"no reply to the version query (97 00) after {tries} tries")


def resume_allowed(resume_flag: int, prior, ver: int, size: int, total: int):
    """A unit that reports resume=1 continues the session of the SAME ver without
    erasing and without comparing size or sum (plan 08 3.3): only allowed when we
    recorded this very image (prior = {ver,size,sum}) for this ver."""
    if not resume_flag:
        return True, ""
    if prior and prior.get("ver") == ver and prior.get("size") == size and prior.get("sum") == total:
        return True, ""
    return False, (f"the unit holds a half finished session (resume=1) and this image is not the one "
                   f"recorded for ver {ver}: the unit would resume without comparing it. Use another "
                   f"--ver to force a fresh erase")


def install(link, clock, image: bytes, ver: int, pace_s: float = 0.020, log=None,
            erase_wait: float = 30.0, prior=None, save_state=None, say=print,
            page_idle: float = 20.0, max_requests: int = 40) -> Result:
    size, total, npages = len(image), byte_sum(image), pages_of(len(image))
    if size % PAGE == 0:
        return Result("bad-image", f"size {size:#x} is a multiple of 256: the last page would be written all zero")
    if size > MAX_IMAGE:
        return Result("bad-image", f"size {size:#x} exceeds {MAX_IMAGE:#x}")
    want = expected_current(ver)
    if want is None:
        return Result("version", f"--ver {ver}: only 21xxx (unit 21059) or 20xxx (unit 20001) are known")
    sess = Session(link, clock, log)
    sent_pages = 0
    try:
        try:
            cur, resume = query_version(sess)
        except OtaError as e:
            return Result("bad-reply", str(e))
        say(f"bt-ota: unit reports version {cur}, resume flag {resume}")
        if cur != want or ver <= cur:
            return Result("version", f"unit reports {cur}, need {want} for an update to {ver}")
        ok, why = resume_allowed(resume, prior, ver, size, total)
        if not ok:
            return Result("resume-refused", why)
        if resume:
            say(f"bt-ota: resuming the earlier session of ver {ver} with the same image")
        if save_state:
            save_state({"ver": ver, "size": size, "sum": total})
        say(f"bt-ota: 98 start: ver {ver}, size {size:#x}, {npages} pages, sum {total:#010x}; "
            f"waiting up to {erase_wait:.0f} s for the erase")
        sess.send(CMD_START, encode_start(ver, size, total))
        end = clock.time() + erase_wait
        nxt = None
        while nxt is None:
            f = sess.poll(max(0.0, end - clock.time()))
            if f is None:
                return Result("timeout", f"no reply to 98 within {erase_wait:.0f} s")
            if f.cmd == CMD_START:
                kind, val = parse_start_reply(f.data)
                if kind == "refused":
                    return Result("refused", f"98 refused: {val}")
                nxt = val
            elif f.cmd == CMD_ENDED:
                return Result("session-ended", "48 received before the 98 reply (session ended by the unit)")
            else:
                say(f"bt-ota: ignoring frame {f.cmd:#04x} {f.data.hex()}")
    except LinkDropped as e:
        return Result("link-dropped-before-98-reply",
                      f"link dropped after 98 was sent and before any reply ({e}). The unit may be erasing "
                      f"or may have dropped the link itself (plan 14 F7); run `info`: resume=1 means a "
                      f"session was kept")
    say(f"bt-ota: 98 accepted, the unit wants page {nxt} first")
    if nxt >= npages:
        nxt = 0
    queue: deque = deque(range(nxt, npages))
    queued = set(queue)
    asked: dict = {}
    requests = 0
    last_rx = clock.time()
    done_sent = False

    def handle(f):
        """Process one device frame; returns a Result or None."""
        nonlocal requests, last_rx
        last_rx = clock.time()
        if f.cmd == CMD_PAGE and len(f.data) == 2 and f.data[0] == 0 and f.data[1] == 1:
            return Result("ok", "99 {00,01}: sum correct, the unit is applying the update",
                          sent_pages, requests)
        if f.cmd == CMD_PAGE and len(f.data) == 2 and f.data[0] == 0 and f.data[1] == 2:
            return Result("wrong-sum", "99 {00,02}: the unit's sum differs, session closed, nothing applied",
                          sent_pages, requests)
        if f.cmd == CMD_PAGE and len(f.data) == 4 and f.data[0] == 0 and f.data[1] == 0:
            p = f.data[2] | f.data[3] << 8
            requests += 1
            if p >= npages:
                say(f"bt-ota: the unit asked for page {p}, out of range ({npages} pages): ignored")
                return None
            asked[p] = asked.get(p, 0) + 1
            if asked[p] > max_requests:
                return Result("too-many-requests", f"the unit asked for page {p} {asked[p]} times",
                              sent_pages, requests)
            if p not in queued:
                queue.appendleft(p)
                queued.add(p)
            return None
        if f.cmd == CMD_ENDED:
            return Result("session-ended", "48: the unit ended the session (idle timeout, abort or link loss); "
                          "run the same command again to resume", sent_pages, requests)
        say(f"bt-ota: ignoring frame {f.cmd:#04x} {f.data.hex()}")
        return None

    try:
        while True:
            if queue:
                p = queue.popleft()
                queued.discard(p)
                sess.send_page(image, p)
                sent_pages += 1
                if sent_pages % 500 == 0:
                    say(f"bt-ota: {sent_pages} page frames sent, {requests} requests")
                clock.sleep(pace_s)
                while True:                   # look at what came in, without waiting
                    f = sess.poll(0.0)
                    if f is None:
                        break
                    r = handle(f)
                    if r:
                        return r
                continue
            if not done_sent:
                say(f"bt-ota: all {npages} pages sent ({sent_pages} frames), waiting for the unit")
                done_sent = True
            f = sess.poll(1.0)
            if f is None:
                if clock.time() - last_rx > page_idle:
                    return Result("timeout", f"nothing from the unit for {page_idle:.0f} s after the last page",
                                  sent_pages, requests)
                continue
            r = handle(f)
            if r:
                return r
    except LinkDropped as e:
        if sent_pages <= 1:
            return Result("link-dropped-after-98",
                          f"link dropped right after 98 was accepted, before the transfer started ({e}). "
                          f"The stock unit may drop the link when it accepts 98 (plan 14 F7); the classic "
                          f"SPP route from a PC may then be closed", sent_pages, requests)
        if done_sent:
            return Result("link-dropped", f"link dropped after all pages were sent, without 99 {{00,01}} ({e}). "
                          f"If the unit reset, it may have applied the update: run `info`. Otherwise run the "
                          f"same command again to resume", sent_pages, requests)
        return Result("link-dropped", f"link dropped during the transfer ({e}), {sent_pages} frames sent. Run "
                      f"the same command again with the same image and --ver to resume", sent_pages, requests)


# ---------------------------------------------------------------- radio

class RealClock:
    @staticmethod
    def time():
        return time.monotonic()

    @staticmethod
    def sleep(s):
        time.sleep(s)


class RfcommLink:
    def __init__(self, addr: str, connect_s: float = CONNECT_S):
        if not hasattr(socket, "AF_BLUETOOTH") or not hasattr(socket, "BTPROTO_RFCOMM"):
            raise OtaError("this Python has no Bluetooth sockets (Linux with BlueZ needed)")
        s = socket.socket(socket.AF_BLUETOOTH, socket.SOCK_STREAM, socket.BTPROTO_RFCOMM)
        s.setsockopt(SOL_BLUETOOTH, BT_SECURITY, struct.pack("BB", BT_SECURITY_MEDIUM, 0))
        try:
            s.settimeout(connect_s)
            s.connect((addr, SPP_CHANNEL))
            s.settimeout(None)
        except OSError as e:
            s.close()
            raise OtaError(f"cannot connect to {addr} channel {SPP_CHANNEL}: {e}")
        self.sock = s

    def send(self, data: bytes):
        self.sock.sendall(data)

    def recv(self, timeout: float) -> bytes:
        try:
            r, _, _ = select.select([self.sock], [], [], max(0.0, timeout))
            if not r:
                return b""
            data = self.sock.recv(4096)
        except OSError as e:
            raise LinkDropped(str(e))
        if not data:
            raise LinkDropped("closed by the unit")
        return data

    def close(self):
        try:
            self.sock.close()
        except OSError:
            pass


def device_name(addr: str) -> str:
    """Best effort name from BlueZ's cache (no radio traffic)."""
    try:
        out = subprocess.run(["bluetoothctl", "info", addr], capture_output=True, text=True, timeout=5).stdout
        m = re.search(r"^\s*Name:\s*(.+)$", out, re.M)
        return m.group(1).strip() if m else "unknown"
    except (OSError, subprocess.SubprocessError):
        return "unknown"


def open_log(path):
    if not path:
        return None, (lambda: None)
    fh = open(path, "a", buffering=1)
    fh.write(f"# bt-ota {time.strftime('%Y-%m-%d %H:%M:%S')}\n")
    return (lambda line: fh.write(line + "\n")), fh.close


def cmd_info(a) -> int:
    log, close = open_log(a.log)
    try:
        link = RfcommLink(a.addr)
    except OtaError as e:
        print(f"bt-ota: {e}")
        close()
        return 1
    try:
        sess = Session(link, RealClock, log)
        ver, resume = query_version(sess)
        print(f"bt-ota: {a.addr} name {device_name(a.addr)}: version {ver}, resume flag {resume}"
              + ("  (a half finished update session is kept)" if resume else ""))
        return 0
    except (OtaError, LinkDropped) as e:
        print(f"bt-ota: info failed: {e}")
        return 1
    finally:
        link.close()
        close()


def cmd_abort(a) -> int:
    log, close = open_log(a.log)
    try:
        link = RfcommLink(a.addr)
    except OtaError as e:
        print(f"bt-ota: {e}")
        close()
        return 1
    try:
        sess = Session(link, RealClock, log)
        sess.send(CMD_ABORT, b"\x00")
        f = sess.poll(2.0)
        print(f"bt-ota: BA 00 sent to {a.addr}" + (f", reply {f.cmd:#04x} {f.data.hex()}" if f else ", no reply"))
        return 0
    except (OtaError, LinkDropped) as e:
        print(f"bt-ota: abort failed: {e}")
        return 1
    finally:
        link.close()
        close()


def describe_official(data: bytes) -> str:
    sha1 = hashlib.sha1(data).hexdigest()
    ver = OFFICIAL_SHA1.get(sha1)
    return f"SHA-1 {sha1} " + (f"(known: Divoom's {ver} file)" if ver else "(not a known file)")


def cmd_image(a) -> int:
    golden_path = None
    if not a.official:
        golden_path = a.golden or (str(DEFAULT_GOLDEN) if DEFAULT_GOLDEN else None)
        if not golden_path:
            print("bt-ota.py: no flash dump: give --golden or --official, set TIMEBOX_DUMP, or keep "
                  "exactly one dumps/timebox-*-golden.bin (tools/dump-flash.sh)", file=sys.stderr)
            return 2
    try:
        source = Path(a.official or golden_path).read_bytes()
        prog = Path(a.prog).read_bytes() if a.prog else None
    except OSError as e:
        print(f"bt-ota: cannot read an input file: {e}")
        return 2
    try:
        if a.official:
            print(f"bt-ota: official file {a.official}: {len(source)} bytes, {describe_official(source)}")
            image, p = build_image_official(source, prog, stock=a.stock)
        else:
            image, p = build_image(source, prog, stock=a.stock)
    except OtaError as e:
        print(f"bt-ota: {e}")
        return 1
    Path(a.out).write_bytes(image)
    print(f"bt-ota: image {a.out}: {len(image)} bytes ({len(image):#x}), {pages_of(len(image))} pages, "
          f"byte sum {byte_sum(image):#010x} ({byte_sum(image)}), PROG {len(p):#x} bytes, "
          f"CRC32 of PROG {zlib.crc32(p):#010x}")
    if a.expect_out:
        Path(a.expect_out).write_bytes(expected_slot(p))
        print(f"bt-ota: expected slot image {a.expect_out}: {PROG_MAX:#x} bytes")
    return 0


def http_get(url: str, data: bytes | None = None, headers=None) -> bytes:
    """GET (or POST with data), at most FETCH_MAX bytes; OtaError on any failure."""
    # imported here: urllib pulls in ssl, which only fetch needs
    import urllib.error
    import urllib.request
    req = urllib.request.Request(url, data=data, headers={"User-Agent": USER_AGENT, **(headers or {})})
    try:
        with urllib.request.urlopen(req, timeout=HTTP_TIMEOUT) as r:
            body = r.read(FETCH_MAX + 1)
    except (urllib.error.URLError, OSError, ValueError) as e:
        raise OtaError(f"{url}: {e}")
    if len(body) > FETCH_MAX:
        raise OtaError(f"{url}: more than {FETCH_MAX} bytes, not an update file")
    return body


def cmd_fetch(a) -> int:
    out = Path(a.out)
    if out.exists():
        print(f"bt-ota: {out} exists: refusing to overwrite it (give another --out)")
        return 1
    api = os.environ.get("BT_OTA_API", API_BASE).rstrip("/")
    files = os.environ.get("BT_OTA_FILES", FILES_BASE).rstrip("/")
    url = f"{api}/GetUpdateFileV3"
    query = {"Hardware": a.hardware, "IsTest": False, "Language": "EN", "UpdateFlag": 2}
    print(f"bt-ota: asking {url} for the update file of hardware {a.hardware} (no login)")
    try:
        answer = json.loads(http_get(url, json.dumps(query).encode(),
                                     {"Content-Type": "application/json"}))
    except (OtaError, ValueError) as e:
        print(f"bt-ota: the update service did not answer usefully: {e}")
        return 1
    if not isinstance(answer, dict):
        print(f"bt-ota: unexpected answer: {answer!r}")
        return 1
    if answer.get("ReturnCode") != 0:
        print(f"bt-ota: the update service refused: ReturnCode {answer.get('ReturnCode')!r}"
              + (f", {answer.get('ReturnMessage')!r}" if answer.get("ReturnMessage") else ""))
        return 1
    file_id, sha1, ver = answer.get("FileId"), answer.get("Sha1"), answer.get("Version")
    try:
        explain = base64.b64decode(answer.get("Explain") or "", validate=True).decode("utf-8", "replace")
    except (ValueError, TypeError):
        explain = str(answer.get("Explain"))         # not base64: show it as it came
    print(f"bt-ota: answer: version {ver}, file id {file_id}, SHA-1 {sha1}, explain {explain!r}")
    # the file id becomes part of a URL: only the plain path form the service uses
    if not isinstance(file_id, str) or not re.fullmatch(r"[A-Za-z0-9_.-]+(/[A-Za-z0-9_.-]+)*", file_id) \
            or ".." in file_id:
        print(f"bt-ota: unexpected file id {file_id!r}: not downloaded")
        return 1
    if not isinstance(sha1, str) or not re.fullmatch(r"[0-9a-fA-F]{40}", sha1):
        print(f"bt-ota: unexpected SHA-1 {sha1!r}: not downloaded")
        return 1
    url = f"{files}/{file_id}"
    print(f"bt-ota: downloading {url}")
    try:
        data = http_get(url)
    except OtaError as e:
        print(f"bt-ota: download failed: {e}")
        return 1
    got = hashlib.sha1(data).hexdigest()
    if got != sha1.lower():
        print(f"bt-ota: the file's SHA-1 is {got}, the service said {sha1.lower()}: not saved")
        return 1
    try:
        with open(out, "xb") as fh:           # never over a file that appeared meanwhile
            fh.write(data)
    except OSError as e:
        print(f"bt-ota: cannot save {out}: {e}")
        return 1
    print(f"bt-ota: saved {out}: {len(data)} bytes, {describe_official(data)}, trailer version "
          f"{official_version(data)}")
    try:
        official_parts(data)
    except OtaError as e:
        print(f"bt-ota: NOT usable by `image --official`: {e}")
        return 1
    print(f"bt-ota: usable: BIOS1, BOAR1 and the stock PROG are the known 21059 parts; next: "
          f"bt-ota.py image --official {out} ...")
    return 0


def cmd_install(a) -> int:
    if not a.yes:
        print("bt-ota: install writes the staging regions, swaps the file table and rewrites stage 1 "
              "(plan 14 section 5); add --yes once the user approved this step")
        return 1
    try:
        image = Path(a.image).read_bytes()
    except OSError as e:
        print(f"bt-ota: cannot read the image: {e}")
        return 2
    if len(image) % PAGE == 0 or len(image) > MAX_IMAGE:
        print(f"bt-ota: {a.image} is {len(image):#x} bytes: not a valid update image (make it with `image`)")
        return 2
    state_path = Path(a.image + ".ota-state")
    try:
        prior = json.loads(state_path.read_text())
    except (OSError, ValueError):
        prior = None

    def save_state(d):
        try:
            state_path.write_text(json.dumps(d))
        except OSError as e:
            print(f"bt-ota: warning: cannot write {state_path}: {e}")

    log, close = open_log(a.log)
    print(f"bt-ota: target {a.addr} name {device_name(a.addr)}; image {a.image} {len(image):#x} bytes, "
          f"ver {a.ver}, pace {a.pace_ms:g} ms")
    try:
        link = RfcommLink(a.addr)
    except OtaError as e:
        print(f"bt-ota: {e}")
        close()
        return 1
    t0 = time.monotonic()
    try:
        res = install(link, RealClock, image, a.ver, a.pace_ms / 1000.0, log, a.erase_wait,
                      prior, save_state)
    finally:
        link.close()
        close()
    print(f"bt-ota: {res.status}: {res.detail} ({time.monotonic() - t0:.1f} s, {res.pages_sent} page frames, "
          f"{res.requests} page requests)")
    if res.ok:
        try:
            state_path.unlink()
        except OSError:
            pass
        print("bt-ota: the unit now rewrites stage 1 and resets; do not cut its power for about a minute")
    return 0 if res.ok else 1


def build_parser():
    ap = argparse.ArgumentParser(description=__doc__.split("\n\n")[0])
    sub = ap.add_subparsers(dest="cmd", required=True)

    def addr(p):
        p.add_argument("--addr", required=True, metavar="AA:BB:CC:DD:EE:FF",
                       help="the unit's Bluetooth address (never its name)")
        p.add_argument("--log", metavar="FILE", help="append every frame, with a time stamp")

    p = sub.add_parser("info", help="read the version and resume flag (read only)")
    addr(p)
    p = sub.add_parser("abort", help="send BA 00")
    addr(p)
    p = sub.add_parser("image", help="build the update image offline")
    g = p.add_mutually_exclusive_group(required=True)
    g.add_argument("--prog", metavar="PATH", help="one of our PROG builds (TIMEBOX custom PROG)")
    g.add_argument("--stock", action="store_true",
                   help="the stock PROG (from the dump or the official file)")
    g = p.add_mutually_exclusive_group()
    g.add_argument("--golden", default=None, metavar="DUMP",
                   help="the clock's flash dump (default: $TIMEBOX_DUMP or the one dumps/timebox-*-golden.bin)")
    g.add_argument("--official", default=None, metavar="FILE",
                   help="Divoom's official 21059 update file instead of a dump (see fetch)")
    p.add_argument("--out", required=True, metavar="IMAGE")
    p.add_argument("--expect-out", metavar="SLOTIMG", help="write the PROG slot expected after the install")
    p = sub.add_parser("fetch", help="download Divoom's official update file and check it")
    p.add_argument("--out", required=True, metavar="FILE", help="where to save it (never overwritten)")
    p.add_argument("--hardware", type=int, default=21, help="product flag (default 21, Timebox Evo)")
    p = sub.add_parser("install", help="install an image through the stock updater (needs --yes)")
    addr(p)
    p.add_argument("image", metavar="IMAGE")
    p.add_argument("--ver", type=int, default=21060, help="version sent in 98 (default 21060)")
    p.add_argument("--pace-ms", type=float, default=20.0, help="pause after each page frame (default 20)")
    p.add_argument("--erase-wait", type=float, default=30.0, help="seconds to wait for the 98 reply (default 30)")
    p.add_argument("--yes", action="store_true", help="the user approved this install")
    return ap


def main(argv=None) -> int:
    ap = build_parser()
    a = ap.parse_args(argv)
    if hasattr(a, "addr") and not re.fullmatch(r"[0-9a-fA-F]{2}(:[0-9a-fA-F]{2}){5}", a.addr):
        ap.error("--addr: aa:bb:cc:dd:ee:ff")
    if a.cmd == "install" and (a.pace_ms < 0 or not 0 < a.ver < 0x10000):
        ap.error("--pace-ms >= 0 and 0 < --ver < 65536")
    return {"info": cmd_info, "abort": cmd_abort, "image": cmd_image, "fetch": cmd_fetch,
            "install": cmd_install}[a.cmd](a)


if __name__ == "__main__":
    sys.exit(main())
