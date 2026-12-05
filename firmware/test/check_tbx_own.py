#!/usr/bin/env -S uv run --script
# /// script
# requires-python = ">=3.9"
# dependencies = []
# ///
"""End to end test of "tools/tbx.py own" (plan 20 M2, M3, M4.1) without hardware:
tbx.py talks over a pseudo terminal to build/host_ctrl pty, which runs the
firmware's own controller code (the ctrl/ sources, bt/bt_peek.c and the
command line parser platform/cmdline.c) against the hardware model of
test/host_ctrl.c, its virtual time following the real one.

Scenarios: status before any start, adv before start (refused), start
(the reply decoded: trim, the ADPLL bit and table, the address), start
again (refused), adv 200, status while advertising (refills counted, none
late), adv again (refused), bt peek of the ring, stop, stop again
(refused), status after it; a start whose ADPLL never locks and one with
a stopped clock (errors, radio off); a sequencer end status stopping the
radio; adv with type 2; an interval out of range refused by tbx.py
itself; scanning (M3) with three advertisers in the simulator's air (an
ADV_IND with a Complete Local Name, an ADV_SCAN_IND with a Shortened Local
Name, one with a bad length): "own scan" before start (refused), the
decoded reports and the summary per address, the bad length never shown,
the name and address filters, status while scanning and after, scanning
and advertising refusing each other, arguments refused by tbx.py itself;
ablation (own steps, own start --skip: the set shown, in force for adv, shown
by status, cleared by own stop, refusals of IDs that are not skippable);
tools/bench/ablate.py --dry-run (the plan, nothing touched, a bad --ids refused);
the link (M4.1) with the simulator's scripted central (@@SIM CENTRAL): own
disconnect refused while off and without a link, own adv --conn --seconds
(the link up report decoded), own status while the link is up, adv refused
while it is up, tbx.py's own refusals of --conn with a type and of --seconds
without --conn, own disconnect (LL_TERMINATE_IND, the down report decoded,
reason 0x16), own status after it, then a central running LL control
procedures, an ATT request, a refused encryption and its own termination,
all decoded;
at the end the simulator's own findings (no access with the clock gated,
no RF access after the bring up, no log from the handler).

Usage: check_tbx_own.py   (after building build/host_ctrl)
Exit code 0 when everything passes.
"""
import os
import re
import subprocess
import sys
import tempfile
import time
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
SIM = ROOT / "firmware" / "build" / "host_ctrl"
TBX = ROOT / "tools" / "tbx.py"
ABLATE = ROOT / "tools" / "bench" / "ablate.py"

failures = 0


def check(cond, msg):
    global failures
    print(("ok   " if cond else "FAIL ") + msg, flush=True)
    if not cond:
        failures += 1


def tbx(pty, *args, timeout=30):
    r = subprocess.run([sys.executable, "-I", str(TBX), "--port", pty, *args],
                       capture_output=True, text=True, timeout=timeout)
    for line in (r.stdout + r.stderr).splitlines():
        print("     | " + line)
    return r.returncode, r.stdout + r.stderr


def raw_lines(pty, lines, wait=0.5):
    """Write lines to the port, return the reply lines seen within wait."""
    fd = os.open(pty, os.O_RDWR | os.O_NOCTTY | os.O_NONBLOCK)
    try:
        for ln in lines:
            os.write(fd, ln.encode() + b"\n")
        buf = b""
        end = time.monotonic() + wait
        while time.monotonic() < end:
            try:
                buf += os.read(fd, 4096)
            except BlockingIOError:
                time.sleep(0.02)
        return [ln for ln in buf.decode("ascii", "replace").splitlines() if ln.startswith("@@")]
    finally:
        os.close(fd)


def fields(text, prefix):
    for line in text.splitlines():
        if line.startswith(prefix):
            return dict(w.split("=", 1) for w in line.split() if "=" in w)
    return {}


