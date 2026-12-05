#!/usr/bin/env -S uv run --script
# /// script
# requires-python = ">=3.10"
# dependencies = []
# ///
"""Run the vendor's DAC sample rate computation, hw_dac_calc_divider
0x22E1DC in analysis/files/04_PROG.bin (with hw_clk_fraction_approx
0x22DFAC, hw_clk_gcd 0x22DF88 and hw_clk_get_asic_hz 0x23E3C4, all Thumb),
in a small Thumb interpreter and compare it with the firmware's port
(drivers/audiologic.c aud_sr_calc) for the vectors build/host_audio_units
wrote (one "pll rate ret err num den idx osr set_sr" per line).

The interpreter knows only the Thumb 1 formats these routines use and
fails on anything else, so a wrong address or a changed file cannot pass
silently. Calls out of them are stubs: rt_udiv (thunk 0x200044 ->
0x8009AC: r0 = r1 / r0), memcpy (0x200058 -> 0x800884) and
boot_error_print (thunk 0x26F0D4 -> 0x802855: the "dac sr = 0x" /
", set sr = 0x" values are recorded). The PLL register 0x400004 reads as
the vector's value; everything else outside the stack is the PROG file.

Compared per vector: the routine's return value (the oversample ratio),
the table index and ratio, and, when the port says an exact divider
exists, num, den and the two printed values. When the port refuses the
rate, the vendor must not have stored num / den (they keep the stack's
fill pattern: it would program stale values). Also the stock log line
"dac sr = 0x00005622, set sr = 0x00005622" for 22050 Hz on the unit's PLL.

Usage: check_dacsr.py <dacsr-vectors.txt>
"""
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
PROG = ROOT / "analysis" / "files" / "04_PROG.bin"
BASE = 0x200000
CALC = 0x22E1DC
RET = 0xDEAD0000
STACK_LO, STACK_HI = 0x100000, 0x101000
FILL = 0xA5A5A5A5
M32 = 0xFFFFFFFF
STUB_UDIV, STUB_MEMCPY, STUB_PRINT = 0x200044, 0x200058, 0x26F0D4
PLL_REG = 0x400004


