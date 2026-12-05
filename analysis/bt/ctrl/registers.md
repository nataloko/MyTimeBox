> Part of the project's research notes. Links to other notes (`m0-*.md`, `functions.tsv`, the plan documents) point to files that are not in this public repository.

# Bluetooth baseband: how the hardware works, and its register map

Plan 20 (`../20-own-controller-plan.md`), milestone M0 "know the hardware", first pass, 2026-11-15. Everything here comes from BBLib2's decompiled code (Ghidra export with the ISR added, `tools/bt-regscan.py`) and the stage 1 probe; nothing was measured for this note. Clean room: the notes describe the hardware, never the vendor's code.

This file is the entry point. The detail, with evidence for every line (`function address:decomp line`), is in four notes:

| Note | Covers |
|---|---|
| `m0-control.md` | 0x4F0000..0x4F04FF: ring control, RamBase, interrupt enables and status, TX and RX buffer flags; the interrupt table; bring up and shut down order |
| `m0-timing.md` | 0x4F0800..0x4F0FFF: clocks, command register, timing and mode block, LE registers, AFH, RF timing, AES engine, voice descriptors; hardware versus software split |
| `m0-ebram.md` | the shared RAM 0x4F1000..0x4F1BFF: layout, descriptors, transmit and receive paths, LE area, classic sync words |
| `m0-function-map.md`, `functions.tsv` | the 737 BBLib2 functions in 13 groups; ISR, HCI, LMP and LL control dispatch tables; supported HCI commands |

`regaccess.tsv` (made by `tools/bt-regscan.py`, not committed) lists every register access found: 942 accesses at 259 addresses in 173 functions. The RF register file 0x4F2000..0x4F23FF is in `../../deepdive/06-bt.md` section 3.

Marks: FACT = shown by the code or a hardware result; *(inferred)* = a reading to be tested in M1.

## 1. The picture in one page

**Three areas.** Registers at 0x4F0000..0x4F0FFF (mostly 16 bit, some bytes, a few 32 bit), a 3 KiB RAM shared with the radio at 0x4F1000..0x4F1BFF ("EBRAM": small records the hardware reads and writes), and the RF and analog registers at 0x4F2000..0x4F23FF. The peripheral space is uncached. Reading the baseband while its clock is gated hangs the bus (notes 3.6.8); **reading RF register 0x4F2060 hangs the bus whenever no link is up** (unit 1, 2026-11-15, `m1-emulator.md` section 10; 0x4F2000..0x4F205F answered in every state tried), so our own code must not read the upper RF registers while the radio idles.

**The radio runs a script.** Software plans the air time slot by slot into a **ring of 40 four byte entries** in EBRAM at 0x4F1100. Each entry says what to do in that slot (an activity kind in the low nibble and bit 7; in the second halfword the data slot in bits 0..2, an LE flag in bit 13 and the piconet or LE link in bits 14..15: corrected 2026-11-16, `m5-ring.md`) *(inferred for the meaning)*. Ring control is in bytes at 0x4F0000: base offset, size (+3), software write index (+4), hardware read index (+5), and a lock byte (+6) held while software edits. The hardware walks the ring with the slot clock; there is no "transmit at time T" register for classic links. Software keeps up to 20 entries planned ahead and refills on an interrupt. FACT for the ring layout and its control bytes; the entry codes are open (M1).

**Data is zero copy.** Payload bytes stay in ordinary heap buffers. EBRAM holds descriptors with **16 bit offsets from RamBase** (register 0x4F0010, 32 bit): every buffer the radio touches must sit in one 64 KiB window above RamBase, or BBLib2 refuses it (error 0x5100). Transmit: an 8 byte record (packet type, LLID and flow flags, buffer offset, length) at 0x4F11A0 + 0x10 k, two buffers per link, handed over by clearing that buffer's flag in 0x4F0200 + 8 k; a length that reads 0 afterwards means sent and acknowledged *(inferred)*. Receive: a 12 byte descriptor at 0x4F1220 + 0xC k that software arms with a buffer and the hardware fills with length, packet type and a status word (LLID, the peer's flow bit, payload length).

**Two index spaces** (link object fields, `m0-ebram.md` 2.1):

