/*
 * fixed.c: Thumb code at the exact PROG addresses that stage 1 jumps to.
 * Each function sits in its own section; timebox.ld places the section at
 * the address in its name, and the link fails if one overlaps the next.
 *
 * Callers (stage 1 ARM thunks "ldr ip,[pc]; bx ip" with a literal that has
 * bit 0 set, so the target runs in Thumb state):
 *   boot_main 0x804354, in this order, return values ignored
 *   (0x804384..0x8043AA):
 *     thunk 0x804000 lit 0x22F469  BOARD mapper
 *     thunk 0x80400C lit 0x22F379  heap init
 *     thunk 0x804018 lit 0x29B8B9  DrvLib init, r0 = &{0x1052, boot_print,
 *                                  malloc 0x22F3C9, free 0x22F3E7}
 *     thunk 0x804024 lit 0x22E489  callback store, r0 = 0x23F0CD
 *     thunk 0x804030 lit 0x2012B5  app entry, never returns
 *   helper thunks reached from the stage 1 routines the firmware calls:
 *     0x801150 lit 0x23E6CD  from hw_gpio_set_dir 0x801846
 *     0x801168 lit 0x23E7D3  from hw_uart_open 0x8022E4
 *     0x801174 lit 0x23E789  from hw_uart_open 0x8022EE
 *     0x801180 lit 0x22E4B9  from hw_uart_open 0x802318
 *
 * The hooks run before app_entry has zeroed .bss, so they use only the
 * stack, constants and registers (log_early, timer_a_start).
 */
#include "platform.h"
#include "drivers.h"
#include "stage1.h"

#define FIXED(addr) __attribute__((section(".fixed_" #addr), used, noinline))

void timebox_main(void) __attribute__((noreturn));

/*
 * 0x22F468, BOARD mapper. Vendor cfg_board_map_init: finds PROG and BOARD
 * in the file table, stores the BOARD window address and fixup in
 * 0x8032A4..0x8032AC and returns 1, or prints an error and hangs. boot_main
 * ignores the return value (0x804384) and no stage 1 code reads
 * 0x8032A4..0x8032AC (literal scan of boot0.bin), only PROG does. The
 * firmware does not use BOARD, so the minimum is to return 1 and touch
 * nothing.
 */
FIXED(0022f468) uint32_t hook_board_map(void)
{
	log_early("tb: hook 0x22F468 BOARD mapper (nothing to map)");
	return 1;
}

/*
 * 0x22F378, heap init. Vendor mem_heap_init sets up a 100 KiB heap at
 * 0x804000. Stage 1 never allocates on the firmware's path (its malloc and
 * free thunks 0x801114 and 0x801138 are not reachable from the routines
 * the firmware calls). The firmware's own heap (heap.c) starts after .bss,
 * at 0x805000 or above, and is set up in platform_early_init.
 */
FIXED(0022f378) void hook_heap_init(void)
{
	log_early("tb: hook 0x22F378 heap init (own heap is set up later)");
}

/*
 * 0x29B8B8, DrvLib init. Vendor hw_drvlib_init 0x29B8B8: copies the 4 hook
 * words to 0x803A8C, starts timers A and B and enables IRQs 19 and 20
 * (0x29B754), enables IRQ 16 (0x22E464), runs 0x802084, runs its init
 * array, prints CHIPID and the library banner.
 * Here: copies only words 0 and 1 (chip id 0x1052, boot_print) so stage 1
 * boot_error_print (0x802854, log hook word 0x803A90) can report errors;
 * words 2 and 3 point into the vendor PROG (malloc, free) and are zeroed.
 * Runs 0x802084 like the vendor. Starts timer A (the time base) without
 * its IRQ. No IRQ source is enabled here; platform_irq_init starts timer
 * B and enables lines 19 and 20 once the IRQ redirect is in place.
 */
FIXED(0029b8b8) void hook_drvlib_init(const uint32_t *hooks)
{
	uint32_t c0, c1;

	REG32(S1_DRVLIB_CHIP) = hooks[0];
	REG32(S1_DRVLIB_LOG) = hooks[1];
	REG32(S1_DRVLIB_MALLOC) = 0;
	REG32(S1_DRVLIB_FREE) = 0;
	s1_ana_d8_set_a00();
	log_early("tb: hook 0x29B8B8 DrvLib init, timer A ctrl before=%08lx",
		  REG32(R_TIMER_A));
	timer_a_start();
	c0 = timer_a_count();
	log_early("tb: timer A ctrl=%08lx", REG32(R_TIMER_A));
	c1 = timer_a_count();
	log_early("tb: timer A count=%08lx then %08lx", c0, c1);
	log_early("tb: CHIPID=%08lx", s1_hw_get_chip_id());
}

/*
 * 0x22E488, callback store. Vendor stores r0 (0x23F0CD, a vendor PROG
 * function) at 0x803278; only the vendor GPIO IRQ handler 0x22E474 (IRQ
 * 16, not enabled here) uses it. The firmware does not store a pointer
 * into code that is no longer there.
 */
FIXED(0022e488) void hook_callback_store(uint32_t cb)
{
	log_early("tb: hook 0x22E488 callback store, ignored cb=%08lx", cb);
}

/* 0x2012B4, entry. */
FIXED(002012b4) void app_entry(void)
{
	timebox_main();
}

/* 0x23E6CC, pin mux release (from hw_gpio_set_dir). */
FIXED(0023e6cc) void fixed_pinmux_release(uint32_t pin)
{
	pinmux_release(pin);
}

/* 0x23E788, pin mux claim (from hw_uart_open). */
FIXED(0023e788) void fixed_pinmux_claim(uint32_t id)
{
	pinmux_claim(id);
}

/* 0x23E7D2, is pinlist entry claimed (from hw_uart_open). */
FIXED(0023e7d2) uint32_t fixed_pinmux_is_claimed(uint32_t id)
{
	return pinmux_is_claimed(id);
}

/* 0x22E4B8, L2 buffer free (from hw_uart_open, error path only). */
FIXED(0022e4b8) uint32_t fixed_l2_free_buf(uint32_t id)
{
	return l2_free_buf(id);
}
