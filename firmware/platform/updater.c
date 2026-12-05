/*
 * updater.c: the in-firmware updater, target side (firmware/README.md
 * "Updater"): the UART0 RX driver, the main loop hook that waits for the
 * magic line, and the hardware functions of the protocol (updproto.c).
 *
 * Normal mode (flash code, main loop): upd_poll drains the UART0 RX ring
 * and feeds the magic line matcher; any other byte is counted and dropped.
 * The line "@@TBX UPDATE\n" calls upd_start, which never returns. Every
 * byte also goes to the command line collector (cmdline.c): other complete
 * "@@TBX ..." lines are handed to the app's handler (upd_set_cmd_handler),
 * still in main context; the magic line wins on its newline first.
 *
 * Update mode (RAM code only, section .ramcode, copied by
 * platform_early_init): IRQs off at the CPU (CPSR I and F) and at the
 * controller (0x401000 = 0, 0x401004 = 0); the watchdog keeps running with
 * the vendor setting and is fed from RAM (at most once per ms, like the
 * main loop); replies go out through stage 1 boot_print, flash access
 * through the stage 1 page API (stage1.h), both RAM code of stage 1. The
 * flash window is never executed or read: check.py disassembles .ramcode
 * and fails on any branch or literal into 0x200000..0x3FFFFF. Stage 1
 * boot_print clears CPSR I again on its way (0x8019FC -> 0x800C58), so the
 * loop sets it on every pass; 0x401000 = 0 keeps every line masked anyway.
 * The loop ends only in a reset (REBOOT, ABORT, idle timeout with the slot
 * unchanged) or, if the RAM code hung, the watchdog.
 *
 * The slot written is the running one (plan 11, README "Bluetooth update"):
 * upd_init takes it from the XIP window register (0x440008 = flash offset
 * of the booted PROG - 0x200000, hw_xip_setup 0x8043D4) and checks it
 * against the file table's PROG entry; the RAM code reads it from upd_slot.
 *
 * UART0 RX (no polled data register is known, 03-hwdrv.md 5.1): stage 1
 * opened UART0 at boot (hw_uart_open(0, 115200), boot_main 0x80403C), with
 * the RX L2 buffer (DMA id 8) and the pin mux of both UART0 pads (0x80287C:
 * 0x400070 [23:18] = 0b001001, two pad fields set to function 1; RX0 is
 * pin 33 next to TX0 pin 32, inferred). upd_init enables the receiver like
 * the vendor hw_uart_rx_enable 0x28A2E0 without its IRQ line (register
 * steps in stage1.h, R_UART0*); uart0_rx_read then does what the vendor
 * ISR 0x28A858 and ring drain 0x28A950 do: acknowledge the status flags,
 * read the write index (+8 bits [19:13]) and copy the bytes between the
 * last index and it out of the 128 byte ring (uncached page 0x81F000).
 * At 115200 baud the ring holds 11 ms of data; the main loop polls at
 * least every tick (1 ms) except while it logs, and the update loop polls
 * continuously except while it works on a frame, when the host waits.
 */
#include "platform.h"
#include "stage1.h"
#include "updproto.h"

#pragma GCC optimize("no-tree-loop-distribute-patterns", "no-jump-tables")

#define L2_ID_UART0_RX  8		/* 2n + 8 (0x28A2EA, 0x802252) */
#define RING_SIZE       0x80U
#define WDT_KICK        0x80000000U
#define WDT_ENABLE      0x40000000U
#define FEED_US         1000U

struct rx {
	const volatile uint8_t *ring;	/* L2 buffer of DMA id 8 */
	uint32_t idx;			/* next byte to read, 0..127 */
	uint32_t ok;
	uint32_t bytes;
	uint32_t flags;			/* status flags seen (and acknowledged) */
};

static struct rx rx;
static struct upd_line line;
static uint32_t ignored, magic;
static struct cmd_line cmd;
static void (*cmd_handler)(const char *line);
static uint32_t t_last, t_acc, t_feed;
static struct upd session;
static uint32_t frame_buf[(UPD_FRAME_MAX + 3) / 4];
static uint32_t page_buf[UPD_PAGE / 4];
static uint32_t upd_slot;		/* the running slot: UPD_SLOT_A or UPD_SLOT_B */
UPD_RAMDATA static char build_id[] = BUILD_ID;

void upd_cpu_irq_off(void) UPD_RAM;		/* cpu.S, ARM, in .ramcode */
uint32_t upd_s1_no_audio(void) UPD_RAM;