| Index | Link field | Values | Selects |
|---|---|---|---|
| air slot P | +0x98 | classic piconets 0..2, LE connections 3..6 | clock entries 0x4F0800 + 0x20 P, AFH 0x4F0B00 + 0x10 P, LE records 0x4F0A80 + 0x10 (P minus 3), enables 0x4F010E + 2 P, piconet events 0x4F0128 + 2 P, sync word entry 0x4F12CC + 0xC P, LE access address and CRC init tables |
| data slot k | +0x99 | 1..7 (0 for scan traffic) | link mask bit k of 0x4F0014, enables and status 0x4F0100 / 0x4F0140 + 2 k, TX flags 0x4F0200 + 8 k, RX flags 0x4F0400 + 4 k, EBRAM TX and RX descriptors, link counters 0x4F1308, crypto contexts 0x4F13B8 |

**One interrupt line** (IRQ 9). Enable masks at 0x4F0100..0x4F013B mirror the status registers at 0x4F0140..0x4F017B at the same offsets plus 0x40. Most handlers acknowledge by clearing their enable bit; the four LE connection status words and the LE advertising and scanning status are written back with the value read. A sequencer end or error (0x4F0178 bit 0) is served alone, before everything else. About 35 handlers: per link receive, transmit done, anchor and timeout; six one shot timers; ring refill; page, inquiry, FHS and role switch events; LE advertising, scan, connect and connection events; voice frames. Table: `m0-control.md` section 2.

**What the hardware does** (FACT where marked, else *(inferred)*): access code correlation; packet and payload headers from the descriptor's type, LLID and flow bits; acknowledgement and sequence bits (FACT that software never writes them); CRC, HEC, FEC and whitening; classic frequency hopping (no hop code exists in BBLib2); switching to a new AFH map at the instant; per packet encryption, E0 and AES-CCM, from per link contexts (key, IV, counters) in EBRAM 0x4F13B8; a 128 bit **AES block engine** (0x4F0D02 with data at EBRAM 0x4F1780; AES-128 is FACT from the stage 1 probe); the LE filter accept list (16 entries); the scan backoff countdown; six timers; the clocks.

**What software does** (FACT): the slot plan; computing classic sync words from the LAP (BCH code, stored at EBRAM 0x4F1280); LE access address and CRC init; LE channel selection (the 37 channel arithmetic); all timing maths (anchors, window widening, sleep); AFH maps and the 79 entry remap tables (EBRAM 0x4F14F8.., three blocks); the whole link manager and LE link layer; SAFER+ (E1, E21, E22, E3), P-192 and SHA-256 for pairing.

**Bring up has two stages** (`m0-control.md` section 5). `bblib_init` only gates the clock on, pulses reset, clears and maps EBRAM (pointer registers) and writes RamBase. The full start runs at the **first HCI_Reset**: all enables off, ISR installed, link mask, ring initialised, timing block constants, our sync word and the inquiry (GIAC) sync word, the RF register list and ADPLL calibration, RF timing constants, the LE advertising access address. Shut down clears the enables, removes the ISR, pulses reset and gates the clock; it does not power down the RF.

## 2. Block map

