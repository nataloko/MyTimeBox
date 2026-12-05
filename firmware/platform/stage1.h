/*
 * stage1.h: everything the firmware uses from the vendor stage 1 (the "RAM
 * image", flash 0x0..0x4FFF, loaded by the boot ROM to 0x800000 and kept
 * byte for byte except the four words of the IRQ redirect, see irq.c) and
 * every SoC register the firmware touches.
 *
 * Conventions
 *   T = Thumb routine, called with bit 0 set (the macro values below already
 *       carry it). A = ARM routine.
 *   Evidence = disassembly of analysis/files/boot0.bin with
 *       arm-none-eabi-objdump -D -b binary -marm [-Mforce-thumb]
 *       --adjust-vma=0x800000, plus the Ghidra export in
 *       analysis/ghidra/export/decomp/<addr>.c.
 *   Calling convention: AAPCS (r0..r3 in, r0 out), read from the callers in
 *       the vendor code and from the routine bodies.
 *   "Reaches" = what the routine can call. Stage 1 jumps into PROG through
 *       helper thunks 0x8010EC..0x8011BC and IRQ thunks 0x800D0C..0x800DD8.
 *       A routine that reaches one of them is only safe because the
 *       firmware provides that PROG target (fixed.c); this is noted per
 *       routine.
 *       The reach sets come from analysis/ghidra/export/calls.tsv and were
 *       checked for indirect calls (blx rN) in the disassembly.
 *
 * firmware/check.py treats every 0x0080xxxx..0x0082xxxx constant defined in
 * this file as the allow list for stage 1 addresses that may appear in the
 * firmware's literal pools.
 *
 * Rule for every stage 1 routine: never call it inside a critical section
 * (crit_enter/crit_exit). Some of them end with 0x800C58, which clears the
 * CPSR I bit in SVC mode and would open the section underneath the caller.
 */
#ifndef STAGE1_H
#define STAGE1_H

#include <stdint.h>

/* ------------------------------------------------------------------------
 * Stage 1 routines
 * ------------------------------------------------------------------------ */

/*
 * boot_print(str, value, newline), T 0x80010C.
 * Prints str on the debug UART (UART0, 115200, opened by stage 1 before the
 * hooks run); if value != 0 prints it as 8 lowercase hex digits right after
 * str (value 0 prints nothing); if newline != 0 prints "\n".
 * Evidence: 0x80010C..0x80012A (boot_puts, then 0x80012C hex only when
 * r1 != 0, then putc 0x0A when r2 != 0). Blocking: each chunk waits for
 * UART0 TX idle (0x8023F2 loop on reg+4 bit 19).
 * Reaches: 0x8000F0, 0x8000FE, 0x80012C, 0x802334, 0x802370, 0x8023B8,
 * L2 buffer helpers 0x80198C..0x801AA0, 0x801FF8, hw_delay_us 0x8021A4,
 * memcpy 0x800884 (A), rt_udiv 0x8009AC (A), 0x802854. No thunk.
 * 0x802854 calls the log hook word 0x803A90 when it is non zero (set by
 * hook_drvlib_init to boot_print itself, as the vendor DrvLib init does).
 * Interrupt state: none of the routines in the reach set touches 0x401000
 * or the CPSR, so it is safe with the firmware's IRQs enabled (the ISRs do
 * not use UART0). The firmware's log (log.c) prints only through this
 * routine.
 */
#define S1_BOOT_PRINT           0x0080010DU
typedef void (*s1_boot_print_fn)(const char *s, uint32_t value, uint32_t newline);
#define s1_boot_print           ((s1_boot_print_fn)S1_BOOT_PRINT)

/*
 * hw_uart_open(n, baud) -> 1 on success, T 0x802240. n = 0..2.
 * Clock gate on (module 2 + n, UART2 uses id 8) and reset pulse, divisor
 * = peripheral clock (0x802778, from 0x400004) / baud - 1 into
 * 0x430000 + n*0x1000, UART2 also |= 0x140000, then pin mux, then two L2
 * buffers (TX id 2n+7, RX id 2n+8).
 * Pin mux branch (0x8022DA..0x8022F8): if byte 0x803AA8 != 0 it calls
 * thunk 0x801168 -> PROG 0x23E7D3 (is pinlist entry n+6 claimed) and, when
 * that returns 0, thunk 0x801174 -> PROG 0x23E789 (claim pinlist entry n+6).
 * Byte 0x803AA8 is set to 1 by stage 1 itself (0x80288E..0x802892) while it
 * opens UART0 at boot, so for UART2 both thunks ARE taken.
 * If the second L2 buffer allocation fails it calls thunk 0x801180 ->
 * PROG 0x22E4B9 (L2 free).
 * Safe because fixed.c provides 0x23E7D2, 0x23E788 and 0x22E4B8.
 * Its clock gate reset pulse 0x8027B0 ends with 0x800C58 (CPSR I cleared in
 * SVC mode): call it only outside critical sections.
 * Vendor use: disp_uart_open 0x2312D2 = hw_uart_open(2, 230400).
 */
