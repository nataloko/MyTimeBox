#!/usr/bin/env -S uv run --script
# /// script
# requires-python = ">=3.9"
# dependencies = []
# ///
"""Make firmware/test/ctrl-expected.txt, the register writes BBLib2 made in
the emulator (analysis/bt/ctrl/traces/adv-1250.log, scan-1250.log and
conn-1250.log, gitignored; plan 20 M1, M3 and M4) as plain address, width
and value data, for test/host_ctrl.c (plan 20 M2, M3, M4.1): every write of
our own controller must appear in it for the same phase.

Phases of the advertising trace (its PHASE lines):
  start     bblib_init, trim and TX config, HCI Reset (bring up, M1..M23)
  adv       LE_Set_Advertise_Enable (M24, D13)
  ring      the 1.2 s of advertising after it (E1..E7); the ring entries
            0x4F1100..0x4F119F as "ring0" (first halfword) and "ring1"
            (second), since their positions depend on time
and of the scan trace (passive, interval and window 10 ms, the air model on):
  scan      LE_Set_Scan_Enable (m3-scan-trace.md section 2)
  scanring  the 1.2 s of scanning after it (ring refills and the receive
            path, sections 3 and 4); ring entries as above
and of the page scan trace (m5-classic-trace.md 3.1, 4.1 to 4.3; the S1 run,
the master quiet after its FHS):
  classic   from the class of device command (0x0C24) to the end: the scan
            setup of the discoverable preset, the page scan hit and the
            slave's link setup; ring entries as above
and of the connection trace (m4-conn-trace.md, the scripted central's
default script):
  link      from the CONNECT_IND delivery (its AIR line) to the
            Disconnection Complete event: the connect path, the link setup,
            the events, the data path, the LL control answers, the update
            instant, the termination; after the Disconnection Complete only
            the interrupt enables 0x4F0100..0x4F013A (the vendor's module
            reset turns them off; ours at the end of the link); ring entries
            as above

Only writes to 0x4F0000..0x4F23FF are kept (baseband, shared RAM, RF),
without the addresses in it: no value other than zero at AdvA
(0x4F1018..0x4F101D, ours is random), at ScanA (0x4F101E..0x4F1023, the
unit's public address in the trace) or at the classic sync word of the BD
address (0x4F1280..0x4F128B, classic only, never written by us).
Runs of the same width and value at consecutive addresses are written as
one line "lo..hi". No vendor code is in the file, only the values the
hardware was given.

Usage: ctrl_expected.py [ADV_TRACE [OUT [SCAN_TRACE [CONN_TRACE [CLASSIC_TRACE]]]]]
"""
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
TRACES = ROOT / "analysis" / "bt" / "ctrl" / "traces"
TRACE = TRACES / "adv-1250.log"
SCAN_TRACE = TRACES / "scan-1250.log"
CONN_TRACE = TRACES / "conn-1250.log"
CLASSIC_TRACE = TRACES / "pagescan-1250.log"
OUT = ROOT / "firmware" / "test" / "ctrl-expected.txt"
RING_LO, RING_HI = 0x4F1100, 0x4F11A0
NO_ADDR = ((0x4F1018, 0x4F1024), (0x4F1280, 0x4F128C))   # device addresses left out


def phase_of(name: str, cur):
    if name == "bblib_init":
        return "start"
    if name == "cmd 0x200A":
        return "adv"
    if name.startswith("run"):
        return "ring"
    if name.startswith("cmd "):
        return None
    return cur


def phase_of_scan(name: str, cur):
    if name == "cmd 0x200C":
        return "scan"
    if name.startswith("run"):
        return "scanring"
    if name == "end":
        return cur
    return None


def phase_of_classic(name: str, cur):
    if name == "cmd 0x0C24" or cur == "classic":
        return "classic"
    return None