| Address | Width | Index | What | Confidence | Detail |
|---|---|---|---|---|---|
| 0x4F0000 | h | | EBRAM offset of the slot ring (0x100) | FACT | control 1.1 |
| 0x4F0002..0x4F0006 | b | | ring lead count, size (0x28), write index, read index, lock | FACT layout, inferred meanings of +2, +3 | control 1.2 |
| 0x4F0008 | | | never accessed by BBLib2 (pointer stored only) | FACT | control 0 |
| 0x4F0010 | w | | RamBase: base of the 64 KiB window for descriptor offsets | FACT (trace string) | control 1.3, ebram 1.1 |
| 0x4F0014 | h | bit k | active data slot mask | FACT pattern, inferred meaning | control 1.3 |
| 0x4F0100..0x4F013B | h | k, P, timer | interrupt enables | FACT pairing | control 1.4, 3 |
| 0x4F0140..0x4F017B | h | k, P | interrupt status | FACT reads, inferred clearing | control 1.6, 2 |
| 0x4F0200 + 8 k | h x 4 | k | TX buffer 0 and 1 state (1 free, 0 handed over), command, next buffer | FACT writes, inferred directions | control 1.7, ebram 3.2 |
| 0x4F0280, 0x4F0288, 0x4F028A | | | never accessed | FACT | control 0 |
| 0x4F0290 | h | | EBRAM offset of the TX descriptors (0x1A0) | FACT | control 1.1 |
| 0x4F0400 + 4 k | h x 2 | k | RX buffer flags | FACT writes, direction open | control 1.8 |
| 0x4F0438, 0x4F044A | | | never accessed | FACT | control 0 |
| 0x4F044C | h | | EBRAM offset of the RX descriptors (0x220) | FACT | control 1.1 |
| 0x4F0800 + 0x20 P | mixed | P 0..2 | per piconet clock entry: mode, flags, clock (+8, 26 bits; entry 0 is the native clock), fine counter (+0xE, 0..4999), clock offset (+0x14), LT_ADDR (+0x1C) | FACT fields, inferred meanings | timing 1.1 |
| 0x4F0880, 0x4F0882 | h | timer 0, 1 | timer compare, counts down | FACT write, inferred count down | control 1.9 |
| 0x4F0884..0x4F089F | h, b | | TX power code, two device state slots, per slot power | inferred | timing 1.2 |
| 0x4F08A0 | h | | command register (opcode in the top bits: per piconet sync, per link setup, start, slot timer, clock advance); at most one write per clock tick | FACT values, inferred meanings | timing 1.3 |
| 0x4F08B0..0x4F091B | h | | timing and mode block: sleep control, clock request lead, radio clock enable, link delay 43, EBRAM offsets of the sync words, timers, link counters, scan mode bits, page scan type | mixed | timing 1.3 |
| 0x4F0A00..0x4F0A0E | b | | LE advertising and scan: TX header bytes, PDU type, scan response length, scan config, backoff counter, RX header bytes, event done bits | FACT writes, inferred bits | timing 1.4 |
| 0x4F0A20, 0x4F0A22 | h | | parameters set at reset (0x280, 0x200 or 0x204) | FACT values | timing 1.4 |
| 0x4F0A2A | h | | RSSI of the last received advertising packet | inferred | timing 1.4 |
| 0x4F0A2C, 0x4F0A2E | h | | accept list count and address type bits | FACT | timing 1.4, ebram 2.7 |
| 0x4F0A30, 0x4F0A32, 0x4F0A34 | h | | EBRAM offsets of the LE area, accept list, CRC init table | FACT | control 1.1 |
| 0x4F0A40, 0x4F0A48 | h, w | | fine counter and clock captured at an LE event | FACT reads, units open | timing 1.4, 2 |
| 0x4F0A44 | h | | radio lead time 0x78 (120, microseconds inferred) | FACT value | timing 1.4 |
| 0x4F0A60 | h | | select the LE link for the next event (P minus 3, bit 6) | FACT writes | timing 1.4 |
| 0x4F0A80 + 0x10 (P minus 3) | h | LE P | LE link record: enable, TX power, 150 us spacing, window widening, counters | mixed | timing 1.5 |
| 0x4F0AF0, 0x4F0AF8 | | | pointers stored, never used | FACT | timing 1.10 |
| 0x4F0B00 + 0x10 P | h, w | P 0..2 | AFH control: active set, two map sets, instant | FACT layout (vendor trace) | timing 1.6 |
| 0x4F0C00 | h | | RF front end timing constants (TxOnStart and others), written once | FACT values | timing 1.7 |
| 0x4F0D00 | h | | EBRAM offset of the crypto contexts plus two enable bits | FACT | timing 1.8 |
| 0x4F0D02 | h | | AES engine: start bit 12, busy 13, done 14, OK 15 (also holds the data offset) | FACT | timing 1.8, 5 |
| 0x4F0E00, 0x4F0E80 + 0x20 S | h | voice S | SCO and eSCO TX and RX descriptors | FACT writes, inferred fields | timing 1.9 |
| 0x4F0F88, 0x4F1C00 | | | not registers (trace arithmetic, end of EBRAM) | FACT | timing 1.10 |

EBRAM (`m0-ebram.md` section 2):

| Address | Size | What |
|---|---|---|
| 0x4F1000 | 0x100 | LE area: advertising access address (D6 BE 89 8E), a second fixed word 29 41 76 71 (role open), per connection access addresses, own and peer addresses, advertising and scan response data (sent and received), CONNECT_REQ data (sent and received) |
| 0x4F1100 | 0xA0 | slot ring, 40 x 4 |
| 0x4F11A0 | 0x80 | TX descriptors, 8 data slots x 2 buffers x 8 bytes |
| 0x4F1220 | 0x60 | RX descriptors, 8 x 12 |
| 0x4F1280 | 0x7C | classic sync word entries (12 bytes: sync word, UAP, NAP): own, inquiry, paged device, received FHS, one per piconet; class of device |
| 0x4F1300 | 8 | compare registers of timers 2..5 (counted down by the hardware, inferred) |
| 0x4F1308 | 0x60 | per data slot counters (silence count and limit) |
| 0x4F1368 | 0x50 | registered with the hardware, never touched by software |
| 0x4F13B8 | 0x140 | crypto contexts, 8 x 0x28: control, 16 byte key, IV, TX and RX packet counters |
| 0x4F14F8, 0x4F15AC, 0x4F1660 | 3 x 0xB4 | AFH sets per piconet: two x (10 byte map + 79 byte remap table) |
| 0x4F1714 | 0xC | LE CRC init per connection |
| 0x4F1720 | 0x60 | accept list, 16 x 6 |
| 0x4F1780 | 0x20 | AES engine data |
| 0x4F17A0, 0x4F19A0 | 0x200, 0x78 | voice engine areas, never touched by software |
| 0x4F1A18..0x4F1BFF | 0x1E8 | free |