#define S1_HW_UART_OPEN         0x00802241U
typedef uint32_t (*s1_hw_uart_open_fn)(uint32_t n, uint32_t baud);
#define s1_hw_uart_open         ((s1_hw_uart_open_fn)S1_HW_UART_OPEN)

/*
 * hw_uart_write(n, buf, len) -> len (0 if buf is NULL), T 0x802344.
 * Calls 0x8023B8: per chunk (L2 buffer size) waits for TX idle (reg+4 bit
 * 19), copies the chunk with the CPU (memcpy 0x800884 inside 0x801AA0)
 * into the L2 buffer and starts the DMA. Returns after STARTING the last
 * chunk, so the caller must allow the wire time before relying on idle.
 * buf may be in flash or RAM. Reaches the same set as boot_print. No thunk.
 * Vendor use: 0x801674 = hw_uart_write(2, ...) for all screen packets.
 */
#define S1_HW_UART_WRITE        0x00802345U
typedef uint32_t (*s1_hw_uart_write_fn)(uint32_t n, const void *buf, uint32_t len);
#define s1_hw_uart_write        ((s1_hw_uart_write_fn)S1_HW_UART_WRITE)

/*
 * hw_gpio_set_dir(pin, out), T 0x801840. out = 1 clears bit pin of
 * 0x401020 (output), out = 0 sets it (input).
 * Reaches thunk 0x801150 -> PROG 0x23E6CD (pin mux release, called with
 * r0 = pin, unconditionally, 0x801846). Safe because fixed.c provides
 * 0x23E6CC.
 */
#define S1_HW_GPIO_SET_DIR      0x00801841U
typedef void (*s1_hw_gpio_set_dir_fn)(uint32_t pin, uint32_t out);
#define s1_hw_gpio_set_dir      ((s1_hw_gpio_set_dir_fn)S1_HW_GPIO_SET_DIR)

/* hw_gpio_write(pin, level), T 0x8017F0: 0x401028 bit pin set or clear.
 * Leaf routine (0x8017F0..0x801806). */
#define S1_HW_GPIO_WRITE        0x008017F1U
typedef void (*s1_hw_gpio_write_fn)(uint32_t pin, uint32_t level);
#define s1_hw_gpio_write        ((s1_hw_gpio_write_fn)S1_HW_GPIO_WRITE)

/* hw_gpio_pull(pin, x), T 0x80190C: x == 0 sets bit pin of 0x401030, else
 * clears it (meaning of the bit not proven). Leaf (0x80190C..0x801922). */
#define S1_HW_GPIO_PULL         0x0080190DU
typedef void (*s1_hw_gpio_pull_fn)(uint32_t pin, uint32_t x);
#define s1_hw_gpio_pull         ((s1_hw_gpio_pull_fn)S1_HW_GPIO_PULL)

/* hw_gpio_read(pin) -> 0/1, T 0x80180C. Pins 0x36..0x39 and 0x20..0x26
 * read 0x401010 bit (pin - 0x20), other pins 0x401038 bit pin. Leaf. */
#define S1_HW_GPIO_READ         0x0080180DU
typedef uint32_t (*s1_hw_gpio_read_fn)(uint32_t pin);
#define s1_hw_gpio_read         ((s1_hw_gpio_read_fn)S1_HW_GPIO_READ)

/* hw_clk_gate(id, on), T 0x802800: ids below 32 in 0x40000C (bit = 1
 * gates the clock off, so on = 0 SETS the bit), ids 32..40 in 0x400010.
 * Leaf (0x802800..0x80284C). */
#define S1_HW_CLK_GATE          0x00802801U
typedef uint32_t (*s1_hw_clk_gate_fn)(uint32_t id, uint32_t on);
#define s1_hw_clk_gate          ((s1_hw_clk_gate_fn)S1_HW_CLK_GATE)

/* hw_clk_module_reset(id), T 0x8027B0: ids below 32 set then clear bit
 * id+16 of 0x40000C. Reaches only 0x800C40 / 0x800C58 (A, CPSR I bit;
 * 0x800C58 clears I again in SVC mode, so IRQs must stay masked in
 * 0x401000). */
#define S1_HW_CLK_MODULE_RESET  0x008027B1U
typedef uint32_t (*s1_hw_clk_module_reset_fn)(uint32_t id);
#define s1_hw_clk_module_reset  ((s1_hw_clk_module_reset_fn)S1_HW_CLK_MODULE_RESET)

/*
 * hw_delay_us(us), T 0x8021A4. If 0x400030 bit 26 is set it waits on timer
 * A, but its time base adds whole seconds only in the timer A IRQ
 * (0x802121 adds 2 to word 0x803954), so with IRQs off a wait that crosses
 * a counter wrap can end early (never hangs while the counter runs). If bit
 * 26 is clear it runs a calibrated loop of us*10/6 reads of 0x400000.
 * Not called by the firmware (its delays use the 64 bit uptime, time.c),
 * but boot_print reaches it. The firmware's timer A ISR acknowledges the
 * wrap like the vendor 0x802120 but does not add 2 to 0x803954 (stage 1 bss
 * is left alone), so a stage 1 internal wait that crosses a wrap can end
 * early, exactly as with hello (IRQs off). It never hangs: 0x802200 then
 * yields a negative difference, i.e. a huge unsigned one. Its stage 1
 * callers on the UART path are 10 us steps of timeout loops (0x801AA0,
 * 0x801FF8), so one early step only shortens a timeout slightly.
 * Reaches rt_udiv 0x8009AC (A) and 0x802200. No thunk.
 */

