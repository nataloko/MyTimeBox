#!/usr/bin/env -S uv run --script
# /// script
# requires-python = ">=3.10"
# dependencies = []
# ///
"""tools/ble.py without a radio: argument parsing, the notification line joiner,
the time sync line. bleak is imported only inside the radio functions, so this
needs neither bleak nor Bluetooth."""
import contextlib
import importlib.util
import io
import os
import sys
import time

HERE = os.path.dirname(os.path.abspath(__file__))
spec = importlib.util.spec_from_file_location("ble", os.path.join(HERE, "..", "..", "tools", "ble.py"))
ble = importlib.util.module_from_spec(spec)
spec.loader.exec_module(ble)
assert "bleak" not in sys.modules, "ble.py imported bleak at import time"
assert "dbus_fast" not in sys.modules, "ble.py imported dbus_fast at import time"

fails = 0


def check(name, ok, info=""):
    global fails
    print(("ok   " if ok else "FAIL ") + name + (f"  {info}" if info and not ok else ""))
    fails += 0 if ok else 1


def run(argv):
    out, err = io.StringIO(), io.StringIO()
    with contextlib.redirect_stdout(out), contextlib.redirect_stderr(err):
        try:
            ble.build_parser().parse_args(argv)
            code = 0
        except SystemExit as e:
            code = e.code
    return code, out.getvalue() + err.getvalue()


# --help of every command
code, text = run(["--help"])
check("--help", code == 0 and all(c in text for c in ("scan", "pair", "cmd", "shell")))
for c in ("scan", "pair", "cmd", "shell"):
    code, text = run([c, "--help"])
    check(f"{c} --help", code == 0 and "usage" in text.lower())
code, text = run(["pair", "--help"])
flat = " ".join(text.split())
check("pair help mentions pairing mode", "pairing mode" in flat and "Just Works" in flat)
code, text = run(["cmd", "--help"])
check("cmd help has --time-sync, --wait, --addr, -v",
      all(w in text for w in ("--time-sync", "--wait", "--addr", "--verbose")))

# bad arguments: exit code 2
for argv in (["bogus"], [], ["scan", "--time", "x"], ["cmd", "--wait"], ["pair", "--nope"]):
    check(f"bad args {argv}", run(argv)[0] == 2)
with contextlib.redirect_stderr(io.StringIO()):
    for argv in (["cmd"], ["cmd", ""], ["cmd", "X" * 281]):
        try:
            ble.main(argv)
            code = 0
        except SystemExit as e:
            code = e.code
        check(f"main {argv[:2]} exits 2", code == 2)

a = ble.build_parser().parse_args(["cmd", "--addr", "AA:BB:CC:DD:EE:FF", "--wait", "5", "PING", "STATUS"])
check("cmd parsed", a.addr == "AA:BB:CC:DD:EE:FF" and a.wait == 5 and a.lines == ["PING", "STATUS"])
check("defaults", ble.build_parser().parse_args(["scan"]).time == 5
      and ble.build_parser().parse_args(["cmd", "PING"]).wait == 3)

# line joiner
j = ble.LineJoiner()
msg = b"@@BTLE link=up handle=0040 peer=c2:00:00:08:9c:27 ptype=random enc=1 bonded=1\n"
pieces = [msg[i:i + 20] for i in range(0, len(msg), 20)]
got = []
for p in pieces:
    got += j.feed(p)
check("joiner: 20 byte pieces", got == [msg.decode().strip()], got)
j = ble.LineJoiner()
check("joiner: several lines in one piece",
      j.feed(b"@@A 1\n@@B 2\r\n@@C") == ["@@A 1", "@@B 2"] and j.feed(b" 3\n") == ["@@C 3"])
j = ble.LineJoiner()
check("joiner: split in the newline pair", j.feed(b"@@A\r") == [] and j.feed(b"\n@@B\n") == ["@@A", "@@B"])
check("joiner: empty lines dropped, bytearray ok", ble.LineJoiner().feed(bytearray(b"\n\n@@X\n")) == ["@@X"])
check("joiner: bad utf8 survives", len(ble.LineJoiner().feed(b"@@\xff\n")) == 1)

# time sync line
t = time.mktime((2026, 11, 14, 18, 0, 5, 0, 0, -1))
check("sync line format", ble.time_sync_line(int(t)) == "TIME 2026-11-14 18:00:05")
check("sync target", ble.time_sync_target(t + 0.2) == int(t) + 1 and ble.time_sync_target(t + 0.9) == int(t) + 2)