def main():
    sim = subprocess.Popen([str(SIM), "pty"], stdin=subprocess.PIPE, stdout=subprocess.PIPE,
                           stderr=subprocess.PIPE, text=True)
    first = sim.stdout.readline().split()
    if len(first) != 2 or first[0] != "PTY":
        sim.kill()
        raise SystemExit(f"host_ctrl did not start: {first}")
    pty = first[1]
    try:
        print("== before a start")
        rc, out = tbx(pty, "own", "status")
        check(rc == 0 and "@@OWNSTATUS on=0 adv=0" in out and "addr=-" in out and
              "own status: radio off (last stop: -)" in out, "status: off, never started")
        rc, out = tbx(pty, "own", "adv", "200")
        check(rc == 1 and "own adv: the unit answered @@ERR own off: the radio is off" in out,
              "adv before start: refused (exit 1)")
        rc, out = tbx(pty, "own", "stop")
        check(rc == 1 and "@@ERR own off" in out, "stop while off: refused")

        print("== start, adv, status, peek, stop")
        rc, out = tbx(pty, "own", "start")
        f = fields(out, "@@OWN start")
        check(rc == 0 and f.get("rc") == "1" and f.get("trim") == "7655" and
              f.get("tries") == "1" and f.get("adpll") == "3600",
              "start: rc=1, trim 7655, ADPLL clear at the first poll")
        check("ADPLL bit 2 clear at the first poll, locked after 1 poll(s), table 03e7 03f2 03ea "
              "03cc 03d5 03cd 03e1 03bd 03ba 03d3 03c3" in out,
              "start: the ADPLL bit and the 11 table values decoded")
        addr = f.get("addr", "")
        check(len(addr) == 17 and int(addr[:2], 16) >> 6 == 3 and
              f"address {addr} (random static)" in out, f"start: random static address {addr}")
        rc, out = tbx(pty, "own", "start")
        check(rc == 1 and "@@ERR own on: the radio is already on" in out, "start again: refused")
        rc, out = tbx(pty, "own", "adv", "200")
        check(rc == 0 and "@@OWN adv rc=1 interval=200 ticks=160 type=3" in out and
              f"advertising as {addr}" in out and "channels 37, 38, 39, type value 3" in out,
              "adv 200: type 3, 160 ticks, the start's address")
        time.sleep(1.5)
        rc, out = tbx(pty, "own", "status")
        f = fields(out, "@@OWNSTATUS")
        check(rc == 0 and f.get("on") == "1" and f.get("adv") == "1" and
              f.get("interval") == "200" and int(f.get("refills", "0")) > 200 and
              f.get("late") == "0" and f.get("timer") == "1" and f.get("lead") == "4" and
              f.get("stop") == "-", f"status while advertising: {f.get('refills')} refills, none late")
        check(f"advertising as {addr} every 200 ms, type 3" in out and "stops by itself in" in out,
              "status: summary")
        rc, out = tbx(pty, "own", "adv", "300")
        check(rc == 1 and "@@ERR own adv: already advertising" in out, "adv while advertising: "
              "refused")
        rc, out = tbx(pty, "bt", "peek", "--region", "ring")
        check(rc == 0 and re.search(r"4F1100:( [0-9A-F]{4}){8}", out) is not None and
              "aborts=0 skips=0" in out,
              "bt peek --region ring answered by the own build")
        rc, out = tbx(pty, "bt", "peek", "4F2060", "16", "--force-rf")
        check(rc != 0 and "@@ERR args BT" in out,
              "bt peek --force-rf refused by the own build (no link ever: the read would hang)")
        rc, out = tbx(pty, "bt", "peek", "4F2050", "32")
        check(rc == 0 and "skips=8" in out, "bt peek of the RF registers from 0x4F2060: skipped")
        rc, out = tbx(pty, "own", "stop")
        f = fields(out, "@@OWN stop")
        check(rc == 0 and int(f.get("refills", "0")) > 200 and "own stop: radio off" in out,
              "stop: radio off")
        rc, out = tbx(pty, "own", "stop")
        check(rc == 1 and "@@ERR own off" in out, "stop again: refused")
        rc, out = tbx(pty, "own", "status")
        check(rc == 0 and "@@OWNSTATUS on=0" in out and "stop=cmd" in out and
              "own status: radio off (last stop: cmd)" in out, "status after stop: off, stop=cmd")
        rc, out = tbx(pty, "bt", "peek", "4F1100", "16")
        check(rc == 1 and "@@ERR bt off" in out, "bt peek with the radio off: refused")

        print("== errors")
        raw_lines(pty, ["@@SIM ADPLL 1000"])
        rc, out = tbx(pty, "own", "start")
        check(rc == 1 and "@@OWN start rc=0" in out and "FAILED at step adpll" in out,
              "an ADPLL that never locks: start fails at step adpll (exit 1)")
        raw_lines(pty, ["@@SIM ADPLL 0", "@@SIM FREEZE 1"])
        rc, out = tbx(pty, "own", "start")
        check(rc == 1 and "FAILED at step clock" in out, "a stopped clock: start fails at step clock")
        raw_lines(pty, ["@@SIM FREEZE 0"])
        rc, out = tbx(pty, "own", "status")
        check(rc == 0 and "@@OWNSTATUS on=0" in out and "stop=error" in out, "status: stop=error")
        rc, out = tbx(pty, "own", "adv", "99")
        check(rc == 2 and "own adv: MS 100..10000" in out, "adv 99: refused by tbx.py itself")

        print("== a sequencer end status, type 2")
        rc, out = tbx(pty, "own", "start")
        check(rc == 0, "start")
        rc, out = tbx(pty, "own", "adv", "100", "2")
        check(rc == 0 and "@@OWN adv rc=1 interval=100 ticks=80 type=2" in out, "adv 100 2: type 2")
        raw_lines(pty, ["@@SIM SEQ"])
        time.sleep(0.5)
        rc, out = tbx(pty, "own", "status")
        f = fields(out, "@@OWNSTATUS")
        check(rc == 0 and f.get("on") == "0" and f.get("stop") == "seq" and f.get("seq") == "1" and
              f.get("st178") == "0001", "0x4F0178 bit 0: the radio stopped by itself, stop=seq")

        print("== scanning (M3)")
        raw_lines(pty, ["@@SIM AIR 100 00 - 12:34:56:78:9a:bc -55 "
                        "02011a110954696d65426f782d4465762d36413239",
                        "@@SIM AIR 330 46 - d2:00:00:00:00:01 -90 0201060408546278",
                        "@@SIM AIR 210 02 40 02:00:00:00:00:03 -60 0201"])
        rc, out = tbx(pty, "own", "scan", "10", "10", "--seconds", "1")
        check(rc == 1 and "own scan: the unit answered @@ERR own off" in out,
              "scan before start: refused (exit 1)")
        rc, out = tbx(pty, "own", "start")
        check(rc == 0, "start")
        rc, out = tbx(pty, "own", "scan", "10", "10", "--seconds", "3")
        check(rc == 0 and "@@OWN scan rc=1 window=10 interval=10 wticks=8 iticks=8 " in out and
              "own scan: passive (nothing transmitted), windows of 10 ms every 10 ms on channels "
              "37, 38, 39 in turn, filter -; 3 s" in out, "scan 10 10: started, the reply decoded")
        check(re.search(r"\d+\.\d{3} s  ADV_IND +public 12:34:56:78:9a:bc   -55 dBm  Flags 1a, "
                        r'Complete Local Name "TimeBox-Dev-6A29"', out) is not None and
              re.search(r"\d+\.\d{3} s  ADV_SCAN_IND +random d2:00:00:00:00:01   -90 dBm  Flags 06, "
                        r'Shortened Local Name "Tbx"', out) is not None,
              "reports decoded: PDU type, address type, address, RSSI, AD structures, names as text")
        m = re.search(r'own scan: 12:34:56:78:9a:bc public ADV_IND "TimeBox-Dev-6A29": (\d+) reports, '
                      r"RSSI -55..-55 dBm", out)
        check(m is not None and 2 <= int(m.group(1)) <= 4 and "02:00:00:00:00:03" not in out,
              "summary per address: the ADV_IND once per second (%s reports); the bad length never"
              % (m.group(1) if m else "?"))
        f = fields(out, "@@OWN stop")
        check(int(f.get("received", "0")) >= 15 and "own scan: 2 addresses; the unit received" in out
              and "radio off ('own start' for a new scan)" in out, "the scan ends with own stop")
        rc, out = tbx(pty, "own", "status")
        check(rc == 0 and "@@OWNSCAN scan=0 " in out and
              re.search(r"own status: last scan: received \d+, bad length [1-9]\d*, dropped 0, "
                        r"filtered \d+, reported \d+; per PDU type: ADV_IND \d+, ADV_SCAN_IND \d+",
                        out) is not None, "status after the scan: the last scan's counters")
        rc, out = tbx(pty, "own", "start")
        rc, out = tbx(pty, "own", "scan", "10", "10", "--name", "TimeBox", "--seconds", "2")
        m = re.search(r'own scan: 12:34:56:78:9a:bc public ADV_IND "TimeBox-Dev-6A29": (\d+) reports',
                      out)
        check(rc == 0 and "filter name=TimeBox" in out and m is not None and int(m.group(1)) >= 8
              and "d2:00:00:00:00:01" not in out and "own scan: 1 addresses" in out,
              "--name TimeBox: every packet of that advertiser (%s), no other"
              % (m.group(1) if m else "?"))
        rc, out = tbx(pty, "own", "start")
        rc, out = tbx(pty, "own", "scan", "10", "10", "--addr", "D2:00:00:00:00:01", "--seconds", "2")
        m = re.search(r'own scan: d2:00:00:00:00:01 random ADV_SCAN_IND "Tbx": (\d+) reports', out)
        check(rc == 0 and "filter addr=d2:00:00:00:00:01" in out and m is not None and
              int(m.group(1)) >= 2 and "12:34:56:78:9a:bc" not in out,
              "--addr: every packet of that address (%s), no other" % (m.group(1) if m else "?"))
        rc, out = tbx(pty, "own", "start")
        raw_lines(pty, ["@@TBX OWN SCAN 30 100"])
        time.sleep(0.5)
        rc, out = tbx(pty, "own", "status")
        check(rc == 0 and "own status: scanning, windows of 30 ms every 100 ms, filter -;" in out and
              re.search(r"own status: scan: received [1-9]\d*, ", out) is not None,
              "status while scanning (started by a raw line): the scan and its counters")
        rc, out = tbx(pty, "own", "adv", "200")
        check(rc == 1 and "@@ERR own scan: scanning" in out, "adv while scanning: refused")
        rc, out = tbx(pty, "own", "stop")
        check(rc == 0 and "@@OWN stop " in out, "stop")
        rc, out = tbx(pty, "own", "start")
        rc, out = tbx(pty, "own", "adv", "200")
        rc, out = tbx(pty, "own", "scan", "10", "10", "--seconds", "1")
        check(rc == 1 and "@@ERR own adv: already advertising" in out, "scan while advertising: "
              "refused")
        rc, out = tbx(pty, "own", "stop")
        for args, msg in ((("9", "10"), "WINDOW 10..1000"), (("100", "50"), "WINDOW 10..1000"),
                          (("10", "10", "--addr", "zz"), "--addr aa:bb:cc:dd:ee:ff"),
                          (("10", "10", "--name", "a b"), "--name 1..29"),
                          (("10", "10", "--seconds", "0"), "--seconds 1..900")):
            rc, out = tbx(pty, "own", "scan", *args)
            check(rc == 2 and f"own scan: {msg}" in out, f"scan {' '.join(args)}: refused by tbx.py")

        print("== ablation: own steps, own start --skip")
        rc, out = tbx(pty, "own", "steps")
        ids = re.findall(r"^([BCD]\d+[A-C]?) +M\d+ +\S", out, re.M)
        check(rc == 0 and len(ids) == 27 and ids[0] == "B4" and ids[-1] == "D13" and
              "own steps: 27 rows can be skipped" in out and
              re.search(r"^C11 +M11 +0x4F08A0 = 0x7000", out, re.M) is not None and
              "C26" not in ids,
              "own steps: 27 rows, ID, step and what each writes")
        rc, out = tbx(pty, "own", "start", "--skip", "c11,B4")
        check(rc == 0 and "@@OWN start rc=1 " in out and " skip=B4,C11" in out and
              "ablation, these recipe rows are skipped until 'own stop': B4,C11" in out,
              "own start --skip c11,B4: up, the set shown in table order")
        rc, out = tbx(pty, "own", "adv", "200")
        check(rc == 0 and "@@OWN adv rc=1 " in out, "adv with the set in force")
        time.sleep(0.5)
        rc, out = tbx(pty, "own", "status")
        f = fields(out, "@@OWNSTATUS")
        check(rc == 0 and f.get("skip") == "B4,C11" and f.get("late") == "0",
              "status while the set is in force: skip=B4,C11")
        rc, out = tbx(pty, "own", "stop")
        rc, out = tbx(pty, "own", "status")
        check(rc == 0 and fields(out, "@@OWNSTATUS").get("skip") == "-",
              "own stop clears the set: skip=-")
        rc, out = tbx(pty, "own", "start", "--skip", "C26")
        check(rc == 1 and "own start: the unit answered @@ERR own skip C26: not a skippable "
              "recipe row" in out, "own start --skip C26 (RF power block): refused (exit 1)")
        rc, out = tbx(pty, "own", "status")
        f = fields(out, "@@OWNSTATUS")
        check(rc == 0 and f.get("on") == "0" and f.get("skip") == "-",
              "after the refusal the radio is still off")
        rc, out = tbx(pty, "own", "start", "--skip", "M7")
        check(rc == 1 and "@@ERR own skip M7" in out, "own start --skip M7 (enables off): refused")
        rc, out = tbx(pty, "own", "start", "--skip", "B4,,C8")
        check(rc == 2 and "own start: --skip ID,ID,..." in out,
              "own start --skip B4,,C8: refused by tbx.py itself")
        raw_lines(pty, ["@@SIM AIROFF"])

        print("== the link (M4.1): own adv --conn, status, disconnect, the central's own end")
        raw_lines(pty, ["@@SIM CENTRAL idle:100000"])
        rc, out = tbx(pty, "own", "disconnect")
        check(rc == 1 and "@@ERR own off" in out, "disconnect while off: refused")
        rc, out = tbx(pty, "own", "start")
        check(rc == 0, "start")
        rc, out = tbx(pty, "own", "disconnect")
        check(rc == 1 and "own disconnect: the unit answered @@ERR own nolink: no link is up" in out,
              "disconnect without a link: refused")
        rc, out = tbx(pty, "own", "adv", "200", "--conn", "--seconds", "2")
        check(rc == 0 and "@@OWN adv rc=1 interval=200 ticks=160 type=0 " in out and " conn=1" in out
              and '("TimeBox-Own", connectable)' in out and
              re.search(r"\d+\.\d{3} s  link up with 12:34:56:78:9a:bc \(public\), interval 30 ms, "
                        r"latency 0, timeout 2000 ms, transmit window 2.5 ms at 15 ms, hop 7, SCA 5, "
                        r"37 channels", out) is not None,
              "adv 200 --conn --seconds 2: connectable, the central's link up report decoded")
        rc, out = tbx(pty, "own", "status")
        f = fields(out, "@@OWNLINK")
        check(rc == 0 and f.get("up") == "1" and int(f.get("anchors", "0")) >= 30 and
              f.get("missed") == "0" and "own status: link up;" in out and
              "own status: link up with 12:34:56:78:9a:bc: interval 24 x 1.25 ms" in out,
              f"status while the link is up: {f.get('anchors')} events heard, none missed")
        rc, out = tbx(pty, "own", "adv", "200", "--conn")
        check(rc == 1 and "@@ERR own link: a link is up" in out, "adv while the link is up: refused")
        rc, out = tbx(pty, "own", "adv", "200", "3", "--conn")
        check(rc == 2 and "own adv: --conn has no type value" in out,
              "adv with a type and --conn: refused by tbx.py itself")
        rc, out = tbx(pty, "own", "adv", "200", "--seconds", "5")
        check(rc == 2 and "own adv: --seconds 0..900, with --conn only" in out,
              "adv --seconds without --conn: refused by tbx.py itself")
        rc, out = tbx(pty, "own", "disconnect")
        check(rc == 0 and "@@OWN disconnect rc=1" in out and
              "link down: reason 0x16 (Connection Terminated By Local Host), we ended it "
              "('own disconnect')" in out, "disconnect: LL_TERMINATE_IND acknowledged, reason 0x16")
        rc, out = tbx(pty, "own", "status")
        f = fields(out, "@@OWNLINK")
        check(rc == 0 and f.get("up") == "0" and f.get("reason") == "16" and f.get("why") == "local" and
              "own status: last link with 12:34:56:78:9a:bc" in out and "ended: reason 0x16" in out,
              "status after the disconnect: the last link and why it ended")
        raw_lines(pty, ["@@SIM CENTRAL idle:3,version,idle:2,feature,idle:2,length,idle:2,mtu,idle:3,"
                        "ping,idle:3,enc,idle:3,terminate"])
        rc, out = tbx(pty, "own", "adv", "200", "--conn", "--seconds", "3")
        check(rc == 0 and "central -> LL_VERSION_IND 09ffff3412" in out and
              "-> central LL_VERSION_IND 08ffff4120" in out and
              "-> central LL_FEATURE_RSP 2000000000000000" in out and
              "-> central LL_LENGTH_RSP fb004808fb004808" in out and
              "central -> data LLID 2, 7 bytes: 0300040002f700" in out and
              "-> central LL_PING_RSP" in out and "-> central LL_REJECT_IND 1a" in out and
              "link down: reason 0x13 (Remote User Terminated Connection), the central ended it" in out,
              "adv --conn again: version, features, length, an ATT request, ping, a refused "
              "encryption and the central's termination, decoded")
        rc, out = tbx(pty, "own", "stop")
        check(rc == 0, "stop")
        raw_lines(pty, ["@@SIM CENTRALOFF"])
    finally:
        fd = os.open(pty, os.O_RDWR | os.O_NOCTTY)
        os.write(fd, b"@@SIM END\n")
        os.close(fd)
        try:
            stats, _ = sim.communicate(timeout=10)
        except subprocess.TimeoutExpired:
            sim.kill()
            stats = ""
    print("     | " + stats.strip())
    f = dict(w.split("=", 1) for w in stats.split() if "=" in w)
    check(f.get("gated") == "0" and f.get("rf_after") == "0" and f.get("isr_logs") == "0",
          "simulator: no access with the clock gated, no RF access after M19, no log from the "
          "handler")
    print("== tools/bench/ablate.py --dry-run (no hardware, no files)")
    with tempfile.TemporaryDirectory() as td:
        out_dir = Path(td) / "result"
        r = subprocess.run([sys.executable, "-I", str(ABLATE), "--dry-run", "--ids", "b4,C11,D13",
                            "--port", "/dev/null-not-opened", "--out", str(out_dir)],
                           capture_output=True, text=True, timeout=30)
        for line in (r.stdout + r.stderr).splitlines():
            print("     | " + line)
        check(r.returncode == 0 and "the baseline, then 3" in r.stdout and
              all(f"[{i}]" in r.stdout for i in ("none", "B4", "C11", "D13")) and
              "tbx.py own start --skip B4" in r.stdout and "own scan 10 10 --name MyTimeBox "
              "--seconds 15" in r.stdout and "bluetoothctl --timeout 12 scan le" in r.stdout,
              "dry run: exit 0, the baseline and the three rows planned with their commands")
        check(not out_dir.exists(), "dry run: nothing written")
        r = subprocess.run([sys.executable, "-I", str(ABLATE), "--dry-run"], capture_output=True,
                           text=True, timeout=30)
        check(r.returncode == 0 and "every row of own steps" in r.stdout, "dry run without --ids")
        r = subprocess.run([sys.executable, "-I", str(ABLATE), "--dry-run", "--ids", "B4,,x"],
                           capture_output=True, text=True, timeout=30)
        check(r.returncode == 2 and "--ids" in r.stderr, "dry run: a bad --ids is refused")
    print(f"\n{'FAILED' if failures else 'all tbx own checks passed'}: {failures} failure(s)")
    return 1 if failures else 0


if __name__ == "__main__":
    sys.exit(main())
