#!/usr/bin/env -S uv run --script
# /// script
# requires-python = ">=3.9"
# dependencies = []
# ///
"""Make firmware/test/ctrl-window.txt: where BBLib2 opens the receive window
of each connection event, from the emulator (tools/bbemu, plan 20 M1) with
its scripted central, for test/host_ctrl.c (plan 20 M4, m4-plan.md 9.2):
our planner must give every event the same 0x4F0A84 and 0x4F0A88 and start
its kind 0x85 entries in the same count.

Each case is one emulator run: the connection interval, the central's sleep
clock accuracy code, the anchor's place (microseconds after the transmit
window opens; the transmit window opens 758 us into a count, so the anchor
lies (758 + anchor) mod 1250 us into its count), the transmit window offset
(12, at most the interval less 2) and the central's script.
Per event (heard, or skipped by the central's script): the event counter,
the pair 0x4F0A84 / 0x4F0A88 in force when its anchor is due, and the count
of its first kind 0x85 entry on its channel relative to the anchor's count.

The emulator runs BBLib2 itself (the vendor's code under Unicorn); only the
values it gave the hardware are kept. Run from the repository root (the
divoom-fw container, uv):
    uv run --script firmware/test/ctrl_window.py [--jobs 8]
"""
import argparse
import concurrent.futures
import os
import re
import subprocess
import tempfile

ROOT = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
EMU = os.path.join(ROOT, "tools", "bbemu", "bbemu.py")
TRACES = os.path.join(ROOT, "analysis", "bt", "ctrl", "traces")
OUT = os.path.join(ROOT, "firmware", "test", "ctrl-window.txt")

STEADY = "idle:60"
SKIPS = "idle:6,skip:1,idle:4,skip:2,idle:4,skip:3,idle:4,skip:5,idle:6"
LONG = "idle:6,skip:40,idle:6"
GAP = "idle:6,skip:20,idle:6"
EV_STEADY = range(4, 9)          # events compared in a steady case


def cases():
    out = []
    # interval 39, 50 ppm: the whole count in 25 us steps, then 1 us steps at
    # the edges: the window just before the count (anchor 590..592), the
    # move into the count before (window opening 126..129 us in, 716..721)
    for a in range(0, 1250, 25):
        out.append((39, 5, a, STEADY))
    for a in (590, 591, 592, 716, 717, 718, 719, 720, 721):
        out.append((39, 5, a, STEADY))
    # interval 39, 500 ppm: the field 2 / 3 edge (window end 1337..1357 us)
    for a in range(432, 453, 2):
        out.append((39, 0, a, STEADY))
    # other intervals and accuracies (20 and 30 ppm at 16, 24, 64: where a
    # rounding of the widening other than BBLib2's shows). Not below interval 10: there
    # BBLib2 plans an event further ahead (from the anchor three events back)
    for iv, sca in ((10, 5), (24, 5), (36, 5), (80, 5), (39, 2), (39, 7), (24, 7), (16, 6), (64, 7)):
        for a in (0, 300, 600, 650, 700, 900):
            out.append((iv, sca, a, STEADY))
    # missed events: short gaps, and a long one (fields 3 and 4)
    for a in (300, 650, 900):
        out.append((24, 5, a, SKIPS))
        out.append((39, 5, a, SKIPS))
    for a in (0, 300, 900):
        out.append((24, 5, a, LONG))
    # widening of 100 us per event (interval 80, 500 ppm): windows opening in
    # the first 128 us of a count before the anchor's (events 16, 17, 19, 20, 26)
    for a in (0, 300, 900):
        out.append((80, 0, a, GAP))
    return out


def win_off(iv):
    return 12 if iv > 12 else iv - 2


