#!/usr/bin/env -S uv run --script
# /// script
# requires-python = ">=3.9"
# dependencies = []
# ///
"""Bluetooth stage 1 command lines without hardware: raw "@@TBX BT ..."
lines (the protocol of analysis/bt/06-stage1-plan.md section 4) over a
pseudo terminal to build/host_cmd, which runs the firmware's own
platform/cmdline.c, app/commands.c, app/diagcmd.c and bt/bt_hci.c, built
as the shipped firmware is (CTRL_HCI: our own controller), against the
fake of our controller's HCI layer in test/host_hcictl.c (ctrl_hci.c's
rules: every command answered at once, no queue and no Reset needed first,
unknown commands status 01, length mismatch -> 0x12, radio off -> 0xf1;
its bring up of the radio). Until plan 20 M8.4 this ran against a fake
BBLib2 with bt/bt_hw.c; the checks of BBLib2 itself (its queue rules, its
bring up order, its callbacks and critical sections) went with it.
"@@SIM ..." lines steer the fake (test/host_cmd.c).

Checks every row of the protocol: BT INIT (ok, and the board, heap and
init failures with the heap given back), the bring up order and values
(0x4000C8 pulse, analog register 0xF, clock and reset pulse), OFF, STATS,
CMD (Reset, a command without a Reset, Read_BD_ADDR, Read_Local_Version,
Read_Buffer_Size, LE_Encrypt, an unknown command, a timeout, busy, events
that arrived between commands, ACL, bad hex and length), PRESET
DISCOVERABLE and ADV (the exact command bytes), BTDUMP with the radio off
(gated) and on, OFF with a command in flight, a second INIT.

Usage: check_bt_sim.py   (after building build/host_cmd)
Exit code 0 when everything passes.
"""
import os
import re
import subprocess
import time
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
SIM = ROOT / "firmware" / "build" / "host_cmd"

failures = 0


def check(cond, msg):
    global failures
    print(("ok   " if cond else "FAIL ") + msg, flush=True)
    if not cond:
        failures += 1


class Link:
    def __init__(self, pty):
        self.fd = os.open(pty, os.O_RDWR | os.O_NOCTTY | os.O_NONBLOCK)
        self.buf = b""

    def lines(self, send, until=None, wait=2.0):
        """Send lines; return the "@@" lines until one matches until (a
        regex) or wait seconds passed (until None: all within wait)."""
        for ln in send:
            os.write(self.fd, ln.encode() + b"\n")
        got = []
        end = time.monotonic() + wait
        while time.monotonic() < end:
            try:
                self.buf += os.read(self.fd, 65536)
            except BlockingIOError:
                time.sleep(0.01)
            while b"\n" in self.buf:
                ln, self.buf = self.buf.split(b"\n", 1)
                t = ln.decode("ascii", "replace").strip()
                if t.startswith("@@"):
                    got.append(t)
                    if until and re.search(until, t):
                        return got
        return got

    def one(self, line, until, wait=2.0):
        got = self.lines([line], until, wait)
        for ln in got:
            print("     | " + (ln if len(ln) < 160 else ln[:157] + "..."))
        return got

    def sim(self, what):
        got = self.lines(["@@SIM " + what], r"^@@SIMOK ")
        return got[-1] if got else ""

    def close(self):
        os.close(self.fd)


def heap_used(link):
    m = re.search(r"used=(\d+)", link.sim("HEAP"))
    return int(m.group(1)) if m else -1


def field(line, name):
    m = re.search(r"\b" + name + r"=(\S+)", line)
    return m.group(1) if m else None


def hci(op, params=b""):
    return bytes([op & 0xFF, op >> 8, len(params)]) + params


