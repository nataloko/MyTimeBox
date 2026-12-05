#!/usr/bin/env -S uv run --script
# /// script
# requires-python = ">=3.9"
# dependencies = []
# ///
"""Test of the Bluetooth stage 1 and 2 commands of tools/tbx.py without
hardware. A small fake unit (a thread on a pseudo terminal) answers exactly
as analysis/bt/06-stage1-plan.md section 4 and analysis/bt/07-stage2-plan.md
section 4 say; tbx.py runs against it.

Scenarios: bt init (rc=1, rc=0 with a step, already on), bt off, bt stats,
bt cmd by name and raw (events before @@BTCMD, decoded), status=none,
rc=0c refused (with and without the Command Complete 0c), a busy reply
then success, @@ERR bt off, a command too long refused before sending,
bt probe with --out, bt preset, btdump with gated values.
Stage 2: bt on (ok, failed step, already on), status (links, non-zero
statuses, a name with a space, a garbled first reply), pair, forget (also
refused with a link up), disconnect, newaddr (also refused with the radio
on), trace, off with links, raw commands refused while the host runs
(irqmask and probe --stage2 left with BBLib2 at plan 20 M8.4).
Stage 5: bt status with the avrcp fields, bt avrcp play|pause|next|prev
(queued, AVRCP down, a bad word), the @@AVRCP line of audio; D7: bt status
with recon=, bt reconnect (started, no stored phone, not now).
Plan 13 step 13.0: bt le (no LE link, a link up, not encrypted).

Usage: check_tbx_bt.py
Exit code 0 when everything passes.
"""
import os
import re
import subprocess
import sys
import threading
import time
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
TBX = ROOT / "tools" / "tbx.py"
ZERO_ENC = "2e2b34ca59fa4c883b2c8aefd44be966"

failures = 0


def check(cond, msg):
    global failures
    print(("ok   " if cond else "FAIL ") + msg, flush=True)
    if not cond:
        failures += 1