class Thumb:
    def __init__(self, code: bytes):
        self.code = code
        self.pll = 0
        self.prints = []

    def reset_stack(self):
        self.mem = bytearray(FILL.to_bytes(4, "little") * ((STACK_HI - STACK_LO) // 4))

    def ld(self, a, n):
        if STACK_LO <= a <= STACK_HI - n:
            return int.from_bytes(self.mem[a - STACK_LO:a - STACK_LO + n], "little")
        if a == PLL_REG and n == 4:
            return self.pll
        if BASE <= a <= BASE + len(self.code) - n:
            return int.from_bytes(self.code[a - BASE:a - BASE + n], "little")
        raise RuntimeError(f"load of {n} bytes at {a:#x}")

    def st(self, a, n, v):
        if not STACK_LO <= a <= STACK_HI - n:
            raise RuntimeError(f"store at {a:#x} outside the stack")
        self.mem[a - STACK_LO:a - STACK_LO + n] = (v & ((1 << 8 * n) - 1)).to_bytes(n, "little")

    def cstr(self, a):
        s = bytearray()
        while (c := self.ld(a, 1)) != 0:
            s.append(c)
            a += 1
        return s.decode("ascii", "replace")

    def stub(self, target, r):
        if target == STUB_UDIV:
            d, n = r[0], r[1]
            r[0], r[1] = (n // d, n % d) if d else (0, n)
        elif target == STUB_MEMCPY:
            for i in range(r[2]):
                self.st(r[0] + i, 1, self.ld(r[1] + i, 1))
        elif target == STUB_PRINT:
            self.prints.append((self.cstr(r[0]), r[1]))
        else:
            raise RuntimeError(f"blx to {target:#x}: no stub")

    def run(self, r0, r1, r2, r3, sp_args):
        r = [0] * 16
        r[0], r[1], r[2], r[3] = r0, r1, r2, r3
        r[13] = STACK_HI - 0x100
        for i, v in enumerate(sp_args):
            self.st(r[13] + 4 * i, 4, v)
        r[14], r[15] = RET | 1, CALC
        n = z = c = v = False
        steps = 0

        def nz(x):
            return bool(x >> 31 & 1), (x & M32) == 0

        def addc(a, b, carry_in=0):
            res = (a + b + carry_in) & M32
            return res, a + b + carry_in > M32, bool((~(a ^ b) & (a ^ res)) >> 31 & 1)

        def subc(a, b):
            res = (a - b) & M32
            return res, a >= b, bool(((a ^ b) & (a ^ res)) >> 31 & 1)

        while r[15] != RET:
            steps += 1
            if steps > 2_000_000:
                raise RuntimeError("no return")
            pc = r[15]
            i = self.ld(pc, 2)
            nxt = pc + 2
            op5 = i >> 11
            if op5 <= 2:                                    # LSL/LSR imm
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
                if i >> 9 & 1:
                    res, c, v = subc(r[rn], b)
                else:
                    res, c, v = addc(r[rn], b)
                r[rd] = res
                n, z = nz(res)
            elif op5 <= 7:                                  # MOV/CMP/ADD/SUB imm8
                op, rd, imm = i >> 11 & 3, i >> 8 & 7, i & 0xFF
                if op == 0:
                    res = imm
                elif op == 2:
                    res, c, v = addc(r[rd], imm)
                else:
                    res, c, v = subc(r[rd], imm)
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
                elif op == 10:                              # CMP
                    res, c, v = subc(a, b)
                    n, z = nz(res)
                    r[15] = nxt
                    continue
                elif op == 12:
                    res = a | b
                elif op == 13:
                    res = a * b & M32
                elif op == 14:
                    res = a & ~b & M32
                elif op == 15:
                    res = ~b & M32
                else:
                    raise RuntimeError(f"ALU op {op} at {pc:#x}")
                r[rd] = res
                n, z = nz(res)
            elif i >> 8 == 0x46:                            # MOV hi register
                rd = (i & 7) | (i >> 4 & 8)
                rm = i >> 3 & 15
                r[rd] = r[rm]
            elif i >> 11 == 9:                              # LDR rd, [pc, #imm]
                r[i >> 8 & 7] = self.ld(((pc + 4) & ~3) + (i & 0xFF) * 4, 4)
            elif i >> 12 == 5 and i >> 9 & 7 == 5:          # LDRH rd, [rb, ro]
                r[i & 7] = self.ld(r[i >> 3 & 7] + r[i >> 6 & 7], 2)
            elif i >> 13 == 3:                              # LDR/STR(B) imm5
                byte, load = i >> 12 & 1, i >> 11 & 1
                imm, rb, rd = i >> 6 & 31, i >> 3 & 7, i & 7
                size = 1 if byte else 4
                a = r[rb] + imm * size
                if load:
                    r[rd] = self.ld(a, size)
                else:
                    self.st(a, size, r[rd])
            elif i >> 12 == 8:                              # LDRH/STRH imm5
                imm, rb, rd = (i >> 6 & 31) * 2, i >> 3 & 7, i & 7
                if i >> 11 & 1:
                    r[rd] = self.ld(r[rb] + imm, 2)
                else:
                    self.st(r[rb] + imm, 2, r[rd])
            elif i >> 12 == 9:                              # LDR/STR sp relative
                rd, imm = i >> 8 & 7, (i & 0xFF) * 4
                if i >> 11 & 1:
                    r[rd] = self.ld(r[13] + imm, 4)
                else:
                    self.st(r[13] + imm, 4, r[rd])
            elif i >> 12 == 0xA:                            # ADD rd, pc/sp, imm
                rd, imm = i >> 8 & 7, (i & 0xFF) * 4
                r[rd] = (r[13] if i >> 11 & 1 else (pc + 4) & ~3) + imm
            elif i >> 8 == 0xB0:                            # ADD/SUB sp, imm
                imm = (i & 0x7F) * 4
                r[13] = (r[13] - imm if i & 0x80 else r[13] + imm) & M32
            elif i & 0xF600 == 0xB400:                      # PUSH / POP
                regs = [k for k in range(8) if i >> k & 1]
                extra = i >> 8 & 1
                if i >> 11 & 1:
                    for k in regs:
                        r[k] = self.ld(r[13], 4)
                        r[13] += 4
                    if extra:
                        nxt = self.ld(r[13], 4) & ~1
                        r[13] += 4
                else:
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
            elif i >> 11 == 0x1E:                           # BL / BLX pair
                lo = self.ld(pc + 2, 2)
                off = ((i & 0x7FF) << 12) | ((lo & 0x7FF) << 1)
                if off & 0x400000:
                    off -= 1 << 23
                target = pc + 4 + off
                if lo >> 11 == 0x1F:
                    r[14] = (pc + 4) | 1
                    nxt = target
                elif lo >> 11 == 0x1D:
                    self.stub(target & ~3, r)
                    nxt = pc + 4
                else:
                    raise RuntimeError(f"BL suffix {lo:04x} at {pc:#x}")
            else:
                raise RuntimeError(f"instruction {i:04x} at {pc:#x} not supported")
            r[15] = nxt
        return r[0]


def vendor(cpu, pll, rate):
    cpu.reset_stack()
    cpu.pll = pll
    cpu.prints = []
    out = STACK_HI - 0x40           # num, den, idx, osr outputs (caller's frame)
    ret = cpu.run(rate, out, out + 4, out + 8, [out + 12])
    vals = [cpu.ld(out + 4 * k, 4) for k in range(4)]
    return ret, vals, cpu.prints


def main():
    cpu = Thumb(PROG.read_bytes())
    bad = n = exact = 0

    def fail(msg):
        nonlocal bad
        bad += 1
        if bad <= 10:
            print("FAIL " + msg)

    for line in open(sys.argv[1]):
        if not line.strip():
            continue
        pll, rate, ret, err, num, den, idx, osr, set_sr = (int(x) for x in line.split())
        n += 1
        got, (vnum, vden, vidx, vosr), prints = vendor(cpu, pll, rate)
        if got != osr or vidx != idx or vosr != osr:
            fail(f"pll {pll:#x} rate {rate}: vendor osr {got} index {vidx}, port {osr} {idx}")
            continue
        if len(prints) != 2 or prints[0] != ("dac sr = 0x", rate) or \
                prints[1][0] != ", set sr = 0x":
            fail(f"pll {pll:#x} rate {rate}: vendor prints {prints}")
            continue
        stored = vnum != FILL
        if ret == 0:
            exact += 1
            if not stored or (vnum, vden) != (num, den) or prints[1][1] != set_sr:
                fail(f"pll {pll:#x} rate {rate}: vendor num {vnum} den {vden} set sr "
                     f"{prints[1][1]}, port {num} {den} {set_sr}")
        elif stored:
            fail(f"pll {pll:#x} rate {rate}: port refuses, but the vendor stored num {vnum}")
    got, vals, prints = vendor(cpu, 0x0802000F, 22050)
    log_ok = prints == [("dac sr = 0x", 0x5622), (", set sr = 0x", 0x5622)]
    if not log_ok:
        fail(f"22050 Hz on PLL 0x0802000f prints {prints}, the stock log 0x5622 twice")
    if bad or not n:
        print(f"check_dacsr: {bad} of {n} vectors differ")
        sys.exit(1)
    print(f"check_dacsr: the vendor routine 0x22E1DC run in a Thumb interpreter agrees with "
          f"the port for all {n} vectors ({exact} exact, {n - exact} refused: the vendor "
          f"would program stale values); 22050 Hz prints \"dac sr = 0x00005622, set sr = "
          f"0x00005622\" as the stock log")


if __name__ == "__main__":
    main()