/* 0x802084, T: 0x4000D8 |= 0xA00. Leaf. Called by the vendor DrvLib init
 * 0x29B8C8 and by the PMU LDO init tail 0x22E636 (both through thunk
 * 0x26F138). */
#define S1_ANA_D8_SET_A00       0x00802085U
typedef void (*s1_void_fn)(void);
#define s1_ana_d8_set_a00       ((s1_void_fn)S1_ANA_D8_SET_A00)

/* hw_get_chip_id() -> [0x400000], T 0x802868. Leaf. */
#define S1_HW_GET_CHIP_ID       0x00802869U
typedef uint32_t (*s1_u32_fn)(void);
#define s1_hw_get_chip_id       ((s1_u32_fn)S1_HW_GET_CHIP_ID)

/* hw_l2_assign(id, slot), T 0x801928: records the L2 buffer slot of a DMA
 * id in the table at 0x803994 and updates the 0x410000 block geometry.
 * Reaches 0x801F34 only. Used by the port of the vendor L2 free
 * 0x22E4B8 (vendor calls it through thunk 0x26F120 -> 0x801929). */
#define S1_HW_L2_ASSIGN         0x00801929U
typedef void (*s1_hw_l2_assign_fn)(uint32_t id, uint32_t slot);
#define s1_hw_l2_assign         ((s1_hw_l2_assign_fn)S1_HW_L2_ASSIGN)

/* hw_l2_buf_addr(id, &addr, &size, &slot) -> 1, or 0 if the DMA id has no
 * L2 buffer, T 0x80198C. slot = u8 table 0x803994[id] (0x1F = none);
 * size = 0x200 for slots 0..5, else 0x80; addr = 0x800000 + (word
 * 0x80398C << 12) + slot * 0x200 (slots 0..5) or (slot - 6) * 0x80.
 * Evidence: 0x80198C..0x8019D6. Leaf. The vendor UART RX enable calls it
 * for the RX id (2n + 8) through thunk 0x26F29C (0x28A36A). Used by
 * updater.c to find the UART0 RX ring (id 8, allocated by stage 1's
 * hw_uart_open(0, 115200) at boot: 0x80230C -> 0x801C2C). */
#define S1_HW_L2_BUF_ADDR       0x0080198DU
typedef uint32_t (*s1_hw_l2_buf_addr_fn)(uint32_t id, uint32_t *addr,
					 uint32_t *size, uint32_t *slot);
#define s1_hw_l2_buf_addr       ((s1_hw_l2_buf_addr_fn)S1_HW_L2_BUF_ADDR)

/*
 * hw_l2_alloc_buf(id) -> 1, or 0 if no slot is free, T 0x801C2C. If the
 * DMA id has a slot already (0x803994[id] != 0x1F) returns 1 at once.
 * Else ids 7..12 (the UART ids) get a small slot (0x80 bytes), every
 * other id a large one (0x200 bytes, slots 0..5) or, when none is free, a
 * small one (0x801C42..0x801C74, hw_l2_find_free 0x801FA0); then
 * hw_l2_assign(id, slot), hw_l2_buf_select(slot, 0) and 0x410030 |= 1 <<
 * slot. The vendor hw_dac_init calls it with id 1 (0x22DF38, through
 * thunk 0x26F114) and frees it with hw_l2_free_buf(1) (0x22DF82); the ADC
 * uses id 0. Reaches 0x801FA0, 0x801928 (-> 0x801F34), 0x8019FC
 * (-> 0x800C40 / 0x800C58: CPSR I set and cleared again in SVC mode, so
 * never inside a critical section) and the error print 0x802854. No thunk.
 * Used by audio_hw.c from main context.
 */
#define S1_HW_L2_ALLOC_BUF      0x00801C2DU
typedef uint32_t (*s1_hw_l2_alloc_buf_fn)(uint32_t id);
#define s1_hw_l2_alloc_buf      ((s1_hw_l2_alloc_buf_fn)S1_HW_L2_ALLOC_BUF)

/*
 * hw_l2_buf_select(slot, mode), T 0x8019FC: inside 0x800C40 / 0x800C58,
 * 0x410000 = (0x410000 & 0xFFFF083F) | slot << 6 | (mode & 0xF) << 12,
 * then bit 11 set and cleared (two stores). Keeps the DMA start bits 16
 * and 18. The vendor L2 DMA stop 0x22E4FA calls it with mode 0 for the
 * DAC's slot (through thunk 0x26F12C) until 0x41000C bit 13 clears, at
 * most 1 s; audio_hw.c does that only if a transmit never ends. Main
 * context only (CPSR I is cleared again in SVC mode).
 */
