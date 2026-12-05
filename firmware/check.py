#!/usr/bin/env -S uv run --script
# /// script
# requires-python = ">=3.10"
# dependencies = []
# ///
"""Static checks of the timebox firmware build (firmware/build/<name>.elf,
.bin; name = timebox-ownhost by default, or the first argument, e.g.
timebox-ownhost-wdttest).

1. Every fixed entry point: the stage 1 caller (thunk literal, vector
   branch, BL/BLX call site) is read from analysis/files/boot0.bin and must
   point at the address and mode in CONTRACT; the ELF must have the named
   function there, with a $t (Thumb) or $a (ARM) mapping symbol.
2. The .bin fits the 0xDF000 PROG slot; .bss and the heap lie in
   0x805000..0x81D000.
3. Literal pools ($d ranges in code) and .rodata: every word in the PROG
   window 0x200000..0x3FFFFF must point into the image's own
   .rodata/.image_header or be a function symbol (with bit 0 for Thumb).
   Every word in 0x800000..0x804FFF must be a stage 1 address listed in
   platform/stage1.h. Every word in 0x805000..0x81CFFF must lie in .bss or
   be the heap start. Every word in 0x81D000..0x8FFFFF must be listed in
   stage1.h or lie inside the SVC or IRQ stack (high water mark scan).
   Byte and u16 tables (BYTE_TABLES: colours, the BOARD key section
   copy, the audio tables of values) are not scanned. Plan 20 M8.1: in a
   literal pool of our controller (.ctrl) a PROG window word may also be
   half a radio address (2 x word in 0x4F0000..0x4F23FF): GCC computes a
   halfword register such as TXF(b) as (b + 0x278104) << 1.
4. The copied vendor tables (pin mux rows, register table, BOARD pinlist,
   BOARD key and sys sections, the ADC reference table; block 6: the BOARD
   gpio record, the DAC oversample table, the volume steps and the output
   gain codes) equal the vendor bytes.
5. The IRQ redirect (platform/irq.c, irq_patch_table): each old word equals
   boot0.bin, only the four expected words in the uncached page are
   written, every instruction written decodes (ARM LDR pc, literal) to a
   load of a word that the table writes earlier with the address of
   irq_entry, and irq_entry is ARM code at that address with the expected
   entry and return instructions.
6. The updater's RAM code (.ramcode, .ramdata; platform/updater.c,
   updproto.c): linked in 0x805000..0x81D000 below .bss, stored inside the
   slot; every branch in .ramcode (B, BL, BLX with an immediate) targets
   .ramcode; no literal word in .ramcode and no word of a non text object
   in .ramdata lies in the flash window 0x200000..0x3FFFFF; the only stage
   1 addresses are the routines vetted for update mode (boot_print, the
   flash page API, the erase path thunk literal); the update functions all
   live in .ramcode; the erase path thunk patch (upd_thunk_patch, a
   constant in flash used by upd_init) matches boot0.bin and points at a
   Thumb "return 0" in .ramcode.
7. The flash access layer (platform/flash.c): its RAM code (.flashram)
   lies after .bss below the heap, stored inside the slot; every
   immediate branch stays inside .flashram, no literal points into the
   flash window, its only stage 1 addresses are the 4 KiB erase and the
   page write. The stage 1 erase and write routines (0x800E58, 0x800EEC,
   0x800ED0) are referenced only by the updater's RAM code
   (upd_hal_flash_write, upd_hal_flash_erase) and the two RAM wrappers of
   flash.c (flash_ram_erase, flash_ram_program); no immediate branch
   anywhere targets them. The FONT range table (app/font.c) equals PROG
   0x2C28E4.
7b. The clock step (Bluetooth stage 4a, platform/cpuclk.c): its RAM code
   (.clockram) lies after .flashram below the heap, stored inside the
   slot; it holds the entry points CLOCK_RAM_FUNCS, and every input section
   of it (the map) comes from the object that holds cpuclk_measure, so all
   its functions are cpuclk.c's; every immediate branch stays inside
   .clockram, no blx / bx through a register except bx lr, no computed
   jump and no veneer, no literal points into the flash window
   (section 3) and none names a stage 1 address (the stage 1 UART table
   is copied by the flash side before the step).
8. Audio (block 6): the stage 1 and PROG code the audio driver relies on
   is still what drivers/audio_hw.c copies: IRQ line 0 is dispatched to
   hw_l2_isr 0x801EA8 (tst r9, #1 at 0x800B34, thunk 0x800D0C), which
   acknowledges a transmit by clearing 0x410000 bit 16 and passes channel
   0, which the callback 0x8025FC sends to the DAC feeder 0x802620;
   hw_l2dma_start_by_type 0x801EFC sends type 0 to hw_l2dma_start_tx with
   DMA id 1; hw_dac_init allocates id 1 and writes 0x2F / 0x13; the
   stage 1 data byte 0x802CEE (HP ON variant) is 2.
9. MP3 decoder (block 7, third_party/helix-mp3 built by build.sh into
   build/helix/*.o): every Helix function in the image is ARM code ($a,
   -marm), none of its objects has writable data (.data, .bss: nothing
   copies .data, and a decoder state outside the heap would not be
   counted), no SMULL / UMULL / SMLAL / UMLAL in the image has registers
   that ARMv5 forbids (RdHi, RdLo and Rm all different; the inline SMULL of
   real/assembly.h), and the Helix code and table sizes are reported.
   Helix's constant tables (Huffman codes, Q31 coefficients, band edges)
   are numbers, not addresses: the literal scan of section 3 skips them,
   as the u16 header tables of drivers/mp3src.c (kbps_tab, rate_tab).
10. The layout: the extent fits the 0xDF000 slot, and the sections are
   printed. A build without the Bluetooth host (BT=0: "nobt", and CTRL=own
   alone, "-own") has no Bluetooth stage 1 code (bt_hw_init, bt_cmd,
   log_raw, board_find_section; our controller reads the BOARD trim with
   board_find_section). Until plan 20 M8.4 this section checked the BBLib2
   ranges a BT=1 build carried at their vendor addresses (README
   "Bluetooth stage 0"); BBLib2 left the tree then, and with it the rules
   that kept every other build's BBLib2 ranges 0xFF and free of pointers
   (plan 20 M8.4 step 7 places code there). Section 15's clean room search
   stays.

12. Bluetooth stage 2 (README "Bluetooth stage 2"): a BT=1 build (since
   plan 20 M8.4 only the CTRL=own HOST=1 build, section 16) has the
   host's code and constants (.bt_host, .bt_host_ro: BTstack from
   build/own/btstack/*.o, own/bt_port.o, own/bt_host.o) at 0x29D000, after the
   stored RAM code and ending inside the slot (below BBLib2's data window
   0x2C4A00 until plan 20 M8.4's layout tidy);
   BTstack's initialised data (.bt_host_data) in RAM after .flashram and
   below the heap, stored after .bt_host_ro; BTstack's .bss between
   __btbss_start and __btbss_end inside .bss; BTstack's main entry points
   actually linked (hci_init, l2cap_init, sm_init, att_server_init,
   sdp_init, the TLV store) and referenced from bt_host.c; no BTstack,
   port or host object anywhere else. Section 3 scans the literal pools of
   .bt_host and the named objects of .bt_host_ro like ours (BTstack's
   number tables listed in BYTE_TABLES); words into .bt_host_data count as
   RAM. A BT=0 build has none of these sections' contents (.bt_host and
   .bt_host_data are empty). Plan 20 M5.2: the code and constants of our
   own controller (build/own/ctrl_*.o, every input section in the map) lie
   alone in .ctrl and .ctrl_ro, right after the decoders' .far_ro (at
   0x2890A8 until plan 20 M8.4's layout tidy) and below 0x29B8B8, in both own
   controller builds (sections 15, 16), with the bytes left reported; both
   are empty in every other build. Since plan 21 every function of alarm.o,
   effects.o, clockface.o and mp3src.o (app/alarm.c and friends, compiled
   apart by build.sh) lies in .text, with the bytes left below 0x22E488
   reported.

10. SBC decoder and canned clips (Bluetooth stage 3,
   third_party/sbc-bluedroid built by build.sh into build/sbc/*.o, the
   clips app/sbc/*.sbc linked by app/sbcclips.S into build/sbcclips.o):
   every decoder function in the image is ARM code, no decoder object has
   writable data, the decoder's tables and the clips are numbers (skipped
   by section 3; a pointer to a clip's end is allowed), each clip in the
   image equals its file, starts with an SBC frame header and is a whole
   number of frames of one length; .text and .rodata leave room below
   0x22E488 (reported).

13. Plan 11 (README "Bluetooth update"): flash_slot_erase and
   flash_slot_write (the inactive slot) are called, or have their address
   taken, only by the Bluetooth update's hardware functions
   (upds_hal_erase, upds_hal_write in bt/bt_upd.c), flash_table_rewrite
   (the file table sector) only by app/slot.c's table_op. Section 12 also
   places bt_upd.o, updstep.o, slottab.o, slot.o and flash.o in .bt_host
   in a BT=1 build. Plan 12: the alarms are reached: clock.c's frame_timer
   calls alarm_tick, cmd_handle alarm_cmd, and alarm_off is called by the power
   off (power_off, or on_key where it is inlined) and in a BT=1 build by a
   function of bt_upd.o (the update link opening).

14. Plan 14 (README "Maintenance helper"): a helper build ("maint" in the
   name, MAINT=1) has none of the modules that read the asset regions or
   play them (MAINT_ABSENT: media, voice, font, the animation index, the
   alarms, the audio and SBC bench commands, the clock app), no A2DP or
   AVRCP set up, no LE advertising; its Bluetooth objects are build/own/
   (plan 20 M8.1: the helper on our controller, "-ownhost-maint"; the
   helper on BBLib2 used build/btm/ until plan 20 M8.4); no alarm.o and no
   canned SBC clips (sections 10 and 12 skip them).
   flash_maint_erase and flash_maint_write (the helper's one more region)
   are called only by upds_hal_erase, upds_hal_write and slot.c's
   copy_sector, which calls both; slot_job calls table_op (and in the
   helper table_dry, its dry run). Any other build has no flash_maint_*
   function. Plan 15 (WRITE VOICE): flash_voice_erase and
   flash_voice_write (the VOICE region) are called only by upds_hal_erase
   and upds_hal_write (flash_voice_write also by slot.c's commit_head,
   which programs the VOICE header after the data, and must call it),
   which call them in the helper (with
   flash_maint_* and flash_slot_*), and the helper links voicefmt_check,
   voice_sum32 and upds_hal_voice; any other build has no flash_voice_erase
   or flash_voice_write.

15. Plan 20 M2 (README "Own controller (plan 20 M2)"): an own controller
   build ("-own" in the name, CTRL=own) is a BT=0 build (section 10: no
   stage 1 or 2 code; board_find_section is allowed, our controller reads
   the BOARD trim), it links the controller
   (own_cmd, ctrl_isr, ctrl_hw_start, ctrl_adv_setup, ctrl_scan_setup of
   M3, ctrl_link_connect of M4.1) and BT PEEK; since M5.1 the controller is
   compiled apart (build/own/ctrl_*.o), since M5.2 all of it lies in .ctrl
   and .ctrl_ro (section 12; .bt_host and .bt_host_data are empty).
   The clean room search, in every build (since plan 20 M8.4; before only
   in the own controller builds): no byte range of
   analysis/bt/bb-spans.txt (BBLib2's ranges, the manifest the BBLib2 build
   used until plan 20 M8.4) appears anywhere in the image:
   every 24 byte window of every range (the dump bytes, checked against the
   manifest SHA-256; windows of fewer than 8 different byte values, such
   as fill, skipped) at every image offset, and the 8 bytes of each thunk.
   Since M5.2 (the user's decision) a window may occur in two public tables of
   unmodified BTstack, and only there: RFCOMM's CRC-8 table and A2DP's AAC
   sampling frequencies, after their bytes are checked equal to their
   definitions (recomputed here). Since M5.3 (the user's decision) also in
   the controller's crypto constants, which are the same standard numbers
   as BBLib2's: SHA-256's round constants and initial hash value
   (recomputed from the cube and square roots of the first primes, exact
   integers), SAFER+'s e and l tables (from 45^i mod 257) and micro-ecc's
   P-192 parameters p, n, G and b as it stores them (FIPS 186-4 D.1.2.1,
   written here once, p derived from its form; G checked on the curve, n G
   the point at infinity, n prime), only those parameter bytes of its curve
   structure; a window passes only if every occurrence lies wholly inside
   these objects (adjacent ones joined).
   Plan 20 M8.1: the helper on our controller (CTRL=own HOST=1 MAINT=1)
   has no OWN test commands (no commands.c): own_cmd and ctrl_scan_setup,
   which only they reach, must not be linked there; the rest of OWN_FUNCS
   must.
   Any other build (BT=0, "nobt") links none of the controller and no BT
   PEEK.

16. Plan 20 M4.2, M5.2 (README "BTstack on our controller", "Classic
   BTstack on our controller"): the CTRL=own HOST=1 build ("-ownhost" in
   the name) is an own controller build as in 15 (no BBLib2 byte anywhere;
   its bt_hw_init, bt_cmd and log_raw are ours, on the controller) with the
   host of section 12: BTstack (classic and LE since M5.2) from
   build/own/btstack/*.o, the port, host and the other objects of section
   12 from build/own/, all in .bt_host, and the controller
   (build/own/ctrl_*.o) in .ctrl and .ctrl_ro (section 12); the HCI layer
   (ctrl_hci_cmd, ctrl_hci_acl) linked and reached from the port's
   transport; classic BTstack linked (sdp_init, rfcomm_init,
   a2dp_sink_init, avrcp_init, avrcp_controller_init, avrcp_target_init,
   gap_connectable_control, hci_set_link_key_db, spp_create_sdp_record) and
   reached from host_start and gap_setup (SDP, the link key store, the
   classic GAP, A2DP, AVRCP, the update link); the update link over
   Bluetooth as section 13 requires of a BT=1 build (upds_hal_erase,
   upds_hal_write, slot_job linked, alarm_off called from bt_upd.o).
   Plan 20 M8.1: the helper on our controller ("-ownhost-maint") is the
   same without A2DP and AVRCP (section 14): its classic set up is SDP,
   the link key store, the classic GAP and the update link, and
   host_start and gap_setup must reach no A2DP or AVRCP function.

Needs arm-none-eabi-nm and arm-none-eabi-objdump (divoom-fw container).
Exit code 0 when everything passes.
"""
import hashlib
import math
import os
import re
import struct
import subprocess
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
BUILD = ROOT / "firmware" / "build"
NAME = sys.argv[1] if len(sys.argv) > 1 else "timebox-ownhost"
want_own = "-own" in NAME     # plan 20 M2: our own controller (CTRL=own, a BT=0 build)
want_hci = "-ownhost" in NAME  # plan 20 M4.2: BTstack on it (CTRL=own HOST=1, section 16)
ELF = BUILD / f"{NAME}.elf"
BIN = BUILD / f"{NAME}.bin"
STAGE1_H = ROOT / "firmware" / "platform" / "stage1.h"
BOOT0 = ROOT / "analysis" / "files" / "boot0.bin"
PROG = ROOT / "analysis" / "files" / "04_PROG.bin"
# the stock flash dump: TIMEBOX_DUMP if set, else the one dumps/timebox-*-golden.bin (the name
# tools/dump-flash.sh gives it); analysis/files/ holds its files (tools/anyka-files.py --extract)
# and boot0.bin, its first 0x5000 bytes
_dumps = sorted((ROOT / "dumps").glob("timebox-*-golden.bin"))
GOLDEN = (Path(os.environ["TIMEBOX_DUMP"]) if os.environ.get("TIMEBOX_DUMP")
          else _dumps[0] if len(_dumps) == 1 else ROOT / "dumps" / "timebox-*-golden.bin")
