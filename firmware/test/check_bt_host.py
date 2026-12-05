#!/usr/bin/env -S uv run --script
# /// script
# requires-python = ">=3.9"
# dependencies = []
# ///
"""Bluetooth stage 2 on the host (analysis/bt/07-stage2-plan.md section
3.11): runs build/host_bt, which links the real BTstack v1.8.3, the
firmware's bt/bt_port.c, bt/bt_host.c, bt/bt_hci.c and platform/flash.c,
built as the shipped firmware is (CTRL_HCI: BTstack on our own
controller), against the fake of our controller's HCI layer in
test/host_hcictl.c and a scripted phone and LE central (test/host_bt.c),
then reads its output. Until plan 20 M8.4 the fake was BBLib2's
(test/host_bblib.c with bt/bt_hw.c); the shared code keeps its checks.

host_bt prints one line per check ("ok" / "FAIL"; "XFAIL" would be a known
firmware bug that is not fixed yet), "NUM name value" figures measured in
the simulation, "INFO" lines, the reply lines of the command link and the
HCI commands BTstack sent. This script

  * fails on any FAIL line, a crash of a boot, or a missing SUMMARY line;
  * lists XFAIL lines (known firmware bugs) and XPASS lines (fixed ones);
  * checks the BT STATUS line against plan section 4: the fields in that
    order, name= directly followed by disc=, addresses in the right form,
    and the other replies of the stage 2 words (on, off, pair, forget,
    disconnect, newaddr, trace, BTLINK, BTNZ; no irqmask, a BBLib2 probe);
  * checks that every HCI command BTstack sent is one our controller's HCI
    layer handles (ctrl/ctrl_hci.c's list, which the fake follows), and
    that the fake answered none with "unknown command" (UNKNOWN lines).

Usage: check_bt_host.py   (after building build/host_bt)
Exit code 0 when everything passes.
"""
import re
import subprocess
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
BIN = ROOT / "firmware" / "build" / "host_bt"
IMAGE = ROOT / "firmware" / "build" / "timebox-ownhost.bin"      # the real build for the update link cases (42 to 48)

failures = 0

STATUS_ORDER = ["state", "addr", "le", "name", "disc", "pair", "links", "keys", "bank", "used",
                "erases", "erasel", "shim", "nz", "nocp", "acltx", "aclrx", "a2dp", "rate", "bitpool", "avrcp", "vol", "recon", "heap", "ring", "drops", "upd", "uhost"]

MAC = r"[0-9a-f]{2}(?::[0-9a-f]{2}){5}"
REPLIES = [
    ("BT on ok", r"@@BT on rc=1 ms=\d+ hw=\d+ host=\d+ heap=\d+/\d+"),
    ("BT on failed", r"@@BT on rc=0 step=(?:board|pulse|params|ana|heap|init|host|audio|raw|keys|entropy)"),
    ("BT off", r"@@BT off ms=\d+ links=\d+"),
    ("BT pair", r"@@BT pair s=\d+"),
    ("BT forget", r"@@BT forget( peer=[0-9a-f:]{17})? keys=\d+/\d+"),
    ("BT disconnect", r"@@BT disconnect n=\d+"),
    ("BT newaddr", rf"@@BT newaddr addr={MAC} le={MAC} keys=\d+/\d+"),
    ("BT trace", r"@@BT trace (?:on|off)"),
    ("BT hold", r"@@BT hold (?:on|off)"),
    ("BT erasekeys", r"@@BT erasekeys ok=\d+"),
    ("BT avrcp", r"@@BT avrcp (?:play|pause|next|prev) rc=[0-9a-f]{2}"),
    ("BT reconnect", r"@@BT reconnect rc=[0-9a-f]{2}"),
    ("BT connect", rf"@@BT connect rc=[0-9a-f]{{2}} peer={MAC} enc=[01] ms=\d+"),
    ("BTLINK", rf"@@BTLINK handle=[0-9a-f]{{4}} type=(?:classic|le) peer={MAC} role=(?:central|peripheral) enc=[01]"),
    ("BTNZ", r"@@BTNZ op=[0-9a-f]{4} status=[0-9a-f]{2}"),
    # plan 13 step 13.0: "@@TBX BT LE" (the same line answers LESTAT over LE)
    ("BTLE", rf"@@BTLE link=(?:up|none) handle=(?:[0-9a-f]{{4}}|none) peer=(?:{MAC}|none) "
             r"ptype=(?:public|random|publicid|randomid|none) enc=[01] bonded=[01] keysize=\d+ mtu=\d+ "
             r"interval=\d+ latency=\d+ timeout=\d+ dlen=(?:\d+|none) sub=[01] adv=(?:on|off) "
             r"bts=\d+/\d+/\d+ heap=\d+ classic=\d+ a2dp=(?:off|connected|open|streaming) pairs=\d+ "
             r"reenc=\d+ notes=\d+ drops=\d+$"),
]