#define S1_HW_L2_BUF_SELECT     0x008019FDU
typedef void (*s1_hw_l2_buf_select_fn)(uint32_t slot, uint32_t mode);
#define s1_hw_l2_buf_select     ((s1_hw_l2_buf_select_fn)S1_HW_L2_BUF_SELECT)

/*
 * Flash page API (256 byte pages, flash addresses, not the window), used
 * only by the updater, from RAM (updater.c). Each returns 1 on success.
 * Flash parameters: the SPIP block of the boot image (flash 0x48) copied
 * to 0x803AD4 by hw_spinor_configure 0x804520 (page 0x100, program unit
 * 0x100, erase 0x1000, flags 0xE1); state bytes 0x803ACC (continuous read
 * in use) and 0x803ACD (bit 0 erase suspend mode; hw_spinor_configure sets
 * it from SPIP +0x1A bit 6, which is 0 in boot0.bin (0xAA), so stage 1
 * waits with hw_flash_wait_ready 0x80057A: up to 100,000 status reads, no
 * suspend, no XIP while busy).
 * Every routine pauses XIP and masks all IRQ lines itself:
 * hw_spi_enter_cmd_mode 0x802AEC = kern_crit_enter (0x401000 saved, = 0)
 * + 0x4A0024 bit 0; hw_spi_leave_cmd_mode 0x802B08 restores both. They
 * never touch the CPSR (0x800C40 / 0x800C58 are not in their reach sets).
 *
 * hw_flash_read_pages(page, buf, n), T 0x800418: n pages from flash
 * address page * 256 (page <= 0xFFFF, literal 0x8005E0), quad read 0x6B.
 * buf 4 byte aligned; n * 256 >= 256 and a multiple of 64 goes through
 * L2 DMA id 4 (allocated by hw_spi0_init 0x804634 at boot) and a CPU copy
 * (hw_l2_copy 0x801AA0), so buf may be cached RAM. Evidence 0x800418..
 * 0x8004CE, 0x800382, 0x800772..0x800820.
 * Reaches (calls.tsv): 0x8001DA, 0x8001DE, 0x800336, 0x800382, 0x8005B6,
 * 0x8006F8, 0x800772, 0x800822, 0x80084E, 0x800862, memcpy 0x800884,
 * rt_udiv 0x8009AC, 0x80198C, 0x801A30, 0x801AA0, 0x801FF8, hw_delay_us
 * 0x8021A4, 0x802200, 0x802854, 0x802A64, 0x802AEC, 0x802B08. No thunk.
 *
 * hw_flash_write_pages(page, buf, n), T 0x800E58: per page WREN 0x06,
 * 0x02 + address, 256 bytes from buf (word FIFO writes: 4 byte aligned),
 * hw_flash_wait_ready. No erase, no range check beyond page <= 0xFFFF.
 * Evidence 0x800E58..0x800EC4, 0x800F08. Reaches the read set plus
 * 0x800260, 0x80029A, 0x8004D2, 0x80057A, 0x80059E, 0x800F08. No thunk.
 *
 * hw_flash_erase_4k(sector), T 0x800EEC: erase_cmd(sector << 12, 0x20);
 * hw_flash_erase_64k(block), T 0x800ED0: erase_cmd(block << 16, 0xD8).
 * hw_flash_erase_cmd 0x800FC0 FIRST calls 0x802ABC (0x800FC6), which
 * calls PROG 0x209E18 through thunk 0x8011BC (literal 0x8011C4 =
 * 0x00209E19; call at 0x802ABE), before it pauses XIP. In the vendor
 * PROG 0x209E18 tells whether audio must keep its L2 DMA IRQ (line 0)
 * during a 4 KiB erase; on 0 erase_cmd skips 0x802AD8 (0x401000 |= 1).
 * In this firmware 0x209E18 is unrelated code and, while the slot is
 * being erased, possibly erased flash. So the updater points the thunk
 * literal at a RAM function that returns 0 before it erases anything
 * (updater.c, upd_thunk_patch, checked by check.py): the vendor's own
 * "no audio" path. Reaches otherwise the write set plus 0x802ABC,
 * 0x802AD8.
 */
#define S1_HW_FLASH_READ_PAGES  0x00800419U
#define S1_HW_FLASH_WRITE_PAGES 0x00800E59U
#define S1_HW_FLASH_ERASE_4K    0x00800EEDU
#define S1_HW_FLASH_ERASE_64K   0x00800ED1U
typedef uint32_t (*s1_flash_read_fn)(uint32_t page, void *buf, uint32_t n);
typedef uint32_t (*s1_flash_write_fn)(uint32_t page, const void *buf, uint32_t n);
typedef uint32_t (*s1_flash_erase_fn)(uint32_t unit);
#define s1_hw_flash_read_pages  ((s1_flash_read_fn)S1_HW_FLASH_READ_PAGES)
#define s1_hw_flash_write_pages ((s1_flash_write_fn)S1_HW_FLASH_WRITE_PAGES)
#define s1_hw_flash_erase_4k    ((s1_flash_erase_fn)S1_HW_FLASH_ERASE_4K)
#define s1_hw_flash_erase_64k   ((s1_flash_erase_fn)S1_HW_FLASH_ERASE_64K)