# BBLib2's ranges (the manifest of the BBLib2 build until plan 20 M8.4): the
# clean room search of section 15 looks for their dump bytes in the image
BT_MANIFEST = ROOT / "analysis" / "bt" / "bb-spans.txt"
GOLDEN_PROG = 0x6C0000   # stock PROG in the dump
BOARD = ROOT / "analysis" / "files" / "05_BOARD.bin"
BASE = 0x200000
SLOT = 0xDF000

# address, mode, firmware symbol, stage 1 evidence
# evidence kinds: ("lit", addr) = 32 bit thunk literal at addr (value incl.
# Thumb bit); ("b", addr) = ARM B instruction at addr; ("call", site, thunk)
# = Thumb BL/BLX at site that targets the thunk whose literal is checked.
CONTRACT = [
    (0x2012B4, "T", "app_entry", [("lit", 0x804038), ("lit", 0x8000D0)]),
    (0x22F468, "T", "hook_board_map", [("lit", 0x804008)]),
    (0x22F378, "T", "hook_heap_init", [("lit", 0x804014)]),
    (0x29B8B8, "T", "hook_drvlib_init", [("lit", 0x804020)]),
    (0x22E488, "T", "hook_callback_store", [("lit", 0x80402C)]),
    (0x26EF34, "A", "exc_undefined", [("b", 0x800004)]),
    (0x26EE24, "A", "exc_prefetch_abort", [("b", 0x80000C)]),
    (0x26EE5C, "A", "exc_data_abort", [("b", 0x800010)]),
    (0x23E6CC, "T", "fixed_pinmux_release", [("call", 0x801846, 0x801150)]),
    (0x23E7D2, "T", "fixed_pinmux_is_claimed", [("call", 0x8022E4, 0x801168)]),
    (0x23E788, "T", "fixed_pinmux_claim", [("call", 0x8022EE, 0x801174)]),
    (0x22E4B8, "T", "fixed_l2_free_buf", [("call", 0x802318, 0x801180)]),
]

errors = []


def fail(msg):
    errors.append(msg)
    print("FAIL " + msg)


def ok(msg):
    print("ok   " + msg)


def run(*cmd):
    return subprocess.run(cmd, check=True, capture_output=True, text=True).stdout


if not BOOT0.is_file():
    sys.exit(f"FAIL {BOOT0.relative_to(ROOT)} missing: extract the stock dump's files first: "
             f"uv run --script tools/anyka-files.py <dump> --extract analysis/files; "
             f"head -c 20480 <dump> > analysis/files/boot0.bin")
boot0 = BOOT0.read_bytes()


def read_bt_manifest():
    """(kind, start, end, sha256, what) per range of analysis/bt/bb-spans.txt"""
    out = []
    for line in BT_MANIFEST.read_text().splitlines():
        f = line.split("#", 1)[0].split(None, 4)
        if len(f) >= 4:
            out.append((f[0], int(f[1], 0), int(f[2], 0), f[3].lower(),
                        f[4] if len(f) > 4 else ""))
    return sorted(out, key=lambda e: e[1])


bt_entries = read_bt_manifest()


def b0_word(addr):
    return struct.unpack_from("<I", boot0, addr - 0x800000)[0]


def b0_half(addr):
    return struct.unpack_from("<H", boot0, addr - 0x800000)[0]


def arm_b_target(addr):
    w = b0_word(addr)
    if (w >> 24) & 0xFF != 0xEA:
        return None
    off = w & 0xFFFFFF
    if off & 0x800000:
        off -= 1 << 24
    return addr + 8 + off * 4


def thumb_call_target(addr):
    hi, lo = b0_half(addr), b0_half(addr + 2)
    if hi >> 11 != 0x1E or lo >> 11 not in (0x1D, 0x1F):
        return None
    off = ((hi & 0x7FF) << 12) | ((lo & 0x7FF) << 1)
    if off & 0x400000:
        off -= 1 << 23
    t = addr + 4 + off
    if lo >> 11 == 0x1D:  # BLX: target is ARM, word aligned
        t &= ~3
    return t


def arm_thunk_literal(thunk):
    """ARM thunk 'ldr ip,[pc]; bx ip; .word x' or 'ldr pc,[pc,#-4]; .word x'."""
    w0 = b0_word(thunk)
    if w0 == 0xE59FC000 and b0_word(thunk + 4) == 0xE12FFF1C:
        return b0_word(thunk + 8)
    if w0 == 0xE51FF004:
        return b0_word(thunk + 4)
    return None


# --- symbols, sections -----------------------------------------------------
syms = {}      # name -> (value, size, type)
mapping = []   # (addr, kind) kind in 'a','t','d'
for line in run("arm-none-eabi-nm", "-n", "-S", "--special-syms", str(ELF)).splitlines():
    parts = line.split()
    if len(parts) == 3:
        val, typ, name = parts
        size = 0
    elif len(parts) == 4:
        val, size, typ, name = parts
        size = int(size, 16)
    else:
        continue
    val = int(val, 16)
    if name in ("$a", "$t", "$d"):
        mapping.append((val, name[1]))
    else:
        syms[name] = (val, size, typ)
mapping.sort()

sections = {}  # name -> (addr, size, flags)
lma = {}       # name -> load address (differs from addr for the RAM code)
for line in run("arm-none-eabi-objdump", "-h", "-w", str(ELF)).splitlines():
    m = re.match(r"\s*\d+\s+(\S+)\s+([0-9a-f]+)\s+([0-9a-f]+)\s+([0-9a-f]+)\s+[0-9a-f]+\s+\S+\s+(.*)", line)
    if m:
        sections[m.group(1)] = (int(m.group(3), 16), int(m.group(2), 16), m.group(5))
        lma[m.group(1)] = int(m.group(4), 16)
RAM_SECS = (".ramcode", ".ramdata", ".flashram", ".clockram")
# copied to RAM at boot: the RAM code above and BTstack's data (stage 2)
RAM_COPY = RAM_SECS + (".bt_host_data",)

func_syms = {}
obj_syms = {}  # name -> (addr, size)
for line in run("arm-none-eabi-objdump", "-t", "-w", str(ELF)).splitlines():
    m = re.match(r"([0-9a-f]+)\s.{6}([FO ])\s+(\S+)\s+([0-9a-f]+)\s+(?:\.hidden\s+)?(\S+)$", line)
    if not m:
        continue
    if m.group(2) == "F":
        func_syms[m.group(5)] = int(m.group(1), 16)
    elif m.group(2) == "O":
        obj_syms[m.group(5)] = (int(m.group(1), 16), int(m.group(4), 16))


def img_offset(addr):
    """Offset in the .bin of the byte the CPU sees at addr (RAM code and
    data are stored at their load address)."""
    for sec in RAM_COPY:
        if sec in sections:
            a, sz, _ = sections[sec]
            if a <= addr < a + sz:
                return lma[sec] + addr - a - BASE
    return addr - BASE


def mapping_at(addr):
    kinds = [k for a, k in mapping if a == addr]
    return kinds[-1] if kinds else None


def thumb_func_addrs():
    out = set()
    for name, addr in func_syms.items():
        out.add(addr | 1 if mapping_at(addr & ~1) == "t" else addr)
    return out


# --- 1. contract -------------------------------------------------------------
print("== fixed entry points")
for addr, mode, name, evidence in CONTRACT:
    want = addr | 1 if mode == "T" else addr
    for ev in evidence:
        if ev[0] == "lit":
            got = b0_word(ev[1])
            what = f"stage 1 literal at {ev[1]:#x}"
        elif ev[0] == "b":
            got = arm_b_target(ev[1])
            what = f"stage 1 ARM branch at {ev[1]:#x}"
        else:
            site, thunk = ev[1], ev[2]
            tgt = thumb_call_target(site)
            if tgt != thunk:
                fail(f"call at {site:#x} goes to {tgt}, expected thunk {thunk:#x}")
            got = arm_thunk_literal(thunk)
            what = f"thunk {thunk:#x} (called from {site:#x}) literal"
        if got != want:
            fail(f"{name}: {what} = {got}, expected {want:#x}")
        else:
            ok(f"{what} -> {want:#x} ({'Thumb' if mode == 'T' else 'ARM'})")
    if name not in syms:
        fail(f"{name}: missing in {ELF.name}")
        continue
    val = syms[name][0]
    kind = mapping_at(addr)
    if val & ~1 != addr:
        fail(f"{name} at {val:#x}, expected {addr:#x}")
    elif kind != mode.lower():
        fail(f"{name}: mapping symbol at {addr:#x} is ${kind}, expected ${mode.lower()}")
    else:
        dis = run("arm-none-eabi-objdump", "-d", f"--start-address={addr:#x}",
                  f"--stop-address={addr + 4:#x}", str(ELF))
        first = [l.strip() for l in dis.splitlines() if re.match(r"\s+[0-9a-f]+:", l)]
        ok(f"{name} at {addr:#x} ${kind}: {first[0] if first else '?'}")

# --- 2. size -------------------------------------------------------------------
print("== size and RAM")
size = BIN.stat().st_size
if size > SLOT:
    fail(f"{BIN.name} is {size:#x} bytes, slot is {SLOT:#x}")
else:
    ok(f"{BIN.name} {size:#x} bytes <= {SLOT:#x}")
img = BIN.read_bytes()
bss_sec = sections.get(".bss", (0, 0, ""))
heap_lo, heap_hi = syms["__heap_start"][0], syms["__heap_end"][0]
if not (0x805000 <= bss_sec[0] and bss_sec[0] + bss_sec[1] <= heap_lo < heap_hi == 0x81D000):
    fail(f".bss {bss_sec[0]:#x}+{bss_sec[1]:#x}, heap {heap_lo:#x}..{heap_hi:#x}: "
         "must be inside 0x805000..0x81D000, heap after .bss")
else:
    ok(f".bss {bss_sec[0]:#x}..{bss_sec[0] + bss_sec[1]:#x}, heap {heap_lo:#x}..{heap_hi:#x} "
       f"({heap_hi - heap_lo} bytes)")
ram_ranges = []   # (start, end) of .ramcode / .ramdata in RAM
load_ranges = []  # their copies in the image
for sec in RAM_SECS:
    if sec not in sections:
        fail(f"{sec} missing (updater or flash access RAM code)")
        continue
    a, sz, _ = sections[sec]
    ram_ranges.append((a, a + sz))
    load_ranges.append((lma[sec], lma[sec] + sz))
    if sec in (".flashram", ".clockram") and not (bss_sec[0] + bss_sec[1] <= a and a + sz <= heap_lo):
        fail(f"{sec} at {a:#x}+{sz:#x}: must lie after .bss, below the heap")
    elif sec not in (".flashram", ".clockram") and not (0x805000 <= a and a + sz <= bss_sec[0]):
        fail(f"{sec} at {a:#x}+{sz:#x}: must lie in 0x805000..0x81D000 below .bss")
    elif not (BASE <= lma[sec] and lma[sec] + sz <= BASE + min(len(img), SLOT)) or lma[sec] & 3:
        fail(f"{sec} stored at {lma[sec]:#x}+{sz:#x}: must be word aligned inside the image")
    else:
        ok(f"{sec} runs at {a:#x}..{a + sz:#x}, stored at {lma[sec]:#x}..{lma[sec] + sz:#x}")

# --- 3. literal scan -----------------------------------------------------------
print("== absolute references")
stage1_text = STAGE1_H.read_text()
allowed_s1 = {int(x, 16) for x in re.findall(r"0x(008[0-2][0-9A-Fa-f]{4})U?\b", stage1_text)}
s1_const = {n: int(v, 16) for n, v in re.findall(r"#define\s+(S1_\w+)\s+0x([0-9A-Fa-f]+)U", stage1_text)}
stack_ranges = [(s1_const["S1_SVC_CANARY"], s1_const["S1_SVC_STACK_TOP"]),
                (s1_const["S1_IRQ_CANARY"], s1_const["S1_IRQ_STACK_TOP"])]
data_ranges = []
for sec in (".rodata", ".image_header", ".bt_host_ro", ".far_ro", ".ctrl_ro"):
    if sec in sections:
        a, s, _ = sections[sec]
        data_ranges.append((a, a + s))
bss = sections.get(".bss", (0, 0, ""))
bss_range = (bss[0], bss[0] + bss[1])
btd = sections.get(".bt_host_data", (0, 0, ""))
btdata_range = (btd[0], btd[0] + btd[1])   # BTstack's initialised data (stage 2)
funcs = thumb_func_addrs()