# the HCI commands our controller's HCI layer handles (the list at the top of ctrl/ctrl_hci.c); anything else
# it answers with status 01 (unknown command)
OWN_HCI = {
    0x0405: "Create_Connection", 0x0406: "Disconnect", 0x0408: "Create_Connection_Cancel",
    0x0409: "Accept_Connection_Request", 0x040a: "Reject_Connection_Request",
    0x040b: "Link_Key_Request_Reply", 0x040c: "Link_Key_Request_Negative_Reply",
    0x0411: "Authentication_Requested", 0x0413: "Set_Connection_Encryption",
    0x041b: "Read_Remote_Supported_Features", 0x041c: "Read_Remote_Extended_Features",
    0x042b: "IO_Capability_Request_Reply", 0x0434: "IO_Capability_Request_Negative_Reply",
    0x042c: "User_Confirmation_Request_Reply", 0x042d: "User_Confirmation_Request_Negative_Reply",
    0x080f: "Write_Default_Link_Policy_Settings", 0x0c01: "Set_Event_Mask", 0x0c03: "Reset",
    0x0c13: "Write_Local_Name", 0x0c14: "Read_Local_Name", 0x0c17: "Read_Page_Timeout",
    0x0c18: "Write_Page_Timeout", 0x0c19: "Read_Scan_Enable", 0x0c1a: "Write_Scan_Enable",
    0x0c23: "Read_Class_Of_Device", 0x0c24: "Write_Class_Of_Device", 0x0c45: "Write_Inquiry_Mode",
    0x0c52: "Write_Extended_Inquiry_Response", 0x0c56: "Write_Simple_Pairing_Mode",
    0x0c6d: "Write_LE_Host_Supported", 0x1001: "Read_Local_Version_Information",
    0x1002: "Read_Local_Supported_Commands", 0x1003: "Read_Local_Supported_Features",
    0x1005: "Read_Buffer_Size", 0x1009: "Read_BD_ADDR", 0x1408: "Read_Encryption_Key_Size",
    0x2001: "LE_Set_Event_Mask", 0x2002: "LE_Read_Buffer_Size", 0x2003: "LE_Read_Local_Supported_Features",
    0x2005: "LE_Set_Random_Address", 0x2006: "LE_Set_Advertising_Parameters", 0x2008: "LE_Set_Advertising_Data",
    0x2009: "LE_Set_Scan_Response_Data", 0x200a: "LE_Set_Advertise_Enable", 0x2013: "LE_Connection_Update",
    0x2017: "LE_Encrypt", 0x2018: "LE_Rand", 0x201a: "LE_Long_Term_Key_Request_Reply",
    0x201b: "LE_Long_Term_Key_Request_Negative_Reply",
}

def check(cond, msg):
    global failures
    print(("ok   " if cond else "FAIL ") + msg, flush=True)
    if not cond:
        failures += 1