NAME = b"TimeBox-Dev"
DISC = [
    hci(0x0C13, NAME.ljust(248, b"\0")),
    hci(0x0C24, bytes([0x14, 0x04, 0x24])),
    hci(0x0C56, b"\x01"),
    hci(0x0C45, b"\x02"),
    hci(0x0C43, b"\x01"),
    hci(0x0C1E, bytes([0x00, 0x04, 0x12, 0x00])),
    hci(0x0C47, b"\x00"),
    hci(0x0C1C, bytes([0x00, 0x02, 0x12, 0x00])),
    hci(0x0C52, (b"\x00" + bytes([len(NAME) + 1, 0x09]) + NAME).ljust(241, b"\0")),
    hci(0x0C1A, b"\x03"),
]
# the DISCOVERABLE commands our controller does not know (status 01, ctrl_hci.c): scan types and activities
UNKNOWN_OWN = {0x0C43, 0x0C1E, 0x0C47, 0x0C1C}
LE_ADDR = bytes.fromhex("c200000cc99c")[::-1]
ADV_DATA = bytes([2, 0x01, 0x06, len(NAME) + 1, 0x09]) + NAME
ADV = [
    hci(0x0C01, bytes.fromhex("ffffffffffffff3f")),
    hci(0x0C6D, b"\x01\x00"),
    hci(0x2005, LE_ADDR),
    hci(0x2006, bytes([0x90, 0x01, 0x90, 0x01, 0x00, 0x01, 0x00]) + bytes(6) + b"\x07\x00"),
    hci(0x2008, (bytes([len(ADV_DATA)]) + ADV_DATA).ljust(32, b"\0")),
    hci(0x200A, b"\x01"),
]


def cmd(link, hexstr, wait=2.0):
    return link.one("@@TBX BT CMD " + hexstr, r"^@@(BTCMD|ERR) ", wait)


def last(got, prefix):
    return next((ln for ln in reversed(got) if ln.startswith(prefix)), "")


def evs(got):
    return [ln.split()[1] for ln in got if ln.startswith("@@BTEV ")]


def pat(a, w):
    """the fake probe's value at a (test/host_cmd.c): address ^ 0x5A5A0000, 0 at 0x4F0000"""
    word = 0 if a & ~3 == 0x4F0000 else (a & ~3) ^ 0x5A5A0000
    return word if w == 4 else (word >> ((a & 2) * 8)) & 0xFFFF


def peek_lines(link, line):
    got = link.one(line, r"^@@(BTPEEKEND|ERR)")
    return [g for g in got if g.startswith("@@BTPEEK ")], last(got, "@@BTPEEKEND"), got


