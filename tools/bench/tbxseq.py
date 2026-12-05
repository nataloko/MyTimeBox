#!/usr/bin/env -S uv run --script
# /// script
# requires-python = ">=3.9"
# dependencies = []
# ///
"""Log every device line to a file while sending commands at set times.

    tbxseq.py LOGFILE SECONDS 't1:@@TBX CMD' 't2:@@TBX CMD' ...

Times are seconds from the start. Prints lines with "audio", "voice",
"INIT", "TIMEBOX", "exc", "abort", "stall", "@@" or "wdt" as they come."""
import os, re, select, sys, time
PORT = "/dev/serial/by-id/usb-TinyUSB_TinyUSB_Device_123456-if02"
log, total = sys.argv[1], float(sys.argv[2])
plan = sorted((float(a.split(":", 1)[0]), a.split(":", 1)[1]) for a in sys.argv[3:])
os.system(f"stty -F {PORT} 115200 raw -echo")
fd = os.open(PORT, os.O_RDWR | os.O_NOCTTY)
show = re.compile(r"audio|voice|INIT|TIMEBOX|exc|abort|stall|@@|wdt|selftest|PASS|FAIL|undef", re.I)
t0, buf, out = time.monotonic(), b"", open(log, "w")
while (now := time.monotonic() - t0) < total:
    while plan and plan[0][0] <= now:
        cmd = plan.pop(0)[1]
        for ch in (cmd + "\n").encode():   # paced: the unit's receiver slips on back to back bytes
            os.write(fd, bytes([ch]))
            time.sleep(0.001)
        out.write(f"{now:8.3f} > {cmd}\n")
        print(f"{now:8.3f} > {cmd}", flush=True)
    r, _, _ = select.select([fd], [], [], 0.05)
    if r:
        buf += os.read(fd, 4096)
        while b"\n" in buf:
            line, buf = buf.split(b"\n", 1)
            s = line.decode("ascii", "replace").replace("\0", "").rstrip()
            out.write(f"{now:8.3f} {s}\n")
            if show.search(s) and "hb: " not in s:
                print(f"{now:8.3f} {s}"[:200], flush=True)
out.close()