/* Thunk 0x8011BC (ARM: ldr ip, [pc]; bx ip; literal) to PROG 0x209E18,
 * the only PROG call in the erase path (above). Its literal lies in the
 * uncached page 0x800000..0x802FFF, and it is data for the ldr, so a
 * store needs no cache maintenance. */
#define S1_THUNK_209E18         0x008011BCU
#define S1_THUNK_209E18_LIT     0x008011C4U
#define S1_THUNK_209E18_OLD     0x00209E19U

/*
 * D cache clean and invalidate all, T 0x800218: our controller calls it
 * around the radio's buffers (ctrl/ctrl_reg.h ctrl_dcache) and the
 * microphone driver around its DMA (drivers/mic.c), as the stock
 * firmware's cb2 0x22F1DA "push {r7, lr}; blx 0x26F15C; pop {r7, pc}" does
 * (PROG thunk 0x26F15C "ldr ip, [pc]; bx ip" with literal 0x00800219; until
 * plan 20 M8.4 BBLib2's callback cb2 called it too).
 * Evidence (boot0.bin): 0x800218 push {r7, lr}; 0x80021A blx 0x800CE8;
 * 0x80021E pop {r7, pc}. 0x800CE8 (ARM) mrc p15, 0, r15, c7, c14, 3
 * ("test, clean and invalidate D cache", loops while Z is clear:
 * 0x800CEC bne 0x800CE8); 0x800CF0 bx lr. Leaf: no CPSR, 0x401000 or
 * write buffer access, so it is safe in a critical section and in the
 * IRQ handler.
 */
#define S1_DCACHE_CLEAN_INV     0x00800219U
#define s1_dcache_clean_inv     ((s1_void_fn)S1_DCACHE_CLEAN_INV)

/* ------------------------------------------------------------------------
 * Stage 1 data (bss 0x802FEC..0x803F30, shared with PROG)
 * ------------------------------------------------------------------------
 * (BBLib2, the vendor controller our firmware ran until plan 20 M8.4, kept
 * its 15 globals at 0x8034C8..0x803523 in this bss, 01-controller.md
 * 2.7; the stage 1 routines it reached through three PROG thunks are no
 * longer listed here.) */

/* DrvLib hook block. Vendor 0x29B8B8 copies the 4 words boot_main passes
 * ({0x1052 (u16), boot_print 0x80010D, malloc 0x22F3C9, free 0x22F3E7},
 * built at 0x80438C..0x80439C) to 0x803A8C..0x803A98. Stage 1 reads only
 * +0 (u16 at 0x802870) and +4 (log hook in boot_error_print 0x802854);
 * literal scan of boot0.bin finds no other reference. */
#define S1_DRVLIB_CHIP          0x00803A8CU /* +0: u16 chip id 0x1052 (read by 0x802870) */
#define S1_DRVLIB_LOG           0x00803A90U /* +4: log hook (called by 0x802854 if != 0) */
#define S1_DRVLIB_MALLOC        0x00803A94U /* +8: vendor malloc, PROG only */
#define S1_DRVLIB_FREE          0x00803A98U /* +C: vendor free, PROG only */
/* L2 slot per DMA id (u8 table, 0x1F = none) and the L2 owner bits word,
 * both used by the vendor L2 free 0x22E4B8 (literals 0x22E5FC, +8 of
 * 0x803988). */
#define S1_L2_SLOT_TABLE        0x00803994U
#define S1_L2_SLOT_TABLE_END13  0x008039A1U /* after ids 0..12, the end of audio_hw.c's read loop */
#define S1_L2_OWNER_BITS        0x00803990U
/* Headphone driver power up variant byte, stage 1 initialised data (2 in
 * boot0.bin; no stage 1 or PROG code writes it). HP ON 0x801750 clears
 * 0x4000C0 bit 8 if it is 0, bit 9 if 1, both otherwise (0x80176C..
 * 0x80178C). Read only (audio_hw.c reads it as the vendor does). */
#define S1_HP_MODE_BYTE         0x00802CEEU
/* UART state of hw_uart_open 0x802240 (block 0x8039B0, literal 0x802324):
 * byte +1 = open mask, bit n set when UART n was opened (0x80226A..
 * 0x802272); words +0x24 + 4n = the baud rate of UART n (0x802284). Stock
 * FUN_002890a8 reads both to rewrite every open UART's divisor after a
 * clock change (0x2890AC..0x2890C8). Read only (platform/cpuclk.c, the
 * clock step of Bluetooth stage 4a). */
#define S1_UART_OPEN_MASK       0x008039B1U
#define S1_UART_BAUD_TABLE      0x008039D4U