/* The thunk literal the stage 1 erase path loads (stage1.h): pointed at
 * upd_s1_no_audio by upd_init (flash code; this table stays in flash), and
 * the RAM code checks the literal again before every erase. */
const struct irq_patch upd_thunk_patch = {
	S1_THUNK_209E18_LIT, S1_THUNK_209E18_OLD, (uint32_t)upd_s1_no_audio
};

/* ---- RAM: UART0 RX ---------------------------------------------------------- */

/* Status acknowledge exactly as the vendor ISR body 0x28A872..0x28A8B8,
 * then the new bytes of the ring. The writes to +4 put back the value
 * read (as the vendor does); they wait for TX ready first, the state in
 * which stage 1 itself writes +4 to start a chunk, and read +4 again
 * after the wait so no stale TX field is written back. */
#define RX_FLAGS (0x20002U | 8U | 4U | 0x40000000U)
UPD_RAM static uint32_t uart0_rx_read(uint8_t *dst, uint32_t max)
{
	uint32_t st = REG32(R_UART0_ST), cur, n = 0, t0;

	if (st & RX_FLAGS) {
		/* at most 20 ms (a 128 byte chunk at 115200 is 11 ms); bounded
		 * by time, not polls, so it does not shrink with the clock
		 * (240 MHz, README "Clock (BT stage 4a)"). The first
		 * upd_hal_now_us after a long gap may jump; t0 takes that. */
		t0 = upd_hal_now_us();
		while (!(REG32(R_UART0_ST) & UART_TX_READY) && upd_hal_now_us() - t0 < 20000)
			;
		st = REG32(R_UART0_ST);
		rx.flags |= st & RX_FLAGS;
		if (st & 0x20002U)
			REG32(R_UART0_ST) = st | 2U;
		if (st & 8U)
			REG32(R_UART0_ST) = st | 8U;
		if (st & 4U) {
			REG32(R_UART0_RXCTL) |= 0x80000000U;
			REG32(R_UART0_ST) |= 4U;
		}
		if (st & 0x40000000U) {
			REG32(R_UART0_RXCTL) |= 0x80000020U;
			REG32(R_UART0_RXCTL) &= ~0x20U;
			REG32(R_UART0_ST) = st | 0x40000000U;
		}
	}
	cur = REG32(R_UART0_RXPTR) << 12 >> 25;
	while (rx.idx != cur && n < max) {
		dst[n++] = rx.ring[rx.idx];
		rx.idx = (rx.idx + 1) & (RING_SIZE - 1);
	}
	rx.bytes += n;
	return n;
}

/* ---- RAM: protocol hardware functions (updproto.h) ------------------------- */

UPD_RAM uint32_t upd_s1_no_audio(void)
{
	return 0;
}

UPD_RAM uint32_t upd_hal_rx(uint8_t *buf, uint32_t max)
{
	return uart0_rx_read(buf, max);
}

UPD_RAM void upd_hal_tx_line(const char *line)
{
	s1_boot_print(line, 0, 1);
}

/* Timer A (1 MHz down counter, reload 2,000,000) without the uptime
 * module: elapsed counts since the previous call. Calls are at most a few
 * seconds apart (the longest flash operation); a gap over 2 s only makes
 * the clock slow, which only lengthens the idle and byte timeouts. */
UPD_RAM uint32_t upd_hal_now_us(void)
{
	uint32_t a = REG32(R_TIMER_A_CNT) << 10 >> 10, b, n;

	for (n = 0; n < 8; n++) {
		b = REG32(R_TIMER_A_CNT) << 10 >> 10;
		if (a == b)
			break;
		a = b;
	}
	t_acc += t_last >= a ? t_last - a : t_last + TIMER_A_RELOAD - a;
	t_last = a;
	return t_acc;
}

UPD_RAM void upd_hal_idle(void)
{
	uint32_t now = upd_hal_now_us();

	if (now - t_feed >= FEED_US) {
		t_feed = now;
		REG32(R_WDT) |= WDT_KICK;	/* vendor hw_wdt_kick 0x22EBF4 */
	}
	upd_cpu_irq_off();
}

/* erase and write only inside the running slot, whatever the caller asks */
UPD_RAM static uint32_t slot_range(uint32_t addr, uint32_t len)
{
	return (upd_slot == UPD_SLOT_A || upd_slot == UPD_SLOT_B) && addr >= upd_slot &&
	       len <= UPD_SLOT_SIZE && addr - upd_slot <= UPD_SLOT_SIZE - len;
}

