#!/usr/bin/env -S uv run --script
# /// script
# requires-python = ">=3.9"
# dependencies = []
# ///
"""Ablation of our own Bluetooth controller's bring up (plan 20): which of the
recipe's unclear rows ("U" in analysis/bt/ctrl/m2-recipe.md) does the radio
really need? Each skippable row is left out alone and two checks are made on
the unit, in a CTRL=own build (firmware/README.md, "Finding the needed steps
(ablation)"):

  1. advertising: own stop, own start --skip ID, own adv 200; the host's own
     Bluetooth (bluetoothctl scan le) looks for the address that "own adv"
     printed; seen or not, and its RSSI;
  2. scanning: own start --skip ID, own scan 10 10 --name MyTimeBox
     --seconds 15; how many packets of the named unit (unit 2, nearby and
     advertising) it reported.

The first row is always the baseline (nothing skipped), so a radio that does not
work at all shows at once. The state counters
late, none and irqmax come from "own status" before the advertiser stops and
after the scan. The table goes to a markdown and a TSV file and is printed.

Runs on the host with its own python3 (stdlib only). It runs tools/tbx.py and
bluetoothctl as subprocesses and imports nothing from the repository. Only
one program may use the unit's UART link at a time. Addresses are used only
for our own advertiser (random, new at every start) and are not stored beyond
the run; nothing is recorded about other devices but the packet count of the
name given.

  ablate.py                        the baseline, then every row of "own steps"
  ablate.py --ids B4,C11           only these rows
  ablate.py --dry-run [--ids ..]   print the plan, touch nothing

The run stops at once if the unit stops answering (the radio is told to stop,
once) or on Ctrl-C (the same).

Exit code 0 when the run finished, 1 on a usage or setup error, 3 when the
unit stopped answering.
"""
import argparse
import re
import shutil
import subprocess
import sys
import time
from datetime import datetime
from pathlib import Path

HERE = Path(__file__).resolve().parent
ID_RE = re.compile(r"^[A-Za-z][0-9]{1,2}[A-Za-z]?$")
BASELINE = "none"
PROBLEM = ("no reply", "could not open", "no such file", "input/output error", "unsupported baud")


class Dead(Exception):
    """The unit does not answer."""


def tbx_path():
    for c in (HERE / "tbx.py", HERE.parent / "tbx.py"):
        if c.is_file():
            return c
    return HERE.parent / "tbx.py"


def default_out():
    root = HERE.parent.parent
    d = root / "analysis" / "bt" / "ctrl" / "traces" / "unit"
    return d if d.parent.is_dir() else Path.cwd() / "ablation"


class Unit:
    def __init__(self, port, verbose):
        self.cmd = [sys.executable, "-I", str(tbx_path())] + (["--port", port] if port else [])
        self.verbose = verbose

    def tbx(self, *args, timeout=120):
        """(exit code, output text). Raises Dead when the unit does not answer."""
        try:
            r = subprocess.run(self.cmd + list(args), capture_output=True, text=True,
                               timeout=timeout)
        except subprocess.TimeoutExpired:
            raise Dead(f"tbx.py {' '.join(args)}: no end after {timeout} s")
        out = r.stdout + r.stderr
        if self.verbose:
            for ln in out.splitlines():
                print("     | " + ln)
        low = out.lower()
        if any(p in low for p in PROBLEM):
            raise Dead(f"tbx.py {' '.join(args)}: {out.strip().splitlines()[-1] if out.strip() else ''}")
        return r.returncode, out

    def stop(self):
        """own stop; "already off" is fine."""
        return self.tbx("own", "stop", timeout=30)


def fields(text, prefix):
    for line in text.splitlines():
        if line.startswith(prefix):
            return dict(w.split("=", 1) for w in line.split() if "=" in w)
    return {}


def steps(unit):
    """[(id, step, what)] from "own steps"."""
    rc, out = unit.tbx("own", "steps", timeout=30)
    rows = re.findall(r"^([A-Z]\d+[A-Z]?) +(M\d+) +(\S.*)$", out, re.M)
    if rc != 0 or not rows:
        raise SystemExit("ablate: 'own steps' gave no rows (a CTRL=own build with the ablation "
                         f"commands running?):\n{out}")
    return rows


def status_counters(unit):
    rc, out = unit.tbx("own", "status", timeout=30)
    f = fields(out, "@@OWNSTATUS")
    return {k: f.get(k, "?") for k in ("late", "none", "irqmax", "stop")}