def main():
    if not BIN.exists():
        print(f"FAIL {BIN} is missing (build it first: firmware/check.sh does)")
        return 1
    run = subprocess.run([str(BIN), "--image", str(IMAGE)], capture_output=True, text=True, timeout=300)
    lines = run.stdout.splitlines()

    checks = [ln for ln in lines if ln.startswith(("ok   ", "FAIL ", "XFAIL ", "XPASS "))]
    n_ok = sum(ln.startswith("ok   ") for ln in lines)
    bad = [ln for ln in lines if ln.startswith("FAIL ")]
    xfail = [ln for ln in lines if ln.startswith("XFAIL ")]
    xpass = [ln for ln in lines if ln.startswith("XPASS ")]
    summary = next((ln for ln in lines if ln.startswith("SUMMARY ")), "")

    # the per case lines, as host_bt printed them
    for ln in lines:
        if ln.startswith(("ok   ", "FAIL ", "XFAIL ", "XPASS ", "     | ")):
            print(ln if len(ln) < 220 else ln[:217] + "...")
    print(f"host_bt: {len(checks)} checks, {n_ok} ok, {len(bad)} FAIL, {len(xfail)} XFAIL, "
          f"{len(xpass)} XPASS; {summary}")
    check(run.returncode == 0 and summary and not bad,
          f"host_bt exits 0 with no FAIL line (rc {run.returncode}, stderr: {run.stderr.strip()[:200]!r})")
    check(len(checks) >= 150 and "boots_failed=0" in summary,
          "every boot ran to its end (no crash, no failed boot)")
    if xfail:
        print("== known firmware bugs (expected failures, see the report):")
        for ln in xfail:
            print("   " + ln)
    if xpass:
        print("== expected failures that now pass (remove their marks):")
        for ln in xpass:
            print("   " + ln)

    # the nine cases of plan 3.11 and the later ones are all there
    for case in range(1, 17):
        got = any(re.match(rf"ok\s+{case} ", ln) for ln in lines)
        check(got, f"plan 3.11 case {case} ran and has passing checks")

    # the stage 5 cases (AVRCP, plan 3.8): 27 connect, 28 phone volume, 29 echo and our changes,
    # 30 keys, 31 press timeout, 32 unit opens and glare, 33 play status, 34 BT OFF / ON, 35 cycles
    for case in range(27, 36):
        got = any(re.match(rf"ok\s+{case} ", ln) for ln in lines)
        check(got, f"stage 5 case {case} ran and has passing checks")

    # stage 5 D7, the reconnect at power on: 36 the phone answers, 37 away, 38 the phone first,
    # 39 BT OFF / ON, 40 no stored key and the last phone, 41 its corners (review 2026-11-14),
    # 49 the one retry after a link that was not encrypted (plan 11 step 5.3)
    for case in list(range(36, 42)) + [49]:
        got = any(re.match(rf"ok\s+{case} ", ln) for ln in lines)
        check(got, f"stage 5 D7 case {case} ran and has passing checks")

    # plan 11, the update link with a scripted PC (RFCOMM by hand): 42 the link opens (READY v2, upd=link, then
    # upd=writing), 43 a full image into the inactive slot and the SWITCH, 44 a lost link and the resumed run, 45 the
    # refusals (an unbonded link, a second session, SWITCH without or with a wrong CRC, REBOOT), 46 the PC never the
    # last phone, 47 a tone stopped, 48 the reboot rules (review 2026-11-14); 50 to 55 the update host (R8): no
    # audio from it, never the last phone, FORGET, the tags over a power cut
    for case in list(range(42, 49)) + list(range(50, 56)):
        got = any(re.match(rf"ok\s+{case} ", ln) for ln in lines)
        check(got, f"plan 11 case {case} ran and has passing checks")

    # plan 12, the alarms: 47 ring (the update link ends a ring) and 56 (a ring while the phone streams; plan 18:
    # the phone paused, the tune at once with the radio on, its packets dropped if it goes on, a stream start refused)
    for case in ("47 ring", "56 alarm"):
        got = any(ln.startswith(f"ok   {case}") for ln in lines)
        check(got, f"plan 12 case {case} ran and has passing checks")

    # plan 13 step 13.0, the app link over LE: 57 database, encryption, pairing, PING and LESTAT; 58 the stored key
    # after a power cycle; 59 beside a stream with AVRCP (heap figures); 60 beside a classic link alone
    for case in range(57, 61):
        got = any(re.match(rf"ok\s+{case} ", ln) for ln in lines)
        check(got, f"plan 13 case {case} ran and has passing checks")

    # plan 16 D7, the sound effects of the phone's classic link (67): the gate, once per link, LE, BT OFF, the
    # update host
    for case in ("67 effects", "67 update host"):
        got = any(ln.startswith(f"ok   {case}") for ln in lines)
        check(got, f"plan 16 D7 case {case} ran and has passing checks")

    print("== figures measured in the simulation")
    nums = {}
    for ln in lines:
        m = re.fullmatch(r"NUM (\S+) (\d+)", ln)
        if m:
            nums[m.group(1)] = int(m.group(2))
    for k, v in nums.items():
        print(f"   {k} = {v}")
    for ln in lines:
        if ln.startswith("INFO "):
            print("   " + ln[5:])

    print("== BT STATUS line (plan section 4)")
    status = [ln[6:] for ln in lines if ln.startswith("REPLY @@BTSTATUS ")]
    check(len(status) >= 8, f"BT STATUS lines seen: {len(status)}")
    seen = [ln for ln in lines if ln.startswith("STATUSLINE ")]
    status += [ln[11:] for ln in seen]
    order_ok = True
    for ln in status:
        # the line was written in two parts; the second part repeats nothing
        names = re.findall(r"(?:^| )([a-z][a-z0-9]*)=", ln.replace("@@BTSTATUS", "", 1))
        if names != STATUS_ORDER:
            order_ok = False
            print(f"     | fields {names}")
    check(order_ok, "every BT STATUS line carries the fields of plan section 4 in that order")
    check(all(re.search(r" name=\S+ disc=[01] pair=\d+ links=\d+ keys=\d+/\d+ ", ln) for ln in status),
          "name= is directly followed by disc= (then pair, links, keys)")
    check(all(re.search(rf"^@@BTSTATUS state=(?:off|raw|starting|on|stopping) addr=(?:{MAC}|none) le=(?:{MAC}|none) ", ln)
              for ln in status), "state, addr and le are in the documented form")
    check(all(re.search(r" bitpool=\d+ avrcp=(?:off|up) vol=(?:\d|[1-9]\d|1[01]\d|12[0-7]) recon=", ln)
              for ln in status), "avrcp=<off|up> vol=<0..127> follow bitpool= (stage 5)")
    check(all(re.search(r" recon=(?:off|paging|search|done|failed) heap=", ln) for ln in status),
          "recon=<off|paging|search|done|failed> follows vol= (stage 5 D7, plan 23)")
    check(all(re.search(r" heap=\d+/\d+ ring=\d+/\d+ drops=\d+ upd=", ln) for ln in status),
          "heap=<bb peak>/<host peak> ring=<peak>/<size> drops=<n> follow recon=")
    check(all(re.search(rf" upd=(?:off|link|writing) uhost=(?:{MAC}|none)$", ln) for ln in status),
          "upd=<off|link|writing> (plan 11), then the line ends with uhost=<address|none> (plan 11 R8)")

    print("== replies of the stage 2 words")
    replies = [ln[6:] for ln in lines if ln.startswith("REPLY ")]
    for name, rx in REPLIES:
        hits = [r for r in replies if re.match(rx, r)]
        check(bool(hits), f"{name}: seen, e.g. {hits[0] if hits else 'none'!r}")
    stray = [r for r in replies if r.startswith("@@BTSTATUS") is False and
             not any(re.match(rx + r"(?: |$)", r) for _, rx in REPLIES)]
    check(not stray, f"every other @@BT reply has the documented form ({stray[:3]})")

    print("== HCI commands BTstack sent")
    sent = sorted({int(ln.split()[1], 16) for ln in lines if ln.startswith("SEEN ")})
    unlisted = [op for op in sent if op not in OWN_HCI]
    check(not unlisted, "every command BTstack sent is one our controller's HCI layer handles "
                        f"(not in ctrl_hci.c's list: {[hex(o) for o in unlisted]})")
    answered_01 = sorted({ln.split()[1] for ln in lines if ln.startswith("UNKNOWN ")})
    check(not answered_01, f"the fake answered no command with status 01, unknown ({answered_01})")
    print("   sent: " + ", ".join(f"{op:04x} {OWN_HCI.get(op, '?')}" for op in sent))

    print()
    print(f"check_bt_host.py: {'all checks passed' if not failures else str(failures) + ' FAILED'}")
    return 1 if failures else 0


if __name__ == "__main__":
    sys.exit(main())