# Words that are values, not addresses, by where they are allowed (label
# prefix: a constant object, or "literal pool in <function>"):
#   0x800000: vendor mask for logical pin 22 in the switch table of
#             logical_to_mask (drivers/pinmux.c)
#   0x3FFFFF: 22 bit field mask of the timer count and reload (time.c,
#             platform.c)
#   0x209E19: the vendor PROG address in the stage 1 erase path thunk,
#             compared before the thunk literal is replaced (updater.c,
#             flash code only; section 6 checks it against boot0.bin)
# Numbers of 2,097,152..4,194,303 (e.g. microseconds of 2.1..4.2 s) look
# like PROG addresses: write them in other units instead.
#   0x3D0900: 4,000,000 = 4 MHz per PLL step of hw_clk_get_asic_hz
#             (aud_asic_hz, drivers/audiologic.c)
#   0x240414: the class of device 0x240414 (loudspeaker, Bluetooth stage 2
#             decision D6) passed to gap_set_class_of_device (bt/bt_host.c
#             gap_setup, noinline so the label stays); it lies in the PROG
#             window outside the image (in BBLib2's range 0x240294..0x24069C
#             until plan 20 M8.4)
NOT_ADDRESSES = {(0x800000, "CSWTCH"),
                 (0x240414, "literal pool in gap_setup"),
                 (0x3D0900, "literal pool in aud_asic_hz"),
                 (0x3FFFFF, "literal pool in timer_a_count"),
                 (0x3FFFFF, "literal pool in platform_irq_init"),
                 (0x209E19, "upd_thunk_patch"),
                 (0x209E19, "literal pool in upd_init")}


def func_at(addr):
    best = max((a, n) for n, a in func_syms.items() if a & ~1 <= addr) if func_syms else (0, "?")
    return best[1]


# BTstack's input sections (Bluetooth stage 2, from the map: build/btstack/*.o
# in .bt_host, .bt_host_ro): portable third party code that cannot hold an
# address of this layout, whose literal pools and tables are full of numbers
# in the PROG window range (Thumb switch tables such as 0x002e002e, masks
# such as 0x00800000). Not scanned, as Helix's tables; section 12 checks
# where they lie. bt/bt_port.o and bt/bt_host.o are scanned like the rest.
MAP = BUILD / f"{NAME}.map"
want_maint = "maint" in NAME     # plan 14: the maintenance helper (MAINT=1)
# (plan 20 M8.1: the helper on our controller keeps build/own/, as build.sh compiles it)
BT_OBJ_DIR = BUILD / "own"
btstack_ranges = []
if MAP.exists():
    for m in re.finditer(r"\n \.(?:text|rodata)\S*\s+0x([0-9a-f]+)\s+0x([0-9a-f]+)\s+(\S+/btstack/\S+\.o)",
                         MAP.read_text()):
        a, n = int(m.group(1), 16), int(m.group(2), 16)
        if n and BASE <= a < BASE + SLOT:
            btstack_ranges.append((a, a + n))


def in_btstack(a):
    return any(lo <= a < hi for lo, hi in btstack_ranges)


scan = []  # (start, end, label) address ranges holding data words
code_secs = [(a, a + s) for n, (a, s, f) in sections.items() if "CODE" in f]
for i, (a, k) in enumerate(mapping):
    if k != "d":
        continue
    end = mapping[i + 1][0] if i + 1 < len(mapping) else None
    for cs, ce in code_secs:
        if cs <= a < ce and not any(lo <= a < hi for lo, hi in data_ranges) and \
                not in_btstack(a):
            scan.append((a, min(end, ce) if end else ce, f"literal pool in {func_at(a)}"))
# Constant byte tables whose words are not addresses: RGB colours of the
# clock face (app/clockface.c) and the copy of the BOARD key section
# (drivers/board.c, compared byte for byte with the BOARD file below);
# u16 tables of the audio path (oversample ratios, volume steps, sine,
# beep notes: pairs of small numbers such as 136, 128 = 0x00800088).
# Word arrays and other structs are always scanned.
BYTE_TABLES = {"hour_rgb", "preset_rgb", "fonts", "board_key", "board_gpio", "aud_osr_table",
               "aud_vol_table", "aud_gain_codes", "quarter_sine", "audio_beeps",
               "kbps_tab", "rate_tab"}
# Helix's constant objects (block 7): every data object its objects define
HELIX_OBJS = sorted((BUILD / "helix").glob("*.o"))
HELIX_TABLES = set()
HELIX_FUNCS = set()
for o in HELIX_OBJS:
    for line in run("arm-none-eabi-nm", "--defined-only", str(o)).splitlines():
        parts = line.split()
        if len(parts) == 3 and parts[1] in "rRdDbB":
            HELIX_TABLES.add(parts[2])
        elif len(parts) == 3 and parts[1] in "tT":
            HELIX_FUNCS.add(parts[2])
BYTE_TABLES |= HELIX_TABLES
# Bluetooth stage 1 byte data (bt/bt_hci.c): the parameter bytes of the presets
# (CoD 14 04 24 followed by a zero is the word 0x00240414)
BYTE_TABLES |= \
    {"bt_pre_adv_data", "bt_pre_adv_par", "bt_pre_cod", "bt_pre_eir", "bt_pre_evmask",
     "bt_pre_inq_act", "bt_pre_le_addr", "bt_pre_le_host", "bt_pre_name", "bt_pre_page_act",
     "bt_pre_v0", "bt_pre_v1", "bt_pre_v2", "bt_pre_v3"}
# Plan 20 M5.2 (ctrl/ctrl_crypto.c): the key length reduction's polynomials g1 and
# g2 of the Core spec's Table 4.4 as bytes (16 rows of 18); no byte order of them
# keeps every word out of 0x200000..0x3FFFFF (g1 = 0x3F, 0x39 next to zero bytes)
BYTE_TABLES.add("cr_gpoly")
# The SBC decoder's constant objects and the canned clips (Bluetooth stage 3)
SBC_OBJS = sorted((BUILD / "sbc").glob("*.o"))
CLIP_OBJ = BUILD / "sbcclips.o"
SBC_TABLES = set()
SBC_FUNCS = set()
for o in SBC_OBJS + ([CLIP_OBJ] if CLIP_OBJ.exists() else []):
    for line in run("arm-none-eabi-nm", "--defined-only", str(o)).splitlines():
        parts = line.split()
        if len(parts) == 3 and parts[1] in "rRdDbB":
            SBC_TABLES.add(parts[2])
        elif len(parts) == 3 and parts[1] in "tT":
            SBC_FUNCS.add(parts[2])
BYTE_TABLES |= SBC_TABLES
# u16 sample rates of the SBC header (drivers/sbcdec.c)
BYTE_TABLES |= {"rates"}
# Bluetooth stage 2 byte data (bt/bt_host.c): the LE advertising data, the GATT
# database (build/own/timebox_gatt.h)
BYTE_TABLES |= {"adv_data", "profile_data"}
# plan 21, the music visualiser (app/vis.c): the decimation filter's taps (Q15) and
# the band filters' coefficients (Q30) and the directions (Q8) are numbers
BYTE_TABLES |= {"vis_fir", "vis_svf", "vis_dir"}

# named constant objects; anonymous string literals and the header string
# are text, not pointers, and are skipped
for name, (a, s) in obj_syms.items():
    if s and name != "image_header" and name not in BYTE_TABLES and \
            any(lo <= a < hi for lo, hi in data_ranges) and not in_btstack(a):
        scan.append((a, a + s, name))


def is_text(a, n):
    """Object bytes are a C string (or several): printable, tab, newline, NUL."""
    b = img[img_offset(a): img_offset(a) + n]
    return all(32 <= c < 127 or c in (0, 9, 10) for c in b)


# objects in .ramdata, except strings (a word of text such as "eb5\0" can
# look like a flash window address)
ram_data_objs = []
for name, (a, s) in sorted(obj_syms.items(), key=lambda x: x[1]):
    if s and any(lo <= a < hi for lo, hi in ram_ranges[1:2]):
        ram_data_objs.append(name)
        if not is_text(a, s):
            scan.append((a, a + s, f"ramdata object {name}"))


def in_ram_code(addr):
    return any(lo <= addr < hi for lo, hi in ram_ranges)


# Stage 1 addresses the RAM code may use (update mode): boot_print and the
# flash page API (reach sets checked in stage1.h: stage 1 RAM code only,
# the erase path's one PROG call redirected) and the thunk literal.
UPD_S1 = {s1_const[n] for n in ("S1_BOOT_PRINT", "S1_HW_FLASH_READ_PAGES",
                                "S1_HW_FLASH_WRITE_PAGES", "S1_HW_FLASH_ERASE_4K",
                                "S1_HW_FLASH_ERASE_64K", "S1_THUNK_209E18_LIT")}

# Stage 1 routines the flash access layer's RAM code may call (flash.c).
FLASHRAM_S1 = {s1_const[n] for n in ("S1_HW_FLASH_ERASE_4K", "S1_HW_FLASH_WRITE_PAGES")}
# The stage 1 routines that change the flash, with and without the Thumb bit.
S1_WRITERS = set()
for n in ("S1_HW_FLASH_WRITE_PAGES", "S1_HW_FLASH_ERASE_4K", "S1_HW_FLASH_ERASE_64K"):
    S1_WRITERS |= {s1_const[n], s1_const[n] & ~1}
writer_refs = []  # (address of the word, value, label)


def in_flashram(addr):
    fr = sections.get(".flashram")
    return bool(fr) and fr[0] <= addr < fr[0] + fr[1]


def in_clockram(addr):
    cr = sections.get(".clockram")
    return bool(cr) and cr[0] <= addr < cr[0] + cr[1]


# the end of a clip (sbcclips.S: sbc_clip_<name>_end, the last one ends .rodata)
clip_ends = {v[0] for n, v in syms.items() if n.startswith("sbc_clip_") and n.endswith("_end")}

n_words = 0
ram_words = 0
ctl_sec = sections.get(".ctrl", (0, 0, ""))   # our controller's code (plan 20 M5.2)
ctrl_half_regs = set()  # halved radio addresses in its literal pools (below)
for start, end, label in scan:
    in_ram = in_ram_code(start)
    for p in range((start + 3) & ~3, end - 3, 4):
        off = img_offset(p)
        if off < 0 or off + 4 > len(img):
            continue
        v = struct.unpack_from("<I", img, off)[0]
        n_words += 1
        ram_words += in_ram
        if in_ram and 0x200000 <= v < 0x400000:
            fail(f"word {v:#010x} at {p:#x} ({label}): RAM code refers to the flash window")
            continue
        if any(v == nv and label.startswith(pre) for nv, pre in NOT_ADDRESSES):
            continue
        if 0x200000 <= v < 0x400000:
            if any(lo <= v < hi for lo, hi in data_ranges) or v in funcs or v in clip_ends:
                continue
            if any(lo <= v <= hi for lo, hi in load_ranges):  # copy source, end symbols
                continue
            if v in (lma.get(".bt_host_data"), syms.get("__btdata_load", (None,))[0]) and \
                    not in_ram:  # BTstack's data copy source (BT=0: after alarm.o, plan 12)
                continue
            # plan 20 M8.1: half a radio address (baseband registers, shared RAM, RF registers
            # 0x4F0000..0x4F23FF) in a literal pool of our controller: GCC computes a halfword
            # register such as TXF(b) of ctrl_link.c and ctrl_classic.c as (b + 0x278104) << 1.
            # Elsewhere such a word lies in .far_ro (0x276448.. in the CTRL=own HOST=1 build) and
            # passes above; the helper on our controller has no .far
            if want_own and ctl_sec[0] <= p < ctl_sec[0] + ctl_sec[1] and \
                    0x4F0000 <= 2 * v < 0x4F2400:
                ctrl_half_regs.add(v)
                continue
            fail(f"word {v:#010x} at {p:#x} ({label}) points into the PROG window outside the image")
        elif 0x800000 <= v < 0x805000:
            if v not in allowed_s1:
                fail(f"word {v:#010x} at {p:#x}: stage 1 address not declared in stage1.h")
            elif in_clockram(start):
                fail(f"word {v:#010x} at {p:#x} ({label}): stage 1 address in the clock "
                     "RAM code")
            elif in_flashram(start) and v not in FLASHRAM_S1:
                fail(f"word {v:#010x} at {p:#x} ({label}): stage 1 address not vetted for "
                     "the flash RAM wrappers (FLASHRAM_S1)")
            elif in_ram and not in_flashram(start) and v not in UPD_S1:
                fail(f"word {v:#010x} at {p:#x} ({label}): stage 1 address not vetted for "
                     "update mode (UPD_S1)")
            if v in S1_WRITERS:
                writer_refs.append((p, v, label))
        elif 0x805000 <= v < 0x81D000:
            if not (bss_range[0] <= v <= bss_range[1] or v == heap_lo or  # end symbols allowed
                    any(lo <= v <= hi for lo, hi in ram_ranges) or
                    (not in_ram and btdata_range[0] <= v <= btdata_range[1])):
                fail(f"word {v:#010x} at {p:#x}: RAM outside .bss and the RAM code")
        elif 0x81D000 <= v < 0x900000:
            if v not in allowed_s1 and not any(lo <= v <= hi for lo, hi in stack_ranges):
                fail(f"word {v:#010x} at {p:#x}: RAM reserved for stage 1 stacks/tables")
ok(f"scanned {n_words} words in {len(scan)} literal pools and constant objects "
   f"({ram_words} of them in the RAM code and data)")
if ctrl_half_regs:
    ok(f"{len(ctrl_half_regs)} words in the controller's literal pools outside the image are half "
       f"a radio address ({', '.join(f'{v:#x} = {2 * v:#x} / 2' for v in sorted(ctrl_half_regs))})")

# --- 4. copied vendor tables -----------------------------------------------------
print("== copied vendor tables")
prog = PROG.read_bytes()
board = BOARD.read_bytes()


def sym_bytes(name):
    val, size, _ = syms[name]
    return img[val - BASE: val - BASE + size]


vt = [prog[0x2C4554 - BASE + 12 * i: 0x2C4554 - BASE + 12 * (i + 1)] for i in range(87)]
rows = sym_bytes("vendor_pin_rows")
mine = [rows[i:i + 12] for i in range(0, len(rows), 12)]
idx = []
for r in mine:
    if r in vt:
        idx.append(vt.index(r))
    else:
        fail(f"pin row {r.hex()} not in vendor table 0x2C4554")
if idx != sorted(idx):
    fail("pin rows not in vendor order")