def adv_check(unit, skip, a):
    """(started, seen, rssi, counters, notes) for one advertising check."""
    notes = []
    args = ["own", "start"] + (["--skip", skip] if skip else [])
    rc, out = unit.tbx(*args, timeout=60)
    f = fields(out, "@@OWN start")
    if f.get("rc") != "1":
        return f"NO ({f.get('step', 'refused')})", "-", "-", None, ["start failed"]
    notes.append(f"adpll {f.get('adpll', '?')} after {f.get('tries', '?')} poll(s), {f.get('ms', '?')} ms")
    rc, out = unit.tbx("own", "adv", "200", timeout=30)
    f = fields(out, "@@OWN adv")
    if f.get("rc") != "1" or not f.get("addr"):
        unit.stop()
        return "yes", "-", "-", None, notes + ["adv failed"]
    addr = f["addr"].upper()
    scan = None
    try:
        scan = subprocess.Popen(["bluetoothctl", "--timeout", str(a.adv_seconds), "scan", "le"],
                                stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True)
        time.sleep(a.adv_seconds / 2)
        info = subprocess.run(["bluetoothctl", "info", addr], capture_output=True, text=True,
                              timeout=10)
        listing, _ = scan.communicate(timeout=a.adv_seconds + 15)
    except BaseException:
        if scan is not None:
            scan.kill()
        try:
            unit.stop()		# never leave the radio on
        except Dead:
            pass
        raise
    seen_info = f"Device {addr}" in info.stdout and "not available" not in info.stdout
    seen = seen_info or addr in listing.upper()
    m = re.search(r"RSSI:.*?\((-?\d+)\)", info.stdout) or re.search(r"RSSI: (-?\d+)", info.stdout)
    rssi = m.group(1) if m else "-"
    counters = status_counters(unit)
    unit.stop()
    if counters["stop"] not in ("-", "?"):
        notes.append(f"adv stop={counters['stop']}")
    return "yes", "yes" if seen else "no", rssi, counters, notes


def scan_check(unit, skip, a):
    """(started, packets, counters, notes) for one scanning check."""
    notes = []
    args = ["own", "start"] + (["--skip", skip] if skip else [])
    rc, out = unit.tbx(*args, timeout=60)
    f = fields(out, "@@OWN start")
    if f.get("rc") != "1":
        return f"NO ({f.get('step', 'refused')})", "-", None, ["start failed"]
    rc, out = unit.tbx("own", "scan", "10", "10", "--name", a.name, "--seconds",
                       str(a.scan_seconds), timeout=a.scan_seconds + 60)
    n = sum(int(m.group(2)) for m in re.finditer(
        r'own scan: \S+ (?:public|random) \S+ "([^"]*)": (\d+) reports', out) if m.group(1).startswith(a.name))
    f = fields(out, "@@OWN scan")
    if f.get("rc") != "1":
        notes.append("scan failed")
        n = "-"
    counters = status_counters(unit)
    unit.stop()
    if counters["stop"] not in ("-", "?", "cmd"):
        notes.append(f"scan stop={counters['stop']}")
    return "yes", str(n), counters, notes


def one_row(unit, rid, what, a):
    skip = None if rid == BASELINE else rid
    unit.stop()
    time.sleep(0.3)
    started, seen, rssi, c_adv, n_adv = adv_check(unit, skip, a)
    unit.stop()
    time.sleep(0.3)
    started2, pkts, c_scan, n_scan = scan_check(unit, skip, a)
    unit.stop()
    notes = n_adv + n_scan
    cc = lambda k: "/".join((c[k] if c else "-") for c in (c_adv, c_scan))
    if c_adv and c_scan:
        notes.append(f"irqmax {c_adv['irqmax']}/{c_scan['irqmax']} us")
    start_ok = started if started == started2 else f"{started} / {started2}"
    return [rid, what, start_ok, seen, rssi, pkts, cc("late"), cc("none"), "; ".join(notes)]


def header(a):
    return ["ID", "what it writes", "start ok", "adv seen", "RSSI (dBm)",
            f"unit 2 packets in {a.scan_seconds} s", "late (adv/scan)", "none (adv/scan)", "notes"]


def write_tables(rows, a, base):
    h = header(a)
    md = ["| " + " | ".join(h) + " |", "|" + "---|" * len(h)]
    md += ["| " + " | ".join(c.replace("|", "/") for c in r) + " |" for r in rows]
    tsv = ["\t".join(h)] + ["\t".join(c.replace("\t", " ") for c in r) for r in rows]
    base.parent.mkdir(parents=True, exist_ok=True)
    base.with_suffix(".md").write_text(
        f"# Ablation of the own controller's bring up, {datetime.now():%Y-%m-%d %H:%M}\n\n"
        f"Scan name `{a.name}`, advertising {a.adv_seconds} s, scanning {a.scan_seconds} s. "
        "late and none: counters of `own status` (advertising before its stop, scan after "
        "it).\n\n" + "\n".join(md) + "\n")
    base.with_suffix(".tsv").write_text("\n".join(tsv) + "\n")
    return "\n".join(md)