/* ------------------------------------------------------------------------
 * Stage 1 vector table and IRQ handler: the words irq.c rewrites
 * ------------------------------------------------------------------------
 * Disassembly of boot0.bin (ARM, --adjust-vma=0x800000):
 *   0x800014  e1a00000  nop               reserved vector (never taken on
 *                                         ARMv5, no reference to it)
 *   0x800018  ea0002b5  b 0x800af4        IRQ vector
 *   0x800af4  e24ee004  sub lr, lr, #4    stage 1 IRQ handler, first word
 *   0x800af8  e92d5fff  push {r0-r12, lr} second word
 * A literal scan of boot0.bin and 04_PROG.bin finds no reference to
 * 0x800014, 0x800018, 0x800AF4 or 0x800AF8; only the vector branches to
 * 0x800AF4. All four lie in the page 0x800000..0x802FFF that boot_mmu_setup
 * 0x804168 maps uncached and unbuffered (small page flags 0xFF2, call
 * 0x8041EA). The old values are checked before writing (irq_patch_table). */
#define S1_VEC_RESERVED         0x00800014U
#define S1_VEC_IRQ              0x00800018U
#define S1_IRQ_HANDLER          0x00800AF4U
#define S1_IRQ_HANDLER_W1       0x00800AF8U

/* ------------------------------------------------------------------------
 * Stage 1 stacks (kern_stack_init 0x801408), read only here
 * ------------------------------------------------------------------------
 * Mode stack tops: IRQ 0x820000 (0x801420), ABT 0x81EE00 (literal
 * 0x801510), SVC 0x81ED00 (literal 0x801514). Canary 0x76543210 (word
 * 0x801500) at top - size + 4: IRQ 0x820000 - 0x374 + 4 = 0x81FC90
 * (0x801450..0x801468), ABT 0x81EE00 - 0x100 + 4 = 0x81ED04, SVC
 * 0x81ED00 - 0x1D00 + 4 = 0x81D004. Stage 1 checked them after each IRQ
 * (0x800C30, 0x800C38); its IRQ handler no longer runs, so the firmware
 * checks them itself (platform.c) and fills the free part of the SVC and
 * IRQ stacks with a pattern to measure the high water marks. The IRQ stack
 * shares the page with the L2 page table at 0x81FC00, whose used entries
 * end at 0x81FC84 (boot_mmu_setup maps 0x800000..0x820FFF: 33 entries). */
#define S1_STACKS_START         0x0081D000U /* lowest stack address; the heap ends here */
#define S1_SVC_CANARY           0x0081D004U
#define S1_SVC_STACK_TOP        0x0081ED00U
#define S1_ABT_CANARY           0x0081ED04U
#define S1_IRQ_CANARY           0x0081FC90U
#define S1_IRQ_STACK_TOP        0x00820000U
#define S1_STACK_CANARY_VALUE   0x76543210U

/* ------------------------------------------------------------------------
 * SoC registers (all 32 bit unless noted)
 * ------------------------------------------------------------------------ */

#define REG32(a)                (*(volatile uint32_t *)(a))
#define REG8(a)                 (*(volatile uint8_t *)(a))

#define R_CHIP_ID       0x00400000U /* read; printed as CHIPID (0x802868) */
/* PLL and dividers (0x8026C4, 0x802778): [5:0] N, PLL = (4N + 180) MHz;
 * [8:6] peripheral shift (0 counts as 1); bit 12 PLL busy (0x80276E);
 * bit 14 and bit 26 divider busy (0x289146..0x289150); bit 15 mode
 * (hw_clk_get_freq 0x23EC88: set = CPU clock PLL / (A + 1)); [20:17] A;
 * [25:22] peripheral divider; [30:27] asic divider. Written only by the
 * clock step (platform/cpuclk.c), which copies the stock sequence. */
#define R_PLL           0x00400004U
/* [7:0] flash clock divider (hw_clk_set_flash_div 0x8026F8: never written
 * by this firmware); [23:16] written with the PLL by hw_pll_program
 * 0x80273C, which the clock step copies */
#define R_CLK_18        0x00400018U
#define R_SYS_08        0x00400008U /* misc analog (hw_sys_regs_init 0x22DCC8, 0x22E63E, ADC 0x28A3B4..) */
#define R_CLK_GATE2     0x00400010U /* clock gate 2: timer init |= 3, reset pulse bits 16,17 (0x29B770..0x29B786) */
#define R_TIMER_A       0x00400030U /* timer A control: reload [21:0], 0x4C000000 start (0x29B788..0x29B7A0); bit 26 tested as running by 0x8021A8 */
#define R_TIMER_A_CNT   0x00400034U /* timer A count, down, [21:0] (0x802200) */
#define R_TIMER_B       0x00400038U /* timer B control: reload [21:0] = 10, |= 0x4C000000 (0x29B7A2..0x29B7AE), bit 28 ack (0x8020B2..0x8020BC) */
#define R_WDT           0x00400048U /* watchdog: 0 = off (hw_wdt_stop 0x22EC0C); start (0x22EBC2) &= ~7, = 0x40000000|t, |= 0x80000000; feed (0x22EBF4) |= 0x80000000 */
/* Serial bus to the analog die (RTC, PMU flags), drivers/anabus.c. Vendor
 * hw_ana_read 0x28A65C, hw_ana_write 0x28A688, wait 0x28A814, finish
 * 0x28A830 (disassembly): bit 31 reads 1 when the bus is idle (the wait
 * loops while it is 0), bit 25 request held during a frame, bit 24 set by
 * hw_rtc_init 0x29B6EA (bus enable, inferred), [23:22] frame kind (0b11
 * read, 0b10 write), [21:18] register, [17:4] data, [3:0] CRC4 (writes). */