def peek_checks(link):
    lines, end, got = peek_lines(link, "@@TBX BT PEEK 4F0000 32")
    exp = [f"@@BTPEEK {a:06x} " + " ".join(f"{pat(a + 2 * i, 2):04x}" for i in range(8))
           for a in (0x4F0000, 0x4F0010)]
    check(lines == exp, f"PEEK halfwords, two lines: {lines}")
    f = dict(kv.split("=") for kv in end.split()[1:])
    check(f["addr"] == "4f0000" and f["n"] == "32" and f["w"] == "2" and f["aborts"] == "0" and
          f["skips"] == "0" and re.fullmatch(r"[0-9a-f]+", f["clk"]) and f["us"].isdigit() and
          list(f) == ["addr", "n", "w", "clk", "us", "aborts", "skips"],
          f"PEEKEND fields in order: {end}")
    lines, end, got = peek_lines(link, "@@TBX BT PEEK 0x4F0800 0x10 W")
    check(lines == ["@@BTPEEK 4f0800 " + " ".join(f"{pat(0x4F0800 + 4 * i, 4):08x}" for i in range(4))],
          f"PEEK words: {lines}")
    # the clock is the word at 0x4F0808
    lines, end, got = peek_lines(link, "@@TBX BT PEEK 4F0808 4 W")
    check(f"clk={pat(0x4F0808, 4):x} " in end and lines == [f"@@BTPEEK 4f0808 {pat(0x4F0808, 4):08x}"],
          f"PEEK the clock: {end}")
    # the interrupt status block 0x4F0140..0x4F017F and the command register 0x4F08A0..0x4F08A3
    lines, end, got = peek_lines(link, "@@TBX BT PEEK 4F0130 80")
    vals = [v for ln in lines for v in ln.split()[2:]]
    want = [("----" if 0x4F0140 <= 0x4F0130 + 2 * i < 0x4F0180 else f"{pat(0x4F0130 + 2 * i, 2):04x}")
            for i in range(40)]
    check(vals == want and end.endswith("aborts=0 skips=32"), f"PEEK skips 0x4F0140..0x4F017F: {end}")
    lines, end, got = peek_lines(link, "@@TBX BT PEEK 4F0138 16 W")
    check([v for ln in lines for v in ln.split()[2:]] ==
          [f"{pat(0x4F0138, 4):08x}", f"{pat(0x4F013C, 4):08x}", "--------", "--------"] and
          end.endswith("skips=2"), f"PEEK words skip: {lines}")
    lines, end, got = peek_lines(link, "@@TBX BT PEEK 4F089C 12")
    vals = [v for ln in lines for v in ln.split()[2:]]
    check(vals[2:4] == ["----", "----"] and vals[1] != "----" and vals[4] != "----" and
          end.endswith("skips=2"), f"PEEK skips the command register: {vals}")
    lines, end, got = peek_lines(link, "@@TBX BT PEEK 4F08A0 4 W")
    check(lines == ["@@BTPEEK 4f08a0 --------"] and end.endswith("skips=1"),
          f"PEEK word at the command register: {lines}")
    # the RF registers from 0x4F2060 up: skipped unless FORCE (a read hangs the bus while no link
    # is up, unit 1 2026-11-15)
    lines, end, got = peek_lines(link, "@@TBX BT PEEK 4F2050 32")
    vals = [v for ln in lines for v in ln.split()[2:]]
    check(vals == [f"{pat(0x4F2050 + 2 * i, 2):04x}" for i in range(8)] + ["----"] * 8 and
          end.endswith("aborts=0 skips=8"), f"PEEK skips the RF registers from 0x4F2060: {vals}")
    # FORCE: refused in the CTRL=own builds (bt_peek.c: our controller is not known to make the reads safe)
    for line in ["@@TBX BT PEEK 4F2050 32 FORCE", "@@TBX BT PEEK 4F23F0 16 W FORCE", "@@TBX BT PEEK 4F1000 16 FORCE"]:
        got = link.one(line, r"^@@")
        check(got == ["@@ERR args BT"], f"{line[10:]!r}: FORCE refused on our controller: {got}")
    lines, end, got = peek_lines(link, "@@TBX BT PEEK 4F205C 8 W")
    check(lines == [f"@@BTPEEK 4f205c {pat(0x4F205C, 4):08x} --------"] and end.endswith("skips=1"),
          f"PEEK words: 0x4F205C read, 0x4F2060 skipped: {lines}")
    # an abort (the fake aborts at 0x4F1234..0x4F1237), and an odd length of the last line
    lines, end, got = peek_lines(link, "@@TBX BT PEEK 4F1230 22")
    check(lines[0].split()[2:] == [f"{pat(0x4F1230, 2):04x}", f"{pat(0x4F1232, 2):04x}", "abrt",
                                   "abrt"] + [f"{pat(0x4F1238 + 2 * i, 2):04x}" for i in range(4)]
          and len(lines[1].split()) == 2 + 3 and end.endswith("aborts=2 skips=0"),
          f"PEEK abort and a short last line: {lines}")
    lines, end, got = peek_lines(link, "@@TBX BT PEEK 4F1230 8 W")
    check(lines == [f"@@BTPEEK 4f1230 {pat(0x4F1230, 4):08x} abrtabrt"] and end.endswith("aborts=1 skips=0"),
          f"PEEK word abort: {lines}")
    # 512 bytes, the three areas and their edges
    lines, end, got = peek_lines(link, "@@TBX BT PEEK 4F1A00 512")
    check(len(lines) == 32 and " n=512 " in end, f"PEEK 512 bytes: {len(lines)} lines")
    for line in ["@@TBX BT PEEK 4F0000 2", "@@TBX BT PEEK 4F0FFE 2", "@@TBX BT PEEK 4F1000 2",
                 "@@TBX BT PEEK 4F1BFE 2", "@@TBX BT PEEK 4F2000 2", "@@TBX BT PEEK 4F23FC 4 W"]:
        lines, end, got = peek_lines(link, line)
        check(len(lines) == 1 and end != "", f"PEEK at an edge of an area accepted: {line[10:]}")
    for line in ["@@TBX BT PEEK", "@@TBX BT PEEK 4F0000", "@@TBX BT PEEK 4F0000 16 X",
                 "@@TBX BT PEEK 4F0000 16 W 1", "@@TBX BT PEEK 4F0000 16 w",
                 "@@TBX BT PEEK 4F0001 16", "@@TBX BT PEEK 4F0002 16 W", "@@TBX BT PEEK 4F0000 15",
                 "@@TBX BT PEEK 4F0000 18 W", "@@TBX BT PEEK 4F0000 1", "@@TBX BT PEEK 4F0000 0",
                 "@@TBX BT PEEK 4F0000 514", "@@TBX BT PEEK 4F0FF0 32", "@@TBX BT PEEK 4F0FFE 4",
                 "@@TBX BT PEEK 4F1BFE 4", "@@TBX BT PEEK 4F1C00 2", "@@TBX BT PEEK 4F1FFE 2",
                 "@@TBX BT PEEK 4F2400 2", "@@TBX BT PEEK 4F23FE 4", "@@TBX BT PEEK 4EFFFE 4",
                 "@@TBX BT PEEK 400010 4", "@@TBX BT PEEK zz 4", "@@TBX BT PEEK 4F0000 0xzz",
                 "@@TBX BT PEEK 4F0000 -4", "@@TBX BT PEEK 14F0000 4",
                 "@@TBX BT PEEK 4F2060 4 FORCE W", "@@TBX BT PEEK 4F2060 4 force",
                 "@@TBX BT PEEK 4F2060 4 FORCEX", "@@TBX BT PEEK 4F2060 4 FORCE 1",
                 "@@TBX BT PEEK 4F2060 4 W FORCE W"]:
        got = link.one(line, r"^@@")
        check(got == ["@@ERR args BT"], f"{line[6:]!r}: {got}")
    got = link.one("@@TBX BT PEEK 4f0000 16 W", r"^@@BTPEEKEND")
    check(any(g.startswith("@@BTPEEK 4f0000 ") for g in got), "PEEK: lower case hex address")

