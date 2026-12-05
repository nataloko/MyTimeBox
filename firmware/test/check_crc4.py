#!/usr/bin/env -S uv run --script
# /// script
# requires-python = ">=3.10"
# dependencies = []
# ///
"""Run the vendor's CRC4 routine of the analog die bus (Thumb code at
0x28A7A0 in analysis/files/04_PROG.bin) in a small Thumb interpreter and
compare its result with the firmware's port (drivers/hwlogic.c ana_crc4)
for the vectors build/host_drv wrote (one "value bits crc" per line).

The interpreter knows only the Thumb 1 instruction formats this routine
uses (shifts, add/sub/mov/cmp immediate, ALU and/eor/lsl/lsr/orr, byte
and word loads and stores with immediate offset, SP relative store, add
rd, sp, push/pop, B and B<cond>) and fails on anything else, so a wrong
address or a changed file cannot pass silently.

Usage: check_crc4.py <crc4-vectors.txt>
"""
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
PROG = ROOT / "analysis" / "files" / "04_PROG.bin"
BASE = 0x200000
ENTRY = 0x28A7A0
END = 0x28A812          # first byte after the routine (pop at 0x28A810)
RET = 0xDEAD0000
STACK_TOP = 0x1000
M32 = 0xFFFFFFFF


class Thumb:
    def __init__(self, code: bytes):
        self.code = code
        self.mem = bytearray(STACK_TOP)

    def half(self, addr):
        if not ENTRY <= addr < END:
            raise RuntimeError(f"fetch outside the routine at {addr:#x}")
        o = addr - BASE
        return self.code[o] | self.code[o + 1] << 8

    def ld(self, a, n):
        if not 0 <= a <= STACK_TOP - n:
            raise RuntimeError(f"load outside the stack at {a:#x}")
        return int.from_bytes(self.mem[a:a + n], "little")

    def st(self, a, n, v):
        if not 0 <= a <= STACK_TOP - n:
            raise RuntimeError(f"store outside the stack at {a:#x}")
        self.mem[a:a + n] = (v & ((1 << 8 * n) - 1)).to_bytes(n, "little")

    def run(self, r0, r1):
        r = [0] * 16
        r[0], r[1], r[13], r[14], r[15] = r0, r1, STACK_TOP - 64, RET | 1, ENTRY
        n = z = c = v = False
        steps = 0

        def nz(x):
            return bool(x >> 31 & 1), (x & M32) == 0

        while r[15] != RET:
            steps += 1
            if steps > 100000:
                raise RuntimeError("no return")
            pc = r[15]
            i = self.half(pc)
            nxt = pc + 2
            op5 = i >> 11
            if op5 <= 2:                                    # LSL/LSR/ASR imm
                rd, rm, imm = i & 7, i >> 3 & 7, i >> 6 & 31
                x = r[rm]
                if op5 == 0:
                    if imm:
                        c = bool(x >> (32 - imm) & 1)
                    x = x << imm & M32
                elif op5 == 1:
                    imm = imm or 32
                    c = bool(x >> (imm - 1) & 1)
                    x = x >> imm if imm < 32 else 0
                else:
                    raise RuntimeError(f"asr at {pc:#x}")
                r[rd] = x
                n, z = nz(x)
            elif op5 == 3:                                  # ADD/SUB reg or imm3
                rd, rn = i & 7, i >> 3 & 7
                b = i >> 6 & 7 if i >> 10 & 1 else r[i >> 6 & 7]
                a = r[rn]
                if i >> 9 & 1:
                    res = (a - b) & M32
                    c = a >= b
                    v = bool(((a ^ b) & (a ^ res)) >> 31 & 1)
                else:
                    res = (a + b) & M32
                    c = a + b > M32
                    v = bool((~(a ^ b) & (a ^ res)) >> 31 & 1)
                r[rd] = res
                n, z = nz(res)
            elif op5 <= 7:                                  # MOV/CMP/ADD/SUB imm8
                op, rd, imm = i >> 11 & 3, i >> 8 & 7, i & 0xFF
                a = r[rd]
                if op == 0:
                    res = imm
                elif op == 2:
                    res = (a + imm) & M32
                    c = a + imm > M32
                    v = bool((~(a ^ imm) & (a ^ res)) >> 31 & 1)
                else:
                    res = (a - imm) & M32
                    c = a >= imm
                    v = bool(((a ^ imm) & (a ^ res)) >> 31 & 1)
                n, z = nz(res)
                if op != 1:
                    r[rd] = res
            elif i >> 10 == 0x10:                           # ALU
                op, rs, rd = i >> 6 & 15, i >> 3 & 7, i & 7
                a, b = r[rd], r[rs]
                if op == 0:
                    res = a & b
                elif op == 1:
                    res = a ^ b
                elif op == 2:
                    sh = b & 0xFF
                    if sh:
                        c = bool(a >> (32 - sh) & 1) if sh <= 32 else False
                    res = a << sh & M32 if sh < 32 else 0
                elif op == 3:
                    sh = b & 0xFF
                    if sh:
                        c = bool(a >> (sh - 1) & 1) if sh <= 32 else False
                    res = a >> sh if sh < 32 else 0
                elif op == 12:
                    res = a | b
                else:
                    raise RuntimeError(f"ALU op {op} at {pc:#x}")
                r[rd] = res
                n, z = nz(res)
            elif i >> 13 == 3:                              # LDR/STR(B) imm5
                byte, load = i >> 12 & 1, i >> 11 & 1
                imm, rb, rd = i >> 6 & 31, i >> 3 & 7, i & 7
                size = 1 if byte else 4
                a = r[rb] + imm * size
                if load:
                    r[rd] = self.ld(a, size)
                else:
                    self.st(a, size, r[rd])
            elif i >> 12 == 9:                              # LDR/STR sp relative
                rd, imm = i >> 8 & 7, (i & 0xFF) * 4
                if i >> 11 & 1:
                    r[rd] = self.ld(r[13] + imm, 4)
                else:
                    self.st(r[13] + imm, 4, r[rd])
            elif i >> 12 == 0xA:                            # ADD rd, pc/sp, imm
                rd, imm = i >> 8 & 7, (i & 0xFF) * 4
                r[rd] = (r[13] if i >> 11 & 1 else (pc + 4) & ~3) + imm
            elif i & 0xF600 == 0xB400:                      # PUSH / POP
                regs = [k for k in range(8) if i >> k & 1]
                extra = i >> 8 & 1
                if i >> 11 & 1:                             # POP
                    for k in regs:
                        r[k] = self.ld(r[13], 4)
                        r[13] += 4
                    if extra:
                        nxt = self.ld(r[13], 4) & ~1
                        r[13] += 4
                else:                                       # PUSH
                    if extra:
                        r[13] -= 4
                        self.st(r[13], 4, r[14])
                    for k in reversed(regs):
                        r[13] -= 4
                        self.st(r[13], 4, r[k])
            elif i >> 12 == 0xD and i >> 8 & 15 < 14:       # B<cond>
                cond = i >> 8 & 15
                off = (i & 0xFF) - (0x100 if i & 0x80 else 0)
                take = {0: z, 1: not z, 2: c, 3: not c, 4: n, 5: not n, 6: v, 7: not v,
                        8: c and not z, 9: not c or z, 10: n == v, 11: n != v,
                        12: not z and n == v, 13: z or n != v}[cond]
                if take:
                    nxt = pc + 4 + off * 2
            elif i >> 11 == 0x1C:                           # B
                off = (i & 0x7FF) - (0x800 if i & 0x400 else 0)
                nxt = pc + 4 + off * 2
            else:
                raise RuntimeError(f"instruction {i:04x} at {pc:#x} not supported")
            r[15] = nxt
        return r[0]


def main():
    code = PROG.read_bytes()
    cpu = Thumb(code)
    vectors = [tuple(int(x) for x in line.split())
               for line in open(sys.argv[1]) if line.strip()]
    bad = 0
    for val, bits, crc in vectors:
        got = cpu.run(val, bits)
        if got != crc:
            bad += 1
            if bad <= 5:
                print(f"FAIL crc4({val:#08x}, {bits}): vendor code {got:#x}, port {crc:#x}")
    if bad or not vectors:
        print(f"check_crc4: {bad} of {len(vectors)} vectors differ")
        sys.exit(1)
    print(f"check_crc4: the vendor routine 0x28A7A0 run in a Thumb interpreter gives "
          f"the port's CRC4 for all {len(vectors)} vectors")


if __name__ == "__main__":
    main()