UPD_RAM uint32_t upd_hal_flash_read(uint32_t addr, void *buf, uint32_t len)
{
	if ((addr | len) & (UPD_PAGE - 1))
		return 0;
	return s1_hw_flash_read_pages(addr >> 8, buf, len >> 8);
}

UPD_RAM uint32_t upd_hal_flash_write(uint32_t addr, const void *buf, uint32_t len)
{
	if (!slot_range(addr, len) || (addr | len) & (UPD_PAGE - 1))
		return 0;
	return s1_hw_flash_write_pages(addr >> 8, buf, len >> 8);
}

UPD_RAM uint32_t upd_hal_flash_erase(uint32_t addr, uint32_t size)
{
	if (!slot_range(addr, size) || addr & (size - 1) ||
	    REG32(S1_THUNK_209E18_LIT) != (uint32_t)upd_s1_no_audio)
		return 0;
	if (size == UPD_BLOCK)
		return s1_hw_flash_erase_64k(addr >> 16);
	if (size == UPD_SECTOR)
		return s1_hw_flash_erase_4k(addr >> 12);
	return 0;
}

/* Vendor hw_soft_reset 0x20D7F8: watchdog stop, hw_wdt_start(0), spin
 * (used after its OTA update, 0x23C136); t = 0 resets at once (02-kernel,
 * inferred). First the reply line must leave: boot_print returns once the
 * last chunk (at most 128 bytes, 11 ms at 115200) is started. */
UPD_RAM void upd_hal_reboot(void)
{
	uint32_t i, t0;

	for (i = 0; i < 1000000 && !(REG32(R_UART0_ST) & UART_TX_READY); i++)
		;
	t0 = upd_hal_now_us();
	while (upd_hal_now_us() - t0 < 15000)
		;
	REG32(R_WDT) = 0;
	REG32(R_WDT) &= ~7U;
	REG32(R_WDT) = WDT_ENABLE | 0;
	REG32(R_WDT) |= WDT_KICK;
	for (;;)
		;
}

UPD_RAM static void upd_run(void) __attribute__((noreturn));
UPD_RAM static void upd_run(void)
{
	upd_cpu_irq_off();
	REG32(R_IRQ_MASK) = 0;
	REG32(R_FIQ_MASK) = 0;
	t_last = REG32(R_TIMER_A_CNT) << 10 >> 10;
	t_acc = 0;
	t_feed = 0;
	REG32(R_WDT) |= WDT_KICK;
	session.buf = (uint8_t *)frame_buf;
	session.page = (uint8_t *)page_buf;
	session.build = build_id;
	session.slot = upd_slot;
	session.running = 0;
	session.defer = 0;
	session.erase_ok = REG32(S1_THUNK_209E18_LIT) == (uint32_t)upd_s1_no_audio;
	upd_session(&session);
}

/* ---- flash: bring up, main loop hook ---------------------------------------- */

/* The flash offset of the table entry named PROG (2 pages at 0x6000, the
 * layout of stage 1 boot_find_file 0x8005F4), 0 if none. */
static uint32_t table_prog(void)
{
	const uint8_t *t = (const uint8_t *)frame_buf, *e;
	uint32_t i;

	if (!flash_read(FLASH_TABLE, frame_buf, FLASH_TABLE_BYTES) || t[0] > 15)
		return 0;
	for (i = 0; i < t[0]; i++) {
		e = t + 4 + 32 * i;
		if (e[2] == 'P' && e[3] == 'R' && e[4] == 'O' && e[5] == 'G' && !e[6])
			return (uint32_t)e[12] | (uint32_t)e[13] << 8 | (uint32_t)e[14] << 16 |
			       (uint32_t)e[15] << 24;
	}
	return 0;
}

static uint32_t ours(uint32_t a)
{
	return a == UPD_SLOT_A || a == UPD_SLOT_B;
}

/* The running slot: the XIP window if it shows slot A or B, else the
 * table's PROG if that is A or B, else none (0: the UART updater refuses
 * every change rather than guess; during a trial a wrong guess could
 * overwrite the way back). */
static uint32_t xip_slot;

static void find_slot(void)
{
	uint32_t tab = table_prog();

	xip_slot = REG32(R_XIP_WINDOW);
	upd_slot = ours(xip_slot) ? xip_slot : ours(tab) ? tab : 0;
	log_printf("upd: running slot %08lx (XIP window %08lx, table PROG %08lx)%s", upd_slot,
		   xip_slot, tab, xip_slot == tab && ours(tab) ? "" :
		   ": the two disagree or are unknown");
}

uint32_t upd_running_slot(void)
{
	return upd_slot;
}

uint32_t upd_xip_slot(void)
{
	return xip_slot;
}