def run(link):
    base = heap_used(link)
    check(base == 0, f"global heap empty at the start: used {base}")

    print("== radio off")
    got = link.one("@@TBX BT STATS", r"^@@BTSTATS")
    check(field(last(got, "@@BTSTATS"), "on") == "0" and
          field(last(got, "@@BTSTATS"), "pending") == "0", "STATS works while off: on=0")
    got = link.one("@@TBX BT OFF", r"^@@")
    check(got == ["@@ERR bt off"], f"OFF while off: {got}")
    got = cmd(link, "030c00")
    check(got == ["@@ERR bt off"], f"CMD while off: {got}")
    got = link.one("@@TBX BT PRESET ADV", r"^@@")
    check(got == ["@@ERR bt off"], f"PRESET while off: {got}")
    got = link.one("@@TBX BTDUMP", r"^@@BTDUMP")
    regs = [ln.split()[1:] for ln in got if ln.startswith("@@BTREG ")]
    names = ["chip_id", "clk_gate2", "ana_bus", "ana_c8", "pmu_cc", "ana_reg_f", "irq_mask",
             "irq_status", "bb_0000", "bb_clock", "rf_00", "rf_10", "rf_14", "rf_3c"]
    check([r[0] for r in regs] == names, "BTDUMP: 14 registers in order")
    check([r[2] for r in regs[8:]] == ["gated"] * 6 and "gated" not in [r[2] for r in regs[:8]],
          "BTDUMP off: the six BB and RF registers gated, not read")
    check(["rf_10", "004f2010", "gated"] in regs and ["rf_14", "004f2014", "gated"] in regs,
          "BTDUMP: rf_10 0x4F2010, rf_14 0x4F2014")
    check(last(got, "@@BTDUMP") == "@@BTDUMP regs=14 aborts=0 gated=6 radio=off",
          f"BTDUMP off summary: {last(got, '@@BTDUMP')}")

    print("== PEEK with the radio off")
    for line in ["@@TBX BT PEEK 4F0000 16", "@@TBX BT PEEK 4f0808 4 W"]:
        got = link.one(line, r"^@@")
        check(got == ["@@ERR bt off"], f"{line[10:]!r} while off: {got}")

    print("== bad arguments")
    for line in ["@@TBX BT", "@@TBX BT FOO", "@@TBX BT INIT now", "@@TBX BT CMD",
                 "@@TBX BT CMD 030c01", "@@TBX BT CMD 030c", "@@TBX BT CMD 03c00",
                 "@@TBX BT CMD zz0c00", "@@TBX BT CMD 030c00 00", "@@TBX BT PRESET NOPE",
                 "@@TBX BT INIT STATS", "@@TBX BT CMD 1720" + "26" + "00" * 37]:
        got = link.one(line, r"^@@")
        check(got == ["@@ERR args BT"], f"{line[6:]!r}: {got}")
    got = cmd(link, "1720" + "26" + "00" * 38)
    check(got == ["@@ERR bt off"], "41 bytes (a 95 character line) are accepted")
    got = link.lines(["@@TBX BT CMD 1720" + "27" + "00" * 39], None, 0.5)
    check(got == ["@@ERR args BT"], f"42 bytes (a 97 character line, whole since plan 21's longer "
          f"lines) are refused by the BT parser: {got}")
    got = link.lines(["@@TBX BT CMD " + "00" * 140], None, 0.5)     # 293 bytes (the reader keeps 287, plan 24)
    check(got == [], f"a line longer than the line reader's buffer is dropped: {got}")

    print("== INIT failures (radio stays off, heap given back)")
    link.sim("NOBOARD 1")
    got = link.one("@@TBX BT INIT", r"^@@BT init")
    check(re.fullmatch(r"@@BT init rc=0 ms=\d+ step=board", last(got, "@@BT init")) is not None,
          f"no BOARD file: {last(got, '@@BT init')}")
    link.sim("NOBOARD 0")
    check(heap_used(link) == base, "board failure: heap as before")
    hog = link.sim("HOG 60000")
    got = link.one("@@TBX BT INIT", r"^@@BT init")
    check("ok" in hog and re.fullmatch(r"@@BT init rc=0 ms=\d+ step=heap",
                                       last(got, "@@BT init")) is not None,
          f"no room in the heap: {last(got, '@@BT init')}")
    used = heap_used(link)
    link.sim("HOG 0")
    check(used == 60008 and heap_used(link) == base,
          f"heap failure: only the 60,000 bytes held by the test were in use ({used})")
    link.sim("TRACE")
    link.sim("FAILINIT 1")
    got = link.one("@@TBX BT INIT", r"^@@BT init")
    check(re.fullmatch(r"@@BT init rc=0 ms=\d+ step=init", last(got, "@@BT init")) is not None,
          f"the bring up fails at its last step: {last(got, '@@BT init')}")
    link.sim("FAILINIT 0")
    check(heap_used(link) == base, "init failure: ring, buffers and the baseband pool given back")
    regs = link.sim("REGS")
    clk2 = int(field(regs, "clk2"), 16)
    check(field(regs, "line9") == "0" and field(regs, "handler") == "0" and not clk2 & 0x300,
          f"init failure: line 9 masked, no handler, BB clock off ({regs})")
    got = link.one("@@TBX BT STATS", r"^@@BTSTATS")
    check(field(last(got, "@@BTSTATS"), "on") == "0", "init failure: STATS on=0")
    got = cmd(link, "030c00")
    check(got == ["@@ERR bt off"], f"init failure: CMD says off: {got}")

    print("== INIT")
    link.sim("TRACE")
    got = link.one("@@TBX BT INIT", r"^@@BT init")
    ln = last(got, "@@BT init")
    check(re.fullmatch(r"@@BT init rc=1 ms=\d+ trim=7655 c8=[0-9a-f]{8} anaf=[0-9a-f]{4}->"
                       r"[0-9a-f]{4} heap=0 ver=own_controller_\(plan_20_M4\.2\)", ln) is not None,
          f"INIT reply (no private heap on our controller): {ln}")
    c8 = int(field(ln, "c8"), 16)
    check(c8 == ((0x004000C8 ^ 0x5A5A0000) & ~0x10) | 0x200,
          f"0x4000C8 after the pulse: bit 4 clear, bit 9 set ({c8:#010x})")
    tr = link.sim("TRACE").split()[2:]
    order = [t for t in tr if not t.startswith("clk2=")]
    c8w = [int(t[3:], 16) for t in order[:2] if t.startswith("c8=")]
    check(len(c8w) == 2 and not c8w[0] & 0x10 and c8w[1] == c8w[0] | 0x200,
          f"0x4000C8 pulse first: bit 4 cleared, then bit 9 set: {order[:2]}")
    check(order[2:] == ["anaf=2000"], f"then analog register 0xF written 0x2000 (ctrl_hw.c A4): {order[2:]}")
    clk = [int(t[5:], 16) for t in tr if t.startswith("clk2=")]
    seq = [(c >> 8 & 3, c >> 24 & 3) for c in clk]
    # 0x400010 bits (8..9, 24..25): the clock on sets 8, 9; the reset pulse
    # (ctrl_hw.c, as the stock cb8, decomp 0022de24.c) clears 24; then one
    # write sets 24 and clears 25 (never both high); then sets 25
    check(len(seq) == 4 and seq[0][0] == 3 and
          seq[1:] == [(3, seq[0][1] & 2), (3, 1), (3, 3)],
          f"clock on, then the reset pulse: bit 24 low; bit 24 high with bit 25 low in one write; "
          f"bit 25 high: {seq}")
    regs = link.sim("REGS")
    check(field(regs, "line9") == "1" and field(regs, "handler") == "1",
          f"IRQ 9 handler attached and unmasked ({regs})")
    got = link.one("@@TBX BT INIT", r"^@@")
    check(got == ["@@ERR bt on"], f"INIT while on: {got}")
    used = heap_used(link)
    # our controller's blocks (ctrl_hci.c, ctrl_classic.c, ctrl_link.c): the 4 KiB ring, 4 ACL buffers of
    # 256 bytes, the classic link's state (2,656), the baseband pool (1,204 + 15 for its alignment); each
    # rounded up to 8 bytes with an 8 byte header
    want = sum((n + 7) // 8 * 8 + 8 for n in (4096, 4 * 256, 2656, 1204 + 15))
    check(used == want,
          f"global heap in use: the ring, the ACL buffers, the classic link and the baseband pool: {used} ({want})")

    print("== CMD without a Reset, Reset, the basic reads")
    got = cmd(link, "091000")
    check(evs(got) == ["0e0a01091000" + "77f30a000002"] and
          last(got, "@@BTCMD").startswith("@@BTCMD op=1009 rc=00 status=00 ") and
          field(last(got, "@@BTCMD"), "events") == "1",
          "before a Reset: answered (our controller needs none first)")
    got = cmd(link, "030C00")
    check(evs(got) == ["0e0401030c00"] and
          re.fullmatch(r"@@BTCMD op=0c03 rc=00 status=00 ms=\d+ events=1",
                       last(got, "@@BTCMD")) is not None, "Reset (upper case hex): status 00")
    got = cmd(link, "091000")
    check(evs(got) == ["0e0a01091000" + "77f30a000002"] and
          field(last(got, "@@BTCMD"), "status") == "00",
          "Read_BD_ADDR: 02:00:00:0a:f3:77 (from the init block)")
    got = cmd(link, "011000")
    check(evs(got) == ["0e0c01011000" + "08" + "4120" + "08" + "ffff" + "4120"],
          "Read_Local_Version: 4.2 (8), company 0xffff, revision 0x2041")
    got = cmd(link, "051000")
    check(evs(got) == ["0e0b01051000" + "5301" + "00" + "0300" + "0000"],
          "Read_Buffer_Size: ACL 339 x 3, no SCO")
    got = cmd(link, "172020" + "00" * 32)
    check(evs(got) == ["0e1401172000" + "2e2b34ca59fa4c883b2c8aefd44be966"],
          "LE_Encrypt of zero with key zero: 2e2b34ca59fa4c883b2c8aefd44be966")
    got = cmd(link, "010405338b9e0800")
    check(evs(got) == ["0e0401010401"] and field(last(got, "@@BTCMD"), "status") == "01",
          "Inquiry (unknown to our controller): Command Complete with status 01 ends the command")

    print("== timeout, busy")
    link.sim("HOLD 0c14 0c23")
    t0 = time.monotonic()
    got = link.lines(["@@TBX BT CMD 140c00"], r"^@@BTCMD", 0.3)
    check(not got, f"a queued command does not block the link: {got}")
    got = cmd(link, "030c00", 0.3)
    check(got == ["@@ERR bt busy"], f"second CMD while one runs: {got}")
    got = link.one("@@TBX BT PRESET ADV", r"^@@", 0.3)
    check(got == ["@@ERR bt busy"], f"PRESET while a CMD runs: {got}")
    got = link.one("@@TBX BT STATS", r"^@@BTSTATS")
    check(field(last(got, "@@BTSTATS"), "pending") == "1", "STATS while it runs: pending=1")
    got = link.lines([], r"^@@BTCMD", 3.0)
    dt = time.monotonic() - t0
    ln = last(got, "@@BTCMD")
    check(ln.startswith("@@BTCMD op=0c14 rc=00 status=none ") and
          int(field(ln, "ms")) >= 1000 and 0.9 <= dt < 2.0,
          f"no answer: status=none after 1000 ms ({ln}, {dt:.2f} s)")
    got = cmd(link, "230c00", 3.0)
    check(field(last(got, "@@BTCMD"), "status") == "none", "a second held command times out")
    link.sim("HOLD 0")
    time.sleep(0.1)
    link.sim("EVENT 040a77f30a000002140424" + "01")
    time.sleep(0.1)
    got = link.one("@@TBX BT STATS", r"^@@BTSTATS")
    ring = field(last(got, "@@BTSTATS"), "ring")
    check(ring == f"{3 + 12}/4096", f"an event that arrived meanwhile stays in the ring: ring={ring}")
    got = cmd(link, "011000")
    check(evs(got)[:1] == ["040a77f30a00000214042401"] and
          len(evs(got)) == 2 and field(last(got, "@@BTCMD"), "events") == "2" and
          field(last(got, "@@BTCMD"), "status") == "00",
          "it is printed before the next command's own event")
    link.sim("EVENT ff" + "01200800" + "0400010061626364")
    time.sleep(0.1)
    got = cmd(link, "030c00")
    check("@@BTACL len=12 012008000400010061626364" in got and
          field(last(got, "@@BTCMD"), "status") == "00", "an ACL packet: @@BTACL len= first 16 bytes")

    print("== IRQ 9 and STATS")
    link.sim("IRQ 5")
    got = link.one("@@TBX BT STATS", r"^@@BTSTATS")
    ln = last(got, "@@BTSTATS")
    # no BBLib2 callbacks on our controller: cb0, cb2, cb11 0 (and no heap fields since plan 20 M8.4)
    check(re.fullmatch(r"@@BTSTATS on=1 irq=5 irqmax=\d+ proc=\d+ procmax=\d+ "
                       r"ring=0/4096 ringdrops=0 cb0=0 cb2=0 cb11=0 "
                       r"irqstk=168/876 pending=0 criterr=0", ln) is not None and int(field(ln, "proc")) > 10,
          f"STATS: {ln}")

    print("== PRESET DISCOVERABLE and ADV")
    link.sim("TRACE")
    got = link.one("@@TBX BT PRESET DISCOVERABLE", r"^@@BTPRESET \S+ done", 5.0)
    res = [ln for ln in got if ln.startswith("@@BTPRESET ") and " done " not in ln]
    want = [f"@@BTPRESET discoverable op={c[1]:02x}{c[0]:02x} rc=00 status="
            f"{'01' if c[1] << 8 | c[0] in UNKNOWN_OWN else '00'}" for c in DISC]
    check(res == want, "DISCOVERABLE: one line per command, status 00, 01 for the scan types and activities "
          "(unknown to our controller)")
    check(last(got, "@@BTPRESET") == "@@BTPRESET discoverable done ok=6 fail=4", "done ok=6 fail=4")
    sent = [t[4:] for t in link.sim("TRACE").split() if t.startswith("cmd=")]
    check(sent == [c.hex() for c in DISC],
          "DISCOVERABLE bytes: name TimeBox-Dev padded to 248, CoD 0x240414, SSP 1, inquiry "
          "mode 2, scan types and activities, EIR (FEC 0, name, 240), scan enable 3")
    got = link.one("@@TBX BT PRESET adv", r"^@@BTPRESET \S+ done", 5.0)
    check(last(got, "@@BTPRESET") == "@@BTPRESET adv done ok=6 fail=0", "ADV done ok=6")
    sent = [t[4:] for t in link.sim("TRACE").split() if t.startswith("cmd=")]
    check(sent == [c.hex() for c in ADV],
          "ADV bytes: event mask, LE host, random address c2:00:00:0c:c9:9c, parameters, "
          "data (flags 06, name, 31), enable")
    link.sim("HOLD 0c24")
    t0 = time.monotonic()
    got = link.lines(["@@TBX BT PRESET DISCOVERABLE"], r"op=0c13", 1.0)
    got = cmd(link, "030c00", 0.5)
    check(got == ["@@ERR bt busy"], f"CMD while a PRESET runs: {got}")
    got = link.lines([], r"^@@BTPRESET \S+ done", 4.0)
    link.sim("HOLD 0")
    check("@@BTPRESET discoverable op=0c24 rc=00 status=none" in got and
          last(got, "@@BTPRESET") == "@@BTPRESET discoverable done ok=5 fail=5" and
          time.monotonic() - t0 >= 1.0, "a preset command without answer: status=none, one more fail")

    print("== BTDUMP with the radio on")
    got = link.one("@@TBX BTDUMP", r"^@@BTDUMP")
    regs = {r[0]: r[2] for r in (ln.split()[1:] for ln in got if ln.startswith("@@BTREG "))}
    check(regs.get("rf_3c") == "00007655" and regs.get("rf_10") == "00004e37" and
          regs.get("rf_14") == "0000f0c2" and regs.get("bb_0000") == "00000000",
          f"BB and RF read while on: trim 0x7655, TX values 0x4E37, 0xF0C2 (ctrl_hw.c C18)")
    check(last(got, "@@BTDUMP") == "@@BTDUMP regs=14 aborts=0 gated=0 radio=on",
          f"BTDUMP on summary: {last(got, '@@BTDUMP')}")


    print("== PEEK with the radio on")
    peek_checks(link)

    print("== OFF with a command in flight, a second session")
    link.sim("HOLD 0c14")
    link.lines(["@@TBX BT CMD 140c00"], None, 0.2)
    got = link.one("@@TBX BT OFF", r"^@@BT off")
    check(len(got) == 2 and got[0].startswith("@@BTCMD op=0c14 rc=00 status=none") and
          re.fullmatch(r"@@BT off ms=\d+", got[1]) is not None,
          "OFF: the command in flight ends with status=none, then @@BT off")
    link.sim("HOLD 0")
    check(heap_used(link) == base, "OFF: ring, buffers and the baseband pool given back")
    regs = link.sim("REGS")
    clk2 = int(field(regs, "clk2"), 16)
    check(field(regs, "line9") == "0" and field(regs, "handler") == "0" and not clk2 & 0x300
          and clk2 & 0x03000000 == 0x03000000,
          f"OFF: line 9 masked, handler gone, BB clock off, reset bits released ({regs})")
    got = link.one("@@TBX BT STATS", r"^@@BTSTATS")
    ln = last(got, "@@BTSTATS")
    check(field(ln, "on") == "0" and field(ln, "irq") == "5" and int(field(ln, "proc")) > 10,
          f"STATS after OFF keeps the session's counters: {ln}")
    got = link.one("@@TBX BTDUMP", r"^@@BTDUMP")
    check(last(got, "@@BTDUMP").startswith("@@BTDUMP regs=14 aborts=0 gated=6 radio=off"),
          "BTDUMP after OFF: gated again")
    got = link.one("@@TBX BT INIT", r"^@@BT init")
    check(field(last(got, "@@BT init"), "rc") == "1", "second INIT after OFF")
    got = cmd(link, "091000")
    check(last(got, "@@BTCMD").startswith("@@BTCMD op=1009 rc=00 status=00"),
          "new session: answered at once (no Reset needed on our controller)")
    got = link.one("@@TBX BT OFF", r"^@@BT off")
    check(heap_used(link) == base, "second OFF: heap as at the start")


def main():
    sim = subprocess.Popen([str(SIM)], stdin=subprocess.PIPE, stdout=subprocess.PIPE,
                           stderr=subprocess.PIPE, text=True)
    first = sim.stdout.readline().split()
    if len(first) != 2 or first[0] != "PTY":
        sim.kill()
        raise SystemExit(f"host_cmd did not start: {first}")
    link = Link(first[1])
    try:
        run(link)
        os.write(link.fd, b"@@SIM END")
        sim.communicate(timeout=10)
        check(sim.returncode == 0, f"host_cmd exit code {sim.returncode}")
    finally:
        link.close()
        if sim.poll() is None:
            sim.kill()
    print()
    if failures:
        print(f"check_bt_sim: {failures} check(s) FAILED")
        raise SystemExit(1)
    print("check_bt_sim: the Bluetooth stage 1 command lines work against the firmware's bt/ code")


if __name__ == "__main__":
    main()
