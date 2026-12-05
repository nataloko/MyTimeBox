/*
 * timebox.ld: the firmware linked as a replacement PROG file.
 *
 * The flash window shows the active program file at CPU 0x200000 (XIP
 * window register 0x440008 = flash offset of the file named PROG). The
 * PROG and PROG1 slots reserve 0xDF000 bytes each; BOARD / BOAR1 follow
 * directly. Code must sit at the fixed addresses stage 1 jumps to (see
 * fixed.c and cpu.S); each fixed section is placed at the address in its
 * name and ld refuses overlapping sections, so a fixed function that grows
 * into the next one breaks the link. Gaps are filled with 0xFF by objcopy
 * (build.sh), so unwritten flash stays erased.
 *
 * RAM: 0x805000..0x81D000 is free once the vendor heap is not used
 * (00-overview.md 3.2): the updater's RAM code and data (.ramcode,
 * .ramdata) first, then .bss, the flash access layer's RAM code
 * (.flashram), the clock step's RAM code (.clockram, platform/cpuclk.c),
 * the heap (heap.c) from there to 0x81D000. Never
 * 0x800000..0x803F30 (stage 1 image, data, bss; the only writes there
 * are the four words of the IRQ redirect, irq.c, and the erase path
 * thunk literal 0x8011C4, updater.c),
 * 0x804000..0x805000 (stage 1 flash helpers 0x80447C.. still referenced)
 * or 0x81D000.. (stacks, L2 buffers, page tables).
 *
 * Until plan 20 M8.4 the BT=1 build carried the vendor controller BBLib2:
 * the ranges of firmware/bt/bb-spans.txt (now analysis/bt/bb-spans.txt) at their
 * vendor addresses in sections .bb_<address>. BBLib2 left the tree then,
 * and the layout tidy (plan 20 M8.4 step 7) let our code into its old
 * ranges: the third code area (.far, then .ctrl) runs from 0x26EF78 to
 * the stock hook at 0x29B8B8, and .bt_host may fill the slot. .text and
 * .rodata end below 0x22E488, the fixed sections (the stock contract) and
 * the stored RAM code lie in the holes, and ld refuses overlapping
 * sections. Free since then and unused: 0x23E7D2+..0x26EE24 (BBLib2's
 * spans at 0x240294, 0x242AF4, 0x25D7E0 and 0x2695BC; check the fixed
 * hooks before placing code there).
 *
 * Bluetooth stage 2 (BT=1, README "Bluetooth stage 2"): the code and
 * constants of BTstack (build/own/btstack/*.o), bt/bt_port.o and bt/bt_host.o
 * (with the GATT table), since plan 11 also bt_upd.o, updstep.o (the
 * update link), slottab.o, slot.o and flash.o (the slots and the flash
 * access layer; ordinary .text in BT=0 builds, where build.sh does not
 * compile them apart into build/own/; flash.o's RAM wrappers stay in
 * .flashram) go to .bt_host and .bt_host_ro at 0x29D000, in
 * the empty flash between the stored RAM code (which ends near 0x29C688
 * and moves with the length of the build id in .ramdata; 0x29D000 leaves
 * it 2.4 KB of room) and the end of the slot 0x2DF000 (BBLib2's data
 * window at 0x2C4A00 was the limit until plan 20 M8.4); BTstack's few initialised variables to .bt_host_data (RAM
 * after .flashram, stored after .bt_host_ro, copied by
 * platform_early_init and again at every radio start), its .bss to the
 * end of .bss between __btbss_start and __btbss_end (zeroed again at
 * every radio start, bt/bt_port.c). The ordinary sections leave these
 * objects out (EXCLUDE_FILE). In BT=0 builds the three sections are empty.
 * app/alarm.c, effects.c, clockface.c and drivers/mp3src.c (compiled apart,
 * build.sh) are ordinary .text and .rodata since plan 21: the plan 19 code
 * areas left room below 0x22E488 again, and .bt_host had 404 bytes left.
 *
 * Plan 20 M4.2 (CTRL=own HOST=1, build/timebox-ownhost.*, the default
 * build since M8.3): BTstack (with classic since M5.2) and the objects
 * above come from build/own/. Our controller (build/own/ctrl_*.o,
 * compiled apart by build.sh in the CTRL=own and CTRL=own HOST=1 builds)
 * lies in .ctrl and .ctrl_ro since M5.2 (at 0x2890A8 until plan 20 M8.4,
 * since then right after the decoders' .far_ro), below .fixed_0029b8b8.
 * In every other build no object matches that pattern (a ctrl_ object in
 * a directory own) and both are empty.
 */