#define R_ANA_BUS       0x00400068U
#define R_ANA_DATA      0x0040006CU /* read data [13:0] (0x28A67A..0x28A67E) */
#define R_PINMUX0       0x00400070U /* pin mux register index 0 (table 0x2C4540) */
/* XIP window: flash offset of the booted PROG itself, 0x6C0000 for the
 * stock (hw_xip_configure 0x8043D4 gets boot_get_prog_page() << 8,
 * deepdive 00-overview.md section 9 check b; chapters 01 and 07 say
 * minus 0x200000, which is wrong); read only here */
#define R_XIP_WINDOW    0x00440008U
#define R_PINMUX1       0x00400074U /* pin mux register index 1: GPIO13 [14:12], GPIO14 [17:15], GPIO15 [20:18], UART2 [8:6] */
#define R_PINMUX2       0x00400078U /* pin mux register index 2 */
#define R_ANA_C0        0x004000C0U /* analog: bit 0 set by hw_sys_regs_init 0x22DD68 */
#define R_ANA_C8        0x004000C8U /* PMU / analog enables (0x22DCFA.., 0x22E6B0, 0x28A3B4..) */
#define R_PMU_CC        0x004000CCU /* PMU: [8:6] LDO33 select, [14:12] LDO x, bits 4,5, bit 1, bit 9; bit 10 cleared and bit 11 pulsed before power off (0x802958); bit 0 = power down request (0x802938) */
#define R_ANA_D8        0x004000D8U /* = 0x1000 in 0x22E634, |= 0xA00 in 0x802084 */
#define R_IRQ_MASK      0x00401000U /* IRQ enable mask, 0 = all masked (reset 0x800094, dispatch 0x800AF4) */
#define R_FIQ_MASK      0x00401004U /* FIQ enable mask (FIQ dispatch 0x800AB4 literal 0x800CA0); written 0 */
#define R_IRQ_STATUS    0x00401008U /* IRQ status, ANDed with 0x401000 by the vendor dispatcher (0x800AFC..0x800B18) */
#define R_GPIO_IN2      0x00401010U /* bank 2 input: bit pin-0x20 for pins 0x20..0x26 and 0x36..0x39 (0x80180C: ONOFF 0x38 = bit 24); bit 28 charge status (0x22E7CA) */
#define R_SARADC        0x00401014U /* SAR ADC: bit 30 start / busy (0x28A624), [9:0] pin 0x36, [19:10] VBAT, [29:20] channel 2 */
#define R_SARADC_EN     0x00401018U /* SAR ADC channel enables (hw_sys_regs_init 0x22DD52) */
#define R_GPIO_DIR      0x00401020U /* GPIO direction, bit = 1 input (0x801840); read only here */
#define R_GPIO_24       0x00401024U /* ADC timing 0x5001E (0x22DD28) */
#define R_GPIO_2C       0x0040102CU /* ADC timing 0xC8012C (0x22DD42) */
#define R_GPIO_OUT      0x00401028U /* GPIO output level (0x8017F0); read only here */
#define R_GPIO_PULL     0x00401030U /* GPIO pull control (0x80190C); read only here */
#define R_GPIO_IN       0x00401038U /* GPIO input level, pins 0..31 (0x801830); read only here */
#define R_PINMUX3       0x00401058U /* pin mux register index 3, |= 0x30 (0x22DCEE) */
#define R_UART2_CFG     0x00432000U /* UART2 config/divisor, written by hw_uart_open 0x8022C6 and by the clock step (cpuclk.c) */
/* UART0 (base 0x430000; UART n at + n * 0x1000), RX side used by updater.c.
 * Vendor RX enable hw_uart_rx_enable 0x28A2E0 (only caller 0x2312EE, for
 * UART2) and its ISR body 0x28A858 / ring drain 0x28A950 (disassembly):
 *   +0x0 config: 0x30A00000 | (clk/baud - 1) from hw_uart_open 0x8022C6
 *        (bit 29 already set); RX enable ORs 0x20000000 (0x28A32A)
 *   +0x4 status / TX control: bit 19 TX ready (0x8023F2); RX enable ORs
 *        0x14C00000 (0x28A388); the ISR acks by writing the read value
 *        back with: |2 if bit 1 or 17 (mask 0x20002), |8 if bit 3, and for
 *        bit 2 first +0xC |= 0x80000000 then |4, for bit 30 first +0xC
 *        |= 0x80000020, &= ~0x20, then |0x40000000 (0x28A872..0x28A8B8)
 *   +0x8 RX ring write index in bits [19:13] (0x28A964..0x28A968:
 *        << 12, >> 25), 0..127 in the 0x80 byte L2 buffer of DMA id 2n + 8;
 *        RX enable: &= 0x01FFFFFF, |= 0x02000000 (0x28A346..0x28A354)
 *   +0xC RX control: &= ~0x1F, |= 0x83F, &= 0xFF000FFF, &= ~0x20
 *        (0x28A336..0x28A35C, 0x28A380..0x28A386)
 * IRQ line 2 + n is left masked: the firmware polls. */