## 3. Resolutions between the four notes (review, 2026-11-15)

* **Timer compare registers**: `m0-control.md` is right, timers 0 and 1 count at 0x4F0880 and 0x4F0882, timers 2..5 at EBRAM 0x4F1300 (`0x28749c`). `m0-timing.md` 1.2 said 0x4F0880 had no access; corrected there.
* **Sync words**: computed in software (`m0-ebram.md` 6, BCH code with the standard overlay). `m0-timing.md` 4 had "unknown, probably hardware"; corrected there.
* **AES**: AES-128 is a FACT (stage 1 probe: LE Encrypt with zero key and data returned the AES zero vector). Which 16 byte input is the key is still open, because zeros cannot tell.
* **The 0x4F0800 index**: the control note calls it the piconet index, the timing note the link's +0x98 byte; they are the same thing (air slot P, classic 0..2).
* **The clock unit**: not settled, section 4.

## 4. The clock unit is not settled

**Settled (2026-11-15, unit 1): 1.25 ms per count, FACT.** `tbx.py bt peek 4F0808 4 --word --repeat 3 --interval 5` read 0x2872, 0x3832, 0x47F1 five seconds apart: 800 counts per second. So 0x4F0808 holds Bluetooth clock bits 27..2, and the fine counter spans one count. Earlier evidence, kept for the record:

**Update (M1, 2026-11-15): almost settled for 1.25 ms.** The emulator (`m1-emulator.md` 6.1) runs BBLib2's HCI Reset in 320 ms of emulated time at 1.25 ms per count and in 170 ms at 625 us; the unit measured 321 ms for that same pass (`../06-stage1-plan.md`). The pass is made of clock tick waits, so it scales with the unit. Two more hints agree (the advertising interval is stored halved; the interrupt rate). The live read with `tbx.py bt peek 4F0808 4 --word --repeat 3 --interval 5` (about 800 counts per second expected) closes it. The original discussion follows.

0x4F0808 is a 26 bit counter (every read masks 0x3FFFFFF). Each clock entry also has a fine counter (+0xE) that runs 0..4999 at 4 counts per microsecond, so it spans 1250 us.

* Reading A, **625 us per count** (`m0-timing.md` 2): conversions to the Bluetooth clock multiply by 2; LMP instants are shifted right by 1 before they are compared with it; LE scan windows (HCI unit 0.625 ms) are added to it unchanged (not seen directly); timeouts of 2000 and 8000 counts would be 1.25 s and 5 s.
* Reading B, **1.25 ms per count**, that is Bluetooth clock bits 27..2: 26 bits is exactly that width; the fine counter spans exactly one count; the Core spec gives LMP instants in slots (clock bits 27..1), so "instant shifted right by 1" lands in 1.25 ms units, and "times 2" turns the counter into slots. Reading A needs BBLib2 to keep instants in half slots, which is possible but not shown.

The LE capture register 0x4F0A48 is shifted right by 2 to give the 1.25 ms event count, which fits a 312.5 us unit for that register, so it may count differently from 0x4F0808.

**Cheapest test**, read only, a few minutes on unit 1 with the radio on (`bt init` and `bt cmd reset` of stage 1, or a normal BT build): two `tbx.py btdump` reads of `bb_clock` a known time apart. About 1600 counts per second means A, 800 means B. This settles how every timing value in the notes is read.

## 5. Corrections to older notes