# line checks and error classes
check("check_line strips prefix", ble.check_line("@@TBX PING \n") == "PING")
try:
    ble.check_line("A" * 281)
    check("check_line long refused", False)
except ValueError:
    check("check_line long refused", True)
check("check_line takes 280 bytes (plan 24: a SETTINGS LOAD is 254)", ble.check_line("A" * 280) == "A" * 280)
check("encryption error detected",
      ble.is_encryption_error(Exception("Insufficient Encryption (0x0f)"))
      and not ble.is_encryption_error(Exception("timeout")))

# finding the speaker: by its service, else by the exact name (BlueZ hides the
# advertised service of a device it knows from a classic bond); never the stock unit
U = ble.SERVICE_UUID
check("unit by service", ble.unit_match(None, [U.upper()]) == "service")
check("unit by name only", ble.unit_match("TimeBox-Dev", ["0000110b-0000-1000-8000-00805f9b34fb"]) == "name")
check("unit by its per unit name (plan 14 D3)", ble.unit_match("TimeBox-Dev-2110", None) == "name"
      and ble.unit_match("TimeBox-Dev-A0F3", []) == "name")
check("near misses not taken", all(ble.unit_match(n, []) == "" for n in (
      "TimeBox-Dev-211", "TimeBox-Dev-21100", "TimeBox-Dev-21g0", "TimeBox-Dev-a0f3", "TimeBox-Dev_2110")))
check("unit by the name since 2026-11-20", ble.unit_match("MyTimeBox", None) == "name"
      and ble.unit_match("MyTimeBox-2110", []) == "name" and ble.unit_match("MyTimeBox-6A29", None) == "name")
check("its near misses not taken", all(ble.unit_match(n, []) == "" for n in (
      "MyTimeBox-211", "MyTimeBox-21100", "MyTimeBox-21g0", "mytimebox-2110", "MyTimeBox_2110")))
check("stock unit and others not taken", ble.unit_match("TimeBox-Evo-audio", []) == ""
      and ble.unit_match("timebox-dev", None) == "" and ble.unit_match(None, None) == "")
picked = ble.pick_units([("a", "TimeBox-Dev", [], -30), ("b", "x", [U], -80), ("c", "TimeBox-Evo-audio", [], -20),
                         ("d", None, [U], -40), ("e", "TimeBox-Dev", None, None)])
check("pick: service first, strongest first, by name after, stock unit left out",
      [p[0] for p in picked] == ["d", "b", "a", "e"] and picked[2][2] == "name", picked)

# the pairing agent accepts only Just Works from the speaker being paired
W = "/org/bluez/hci0/dev_58_29_D3_89_21_10"
check("agent: Just Works from the speaker accepted", ble.agent_answer("RequestAuthorization", W, W))
check("agent: another device refused",
      not ble.agent_answer("RequestAuthorization", "/org/bluez/hci0/dev_00_11_22_33_44_55", W))
check("agent: codes refused", not any(ble.agent_answer(m, W, W) for m in (
      "RequestConfirmation", "RequestPinCode", "RequestPasskey", "AuthorizeService", "DisplayPinCode")))

# the system bus inside distrobox
have = lambda *paths: (lambda p: p in paths)
check("bus: host socket used in the container",
      ble.system_bus_default({}, have(ble.HOST_BUS)) == "unix:path=" + ble.HOST_BUS)
check("bus: left alone when set or the usual socket exists",
      ble.system_bus_default({"DBUS_SYSTEM_BUS_ADDRESS": "x"}, have(ble.HOST_BUS)) == ""
      and ble.system_bus_default({}, have("/run/dbus/system_bus_socket", ble.HOST_BUS)) == ""
      and ble.system_bus_default({}, have()) == "")

check("exc_text: a timeout without a message", ble.exc_text(TimeoutError()) == "TimeoutError"
      and ble.exc_text(Exception(" x ")) == "x")
code, text = run(["pair", "--help"])
flat = " ".join(text.split())
check("pair help: trusted, agent, PING", all(w in flat for w in ("trusted", "agent", "PING", "over LE")))

print("check_ble_tool: " + ("all passed" if not fails else f"{fails} FAILED"))
sys.exit(1 if fails else 0)