#define R_UART0         0x00430000U
#define R_UART0_ST      0x00430004U
#define R_UART0_RXPTR   0x00430008U
#define R_UART0_RXCTL   0x0043000CU
#define UART_TX_READY   (1U << 19)
#define R_L2_BUF_EN     0x00410030U /* L2 buffer enable bits (vendor L2 free 0x22E4C6) */
/* Audio output (drivers/audio_hw.c; vendor routines 0x22D9A6..0x22E360,
 * 0x801750, 0x801CB8, 0x801EA8, 05-audio.md 3; bit meanings inferred from
 * their use) */
#define R_CLK_GATE      0x0040000CU /* clock gate: bit n = 1 gates module n (DAC = 5), bit 16 + n reset pulse (0x802800, 0x8027B0) */
#define R_DAC_DIV       0x00400028U /* DAC fractional divider den << 16 | num (0x22E17C) */
#define R_DAC_CLK       0x0040002CU /* DAC clock: [15:0] (0x10000 - num) >> 1, 16 divider on, 17 latch, 18 clock on, 22 source divider busy, 23 DAC on, [31:24] source divider */
#define R_ANA_C4        0x004000C4U /* analog front end 1 (ADC side; read only here) */
#define R_AUD_D4        0x004000D4U /* audio clock control: 17 DAC digital on, [20:18] oversample index (0x22DF1C, 0x22E0A8) */
#define R_DAC_CTL       0x00480000U /* DAC digital: = 0x13 (0x22DF32), bit 0 cleared at close (0x22DF62) */
#define R_DAC_CFG       0x00480004U /* DAC digital: = 0x2F (0x22DF2E), meaning not known */
#define R_L2_CTL        0x00410000U /* L2 control: slot [10:6], mode [15:12], 11 select pulse, 16 TX start, 18 RX start */
#define R_L2_TX_ADDR    0x00410004U /* TX RAM address [17:0] (0x801D72..0x801D76) */
#define R_L2_TX_BUF     0x00410008U /* TX L2 buffer: size / 4 << 20 | (addr - 0x800000) | 0x80000 (0x801D78..0x801D82) */
#define R_L2_TX_LEN     0x0041000CU /* TX length / 4 | 0x2000; bit 13 busy (0x801D84, 0x801CDE, 0x801EB0) */
#define R_L2_RX_LEN     0x00410040U /* RX length; bit 13 busy (0x801DCE, 0x801EB4) */
#define L2_TX_START     (1U << 16)
#define L2_RX_START     (1U << 18)
#define L2_BUSY         (1U << 13)
#define R_BT_470001     0x00470001U /* u8, written 0 by 0x22E62C (PMU LDO init tail) */
/* Bluetooth baseband and RF (analysis/bt/05-radio-power.md 2.4, 01 2.6),
 * read only in stage 0 (@@TBX BTDUMP, through probe_read32: while the BB
 * clock is gated a read may abort, which is reported). */
#define R_BB_BASE       0x004F0000U /* baseband register block */
#define R_BB_CLOCK      0x004F0808U /* 26 bit native clock (01 2.6) */
#define R_RF_BASE       0x004F2000U /* RF register file, 16 bit registers */
#define R_RF_TRIM       0x004F203CU /* RF reg 0x3C: trim, 0x7655 after bblib_set_trim (05 2.5) */
#define R_RF_10         0x004F2010U /* RF reg 0x10: 0x4E37 after the TX config (stage 1 plan step 1a) */
#define R_RF_14         0x004F2014U /* RF reg 0x14: 0xF0C2 after the TX config */
/* Bluetooth stage 1 bring up bits (the stock glue, disassembly of 04_PROG.bin) */
#define CLK2_BB_CLOCK   0x00000300U /* 0x400010 bits 8, 9: BB clock on (cb7 0x22DE00) */
#define CLK2_BB_RESET1  0x01000000U /* 0x400010 bit 24, then bit 25: BB reset release (cb8 0x22DE24) */
#define CLK2_BB_RESET2  0x02000000U
#define ANA_C8_RF_RESET 0x00000010U /* 0x4000C8 bit 4 cleared, then bit 9 set (0x22E6C0) */
#define ANA_C8_RF_CLOCK 0x00000200U
#define ANA_BUS_ENABLE  0x01000000U /* 0x400068 bit 24 (hw_rtc_enable_irq 0x29B728) */
#define IRQ_BT          9U          /* BB IRQ line (0x401000 bit 9, stock 0x22DE6E, 0x22DE92) */

#endif