void upd_init(void)
{
	uint32_t addr = 0, size = 0, slot = 0x1F, ok, v;
	uint64_t t0;

	find_slot();

	/* thunk literal of the erase path (stage1.h) */
	v = REG32(S1_THUNK_209E18_LIT);
	if (v == upd_thunk_patch.old || v == upd_thunk_patch.new)
		REG32(S1_THUNK_209E18_LIT) = upd_thunk_patch.new;
	log_printf("upd: thunk 0x8011bc literal %08lx -> %08lx (upd_s1_no_audio)%s",
		   v, REG32(S1_THUNK_209E18_LIT),
		   REG32(S1_THUNK_209E18_LIT) == upd_thunk_patch.new ? "" :
		   ", NOT patched: ERASE will be refused");

	ok = s1_hw_l2_buf_addr(L2_ID_UART0_RX, &addr, &size, &slot);
	log_printf("upd: UART0 0x430000=%08lx +4=%08lx +8=%08lx +c=%08lx, "
		   "0x400070=%08lx, RX L2 id 8: ok %lu slot %lu addr %08lx size %lu",
		   REG32(R_UART0), REG32(R_UART0_ST), REG32(R_UART0_RXPTR),
		   REG32(R_UART0_RXCTL), REG32(R_PINMUX0), ok, slot, addr, size);
	if (!ok || size != RING_SIZE) {
		log_printf("upd: no UART0 RX buffer, updater off");
		return;
	}
	/* the log line above must be on the wire before UART0 is touched */
	t0 = uptime_us();
	while (!(REG32(R_UART0_ST) & UART_TX_READY) && uptime_us() - t0 < 50000)
		;
	delay_us(15000);
	REG32(R_UART0) |= 0x20000000U;
	REG32(R_UART0_RXCTL) &= ~0x1FU;
	REG32(R_UART0_RXCTL) |= 0x83FU;
	REG32(R_UART0_RXPTR) &= 0x01FFFFFFU;
	REG32(R_UART0_RXPTR) |= 0x02000000U;
	REG32(R_UART0_RXCTL) &= 0xFF000FFFU;
	rx.ring = (const volatile uint8_t *)addr;
	rx.idx = REG32(R_UART0_RXPTR) << 12 >> 25;
	REG32(R_UART0_RXCTL) &= ~0x20U;
	REG32(R_UART0_ST) |= 0x14C00000U;
	rx.ok = 1;
	log_printf("upd: UART0 RX on (polled, IRQ line 2 masked): +0=%08lx +4=%08lx "
		   "+8=%08lx +c=%08lx, ring %08lx index %lu; waiting for \"@@TBX "
		   "UPDATE\"", REG32(R_UART0), REG32(R_UART0_ST),
		   REG32(R_UART0_RXPTR), REG32(R_UART0_RXCTL), addr, rx.idx);
}

/* Overridden by the audio driver (audio.c): nothing may keep playing
 * while update mode runs with every IRQ masked. */
__attribute__((weak)) void upd_before_update(void)
{
}

static void upd_start(void) __attribute__((noreturn));
static void upd_start(void)
{
	upd_before_update();
	log_printf("upd: update request, entering update mode (RAM only, IRQs "
		   "off, watchdog fed from RAM); replies follow as @@ lines");
	log_flush();		/* the log ring (log.c) is not pumped in update mode */
	wdt_feed();
	crit_enter();
	REG32(R_IRQ_MASK) = 0;
	REG32(R_FIQ_MASK) = 0;
	upd_run();
}

void upd_poll(void)
{
	uint8_t b[16];
	uint32_t n, i, before;

	if (!rx.ok)
		return;
	do {
		n = uart0_rx_read(b, sizeof(b));
		for (i = 0; i < n; i++) {
			before = line.n;
			if (upd_line_feed(&line, b[i])) {
				magic++;
				upd_start();
			}
			if (line.n <= before)
				ignored += before + 1 - line.n;
			if (cmd_line_feed(&cmd, b[i]) && cmd_handler)
				cmd_handler(cmd.buf);
		}
	} while (n == sizeof(b));
}

void upd_set_cmd_handler(void (*fn)(const char *line))
{
	cmd_handler = fn;
}

void upd_get_stats(struct upd_link_stats *s)
{
	s->ok = rx.ok;
	s->bytes = rx.bytes;
	s->ignored = ignored;
	s->magic = magic;
	s->cmds = cmd.lines;
	s->index = rx.idx;
	s->flags = rx.flags;
	s->status = REG32(R_UART0_ST);
}