* `../../deepdive/06-bt.md` section 3: "0x4F0010 gets bits 0..7 set at init" is 0x4F0014; 0x4F0010 is RamBase. "0x4F0400 holds config bytes": they are per data slot RX buffer flags. The candidate crypto blocks 0x4F0C00 and 0x4F0E00 are RF timing and voice descriptors.
* `../01-controller.md` 2.8 step 6: the RF register list and ADPLL calibration run at the first HCI_Reset (link manager reset, `bb_module_reset(1, 0)`), not inside `bblib_init`. Confirmed on the unit: our firmware logs `bt: bblib_init ok in 22 ms, cb7 1 cb8 1 cb9 0 malloc peak 18696` (for example `~/divoom/reads/bt2-first-boot.log`), so the ISR callback cb9 is not called during `bblib_init`; and the whole init takes 22 ms, too short for the RF list with its 100 tick waits.
* `../01-controller.md` 2.1: the closure is **737** functions, not 729. Eight more (898 bytes) are called from the HCI handler 0x2486E0 through calls Ghidra lost. All eight lie inside the copied spans of `firmware/bt/bb-spans.txt`, so stage 0 builds are not affected.

## 6. What this means for our own controller

* The hardware does the per packet work (bits, acknowledgements, CRC, whitening, encryption). Our controller is mostly a **scheduler that writes the slot ring**, plus descriptor and buffer management, plus the link manager and LE link layer. That is the shape plan 20 M4 and M5 assumed.
* All radio buffers must come from one pool inside a 64 KiB window; its base goes into 0x4F0010.
* Classic sync words, LE access addresses and CRC init, LE channel selection and AFH remap tables are ours to compute (all from the Core spec).
* Pairing crypto is ours too: P-192 and SHA-256 for Secure Simple Pairing (open libraries exist), SAFER+ for legacy keys and E3. BBLib2 holds P-192 constants only (`../01-controller.md` 2.10) and its LE Generate DH Key handler calls the P-192 code, so LE Secure Connections pairing is probably not offered by the stock controller either *(inferred)*.
* The biggest unknown for M2 (our first advertisement) is the **slot ring entry format**: which kind codes mean "advertise on channel 37/38/39", where the channel goes, and how an LE event is started. That is what M1 (watching BBLib2 work) must answer first.

## 7. Open questions, ranked

Merged from the four notes (their own tables have more). Cost: R = read only on unit 1, E = emulator run (M1), A = air capture.

| # | Question | Why it matters | How to settle | Cost |
|---|---|---|---|---|
| 1 | Clock unit of 0x4F0808 (and 0x4F0A48) | every time value | section 4 | R, minutes |
| 2 | Slot ring entry format (kind codes, link field, channel) | M2 cannot start without it | trace ring writes during LE advertising enable, inquiry scan and a connection | E, or R with a ring dump command |
| 3 | Which AES input is the key | LE encryption | HCI LE Encrypt with a FIPS-197 vector (`tbx.py bt cmd`, stage 1) | R, minutes |
| 4 | Are status registers latched or level, and how is 0x4F0178 cleared | our ISR design | log status and enable around a handler | E or R |
| 5 | Direction of the TX and RX buffer flags (0x4F0200, 0x4F0400) | data path | log the flags as a packet goes out and comes in | E or R |
| 6 | Which status bits mean CRC, HEC or MIC errors | error handling, statistics | forced errors | A |
| 7 | Where the hardware gets the LE channel and hop increment for a connection | M4 | trace writes during a connection setup (`0x245ae6`, `0x2853ac`) | E |
| 8 | Units of the RF timing constants (0x4F08C8, 0x4F0C12, 0x4F0C1A) | M2 only if we change them; we copy them as data | not needed while copied | |
| 9 | Roles of 0x4F1004 (29 41 76 71), 0x4F1368, the voice areas, 0x4F011E | completeness | EBRAM and register dumps at idle, advertising, connected | R with a dump command |
| 10 | Classic hopping really in hardware | M5 | sniffer or SDR during a page | A |

**After M1 (2026-11-15, `m1-emulator.md`)**: #1 settled on the unit, 1.25 ms (section 4); #2 answered for LE advertising and **confirmed on unit 1** (same entries, same padding): per event four consecutive ring entries, a lead `2801` then kind 0x82 with the channel number (37, 38, 39) in bits 8..14 of the first halfword and the data slot in bits 13..15 of the second; header, AdvA, data and access address are set once at enable (classic scan entries partly decoded, `m1-emulator.md` 5.3); #3 BBLib2 places the plaintext at 0x4F1780 and the key at 0x4F1790, the hardware's own order is still open; #4, #5 (RX side), #7 need air events, which the emulator does not model.

Questions 2, 4, 5 and 9 all want the same tool: **a read only dump of EBRAM and the baseband registers on the running unit** (the existing `btdump` reads 6 registers only). Adding a `bt peek <addr> <len>` command to our firmware, limited to 0x4F0000..0x4F23FF and refused while the radio clock is off, would serve M1 on hardware alongside the emulator.
