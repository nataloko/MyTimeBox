#!/usr/bin/env -S uv run --script
# /// script
# requires-python = ">=3.9"
# dependencies = []
# ///
"""Decode the HCI events a phone snoop log holds about one remote device:
remote version, features (page 0 and extended), IO capability, name,
connection complete, encryption, and the phone's commands to that device.

    snoopev.py BDADDR FILE...
"""
import struct
import sys

EV = {0x03: "Connection_Complete", 0x04: "Connection_Request", 0x07: "Remote_Name_Request_Complete",
      0x0B: "Read_Remote_Supported_Features_Complete", 0x0C: "Read_Remote_Version_Information_Complete",
      0x23: "Read_Remote_Extended_Features_Complete", 0x31: "IO_Capability_Request",
      0x32: "IO_Capability_Response", 0x33: "User_Confirmation_Request", 0x36: "Simple_Pairing_Complete",
      0x08: "Encryption_Change", 0x59: "Encryption_Change_v2", 0x3D: "Remote_Host_Supported_Features_Notification",
      0x05: "Disconnection_Complete", 0x12: "Role_Change", 0x14: "Mode_Change", 0x1B: "Max_Slots_Change",
      0x2F: "Extended_Inquiry_Result", 0x22: "Inquiry_Result_with_RSSI"}


def parse(path):
    d = open(path, "rb").read()
    off = 16
    while off + 24 <= len(d):
        olen, ilen, flags, drops, ts = struct.unpack(">IIIIq", d[off:off + 24])
        yield flags, ts, d[off + 24:off + 24 + ilen]
        off += 24 + ilen


def main():
    addr = bytes.fromhex(sys.argv[1].replace(":", ""))[::-1]
    handles = set()
    for path in sys.argv[2:]:
        print(f"== {path}")
        for flags, ts, p in parse(path):
            if not p or p[0] != 4:
                continue
            code, plen = p[1], p[2]
            b = p[3:3 + plen]
            if code == 0x03 and len(b) >= 11 and b[3:9] == addr:
                h = struct.unpack("<H", b[1:3])[0]
                handles.add(h)
                print(f"  Connection_Complete status {b[0]:#x} handle {h:#x} link {b[9]} enc {b[10]}")
            elif code in (0x0B, 0x0C, 0x23, 0x08, 0x59, 0x1B, 0x05) and len(b) >= 3:
                h = struct.unpack("<H", b[1:3])[0]
                if h not in handles:
                    continue
                if code == 0x0C:
                    ver, mfr, sub = b[3], *struct.unpack("<HH", b[4:8])
                    print(f"  Remote version: status {b[0]:#x} LMP version {ver} manufacturer {mfr:#06x} subversion {sub:#06x}")
                elif code == 0x0B:
                    print(f"  Remote features page 0: {b[3:11].hex()}")
                elif code == 0x23:
                    print(f"  Remote extended features page {b[3]} of {b[4]}: {b[5:13].hex()}")
                else:
                    print(f"  {EV[code]}: {b.hex()}")
            elif code in (0x07, 0x31, 0x32, 0x33, 0x36, 0x3D, 0x04, 0x12) and len(b) >= 7:
                off = 1 if code in (0x07, 0x36, 0x12) else 0
                if b[off:off + 6] != addr:
                    continue
                rest = b[off + 6:]
                if code == 0x07:
                    print(f"  Remote name: {rest.split(b'\\0')[0].decode('utf-8', 'replace')!r}")
                elif code == 0x32:
                    print(f"  IO_Capability_Response: io {rest[0]} oob {rest[1]} auth {rest[2]:#x}")
                elif code == 0x3D:
                    print(f"  Remote host features: {rest[:8].hex()}")
                elif code == 0x04:
                    print(f"  Connection_Request: CoD {rest[:3][::-1].hex()} link {rest[3]}")
                else:
                    print(f"  {EV[code]}: {rest.hex()}")
            elif code in (0x2F, 0x22) and addr in b:
                i = b.index(addr)
                print(f"  {EV[code]} (inquiry saw it): {b[i:i + 14].hex()}")


main()