for r in mine:
    mask = struct.unpack_from("<I", r)[0]
    first = next(i for i, v in enumerate(vt) if struct.unpack_from("<I", v)[0] == mask)
    if first not in idx:
        fail(f"first vendor row of mask {mask:#x} (index {first}) missing")
ok(f"vendor_pin_rows = vendor rows {idx}")
if sym_bytes("vendor_pin_regs") == prog[0x2C4540 - BASE: 0x2C4540 - BASE + 20]:
    ok("vendor_pin_regs = vendor 0x2C4540")
else:
    fail("vendor_pin_regs differs from vendor 0x2C4540")
if sym_bytes("board_pinlist") == board[0x2D0: 0x2D0 + 28 * 4]:
    ok("board_pinlist = BOARD +0x2D0")
else:
    fail("board_pinlist differs from BOARD +0x2D0")
# block 4 copies (drivers/board.c): BOARD key section up to the led
# section, BOARD sys section, the LDO33 reference table of the key ladder
# reading (hw_adc_read_ain_mv 0x28A58C loads it from 0x2BCA70)
for name, want, what in (
        ("board_key", board[0xD0:0x14C], "BOARD +0xD0 (key section)"),
        ("board_sys", board[0xB4:0xB4 + 18], "BOARD +0xB4 (sys section)"),
        ("adc_ref_mv", prog[0x2BCA70 - BASE: 0x2BCA70 - BASE + 32], "PROG 0x2BCA70"),
        # block 6 (drivers/board.c, audiologic.c)
        ("board_gpio", board[0xC6:0xD0], "BOARD +0xC6 (gpio record, [3] = amplifier pin)"),
        ("aud_osr_table", prog[0x2BCABC - BASE: 0x2BCABC - BASE + 16],
         "PROG 0x2BCABC (DAC oversample ratios, hw_dac_calc_divider)"),
        ("aud_vol_table", prog[0x2A2040 - BASE: 0x2A2040 - BASE + 34],
         "PROG 0x2A2040 (volume steps, Q10)"),
        ("aud_gain_codes", prog[0x2BCA5C - BASE: 0x2BCA5C - BASE + 8],
         "PROG 0x2BCA5C (hw_dac_set_out_gain codes)")):
    if name not in syms:
        fail(f"{name} missing")
    elif sym_bytes(name) == want:
        ok(f"{name} = {what}")
    else:
        fail(f"{name} differs from {what}")

fr = syms.get("font_ranges")
if not fr and want_maint:
    ok("font_ranges: not in the helper (no FONT, plan 14)")
elif not fr:
    fail("font_ranges missing")
elif sym_bytes("font_ranges") == prog[0x2C28E4 - BASE: 0x2C28E4 - BASE + 52]:
    ok("font_ranges = PROG 0x2C28E4 (13 code point ranges of the FONT file)")
else:
    fail("font_ranges differs from PROG 0x2C28E4")

# --- 5. IRQ redirect -----------------------------------------------------------
print("== IRQ redirect (irq_patch_table)")


def decode_ldr_pc_literal(addr, w):
    """ARM LDR pc, [pc, #+-imm12] (cond AL): return the loaded address."""
    if w >> 28 != 0xE or (w & 0x0F7FF000) != 0x051FF000:
        return None
    imm = w & 0xFFF
    return addr + 8 + (imm if w & (1 << 23) else -imm)


def img_word(a):
    return struct.unpack_from("<I", img, a - BASE)[0]


entry = syms.get("irq_entry", (None,))[0]
if entry is None:
    fail("irq_entry missing")
else:
    if entry & 3 or mapping_at(entry) != "a":
        fail(f"irq_entry at {entry:#x} is not word aligned ARM code (${mapping_at(entry)})")
    else:
        ok(f"irq_entry at {entry:#x} is ARM code ($a), word aligned")
    first = img_word(entry)
    if first != 0xE24EE004:
        fail(f"irq_entry first word {first:#010x}, expected e24ee004 (sub lr, lr, #4)")
    n = syms["irq_entry"][1] // 4
    words = [img_word(entry + 4 * i) for i in range(n)]
    if not any((w & 0xFFFF8000) == 0xE8FD8000 for w in words):
        fail("irq_entry has no ldmfd sp!, {..., pc}^ return")
    else:
        ok(f"irq_entry: sub lr, lr, #4 ... ldmfd sp!, {{.., pc}}^ ({n} words)")

tab = syms["irq_patch_table"]
if tab[1] != 4 * 12:
    fail(f"irq_patch_table is {tab[1]} bytes, expected 4 entries of 12")