ENTRY(app_entry)

MEMORY
{
	PROG (rx) : ORIGIN = 0x00200000, LENGTH = 0x000DF000
	RAM (rw)  : ORIGIN = 0x00805000, LENGTH = 0x00018000
}

/* Separate program headers keep RAM code (R X) apart from RAM data (R W),
 * so no segment is writable and executable (ld warns, and warnings fail
 * the link). */
PHDRS
{
	text PT_LOAD FLAGS(5);
	ramcode PT_LOAD FLAGS(5);
	ramdata PT_LOAD FLAGS(6);
	flashram PT_LOAD FLAGS(5);
	clockram PT_LOAD FLAGS(5);
	bthost PT_LOAD FLAGS(5);
	btdata PT_LOAD FLAGS(6);
}

SECTIONS
{
	.image_header 0x00200000 : { KEEP(*(.image_header)) } > PROG :text

	/* entry first, then all ordinary code and constants */
	.text 0x002012B4 : {
		KEEP(*(.fixed_002012b4))
		EXCLUDE_FILE(*/helix/*.o */sbc/*.o */btstack/*.o */bt_port.o */bt_host.o */bt_upd.o */updstep.o */slottab.o */slot.o */flash.o */own/ctrl_*.o) *(.text .text.*)
		*(.glue_7 .glue_7t .vfp11_veneer .v4_bx)
	} > PROG
	.rodata : {
		EXCLUDE_FILE(*/helix/*.o */sbc/*.o */btstack/*.o */bt_port.o */bt_host.o */bt_upd.o */updstep.o */slottab.o */slot.o */flash.o */own/ctrl_*.o) *(.rodata .rodata.*)
	} > PROG

	.fixed_0022e488 0x0022E488 : { KEEP(*(.fixed_0022e488)) } > PROG
	.fixed_0022e4b8 0x0022E4B8 : { KEEP(*(.fixed_0022e4b8)) } > PROG
	.fixed_0022f378 0x0022F378 : { KEEP(*(.fixed_0022f378)) } > PROG
	.fixed_0022f468 0x0022F468 : { KEEP(*(.fixed_0022f468)) } > PROG
	.fixed_0023e6cc 0x0023E6CC : { KEEP(*(.fixed_0023e6cc)) } > PROG
	.fixed_0023e788 0x0023E788 : { KEEP(*(.fixed_0023e788)) } > PROG
	.fixed_0023e7d2 0x0023E7D2 : { KEEP(*(.fixed_0023e7d2)) } > PROG
	.fixed_0026ee24 0x0026EE24 : { KEEP(*(.fixed_0026ee24)) } > PROG
	.fixed_0026ee5c 0x0026EE5C : { KEEP(*(.fixed_0026ee5c)) } > PROG
	.fixed_0026ef34 0x0026EF34 : { KEEP(*(.fixed_0026ef34)) } > PROG
	/* Plan 19: the third code area, 0x26EF78 up to the stock hook
	 * .fixed_0029b8b8. First the Helix MP3 decoder (build/helix/*.o) and the
	 * SBC decoder (build/sbc/*.o), code and constants, then our controller.
	 * Until plan 20 M8.4 BBLib2's spans at 0x26EF70 and 0x28336C..0x2890A8
	 * cut this area in three (the decoders below 0x28336C, the controller
	 * from 0x2890A8); since its layout tidy (step 7) the parts follow each
	 * other. */
	.far 0x0026EF78 : {
		*/helix/*.o(.text .text.*)
		*/sbc/*.o(.text .text.*)
	} > PROG
	.far_ro : {
		*/helix/*.o(.rodata .rodata.*)
		*/sbc/*.o(.rodata .rodata.*)
	} > PROG
	/* Plan 20 M5.2: our own controller (build/own/ctrl_*.o, compiled apart
	 * by build.sh in the CTRL=own and CTRL=own HOST=1 builds), code and
	 * constants, right after the decoders (at 0x26EF78 in the helper, which
	 * has none: the area starts at 0x26EF78 either way) and below
	 * .fixed_0029b8b8; empty in every other build */
	.ctrl MAX(., 0x0026EF78) : ALIGN(8) {
		*/own/ctrl_*.o(.text .text.*)
	} > PROG
	.ctrl_ro : {
		*/own/ctrl_*.o(.rodata .rodata.*)
	} > PROG
	.fixed_0029b8b8 0x0029B8B8 : { KEEP(*(.fixed_0029b8b8)) } > PROG

	.data : { EXCLUDE_FILE(*/btstack/*.o) *(.data .data.*) } > RAM AT > PROG :ramdata

	/* Updater code and data that run while the flash window is paused
	 * (updater.c, updproto.c, upd_cpu_irq_off in cpu.S): linked for RAM,
	 * stored in flash after the last fixed section, copied word by word
	 * by platform_early_init. check.py proves .ramcode never branches to
	 * or loads an address in the flash window. */
	.ramcode : ALIGN(8) {
		__ramcode_start = .;
		*(.ramcode .ramcode.*)
		. = ALIGN(4);
		__ramcode_end = .;
	} > RAM AT > PROG :ramcode
	__ramcode_load = LOADADDR(.ramcode);
	.ramdata : ALIGN(4) {
		__ramdata_start = .;
		*(.ramdata .ramdata.*)
		. = ALIGN(4);
		__ramdata_end = .;
	} > RAM AT > PROG :ramdata
	__ramdata_load = LOADADDR(.ramdata);

	.bss (NOLOAD) : {
		. = ALIGN(4);
		__bss_start = .;
		EXCLUDE_FILE(*/btstack/*.o) *(.bss .bss.* COMMON)
		. = ALIGN(4);
		__btbss_start = .;
		*/btstack/*.o(.bss .bss.* COMMON)
		. = ALIGN(4);
		__btbss_end = .;
		. = ALIGN(8);
		__bss_end = .;
	} > RAM

	/* The RAM wrappers of the stage 1 erase and program calls of the
	 * flash access layer (platform/flash.c): linked for RAM after .bss,
	 * stored in flash after .ramdata, copied by platform_early_init. Kept
	 * apart from .ramcode so the updater's RAM code, data and .bss keep
	 * their addresses and bytes; check.py checks it like .ramcode. */
	.flashram : ALIGN(8) {
		__flashram_start = .;
		*(.flashram .flashram.*)
		. = ALIGN(8);
		__flashram_end = .;
	} > RAM AT > PROG :flashram
	__flashram_load = LOADADDR(.flashram);

	/* The clock step of Bluetooth stage 4a (platform/cpuclk.c: the stock
	 * PLL and divider sequence, the UART divisor rewrite, the measurement
	 * loop), which must not fetch from the flash while the clocks change:
	 * linked for RAM after .flashram, stored in flash after it, copied by
	 * platform_early_init; check.py checks it like .flashram. */
	.clockram : ALIGN(8) {
		__clockram_start = .;
		*(.clockram .clockram.*)
		. = ALIGN(8);
		__clockram_end = .;
	} > RAM AT > PROG :clockram
	__clockram_load = LOADADDR(.clockram);

	/* Bluetooth stage 2 (BT=1): the host's code and constants, then
	 * BTstack's initialised data, stored after them */
	.bt_host 0x0029D000 : {
		*/bt_host.o(.text .text.*)
		*/bt_port.o(.text .text.*)
		*/bt_upd.o(.text .text.*)
		*/updstep.o(.text .text.*)
		*/slottab.o(.text .text.*)
		*/slot.o(.text .text.*)
		*/flash.o(.text .text.*)
		*/btstack/*.o(.text .text.*)
	} > PROG :bthost
	.bt_host_ro : {
		*/bt_host.o(.rodata .rodata.*)
		*/bt_port.o(.rodata .rodata.*)
		*/bt_upd.o(.rodata .rodata.*)
		*/updstep.o(.rodata .rodata.*)
		*/slottab.o(.rodata .rodata.*)
		*/slot.o(.rodata .rodata.*)
		*/flash.o(.rodata .rodata.*)
		*/btstack/*.o(.rodata .rodata.*)
	} > PROG :bthost
	.bt_host_data : ALIGN(4) {
		__btdata_start = .;
		*/btstack/*.o(.data .data.*)
		. = ALIGN(8);
		__btdata_end = .;
	} > RAM AT > PROG :btdata
	__btdata_load = LOADADDR(.bt_host_data);

	/* heap: from the end of BTstack's data (the end of the flash RAM
	 * code in BT=0 builds) to the lowest stage 1 stack address */
	__heap_start = __btdata_end;
	__heap_end = 0x0081D000;

	/DISCARD/ : {
		*(.ARM.exidx*) *(.ARM.extab*) *(.comment) *(.note*)
	}
}

ASSERT(SIZEOF(.data) == 0, "no .data: nothing copies it to RAM")
ASSERT(ADDR(.rodata) + SIZEOF(.rodata) <= 0x0022E488, ".text/.rodata run into 0x22E488")
ASSERT(ADDR(.far) == 0x0026EF78, ".far not at 0x26EF78")
ASSERT(ADDR(.ctrl_ro) + SIZEOF(.ctrl_ro) <= 0x0029B8B8, "the third code area (.far, .ctrl) runs into 0x29B8B8")
ASSERT(ADDR(.fixed_0029b8b8) + SIZEOF(.fixed_0029b8b8) <= 0x002DF000, "image exceeds the 0xDF000 PROG slot")
ASSERT(__ramdata_load + SIZEOF(.ramdata) <= 0x002DF000, "RAM code image exceeds the 0xDF000 PROG slot")
ASSERT(__flashram_load + SIZEOF(.flashram) <= 0x002DF000, "flash RAM code image exceeds the 0xDF000 PROG slot")
ASSERT(__flashram_load + SIZEOF(.flashram) <= 0x0029D000, "stored RAM code runs into .bt_host 0x29D000")
ASSERT(__clockram_load + SIZEOF(.clockram) <= 0x0029D000, "stored clock RAM code runs into .bt_host 0x29D000")
/* .bt_host may fill the slot (until plan 20 M8.4 it ended below BBLib2's
 * data window at 0x2C4A00) */
ASSERT(__btdata_load + SIZEOF(.bt_host_data) <= 0x002DF000, ".bt_host and BTstack's data exceed the 0xDF000 PROG slot")
ASSERT(__btdata_load % 4 == 0, "BTstack's data not word aligned in flash")
ASSERT(__flashram_end <= __clockram_start && __clockram_end <= __btdata_start, "the flash RAM code, the clock RAM code and BTstack's data overlap")
ASSERT(__ramcode_load % 4 == 0 && __ramdata_load % 4 == 0 && __flashram_load % 4 == 0 && __clockram_load % 4 == 0, "RAM code image not word aligned in flash")
ASSERT(__bss_end <= __flashram_start, ".bss and the flash RAM code overlap")
ASSERT(__ramcode_end <= __ramdata_start && __ramdata_end <= __bss_start, "RAM code, RAM data and .bss overlap")
/* One heap floor, 56 KiB, for every build (plan 20 M8.4 step 7). It was
 * 60 KiB in Bluetooth stage 2 (decision D4; 64 KiB before, with no written
 * reason), sized for BBLib2's run time heap of 22,000 bytes, and 56 KiB in
 * the builds with our own controller (plan 20 M5.2, the user's decision;
 * README "Classic BTstack on our controller"); BBLib2 left at M8.4 and the
 * BT=0 builds need less than either */
ASSERT(__heap_end - __heap_start >= 0xE000, "less than the heap floor (56 KiB) left")
ASSERT(SIZEOF(.ctrl) + SIZEOF(.ctrl_ro) == 0 ||
       (ADDR(.ctrl) >= ADDR(.far_ro) + SIZEOF(.far_ro) && ADDR(.ctrl_ro) + SIZEOF(.ctrl_ro) <= 0x0029B8B8),
       "our controller (.ctrl, .ctrl_ro) not between the decoders and 0x29B8B8")
