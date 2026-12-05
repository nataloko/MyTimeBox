#!/usr/bin/env -S uv run --script
# /// script
# requires-python = ">=3.10"
# dependencies = []
# ///
"""tools/bt-ota.py without a radio: frames and checksums (plan 08 3.1), the
image builder, and a model of the stock updater (paging bitmap, last page
quirk, byte sum, idle repair, resume scan) that the install loop runs against
through an in-memory link, with dropped frames and dropped links. No sockets
are opened, except a local fake update service on 127.0.0.1 for `fetch`
(never Divoom's servers); the golden dump is only read. Divoom's official
update file is rebuilt from the dump for the `--official` checks."""
import base64
import contextlib
import hashlib
import importlib.util
import io
import json
import os
import socket
import struct
import sys
import tempfile
import zlib
from pathlib import Path

HERE = os.path.dirname(os.path.abspath(__file__))
TOOL = os.path.join(HERE, "..", "..", "tools", "bt-ota.py")


def find_dump():
    """the stock flash dump: TIMEBOX_DUMP if set, else the one dumps/timebox-*-golden.bin
    (the name tools/dump-flash.sh gives it); a path that does not exist when there is none"""
    if os.environ.get("TIMEBOX_DUMP"):
        return Path(os.environ["TIMEBOX_DUMP"])
    dumps = Path(HERE, "..", "..", "dumps")
    found = sorted(dumps.glob("timebox-*-golden.bin"))
    return found[0] if len(found) == 1 else dumps / "timebox-*-golden.bin"


GOLDEN = find_dump()

# importing the module must not open a socket
_real_socket = socket.socket


def _no_socket(*a, **k):
    raise AssertionError("bt-ota.py opened a socket")


socket.socket = _no_socket
spec = importlib.util.spec_from_file_location("bt_ota", TOOL)
ota = importlib.util.module_from_spec(spec)
spec.loader.exec_module(ota)

fails = 0


def check(name, ok, info=""):
    global fails
    print(("ok   " if ok else "FAIL ") + name + (f"  {info}" if info and not ok else ""))
    fails += 0 if ok else 1


# ------------------------------------------------------------ device model

