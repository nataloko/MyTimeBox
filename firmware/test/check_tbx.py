#!/usr/bin/env -S uv run --script
# /// script
# requires-python = ">=3.9"
# dependencies = []
# ///
"""End to end test of tools/tbx.py without hardware: tbx.py talks over a
pseudo terminal to build/host_cmd, which runs the firmware's own command
code (platform/cmdline.c, app/commands.c, drivers/rtc.c, anabus.c,
hwlogic.c) against an emulated analog die with an RTC (test/host_cmd.c).

Scenarios: GETTIME and STATUS before the RTC was ever set (not a valid
time), with the Bluetooth stage 0 figures (@@IRQ, @@DIAG) before the
STATUS line, BTDUMP (registers in order, the BB and RF registers gated
with the radio off, the analog register over the emulated bus), time-sync (the emulated RTC must then hold the host's local time
within 2 s, written through frames with a correct CRC4 and the bus
enable bit), GETTIME after it, KEYLOG on and off, log, the alarms of plan
12 (app/alarm.c: list, set with day names and masks, ring, snooze, stop, off, bad
arguments, the RTC alarm registers written, read back and cleared on the
emulated die, before the time is set refused), raw command lines
with bad arguments and unknown words, and tbx.py against a port that
never answers (retries, then exit code 1).

Usage: check_tbx.py   (after building build/host_cmd)
Exit code 0 when everything passes.
"""
import os
import re
import subprocess
import sys
import time
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
SIM = ROOT / "firmware" / "build" / "host_cmd"
TBX = ROOT / "tools" / "tbx.py"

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


def raw_lines(pty, lines, wait=1.0):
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


def raw_timed(pty, lines, wait):
    """Like raw_lines, but each reply line with the seconds since the write."""
    fd = os.open(pty, os.O_RDWR | os.O_NOCTTY | os.O_NONBLOCK)
    try:
        t0 = time.monotonic()
        for ln in lines:
            os.write(fd, ln.encode() + b"\n")
        buf, out, end = b"", [], t0 + wait
        while time.monotonic() < end:
            try:
                buf += os.read(fd, 4096)
            except BlockingIOError:
                time.sleep(0.01)
                continue
            while b"\n" in buf:
                ln, _, buf = buf.partition(b"\n")
                ln = ln.decode("ascii", "replace").strip()
                if ln.startswith("@@"):
                    out.append((time.monotonic() - t0, ln))
        return out
    finally:
        os.close(fd)


def fields(line):
    return dict(w.split("=", 1) for w in line.split() if "=" in w)


def local_s(text):
    return time.mktime(time.strptime(text, "%Y-%m-%d %H:%M:%S"))