patches = [struct.unpack_from("<III", img, tab[0] - BASE + 12 * i) for i in range(tab[1] // 12)]
expected_addrs = [0x800014, 0x800018, 0x800AF8, 0x800AF4]
if [a for a, _, _ in patches] != expected_addrs:
    fail(f"patched addresses {[hex(a) for a, _, _ in patches]}, expected "
         f"{[hex(a) for a in expected_addrs]} (literal before the instruction that loads it)")
if arm_b_target(0x800018) != 0x800AF4:
    fail("boot0.bin 0x800018 is not b 0x800af4")
written = {}
for addr, old, new in patches:
    if not 0x800014 <= addr < 0x803000:
        fail(f"patch at {addr:#x} outside 0x800014..0x802FFF (uncached stage 1 page, "
             "reset/undef/swi/abort vectors excluded)")
    if b0_word(addr) != old:
        fail(f"patch at {addr:#x}: old word {old:#010x} != boot0.bin {b0_word(addr):#010x}")
    target = decode_ldr_pc_literal(addr, new)
    if target is None:
        if new != entry:
            fail(f"patch at {addr:#x}: {new:#010x} is neither ldr pc,[pc,#imm] nor &irq_entry")
        elif new & 1:
            fail(f"literal at {addr:#x} has bit 0 set: ldr pc would switch to Thumb")
        else:
            ok(f"{addr:#x}: {old:08x} -> {new:08x} (literal = irq_entry, ARM, bit 0 clear)")
    else:
        if written.get(target) != entry:
            fail(f"{addr:#x}: ldr pc loads [{target:#x}], which the table does not set "
                 "to irq_entry before this write")
        else:
            ok(f"{addr:#x}: {old:08x} -> {new:08x} = ldr pc, [pc, #{target - addr - 8}] -> "
               f"[{target:#x}] = {entry:#x} irq_entry (absolute, no branch range limit)")
    written[addr] = new

# --- 6. updater RAM code ------------------------------------------------------
print("== updater RAM code (.ramcode: no branch or literal into the flash window)")
rc = sections.get(".ramcode")
UPD_FUNCS = ["upd_session", "upd_feed", "upd_check_timeout", "upd_send_ready",
             "upd_reset", "upd_crc_init", "upd_crc32", "upd_line_feed", "upd_run",
             "uart0_rx_read", "upd_hal_rx", "upd_hal_tx_line", "upd_hal_now_us",
             "upd_hal_idle", "upd_hal_flash_read", "upd_hal_flash_write",
             "upd_hal_flash_erase", "upd_hal_reboot", "upd_s1_no_audio",
             "upd_cpu_irq_off"]
if rc:
    lo, hi = rc[0], rc[0] + rc[1]
    for name in UPD_FUNCS:
        a = func_syms.get(name)
        if a is None:
            fail(f"{name} missing")
        elif not lo <= a & ~1 < hi:
            fail(f"{name} at {a:#x} is not in .ramcode")
    ok(f"{len(UPD_FUNCS)} update mode functions are in .ramcode {lo:#x}..{hi:#x}")
    dis = run("arm-none-eabi-objdump", "-d", "-j", ".ramcode", str(ELF))
    n_ins = n_br = 0
    for line in dis.splitlines():
        m = re.match(r"\s+([0-9a-f]+):\s+((?:[0-9a-f]{4,8} ?)+)\s+(\S+)\s*(.*)", line)
        if not m or m.group(3).startswith("."):
            continue
        n_ins += 1
        mn, ops = m.group(3), m.group(4)
        # B, B<cond>, BL, BLX with an immediate target: objdump prints the
        # target address first; BX / BLX <reg> load what the pools hold
        if re.fullmatch(r"bl?x?(eq|ne|cs|hs|cc|lo|mi|pl|vs|vc|hi|ls|ge|lt|gt|le|al)?(\.n|\.w)?", mn):
            t = re.match(r"([0-9a-f]+)\b", ops)
            if not t:
                continue
            n_br += 1
            tgt = int(t.group(1), 16)
            if not lo <= tgt < hi:
                fail(f"{m.group(1)}: {mn} {ops}: branch out of .ramcode")
        if re.search(r"\bpc\b", ops) and mn.startswith(("ldr", "mov", "add")) and \
                re.match(r"pc\b", ops):
            fail(f"{m.group(1)}: {mn} {ops}: computed jump in .ramcode")
    ok(f"{n_ins} instructions, {n_br} immediate branches, all inside .ramcode; "
       f"literal pools checked above")
    if any("veneer" in n for n, a in func_syms.items() if lo <= a & ~1 < hi):
        fail("linker veneer in .ramcode")
    text_objs = [n for n in ram_data_objs if is_text(obj_syms[n][0], obj_syms[n][1])]
    ok(f".ramdata objects: {', '.join(ram_data_objs)} (text, not scanned: {', '.join(text_objs)})")

    # erase path thunk patch
    pa = obj_syms.get("upd_thunk_patch")
    noaudio = func_syms.get("upd_s1_no_audio")
    if not pa or pa[1] != 12 or noaudio is None:
        fail("upd_thunk_patch (12 bytes) or upd_s1_no_audio missing")
    else:
        addr, old, new = struct.unpack_from("<III", img, img_offset(pa[0]))
        thunk = s1_const["S1_THUNK_209E18"]
        if addr != s1_const["S1_THUNK_209E18_LIT"] or addr != thunk + 8:
            fail(f"upd_thunk_patch address {addr:#x}, expected the literal of thunk {thunk:#x}")
        elif arm_thunk_literal(thunk) != old or b0_word(addr) != old or old != 0x00209E19:
            fail(f"upd_thunk_patch old {old:#x}: boot0.bin thunk {thunk:#x} holds "
                 f"{arm_thunk_literal(thunk)}")
        elif thumb_call_target(0x802ABE) != thunk or thumb_call_target(0x800FC6) != 0x802ABC:
            fail("boot0.bin: erase_cmd 0x800FC6 -> 0x802ABC -> thunk 0x8011BC chain not found")
        elif new != noaudio | 1 or mapping_at(noaudio & ~1) != "t":
            fail(f"upd_thunk_patch new {new:#x}: expected Thumb upd_s1_no_audio {noaudio:#x}|1")
        else:
            body = struct.unpack_from("<HH", img, img_offset(noaudio & ~1))
            if body != (0x2000, 0x4770):
                fail(f"upd_s1_no_audio body {body[0]:04x} {body[1]:04x}, expected movs r0, #0; bx lr")
            else:
                ok(f"erase path: 0x800FC6 bl 0x802ABC, 0x802ABE blx thunk {thunk:#x} "
                   f"[{addr:#x}] = {old:08x} -> {new:08x} upd_s1_no_audio (movs r0, #0; bx lr)")
    irq_off = func_syms.get("upd_cpu_irq_off")
    if irq_off is not None and mapping_at(irq_off) != "a":
        fail("upd_cpu_irq_off is not ARM code")

# --- 7. flash access layer ---------------------------------------------------
print("== flash access layer (.flashram; who may erase or write the flash)")
frs = sections.get(".flashram")
FLASH_RAM_FUNCS = ["flash_ram_erase", "flash_ram_program"]
WRITER_FUNCS = {"upd_hal_flash_write", "upd_hal_flash_erase"} | set(FLASH_RAM_FUNCS)
if frs:
    lo, hi = frs[0], frs[0] + frs[1]
    for name in FLASH_RAM_FUNCS:
        a = func_syms.get(name)
        if a is None:
            fail(f"{name} missing")
        elif not lo <= a & ~1 < hi:
            fail(f"{name} at {a:#x} is not in .flashram")
    names_in = sorted(n for n, a in func_syms.items() if lo <= a & ~1 < hi)
    if names_in != sorted(FLASH_RAM_FUNCS):
        fail(f".flashram holds {names_in}, expected only {FLASH_RAM_FUNCS}")
    else:
        ok(f".flashram {lo:#x}..{hi:#x} holds {', '.join(names_in)}")
    dis = run("arm-none-eabi-objdump", "-d", "-j", ".flashram", str(ELF))
    n_br = 0
    for line in dis.splitlines():
        m = re.match(r"\s+([0-9a-f]+):\s+((?:[0-9a-f]{4,8} ?)+)\s+(\S+)\s*(.*)", line)
        if not m or m.group(3).startswith("."):
            continue
        mn, ops = m.group(3), m.group(4)
        if re.fullmatch(r"bl?x?(eq|ne|cs|hs|cc|lo|mi|pl|vs|vc|hi|ls|ge|lt|gt|le|al)?(\.n|\.w)?", mn):
            t = re.match(r"([0-9a-f]+)\b", ops)
            if t:
                n_br += 1
                if not lo <= int(t.group(1), 16) < hi:
                    fail(f"{m.group(1)}: {mn} {ops}: branch out of .flashram")
        if mn.startswith(("ldr", "mov", "add")) and re.match(r"pc\b", ops):
            fail(f"{m.group(1)}: {mn} {ops}: computed jump in .flashram")
    ok(f".flashram: {n_br} immediate branches, all inside; literal pools checked above "
       "(no flash window address, stage 1 only the 4 KiB erase and the page write)")
else:
    fail(".flashram missing")

# --- 7b. clock step -----------------------------------------------------------
print("== clock step (.clockram: the stock clock sequence runs from RAM)")
crs = sections.get(".clockram")
CLOCK_RAM_FUNCS = ["clk_ram_switch_240", "clk_ram_periph_hz", "clk_ram_uart_div",
                   "clk_ram_at_240", "clk_ram_path_ok", "clk_ram_loop"]
if crs:
    lo, hi = crs[0], crs[0] + crs[1]
    fr = sections.get(".flashram", (0, 0, ""))
    if lo < fr[0] + fr[1]:
        fail(f".clockram at {lo:#x}: must lie after .flashram (ends {fr[0] + fr[1]:#x})")
    for name in CLOCK_RAM_FUNCS:
        a = func_syms.get(name)
        if a is None:
            fail(f"{name} missing")
        elif not lo <= a & ~1 < hi:
            fail(f"{name} at {a:#x} is not in .clockram")
    names_in = sorted(n for n, a in func_syms.items() if lo <= a & ~1 < hi)
    # where the bytes come from (the map): every input section of .clockram
    # must be from the object that also holds cpuclk_measure (cpuclk.c;
    # build.sh compiles sources straight to temporary objects, so the
    # object is known by that function, not by its name)
    map_text = MAP.read_text() if MAP.exists() else ""
    m_obj = re.search(r"\n \.text\.cpuclk_measure\s+0x[0-9a-f]+\s+0x[0-9a-f]+\s+(\S+)", map_text)
    blk = re.search(r"\n\.clockram\s.*?(?=\n\S)", map_text, re.S)
    inputs = re.findall(r"\n \.clockram\S*\s+0x([0-9a-f]+)\s+0x([0-9a-f]+)\s+(\S+)",
                        blk.group(0)) if blk else []
    in_ranges = [(int(a, 16), int(a, 16) + int(n, 16)) for a, n, o in inputs if int(n, 16)]
    if not m_obj or not inputs:
        fail("map: the .clockram inputs or the object of cpuclk_measure not found")
    elif any(o != m_obj.group(1) for a, n, o in inputs if int(n, 16)):
        fail(f".clockram has input from other objects than cpuclk.c's {m_obj.group(1)}: "
             f"{sorted({o for a, n, o in inputs})}")
    else:
        outside = [n for n in names_in
                   if not any(a <= func_syms[n] & ~1 < b for a, b in in_ranges)]
        if outside or any("veneer" in n for n in names_in):
            fail(f".clockram functions not from cpuclk.c's input: {outside}")
        else:
            ok(f".clockram {lo:#x}..{hi:#x} ({hi - lo} bytes), all from cpuclk.c's object "
               f"({len(inputs)} input section(s)), holds {', '.join(names_in)}")
    dis = run("arm-none-eabi-objdump", "-d", "-j", ".clockram", str(ELF))
    n_br = 0
    for line in dis.splitlines():
        m = re.match(r"\s+([0-9a-f]+):\s+((?:[0-9a-f]{4,8} ?)+)\s+(\S+)\s*(.*)", line)
        if not m or m.group(3).startswith("."):
            continue
        mn, ops = m.group(3), m.group(4)
        if re.fullmatch(r"bl?x?(eq|ne|cs|hs|cc|lo|mi|pl|vs|vc|hi|ls|ge|lt|gt|le|al)?(\.n|\.w)?", mn):
            t = re.match(r"([0-9a-f]+)\b", ops)
            if t:
                n_br += 1
                if not lo <= int(t.group(1), 16) < hi:
                    fail(f"{m.group(1)}: {mn} {ops}: branch out of .clockram")
        if mn.startswith(("ldr", "mov", "add")) and re.match(r"pc\b", ops):
            fail(f"{m.group(1)}: {mn} {ops}: computed jump in .clockram")
        # a call or jump through a register could leave RAM (a pointer
        # from flash); only bx lr (return) is allowed
        if re.fullmatch(r"(blx|bx)(\.n|\.w)?", mn) and not re.match(r"[0-9a-f]+\b", ops) \
                and ops.split()[0] != "lr":
            fail(f"{m.group(1)}: {mn} {ops}: register branch in .clockram")
    ok(f".clockram: {n_br} immediate branches, all inside; no register branch but bx lr; "
       "literal pools checked above (no flash window address, no stage 1 address)")
else:
    fail(".clockram missing")

# who refers to the stage 1 erase and write routines: literal words ...
bad = [(p, v, lab) for p, v, lab in writer_refs
       if not any(lab == f"literal pool in {f}" for f in WRITER_FUNCS)]
for p, v, lab in bad:
    fail(f"word {v:#010x} at {p:#x} ({lab}): only the updater RAM code and the flash.c "
         "RAM wrappers may refer to the stage 1 erase / write routines")
users = sorted({lab.replace("literal pool in ", "") for p, v, lab in writer_refs})
# ... and immediate branches anywhere in the image
dis = run("arm-none-eabi-objdump", "-d", str(ELF))
direct = []
for line in dis.splitlines():
    m = re.match(r"\s+([0-9a-f]+):\s+((?:[0-9a-f]{4,8} ?)+)\s+(b\S*)\s+([0-9a-f]+)\b", line)
    if m and int(m.group(4), 16) in S1_WRITERS:
        direct.append(m.group(1))
if direct:
    fail(f"immediate branches to stage 1 erase / write routines at {direct}")
if not bad and not direct:
    ok(f"stage 1 erase / write routines referenced only by: {', '.join(users)}")
missing = WRITER_FUNCS - set(users)
if missing - {"upd_hal_flash_erase", "upd_hal_flash_write"}:
    fail(f"expected references from {sorted(missing)} not found")

# --- 8. audio: vendor evidence ------------------------------------------------
print("== audio: stage 1 and PROG code the audio driver copies (block 6)")


def p_half(addr):
    return struct.unpack_from("<H", prog, addr - BASE)[0]


def p_word(addr):
    return struct.unpack_from("<I", prog, addr - BASE)[0]


def thumb_call_target_in(half, addr):
    hi, lo = half(addr), half(addr + 2)
    if hi >> 11 != 0x1E or lo >> 11 not in (0x1D, 0x1F):
        return None
    off = ((hi & 0x7FF) << 12) | ((lo & 0x7FF) << 1)
    if off & 0x400000:
        off -= 1 << 23
    t = addr + 4 + off
    return t & ~3 if lo >> 11 == 0x1D else t


def prog_thunk(addr):
    if p_word(addr) == 0xE59FC000 and p_word(addr + 4) == 0xE12FFF1C:
        return p_word(addr + 8)
    return None


AUDIO_EVIDENCE = [
    # (what, got, want)
    ("0x800B34 tst r9, #1 (IRQ status bit 0)", b0_word(0x800B34), 0xE3190001),
    ("0x800B38 blne 0x800D0C", (b0_word(0x800B38) & 0xFF000000, 0x800B38 + 8 +
                                ((b0_word(0x800B38) & 0xFFFFFF) << 2)), (0x1B000000, 0x800D0C)),
    ("thunk 0x800D0C -> hw_l2_isr 0x801EA9", arm_thunk_literal(0x800D0C), 0x801EA9),
    ("hw_l2_isr: lsls r2, r2, #18 / bmi (0x41000C bit 13 busy) at 0x801EC8",
     (b0_half(0x801EC8), b0_half(0x801ECA) >> 8), (0x0492, 0xD4)),
    ("hw_l2_isr: bics r0, r6 (bit 16) / movs r0, #0 (channel 0) at 0x801ECE",
     (b0_half(0x801ECE), b0_half(0x801ED2)), (0x43B0, 0x2000)),
    ("callback 0x8025FC table 0x80260C: channel 0 -> +6 (bl 0x802620 at 0x802612)",
     (boot0[0x260C], thumb_call_target(0x802612)), (0x03, 0x802620)),
    ("hw_l2dma_start_by_type 0x801EFC: type 0 -> start_tx(1, buf, len)",
     (b0_half(0x801F16), thumb_call_target(0x801F24)), (0x2301, 0x801CB8)),
    ("start_tx 0x801CB8: 0x41000C = len / 4 | 0x2000, 0x410000 |= 1 << 16",
     (b0_half(0x801D88), b0_half(0x801D8A), b0_half(0x801D92), b0_half(0x801D94)),
     (0x0880, 0x0349, 0x00C9, 0x4308)),
    ("hw_dac_init 0x22DF38: movs r0, #1; blx hw_l2_alloc_buf (thunk 0x26F114 -> 0x801C2D)",
     (p_half(0x22DF38), thumb_call_target_in(p_half, 0x22DF3A), prog_thunk(0x26F114)),
     (0x2001, 0x26F114, 0x801C2D)),
    ("hw_dac_init 0x22DF28: 0x480004 = 0x2F, 0x480000 = 0x13",
     (p_half(0x22DF28), p_half(0x22DF2E), p_half(0x22DF30), p_half(0x22DF32)),
     (0x212F, 0x6041, 0x2113, 0x6001)),
    ("aud_pcm_dac_open_hw 0x23F718: hw_dac_init, path, power, hw_dac_set_out_gain(5)",
     (thumb_call_target_in(p_half, 0x23F730), thumb_call_target_in(p_half, 0x23F73A),
      thumb_call_target_in(p_half, 0x23F746), p_half(0x23F74C),
      thumb_call_target_in(p_half, 0x23F74E)),
     (0x22DEE6, 0x22DB90, 0x22DB32, 0x2005, 0x22DC4A)),
    ("stage 1 byte 0x802CEE (HP ON variant: clear bits 8 and 9)", boot0[0x2CEE], 2),
    ("hw_clk_get_asic_hz multiplier 0x23E4C8", p_word(0x23E4C8), 1000000),
    ("hw_dac_set_src_clock source 0x22E358", p_word(0x22E358), 120000000),
]
for what, got, want in AUDIO_EVIDENCE:
    if got != want:
        fail(f"audio evidence {what}: got {got}, expected {want}")
    else:
        ok(f"audio evidence {what}")
for name in ("aud_hal_dma_start", "audio_dma_done", "aud_hal_dac_open", "aud_hal_amp"):
    if name not in func_syms:
        fail(f"{name} missing (drivers/audio_hw.c, audio.c)")

# --- 9. MP3 decoder (block 7) ------------------------------------------------------
print("== MP3 decoder (Helix, block 7)")
if not HELIX_OBJS:
    fail("no build/helix/*.o: build.sh did not build the decoder")
helix_text = helix_ro = 0
for o in HELIX_OBJS:
    for line in run("arm-none-eabi-objdump", "-h", "-w", str(o)).splitlines():
        m = re.match(r"\s*\d+\s+(\S+)\s+([0-9a-f]+)\s", line)
        if not m:
            continue
        sec, sz = m.group(1), int(m.group(2), 16)
        if sec.startswith((".data", ".bss")) and sz:
            fail(f"{o.name}: writable section {sec} of {sz} bytes")
        elif sec.startswith(".text"):
            helix_text += sz
        elif sec.startswith(".rodata"):
            helix_ro += sz
in_image = [n for n in HELIX_FUNCS if n in func_syms]
not_arm = [n for n in in_image if mapping_at(func_syms[n]) != "a"]
if not in_image and want_maint:
    ok("no Helix function in the image (the helper plays no MP3, plan 14)")
elif not in_image:
    fail("no Helix function in the image")
elif not_arm:
    fail(f"Helix functions not ARM code: {', '.join(sorted(not_arm)[:5])}")
else:
    ok(f"{len(in_image)} Helix functions in the image, all ARM code ($a)")
mul_bad, mul_n = [], 0
for line in dis.splitlines():
    m = re.match(r"\s*([0-9a-f]+):\s+[0-9a-f]{8}\s+(smull|umull|smlal|umlal)\S*\s+(\w+),\s*(\w+),\s*(\w+),\s*(\w+)",
                 line)
    if m:
        mul_n += 1
        lo, hi, rm = m.group(3), m.group(4), m.group(5)
        if len({lo, hi, rm}) != 3:
            mul_bad.append(f"{m.group(1)}: {m.group(2)} {lo}, {hi}, {rm}, {m.group(6)}")
if mul_bad:
    fail(f"long multiplies with RdLo, RdHi, Rm not all different (unpredictable on ARMv5): "
         f"{'; '.join(mul_bad[:4])}")
else:
    ok(f"{mul_n} SMULL/UMULL/SMLAL/UMLAL in the image, RdLo, RdHi and Rm all different")
ok(f"Helix: {helix_text} bytes of code, {helix_ro} bytes of constant tables "
   f"({len(HELIX_OBJS)} objects, -O2 ARM; before --gc-sections)")

# --- 10. layout ---------------------------------------------------------------------
print("== layout (until plan 20 M8.4 also Bluetooth stage 0, the BBLib2 ranges)")
if not want_hci:
    # the own controller (plan 20 M2) reads the BOARD trim with board_find_section; in the
    # CTRL=own HOST=1 build (section 16) bt_hw_init, bt_cmd and log_raw are ours, on our
    # controller (ctrl/ctrl_hci.c, bt/bt_hci.c)
    stage1_syms = [n for n in ("bt_hw_init", "bt_cmd", "log_raw", "board_find_section")
                   if n in syms and not (want_own and n == "board_find_section")]
    if stage1_syms:
        fail(f"build without the Bluetooth host has Bluetooth stage 1 code: {stage1_syms}")
    else:
        ok("no Bluetooth host: no Bluetooth stage 1 code")
# the layout
ext = max(lma.get(n, a) + sz for n, (a, sz, f) in sections.items()
          if "LOAD" in f and BASE <= lma.get(n, a) < BASE + SLOT)
if ext - BASE > SLOT:
    fail(f"extent {ext:#x} beyond the slot")
txt, ro = sections[".text"], sections[".rodata"]
print(f"     layout: header {BASE:#x}..{BASE + sections['.image_header'][1]:#x}, "
      f".text {txt[0]:#x}..{txt[0] + txt[1]:#x}, .rodata {ro[0]:#x}..{ro[0] + ro[1]:#x} "
      f"({0x22E488 - ro[0] - ro[1]} bytes left below 0x22E488)")
print("     fixed: " + ", ".join(f"{a:#x}+{sz}" for n, (a, sz, f) in
                                 sorted(sections.items(), key=lambda x: x[1][0])
                                 if n.startswith(".fixed_")))
for n in RAM_SECS:
    if n in sections:
        print(f"     {n} stored at {lma[n]:#x}..{lma[n] + sections[n][1]:#x}")
ok(f"image extent {BASE:#x}..{ext:#x} = {ext - BASE} bytes of the {SLOT} byte slot "
   f"({SLOT - (ext - BASE)} left)")

# --- 11. SBC decoder and clips (Bluetooth stage 3) ------------------------------------
print("== SBC decoder and canned clips (Bluetooth stage 3)")
if not SBC_OBJS:
    fail("no build/sbc/*.o: build.sh did not build the SBC decoder")
sbc_text = sbc_ro = 0
for o in SBC_OBJS:
    for line in run("arm-none-eabi-objdump", "-h", "-w", str(o)).splitlines():
        m = re.match(r"\s*\d+\s+(\S+)\s+([0-9a-f]+)\s", line)
        if not m:
            continue
        sec, sz = m.group(1), int(m.group(2), 16)
        if sec.startswith((".data", ".bss")) and sz:
            fail(f"{o.name}: writable section {sec} of {sz} bytes")
        elif sec.startswith(".text"):
            sbc_text += sz
        elif sec.startswith(".rodata"):
            sbc_ro += sz
in_image = [n for n in SBC_FUNCS if n in func_syms]
not_arm = [n for n in in_image if mapping_at(func_syms[n]) != "a"]
if not in_image and want_maint:
    ok("no SBC decoder function in the image (the helper has no A2DP, plan 14)")
elif not in_image:
    fail("no SBC decoder function in the image")
elif not_arm:
    fail(f"SBC decoder functions not ARM code: {', '.join(sorted(not_arm)[:5])}")
else:
    ok(f"{len(in_image)} SBC decoder functions in the image, all ARM code ($a)")
ok(f"SBC decoder: {sbc_text} bytes of code, {sbc_ro} bytes of constant tables "
   f"({len(SBC_OBJS)} objects, -O2 ARM; before --gc-sections)")
CLIP_DIR = ROOT / "firmware" / "app" / "sbc"
clip_total = 0
for f in [] if want_maint else sorted(CLIP_DIR.glob("*.sbc")):
    name = "sbc_clip_" + f.stem
    want = f.read_bytes()
    if name not in obj_syms:
        fail(f"{f.name}: {name} not in the image")
        continue
    a, sz = obj_syms[name]
    got = img[img_offset(a): img_offset(a) + sz]
    if got != want:
        fail(f"{name} at {a:#x}: {sz} bytes differ from {f.name} ({len(want)} bytes)")
        continue
    b1 = want[1] if len(want) > 3 else 0
    blocks, sub = 4 * ((b1 >> 4 & 3) + 1), 8 if b1 & 1 else 4
    mode, bp = b1 >> 2 & 3, want[2] if len(want) > 3 else 0
    ch = 1 if mode == 0 else 2
    bits = blocks * ch * bp if mode < 2 else blocks * bp + (sub if mode == 3 else 0)
    flen = 4 + 4 * sub * ch // 8 + (bits + 7) // 8
    frames_ok = all(want[i] == 0x9C and want[i + 1:i + 3] == want[1:3]
                    for i in range(0, len(want), flen))
    if not want or want[0] != 0x9C or len(want) % flen or not frames_ok:
        fail(f"{f.name}: not a whole number of {flen} byte SBC frames with one header")
        continue
    clip_total += sz
    ok(f"{name} at {a:#x}: {sz} bytes = {f.name}, {sz // flen} frames of {flen} bytes")
ok(f"clips {clip_total} bytes (budget 65536)")
if clip_total > 65536:
    fail(f"clips take {clip_total} bytes, more than 64 KiB")
ro = sections.get(".rodata")
if ro:
    ok(f".text + .rodata end at {ro[0] + ro[1]:#x}: {0x22E488 - ro[0] - ro[1]} bytes left "
       "below the fixed section at 0x22E488")

def base_name(n):
    """copy_sector.constprop.0 -> copy_sector (GCC's clones)"""
    return n.split(".")[0]


# --- 11b. the third code area (plan 19) ----------------------------------------------
print("== third code area (.far, .far_ro: Helix and SBC decoders, plan 19)")
# from 0x26EF78 up to the stock hook at 0x29B8B8, shared with our controller (.ctrl right after
# .far_ro); until plan 20 M8.4's layout tidy BBLib2's span at 0x28336C ended the decoders' part
FAR_LO, FAR_HI = 0x26EF78, 0x29B8B8
far, far_ro = sections.get(".far", (FAR_LO, 0, "")), sections.get(".far_ro", (FAR_LO, 0, ""))
_ctrl_at = sections.get(".ctrl", (0, 0, ""))
FAR_LIM = _ctrl_at[0] if _ctrl_at[1] else FAR_HI   # the decoders end where the controller begins
if not far[1] and not far_ro[1]:
    if want_maint:
        ok("helper build: no .far (no MP3 or SBC decoder linked, plan 14)")
    else:
        fail(".far and .far_ro are empty: the Helix and SBC decoders are not placed")
else:
    far_end, ro_end = far[0] + far[1], far_ro[0] + far_ro[1]
    if far[0] != FAR_LO:
        fail(f".far starts at {far[0]:#x}, expected {FAR_LO:#x}")
    elif far_end > far_ro[0] and far_ro[1]:
        fail(f".far ends at {far_end:#x}, after .far_ro starts at {far_ro[0]:#x}")
    elif max(far_end, ro_end) > FAR_LIM:
        fail(f".far ends at {far_end:#x}, .far_ro at {ro_end:#x}: past {FAR_LIM:#x}")
    else:
        ok(f".far {far[0]:#x}..{far_end:#x} ({far[1]} bytes code), .far_ro {far_ro[0]:#x}..{ro_end:#x} "
           f"({far_ro[1]} bytes), below {FAR_LIM:#x} (" +
           (".ctrl" if FAR_LIM != FAR_HI else "the stock hook") + ")")
    far_names = {n: a for n, a in func_syms.items() if far[0] <= a & ~1 < far_end}
    HS_FUNCS = {base_name(n) for n in HELIX_FUNCS | SBC_FUNCS}
    # clip objects (sbcclips.o) and our modules stay out; Helix and SBC functions all in
    # linker veneers for an ARM branch to our Thumb code (-Wl,--use-blx still needs a veneer
    # for a plain B, e.g. Helix tail calling mp3_free): __<target>_from_arm
    veneers = sorted(n for n in far_names if re.fullmatch(r"__\w+_from_(arm|thumb)", n))
    ours = sorted(n for n in far_names if base_name(n) not in HS_FUNCS and n not in veneers)
    stray = sorted(n for n, a in func_syms.items()
                   if base_name(n) in HS_FUNCS and not far[0] <= a & ~1 < far_end)
    if ours:
        fail(f"functions of ours in .far: {ours[:5]}")
    elif stray:
        fail(f"Helix or SBC functions outside .far: {stray[:5]}")
    else:
        ok(f"{len(far_names) - len(veneers)} functions in .far, all Helix or SBC; every Helix and SBC "
           "function in the image is in it"
           + (f"; linker veneers: {', '.join(veneers)}" if veneers else ""))
    sbc_dec_tables = set()
    for o in SBC_OBJS:
        for line in run("arm-none-eabi-nm", "--defined-only", str(o)).splitlines():
            parts = line.split()
            if len(parts) == 3 and parts[1] in "rRdDbB":
                sbc_dec_tables.add(parts[2])
    hs_tables = {base_name(n) for n in HELIX_TABLES | sbc_dec_tables}
    far_objs = {n for n, (a, sz) in obj_syms.items() if far_ro[0] <= a < ro_end}
    ours_ro = sorted(n for n in far_objs if base_name(n) not in hs_tables)
    stray_ro = sorted(n for n, (a, sz) in obj_syms.items()
                      if base_name(n) in hs_tables and sz and not far_ro[0] <= a < ro_end)
    if ours_ro:
        fail(f"constant objects of ours in .far_ro: {ours_ro[:5]}")
    elif stray_ro:
        fail(f"Helix or SBC constant tables outside .far_ro: {stray_ro[:5]}")
    else:
        ok(f"{len(far_objs)} named objects in .far_ro, all Helix or SBC tables; every table in the "
           "image is in it")
    if ".far" in sections and not any("CODE" in v[2] for n, v in sections.items() if n == ".far"):
        fail(".far is not a code section (the literal pool scan would skip it)")
# --- 12. Bluetooth stage 2 (BTstack host) -------------------------------------------------
print("== Bluetooth stage 2 (.bt_host, .bt_host_ro, .bt_host_data, BTstack's .bss)")
BT_HOST_AT = 0x29D000
BT_HOST_HI = BASE + SLOT   # the slot's end (BBLib2's data window 0x2C4A00 until plan 20 M8.4)
bth = sections.get(".bt_host", (0, 0, ""))
bthr = sections.get(".bt_host_ro", (0, 0, ""))
btd_lma = lma.get(".bt_host_data", 0)
want_host = want_hci   # BTstack and the host: on our controller (16), the only BT=1 build
host_objs = sorted((BT_OBJ_DIR / "btstack").glob("*.o")) + [
    BT_OBJ_DIR / f"{n}.o" for n in ("bt_port", "bt_host", "bt_upd", "updstep", "slottab", "slot",
                                     "flash")] if want_host else []
# plan 12: app/alarm.c (and plan 16's effects.c, clockface.c and mp3src.c): compiled apart in both
# builds, ordinary .text since plan 21 (not in the helper, plan 14)
alarm_funcs, alarm_all = set(), set()
ALARM_O = (BT_OBJ_DIR if want_hci else BUILD / "bt0") / "alarm.o"
# build.sh compiles the four apart into build/own/ or build/bt0/
FX_OBJS = (ALARM_O, ALARM_O.with_name("effects.o"), ALARM_O.with_name("clockface.o"),
           ALARM_O.with_name("mp3src.o"))
for fx_o in FX_OBJS:
    if fx_o.exists() and not want_maint:
        for line in run("arm-none-eabi-nm", "--defined-only", str(fx_o)).splitlines():
            parts = line.split()
            if len(parts) == 3 and parts[1] in "tT":
                alarm_all.add(parts[2].split(".")[0])
                if parts[1] == "T":
                    alarm_funcs.add(parts[2])
stored_end = max(lma[n] + sections[n][1] for n in RAM_SECS if n in sections)
if want_maint:
    if any(n.startswith("alarm_") and n != "alarm_off" for n in func_syms):
        fail(f"helper build has alarm code: {sorted(n for n in func_syms if n.startswith('alarm_'))[:5]}")
    else:
        ok("helper build: no alarm code (alarm_off is maint.c's empty one)")
elif not alarm_funcs:
    fail(f"no {ALARM_O.relative_to(BUILD)}: build.sh did not compile app/alarm.c apart")
else:
    # (a function --gc-sections dropped, unused or inlined everywhere, is not there)
    tx = sections.get(".text", (0, 0, ""))
    a_out = sorted(n for n in alarm_funcs if n in func_syms and
                   not tx[0] <= func_syms[n] & ~1 < tx[0] + tx[1])
    if a_out:
        fail(f"alarm.o, effects.o, clockface.o or mp3src.o functions outside .text: {a_out[:5]}")
    else:
        ok(f"{len(alarm_funcs)} functions of alarm.o, effects.o, clockface.o and mp3src.o (plan 21) "
           f"in .text; {0x22E488 - (sections['.rodata'][0] + sections['.rodata'][1])} bytes left "
           f"below 0x22E488")
host_funcs = set()
for o in host_objs:
    if o.exists():
        for line in run("arm-none-eabi-nm", "--defined-only", str(o)).splitlines():
            parts = line.split()
            if len(parts) == 3 and parts[1] == "T":
                host_funcs.add(parts[2])
# plan 20 M5.2: our controller (build/own/ctrl_*.o, compiled apart by build.sh) in .ctrl and
# .ctrl_ro, CTRL_LO..CTRL_HI (right after the decoders since plan 20 M8.4's layout tidy), in both own controller builds
# (sections 15, 16); both sections empty in every other build
# since plan 20 M8.4's layout tidy right after the decoders (.far, .far_ro), or at FAR_LO in the
# helper, which has no decoders; before it, at 0x2890A8 behind BBLib2's last span
CTRL_LO = max(FAR_LO, far[0] + far[1], far_ro[0] + far_ro[1])
CTRL_HI = FAR_HI
ctl = sections.get(".ctrl", (CTRL_LO, 0, ""))
ctlr = sections.get(".ctrl_ro", (CTRL_LO, 0, ""))
if want_own:
    # every input section of the controller's objects, from the map (names alone are not
    # enough: static functions such as word or number exist in bt_host.o as well)
    ctrl_in, ctrl_out, other_in = 0, [], []
    for m in re.finditer(r"\n \.(text|rodata)(\S*)\s+0x([0-9a-f]+)\s+0x([0-9a-f]+)\s+(\S+)",
                         MAP.read_text() if MAP.exists() else ""):
        a, n, obj = int(m.group(3), 16), int(m.group(4), 16), m.group(5)
        if not n or not BASE <= a < BASE + SLOT:
            continue
        sec = ctl if m.group(1) == "text" else ctlr
        inside = sec[0] <= a and a + n <= sec[0] + sec[1]
        if re.search(r"/own/ctrl_[a-z0-9]+\.o$", obj):
            ctrl_in += 1
            if not inside:
                ctrl_out.append(f".{m.group(1)}{m.group(2)} of {obj.split('/')[-1]} at {a:#x}")
        elif inside:
            other_in.append(f"{obj.split('/')[-1]} at {a:#x}")
    ctl_end = max(ctl[0] + ctl[1], ctlr[0] + ctlr[1])
    if not ctrl_in:
        fail("own controller build: no input section of build/own/ctrl_*.o in the map "
             "(build.sh compiles the controller apart)")
    elif not ctl[1]:
        fail(".ctrl is empty: the controller is not placed")
    elif ctrl_out:
        fail(f"own controller build: controller code or constants outside .ctrl, .ctrl_ro: "
             f"{ctrl_out[:5]}")
    elif other_in:
        fail(f"other code or constants in .ctrl, .ctrl_ro: {other_in[:5]}")
    elif ctl[0] < CTRL_LO or (ctlr[1] and ctlr[0] < ctl[0] + ctl[1]) or ctl_end > CTRL_HI:
        fail(f".ctrl {ctl[0]:#x}+{ctl[1]:#x}, .ctrl_ro {ctlr[0]:#x}+{ctlr[1]:#x}: must follow each "
             f"other inside {CTRL_LO:#x}..{CTRL_HI:#x}")
    else:
        ok(f"the controller (build/own/ctrl_*.o, {ctrl_in} input sections) alone in .ctrl {ctl[0]:#x}..{ctl[0] + ctl[1]:#x} ({ctl[1]} bytes code), "
           f".ctrl_ro ..{ctlr[0] + ctlr[1]:#x} ({ctlr[1]} bytes); {CTRL_HI - ctl_end} of "
           f"{CTRL_HI - CTRL_LO} bytes left below {CTRL_HI:#x}")
elif ctl[1] or ctlr[1]:
    fail(f"not an own controller build, but .ctrl has {ctl[1]} and .ctrl_ro {ctlr[1]} bytes")
else:
    ok(".ctrl and .ctrl_ro are empty (not an own controller build)")
if not want_host:
    # plan 12 and 16: build.sh compiles four objects apart into build/bt0/
    # (alarm.o, effects.o, clockface.o, mp3src.o); since plan 21 they are in .text and .bt_host is empty
    missing_o = [o.name for o in FX_OBJS if not o.exists()]
    if missing_o:
        fail(f"BT=0 build: build/bt0/{missing_o} missing (build.sh compiles them apart)")
    others = sorted(n for n, a in func_syms.items() if bth[0] <= a & ~1 < bth[0] + bth[1])
    if others or btd[1]:
        fail(f"BT=0 build has other code in .bt_host ({others[:5]}) or .bt_host_data {btd[1]} bytes")
    stage2 = [n for n in ("hci_init", "bt_host_boot", "bt_port_run", "bt_malloc") if n in syms]
    if stage2:
        fail(f"BT=0 build has Bluetooth stage 2 code: {stage2}")
    if not (others or btd[1]) and not stage2:
        ok("BT=0: no BTstack, port or host code or data (.bt_host and .bt_host_data are empty)")
else:
    ro_end = bthr[0] + bthr[1]
    data_end = btd_lma + btd[1]
    if bth[0] != BT_HOST_AT or not bth[1]:
        fail(f".bt_host at {bth[0]:#x} ({bth[1]} bytes), expected at {BT_HOST_AT:#x}")
    elif stored_end > BT_HOST_AT:
        fail(f"stored RAM code ends at {stored_end:#x}, after .bt_host {BT_HOST_AT:#x}")
    elif not (bth[0] + bth[1] <= bthr[0] and ro_end <= btd_lma and data_end <= BT_HOST_HI):
        fail(f".bt_host {bth[0]:#x}+{bth[1]:#x}, .bt_host_ro {bthr[0]:#x}+{bthr[1]:#x}, "
             f".bt_host_data stored {btd_lma:#x}+{btd[1]:#x}: must follow each other below "
             f"{BT_HOST_HI:#x}")
    else:
        ok(f".bt_host {bth[0]:#x}..{bth[0] + bth[1]:#x} ({bth[1]} bytes code), .bt_host_ro "
           f"..{ro_end:#x} ({bthr[1]} bytes), .bt_host_data stored ..{data_end:#x} "
           f"({btd[1]} bytes); stored RAM code ends at {stored_end:#x}; "
           f"{BT_HOST_HI - data_end} bytes left below {BT_HOST_HI:#x}")
    fr_end = sections[".flashram"][0] + sections[".flashram"][1] if ".flashram" in sections else 0
    if btd[1] and not (fr_end <= btd[0] and btd[0] + btd[1] <= heap_lo):
        fail(f".bt_host_data at {btd[0]:#x}+{btd[1]:#x}: must lie after .flashram, below the heap")
    elif btd[1] and btd_lma & 3:
        fail(f".bt_host_data stored at {btd_lma:#x}: not word aligned")
    else:
        ok(f".bt_host_data runs at {btd[0]:#x}..{btd[0] + btd[1]:#x}, heap from {heap_lo:#x}")
    bb0, bb1 = syms.get("__btbss_start", (0,))[0], syms.get("__btbss_end", (0,))[0]
    if not (bss_range[0] <= bb0 <= bb1 <= bss_range[1]):
        fail(f"BTstack's .bss {bb0:#x}..{bb1:#x} not inside .bss {bss_range[0]:#x}..{bss_range[1]:#x}")
    else:
        ok(f"BTstack's .bss {bb0:#x}..{bb1:#x} ({bb1 - bb0} bytes) inside .bss (zeroed at every "
           "radio start)")
    # where every BTstack, port and host function lies
    lo, hi = bth[0], bth[0] + bth[1]
    # (flash.o's RAM wrappers are in .flashram, section 7)
    outside = sorted(n for n in host_funcs if n in func_syms and n not in FLASH_RAM_FUNCS and
                     not lo <= func_syms[n] & ~1 < hi)
    if outside:
        fail(f"BTstack, port or host functions outside .bt_host: {outside[:5]}")
    linked = ("hci_init", "hci_power_control", "l2cap_init", "sm_init", "att_server_init",
              "sdp_init", "btstack_tlv_flash_bank_init_instance", "le_device_db_tlv_configure",
              "btstack_run_loop_embedded_execute_once", "bt_host_boot", "bt_port_run")
    linked += ("ctrl_hci_cmd", "ctrl_hci_acl")   # section 16: our HCI layer (in .ctrl)
    missing = [n for n in linked if n not in func_syms]
    if missing:
        fail(f"BTstack entry points not linked (dropped?): {missing}")
    elif not outside:
        ok(f"{len([n for n in host_funcs if n in func_syms])} BTstack, port and host functions"
           f" in .bt_host, among them "
           f"{', '.join(linked[:6])}")
    # bt_host.c calls BTstack (the code is reached, not just placed)
    dis_host = run("arm-none-eabi-objdump", "-d", "--start-address=" + hex(func_syms.get("host_start", 0) & ~1),
                   "--stop-address=" + hex((func_syms.get("host_start", 0) & ~1) + syms.get("host_start", (0, 0))[1]),
                   str(ELF)) if "host_start" in func_syms else ""
    calls = sorted(set(re.findall(r"<(hci_init|l2cap_init|sm_init|sdp_init|att_server_init|"
                                  r"hci_power_control|bt_port_hci_init)>", dis_host)))
    if len(calls) < 5:
        fail(f"host_start does not call BTstack's init functions ({calls})")
    else:
        ok(f"host_start calls {', '.join(calls)}")

# --- 13. plan 11: who may write the inactive slot and the file table ------------------------
print("== plan 11: callers of the slot and file table writers (README \"Bluetooth update\")")
# Each guarded flash.c function may be called (or have its address taken)
# only from the listed functions: the Bluetooth update path for the
# inactive slot (bt/bt_upd.c's hardware functions of updstep.c), slot.c's
# table_op for the file table sector.
GUARDED = {"flash_slot_erase": {"upds_hal_erase"}, "flash_slot_write": {"upds_hal_write"},
           "flash_table_rewrite": {"table_op"},
           # plan 14: the helper's region (RELOCATE's copy, WRITE STOCK)
           "flash_maint_erase": {"upds_hal_erase", "copy_sector"},
           "flash_maint_write": {"upds_hal_write", "copy_sector"},
           # plan 15: the VOICE region (the helper's WRITE VOICE)
           "flash_voice_erase": {"upds_hal_erase"},
           "flash_voice_write": {"upds_hal_write", "commit_head"}}


code_dis = ""
for sec in (".text", ".bt_host", ".far", ".ctrl"):	# .ctrl: our controller (plan 20 M5.2)
    if sections.get(sec, (0, 0, ""))[1]:
        code_dis += run("arm-none-eabi-objdump", "-d", "-j", sec, str(ELF))
cur = "?"
callers = {g: set() for g in GUARDED}
for line in code_dis.splitlines():
    m = re.match(r"([0-9a-f]+) <(\S+)>:$", line)
    if m:
        cur = m.group(2)
        continue
    for g in GUARDED:
        a = func_syms.get(g)
        if a is None:
            continue
        if re.search(rf"\bbl?x?\S*\s+[0-9a-f]+ <{g}>", line) or \
                re.search(rf"\.word\s+0x0*({a | 1:x}|{a & ~1:x})\b", line):
            callers[g].add(base_name(cur))
for g, allowed in GUARDED.items():
    if g not in func_syms:
        ok(f"{g}: not linked (no caller in this build)")
    elif callers[g] - allowed:
        fail(f"{g} called or referenced from {sorted(callers[g] - allowed)}; only {sorted(allowed)}")
    else:
        ok(f"{g}: called only from {', '.join(sorted(callers[g])) or 'nothing'}")
# The compiled slot_switch keeps its body: step 5.3 on unit 1 found a build
# where a 20 byte read into a 16 byte buffer let GCC drop everything after
# the header check (the switch always answered "image"). The same for the
# swap by hand (plus key, SLOT SWAP), which writes a trial record too; it
# is in every build (BT=0 as well)
MUST_CALL = {"slot_switch": {"flash_table_check", "flash_trial_erase", "flash_trial_program", "table_op"},
             "swap_by_hand": {"flash_table_check", "flash_trial_erase", "flash_trial_program", "table_op"},
             # plan 12: the alarms are started, commanded and ended
             "frame_timer": {"alarm_tick"}, "cmd_handle": {"alarm_cmd"},
             # plan 14: the update link's SETUP (and the helper's table ops)
             "slot_job": {"table_op"}}
MUST_LINK = {"swap_by_hand", "frame_timer", "cmd_handle"}
if want_maint:
    # the helper: no clock app, no alarms; its copy and its table ops
    del MUST_CALL["frame_timer"], MUST_CALL["cmd_handle"]
    MUST_LINK = {"swap_by_hand", "slot_job", "copy_sector"}
    MUST_CALL["copy_sector"] = {"flash_maint_erase", "flash_maint_write"}
    MUST_CALL["slot_job"] = {"table_op", "table_dry"}
    # plan 15: the update link's writers reach the VOICE region as well
    MUST_LINK |= {"upds_hal_erase", "upds_hal_write"}
    MUST_CALL["upds_hal_erase"] = {"flash_voice_erase", "flash_maint_erase", "flash_slot_erase"}
    MUST_CALL["upds_hal_write"] = {"flash_voice_write", "flash_maint_write", "flash_slot_write"}
    # plan 15 review M1: the commit programs the VOICE header itself
    MUST_LINK.add("commit_head")
    MUST_CALL["commit_head"] = {"flash_voice_write", "flash_read"}
elif want_hci:   # section 16: the update link
    MUST_LINK.add("slot_job")
calls_of = {f: set() for f in MUST_CALL}
cur = "?"
for line in code_dis.splitlines():
    m = re.match(r"([0-9a-f]+) <(\S+)>:$", line)
    if m:
        cur = m.group(2)
        continue
    if base_name(cur) in calls_of:
        m = re.search(r"\bbl?x?\S*\s+[0-9a-f]+ <([^>+]+)>", line)
        if m:
            calls_of[base_name(cur)].add(base_name(m.group(1)))
# plan 12: alarm_off is called by the power off of clock.c (power_off, or
# on_key where it is inlined) and in a BT=1 build by the update link (a
# function of bt_upd.o, open_session or the handler it is inlined into)
off_callers = set()
cur = "?"
for line in code_dis.splitlines():
    m = re.match(r"([0-9a-f]+) <(\S+)>:$", line)
    if m:
        cur = m.group(2)
    elif re.search(r"\bbl?x?\S*\s+[0-9a-f]+ <alarm_off>", line):
        off_callers.add(cur)
upd_funcs = set()
if want_hci and (BT_OBJ_DIR / "bt_upd.o").exists():
    for line in run("arm-none-eabi-nm", "--defined-only", str(BT_OBJ_DIR / "bt_upd.o")).splitlines():
        parts = line.split()
        if len(parts) == 3 and parts[1] in "tT":
            upd_funcs.add(parts[2])
if want_maint:
    ok(f"helper build: alarm_off is maint.c's empty one (called from {', '.join(sorted(off_callers)) or 'nothing'})")
elif not off_callers & {"power_off", "on_key"} or (want_hci and not off_callers & upd_funcs):
    fail(f"alarm_off called from {sorted(off_callers)}: needs the power off (power_off or on_key)"
         + (" and the update link (bt_upd.o)" if want_hci else ""))
else:
    ok(f"alarm_off called from {', '.join(sorted(off_callers))}")
linked_base = {base_name(n) for n in func_syms}
for f, need in MUST_CALL.items():
    if f not in linked_base and f in MUST_LINK:
        fail(f"{f}: not found in this build (inlined or dropped)")
    elif f not in linked_base:
        ok(f"{f}: not linked in this build")
    elif need - calls_of[f]:
        fail(f"{f} does not call {sorted(need - calls_of[f])} (calls {sorted(calls_of[f])}): "
             "its body was dropped or changed")
    else:
        ok(f"{f} calls {', '.join(sorted(need))}")

# --- 14. plan 14: the maintenance helper --------------------------------------------------
print("== plan 14: the maintenance helper (README \"Maintenance helper\")")
MAINT_ABSENT = ("media_boot", "media_play", "media_activate", "voice_boot", "voice_play",
                "as_index_build", "as_frame_decode", "font_index", "text_render", "alarm_tick",
                "alarm_cmd", "audio_cmd", "sbc_cmd", "clock_boot", "clock_start", "face_clock",
                "mp3_src_open", "vis_stream", "vis_an_feed", "a2dp_sink_init", "avrcp_init", "avrcp_target_init",
                "avrcp_controller_init", "gap_advertisements_enable")
if want_maint:
    there = [n for n in MAINT_ABSENT if n in linked_base]
    if there:
        fail(f"helper build links what reads the asset regions or sets up audio / LE: {there}")
    else:
        ok(f"helper build: none of {len(MAINT_ABSENT)} asset, audio profile and LE advertising "
           "functions linked")
    need = [n for n in ("maint_start", "flash_asset_range", "flash_maint_set", "slot_job",
                        "upds_hal_job", "upds_hal_voice", "flash_voice_range_ok", "voicefmt_check",
                        "voice_sum32") if n not in linked_base]
    if need:
        fail(f"helper build without {need}")
    else:
        ok("helper build: maint_start, the asset read guard, the helper region, the jobs and the "
           "VOICE check linked")
else:
    there = [n for n in ("flash_maint_erase", "flash_maint_write", "flash_maint_set", "maint_start",
                         "flash_voice_erase", "flash_voice_write") if n in linked_base]
    if there:
        fail(f"not a helper build, but {there} linked")
    else:
        ok("not a helper build: no flash_maint_* or flash_voice_* writer, no maint app")
# plan 25: the phone app's update channel (its stream pause; finding 7: its sender made the last phone) is in
# normal BT=1 builds only (since plan 20 M8.4 the CTRL=own HOST=1 build)
for name in ("bt_host_update_pause", "bt_host_update_sender"):
    if want_maint and name in linked_base:
        fail(f"helper build links {name} (the app's update channel)")
    elif want_maint:
        ok(f"helper build: no app update channel ({name} not linked)")
    elif want_hci and name not in linked_base:
        fail(f"BT=1 build without {name} (the app's update channel, plan 25)")
    elif want_hci:
        ok(f"the app's update channel linked ({name}, plan 25)")

# --- 15. plan 20 M2: our own controller ------------------------------------------------------
print("== plan 20 M2: own controller (README \"Own controller (plan 20 M2)\")")
OWN_FUNCS = ("own_cmd", "ctrl_isr", "ctrl_hw_start", "ctrl_adv_setup", "ctrl_scan_setup",
             "ctrl_link_connect")
# plan 20 M8.1: the helper on our controller has no commands.c, so no OWN test commands
# (maint.c answers "@@ERR maint OWN"): own_cmd and the scanning only they start are not linked
OWN_CMD_ONLY = ("own_cmd", "ctrl_scan_setup")
if want_own:
    need_own = [n for n in OWN_FUNCS if not (want_maint and n in OWN_CMD_ONLY)]
    missing = [n for n in need_own + ["bt_peek_cmd"] if n not in linked_base]
    there = [n for n in OWN_CMD_ONLY if want_maint and n in linked_base]
    if missing:
        fail(f"own controller build without {missing}")
    elif there:
        fail(f"helper on our controller links the OWN test commands: {there}")
    else:
        ok(f"own controller build: {', '.join(need_own)} and bt_peek_cmd linked"
           + (f"; {', '.join(OWN_CMD_ONLY)} not (the helper has no OWN commands)"
              if want_maint else ""))
    if want_hci:
        # section 16 (M5.2): classic BTstack and the update link over Bluetooth on our HCI
        # layer
        CLASSIC = ("sdp_init", "rfcomm_init", "a2dp_sink_init", "avrcp_init",
                   "avrcp_controller_init", "avrcp_target_init", "gap_connectable_control",
                   "hci_set_link_key_db", "spp_create_sdp_record", "upds_hal_erase",
                   "upds_hal_write")
        if want_maint:
            # plan 20 M8.1, the helper on our controller: classic without A2DP and AVRCP
            # (section 14 requires those absent)
            CLASSIC = tuple(n for n in CLASSIC if "a2dp" not in n and "avrcp" not in n)
        missing = [n for n in CLASSIC if n not in linked_base]
        if missing:
            fail(f"CTRL=own HOST=1 build without classic Bluetooth or the update link: {missing}")
        else:
            ok(f"CTRL=own HOST=1: classic BTstack and the update link linked "
               f"({', '.join(CLASSIC)})")
        # reached: host_start and gap_setup set classic up (A2DP, AVRCP, the update link; the
        # helper: the update link, and neither A2DP nor AVRCP)
        reach = set()
        for f in ("host_start", "gap_setup"):
            if f in func_syms:
                d = run("arm-none-eabi-objdump", "-d", "--start-address=" + hex(func_syms[f] & ~1),
                        "--stop-address=" + hex((func_syms[f] & ~1) + syms.get(f, (0, 0))[1]),
                        str(ELF))
                reach |= set(re.findall(r"<(sdp_init|hci_set_link_key_db|gap_connectable_control|"
                                        r"[a-z_0-9]*a2dp[a-z_0-9]*|[a-z_0-9]*avrcp[a-z_0-9]*|"
                                        r"bt_upd_[a-z_]+)>", d))
        need = {"sdp_init", "hci_set_link_key_db", "gap_connectable_control"}
        audio = sorted(n for n in reach if "a2dp" in n or "avrcp" in n)
        if want_maint and audio:
            fail(f"helper on our controller: host_start, gap_setup reach A2DP or AVRCP: {audio}")
        elif need - reach or not any(n.startswith("bt_upd_") for n in reach) or \
                (not want_maint and (not any("a2dp" in n for n in reach) or
                                     not any("avrcp" in n for n in reach))):
            fail(f"classic set up not reached from host_start, gap_setup: {sorted(reach)}")
        else:
            ok(f"host_start and gap_setup reach {', '.join(sorted(reach))}")
        dis_tr =run("arm-none-eabi-objdump", "-d", "--start-address=" + hex(func_syms.get("tr_send", 0) & ~1),
                     "--stop-address=" + hex((func_syms.get("tr_send", 0) & ~1) + syms.get("tr_send", (0, 0))[1]),
                     str(ELF)) if "tr_send" in func_syms else ""
        reach = sorted(set(re.findall(r"<(ctrl_hci_cmd|ctrl_hci_acl)>", dis_tr)))
        if reach != ["ctrl_hci_acl", "ctrl_hci_cmd"]:
            fail(f"the port's transport (tr_send) does not call our HCI layer: {reach}")
        else:
            ok("the port's transport (tr_send) calls ctrl_hci_cmd and ctrl_hci_acl")
    elif "ctrl_hci_cmd" in linked_base:
        fail("CTRL=own build without HOST=1 links the HCI layer")
else:
    there = [n for n in OWN_FUNCS if n in linked_base]
    if there:
        fail(f"not an own controller build, but {there} linked")
    elif "bt_peek_cmd" in linked_base:
        fail("BT=0 build links bt_peek_cmd")
    else:
        ok("not an own controller build (BT=0): none of the controller linked; BT PEEK not linked")

# --- 15b. the clean room search (every build) ----------------------------------------------
print("== clean room: no BBLib2 bytes in the image (analysis/bt/bb-spans.txt)")
golden = GOLDEN.read_bytes() if GOLDEN.exists() else None
if golden is None:
    fail(f"no stock flash dump ({GOLDEN}; set TIMEBOX_DUMP or keep exactly one dumps/timebox-*-golden.bin): "
         f"cannot look for the BBLib2 bytes in the image")
else:
    WIN, DIVERSE = 24, 8
    img_windows = {img[i:i + WIN] for i in range(len(img) - WIN + 1)}
    n_win = n_skip = n_public = 0
    hits = []
    # Plan 20 M5.2 (the user's decision, 2026-11-16): two public tables of unmodified
    # BTstack hold the same standard numbers as BBLib2's data window: RFCOMM's FCS table
    # (3GPP TS 27.010: CRC-8 x^8 + x^2 + x + 1, reflected) and A2DP's AAC sampling
    # frequencies. A window is let pass only if every place it occurs in the image lies
    # in one of them, and only if their bytes equal those definitions, recomputed here.
    crc8 = []
    for i in range(256):
        c = i
        for _ in range(8):
            c = (c >> 1) ^ 0xE0 if c & 1 else c >> 1
        crc8.append(c)
    public_defs = {"crc8table": bytes(crc8),
                   "aac_sampling_frequency_table": struct.pack(
                       "<12I", 96000, 88200, 64000, 48000, 44100, 32000, 24000, 22050,
                       16000, 12000, 11025, 8000)}
    public = []
    for name, want in public_defs.items():
        if name not in syms:
            continue
        a, n, _ = syms[name]
        if img[a - BASE:a - BASE + n] == want:
            public.append((a - BASE, a - BASE + n))
        else:
            fail(f"{name} at {a:#x} is not the public table of its definition")
    # Plan 20 M5.3 (the user's decision): the controller's crypto constants are the same
    # standard numbers as BBLib2's: SHA-256's round constants K and initial hash value
    # H(0) (FIPS 180-4 4.2.2, 5.3.3: the first 32 bits of the fractional parts of the cube
    # roots of the first 64 primes and of the square roots of the first 8, exact integer
    # roots here), SAFER+'s e and l (Core spec Vol 2 Part H 6.2.2: 45^i mod 257 mod 256
    # and its inverse), and micro-ecc's P-192 parameters p, n, G, b (curve_secp192r1:
    # after its header of num_words 6, num_bytes 24, num_n_bits 192, five numbers of 24
    # bytes as 32 bit words, least significant first; its function pointers after them
    # are not let pass). Each is let pass only if its bytes equal the definition; a window
    # then only if every place it occurs lies wholly inside them (adjacent ones joined),
    # not merely touching them as above.
    def primes(k):
        out, q = [], 2
        while len(out) < k:
            if all(q % r for r in out):
                out.append(q)
            q += 1
        return out

    def icbrt(x):
        lo, hi = 0, 1 << (x.bit_length() // 3 + 1)
        while lo < hi:
            m = (lo + hi + 1) // 2
            lo, hi = (m, hi) if m ** 3 <= x else (lo, m - 1)
        return lo
    pr = primes(64)
    sha_k = [icbrt(q << 96) & 0xFFFFFFFF for q in pr]
    sha_h0 = [math.isqrt(q << 64) & 0xFFFFFFFF for q in pr[:8]]
    safer_e = bytes(pow(45, i, 257) % 256 for i in range(256))
    safer_l = bytearray(256)
    for i, v in enumerate(safer_e):
        safer_l[v] = i
    # FIPS 186-4 appendix D.1.2.1, curve P-192 (y^2 = x^3 - 3x + b mod p): p = 2^192 -
    # 2^64 - 1; n, b, Gx, Gy as printed there
    p192_p = 2 ** 192 - 2 ** 64 - 1
    p192_n = 6277101735386680763835789423176059013767194773182842284081
    p192_b = 0x64210519E59C80E70FA7E9AB72243049FEB8DEECC146B9B1
    p192_g = (0x188DA80EB03090F67CBF20EB43A18800F4FF0AFD82FF1012,
              0x07192B95FFC8DA78631011ED6B24CDD573F977A11E794811)

    def ec_add(s, t):
        if s is None or t is None:
            return t if s is None else s
        (x1, y1), (x2, y2) = s, t
        if x1 == x2 and (y1 + y2) % p192_p == 0:
            return None
        if x1 == x2:
            lam = (3 * x1 * x1 - 3) * pow(2 * y1, -1, p192_p) % p192_p
        else:
            lam = (y2 - y1) * pow(x2 - x1, -1, p192_p) % p192_p
        x3 = (lam * lam - x1 - x2) % p192_p
        return x3, (lam * (x1 - x3) - y1) % p192_p

    def ec_mul(k, pt):
        r = None
        for bit in bin(k)[2:]:
            r = ec_add(r, r)
            if bit == "1":
                r = ec_add(r, pt)
        return r

    def probably_prime(v):
        d, s = v - 1, 0
        while d % 2 == 0:
            d, s = d // 2, s + 1
        for a in pr[:20]:
            x = pow(a, d, v)
            if x in (1, v - 1):
                continue
            for _ in range(s - 1):
                x = x * x % v
                if x == v - 1:
                    break
            else:
                return False
        return True
    gx, gy = p192_g
    if (gy * gy - gx ** 3 + 3 * gx - p192_b) % p192_p or ec_mul(p192_n, p192_g) is not None or \
            not probably_prime(p192_n) or not probably_prime(p192_p):
        fail("check.py's P-192 parameters fail their own checks (G on the curve, n G, primes)")
    le24 = lambda v: v.to_bytes(24, "little")  # noqa: E731
    verified_defs = {"cr_sha_k": (0, struct.pack("<64I", *sha_k)),
                     "cr_sha_h0": (0, struct.pack("<8I", *sha_h0)),
                     "cr_exp": (0, safer_e), "cr_log": (0, bytes(safer_l)),
                     "curve_secp192r1": (4, le24(p192_p) + le24(p192_n) + le24(gx) + le24(gy) +
                                         le24(p192_b))}
    verified = []
    for name, (off, want) in verified_defs.items():
        if name not in syms:
            continue
        a, n, _ = syms[name]
        head = img[a - BASE:a - BASE + off]
        if name == "curve_secp192r1" and head != bytes([6, 24, 192, 0]):
            fail(f"{name} at {a:#x}: header {head.hex()} is not micro-ecc's P-192 layout")
        elif n < off + len(want) or img[a - BASE + off:a - BASE + off + len(want)] != want:
            fail(f"{name} at {a:#x} is not the constant of its definition")
        else:
            verified.append((a - BASE + off, a - BASE + off + len(want)))
            ok(f"{name} at {a + off:#x} ({len(want)} bytes) equals its definition")
    joined = []
    for lo, hi in sorted(verified):
        if joined and lo <= joined[-1][1]:
            joined[-1] = (joined[-1][0], max(joined[-1][1], hi))
        else:
            joined.append((lo, hi))

    def only_public(w):
        if not public and not joined:
            return False
        i = img.find(w)
        while i >= 0:
            if not any(lo < i + WIN and i < hi for lo, hi in public) and \
                    not any(lo <= i and i + WIN <= hi for lo, hi in joined):
                return False
            i = img.find(w, i + 1)
        return True
    for kind, st, en, digest, what in bt_entries:
        data = golden[GOLDEN_PROG + st - BASE:GOLDEN_PROG + en - BASE]
        if hashlib.sha256(data).hexdigest() != digest:
            fail(f"dump bytes {st:#x}..{en:#x} do not have the manifest SHA-256")
            continue
        if kind == "thunk":
            n_win += 1
            if img.find(data) >= 0:
                hits.append((st, img.find(data)))
            continue
        for o in range(len(data) - WIN + 1):
            w = data[o:o + WIN]
            if len(set(w)) < DIVERSE:
                n_skip += 1
                continue
            n_win += 1
            if w in img_windows:
                if only_public(w):
                    n_public += 1
                    continue
                hits.append((st + o, img.find(w)))
    if n_public:
        ok(f"{n_public} windows of the BBLib2 ranges occur only in BTstack's public tables "
           "(RFCOMM's CRC-8 table, A2DP's AAC sampling frequencies) or in the controller's "
           f"crypto constants ({len(verified)} of SHA-256's K and H(0), SAFER+'s e and l, "
           "micro-ecc's P-192 parameters), whose bytes equal their definitions")
    if hits:
        for at, where in hits[:5]:
            fail(f"BBLib2 bytes of {at:#x} (dump) found in the image at {BASE + where:#x}")
        fail(f"{len(hits)} windows of the BBLib2 ranges found in the image")
    else:
        ok(f"no BBLib2 bytes in the image: {n_win} windows of {WIN} bytes (and the thunks) of "
           f"{len(bt_entries)} ranges looked for at every offset, {n_skip} low variety "
           "windows skipped")

print()
if errors:
    print(f"{len(errors)} check(s) FAILED")
    sys.exit(1)
print("all firmware checks passed")