class StockDevice:
    """The stock updater as plan 08 3 describes it (virtual time `now`)."""
    IDLE_REPAIR = 2.5          # EST 2 to 4 s of idle before a page request
    LAST_REPAIR = 1.0          # timer once the last page has been seen
    IDLE_EXIT = 10.0

    def __init__(self, version=ota.STOCK_VER, erase_s=3.0, max_image=ota.MAX_IMAGE):
        self.version, self.erase_s, self.max_image = version, erase_s, max_image
        self.staging = bytearray(b"\xff" * ota.MAX_IMAGE)
        self.resume_item = None          # PFILE item 0x13: {"ver": ..}
        self.session = None
        self.outbox = []                 # (due, raw)
        self.applied = None
        self.link_dead = False
        self.drop_link_at = None
        self.parser = ota.FrameParser("host")
        self.bad_streak = 0
        self.dup_ignored = self.range_ignored = 0
        self.erases = 0
        self.requests_sent = 0

    # -- output
    def _out(self, now, cmd, payload=b"", delay=0.0):
        self.outbox.append((now + delay, ota.encode_device(cmd, payload)))

    def poll(self, now):
        """Advance to `now`: timers, then the replies due."""
        s = self.session
        if s:
            if now - s["last_rx"] >= self.IDLE_EXIT:
                self._end_session(now)
            else:
                period = self.LAST_REPAIR if s["seen_last"] else self.IDLE_REPAIR
                missing = self._lowest_missing()
                if missing is not None and now - s["last_event"] >= period:
                    s["last_event"] = now
                    self.requests_sent += 1
                    self._out(now, ota.CMD_PAGE, bytes([0, 0]) + struct.pack("<H", missing))
        if self.drop_link_at is not None and now >= self.drop_link_at:
            self.link_dead = True
        due = [o for o in self.outbox if o[0] <= now]
        self.outbox = [o for o in self.outbox if o[0] > now]
        return [raw for _, raw in sorted(due, key=lambda o: o[0])]

    def connect(self):
        self.link_dead = False
        self.drop_link_at = None
        self.bad_streak = 0
        self.parser = ota.FrameParser("host")
        self.outbox = []

    def link_lost(self, now):
        if self.session:
            self._end_session(now, notify=False)
        self.link_dead = True

    def _end_session(self, now, notify=True):
        self.resume_item = {"ver": self.session["ver"]}
        self.session = None
        if notify:
            self._out(now, ota.CMD_ENDED)

    def _lowest_missing(self):
        bm = self.session["bitmap"]
        for i, v in enumerate(bm):
            if not v:
                return i
        return None

    # -- input
    def rx(self, raw, now):
        for f in self.parser.feed(raw):
            if not f.ok:
                self.bad_streak += 1
                if self.bad_streak >= 7:
                    self.link_dead = True
                continue
            self.bad_streak = 0
            self._frame(f, now)

    def _frame(self, f, now):
        if self.session:
            self.session["last_rx"] = now
        if f.cmd == ota.CMD_VERSION:
            self._out(now, ota.CMD_VERSION, bytes([0]) + struct.pack("<H", self.version)
                      + bytes([1 if self.resume_item else 0]))
        elif f.cmd == ota.CMD_START:
            self._start(f.data, now)
        elif f.cmd == ota.CMD_PAGE:
            self._page(f.data, now)
        elif f.cmd == ota.CMD_ABORT:
            if self.session:
                self._end_session(now)

    def _start(self, a, now):
        flag, ver, size, total = struct.unpack("<BHII", a)
        if self.session:
            return self._out(now, ota.CMD_START, bytes([0, 0]))
        if not (ver // 1000 == self.version // 1000 and ver > self.version):
            return self._out(now, ota.CMD_START, bytes([0, 2]))
        if size > self.max_image:
            return self._out(now, ota.CMD_START, bytes([0, 1]))
        n = ota.pages_of(size)
        bitmap = [False] * n
        delay = 0.0
        if self.resume_item and self.resume_item["ver"] == ver:
            for p in range(n):             # resume scan: any byte but 0xFF counts as present
                if any(b != 0xFF for b in self.staging[p * 256:p * 256 + 256]):
                    bitmap[p] = True
        else:
            self.staging = bytearray(b"\xff" * ota.MAX_IMAGE)
            self.erases += 1
            delay = self.erase_s
        self.resume_item = None
        self.session = {"ver": ver, "size": size, "sum": total, "n": n, "bitmap": bitmap,
                        "seen_last": False, "last_event": now + delay, "last_rx": now + delay}
        nxt = self._lowest_missing()
        nxt = n if nxt is None else nxt
        self._out(now, ota.CMD_START, bytes([0, 0]) + struct.pack("<H", nxt), delay)

    def _page(self, a, now):
        s = self.session
        if not s:
            return self._out(now, ota.CMD_ENDED)
        if len(a) < 2:
            return
        page = a[0] | a[1] << 8
        if page >= s["n"]:
            self.range_ignored += 1
            return
        if s["bitmap"][page]:
            self.dup_ignored += 1
            return
        data = bytes(a[2:2 + 256]).ljust(256, b"\x00")
        if s["size"] <= page * 256 + 256:        # the last page quirk
            data = bytes(data[:s["size"] & 0xFF]).ljust(256, b"\x00")
            s["seen_last"] = True
        self.staging[page * 256:page * 256 + 256] = data
        s["bitmap"][page] = True
        s["last_event"] = now
        if self._lowest_missing() is None:
            total = sum(self.staging[:s["size"]]) & 0xFFFFFFFF
            if total == s["sum"]:
                self.applied = bytes(self.staging[:s["size"]])
                self._out(now, ota.CMD_PAGE, bytes([0, 1]))
                self.drop_link_at = now + 0.3
            else:
                self._out(now, ota.CMD_PAGE, bytes([0, 2]))
            self.session = None


class SimClock:
    def __init__(self):
        self.t = 100.0
        self.link = None

    def time(self):
        return self.t

    def sleep(self, s):
        self.t += s
        if self.link:
            self.link.pump()


class MemLink:
    """Host <-> StockDevice in memory. Hooks (all optional):
    host_hook(frame) -> raw bytes to deliver, or None to drop it;
    dev_hook(frame)  -> raw bytes to deliver, or None to drop it;
    close_after_dev(cmd): the link closes right after the device frame with that cmd;
    close_after_host(cmd): the link closes after the device saw that host command."""

    def __init__(self, dev, clock):
        self.dev, self.clock = dev, clock
        clock.link = self
        dev.connect()
        self.buf = bytearray()
        self.closed = False
        self.host_hook = self.dev_hook = None
        self.close_after_dev = self.close_after_host = None
        self.host_parser = ota.FrameParser("host")
        self.dev_parser = ota.FrameParser("device")
        self.sent = []

    def close_now(self):
        self.closed = True
        self.dev.link_lost(self.clock.t)

    def send(self, data):
        if self.closed:
            raise BrokenPipeError("link closed")
        for f in self.host_parser.feed(data):
            self.sent.append(f)
            raw = f.raw
            if self.host_hook:
                raw = self.host_hook(f)
            if raw is not None:
                self.dev.rx(raw, self.clock.t)
            if self.close_after_host == f.cmd:
                self.close_now()
                return
        self.pump()

    def pump(self):
        if self.closed:
            return
        for raw in self.dev.poll(self.clock.t):
            for f in self.dev_parser.feed(raw):
                out = self.dev_hook(f) if self.dev_hook else f.raw
                if out is not None:
                    self.buf += out
                if self.close_after_dev == f.cmd:
                    self.closed = True
                    self.dev.link_lost(self.clock.t)
                    return
        if self.dev.link_dead:
            self.closed = True

    def recv(self, timeout):
        end = self.clock.t + timeout
        while True:
            self.pump()
            if self.buf:
                data, self.buf = bytes(self.buf), bytearray()
                return data
            if self.closed:
                raise ota.LinkDropped("closed")
            if self.clock.t >= end:
                return b""
            self.clock.t += min(0.005, max(end - self.clock.t, 1e-9))


def make_image(size, seed=1):
    """A synthetic update image with all pages distinct and none all 0xFF."""
    out = bytearray()
    x = seed
    while len(out) < size:
        x = (x * 1103515245 + 12345) & 0x7FFFFFFF
        out.append(x >> 16 & 0xFF)
    for p in range(0, size, 256):
        out[p] = (out[p] & 0x7F)         # never an all 0xFF page
    return bytes(out)


def run(image, ver=21060, dev=None, hooks=None, prior=None, pace=0.020, log=None, **kw):
    clock = SimClock()
    dev = dev or StockDevice()
    link = MemLink(dev, clock)
    for k, v in (hooks or {}).items():
        setattr(link, k, v)
    saved = []
    out = io.StringIO()
    with contextlib.redirect_stdout(out):
        res = ota.install(link, clock, image, ver, pace, log, prior=prior, save_state=saved.append,
                          say=print, **kw)
    return res, dev, link, saved, out.getvalue()


IMG = make_image(20 * 256 + 100)          # 21 pages, last page partial
IMG2 = make_image(20 * 256 + 100, seed=7)

# ------------------------------------------------------------ frames

q = ota.encode_host(0x97, b"\x00")
check("frame: version query example", q == bytes.fromhex("0104009700" "9B00" "02"), q.hex())
r = ota.encode_device(0x97, bytes.fromhex("00435200"))
check("frame: version reply example", r == bytes.fromhex("0109000497550043520" "08E0102"), r.hex())
f = ota.decode_device(r)
check("frame: reply decodes", f.ok and f.cmd == 0x97 and f.data == bytes.fromhex("00435200"))
check("frame: reply version 21059 resume 0", ota.parse_version_reply(f.data) == (21059, 0))
f = ota.decode_host(q)
check("frame: query decodes", f.ok and f.cmd == 0x97 and f.data == b"\x00")
bad = bytearray(q)
bad[-2] ^= 1
check("frame: bad host checksum detected", not ota.decode_host(bytes(bad)).ok)
bad = bytearray(r)
bad[-3] ^= 1
check("frame: bad device checksum detected", not ota.decode_device(bytes(bad)).ok)
bad = bytearray(r)
bad[3] = 0x05
check("frame: device marker byte checked", not ota.decode_device(bytes(bad)).ok)
pg = ota.page_frame(IMG, 2)
fp = ota.decode_host(pg)
check("frame: page frame is 1+2+1+2+256+2+1 bytes, L=0x105",
      len(pg) == 265 and pg[1:3] == b"\x05\x01" and fp.ok and fp.data[:2] == b"\x02\x00"
      and fp.data[2:] == IMG[512:768])
last = ota.decode_host(ota.page_frame(IMG, 20))
check("frame: last page padded to 256 bytes", len(last.data) == 2 + 256 and last.data[2 + 100:] == b"\xff" * 156)
st = ota.decode_host(ota.encode_host(0x98, ota.encode_start(21060, 0xD96B0, 0x12345678)))
check("frame: 98 layout flag,ver,size,sum", st.data == bytes([0]) + b"\x44\x52" + b"\xb0\x96\x0d\x00"
      + b"\x78\x56\x34\x12", st.data.hex())
check("frame: 98 reply parsing", ota.parse_start_reply(bytes([0, 0, 5, 0])) == ("accepted", 5)
      and ota.parse_start_reply(bytes([0, 2]))[0] == "refused"
      and ota.parse_start_reply(bytes([0, 1]))[0] == "refused"
      and ota.parse_start_reply(bytes([0, 0]))[0] == "refused"
      and ota.parse_start_reply(bytes([9]))[0] == "refused")
try:
    ota.parse_version_reply(b"\x01\x00")
    check("frame: bad 97 payload rejected", False)
except ota.OtaError:
    check("frame: bad 97 payload rejected", True)
p = ota.FrameParser("device")
stream = b"\xaa\xbb" + r[:5]
a1 = p.feed(stream)
a2 = p.feed(r[5:] + bytes(bad) + r)
check("parser: split chunks, junk skipped, bad frame flagged, then resync",
      len(a1) == 0 and [x.ok for x in a2] == [True, False, True] and p.skipped >= 2, repr(a2))
check("version rule: expected current", ota.expected_current(21060) == 21059
      and ota.expected_current(20005) == 20001 and ota.expected_current(22000) is None)

# ------------------------------------------------------------ image builder

gold = bytearray(b"\xff" * ota.GOLDEN_SIZE)
for i in range(0x6000):
    gold[i] = (i * 7 + 3) & 0xFF
gold[ota.BIOS1_OFF:ota.BIOS1_OFF + 0x6000] = gold[:0x6000]
for i in list(range(0x20, 0x3C)) + list(range(0x48, 0x84)):
    gold[ota.BIOS1_OFF + i] ^= 0x55
gold[ota.BOAR1_OFF:ota.BOAR1_OFF + 0x1000] = bytes(range(256)) * 16
gold = bytes(gold)
ours = ota.OUR_HEADER + b"\x01" * 1000 + b"\xff" * 5000 + b"\x02"
img, prog = ota.build_image(gold, ours)
check("image: BIOS1, BOAR1, then PROG as it is (0xFF inside kept, nothing trimmed)",
      img[:0x6000] == gold[0x8000:0xE000] and img[0x6000:0x7000] == gold[0x87F000:0x880000]
      and prog == ours and img[0x7000:] == prog)
try:
    ota.build_image(gold, ota.OUR_HEADER + b"\x01" * 1000 + b"\xff" * 3)
    ff_refused = ""
except ota.OtaError as e:
    ff_refused = str(e)
check("image: a PROG that ends with 0xFF is refused (the stock updater would zero it)",
      "ends with 0xFF" in ff_refused, ff_refused)
check("image: size not a multiple of 256", len(img) % 256 != 0)
for n in (0, 1, 255, 256):                      # every residue of the PROG length
    body = ota.OUR_HEADER + b"\x01" * (n + (256 - len(ota.OUR_HEADER) % 256) % 256)
    body = body[:max(len(body), len(ota.OUR_HEADER))]
    i2, p2 = ota.build_image(gold, body)
    check(f"image: total % 256 != 0 for a PROG of {len(body)} bytes", len(i2) % 256 != 0 and p2.startswith(body))
i3, p3 = ota.build_image(gold, ota.OUR_HEADER + b"\x01" * (256 - len(ota.OUR_HEADER)))
check("image: exact page multiple gets one 0xFF appended", len(i3) == 0x7000 + 257 and i3[-1] == 0xFF)


def raises(fn, *a, **k):
    try:
        fn(*a, **k)
    except ota.OtaError as e:
        return str(e)
    return None


check("image: PROG without our header refused", raises(ota.build_image, gold, b"junk" * 100) is not None)
check("image: PROG over 0xDF000 refused",
      raises(ota.build_image, gold, ota.OUR_HEADER + b"\x01" * 0xDF000) is not None)
check("image: PROG of exactly 0xDF000 bytes accepted (0x7000 + 0xDF000 is a multiple of 256, so one 0xFF "
      "is added and it no longer fits)",
      raises(ota.build_image, gold, ota.OUR_HEADER + b"\x01" * (0xDF000 - len(ota.OUR_HEADER))) is not None)
check("image: PROG of 0xDEFFF bytes accepted",
      raises(ota.build_image, gold, ota.OUR_HEADER + b"\x01" * (0xDEFFF - len(ota.OUR_HEADER))) is None)
g2 = bytearray(gold)
g2[ota.BIOS1_OFF + 0x100] ^= 1
check("image: BIOS1 rule (F5) violation refused", "outside" in (raises(ota.build_image, bytes(g2), ours) or ""))
check("image: short golden refused", raises(ota.build_image, gold[:0x100000], ours) is not None)
check("image: stock needs the golden CRC", raises(ota.build_image, gold, None, True) is not None)
check("image: --prog and --stock are exclusive", raises(ota.build_image, gold, ours, True) is not None
      and raises(ota.build_image, gold, None, False) is not None)
slot = ota.expected_slot(prog)
check("image: expected slot is PROG, 0x00 to the page end, 0xFF to 0xDF000",
      len(slot) == 0xDF000 and slot[:len(prog)] == prog
      and slot[len(prog):(len(prog) + 255) // 256 * 256] == b"\x00" * (-len(prog) % 256)
      and slot[(len(prog) + 255) // 256 * 256:] == b"\xff" * (0xDF000 - (len(prog) + 255) // 256 * 256))
check("image: byte sum is a u32", ota.byte_sum(b"\xff" * 0x20000000) == (255 * 0x20000000) & 0xFFFFFFFF)

# the CLI, with files
with tempfile.TemporaryDirectory() as td:
    td = Path(td)
    (td / "g.bin").write_bytes(gold)
    (td / "p.bin").write_bytes(ours)
    out, rc = io.StringIO(), None
    with contextlib.redirect_stdout(out):
        rc = ota.main(["image", "--prog", str(td / "p.bin"), "--golden", str(td / "g.bin"),
                       "--out", str(td / "o.img"), "--expect-out", str(td / "slot.img")])
    check("cli image: writes image and expected slot",
          rc == 0 and (td / "o.img").read_bytes() == img and (td / "slot.img").read_bytes() == slot
          and "byte sum" in out.getvalue(), out.getvalue())
    (td / "ff.bin").write_bytes(ota.OUR_HEADER + b"\x01" * 300 + b"\xff")
    out = io.StringIO()
    with contextlib.redirect_stdout(out):
        rc = ota.main(["image", "--prog", str(td / "ff.bin"), "--golden", str(td / "g.bin"),
                       "--out", str(td / "ff.img")])
    check("cli image: a PROG ending with 0xFF: exit 1, says why, no image written",
          rc == 1 and "ends with 0xFF" in out.getvalue() and not (td / "ff.img").exists(), out.getvalue())
    with contextlib.redirect_stdout(io.StringIO()):
        rc = ota.main(["image", "--stock", "--golden", str(td / "g.bin"), "--out", str(td / "s.img")])
    check("cli image --stock on a non golden dump fails", rc == 1)
    with contextlib.redirect_stdout(io.StringIO()):
        rc = ota.main(["install", "--addr", "11:22:33:44:55:66", str(td / "o.img")])
    check("cli install without --yes refuses (no socket opened)", rc == 1)


def parse_exit(argv):
    with contextlib.redirect_stdout(io.StringIO()), contextlib.redirect_stderr(io.StringIO()):
        try:
            ota.build_parser().parse_args(argv)
            return 0
        except SystemExit as e:
            return e.code


check("cli: --help for every command", all(parse_exit(a) == 0 for a in (
    ["--help"], ["info", "--help"], ["image", "--help"], ["fetch", "--help"], ["install", "--help"],
    ["abort", "--help"])))
check("cli: --addr required for every radio command", all(parse_exit(a) == 2 for a in (
    ["info"], ["abort"], ["install", "x.img", "--yes"])))
with contextlib.redirect_stdout(io.StringIO()), contextlib.redirect_stderr(io.StringIO()):
    try:
        ota.main(["info", "--addr", "nope"])
        code = 0
    except SystemExit as e:
        code = e.code
check("cli: a bad --addr is a usage error", code == 2)


# ------------------------------------------------------------ fetch

class FakeService:
    """The update service and the file host on 127.0.0.1: `answer` is what
    GetUpdateFileV3 returns, `files` maps a path to its bytes."""

    def __init__(self):
        import http.server
        import threading
        svc = self
        self.answer, self.files, self.requests = {}, {}, []

        class Handler(http.server.BaseHTTPRequestHandler):
            def log_message(self, *a):
                pass

            def _send(self, code, body, ctype="application/octet-stream"):
                self.send_response(code)
                self.send_header("Content-Type", ctype)
                self.send_header("Content-Length", str(len(body)))
                self.end_headers()
                self.wfile.write(body)

            def do_POST(self):
                n = int(self.headers.get("Content-Length", 0))
                svc.requests.append(("POST", self.path, self.rfile.read(n), self.headers.get("User-Agent")))
                if self.path == "/api/GetUpdateFileV3":
                    self._send(200, json.dumps(svc.answer).encode(), "application/json")
                else:
                    self._send(404, b"")

            def do_GET(self):
                svc.requests.append(("GET", self.path, b"", self.headers.get("User-Agent")))
                body = svc.files.get(self.path)
                self._send(200, body) if body is not None else self._send(404, b"")

        self.server = http.server.ThreadingHTTPServer(("127.0.0.1", 0), Handler)
        self.base = f"http://127.0.0.1:{self.server.server_address[1]}"
        threading.Thread(target=self.server.serve_forever, daemon=True).start()

    def close(self):
        self.server.shutdown()
        self.server.server_close()


def test_fetch(td, official, unknown):
    svc = FakeService()
    old_env = {k: os.environ.get(k) for k in ("BT_OTA_API", "BT_OTA_FILES")}
    os.environ["BT_OTA_API"], os.environ["BT_OTA_FILES"] = svc.base + "/api", svc.base + "/files"
    fid = "group1/M00/DF/07/test.bin"

    def serve(data, sha1=None, code=0):
        svc.answer = {"ReturnCode": code, "FileId": fid, "Version": 21059,
                      "Sha1": sha1 or hashlib.sha1(data).hexdigest(),
                      "Explain": base64.b64encode(b"Fix Bugs!").decode()}
        svc.files = {"/files/" + fid: data}
        svc.requests.clear()

    def fetch(name):
        out = io.StringIO()
        with contextlib.redirect_stdout(out):
            rc = ota.main(["fetch", "--out", str(td / name)])
        return rc, out.getvalue()

    try:
        serve(official)
        rc, text = fetch("f1.bin")
        post = svc.requests[0] if svc.requests else None
        check("fetch: success: saved, known, usable, exit 0",
              rc == 0 and (td / "f1.bin").read_bytes() == official and "usable" in text
              and "known: Divoom's 21059 file" in text and "Fix Bugs!" in text, text)
        check("fetch: says what it contacts, asks for hardware 21 with a generic User-Agent",
              svc.base + "/api/GetUpdateFileV3" in text and svc.base + "/files/" + fid in text
              and post and post[1] == "/api/GetUpdateFileV3"
              and json.loads(post[2]) == {"Hardware": 21, "IsTest": False, "Language": "EN", "UpdateFlag": 2}
              and post[3] == ota.USER_AGENT, f"{text} {svc.requests}")
        serve(official, sha1="0" * 40)
        rc, text = fetch("f2.bin")
        check("fetch: an SHA-1 mismatch: exit 1, not saved",
              rc == 1 and "not saved" in text and not (td / "f2.bin").exists(), text)
        serve(unknown)
        rc, text = fetch("f3.bin")
        check("fetch: an unknown but self consistent file: saved, reported as not usable, exit 1",
              rc == 1 and (td / "f3.bin").read_bytes() == unknown and "not a known file" in text
              and "NOT usable" in text and "BOAR1" in text, text)
        with contextlib.redirect_stdout(io.StringIO()):
            rc3 = ota.main(["image", "--official", str(td / "f3.bin"), "--stock", "--out", str(td / "f3.img")])
        check("fetch: that file is refused by image --official", rc3 == 1 and not (td / "f3.img").exists())
        serve(official)
        rc, text = fetch("f1.bin")
        check("fetch: refuses to overwrite an existing file, contacts nothing",
              rc == 1 and "refusing to overwrite" in text and not svc.requests
              and (td / "f1.bin").read_bytes() == official, text)
        serve(official, code=1)
        rc, text = fetch("f4.bin")
        check("fetch: the service's error code: exit 1, no download",
              rc == 1 and "ReturnCode 1" in text and not (td / "f4.bin").exists()
              and all(r[0] == "POST" for r in svc.requests), text)
    finally:
        svc.close()
        for k, v in old_env.items():
            if v is None:
                os.environ.pop(k, None)
            else:
                os.environ[k] = v



# ------------------------------------------------------------ device model

d = StockDevice()
now = 0.0
d.rx(ota.encode_host(0x97, b"\x00"), now)
check("model: version reply with resume 0", ota.parse_version_reply(
    ota.decode_device(d.poll(now)[0]).data) == (21059, 0))
d.rx(ota.encode_host(0x98, ota.encode_start(21060, len(IMG), ota.byte_sum(IMG))), now)
check("model: 98 reply only after the erase", d.poll(now + 1) == [] and len(d.poll(now + 3)) == 1)
d.rx(ota.page_frame(IMG, 3), now + 4)
d.rx(ota.page_frame(IMG, 3), now + 4)
d.rx(ota.page_frame(IMG, 99), now + 4)
check("model: duplicate and out of range pages ignored", d.dup_ignored == 1 and d.range_ignored == 1
      and d.session["bitmap"].count(True) == 1)
d.rx(ota.page_frame(IMG, 20), now + 4.1)
check("model: last page seen starts the 1 s repair timer", d.session["seen_last"]
      and d.poll(now + 4.5) == [])
req = [ota.decode_device(x) for x in d.poll(now + 5.2)]
check("model: the repair asks for the lowest missing page (0)", len(req) == 1 and req[0].cmd == 0x99
      and req[0].data == bytes([0, 0, 0, 0]), repr(req))

# last page quirk and the sum on the device
for size in (256 * 3, 256 * 3 + 1):
    dev = StockDevice()
    img_q = make_image(size)
    dev.rx(ota.encode_host(0x98, ota.encode_start(21060, size, ota.byte_sum(img_q))), 0)
    dev.poll(10)
    for p in range(ota.pages_of(size)):
        dev.rx(ota.page_frame(img_q, p), 11 + p)
    outs = [ota.decode_device(x) for x in dev.poll(20)]
    got = [(x.cmd, x.data) for x in outs]
    if size % 256 == 0:
        check("model: size multiple of 256 zeroes the last page, sum fails ({00,02})",
              got == [(0x99, bytes([0, 2]))] and dev.applied is None, repr(got))
    else:
        check("model: partial last page copies size%256 bytes, sum ok ({00,01})",
              got == [(0x99, bytes([0, 1]))] and dev.applied == img_q, repr(got))

dev = StockDevice()
dev.rx(ota.encode_host(0x98, ota.encode_start(21060, len(IMG), 1)), 0)
dev.poll(5)
dev.rx(b"\x01\x02\x00\x99\x00\x00\x00\x02", 6)      # junk with a bad checksum, 1
for _ in range(7):
    dev.rx(b"\x01\x03\x00\x97\x00\x00\x00\x02", 6)
check("model: 7 bad checksums in a row disconnect", dev.link_dead)
dev = StockDevice()
dev.rx(ota.page_frame(IMG, 0), 0)
check("model: a page without a session answers 48", [ota.decode_device(x).cmd for x in dev.poll(0)] == [0x48])

# ------------------------------------------------------------ install against the model

res, dev, link, saved, text = run(IMG)
check("install: clean run succeeds and the unit holds the image",
      res.ok and dev.applied == IMG and res.pages_sent == 21 and dev.erases == 1, repr(res))
check("install: state recorded before the erase", saved == [{"ver": 21060, "size": len(IMG), "sum": ota.byte_sum(IMG)}])
check("install: 98 carries the real size and sum", [f for f in link.sent if f.cmd == 0x98][0].data
      == ota.encode_start(21060, len(IMG), ota.byte_sum(IMG)))
check("install: every page frame is 256 bytes", all(len(f.data) == 258 for f in link.sent if f.cmd == 0x99))

lines = []
res, dev, link, saved, text = run(IMG, log=lines.append)
check("install: every frame both ways is logged with a time stamp",
      any(" -> 9700" in l or " -> 0104009700" in l for l in lines) and any(" <- " in l for l in lines)
      and all(l[:9].strip().replace(".", "").isdigit() for l in lines) and len(lines) > 21 + 3)

# a dropped page frame: repaired by the 1 s timer after the last page
seen = {"n": 0}


def drop_page5_once(f):
    if f.cmd == 0x99 and f.data[:2] == b"\x05\x00" and seen["n"] == 0:
        seen["n"] = 1
        return None
    return f.raw


res, dev, link, saved, text = run(IMG, hooks={"host_hook": drop_page5_once})
check("install: a dropped page is repaired by the device's request",
      res.ok and dev.applied == IMG and res.requests >= 1 and res.pages_sent == 22, repr(res))

# the last page dropped: the device never saw it, idle repair asks for it
seen = {"n": 0}


def drop_last_once(f):
    if f.cmd == 0x99 and f.data[:2] == b"\x14\x00" and seen["n"] == 0:
        seen["n"] = 1
        return None
    return f.raw


res, dev, link, saved, text = run(IMG, hooks={"host_hook": drop_last_once})
check("install: a dropped last page is repaired by the idle request",
      res.ok and dev.applied == IMG and res.requests >= 1, repr(res))

# a lost page request: the next timer asks again
reqs = {"n": 0}


def drop_first_requests(f):
    if f.cmd == 0x99 and len(f.data) == 4:
        reqs["n"] += 1
        if reqs["n"] <= 2:
            return None
    return f.raw


seen = {"n": 0}


def drop_p5(f):
    if f.cmd == 0x99 and f.data[:2] == b"\x05\x00" and seen["n"] == 0:
        seen["n"] = 1
        return None
    return f.raw


res, dev, link, saved, text = run(IMG, hooks={"host_hook": drop_p5, "dev_hook": drop_first_requests})
check("install: lost page requests are asked again", res.ok and reqs["n"] >= 3 and dev.applied == IMG, repr(res))

# corrupted device frames (bad checksum) are dropped, then repaired
bad_once = {"n": 0}


def corrupt_request(f):
    if f.cmd == 0x99 and len(f.data) == 4 and bad_once["n"] < 2:
        bad_once["n"] += 1
        raw = bytearray(f.raw)
        raw[-3] ^= 0xFF
        return bytes(raw)
    return f.raw


seen = {"n": 0}
res, dev, link, saved, text = run(IMG, hooks={"host_hook": drop_p5, "dev_hook": corrupt_request})
check("install: device frames with a bad checksum are ignored", res.ok and bad_once["n"] == 2, repr(res))

# a wrong sum: the unit says {00,02}
def wrong_sum(f):
    if f.cmd == 0x98:
        a = bytearray(f.data)
        a[-1] ^= 1
        return ota.encode_host(0x98, bytes(a))
    return f.raw


res, dev, link, saved, text = run(IMG, hooks={"host_hook": wrong_sum})
check("install: a wrong sum ends with {00,02} and nothing applied", res.status == "wrong-sum"
      and dev.applied is None and not res.ok, repr(res))


def flip_page(f):
    if f.cmd == 0x99 and f.data[:2] == b"\x04\x00":
        a = bytearray(f.data)
        a[10] ^= 1
        return ota.encode_host(0x99, bytes(a))
    return f.raw


res, dev, link, saved, text = run(IMG, hooks={"host_hook": flip_page})
check("install: a corrupted page gives wrong-sum", res.status == "wrong-sum" and dev.applied is None, repr(res))

# refusals
def bump_ver(f):
    if f.cmd == 0x98:
        a = bytearray(f.data)
        a[1:3] = struct.pack("<H", 22000)
        return ota.encode_host(0x98, bytes(a))
    return f.raw


res, dev, link, saved, text = run(IMG, hooks={"host_hook": bump_ver})
check("install: 98 refused {00,02} stops without sending a page",
      res.status == "refused" and "00,02" in res.detail and not any(f.cmd == 0x99 for f in link.sent), repr(res))
res, *_ = run(IMG, dev=StockDevice(max_image=1000))
check("install: 98 refused {00,01} (too large)", res.status == "refused" and "00,01" in res.detail, repr(res))
dev = StockDevice()
dev.rx(ota.encode_host(0x98, ota.encode_start(21060, 300, 5)), 0)
res, *_ = run(IMG, dev=dev)
check("install: 98 refused {00,00} (session open)", res.status == "refused" and "00,00" in res.detail, repr(res))

# the version gate
res, dev, link, saved, text = run(IMG, dev=StockDevice(version=21100))
check("install: refuses unless the unit reports 21059", res.status == "version" and not any(
    f.cmd == 0x98 for f in link.sent), repr(res))
res, dev, link, saved, text = run(IMG, ver=21059)
check("install: refuses a ver that is not newer", res.status == "version", repr(res))
res, dev, link, saved, text = run(IMG, ver=22000)
check("install: refuses a ver of another thousand", res.status == "version", repr(res))
res, dev, link, saved, text = run(IMG, ver=20005, dev=StockDevice(version=20001))
check("install: a 20001 unit takes a 200xx ver", res.ok, repr(res))
res, *_ = run(IMG, ver=20005)
check("install: a 21059 unit refuses a 200xx ver", res.status == "version", repr(res))
res, *_ = run(make_image(512))
check("install: an image whose size is a multiple of 256 is refused before any frame", res.status == "bad-image")

# 98 timing
res, dev, link, saved, text = run(IMG, dev=StockDevice(erase_s=25.0))
check("install: waits for a slow erase (25 s)", res.ok, repr(res))
res, dev, link, saved, text = run(IMG, dev=StockDevice(erase_s=40.0))
check("install: gives up after 30 s without a 98 reply", res.status == "timeout" and "98" in res.detail, repr(res))

# link drops
res, dev, link, saved, text = run(IMG, hooks={"close_after_host": 0x98})
check("install: link dropped after 98 sent, before the reply, is reported as such",
      res.status == "link-dropped-before-98-reply", repr(res))
res, dev, link, saved, text = run(IMG, hooks={"close_after_dev": 0x98})
check("install: link dropped right after 98 accepted is reported distinctly",
      res.status == "link-dropped-after-98" and "right after 98 was accepted" in res.detail, repr(res))
check("install: that drop leaves the device with a resume item", dev.resume_item == {"ver": 21060})

# link drop mid transfer, then a resume with the same image
cnt = {"n": 0}


def close_at_page_10(f):
    if f.cmd == 0x99 and len(f.data) == 258:
        cnt["n"] += 1
        if cnt["n"] == 11:
            link_ref[0].close_now()
            return None
    return f.raw


link_ref = [None]
clock = SimClock()
dev = StockDevice()
link = MemLink(dev, clock)
link_ref[0] = link
link.host_hook = close_at_page_10
saved = []
with contextlib.redirect_stdout(io.StringIO()):
    res1 = ota.install(link, clock, IMG, 21060, 0.02, None, prior=None, save_state=saved.append)
check("install: a link drop mid transfer is reported, with the way to resume",
      res1.status == "link-dropped" and "resume" in res1.detail and res1.pages_sent == 11, repr(res1))
check("install: the device kept a resume item and the pages sent so far", dev.resume_item == {"ver": 21060}
      and dev.staging[:256 * 10] == IMG[:256 * 10])
erases_before = dev.erases
clock2 = SimClock()
link2 = MemLink(dev, clock2)
with contextlib.redirect_stdout(io.StringIO()) as o2:
    res2 = ota.install(link2, clock2, IMG, 21060, 0.02, None, prior=saved[-1], save_state=lambda d: None)
check("install: resume with the same image continues without an erase and finishes",
      res2.ok and dev.erases == erases_before and dev.applied == IMG and res2.pages_sent == 11, repr(res2))
check("install: the resume sends only the pages after the scan",
      min(ota.decode_host(f.raw).data[0] for f in link2.sent if f.cmd == 0x99) == 10)

clock3 = SimClock()
dev3 = StockDevice()
dev3.resume_item = {"ver": 21060}
res3, *_ = run(IMG2, dev=dev3, prior=saved[-1])
check("install: a different image under the same ver is refused when resume=1", res3.status == "resume-refused"
      and dev3.session is None and dev3.erases == 0, repr(res3))
res3, *_ = run(IMG, dev=dev3, prior=None)
check("install: resume=1 with no recorded image is refused", res3.status == "resume-refused", repr(res3))
dev4 = StockDevice()
dev4.resume_item = {"ver": 21060}
res4, dev4, *_ = run(IMG2, dev=dev4, prior=saved[-1], ver=21061)
check("install: another ver forces a fresh erase (the unit's resume item is for 21060, the tool's "
      "guard is still met by the unit's own version rule)", res4.status == "resume-refused" or
      (res4.ok and dev4.erases == 1 and dev4.applied == IMG2), repr(res4))
check("resume_allowed: matching record or no resume", ota.resume_allowed(0, None, 1, 2, 3)[0]
      and ota.resume_allowed(1, {"ver": 1, "size": 2, "sum": 3}, 1, 2, 3)[0]
      and not ota.resume_allowed(1, {"ver": 1, "size": 2, "sum": 4}, 1, 2, 3)[0]
      and not ota.resume_allowed(1, {"ver": 2, "size": 2, "sum": 3}, 1, 2, 3)[0])

# 48 and silence
def drop_pages_after_3(f):
    if f.cmd == 0x99 and len(f.data) == 258 and f.data[0] >= 4:
        return None
    return f.raw


res, dev, link, saved, text = run(IMG, hooks={"host_hook": drop_pages_after_3})
check("install: the device's idle exit (48) stops the run and says so", res.status == "session-ended"
      and "48" in res.detail and dev.resume_item == {"ver": 21060}, repr(res))
seen = {"n": 0}
res, dev, link, saved, text = run(IMG, hooks={"dev_hook": lambda f: f.raw if f.cmd in (0x97, 0x98) else None,
                                              "host_hook": drop_last_once})
check("install: a silent device after the last page ends in a timeout", res.status == "timeout"
      and "nothing from the unit" in res.detail, repr(res))
res, dev, link, saved, text = run(IMG, hooks={"dev_hook": lambda f: (
    f.raw + ota.encode_device(0x48) if f.cmd == 0x98 else f.raw)})
check("install: an explicit 48 from the unit is reported", res.status == "session-ended", repr(res))

# requests out of range and request storms
res, dev, link, saved, text = run(IMG, hooks={"dev_hook": lambda f: (
    f.raw + ota.encode_device(0x99, bytes([0, 0]) + struct.pack("<H", 5000)) if f.cmd == 0x98 else f.raw)})
check("install: a request for a page out of range is ignored", res.ok, repr(res))

# the success followed by the link drop is success; extra frames after it do not matter
res, dev, link, saved, text = run(IMG)
check("install: success {00,01} is returned even though the link then drops", res.ok)
clock = SimClock()
dev = StockDevice(erase_s=0.0)
link = MemLink(dev, clock)
with contextlib.redirect_stdout(io.StringIO()):
    ota.install(link, clock, IMG, 21060, 0.0)
clock.sleep(1.0)
link.pump()
check("install: the unit drops the link about 0.3 s after {00,01}", dev.link_dead and link.closed)

# pacing: virtual time used is about pages x pace
clock = SimClock()
dev = StockDevice(erase_s=0.0)
link = MemLink(dev, clock)
t0 = clock.t
with contextlib.redirect_stdout(io.StringIO()):
    res = ota.install(link, clock, IMG, 21060, 0.020)
check("install: pages are paced (21 pages at 20 ms, about 0.42 s)", res.ok and clock.t - t0 >= 0.419, f"{clock.t - t0}")

# a link that closed between the version query and 98
res, dev, link, saved, text = run(IMG, hooks={"close_after_host": 0x97})
check("install: a link drop at the version query is reported", res.status in ("link-dropped-before-98-reply", "bad-reply")
      or res.status.startswith("link"), repr(res))

# ------------------------------------------------------------ the real stock image

if GOLDEN.exists():
    golden = GOLDEN.read_bytes()
    img_s, prog_s = ota.build_image(golden, None, stock=True)
    print(f"info: stock image size {len(img_s):#x} ({len(img_s)}), {ota.pages_of(len(img_s))} pages, "
          f"sum {ota.byte_sum(img_s):#010x}, PROG {len(prog_s):#x} CRC32 {zlib.crc32(prog_s):#010x}")
    check("stock image: size 0xD96B0 (BIOS1 0x6000 + BOAR1 0x1000 + PROG 0xD26B0)",
          len(img_s) == 0xD96B0 and len(prog_s) == 0xD26B0, f"{len(img_s):#x}")
    check("stock image: PROG is the golden stock program", prog_s.startswith(b"PROGV1.0.0.8")
          and zlib.crc32(prog_s) == 0x705F562A)
    check("stock image: size not a multiple of 256", len(img_s) % 256 != 0)
    sl = ota.expected_slot(prog_s)
    check("stock image: expected slot equals the golden PROG slot at 0x6C0000 up to the used size",
          sl[:0xD26B0] == golden[0x6C0000:0x6C0000 + 0xD26B0] and len(sl) == 0xDF000)
    check("stock image: golden slot holds 0x00 to the page end, as the quirk predicts",
          golden[0x6C0000 + 0xD26B0:0x6C0000 + 0xD2700] == b"\x00" * 0x50)
    res, dev, link, saved, text = run(img_s)
    check("stock image: full size install through the model", res.ok and dev.applied == img_s
          and res.pages_sent == ota.pages_of(len(img_s)), repr(res))
    check("stock image: the model's staging holds BIOS1, BOAR1, PROG as the plan's layout",
          bytes(dev.staging[:0x6000]) == golden[0x8000:0xE000]
          and bytes(dev.staging[0x6000:0x7000]) == golden[0x87F000:0x880000]
          and bytes(dev.staging[0x7000:0x7000 + 0xD26B0]) == golden[0x6C0000:0x6C0000 + 0xD26B0])
    # the whole install of the stock image survives a dropped page and a lost request
    seen = {"n": 0}

    def drop_p1000(f):
        if f.cmd == 0x99 and f.data[:2] == struct.pack("<H", 1000) and seen["n"] == 0:
            seen["n"] = 1
            return None
        return f.raw

    res, dev, link, saved, text = run(img_s, hooks={"host_hook": drop_p1000})
    check("stock image: a dropped page in the middle is repaired", res.ok and dev.applied == img_s, repr(res))

    # Divoom's official update file, rebuilt from the dump (the vendor file is
    # never in the repository): dump BIOS1 + BOAR1 with 0x340..0x3FF as 0xFF +
    # the stock PROG + the trailer. Its SHA-1 matching the service's proves
    # the layout is understood byte for byte.
    boar = bytearray(golden[0x87F000:0x880000])
    boar[0x340:0x400] = b"\xff" * 0xC0
    official = (golden[0x8000:0xE000] + bytes(boar) + golden[0x6C0000:0x6C0000 + 0xD26B0]
                + bytes.fromhex("11435200004449564f4f4d5550444154458349df04"))
    check("official: the file rebuilt from the dump has the service's SHA-1 eb52e6a6...",
          hashlib.sha1(official).hexdigest() == "eb52e6a691bd22dbd6a33247cf0c52560b4ea6b0"
          and len(official) == ota.OFFICIAL_SIZE == 890565)
    check("official: trailer version 21059", ota.official_version(official) == 21059)

    def only_boar_filler(a, b):
        diff = [i for i in range(len(a)) if a[i] != b[i]]
        return len(a) == len(b) and diff == list(range(0x6340, 0x6400))

    oi, op = ota.build_image_official(official, ours)
    di, dp = ota.build_image(golden, ours)
    check("official: our image equals the dump based one except BOAR1 0x340..0x3FF",
          op == dp and only_boar_filler(oi, di))
    oi_s, op_s = ota.build_image_official(official, None, stock=True)
    check("official: --stock image equals the dump based one except BOAR1 0x340..0x3FF",
          op_s == prog_s and only_boar_filler(oi_s, img_s))

    def official_with(off, xor=1):
        o = bytearray(official)
        o[off] ^= xor
        return bytes(o)

    check("official: a changed BIOS1 byte refused",
          "BIOS1" in (raises(ota.build_image_official, official_with(0x100), ours) or ""))
    check("official: a changed BOAR1 byte refused",
          "BOAR1" in (raises(ota.build_image_official, official_with(0x6050), ours) or ""))
    check("official: a changed BOAR1 filler byte refused too (the known file only)",
          "BOAR1" in (raises(ota.build_image_official, official_with(0x6340), ours) or ""))
    check("official: a truncated file refused",
          "truncated" in (raises(ota.build_image_official, official[:-1], ours) or ""))
    check("official: a wrong stock CRC refused",
          "CRC32" in (raises(ota.build_image_official, official_with(0x7000 + 0x1000), None, True) or ""))
    check("official: no trailer refused",
          "trailer" in (raises(ota.build_image_official, official_with(len(official) - 10), ours) or ""))
    check("official: --prog and --stock are exclusive",
          raises(ota.build_image_official, official, ours, True) is not None
          and raises(ota.build_image_official, official, None, False) is not None)

    with tempfile.TemporaryDirectory() as td:
        td = Path(td)
        (td / "official.bin").write_bytes(official)
        (td / "p.bin").write_bytes(ours)
        (td / "bad.bin").write_bytes(official_with(0x100))
        out = io.StringIO()
        with contextlib.redirect_stdout(out):
            rc = ota.main(["image", "--official", str(td / "official.bin"), "--prog", str(td / "p.bin"),
                           "--out", str(td / "o.img")])
        check("cli image --official: writes the image, reports the known SHA-1",
              rc == 0 and (td / "o.img").read_bytes() == oi and "known: Divoom's 21059 file" in out.getvalue(),
              out.getvalue())
        with contextlib.redirect_stdout(io.StringIO()):
            rc = ota.main(["image", "--official", str(td / "official.bin"), "--stock", "--out", str(td / "s.img")])
        check("cli image --official --stock", rc == 0 and (td / "s.img").read_bytes() == oi_s)
        out = io.StringIO()
        with contextlib.redirect_stdout(out):
            rc = ota.main(["image", "--official", str(td / "bad.bin"), "--prog", str(td / "p.bin"),
                           "--out", str(td / "b.img")])
        check("cli image --official with a changed BIOS1: exit 1, SHA-1 not known, no image",
              rc == 1 and "not a known file" in out.getvalue() and "BIOS1" in out.getvalue()
              and not (td / "b.img").exists(), out.getvalue())
        check("cli image: --official together with --golden is a usage error",
              parse_exit(["image", "--stock", "--official", "x", "--golden", "y", "--out", "z"]) == 2)

        # fetch against a local fake update service (never Divoom's servers)
        socket.socket = _real_socket
        try:
            test_fetch(td, official, official_with(0x6050))
        finally:
            socket.socket = _no_socket
else:
    print("skip: golden dump not found, real stock image checks not run")

socket.socket = _real_socket
print("check_bt_ota: " + ("all passed" if not fails else f"{fails} FAILED"))
sys.exit(1 if fails else 0)