def run_case(c):
    iv, sca, a, script = c
    tag = "win-i%ds%da%d-%s" % (iv, sca, a, {STEADY: "st", SKIPS: "sk", LONG: "lg", GAP: "gp"}[script])
    if script == STEADY:
        ms = 650 + 12 * iv * 5 // 4
    else:
        n = sum(int(t.split(":")[1]) if ":" in t else 1 for t in script.split(","))
        ms = 650 + (n + 2) * iv * 5 // 4
    with tempfile.TemporaryDirectory() as d:
        r = subprocess.run(["uv", "run", "--script", EMU, "--scenario", "conn",
                            "--clk-unit", "1250", "--run-ms", str(ms), "--conn-interval", str(iv),
                            "--conn-sca", str(sca), "--conn-anchor-us", str(a), "--conn-script", script,
                            "--conn-timeout", "600", "--conn-win-offset", str(win_off(iv)),
                            "--out-tag", tag],
                           cwd=d, capture_output=True, text=True)
    log = os.path.join(TRACES, "conn-1250-%s.log" % tag)
    if r.returncode != 0 or not os.path.exists(log):
        raise SystemExit("emulator failed for %s: %s" % (tag, r.stderr[-800:]))
    rows = parse(log)
    for ext in ("log", "snap", "summary"):
        p = os.path.join(TRACES, "conn-1250-%s.%s" % (tag, ext))
        if os.path.exists(p):
            os.remove(p)
    if script == STEADY:
        rows = [x for x in rows if x[0] in EV_STEADY]
    return c, rows


def parse(path):
    """(event, a84, a88, first 0x85 count - anchor count) per event: the pair
    last written before the anchor's time; SEQ lines (one per entry that is
    not idle) are printed at the start of the count they run in."""
    evs, seq, wr = [], {}, []
    for line in open(path, errors="replace"):
        m = re.match(r"\s*([0-9.]+) AIR\s+event (\d+) at ([0-9.]+) us \(count (\d+), channel (\d+)", line)
        if m:
            evs.append((int(m.group(2)), int(m.group(5)), float(m.group(3))))
            continue
        m = re.match(r"\s*([0-9.]+) SEQ\s+rd\s+\d+ .*?entry ([0-9A-F]{4}) ([0-9A-F]{4})", line)
        if m:
            seq[round(float(m.group(1)))] = int(m.group(2), 16)
            continue
        m = re.match(r"\s*([0-9.]+) \S+ +\S+ +W 0x4F0A8([48]) 2 (0x[0-9A-F]+)", line)
        if m:
            wr.append((float(m.group(1)), int(m.group(2)), int(m.group(3), 16)))
    out = []
    for ev, ch, at in evs:
        a84 = [v for t, a, v in wr if a == 4 and t <= at]
        a88 = [v for t, a, v in wr if a == 8 and t <= at]
        cand = [t for t in seq if t <= at and at - t < 1250]
        if not cand or not a84 or not a88:
            continue
        tn = max(cand)
        first = 1               # no 0x85 entry on its channel in the anchor's count
        j = 0
        while True:
            h0 = seq.get(tn - 1250 * j)
            if h0 is None or (h0 & 0x8F) != 0x85 or ((h0 >> 8) & 0x7F) != ch:
                break
            first = -j
            j += 1
        out.append((ev, a84[-1], a88[-1], first))
    return out


def main():
    ap = argparse.ArgumentParser(description=__doc__.split("\n")[0])
    ap.add_argument("--jobs", type=int, default=8)
    args = ap.parse_args()
    cs = cases()
    res = {}
    with concurrent.futures.ThreadPoolExecutor(max_workers=args.jobs) as ex:
        for c, rows in ex.map(run_case, cs):
            res[c] = rows
    with open(OUT, "w") as f:
        f.write("# ctrl-window.txt: BBLib2's receive window per connection event in the\n"
                "# emulator, made by firmware/test/ctrl_window.py; read by test/host_ctrl.c\n"
                "# (plan 20 M4, m4-plan.md 9.2).\n"
                "# case <interval> <sca code> <anchor us after the transmit window opens>\n"
                "#      <transmit window offset> <script>\n"
                "# <event> <0x4F0A84> <0x4F0A88> <first 0x85 count - anchor count>\n")
        for c in cs:
            iv, sca, a, script = c
            if not res[c]:
                raise SystemExit("no events for case %r" % (c,))
            f.write("case %d %d %d %d %s\n" % (iv, sca, a, win_off(iv), script))
            for ev, a84, a88, first in res[c]:
                f.write("%d 0x%04X 0x%04X %d\n" % (ev, a84, a88, first))
    print("%d cases, %d events -> %s" % (len(cs), sum(len(v) for v in res.values()), OUT))


if __name__ == "__main__":
    main()