def main():
    sim = subprocess.Popen([str(SIM)], stdin=subprocess.PIPE, stdout=subprocess.PIPE,
                           stderr=subprocess.PIPE, text=True)
    first = sim.stdout.readline().split()
    if len(first) != 2 or first[0] != "PTY":
        sim.kill()
        raise SystemExit(f"host_cmd did not start: {first}")
    pty = first[1]
    try:
        print("== before the RTC was set")
        rc, out = tbx(pty, "gettime")
        check(rc == 0 and "@@GETTIME " in out and "rtc=invalid" in out and
              "clock=none" in out, "gettime: rtc=invalid, clock=none")
        rc, out = tbx(pty, "status")
        check(rc == 0 and "@@STATUS up=" in out and "bat=3987mV" in out and "pct=80" in out
              and "charger=1" in out and "key=-" in out and "time=none" in out and
              "build=" in out and "page=clock" in out and "bright=40" in out,
              "status: all fields")
        check("@@IRQ 19 count=12 max=4us" in out and "@@IRQ 20 count=24000 max=9us" in out
              and "@@IRQ 0 " not in out, "status: @@IRQ lines for the lines that ran")
        check("@@DIAG svcstk=2216/7352 irqstk=168/876 canaries=ok critmax=812us "
              "critat=00203457 flashmax=1046us irqoffmax=1046us isrmax=9us isrline=20 "
              "entrymax=11us\n" in out, "status: @@DIAG line (no bt= since plan 20 M8.4)")
        check("status: stacks svc 2216/7352 irq 168/876 bytes" in out and
              "IRQ line count/longest: 19 12/4us, 20 24000/9us" in out,
              "status: figures summarised")

        print("== btdump (Bluetooth stage 0)")
        rc, out = tbx(pty, "btdump")
        # tbx.py prints each @@BTREG line as "btdump: <name> 0x<addr> <value>"
        regs = [ln.split()[1:] for ln in out.splitlines() if ln.startswith("btdump: ")
                and len(ln.split()) == 4]
        want = ["chip_id", "clk_gate2", "ana_bus", "ana_c8", "pmu_cc", "ana_reg_f",
                "irq_mask", "irq_status", "bb_0000", "bb_clock", "rf_00", "rf_10", "rf_14",
                "rf_3c"]
        check(rc == 0 and [r[0] for r in regs] == want, f"btdump: registers in order {want}")
        gated = [r[0] for r in regs if r[2] == "gated"]
        check(gated == ["bb_0000", "bb_clock", "rf_00", "rf_10", "rf_14", "rf_3c"],
              f"btdump: BB and RF registers gated (not read) with the radio off: {gated}")
        check(["clk_gate2", "0x00400010", "5a1a0010"] in regs and
              ["ana_reg_f", "0x0000000f", "00000000"] in regs,
              "btdump: values, analog reg 0xF read over the emulated bus")
        check("@@BTDUMP regs=14 aborts=0 gated=6 radio=off" in out,
              "btdump: summary line")

        print("== bt (Bluetooth stage 1): tools/tbx.py against the firmware's own code")
        rc, out = tbx(pty, "bt", "cmd", "reset")
        check(rc != 0 and "@@ERR bt off" in out and "tbx.py bt init" in out,
              "bt cmd with the radio off: refused, hint to run bt init")
        rc, out = tbx(pty, "bt", "init")
        check(rc == 0 and "bt init: ok" in out and "trim 7655" in out, "bt init: ok, trim 7655")
        rc, out = tbx(pty, "bt", "cmd", "read_bd_addr")
        check(rc == 0 and "BD_ADDR 02:00:00:0a:f3:77" in out,
              "bt cmd before Reset: answered (our controller needs no Reset first)")
        rc, out = tbx(pty, "bt", "cmd", "reset")
        check(rc == 0 and "status 00" in out, "bt cmd reset: status 00")
        rc, out = tbx(pty, "bt", "cmd", "read_bd_addr")
        check(rc == 0 and "BD_ADDR 02:00:00:0a:f3:77" in out, "bt cmd read_bd_addr: our address")
        rc, out = tbx(pty, "bt", "cmd", "read_local_version")
        check(rc == 0 and "LMP version 8" in out and "0xffff" in out and "0x2041" in out,
              "bt cmd read_local_version: decoded (our controller: 4.2, company 0xffff, 0x2041)")
        rc, out = tbx(pty, "bt", "cmd", "le_encrypt")
        check(rc == 0 and "2e2b34ca59fa4c883b2c8aefd44be966" in out, "bt cmd le_encrypt: AES zero")
        table = Path(os.environ.get("TMPDIR", "/tmp")) / f"check_tbx_probe_{os.getpid()}.md"
        rc, out = tbx(pty, "bt", "probe", "--out", str(table), timeout=120)
        rows = table.read_text().count("\n| 0x") if table.exists() else 0
        check(rows >= 25 and "MATCHES" in out, f"bt probe: table written ({rows} rows), "
              "LE_Encrypt checked")
        table.unlink(missing_ok=True)
        # our controller does not know the four scan type and activity commands of DISCOVERABLE (status 01)
        for p, fail in (("discoverable", 4), ("adv", 0)):
            rc, out = tbx(pty, "bt", "preset", p)
            check("done ok=" in out and f"fail={fail}" in out, f"bt preset {p}: done, {fail} unknown to our controller")
        rc, out = tbx(pty, "bt", "stats")
        check(rc == 0 and "on=1" in out, "bt stats: radio on")
        rc, out = tbx(pty, "btdump")
        check(rc == 0 and "radio=on" in out and "gated=0" in out and "7655" in out,
              "btdump with the radio on: BB and RF read, rf_3c 7655")
        rc, out = tbx(pty, "bt", "off")
        check(rc == 0 and "@@BT off" in out, "bt off")

        print("== alarm rtc before the time is set (plan 12)")
        rc, out = tbx(pty, "alarm", "rtc", "07:00")
        check(rc == 1 and "@@ALARM err notime" in out and "time-sync" in out,
              "alarm rtc without a valid time: refused, hint to time-sync")

        print("== time-sync")
        rc, out = tbx(pty, "-v", "time-sync")
        check(rc == 0 and "time-sync: set " in out, "time-sync exit 0")
        rc, out = tbx(pty, "gettime")
        host = time.time()
        reply = next((ln.strip() for ln in out.splitlines() if ln.startswith("@@GETTIME")), "")
        parts = reply.split()
        ok = len(parts) > 2 and "rtc=ok" in reply
        dev = local_s(parts[1] + " " + parts[2]) if ok else 0
        check(ok and abs(dev - host) <= 2, f"gettime after sync: RTC {parts[1:3]} "
              f"vs host local time ({dev - host:+.1f} s)")
        clock = next((p.split("=", 1)[1] for p in parts if p.startswith("clock=")), "none")
        check(clock != "none", f"software clock set by TIME: {clock}")

        print("== keylog and log")
        rc, out = tbx(pty, "keylog", "1")
        check(rc == 0 and "@@KEYLOG on 1 s" in out and "keys: learn adc" in out,
              "keylog 1: reply and learning lines")
        rc, out = tbx(pty, "keylog", "0")
        check(rc == 0 and "@@KEYLOG off" in out, "keylog 0: off")
        rc, out = tbx(pty, "log", "--seconds", "1.5")
        check(rc == 0 and "hb: sim up" in out, "log: heartbeat lines")

        print("== slot (plan 11): the command and the guard on the flash writes")
        rc, out = tbx(pty, "slot")
        check(rc == 0 and "@@SLOT running=B off=009e0000 other=007a0000 progb=yes trial=1/3 "
              "gen=2 build=sim-1 by=hand" in out and "slot: running B (009e0000), other slot "
              "007a0000, slot B in the file table: yes, trial 1/3 (generation 2, by hand), "
              "build sim-1" in out, "slot: the reply line and its summary")
        for what in ("setup", "swap"):
            rc, out = tbx(pty, "slot", what)
            check(rc == 1 and "add --yes" in out and "@@SLOT" not in out,
                  f"slot {what} without --yes: refused by the tool, nothing sent")
        rc, out = tbx(pty, "slot", "setup", "--yes")
        check(rc == 0 and "@@SLOT setup ok" in out and "slot B is in the file table" in out,
              "slot setup --yes: sent, reply printed")
        rc, out = tbx(pty, "slot", "swap", "--yes")
        check(rc == 0 and "@@SLOT swap ok" in out and "reboots into the other slot" in out,
              "slot swap --yes: sent, reply printed")

        print("== alarm (plan 12): tools/tbx.py against app/alarm.c")
        rc, out = tbx(pty, "alarm")
        check(rc == 0 and "@@ALARM n=1 on=0 time=00:00 days=0 sound=0 vol=0 snooze=9 times=0 set=1" in out and
              "alarm 2: off 00:00, once, sound 0 (the beep), volume 0, snooze 9 min, no limit" in out and
              "@@ALARM n=10 on=0 time=00:00 days=0 sound=0 vol=0 snooze=0 times=0 set=0" in out and
              "alarm 10: free" in out and "alarm: idle; next: none" in out,
              "alarm: the alarms (1 and 2 in use, off; 3..10 free), idle, no next")
        rc, out = tbx(pty, "alarm", "set", "1", "6:45", "weekdays", "8", "20")
        check(rc == 0 and "@@ALARM ok" in out, "alarm set 1 6:45 weekdays 8 20: ok")
        rc, out = tbx(pty, "alarm", "set", "2", "07:00", "5", "0", "100")
        check(rc == 0 and "@@ALARM ok" in out, "alarm set 2 with a mask: ok")
        rc, out = tbx(pty, "alarm")
        check(rc == 0 and "@@ALARM n=1 on=1 time=06:45 days=31 sound=8 vol=20" in out and
              "alarm 1: on  06:45, Monday to Friday, sound 8 (stock 8), volume 20, snooze 9 min, no limit" in out and
              "alarm 2: on  07:00, Mon Wed, sound 0 (the beep), volume 100" in out and
              "alarm: idle; next: alarm " in out, "alarm: both decoded, the next one named")
        rc, out = tbx(pty, "alarm", "sounds")
        check(rc == 0 and "@@SOUNDS" not in out and "alarm sounds: 12 sounds, default 8, list stock" in out and
              "  0  the beep" in out and "  1  stock 1  (VOICE entry 34, 1034 bytes)" in out and
              "  8  stock 8  (VOICE entry 39, 1039 bytes)  [default]" in out and
              "  12 stock 12  (VOICE entry 42, 1042 bytes)" in out,
              "alarm sounds (stock list): count, default, the names, the beep")
        rc, out = tbx(pty, "alarm", "set", "1", "06:45", "every", "13", "20")
        check(rc == 1 and "alarm: bad arguments" in out,
              "alarm set with sound 13 on the stock list: refused by the unit (@@ALARM err args), exit 1")
        rc, out = tbx(pty, "alarm", "set", "1", "06:45", "every", "12", "20")
        check(rc == 0 and "@@ALARM ok" in out, "alarm set with sound 12 on the stock list: ok")
        rc, out = tbx(pty, "alarm", "set", "1", "6:45", "weekdays", "8", "20")
        check(rc == 0 and "@@ALARM ok" in out, "alarm set 1 6:45 weekdays 8 20 again: ok")
        rc, out = tbx(pty, "alarm", "ring", "2")
        check(rc == 0 and "@@ALARM ok" in out, "alarm ring 2: ok")
        rc, out = tbx(pty, "alarm")
        check(rc == 0 and "@@ALARM state=ringing 2 next=" in out and "alarm: ringing 2;" in out,
              "alarm: ringing 2")
        rc, out = tbx(pty, "alarm", "snooze")
        check(rc == 0 and "@@ALARM ok" in out, "alarm snooze (plan 18): ok")
        rc, out = tbx(pty, "alarm")
        check(rc == 0 and "@@ALARM state=paused 2 until " in out and " snoozed=1" in out and
              "alarm: paused 2 until " in out and "; snoozes so far: 1" in out,
              "alarm: snoozed, paused 2 until a time, one snooze")
        rc, out = tbx(pty, "alarm", "snooze")
        check(rc == 1 and "@@ALARM err notringing" in out and "nothing to snooze" in out,
              "alarm snooze while paused: none rings, exit 1")
        rc, out = tbx(pty, "alarm", "ring", "2")
        check(rc == 0 and "@@ALARM ok" in out, "alarm ring 2 again: ok")
        rc, out = tbx(pty, "alarm", "stop")
        check(rc == 0 and "@@ALARM ok" in out, "alarm stop: ok")
        rc, out = tbx(pty, "alarm", "stop")
        check(rc == 1 and "@@ALARM err idle" in out and "nothing rings" in out,
              "alarm stop again: nothing rings, exit 1")
        rc, out = tbx(pty, "alarm", "snooze")
        check(rc == 1 and "@@ALARM err notringing" in out, "alarm snooze when idle: exit 1")
        rc, out = tbx(pty, "alarm", "off", "1")
        check(rc == 0 and "@@ALARM ok" in out, "alarm off 1: ok")
        rc, out = tbx(pty, "alarm")
        check(rc == 0 and "@@ALARM n=1 on=0 time=06:45" in out and "alarm 1: off 06:45" in out,
              "alarm: 1 off, its time kept")
        # plan 24: alarms 3..10, the snooze pair, clear, nosnooze
        rc, out = tbx(pty, "alarm", "set", "10", "05:30", "weekend", "3", "40", "3", "2")
        check(rc == 0 and "@@ALARM ok" in out, "alarm set 10 with a snooze of 3 min, 2 times: ok")
        rc, out = tbx(pty, "alarm", "set", "7", "05:40", "every", "0", "40", "0", "0")
        check(rc == 0 and "@@ALARM ok" in out, "alarm set 7 with the snooze off: ok")
        rc, out = tbx(pty, "alarm")
        check(rc == 0 and "@@ALARM n=10 on=1 time=05:30 days=96 sound=3 vol=40 snooze=3 times=2 set=1" in out and
              "alarm 10: on  05:30, Saturday and Sunday, sound 3 (stock 3), volume 40, snooze 3 min, at most 2 times"
              in out and "alarm 7: on  05:40, every day, sound 0 (the beep), volume 40, snooze off" in out,
              "alarm: 10 and 7 with their snooze")
        rc, out = tbx(pty, "alarm", "set", "10", "05:35", "weekend", "3", "40")
        rc, out = tbx(pty, "alarm")
        check("@@ALARM n=10 on=1 time=05:35 days=96 sound=3 vol=40 snooze=3 times=2 set=1" in out,
              "alarm set without the snooze pair: the snooze kept")
        rc, out = tbx(pty, "alarm", "ring", "7")
        rc, out = tbx(pty, "alarm", "snooze")
        check(rc == 1 and "@@ALARM err nosnooze" in out and "snooze is off or used up" in out,
              "alarm snooze with the snooze off: @@ALARM err nosnooze, exit 1")
        rc, out = tbx(pty, "alarm")
        check("@@ALARM state=ringing 7 " in out, "alarm: 7 rings on")
        rc, out = tbx(pty, "alarm", "clear", "7")
        check(rc == 0 and "@@ALARM ok" in out, "alarm clear 7: ok")
        rc, out = tbx(pty, "alarm", "clear", "10")
        rc, out = tbx(pty, "alarm")
        check(rc == 0 and "@@ALARM state=idle " in out and "alarm 7: free" in out and "alarm 10: free" in out and
              "@@ALARM n=7 on=0 time=07:00 days=31 sound=8 vol=39 snooze=9 times=0 set=0" in out,
              "alarm clear: the ring over, 7 and 10 free with their defaults")
        for bad in (["set", "11", "06:45", "every", "0", "0"], ["set", "1", "25:00", "every", "0", "0"],
                    ["set", "1", "06:45", "every", "0", "0", "61", "0"], ["set", "1", "06:45", "every", "0", "0", "9", "16"],
                    ["set", "1", "06:45", "every", "0", "0", "9"], ["clear"], ["clear", "0"], ["clear", "11"],
                    ["set", "1", "06:45", "sometimes", "0", "0"], ["set", "1", "06:45", "128", "0", "0"],
                    ["set", "1", "06:45", "every", "33", "0"], ["set", "1", "06:45", "every", "0", "101"],
                    ["sounds", "1"], ["off"], ["ring", "0"], ["stop", "1"], ["snooze", "1"], ["rtc", "7"],
                    ["now"]):
            rc, out = tbx(pty, "alarm", *bad)
            check(rc == 2 and "@@ALARM" not in out, f"alarm {' '.join(bad)}: refused by the tool (exit 2)")
        rc, out = tbx(pty, "alarm", "rtc", "07:00")
        f = fields(next((ln for ln in out.splitlines() if ln.startswith("@@ALARM rtc")), ""))
        regs = f.get("regs", "").split(",")
        check(rc == 0 and "@@ALARM rtc ok" in out and f.get("on") == "1" and len(regs) == 3 and
              regs[0] == "2000" and int(regs[1], 16) & 0x1F == 7 and int(regs[2], 16) >> 13 == 1 and
              "alarm rtc: registers 3..5" in out and " 07:00" in out,
              f"alarm rtc 07:00: written, read back, bit 13 set, 07:00 decoded ({f.get('regs')})")
        year = (int(regs[2], 16) >> 4 & 0x7F) if len(regs) == 3 and regs[2] else -1
        rc, out = tbx(pty, "alarm", "rtc", "07:00", "--stock-year")
        f = fields(next((ln for ln in out.splitlines() if ln.startswith("@@ALARM rtc")), ""))
        regs = f.get("regs", "").split(",")
        check(rc == 0 and len(regs) == 3 and regs[2] and (int(regs[2], 16) >> 4 & 0x7F) == year + 20,
              f"alarm rtc --stock-year: the year field 20 more (minus 1980): {f.get('regs')}")
        rc, out = tbx(pty, "alarm", "rtc", "off")
        check(rc == 0 and "@@ALARM rtc ok regs=0000,0000,0000 on=0" in out, "alarm rtc off: cleared")
        rc, out = tbx(pty, "alarm", "rtc")
        check(rc == 0 and "@@ALARM rtc ok regs=0000,0000,0000" in out, "alarm rtc: read only")

        print("== plan 13: info, bright, hour12, colour, anim (both links run these)")
        rc, out = tbx(pty, "bright", "9")
        check(rc == 0 and "@@BRIGHT ok 9" in out, "bright 9: @@BRIGHT ok 9")
        rc, out = tbx(pty, "hour12", "1")
        check(rc == 0 and "@@HOUR12 ok 1" in out, "hour12 1: @@HOUR12 ok 1")
        rc, out = tbx(pty, "colour", "4")
        check(rc == 0 and "@@COLOUR ok hour=0060FF minute=FFFFFF" in out,
              "colour 4: the hour blue, the minute white")
        rc, out = tbx(pty, "colour", "0")
        check(rc == 0 and "@@COLOUR ok hour=auto minute=FFFFFF" in out,
              "colour 0 (by the hour): hour auto")
        rc, out = tbx(pty, "colour")
        check(rc == 0 and "@@COLOUR ok hour=auto minute=FFFFFF" in out, "colour alone: the same, no change")
        rc, out = tbx(pty, "colour", "minute", "ff8000")
        check(rc == 0 and "@@COLOUR ok hour=auto minute=FF8000" in out, "colour minute ff8000")
        rc, out = tbx(pty, "colour", "hour", "00ff7F")
        check(rc == 0 and "@@COLOUR ok hour=00FF7F minute=FF8000" in out, "colour hour 00ff7F")
        rc, out = tbx(pty, "colour", "hour", "auto")
        check(rc == 0 and "@@COLOUR ok hour=auto minute=FF8000" in out, "colour hour auto")
        rc, out = tbx(pty, "colour", "minute", "auto")
        check(rc == 0 and "@@COLOUR ok hour=auto minute=auto" in out, "colour minute auto")
        rc, out = tbx(pty, "colour", "minute", "3")
        check(rc == 0 and "@@COLOUR ok hour=auto minute=00FF00" in out, "colour minute 3: preset 3 (green) as RGB")
        rc, out = tbx(pty, "colour", "hour", "0")
        check(rc == 0 and "@@COLOUR ok hour=auto minute=00FF00" in out, "colour hour 0: auto")
        rc, out = tbx(pty, "colour", "2")
        check(rc == 0 and "@@COLOUR ok hour=FF0000 minute=00FF00" in out, "colour 2: the hour red, the minute kept")
        rc, out = tbx(pty, "font")
        check(rc == 0 and "@@FONT font=0 name=classic count=5" in out, "font alone: classic")
        for n, name in enumerate(("classic", "bold", "slim", "rounded", "segment")):
            rc, out = tbx(pty, "font", str(n))
            check(rc == 0 and f"@@FONT font={n} name={name} count=5" in out, f"font {n}: {name}")
        rc, out = tbx(pty, "info")
        f = fields(next((ln.strip() for ln in out.splitlines() if ln.startswith("@@INFO")), ""))
        check(f.get("hourc") == "FF0000" and f.get("minc") == "00FF00" and f.get("font") == "4" and
              f.get("colour") == "2", "info: hourc, minc, font and the old colour (hour preset 2)")
        check("hour colour FF0000, minute colour 00FF00, font 4" in out, "info: summarised with the colours")
        tbx(pty, "colour", "0")
        tbx(pty, "colour", "minute", "ffffff")
        tbx(pty, "font", "0")
        rc, out = tbx(pty, "info")
        line = next((ln.strip() for ln in out.splitlines() if ln.startswith("@@INFO")), "")
        f = fields(line)
        check(rc == 0 and re.fullmatch(
            r"@@INFO build=\S+ slot=[AB?] trial=\S+ bat=\d+ pct=\d+ chg=[01] charging=[01] vol=\d+ "
            r"bright=\d+ hour12=[01] colour=[0-6] mode=(?:clock|anim|text) "
            r"time=(?:\d{4}-\d\d-\d\dT\d\d:\d\d:\d\d|none) alarms=[01]{10} "
            r"hourc=(?:auto|[0-9A-F]{6}) minc=(?:auto|[0-9A-F]{6}) font=[0-4] "
            r"bauto=[01] bnight=\d+ bfrom=\d{4} bto=\d{4} autoconn=[01] bd=[0-9A-F]{2}(?::[0-9A-F]{2}){5} "
            r"name=TimeBox-Dev(?:-[0-9A-F]{4})?",
            line) is not None,
            f"info: the line in its form: {line}")
        check(f.get("build") == "unknown" and f.get("slot") == "B" and f.get("trial") == "1/3" and
              f.get("bat") == "3987" and f.get("pct") == "80" and f.get("chg") == "1" and
              f.get("charging") == "1" and f.get("bright") == "9" and f.get("hour12") == "1" and
              f.get("colour") == "0" and f.get("mode") == "clock" and f.get("alarms") == "0100000000" and
              f.get("autoconn") == "1" and f.get("bd") == "02:00:00:01:12:34",
              "info: the fields (alarm 1 off, alarm 2 on; the settings just set; auto connect on; plan 25: "
              "bd, the classic address as Android prints it)")
        check("info: auto connect on" in out and "info: Bluetooth address 02:00:00:01:12:34" in out,
              "info: auto connect and the address summarised")
        dev = local_s(f.get("time", "x").replace("T", " ")) if "T" in f.get("time", "") else 0
        check(abs(dev - time.time()) <= 2, f"info: time is the software clock: {f.get('time')}")
        check("info: build unknown, slot B (trial 1/3); battery 3987 mV 80 %, charger plugged, "
              "charging; volume 0, brightness 9, 12 h, clock colour 0, mode clock; time " in out and
              "10 alarms, on: 2;" in out, "info: summarised")
        rc, out = tbx(pty, "anim", "next")
        check(rc == 1 and "@@ANIM err noanim" in out and "no animations" in out,
              "anim next without animations: @@ANIM err noanim, exit 1 (test/host_store.c has them)")
        for bad in (["bright", "0"], ["bright", "16"], ["hour12", "2"], ["colour", "7"],
                    ["colour", "hour"], ["colour", "hour", "12"], ["colour", "hour", "12345"],
                    ["colour", "auto"], ["colour", "second", "auto"], ["colour", "hour", "gg0000"],
                    ["colour", "123456"], ["font", "5"], ["font", "-1"], ["anim", "up"]):
            rc, out = tbx(pty, *bad)
            check(rc == 2 and "@@" not in out, f"{' '.join(bad)}: refused by the tool (exit 2)")
        got = raw_lines(pty, ["@@TBX BRIGHT 0", "@@TBX BRIGHT 16", "@@TBX HOUR12 2", "@@TBX COLOUR 7",
                              "@@TBX ANIM UP", "@@TBX INFO NOW", "@@TBX COLOUR HOUR 12", "@@TBX COLOUR SECOND AUTO",
                              "@@TBX COLOUR MINUTE 12345G", "@@TBX FONT 5", "@@TBX FONT X",
                              "@@TBX FONT 1 2", "@@TBX BRIGHT 15"])
        check(got == ["@@ERR args BRIGHT", "@@ERR args BRIGHT", "@@ERR args HOUR12",
                      "@@ERR args COLOUR", "@@ERR args ANIM", "@@ERR args INFO", "@@ERR args COLOUR",
                      "@@ERR args COLOUR", "@@ERR args COLOUR", "@@ERR args FONT", "@@ERR args FONT",
                      "@@ERR args FONT", "@@BRIGHT ok 15"],
              f"raw: bad arguments refused by the firmware, BRIGHT 15 taken: {got}")

        print("== plan 21: holiday, music display, visualiser, face, loudness, settings backup")
        import datetime
        today = datetime.date.today()
        d1, d3, y = (str(today + datetime.timedelta(days=n)) for n in (1, 3, -1))
        rc, out = tbx(pty, "alarm", "holiday")
        check(rc == 0 and "@@HOLIDAY off" in out and "alarm holiday: none" in out, "alarm holiday: none set")
        rc, out = tbx(pty, "alarm", "holiday", d1, d3)
        check(rc == 0 and f"@@HOLIDAY from={d1} to={d3} alarms=1,2,3,4,5,6,7,8,9,10" in out and
              f"alarm holiday: {d1} to {d3} (both included), every alarm" in out,
              "alarm holiday FROM TO: every alarm (the default)")
        rc, out = tbx(pty, "alarm", "holiday", d1, d3, "3,10")
        check(rc == 0 and f"@@HOLIDAY from={d1} to={d3} alarms=3,10" in out and "alarms 3 and 10" in out,
              "alarm holiday FROM TO 3,10 (plan 24)")
        rc, out = tbx(pty, "alarm", "holiday", d1, d3, "all")
        check(rc == 0 and f"@@HOLIDAY from={d1} to={d3} alarms=1,2,3,4,5,6,7,8,9,10" in out, "alarm holiday FROM TO all")
        rc, out = tbx(pty, "alarm", "holiday", d1, d1, "2")
        check(rc == 0 and f"@@HOLIDAY from={d1} to={d1} alarms=2" in out and "alarm 2" in out,
              "alarm holiday FROM TO 2: alarm 2")
        rc, out = tbx(pty, "alarm", "holiday")
        check(rc == 0 and f"@@HOLIDAY from={d1} to={d1} alarms=2" in out, "alarm holiday alone: shows it")
        rc, out = tbx(pty, "alarm")
        check(rc == 0 and "paused by the holiday" not in out and "holiday=" not in out,
              "alarm: the period starts tomorrow: nothing paused today")
        rc, out = tbx(pty, "alarm", "holiday", str(today), d1, "12")
        check(rc == 0 and "alarms=1,2" in out and "alarms 1 and 2" in out, "alarm holiday from today, 12: alarms 1 and 2")
        rc, out = tbx(pty, "alarm")
        check(rc == 0 and f"holiday={d1}" in out and f"paused by the holiday until {d1}" in out and
              f"the holiday pauses alarms until {d1}" in out,
              "alarm: the holiday covers today: alarm 2 paused, the state line says until when")
        rc, out = tbx(pty, "alarm", "holiday", "off")
        check(rc == 0 and "@@HOLIDAY off" in out, "alarm holiday off")
        for bad in (["alarm", "holiday", d1], ["alarm", "holiday", d3, d1], ["alarm", "holiday", "2026-02-30", "2026-03-05"],
                    ["alarm", "holiday", "2026-12-24", "2027-01-03", "11"], ["alarm", "holiday", "20261224", "20270103"],
                    ["alarm", "holiday", "2026-12-24", "2027-01-03", "1,"], ["alarm", "holiday", "2026-12-24", "2027-01-03", "0"],
                    ["alarm", "holiday", "on"], ["alarm", "holiday", "off", "1"], ["vis", "12"], ["vis", "1", "2"],
                    ["vis", "green"], ["face", "6"], ["face", "night"], ["face", "night", "maybe"], ["face", "1", "2"],
                    ["loudness", "maybe"], ["musicdisp", "bars"], ["settings", "load"], ["settings", "load", "0a0"],
                    ["settings", "load", "zz"], ["settings", "load", "00" * 121], ["autoconn", "maybe"], ["autoconn", "on", "off"], ["settings", "dump", "00"]):
            rc, out = tbx(pty, *bad)
            check(rc == 2 and "@@" not in out, f"{' '.join(bad)}: refused by the tool (exit 2)")
        got = raw_lines(pty, [f"@@TBX ALARM HOLIDAY {d1}", f"@@TBX ALARM HOLIDAY {d3} {d1}",
                              "@@TBX ALARM HOLIDAY 2026-02-30 2026-03-05", f"@@TBX ALARM HOLIDAY {y} {y}",
                              f"@@TBX ALARM HOLIDAY {d1} {d3} 11", f"@@TBX ALARM HOLIDAY {d1} {d3} 12 1",
                              f"@@TBX ALARM HOLIDAY {d1}  {d3}", "@@TBX ALARM HOLIDAY", ])
        check(got == ["@@ALARM err args", "@@ALARM err order", "@@ALARM err date", "@@ALARM err past",
                      "@@ALARM err args", "@@ALARM err args", f"@@HOLIDAY from={d1} to={d3} alarms=1,2,3,4,5,6,7,8,9,10",
                      f"@@HOLIDAY from={d1} to={d3} alarms=1,2,3,4,5,6,7,8,9,10"], f"holiday raw errors, double space ok: {got}")
        tbx(pty, "alarm", "holiday", "off")
        rc, out = tbx(pty, "musicdisp", "vis")
        check(rc == 0 and "@@MUSICDISP vis" in out, "musicdisp vis")
        rc, out = tbx(pty, "settings")
        check("musicdisp=vis" in out, "settings: musicdisp=vis")
        rc, out = tbx(pty, "musicdisp", "anim")
        check(rc == 0 and "@@MUSICDISP anim" in out, "musicdisp anim")
        rc, out = tbx(pty, "musicdisp")
        check(rc == 0 and "@@MUSICDISP anim" in out, "musicdisp alone: shows it")
        rc, out = tbx(pty, "musicdisp", "clock")
        check(rc == 0 and "@@MUSICDISP clock" in out, "musicdisp clock")
        rc, out = tbx(pty, "vis")
        check(rc == 0 and "@@VIS style=0 name=bars count=12 colour=clock" in out, "vis alone: bars, clock colour")
        for n, name in enumerate(("bars", "mirror", "meter", "waterfall", "pulse", "wave", "sunburst",
                                  "fire", "sparks", "ripples", "scope", "equaliser")):
            rc, out = tbx(pty, "vis", str(n))
            check(rc == 0 and f"@@VIS style={n} name={name} count=12 colour=clock" in out, f"vis {n}: {name}")
        rc, out = tbx(pty, "vis", "rainbow")
        check(rc == 0 and "@@VIS style=11 name=equaliser count=12 colour=rainbow" in out, "vis rainbow: the style kept")
        rc, out = tbx(pty, "vis", "2", "clock")
        check(rc == 0 and "@@VIS style=2 name=meter count=12 colour=clock" in out, "vis 2 clock")
        rc, out = tbx(pty, "vis", "3", "rainbow")
        check(rc == 0 and "@@VIS style=3 name=waterfall count=12 colour=rainbow" in out, "vis 3 rainbow")
        rc, out = tbx(pty, "face")
        check(rc == 0 and "@@FACE face=0 name=digits count=6 night=0" in out, "face alone: digits")
        for n, name in enumerate(("digits", "seconds", "date", "analogue", "binary", "night")):
            rc, out = tbx(pty, "face", str(n))
            check(rc == 0 and f"@@FACE face={n} name={name} count=6 night=0" in out, f"face {n}: {name}")
        rc, out = tbx(pty, "face", "night", "on")
        check(rc == 0 and "@@FACE face=5 name=night count=6 night=1" in out, "face night on")
        rc, out = tbx(pty, "face", "2")
        check(rc == 0 and "@@FACE face=2 name=date count=6 night=1" in out, "face 2: the night flag kept")
        rc, out = tbx(pty, "face", "night", "off")
        check(rc == 0 and "@@FACE face=2 name=date count=6 night=0" in out, "face night off")
        rc, out = tbx(pty, "loudness")
        check(rc == 0 and "@@LOUDNESS off" in out, "loudness alone: off")
        rc, out = tbx(pty, "loudness", "on")
        check(rc == 0 and "@@LOUDNESS on" in out, "loudness on")
        rc, out = tbx(pty, "loudness")
        check(rc == 0 and "@@LOUDNESS on" in out, "loudness alone: on")
        # plan 23: auto connect
        rc, out = tbx(pty, "autoconn")
        check(rc == 0 and "@@AUTOCONN on" in out, "autoconn alone: on (the default)")
        rc, out = tbx(pty, "autoconn", "off")
        check(rc == 0 and "@@AUTOCONN off" in out, "autoconn off")
        rc, out = tbx(pty, "info")
        f = fields(next((ln.strip() for ln in out.splitlines() if ln.startswith("@@INFO")), ""))
        check(f.get("autoconn") == "0" and "info: auto connect off" in out, "info: autoconn=0 after autoconn off")
        rc, out = tbx(pty, "autoconn")
        check(rc == 0 and "@@AUTOCONN off" in out, "autoconn alone: off")
        rc, out = tbx(pty, "autoconn", "on")
        check(rc == 0 and "@@AUTOCONN on" in out, "autoconn on")
        got = raw_lines(pty, ["@@TBX AUTOCONN 1", "@@TBX AUTOCONN ON OFF", "@@TBX AUTOCONN MAYBE", "@@TBX AUTOCONN OFF",
                              "@@TBX AUTOCONN ON"])
        check(got == ["@@ERR args AUTOCONN"] * 3 + ["@@AUTOCONN off", "@@AUTOCONN on"], f"autoconn raw lines: {got}")
        got = raw_lines(pty, ["@@TBX MUSICDISP BARS", "@@TBX MUSICDISP CLOCK 1", "@@TBX VIS 12", "@@TBX VIS 1 2",
                              "@@TBX VIS RAINBOW 1", "@@TBX VIS RAINBOW CLOCK", "@@TBX FACE 6", "@@TBX FACE NIGHT",
                              "@@TBX FACE NIGHT ON 1", "@@TBX FACE X", "@@TBX LOUDNESS 1", "@@TBX LOUDNESS ON OFF",
                              "@@TBX SETTINGS LOAD", "@@TBX SETTINGS DUMP 1", "@@TBX SETTINGS NOW"])
        check(got == ["@@ERR args MUSICDISP"] * 2 + ["@@ERR args VIS"] * 4 + ["@@ERR args FACE"] * 4 +
              ["@@ERR args LOUDNESS"] * 2 + ["@@ERR args SETTINGS"] * 3, f"plan 21 bad arguments: {got}")
        # POWER: the reply at once, the action 500 ms later (the simulator's "@@SIMOK power ...")
        got = raw_lines(pty, ["@@TBX POWER", "@@TBX POWER NOW", "@@TBX POWER OFF 1", "@@TBX POWER RESTART OFF"])
        check(got == ["@@ERR args POWER"] * 4, f"power: bad forms refused: {got}")
        got = raw_timed(pty, ["@@TBX POWER OFF", "@@TBX POWER RESTART"], 1.2)
        check([g[1] for g in got] == ["@@POWER off", "@@ERR busy POWER", "@@SIMOK power off"] and
              got[0][0] < 0.3 and 0.4 < got[2][0] < 0.9,
              f"power: off answered at once, a second one refused while pending, the action after about 500 ms: {got}")
        rc, out = tbx(pty, "power", "off")
        check(rc == 0 and "@@POWER off" in out, "power off via tbx.py: accepted again once the first one was done")
        time.sleep(0.9)
        raw_lines(pty, [], 0.1)  # the first one's "@@SIMOK power off" arrived meanwhile
        got = raw_timed(pty, ["@@TBX POWER RESTART"], 1.0)
        check([g[1] for g in got] == ["@@POWER restart", "@@SIMOK power restart"] and got[0][0] < 0.3 and
              0.4 < got[1][0] < 0.9, f"power: restart answered at once, the action after about 500 ms: {got}")
        rc, out = tbx(pty, "power", "off", timeout=2)
        check(rc == 1 and "@@ERR busy POWER" in out, "power: nothing more is accepted after a restart (the device resets)")
        # the backup: dump, change, load it back
        tbx(pty, "face", "4")
        tbx(pty, "vis", "5", "rainbow")
        tbx(pty, "alarm", "set", "1", "06:30", "weekdays", "8", "20")
        rc, out = tbx(pty, "settings", "dump")
        dump = next((ln.strip() for ln in out.splitlines() if ln.startswith("@@SETTINGS dump=")), "")
        h = dump.partition("=")[2]
        check(rc == 0 and re.fullmatch(r"0C(?:[0-9A-F]{2}){119}", h) is not None and
              "settings dump: version 12, 120 bytes" in out, f"settings dump: version 12, 120 bytes of hex: {dump}")
        check(h[108:110] == "01", "settings dump: auto connect 1 at byte 54")
        check(h[88 + 8:88 + 10] == "FF" and h[88 + 10:88 + 12] == "05" and h[88 + 12:88 + 14] == "01" and
              h[88 + 14:88 + 16] == "04" and h[238:240] == "03",
              "settings dump: holiday mask 0x3FF (bytes 48 and 119), style 5, rainbow 1, face 4 at bytes 49 to 51")
        tbx(pty, "face", "1")
        tbx(pty, "vis", "0", "clock")
        tbx(pty, "alarm", "off", "1")
        tbx(pty, "loudness", "off")
        rc, out = tbx(pty, "settings", "load", h.lower())
        check(rc == 0 and "@@SETTINGS ok loaded version 12" in out, "settings load: the dump back (lower case hex)")
        rc, out = tbx(pty, "face")
        check("@@FACE face=4 name=binary" in out, "settings load: the face is back")
        rc, out = tbx(pty, "vis")
        check("@@VIS style=5 name=wave count=12 colour=rainbow" in out, "settings load: the visualiser is back")
        rc, out = tbx(pty, "alarm")
        check("alarm 1: on  06:30" in out, "settings load: alarm 1 is back, on")
        rc, out = tbx(pty, "loudness")
        check("@@LOUDNESS on" in out, "settings load: loudness is back")
        rc, out = tbx(pty, "settings", "dump")
        check(next((ln.strip() for ln in out.splitlines() if ln.startswith("@@SETTINGS dump=")), "") == dump,
              "settings dump again: the same record")
        # a version 9 record (44 bytes, the volume on the vendor curve): converted as at boot
        v9 = "09" + h[2:88]
        v9 = v9[:16] + format(30, "02X") + v9[18:]      # volume 30 (vendor curve) at byte 8
        rc, out = tbx(pty, "settings", "load", v9)
        check(rc == 0 and "@@SETTINGS ok loaded version 9" in out, "settings load: a version 9 record")
        rc, out = tbx(pty, "settings", "dump")
        h2 = next((ln.strip() for ln in out.splitlines() if ln.startswith("@@SETTINGS dump=")), "").partition("=")[2]
        check(h2[:2] == "0C" and h2[16:18] == "1E" and h2[88:108] == "00000000" "FF" "00" "00" "00" "00" "00" and
              h2[108:110] == "01" and h2[238:240] == "03",
              f"settings load: it is encoded as version 12 now, the plan 21 fields at their defaults, auto connect on "
              f"({h2[88:110]})")
        # plan 24: a version 11 backup (55 bytes; its holiday mask byte 1..3) restores
        v11 = "0B" + h[2:96] + "03" + h[98:110]
        rc, out = tbx(pty, "settings", "load", v11)
        check(rc == 0 and "@@SETTINGS ok loaded version 11" in out, "settings load: a version 11 record (55 bytes)")
        # plan 23: a version 10 record (54 bytes, a backup of older firmware) loads with auto connect on
        tbx(pty, "autoconn", "off")
        rc, out = tbx(pty, "settings", "load", "0A" + h[2:108])
        check(rc == 0 and "@@SETTINGS ok loaded version 10" in out, "settings load: a version 10 record")
        rc, out = tbx(pty, "autoconn")
        check(rc == 0 and "@@AUTOCONN on" in out, "settings load: the version 10 record turns auto connect on")
        tbx(pty, "settings", "load", h)
        v8 = "08" + v9[2:]
        got = raw_lines(pty, ["@@TBX SETTINGS LOAD " + v8, "@@TBX SETTINGS DUMP"])
        check(got[0] == "@@SETTINGS ok loaded version 8" and got[1][16 + 16:16 + 18] == "37",
              f"settings load: a version 8 record: the volume 30 converts to 55 (0x37): {got[1][16 + 16:16 + 18]}")
        got = raw_lines(pty, ["@@TBX SETTINGS LOAD 0A", "@@TBX SETTINGS LOAD " + h[:-2], "@@TBX SETTINGS LOAD " + h + "00",
                              "@@TBX SETTINGS LOAD " + "G" + h[1:], "@@TBX SETTINGS LOAD " + h[:-1],
                              "@@TBX SETTINGS LOAD 0D" + h[2:], "@@TBX SETTINGS LOAD " + "0" * 242,
                              "@@TBX SETTINGS LOAD " + h + " 00", "@@TBX SETTINGS LOAD 09" + h[2:]])
        check(got == ["@@SETTINGS err record", "@@SETTINGS err record", "@@SETTINGS err length", "@@SETTINGS err hex",
                      "@@SETTINGS err hex", "@@SETTINGS err record", "@@SETTINGS err length", "@@SETTINGS err hex",
                      "@@SETTINGS err record"], f"settings load refusals: {got}")
        # the longest line: "@@TBX SETTINGS LOAD " and 240 digits is 260 bytes (plan 24); the line reader keeps 287
        long_ok = "@@TBX SETTINGS LOAD " + h
        got = raw_lines(pty, [long_ok, "@@TBX SETTINGS LOAD " + "0" * 267, "@@TBX SETTINGS LOAD " + "0" * 268,
                              "@@TBX SETTINGS DUMP"])
        check(len(long_ok) == 260 and got == ["@@SETTINGS ok loaded version 12", "@@SETTINGS err hex",
                                              "@@SETTINGS dump=" + h],
              f"the longest load is 260 bytes and fits; a line of 287 bytes is read whole (odd digits: err hex), "
              f"288 are dropped: {got}")
        rc, out = tbx(pty, "alarm", "off", "1")
        tbx(pty, "face", "0")
        tbx(pty, "vis", "0", "clock")
        tbx(pty, "loudness", "off")

        print("== raw lines")
        got = raw_lines(pty, ["@@TBX ALARM FOO", "@@TBX ALARM SET 1 06:45 31 8"])
        check(got == ["@@ALARM err args", "@@ALARM err args"], f"alarm raw errors: {got}")
        got = raw_lines(pty, ["garbage line", "@@TBX TIME 2026-02-30 00:00:00", "@@TBX FOO",
                              "@@TBX KEYLOG 99999", "@@TBX GETTIME extra"])
        check(got == ["@@ERR args TIME", "@@ERR unknown FOO", "@@ERR args KEYLOG",
                      "@@ERR args GETTIME"], f"error replies: {got}")
        got = raw_lines(pty, ["@@TBX TIME 2030-01-02 03:04:05"])
        check(got == ["@@TIME ok 2030-01-02 03:04:05"], f"TIME by hand: {got}")
        rc, out = tbx(pty, "time-sync")
        check(rc == 0, "time-sync again")

        print("== plan 16 D9: automatic brightness by the time of day")
        rc, out = tbx(pty, "bright", "auto")
        check(rc == 0 and "@@BRIGHT auto=0 day=15 night=1 from=2200 to=0700 now=15" in out,
              "bright auto: the state, off, day 15 (the last BRIGHT), defaults 22:00 to 07:00")
        rc, out = tbx(pty, "info")
        f = fields(next((ln.strip() for ln in out.splitlines() if ln.startswith("@@INFO")), ""))
        check(f.get("bauto") == "0" and f.get("bnight") == "1" and f.get("bfrom") == "2200" and
              f.get("bto") == "0700" and "automatic brightness off, night level 1 from 22:00 to 07:00" in out,
              "info: bauto, bnight, bfrom, bto and the summary")
        rc, out = tbx(pty, "bright", "times", "2300", "0630")
        check(rc == 0 and "@@BRIGHT auto=0 day=15 night=1 from=2300 to=0630 now=15" in out, "bright times 2300 0630")
        rc, out = tbx(pty, "bright", "night", "3")
        check(rc == 0 and "@@BRIGHT auto=0 day=15 night=3 from=2300 to=0630 now=15" in out, "bright night 3")
        rc, out = tbx(pty, "bright", "auto", "on")
        check(rc == 0 and "@@BRIGHT auto=1 day=15 night=3 from=2300 to=0630 now=" in out, "bright auto on")
        got = raw_lines(pty, ["@@TBX TIME 2026-11-15 23:30:00", "@@TBX BRIGHT AUTO",
                              "@@TBX BRIGHT 5", "@@TBX BRIGHT AUTO"])
        check(got == ["@@TIME ok 2026-11-15 23:30:00",
                      "@@BRIGHT auto=1 day=15 night=3 from=2300 to=0630 now=3", "@@BRIGHT ok 5",
                      "@@BRIGHT auto=1 day=15 night=5 from=2300 to=0630 now=5"],
              f"23:30, auto on: now is the night level; BRIGHT 5 sets the night level: {got}")
        got = raw_lines(pty, ["@@TBX TIME 2026-11-15 06:29:59", "@@TBX BRIGHT AUTO",
                              "@@TBX TIME 2026-11-15 06:30:00", "@@TBX BRIGHT AUTO",
                              "@@TBX BRIGHT 9", "@@TBX BRIGHT AUTO"])
        check(got[1] == "@@BRIGHT auto=1 day=15 night=5 from=2300 to=0630 now=5" and
              got[3] == "@@BRIGHT auto=1 day=15 night=5 from=2300 to=0630 now=15" and
              got[4:] == ["@@BRIGHT ok 9", "@@BRIGHT auto=1 day=9 night=5 from=2300 to=0630 now=9"],
              f"06:29 night, 06:30 day; BRIGHT 9 by day sets the day level: {got}")
        got = raw_lines(pty, ["@@TBX BRIGHT TIMES 1200 1200", "@@TBX BRIGHT TIMES 0100 0500",
                              "@@TBX BRIGHT AUTO OFF"])
        check(got[0].endswith("from=1200 to=1200 now=9") and got[1].endswith("from=0100 to=0500 now=9") and
              got[2] == "@@BRIGHT auto=0 day=9 night=5 from=0100 to=0500 now=9",
              f"equal times: no night; a night inside the day; auto off: {got}")
        got = raw_lines(pty, ["@@TBX BRIGHT AUTO ON", "@@TBX BRIGHT AUTO 1", "@@TBX BRIGHT AUTO on",
                              "@@TBX BRIGHT NIGHT 0", "@@TBX BRIGHT NIGHT 16", "@@TBX BRIGHT TIMES 2400 0700",
                              "@@TBX BRIGHT TIMES 2200", "@@TBX BRIGHT TIMES 22:00 07:00", "@@TBX BRIGHT"])
        check(got[0].startswith("@@BRIGHT auto=1 ") and got[1:] == ["@@ERR args BRIGHT"] * 8,
              f"raw: bad arguments of BRIGHT AUTO, NIGHT, TIMES: {got}")
        for bad in (["bright", "auto", "maybe"], ["bright", "night", "0"], ["bright", "night", "16"],
                    ["bright", "times", "2200"], ["bright", "times", "2400", "0700"],
                    ["bright", "times", "22:00", "07:00"], ["bright", "x"]):
            rc, out = tbx(pty, *bad)
            check(rc == 2 and "@@" not in out, f"{' '.join(bad)}: refused by the tool (exit 2)")
        tbx(pty, "bright", "auto", "off")
        rc, out = tbx(pty, "time-sync")

        print("== alarm sounds from a sound list (plan 15): the unit's list instead of the stock one")
        got = raw_lines(pty, ["@@SIM LIST"])
        check("@@SIMOK list" in got, f"the simulated unit has a sound list now: {got}")
        got = raw_lines(pty, ["@@TBX ALARM SOUNDS"])
        check(got == ["@@SOUNDS count=3 default=2 list=tbxs",
                      "@@SOUND n=1 entry=0 bytes=1000 name=Kalimba",
                      "@@SOUND n=2 entry=1 bytes=1001 name=Morning joy ok",
                      "@@SOUND n=3 entry=2 bytes=1002 name=123456789012345"],
              f"raw ALARM SOUNDS: the exact lines, a name with spaces is the rest of the line: {got}")
        rc, out = tbx(pty, "alarm", "sounds")
        check(rc == 0 and "alarm sounds: 3 sounds, default 2, list tbxs" in out and
              "  1  Kalimba  (VOICE entry 0, 1000 bytes)" in out and
              "  2  Morning joy ok  (VOICE entry 1, 1001 bytes)  [default]" in out and
              "  3  123456789012345  (VOICE entry 2, 1002 bytes)" in out and "stock" not in out,
              "alarm sounds (list): names, entries, sizes, the default marked")
        rc, out = tbx(pty, "alarm", "set", "1", "07:30", "every", "3", "30")
        check(rc == 0 and "@@ALARM ok" in out, "alarm set with sound 3 of 3: ok")
        rc, out = tbx(pty, "alarm", "set", "2", "07:30", "every", "4", "30")
        check(rc == 1 and "alarm: bad arguments" in out, "alarm set with sound 4 of 3: refused by the unit, exit 1")
        rc, out = tbx(pty, "alarm")
        check(rc == 0 and "alarm 1: on  07:30, every day, sound 3 (123456789012345), volume 30" in out,
              "alarm list: the sound shown with its name from the unit's list")
        rc, out = tbx(pty, "alarm", "off", "1")
        got = raw_lines(pty, ["@@SIM STOCK"])
        check("@@SIMOK stock" in got, "back to the stock list")

        os.write(os.open(pty, os.O_WRONLY | os.O_NOCTTY), b"@@SIM END")
        stats, _ = sim.communicate(timeout=10)
        print("     " + stats.strip())
        f = dict(w.split("=", 1) for w in stats.split() if "=" in w)
        check(f.get("crc_errors") == "0" and f.get("no_enable") == "0",
              "every write frame had a good CRC4 and the bus enable bit")
        check(f.get("slot_cmds") == "3", "only 3 SLOT commands reached the firmware (SLOT, "
              f"SETUP --yes, SWAP --yes), none for the refused ones: {f.get('slot_cmds')}")
        check(f.get("w0") == "7" and f.get("w1") == "7" and f.get("w2") == "7",
              "regs 0, 1, 2 written once per TIME (7 TIMEs: 3 before the D9 block, its 3 raw ones and its time-sync)")
        check(f.get("w3") == "3" and f.get("w4") == "3" and f.get("w5") == "3",
              "RTC alarm regs 3, 4, 5 written once per ALARM RTC that writes (2 times and off)")
        check(int(f.get("alarm_sounds", "0")) >= 1, f"the ring asked for its sound "
              f"({f.get('alarm_sounds')} times)")
        rtc = stats.split("rtc=", 1)[1][:19] if "rtc=" in stats else ""
        check(rtc and abs(local_s(rtc) - time.time()) <= 2,
              f"emulated RTC holds the host local time: {rtc}")
    finally:
        if sim.poll() is None:
            sim.kill()

    print("== no device")
    master, slave = os.openpty()
    t0 = time.monotonic()
    rc, out = tbx(os.ttyname(slave), "--timeout", "0.3", "status")
    check(rc == 1 and "no reply" in out and time.monotonic() - t0 >= 0.9,
          "no reply: every attempt, exit code 1")
    os.close(master)
    os.close(slave)

    print()
    if failures:
        print(f"check_tbx: {failures} check(s) FAILED")
        sys.exit(1)
    print("check_tbx: tools/tbx.py works against the firmware's command code")


if __name__ == "__main__":
    main()