def plan(ids, a):
    tbx = " ".join(Unit(a.port, False).cmd)
    print(f"ablate: plan (dry run, nothing is touched): the baseline, then "
          f"{len(ids) if ids else 'every row of own steps'}")
    print(f"  tbx.py: {tbx}")
    print(f"  rows: {', '.join(ids) if ids else 'every row of: tbx.py own steps (read from the unit at run time)'}")
    for rid in [BASELINE] + (ids or ["<ID>"]):
        sk = "" if rid == BASELINE else f" --skip {rid}"
        print(f"  [{rid}]")
        print("    1. tbx.py own stop            (a refusal 'already off' is fine)")
        print(f"    2. tbx.py own start{sk}")
        print("    3. tbx.py own adv 200         (prints our random address)")
        print(f"    4. bluetoothctl --timeout {a.adv_seconds} scan le   (background)")
        print(f"       wait {a.adv_seconds / 2:g} s, then: bluetoothctl info <our address>  (RSSI), "
              "wait for the scan to end")
        print("    5. tbx.py own status          (late, none, irqmax), then tbx.py own stop")
        print(f"    6. tbx.py own start{sk}")
        print(f"    7. tbx.py own scan 10 10 --name {a.name} --seconds {a.scan_seconds}")
        print("    8. tbx.py own status, then tbx.py own stop")
    print(f"  output: {a.out or default_out()}/ablate-<date>.md and .tsv")
    return 0


def main(argv=None):
    ap = argparse.ArgumentParser(description="ablation of the own controller's bring up")
    ap.add_argument("--ids", metavar="ID,ID", help="only these rows (default: every row of "
                    "'own steps')")
    ap.add_argument("--name", default="MyTimeBox", help="local name (start) of the unit that "
                    "advertises nearby, for the scan check (default MyTimeBox; TimeBox-Dev on builds "
                    "before 2026-11-20)")
    ap.add_argument("--adv-seconds", type=int, default=12, help="bluetoothctl scan time of the "
                    "advertising check, s (default 12)")
    ap.add_argument("--scan-seconds", type=int, default=15, help="own scan time, s (default 15)")
    ap.add_argument("--port", help="serial port, passed to tbx.py")
    ap.add_argument("--out", type=Path, help="directory of the result files (default "
                    "analysis/bt/ctrl/traces/unit in the repository)")
    ap.add_argument("--dry-run", action="store_true", help="print the plan, touch nothing")
    ap.add_argument("-v", "--verbose", action="store_true", help="show tbx.py's output")
    a = ap.parse_args(argv)
    ids = [] if not a.ids else [i.strip().upper() for i in a.ids.split(",")]
    if any(not ID_RE.match(i) for i in ids):
        ap.error("--ids: IDs like B4,C11 (see 'tbx.py own steps')")
    if not 4 <= a.adv_seconds <= 120 or not 5 <= a.scan_seconds <= 900:
        ap.error("--adv-seconds 4..120, --scan-seconds 5..900")
    if not (1 <= len(a.name) <= 29 and all(0x20 < ord(c) < 0x7F for c in a.name)):
        ap.error("--name 1..29 printable characters, no spaces")
    if a.dry_run:
        return plan(ids, a)
    if not tbx_path().is_file():
        print(f"ablate: {tbx_path()} not found", file=sys.stderr)
        return 1
    if shutil.which("bluetoothctl") is None:
        print("ablate: bluetoothctl not found (the host's Bluetooth is the advertising check)",
              file=sys.stderr)
        return 1
    unit = Unit(a.port, a.verbose)
    base = (a.out or default_out()) / f"ablate-{datetime.now():%Y%m%d-%H%M%S}"
    rows = []
    try:
        table = steps(unit)
        what = {r[0]: r[2] for r in table}
        unknown = [i for i in ids if i not in what]
        if unknown:
            print(f"ablate: not skippable or unknown: {', '.join(unknown)} (own steps lists "
                  f"{len(table)} rows)", file=sys.stderr)
            return 1
        todo = ids or [r[0] for r in table]
        print(f"ablate: the baseline and {len(todo)} row(s); about "
              f"{(a.adv_seconds + a.scan_seconds + 12) * (len(todo) + 1) // 60 + 1} minutes")
        for n, rid in enumerate([BASELINE] + todo, 1):
            print(f"ablate: [{n}/{len(todo) + 1}] {rid}", flush=True)
            rows.append(one_row(unit, rid, what.get(rid, "no skip (baseline)"), a))
            print("ablate: " + " | ".join(rows[-1][:8]), flush=True)
            write_tables(rows, a, base)
    except (Dead, KeyboardInterrupt) as e:
        why = "interrupted" if isinstance(e, KeyboardInterrupt) else f"the unit stopped answering ({e})"
        print(f"\nablate: STOPPED, {why}", file=sys.stderr)
        try:
            Unit(a.port, False).tbx("own", "stop", timeout=20)
            print("ablate: told the radio to stop", file=sys.stderr)
        except Dead:
            print("ablate: the unit does not answer: the radio is in an unknown state; it stops "
                  "by itself 15 minutes after the last command", file=sys.stderr)
        if rows:
            print(write_tables(rows, a, base))
            print(f"ablate: partial result in {base}.md and .tsv", file=sys.stderr)
        return 3 if isinstance(e, Dead) else 1
    print()
    print(write_tables(rows, a, base))
    print(f"\nablate: written to {base}.md and {base}.tsv; radio off")
    return 0


if __name__ == "__main__":
    sys.exit(main())