class Unit(threading.Thread):
    """Fake unit. State: on, reset_done; `busy` replies left; `mode` tweaks."""

    def __init__(self):
        super().__init__(daemon=True)
        self.master, self.slave = os.openpty()
        self.name = os.ttyname(self.slave)
        self.on = False
        self.reset_done = False
        self.busy = 0
        self.peek_calls = 0
        self.silent_ops = set()
        self.refuse_ops = set()
        self.init_fail = False
        self.host = False
        self.on_fail = False
        self.links = []          # (handle, type, peer, role, enc)
        self.keys = [1, 0]
        self.nz = [(0x041C, 0x02), (0x2016, 0x01)]
        self.garble = 0
        self.erase_ok = 4
        self.connect_rc = "00"
        self.addr = "02:00:00:0a:f3:77"
        self.seen = []
        self.stop = False
        self.pll, self.cpu, self.xip, self.boot = 0x08088016, 120, 15, 120
        self.clock_err = False
        self.clock_garble = None
        self.clock_radio = False
        self.switched = False
        self.a2dp = None
        self.avrcp = None        # (state, vol), stage 5
        self.recon = None        # stage 5 D7: off|paging|search|done|failed
        self.upd = None          # plan 11: off|link|writing
        self.uhost = None        # plan 11 R8: an address or none
        self.recon_rc = "00"
        self.le = None           # plan 13: the @@BTLE line (None: no link)

    def send(self, *lines):
        for l in lines:
            os.write(self.master, (l + "\r\n").encode())

    @staticmethod
    def cc(op, ret, slots=1):
        body = bytes([slots, op & 255, op >> 8]) + ret
        return "@@BTEV " + (bytes([0x0E, len(body)]) + body).hex()

    def ret_for(self, op, params):
        if op == 0x1009:
            return bytes([0]) + bytes.fromhex("77f30a000002")
        if op == 0x1005:
            return bytes([0]) + (0x180).to_bytes(2, "little") + bytes([0x78]) + \
                (8).to_bytes(2, "little") + (6).to_bytes(2, "little")
        if op == 0x1001:
            return bytes([0, 9]) + (0x01F8).to_bytes(2, "little") + bytes([9]) + \
                (0x0D).to_bytes(2, "little") + (5).to_bytes(2, "little")
        if op == 0x1003:
            return bytes([0]) + bytes.fromhex("3fee0dfac81d1b81")
        if op == 0x1004:
            return bytes([0, params[0], 2]) + bytes.fromhex("0700000000000000")
        if op == 0x1002:
            return bytes([0]) + bytes(64)
        if op == 0x2017:
            return bytes([0]) + bytes.fromhex(ZERO_ENC)
        if op == 0x2018:
            return bytes([0]) + bytes(range(8))
        if op == 0x2002:
            return bytes([0]) + (0x1b).to_bytes(2, "little") + bytes([3])
        if op in (0x2003, 0x201C):
            return bytes([0]) + bytes(8)
        if op == 0x200A:
            return bytes([0x0C])
        return bytes([0])

    def peek(self, args):
        """BT PEEK as the firmware answers it: the pattern address ^ 0x5A5A0000 (0 at 0x4F0000),
        skip for the interrupt status block, the command register and (without FORCE) the RF
        registers from 0x4F2060, abort at 0x4F1234."""
        addr, n, extra = int(args[0], 16), int(args[1]), args[2:]
        w, force = (4 if extra[:1] == ["W"] else 2), extra[-1:] == ["FORCE"]
        areas = [(0x4F0000, 0x4F1000), (0x4F1000, 0x4F1C00), (0x4F2000, 0x4F2400)]
        if (extra not in ([], ["W"], ["FORCE"], ["W", "FORCE"]) or not 2 <= n <= 512 or addr % w or n % w or
                not any(lo <= addr and addr + n <= hi for lo, hi in areas)):
            self.send("@@ERR args BT")
            return
        if not self.on:
            self.send("@@ERR bt off")
            return
        self.peek_calls += 1
        aborts = skips = 0
        for a in range(addr, addr + n, 16):
            vals = []
            for u in range(a, min(a + 16, addr + n), w):
                if ((u < 0x4F0180 and u + w > 0x4F0140) or (u < 0x4F08A4 and u + w > 0x4F08A0) or
                        (not force and u < 0x4F2400 and u + w > 0x4F2060)):
                    vals.append("-" * (w * 2))
                    skips += 1
                elif 0x4F1234 <= u < 0x4F1238:
                    vals.append("abrt" * (w // 2))
                    aborts += 1
                else:
                    word = 0 if u & ~3 == 0x4F0000 else (u & ~3) ^ 0x5A5A0000
                    v = (word >> ((u & 2) * 8)) & 0xFFFF if w == 2 else word
                    vals.append(f"{v:0{w * 2}x}")
            self.send(f"@@BTPEEK {a:06x} " + " ".join(vals))
        self.send(f"@@BTPEEKEND addr={addr:x} n={n} w={w} clk={0x100000 + 1000 * self.peek_calls:x} "
                  f"us={5000000 + 100000 * self.peek_calls} aborts={aborts} skips={skips}")

    def clock_line(self):
        return (f"@@CLOCK pll={self.pll:08x} flash=00000c01 u0=1250 u2=625 cpu={self.cpu} "
                f"xip={self.xip} tick=1000 boot={self.boot}")

    def clock(self, args):
        if args[:1] == ["BOOT"]:
            if args[1] == "240" and not self.switched:
                self.send("@@ERR clock boot")
                return
            self.boot = int(args[1])
            self.send(f"@@CLOCK boot={self.boot}")
        elif args:
            if self.clock_err:
                self.send("@@ERR clock" + (" 120" if args[0] == "120" else ""))
                return
            if self.clock_radio and args[0] == "240":
                self.send("@@ERR clock radio")
                return
            self.switched = self.switched or args[0] == "240"
            self.pll, self.cpu, self.xip = (0x10168A9E, 240, 31) if args[0] == "240" \
                else (0x08088016, 120, 15)
            if self.clock_garble == "junk":
                self.send("@@CLO\x01\x02ck pl?=zz")
            elif self.clock_garble == "none":
                pass
            else:
                self.send(self.clock_line())
        else:
            self.send(self.clock_line())

    def handle(self, line):
        self.seen.append(line)
        w = line.split()
        if w[:2] == ["@@TBX", "CLOCK"]:
            self.clock(w[2:])
            return
        if w[:2] == ["@@TBX", "AUDIO"]:
            self.send("@@MP3 src=none frames=0 errors=0 resyncs=0 lead=0 samples=0 cold=0 avg=0 "
                      "max=0 readmax=0 end=none",
                      "@@A2DP a2dp=streaming rate=44100 bitpool=53 sink=playing streams=2 "
                      "packets=900 lost=0 bad=0 frag=0 badin=0 overruns=0 dropped=0 underruns=0 "
                      "level=70000 qmin=52000 qmax=91000 ppm=12 ppmmin=-3 ppmmax=20 inserts=1 "
                      "drops=4 dec=310 dmagap=3100 delay=1164 nosink=0 refused=0",
                      "@@AVRCP avrcp=up vol=76 conns=1 sets=12 guard=1 echo=2 keys=3 notes=3 "
                      "kicks=1 queries=0 ptsent=2 ptok=1 ptfail=0 pttime=1 play=playing",
                      "@@AUDIO state=play src=bt rate=44100 setsr=44100 ch=2 vol=60 gain=500 "
                      "amp=1 pa=17 variant=0 dac=1 blocks=4000 underruns=0 queued=16 irqs=4000 "
                      "other=0 polled=0 starts=1 stalls=0 errors=0 slot=0 keyclick=0")
            return
        if w[:2] != ["@@TBX", "BT"] and w[:2] != ["@@TBX", "BTDUMP"]:
            self.send("@@ERR unknown")
            return
        if w[1] == "BTDUMP":
            names = ["chip_id", "clk_gate2", "ana_bus", "ana_c8", "pmu_cc", "ana_reg_f",
                     "irq_mask", "irq_status", "bb_0000", "bb_clock", "rf_00", "rf_10",
                     "rf_14", "rf_3c"]
            addr = [0x400000 + 4 * i for i in range(14)]
            gated = 0
            for i, n in enumerate(names):
                if i >= 8 and not self.on:
                    v = "gated"
                    gated += 1
                else:
                    v = "5a1a0010"
                self.send(f"@@BTREG {n} {addr[i]:08x} {v}")
            self.send(f"@@BTDUMP regs=14 aborts=0 gated={gated} "
                      f"radio={'on' if self.on else 'off'} image=ok")
            return
        if w[2] == "PEEK":
            self.peek(w[3:])
            return
        sub = w[2]
        if self.garble and sub in ("STATUS", "PAIR", "ON"):
            self.garble -= 1
            self.send("@@ERR args")
            return
        if self.host and sub in ("CMD", "PRESET", "INIT"):
            self.send("@@ERR bt host")
            return
        if sub == "ON":
            if self.on:
                self.send("@@ERR bt on")
            elif self.on_fail:
                self.send("@@BT on rc=0 step=host")
            else:
                self.on = self.host = True
                self.reset_done = False
                self.send("@@BT on rc=1 ms=1432 hw=612 host=820 heap=2048/9216")
        elif sub == "STATUS":
            self.send(f"@@BTSTATUS state={'on' if self.on else 'off'} addr={self.addr} "
                      f"le=c2:11:22:33:44:55 name=Time Box dev disc={int(not any(self.keys))} "
                      f"pair=0 links={len(self.links)} keys={self.keys[0]}/{self.keys[1]} "
                      f"bank=1 used=96 erases=3 erasel=1 shim=2 nz={len(self.nz)} nocp=17 "
                      "acltx=40 aclrx=52 "
                      + (f"a2dp={self.a2dp[0]} rate={self.a2dp[1]} bitpool={self.a2dp[2]} "
                         if self.a2dp else "")
                      + (f"avrcp={self.avrcp[0]} vol={self.avrcp[1]} " if self.avrcp else "")
                      + (f"recon={self.recon} " if self.recon else "")
                      + "heap=2048/9216 ring=7/64 drops=0"
                      + (f" upd={self.upd}" if self.upd else "")
                      + (f" uhost={self.uhost}" if self.uhost else ""))
            for h, t, peer, role, enc in self.links:
                self.send(f"@@BTLINK handle={h:04x} type={t} peer={peer} role={role} enc={enc}")
            for op, st in self.nz:
                self.send(f"@@BTNZ op={op:04x} status={st:02x}")
        elif sub == "PAIR":
            self.send(f"@@BT pair s={w[3] if len(w) > 3 else 120}")
        elif sub == "FORGET":
            if self.links:
                self.send("@@ERR bt link")
            else:
                self.send(f"@@BT forget keys={self.keys[0]}/{self.keys[1]}")
                self.keys = [0, 0]
        elif sub == "DISCONNECT":
            self.send(f"@@BT disconnect n={len(self.links)}")
            self.links = []
        elif sub == "NEWADDR":
            if self.on:
                self.send("@@ERR bt on")
            else:
                self.send(f"@@BT newaddr addr=02:00:00:10:00:01 le=c2:00:00:00:00:02 "
                          f"keys={self.keys[0]}/{self.keys[1]}")
                self.keys = [0, 0]
        elif sub == "ERASEKEYS":
            if self.on:
                self.send("@@ERR bt on")
            else:
                self.keys = [0, 0]
                self.send(f"@@BT erasekeys ok={self.erase_ok}")
        elif sub == "CONNECT":
            if not self.host:
                self.send("@@ERR bt off")
            elif any(t == "classic" for _, t, *_ in self.links):
                self.send("@@ERR bt link")
            elif len(w) < 4 and not self.keys[0]:
                self.send("@@ERR bt nokey")
            else:
                peer = w[3].lower() if len(w) > 3 else "02:00:00:05:d3:5e"
                if self.connect_rc == "00":
                    self.links.append((0x2a, "classic", peer, "central", 1))
                self.send(f"@@BT connect rc={self.connect_rc} peer={peer} "
                          f"enc={1 if self.connect_rc == '00' else 0} ms=840")
        elif sub == "RECONNECT":
            self.send(f"@@BT reconnect rc={self.recon_rc}")
            if self.recon_rc == "00":
                self.recon = "paging"
        elif sub == "TRACE":
            self.send(f"@@BT trace {w[3].lower()}")
        elif sub == "LE":
            self.send(self.le or "@@BTLE link=none handle=none peer=none ptype=none enc=0 bonded=0 keysize=0 "
                      "mtu=0 interval=0 latency=0 timeout=0 dlen=none sub=0 adv=on bts=6432/6432/9500 "
                      "heap=10640 classic=1 a2dp=streaming pairs=0 reenc=0 notes=0 drops=0")
        elif sub == "AVRCP":
            if len(w) != 4 or w[3] not in ("PLAY", "PAUSE", "NEXT", "PREV"):
                self.send("@@ERR args BT")
            else:
                up = self.avrcp and self.avrcp[0] == "up"
                self.send(f"@@BT avrcp {w[3].lower()} rc={'00' if up else '0c'}")
        elif sub == "INIT":
            if self.on:
                self.send("@@ERR bt on")
            elif self.init_fail:
                self.send("@@BT init rc=0 ms=212 step=pulse")
            else:
                self.on = True
                self.reset_done = False
                self.send("@@BT init rc=1 ms=187 trim=0055 c8=2f87424c anaf=0001->0003 "
                          "heap=31000 ver=BBLib2-test")
        elif sub == "OFF":
            if not self.on:
                self.send("@@ERR bt off")
            else:
                n = len(self.links)
                self.on = self.host = False
                self.links = []
                self.send(f"@@BT off ms=12 links={n}")
        elif sub == "STATS":
            self.send(f"@@BTSTATS on={int(self.on)} irq=40 irqmax=210 proc=900 procmax=480 "
                      "ring=0/512 ringdrops=0 cb0=3 cb2=41 "
                      "cb11=80 irqstk=300/876 pending=0")
        elif sub == "CMD":
            if not self.on:
                self.send("@@ERR bt off")
                return
            if self.busy > 0:
                self.busy -= 1
                self.send("@@ERR bt busy")
                return
            try:
                b = bytes.fromhex(w[3])
            except (IndexError, ValueError):
                self.send("@@ERR args")
                return
            if len(b) < 3 or len(b) != 3 + b[2] or len(b) > 41:
                self.send("@@ERR args")
                return
            op = b[0] | b[1] << 8
            self.send(*self.run_cmd(op, b[3:]))
        elif sub == "PRESET":
            if not self.on:
                self.send("@@ERR bt off")
                return
            name = w[3].lower()
            ops = {"discoverable": [0x0C13, 0x0C24, 0x0C56, 0x0C45, 0x0C1A],
                   "adv": [0x0C01, 0x0C6D, 0x2005, 0x2006, 0x2008, 0x200A]}[name]
            ok = fail = 0
            for op in ops:
                bad = op == 0x2008
                self.send(self.cc(op, bytes([0x12 if bad else 0])),
                          f"@@BTPRESET {name} op={op:04x} rc=00 status={'12' if bad else '00'}")
                ok, fail = (ok, fail + 1) if bad else (ok + 1, fail)
            self.send(f"@@BTPRESET {name} done ok={ok} fail={fail}")

    def run_cmd(self, op, params):
        if op in self.refuse_ops:
            return [f"@@BTCMD op={op:04x} rc=0c status=none ms=0 events=0"]
        if op != 0x0C03 and not self.reset_done:
            return [self.cc(op, bytes([0x0C])),
                    f"@@BTCMD op={op:04x} rc=0c status=none ms=0 events=1"]
        if op in S2_UNKNOWN:
            return [self.cc(op, bytes([1])), f"@@BTCMD op={op:04x} rc=00 status=01 ms=3 events=1"]
        if op == 0x0C14:
            ret = bytes([0]) + b"Time Box dev".ljust(248, b"\0")
            return [self.cc(op, ret), f"@@BTCMD op={op:04x} rc=00 status=00 ms=3 events=1"]
        if op == 0x041C:      # Command Status 02, unknown connection
            return ["@@BTEV 0f040201" "1c04", f"@@BTCMD op={op:04x} rc=00 status=02 ms=3 events=1"]
        if op == 0x1408:
            return [self.cc(op, bytes([2, 0xFF, 0x0E]), slots=2),
                    f"@@BTCMD op={op:04x} rc=00 status=02 ms=3 events=1"]
        if op == 0x2016:
            return [f"@@BTCMD op={op:04x} rc=00 status=none ms=1000 events=0"]
        if op in self.silent_ops:
            time.sleep(0.3)
            return [f"@@BTCMD op={op:04x} rc=00 status=none ms=1000 events=0"]
        if op == 0x0C03:
            self.reset_done = True
        if op == 0x0C1A:
            return ["@@BTEV 3e020100", self.cc(op, bytes([0])),
                    f"@@BTCMD op={op:04x} rc=00 status=00 ms=4 events=2"]
        ret = self.ret_for(op, params)
        return [self.cc(op, ret), f"@@BTCMD op={op:04x} rc=00 status={ret[0]:02x} ms=5 events=1"]

    def run(self):
        buf = b""
        while not self.stop:
            try:
                d = os.read(self.master, 256)
            except OSError:
                time.sleep(0.01)
                continue
            buf += d
            while b"\n" in buf:
                ln, _, buf = buf.partition(b"\n")
                self.handle(ln.decode("ascii", "replace").strip())


# commands the fake does not know (from the stage 2 probe list): they answer 01
S2_UNKNOWN = {0x0C2F, 0x0C5B, 0x0C63, 0x0C7A, 0x2024, 0x202F, 0x202D, 0x2031, 0x2060, 0x2074,
              0x0C84}


def tbx(unit, *args, timeout=120):
    r = subprocess.run([sys.executable, "-I", str(TBX), "--port", unit.name, *args],
                       capture_output=True, text=True, timeout=timeout)
    out = r.stdout + r.stderr
    for line in out.splitlines():
        print("     | " + line)
    return r.returncode, out


def stage2():
    u = Unit()
    u.start()
    print("== stage 2: on")
    u.on_fail = True
    rc, out = tbx(u, "bt", "on")
    check(rc == 1 and "FAILED at step host" in out and u.seen[-1] == "@@TBX BT ON" and not u.on,
          "on rc=0: FAILED with the step, exit 1")
    u.on_fail = False
    u.garble = 1
    n = len(u.seen)
    rc, out = tbx(u, "bt", "on")
    check(rc == 0 and "ok in 1432 ms (radio 612 ms, host 820 ms)" in out and
          "heap BB 2048 bytes, host 9216 bytes" in out and len(u.seen) - n == 2,
          "on: garbled first reply is sent again, then ok")
    rc, out = tbx(u, "bt", "on")
    check(rc == 1 and "already on" in out and "@@ERR bt on" in out, "on when on: message, exit 1")
    rc, out = tbx(u, "bt", "cmd", "reset")
    check(rc == 1 and "@@ERR bt host" in out, "raw command with the host running: @@ERR bt host")

    print("== stage 2: status")
    u.garble = 1
    n = len(u.seen)
    rc, out = tbx(u, "bt", "status")
    check(rc == 0 and len(u.seen) - n == 2 and u.seen[-1] == "@@TBX BT STATUS",
          "status: garbled first reply, sent again")
    for want in ("state on", "address 02:00:00:0a:f3:77, LE address c2:11:22:33:44:55",
                 "name 'Time Box dev'", "discoverable no, pairing closed", "links: 0",
                 "keys: classic 1, LE 0",
                 "key region: bank 1, 96 bytes used, 3 erases (1 with a link up)",
                 "shim answers 2; non-zero statuses 2",
                 "read_remote_ext_features 0x041c: status 02 (unknown connection identifier)",
                 "opcode 0x2016: status 01 (unknown command)".replace("opcode", "le_read_remote_features"),
                 "Number_Of_Completed_Packets events 17; ACL packets sent 40, received 52",
                 "heap peaks: controller 2048 bytes, host 9216 bytes",
                 "event ring: peak 7 of 64, 0 drops"):
        check(want in out, f"status shows: {want}")
    u.links = [(0x0001, "classic", "aa:bb:cc:dd:ee:01", "peripheral", 1),
               (0x0040, "le", "11:22:33:44:55:66", "peripheral", 0)]
    u.keys = [1, 1]
    rc, out = tbx(u, "bt", "status")
    check(rc == 0 and "links: 2" in out and
          "handle 0x0001, classic, peer aa:bb:cc:dd:ee:01, peripheral, encrypted yes" in out and
          "handle 0x0040, le, peer 11:22:33:44:55:66, peripheral, encrypted no" in out and
          "keys: classic 1, LE 1" in out and "non-zero statuses 2" in out,
          "status with two links")

    print("== stage 2: pair, trace")
    rc, out = tbx(u, "bt", "pair")
    check(rc == 0 and u.seen[-1] == "@@TBX BT PAIR" and "pairing open for 120 s" in out,
          "pair default")
    u.garble = 1
    rc, out = tbx(u, "bt", "pair", "30")
    check(rc == 0 and u.seen[-1] == "@@TBX BT PAIR 30" and "pairing open for 30 s" in out,
          "pair 30 (after a garbled reply)")
    rc, out = tbx(u, "bt", "trace", "on")
    check(rc == 0 and u.seen[-1] == "@@TBX BT TRACE ON" and "bt trace: on" in out, "trace on")
    rc, out = tbx(u, "bt", "trace", "off")
    check(rc == 0 and u.seen[-1] == "@@TBX BT TRACE OFF" and "bt trace: off" in out, "trace off")
    print("== stage 2: forget, disconnect, off, newaddr")
    rc, out = tbx(u, "bt", "forget")
    check(rc == 1 and "@@ERR bt link" in out and "'bt disconnect' first" in out,
          "forget with a link up: message, exit 1")
    rc, out = tbx(u, "bt", "disconnect")
    check(rc == 0 and u.seen[-1] == "@@TBX BT DISCONNECT" and "2 link(s) disconnected" in out,
          "disconnect")
    rc, out = tbx(u, "bt", "forget")
    check(rc == 0 and u.seen[-1] == "@@TBX BT FORGET" and
          "keys deleted: classic 1, LE 1" in out, "forget")
    rc, out = tbx(u, "bt", "newaddr")
    check(rc == 1 and "@@ERR bt on" in out and "'bt off' first" in out,
          "newaddr with the radio on: message, exit 1")
    u.links = [(1, "classic", "aa:bb:cc:dd:ee:01", "peripheral", 1)]
    rc, out = tbx(u, "bt", "off")
    check(rc == 0 and "radio off in 12 ms, 1 link(s) dropped" in out, "off drops the links")
    u.keys = [1, 1]
    rc, out = tbx(u, "bt", "newaddr")
    check(rc == 0 and u.seen[-1] == "@@TBX BT NEWADDR" and
          "address 02:00:00:10:00:01, LE address c2:00:00:00:00:02" in out and
          "keys deleted: classic 1, LE 1" in out, "newaddr")
    rc, out = tbx(u, "bt", "status")
    check(rc == 0 and "state off" in out and "discoverable yes" in out, "status with radio off")

    print("== stage 2: erasekeys, connect")
    u.on = True
    rc, out = tbx(u, "bt", "erasekeys")
    check(rc == 1 and "@@ERR bt on" in out and "'bt off' first" in out,
          "erasekeys with the radio on: message, exit 1")
    u.on = u.host = False
    u.keys = [1, 1]
    rc, out = tbx(u, "bt", "erasekeys")
    check(rc == 0 and u.seen[-1] == "@@TBX BT ERASEKEYS" and "4 of 4 sectors erased" in out and
          "new addresses" in out, "erasekeys")
    u.erase_ok = 3
    rc, out = tbx(u, "bt", "erasekeys")
    check(rc == 1 and "3 of 4 sectors erased: FAILED" in out, "erasekeys with a failed sector: exit 1")
    u.erase_ok = 4
    rc, out = tbx(u, "bt", "connect")
    check(rc == 1 and "@@ERR bt off" in out and "'bt on' first" in out,
          "connect with the host off: message, exit 1")
    u.on = u.host = True
    u.links = []
    u.keys = [0, 0]
    n = len(u.seen)
    rc, out = tbx(u, "bt", "connect")
    check(rc == 1 and "@@ERR bt nokey" in out and "give its address" in out,
          "connect without a stored phone: message, exit 1")
    u.keys = [1, 0]
    rc, out = tbx(u, "bt", "connect")
    check(rc == 0 and u.seen[-1] == "@@TBX BT CONNECT" and
          "02:00:00:05:d3:5e connected and encrypted in 840 ms" in out, "connect to the last phone")
    rc, out = tbx(u, "bt", "connect", "02:00:00:0B:32:11")
    check(rc == 1 and "@@ERR bt link" in out and "a classic link is up already" in out,
          "connect with a classic link up: message, exit 1")
    u.links = []
    u.connect_rc = "04"
    rc, out = tbx(u, "bt", "connect", "02:00:00:0B:32:11")
    check(rc == 1 and u.seen[-1] == "@@TBX BT CONNECT 02:00:00:0B:32:11" and
          "02:00:00:0b:32:11 FAILED, status 04" in out, "connect to an address that does not answer")
    u.connect_rc = "ff"
    rc, out = tbx(u, "bt", "connect", "02:00:00:0b:32:11")
    check(rc == 1 and "(no result within 20 s)" in out, "connect without a result: exit 1")
    u.connect_rc = "00"
    n = len(u.seen)
    rc, out = tbx(u, "bt", "connect", "02:00:00:0b:32")
    check(rc == 2 and len(u.seen) == n, "connect with a bad address: refused locally")
    u.links = []
    u.on = u.host = False

    u.stop = True


def clock_tests():
    u = Unit()
    u.start()
    print("== stage 4: clock")
    rc, out = tbx(u, "clock")
    check(rc == 0 and u.seen[-1] == "@@TBX CLOCK" and "N 22 (PLL 268 MHz)" in out and
          "divider A 4" in out and "CPU divider 1" in out and "mode bit 15 1" in out
          and "UART0 1250, UART2 625" in out and "120 MHz from RAM, 15 MHz from the flash window"
          in out and "tick 1000 Hz" in out and "boot setting 120" in out, "clock: decoded")
    rc, out = tbx(u, "clock", "240")
    check(rc == 0 and u.seen[-1] == "@@TBX CLOCK 240" and "240 MHz from RAM" in out and
          "garbled" not in out, "clock 240: reply decoded, one line sent")
    u.clock_garble = "junk"
    n = len(u.seen)
    rc, out = tbx(u, "clock", "120")
    check(rc == 0 and u.seen[n:] == ["@@TBX CLOCK 120", "@@TBX CLOCK"] and
          "reply garbled or missing" in out and "120 MHz from RAM" in out,
          "clock 120 with a garbled reply: asks once with CLOCK")
    u.clock_garble = "none"
    n = len(u.seen)
    rc, out = tbx(u, "--timeout", "0.5", "clock", "240")
    check(rc == 0 and u.seen[n] == "@@TBX CLOCK 240" and u.seen[-1] == "@@TBX CLOCK" and
          "reply garbled or missing" in out, "clock 240 with no reply: asks once with CLOCK")
    u.clock_garble = None
    u.clock_err = True
    rc, out = tbx(u, "clock", "240")
    check(rc == 1 and "@@ERR clock" in out, "clock 240 refused: exit 1")
    n = len(u.seen)
    rc, out = tbx(u, "clock", "120")
    check(rc == 1 and "@@ERR clock 120" in out and len(u.seen) - n == 1,
          "clock 120 refused: exit 1, not sent again")
    u.clock_err = False
    u.clock_radio = True
    u.switched = False
    n = len(u.seen)
    rc, out = tbx(u, "clock", "240")
    check(rc == 1 and "@@ERR clock radio" in out and "radio is on" in out and
          len(u.seen) - n == 1, "clock 240 with the radio on: refused, exit 1, not sent again")
    u.clock_radio = False
    n = len(u.seen)
    rc, out = tbx(u, "clock", "boot", "240")
    check(rc == 1 and "@@ERR clock boot" in out and "clock 240" in out and
          u.seen[n:] == ["@@TBX CLOCK BOOT 240"] * (len(u.seen) - n) and u.boot == 120,
          "clock boot 240 before a run time switch: refused, exit 1, setting unchanged")
    rc, out = tbx(u, "clock", "boot", "120")
    check(rc == 0 and "boot setting 120" in out, "clock boot 120: always accepted")
    rc, out = tbx(u, "clock", "240")
    check(rc == 0 and u.switched, "clock 240 with the radio off")
    rc, out = tbx(u, "clock", "boot", "240")
    check(rc == 0 and u.seen[-1] == "@@TBX CLOCK BOOT 240" and "boot setting 240" in out,
          "clock boot 240 after the switch")
    for bad in (["300"], ["boot"], ["boot", "7"], ["240", "120"]):
        n = len(u.seen)
        rc, out = tbx(u, "clock", *bad)
        check(rc == 2 and len(u.seen) == n, f"clock {' '.join(bad)}: refused locally")
    rc, out = tbx(u, "bt", "status")
    check(rc == 0 and "A2DP" not in out, "bt status without a2dp fields: no A2DP line")
    u.a2dp = ("streaming", 44100, 53)
    rc, out = tbx(u, "bt", "status")
    check(rc == 0 and "A2DP: streaming, rate 44100 Hz, bitpool 53" in out and
          "name 'Time Box dev'" in out and "heap peaks: controller 2048 bytes, host 9216 bytes"
          in out, "bt status with a2dp fields: decoded, name and heap unchanged")
    check("AVRCP" not in out, "bt status without avrcp fields: no AVRCP line")
    u.avrcp = ("up", 76)
    rc, out = tbx(u, "bt", "status")
    check(rc == 0 and "AVRCP: up, volume 76 of 127" in out and
          "A2DP: streaming, rate 44100 Hz, bitpool 53" in out and
          "heap peaks: controller 2048 bytes, host 9216 bytes" in out,
          "bt status with avrcp fields (stage 5): decoded, the rest unchanged")
    check("reconnect" not in out, "bt status without the recon field: no reconnect line")
    u.recon = "failed"
    rc, out = tbx(u, "bt", "status")
    check(rc == 0 and "reconnect at power on: failed" in out and "AVRCP: up, volume 76 of 127" in out
          and "heap peaks: controller 2048 bytes, host 9216 bytes" in out,
          "bt status with recon= (stage 5 D7): decoded, the rest unchanged")
    check("update link" not in out, "bt status without the upd field: no update line")
    u.upd = "writing"
    rc, out = tbx(u, "bt", "status")
    check(rc == 0 and "update link (plan 11): open, the inactive slot changed" in out and
          "reconnect at power on: failed" in out and "event ring: peak 7 of 64, 0 drops" in out,
          "bt status with upd= (plan 11): decoded, the rest unchanged")
    u.upd = "off"
    rc, out = tbx(u, "bt", "status")
    check(rc == 0 and "update link (plan 11): closed" in out, "bt status with upd=off")
    check("update host" not in out, "bt status without the uhost field: no update host line")
    u.uhost = "02:00:00:0d:80:a8"
    rc, out = tbx(u, "bt", "status")
    check(rc == 0 and "update host (plan 11 R8, never the last phone, no audio from it): 02:00:00:0d:80:a8"
          in out and "update link (plan 11): closed" in out and "event ring: peak 7 of 64, 0 drops" in out,
          "bt status with uhost= (plan 11 R8): decoded, the rest unchanged")
    u.uhost = "none"
    rc, out = tbx(u, "bt", "status")
    check(rc == 0 and "update host (plan 11 R8, never the last phone, no audio from it): none" in out,
          "bt status with uhost=none")
    u.uhost = None
    rc, out = tbx(u, "bt", "reconnect")
    check(rc == 0 and u.seen[-1] == "@@TBX BT RECONNECT" and "@@BT reconnect rc=00" in out and
          "paging the last phone for 30 s" in out, "bt reconnect: started")
    rc, out = tbx(u, "bt", "status")
    check(rc == 0 and "reconnect at power on: paging" in out, "bt status after bt reconnect: paging")
    u.recon_rc = "02"
    rc, out = tbx(u, "bt", "reconnect")
    check(rc == 1 and "status 02" in out and "no paired phone" in out, "bt reconnect without a stored phone: exit 1")
    u.recon_rc = "0c"
    rc, out = tbx(u, "bt", "reconnect")
    check(rc == 1 and "status 0c" in out and "not now" in out, "bt reconnect not now: exit 1")
    u.recon_rc = "00"
    for op in ("play", "pause", "next", "prev"):
        rc, out = tbx(u, "bt", "avrcp", op)
        check(rc == 0 and u.seen[-1] == f"@@TBX BT AVRCP {op.upper()}" and
              f"@@BT avrcp {op} rc=00" in out and f"bt avrcp: {op} queued" in out,
              f"bt avrcp {op}: sent, queued")
    u.avrcp = ("off", 38)
    rc, out = tbx(u, "bt", "avrcp", "play")
    check(rc == 1 and "rc=0c" in out and "not connected" in out,
          "bt avrcp with AVRCP down: rc 0c, exit 1")
    n = len(u.seen)
    rc, out = tbx(u, "bt", "avrcp", "stop")
    check(rc == 2 and len(u.seen) == n, "bt avrcp stop: refused locally")
    rc, out = tbx(u, "audio")
    check(rc == 0 and "avrcp: up, volume 76 of 127, connections 1; volume from the phone 12 "
          "(not applied: 1 at connect, 2 echoes); ours told 3 (changed sent 3, resent 1)" in out and
          "keys to the phone 2 (ok 1, failed 0, no answer 1); the phone is playing" in out and
          "a2dp: streaming, 44100 Hz bitpool 53" in out and "audio: play, source bt" in out,
          "audio: the @@AVRCP line decoded with @@A2DP and @@AUDIO")
    print("== plan 13: bt le")
    rc, out = tbx(u, "bt", "le")
    check(rc == 0 and u.seen[-1] == "@@TBX BT LE" and "bt le: advertising on; classic links 1, A2DP streaming" in out
          and "no LE link" in out and "BTstack heap: 6432 bytes in use, peak 6432 of 9500; global heap free 10640"
          in out, "bt le without an LE link: advertising, classic link, heap")
    u.le = ("@@BTLE link=up handle=0040 peer=6a:11:22:33:44:55 ptype=random enc=1 bonded=1 keysize=16 mtu=517 "
            "interval=36 latency=0 timeout=500 dlen=none sub=1 adv=off bts=8200/8200/9500 heap=10640 classic=1 "
            "a2dp=streaming pairs=1 reenc=2 notes=40 drops=0")
    rc, out = tbx(u, "bt", "le")
    check(rc == 0 and "LE link: handle 0x0040, peer 6a:11:22:33:44:55 (random address)" in out and
          "encrypted yes, bonded yes, key size 16; reply notifications on" in out and
          "ATT MTU 517; connection interval 36 (45 ms), latency 0, supervision timeout 500 (5000 ms); data length "
          "not reported" in out and "LE pairings 1, re-encryptions with a stored key 2, notifications 40, replies "
          "dropped 0" in out, "bt le with an LE link: decoded (interval and timeout in ms)")
    u.le = u.le.replace("dlen=none", "dlen=27").replace("enc=1 bonded=1", "enc=0 bonded=0")
    rc, out = tbx(u, "bt", "le")
    check(rc == 0 and "encrypted no, bonded no" in out and "data length 27" in out, "bt le: not encrypted, data length")
    u.stop = True


def main():
    clock_tests()
    u = Unit()
    u.start()
    print("== off state")
    rc, out = tbx(u, "bt", "stats")
    check(rc == 0 and "radio off" in out and "event ring 0/512" in out, "stats with radio off")
    rc, out = tbx(u, "bt", "cmd", "reset")
    check(rc == 1 and "bt init" in out, "cmd with radio off: fails with the bt init hint")
    rc, out = tbx(u, "bt", "off")
    check(rc == 0 and "already off" in out, "off when off: reported, exit 0")
    rc, out = tbx(u, "btdump")
    check(rc == 0 and "btdump: rf_3c" in out and "gated" in out and "radio off" in out and
          "@@BTDUMP regs=14 aborts=0 gated=6 radio=off image=ok" in out,
          "btdump with gated values and radio off")

    print("== init")
    u.init_fail = True
    rc, out = tbx(u, "bt", "init")
    check(rc == 1 and "step pulse" in out and not u.on, "init rc=0: FAILED with the step")
    u.init_fail = False
    rc, out = tbx(u, "bt", "init")
    check(rc == 0 and "ok in 187 ms" in out and "BBLib2-test" in out, "init rc=1")
    rc, out = tbx(u, "bt", "init")
    check(rc == 0 and "already on" in out, "init again: already on, exit 0")
    rc, out = tbx(u, "btdump")
    check("radio=on" in out and "gated=0" in out and "radio on" in out, "btdump radio on")
    rc, out = tbx(u, "bt", "stats")
    check(rc == 0 and "radio on" in out and "IRQ 40 runs" in out, "stats")

    print("== cmd before Reset")
    rc, out = tbx(u, "bt", "cmd", "read_bd_addr")
    check(rc == 1 and "@@BTEV 0e04" in out.replace("event 0e04", "@@BTEV 0e04") and
          "status 0c" in out and "rc 0c" in out, "no Reset yet: event shown, command failed")

    print("== cmd")
    rc, out = tbx(u, "bt", "cmd", "reset")
    check(rc == 0 and "status 00" in out and u.seen[-1] == "@@TBX BT CMD 030c00", "reset")
    rc, out = tbx(u, "bt", "cmd", "read_bd_addr")
    check(rc == 0 and "BD_ADDR 02:00:00:0a:f3:77" in out, "read_bd_addr: most significant first")
    rc, out = tbx(u, "bt", "cmd", "read_buffer_size")
    check(rc == 0 and "ACL 384 bytes x 8, SCO 120 bytes x 6" in out, "read_buffer_size")
    rc, out = tbx(u, "bt", "cmd", "read_local_version")
    check(rc == 0 and "LMP version 9" in out and "HCI revision 0x01f8" in out and
          "LMP subversion 0x0005" in out, "read_local_version")
    rc, out = tbx(u, "bt", "cmd", "read_local_features")
    check(rc == 0 and "features 3fee0dfac81d1b81" in out, "read_local_features")
    rc, out = tbx(u, "bt", "cmd", "read_local_ext_features", "1")
    check(rc == 0 and "page 1 of max 2" in out and u.seen[-1] == "@@TBX BT CMD 04100101",
          "read_local_ext_features 1")
    rc, out = tbx(u, "bt", "cmd", "0x0c1a", "03")
    check(rc == 0 and u.seen[-1] == "@@TBX BT CMD 1a0c0103" and "LE Meta Event" in out and
          out.index("LE Meta Event") < out.index("@@BTCMD"), "raw opcode: events before @@BTCMD")
    rc, out = tbx(u, "bt", "cmd", "le_encrypt")
    check(rc == 0 and f"encrypted data {ZERO_ENC}" in out and
          len(u.seen[-1].split()[-1]) == 2 * 35, "le_encrypt, 35 byte command")

    print("== failures")
    u.silent_ops.add(0x1009)
    rc, out = tbx(u, "bt", "cmd", "read_bd_addr")
    check(rc == 1 and "status none" in out, "status=none: exit 1")
    u.silent_ops.clear()
    u.refuse_ops.add(0x1009)
    rc, out = tbx(u, "bt", "cmd", "read_bd_addr")
    check(rc == 1 and "rc 0c" in out and "FAILED" in out, "rc=0c refused: exit 1")
    u.refuse_ops.clear()
    u.busy = 2
    n = len(u.seen)
    rc, out = tbx(u, "bt", "cmd", "read_bd_addr")
    check(rc == 0 and len(u.seen) - n == 3 and "BD_ADDR" in out, "busy twice, then success")
    n = len(u.seen)
    rc, out = tbx(u, "bt", "cmd", "0x1234", "00" * 39)
    check(rc == 2 and len(u.seen) == n and "at most 41" in out, "too long: refused locally")
    rc, out = tbx(u, "bt", "cmd", "0x1234", "0")
    check(rc == 2, "odd hex refused locally")
    rc, out = tbx(u, "bt", "cmd", "nosuchcommand")
    check(rc == 2, "unknown name refused locally")

    print("== preset")
    rc, out = tbx(u, "bt", "preset", "discoverable")
    check(rc == 0 and "5 command(s) ok, 0 failed" in out and
          "@@BTPRESET discoverable done ok=5 fail=0" in out, "preset discoverable")
    rc, out = tbx(u, "bt", "preset", "adv")
    check(rc == 1 and "5 command(s) ok, 1 failed" in out, "preset adv with one failure: exit 1")

    print("== probe")
    u.on = False
    rc, out = tbx(u, "bt", "probe")
    check(rc == 1 and "bt init" in out, "probe with radio off: hint")
    tbx(u, "bt", "init")
    outf = Path(os.environ.get("TMPDIR", "/tmp")) / f"tbx_bt_probe_{os.getpid()}.md"
    n = len(u.seen)
    rc, out = tbx(u, "bt", "probe", "--out", str(outf))
    sent = [l.split()[-1][:4] for l in u.seen[n:]]
    check(sent[0] == "030c" and len(sent) == 25, f"probe: Reset first, 25 commands ({len(sent)})")
    check("MATCHES the AES zero vector" in out, "probe: LE_Encrypt result marked")
    check(rc == 1 and "| 0x200a | le_set_advertise_enable | 00 | 0c |" in out,
          "probe: a failing command (0x200a answers 0c) does not stop it, exit 1")
    text = outf.read_text() if outf.exists() else ""
    check(text.startswith("| opcode | name | rc | status | decode |") and
          "| 0x0c03 | reset | 00 | 00 |" in text and "| 0x2017 | le_encrypt |" in text,
          "probe: --out file holds the table")
    if outf.exists():
        outf.unlink()
    # probe on a unit that never got Reset (refuse 0c03): rows show the 0c event
    u.reset_done = False
    u.refuse_ops.add(0x0C03)
    rc, out = tbx(u, "bt", "probe")
    check(rc == 1 and "| 0x0c01 | set_event_mask | 0c | none | send refused (rc 0c): status 0c" in out,
          "probe table shows a rc=0c refusal with its Command Complete 0c")
    u.refuse_ops.clear()

    print("== peek")
    u.on = False
    n = len(u.seen)
    rc, out = tbx(u, "bt", "peek", "4F0000", "16")
    check(rc == 1 and "bt init" in out, "peek with the radio off: hint, exit 1")
    tbx(u, "bt", "init")
    n = len(u.seen)
    rc, out = tbx(u, "bt", "peek", "4F0000", "32")
    check(rc == 0 and u.seen[n:] == ["@@TBX BT PEEK 4F0000 32"] and
          "4F0000: 0000 0000 0004 5A15 0008 5A15 000C 5A15" in out and "4F0010: 0010 5A15" in out,
          "peek 32 bytes: one command, a hex dump of two lines")
    n = len(u.seen)
    rc, out = tbx(u, "bt", "peek", "4f0140", "8", "--word")
    check(rc == 0 and u.seen[n:] == ["@@TBX BT PEEK 4F0140 8 W"] and "--------" in out and
          "skips=2" in out, "peek --word of the interrupt status block: skip")
    rc, out = tbx(u, "bt", "peek", "0x4F1230", "0x10")
    check(rc == 0 and "abrt" in out and "aborts=2" in out, "peek: an abort is shown")
    for args in (["4F0001", "8"], ["4F0002", "8", "--word"], ["4F0000", "1"], ["4F0000", "7"],
                 ["4F0FF0", "32"], ["4F1BF8", "16"], ["4F1C00", "2"], ["4F2400", "2"],
                 ["4F0000"], ["--region", "rf", "4F0000", "8"], ["zz", "4"]):
        n = len(u.seen)
        rc, out = tbx(u, "bt", "peek", *args)
        check(rc == 2 and len(u.seen) == n, f"peek {' '.join(args)}: refused locally")
    for region, cmds in (("ring", ["4F0000 8", "4F1100 160"]), ("rf", ["4F2000 512", "4F2200 512"]),
                         ("ebram", [f"{a:X} 512" for a in (0x4F1000, 0x4F1200, 0x4F1400, 0x4F1600,
                                                           0x4F1800, 0x4F1A00)]),
                         ("regs", [f"{0x4F0000 + 512 * i:X} 512" for i in range(8)])):
        n = len(u.seen)
        rc, out = tbx(u, "bt", "peek", "--region", region)
        check(rc == 0 and u.seen[n:] == [f"@@TBX BT PEEK {c}" for c in cmds],
              f"peek --region {region}: {len(cmds)} command(s) of at most 512 bytes")
    n = len(u.seen)
    rc, out = tbx(u, "bt", "peek", "--region", "all")
    check(rc == 0 and len(u.seen) - n == 8 + 6 + 2, "peek --region all: regs, ebram and rf")
    n = len(u.seen)
    rc, out = tbx(u, "bt", "peek", "4F2050", "32")
    check(rc == 0 and u.seen[n:] == ["@@TBX BT PEEK 4F2050 32"] and "skips=8" in out and
          "4F2060: ---- ---- ---- ---- ---- ---- ---- ----" in out,
          "peek of the RF registers from 0x4F2060: skipped without --force-rf")
    n = len(u.seen)
    rc, out = tbx(u, "bt", "peek", "--region", "rf", "--force-rf")
    check(rc == 0 and u.seen[n:] == ["@@TBX BT PEEK 4F2000 512 FORCE", "@@TBX BT PEEK 4F2200 512 FORCE"]
          and "hangs the unit" in out and "skips=0" in out,
          "peek --region rf --force-rf: FORCE sent, a warning printed, nothing skipped")
    n = len(u.seen)
    rc, out = tbx(u, "bt", "peek", "4F23F8", "8", "--word", "--force-rf")
    check(rc == 0 and u.seen[n:] == ["@@TBX BT PEEK 4F23F8 8 W FORCE"], "peek --word --force-rf: W then FORCE")

    print("== peek snapshot")
    snap = Path(os.environ.get("TMPDIR", "/tmp")) / f"tbx_bt_peek_{os.getpid()}.txt"
    rc, out = tbx(u, "bt", "peek", "--region", "regs", "--out", str(snap), "--note", "a test, 1 2")
    lines = snap.read_text().split("\n") if snap.exists() else []
    check(rc == 0 and lines[:1] == ["# bt snapshot v1"] and lines[2] == "addr\twidth\tvalue" and
          lines[-1] == "" and len(lines) == 3 + 2048 + 1, "snapshot: header, one row per halfword")
    meta = lines[1] if len(lines) > 1 else ""
    check(re.fullmatch(r"# source=unit scenario=- clk_unit_us=- t_us=\d+ clk=0x[0-9A-F]{8} "
                       r"note=a test, 1 2", meta) is not None, f"snapshot: key=value line: {meta}")
    rows = [l.split("\t") for l in lines[3:-1]]
    got = {r[0]: r for r in rows}
    check(got.get("0x4F0000") == ["0x4F0000", "2", "0x0000"] and
          got.get("0x4F0002") == ["0x4F0002", "2", "0x0000"] and
          got.get("0x4F0004") == ["0x4F0004", "2", "0x" + "%04X" % ((0x4F0004 ^ 0x5A5A0000) & 0xFFFF)] and
          got.get("0x4F0140") == ["0x4F0140", "2", "skip"] and
          got.get("0x4F017E") == ["0x4F017E", "2", "skip"] and
          got.get("0x4F0180", [0, 0, ""])[2] != "skip" and
          got.get("0x4F08A2") == ["0x4F08A2", "2", "skip"], "snapshot: values and skip rows")
    check([r[0] for r in rows] == sorted(r[0] for r in rows) and
          all(re.fullmatch(r"0x[0-9A-F]{6}", r[0]) and r[1] == "2" and
              re.fullmatch(r"0x[0-9A-F]{4}|skip|abort", r[2]) for r in rows),
          "snapshot: sorted, 6 digit addresses, 4 digit values")
    rc, out = tbx(u, "bt", "peek", "4F1230", "16", "--word", "--out", str(snap))
    text = snap.read_text()
    check(rc == 0 and "0x4F1234\t4\tabort\n" in text and "0x4F1230\t4\t0x" in text and
          "note=-" in text.split("\n")[1], "snapshot: words, an abort row, empty note is -")
    rc, out = tbx(u, "bt", "peek", "4F0804", "8", "--word", "--out", str(snap))
    check(rc == 0 and "0x4F0808\t4\t0x" in snap.read_text(), "snapshot: the clock as a word")
    snap.unlink()
    base = Path(os.environ.get("TMPDIR", "/tmp")) / f"tbx_bt_peekr_{os.getpid()}"
    files = [base.with_name(base.name + f"-{i}.txt") for i in (1, 2, 3)]
    rc, out = tbx(u, "bt", "peek", "--region", "ring", "--out", str(base) + ".txt", "--repeat", "3",
                  "--interval", "0.1")
    check(rc == 0 and all(f.exists() for f in files) and not base.with_name(base.name + ".txt").exists(),
          "peek --repeat 3: files with -1, -2, -3 before the extension")
    check(out.count("counts 10,000 per second") == 2, "peek --repeat: clock rate between the snapshots")
    for f in files:
        if f.exists():
            f.unlink()

    print("== off")
    rc, out = tbx(u, "bt", "off")
    check(rc == 0 and "radio off in 12 ms, 0 link(s) dropped" in out, "off")

    stage2()

    u.stop = True
    print()
    if failures:
        print(f"check_tbx_bt: {failures} check(s) FAILED")
        sys.exit(1)
    print("check_tbx_bt: tools/tbx.py bt commands work against the fake unit")


if __name__ == "__main__":
    main()
