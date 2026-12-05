#!/usr/bin/env python3
# /// script
# requires-python = ">=3.9"
# ///
"""test/host_hcictl.c, the fake of our controller's HCI layer that host_bt and host_cmd run on
(plan 20 M8.4 step 5), copies four things from the controller because they are private to its
sources: Read Local Supported Commands' bitmap (ctrl_hci.c commands[]), the parameter length each
known command needs (ctrl_hci.c plen_of), the LMP feature page 0 (ctrl_classic.c ctrl_cl_feat0)
and the size of the classic link state ctrl_cl_open takes from the heap (sizeof(struct cl) of
ctrl_classic.c, CL_BYTES). This check fails when a copy no longer matches its original, so a
change to the controller cannot leave the fake behind without notice.

The struct size comes from the DWARF of the controller's ARM object (build/own/ctrl_classic.o,
which check.sh builds first) through arm-none-eabi-objdump.

Usage: check_hcictl.py   (from check.sh, after the CTRL=own HOST=1 build)"""
import re
import shutil
import subprocess
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
FW = ROOT / "firmware"
FAKE = FW / "test" / "host_hcictl.c"
HCI = FW / "ctrl" / "ctrl_hci.c"
CLASSIC = FW / "ctrl" / "ctrl_classic.c"
OBJ = FW / "build" / "own" / "ctrl_classic.o"

failures = 0


def ok(msg):
    print(f"ok   {msg}")


def fail(msg):
    global failures
    failures += 1
    print(f"FAIL {msg}")


def block(text, start):
    """the text from the line that starts with start to the next line that is only '}' or '};'"""
    i = text.find(start)
    if i < 0:
        return None
    m = re.compile(r"^\}\s*;?\s*$", re.M).search(text, i)
    return text[i:m.end()] if m else None


def commands(text, where):
    b = block(text, "static const uint8_t commands[][2] = {")
    if b is None:
        fail(f"{where}: no commands[][2] table")
        return None
    return [(int(o), int(v, 16)) for o, v in re.findall(r"\{\s*(\d+)\s*,\s*(0x[0-9A-Fa-f]+)\s*\}", b)]


def plen_of(text, where):
    b = block(text, "static uint32_t plen_of(uint32_t op)")
    if b is None:
        fail(f"{where}: no plen_of")
        return None
    out = {}
    for line in b.splitlines():
        ops = re.findall(r"case\s+(0x[0-9A-Fa-f]+)\s*:", line)
        r = re.search(r"return\s+(\d+)\s*;", line)
        if ops and r:
            for o in ops:
                out[int(o, 16)] = int(r.group(1))
    return out


def main():
    fake, hci, classic = FAKE.read_text(), HCI.read_text(), CLASSIC.read_text()

    a, b = commands(fake, "host_hcictl.c"), commands(hci, "ctrl_hci.c")
    if a is not None and b is not None:
        if a == b and a:
            ok(f"supported commands: the fake's {len(a)} octets equal ctrl_hci.c's commands[]")
        else:
            fail(f"supported commands differ: fake {a}, ctrl_hci.c {b}")

    a, b = plen_of(fake, "host_hcictl.c"), plen_of(hci, "ctrl_hci.c")
    if a is not None and b is not None:
        if a == b and a:
            ok(f"parameter lengths: the fake's plen_of equals ctrl_hci.c's for {len(a)} commands")
        else:
            diff = sorted(set(a.items()) ^ set(b.items()))
            fail(f"plen_of differs: {[(hex(o), n) for o, n in diff]}")

    m = re.search(r"static const uint8_t feat0\[8\] = \{([^}]*)\}", fake)
    n = re.search(r"const uint8_t ctrl_cl_feat0\[8\] = \{([^}]*)\}", classic)
    d = re.search(r"#define\s+CL_FEAT0_B0\s+(0x[0-9A-Fa-f]+)U", classic)
    if not (m and n and d):
        fail("feature page 0: a table or CL_FEAT0_B0 not found")
    else:
        fv = [int(x, 0) for x in m.group(1).replace(" ", "").split(",")]
        cv = [int(d.group(1), 16) if x.strip() == "CL_FEAT0_B0" else int(x, 0) for x in n.group(1).split(",")]
        if fv == cv:
            ok(f"LMP features page 0: the fake's {' '.join(f'{x:02X}' for x in fv)} equal ctrl_cl_feat0")
        else:
            fail(f"LMP features page 0 differ: fake {fv}, ctrl_classic.c {cv}")

    m = re.search(r"#define\s+CL_BYTES\s+(\d+)U", fake)
    objdump = shutil.which("arm-none-eabi-objdump")
    if not m:
        fail("CL_BYTES not found in host_hcictl.c")
    elif not objdump or not OBJ.exists():
        fail(f"struct cl: {OBJ.relative_to(ROOT)} or arm-none-eabi-objdump missing (run after the "
             "CTRL=own HOST=1 build, in divoom-fw)")
    else:
        dw = subprocess.run([objdump, "--dwarf=info", str(OBJ)], capture_output=True, text=True).stdout
        size = None
        # a DW_TAG_structure_type entry named cl, then its DW_AT_byte_size within the same entry
        for e in re.finditer(r"DW_TAG_structure_type\)(.*?)(?=\n\s*<\d+><[0-9a-f]+>: Abbrev)", dw, re.S):
            body = e.group(1)
            if re.search(r"DW_AT_name\s*:\s*(\(indirect string[^)]*\):\s*)?cl\s*$", body, re.M):
                s = re.search(r"DW_AT_byte_size\s*:\s*(0x[0-9a-f]+|\d+)", body)
                if s:
                    size = int(s.group(1), 0)
                    break
        if size is None:
            fail(f"struct cl not found in the DWARF of {OBJ.name}")
        elif size == int(m.group(1)):
            ok(f"the classic link state: CL_BYTES {size} = sizeof(struct cl) of ctrl_classic.o")
        else:
            fail(f"CL_BYTES {m.group(1)} but sizeof(struct cl) is {size} (ctrl_classic.o's DWARF)")

    print(f"check_hcictl: {'all checks passed' if not failures else f'{failures} failure(s)'}")
    return 1 if failures else 0


if __name__ == "__main__":
    sys.exit(main())