def read(trace: Path, phases, ring_phase: str, writes, ring):
    phase = None
    for line in trace.read_text().splitlines():
        f = line.split()
        if len(f) >= 3 and f[1] == "PHASE":
            phase = phases(" ".join(f[2:]), phase)
            continue
        if phase is None or len(f) < 8 or f[3] != "W":
            continue
        a, w, v = int(f[4], 16), int(f[5]), int(f[6], 16)
        if not 0x4F0000 <= a < 0x4F2400 or (v and any(lo <= a < hi for lo, hi in NO_ADDR)):
            continue
        if phase == ring_phase and RING_LO <= a < RING_HI:
            ring.add((f"ring{(a - RING_LO) // 2 % 2}", w, v))
        else:
            writes[phase].add((a, w, v))


def read_conn(trace: Path, writes, ring):
    phase = None
    for line in trace.read_text().splitlines():
        f = line.split()
        if len(f) >= 3 and f[1] == "AIR" and "CONNECT_IND delivered" in line:
            phase = "link"
            continue
        if len(f) >= 3 and f[1] == "HCI" and "Disconnection Complete" in line:
            phase = "end"
            continue
        if phase is None or len(f) < 8 or f[3] != "W":
            continue
        a, w, v = int(f[4], 16), int(f[5]), int(f[6], 16)
        if not 0x4F0000 <= a < 0x4F2400 or (v and any(lo <= a < hi for lo, hi in NO_ADDR)):
            continue
        if phase == "end" and not 0x4F0100 <= a <= 0x4F013A:
            continue
        if RING_LO <= a < RING_HI:
            ring.add((f"ring{(a - RING_LO) // 2 % 2}", w, v))
        else:
            writes["link"].add((a, w, v))


def main(argv) -> int:
    trace = Path(argv[1]) if len(argv) > 1 else TRACE
    out = Path(argv[2]) if len(argv) > 2 else OUT
    scan_trace = Path(argv[3]) if len(argv) > 3 else SCAN_TRACE
    conn_trace = Path(argv[4]) if len(argv) > 4 else CONN_TRACE
    classic_trace = Path(argv[5]) if len(argv) > 5 else CLASSIC_TRACE
    writes = {"start": set(), "adv": set(), "ring": set(), "scan": set(), "scanring": set(),
              "link": set(), "classic": set()}
    ring, scan_ring, link_ring, classic_ring = set(), set(), set(), set()
    read(trace, phase_of, "ring", writes, ring)
    read(scan_trace, phase_of_scan, "scanring", writes, scan_ring)
    read_conn(conn_trace, writes, link_ring)
    read(classic_trace, phase_of_classic, "classic", writes, classic_ring)
    lines = [
        "# ctrl-expected.txt: the register writes BBLib2 made in the emulator for an",
        "# advertiser (analysis/bt/ctrl/traces/adv-1250.log, plan 20 M1), a passive",
        "# scanner (scan-1250.log, M3), an LE peripheral link (conn-1250.log, M4) and a",
        "# classic page scan hit (pagescan-1250.log, M5.0), as data, made by",
        "# firmware/test/ctrl_expected.py; read by test/host_ctrl.c (plan 20 M2, M3, M4.1,",
        "# M5.1).",
        "# phase  address or lo..hi (same width and value, consecutive)  width  value",
    ]
    for ph in ("start", "adv", "ring", "scan", "scanring", "link", "classic"):
        rows = sorted(writes[ph], key=lambda t: (t[1], t[2], t[0]))
        runs = []
        for a, w, v in rows:
            if runs and runs[-1][1] + w == a and tuple(runs[-1][2:]) == (w, v):
                runs[-1][1] = a
            else:
                runs.append([a, a, w, v])
        for lo, hi, w, v in sorted(runs):
            where = f"0x{lo:06X}" if lo == hi else f"0x{lo:06X}..0x{hi:06X}"
            lines.append(f"{ph} {where} {w} 0x{v:0{2 * w}X}")
        if ph in ("ring", "scanring", "link", "classic"):
            for name, w, v in sorted({"ring": ring, "scanring": scan_ring, "link": link_ring,
                                      "classic": classic_ring}[ph]):
                lines.append(f"{ph} {name} {w} 0x{v:0{2 * w}X}")
    out.write_text("\n".join(lines) + "\n")
    print(f"{out}: {len([ln for ln in lines if not ln.startswith('#')])} lines")
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv))
