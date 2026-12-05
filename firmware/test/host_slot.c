/*
 * host_slot.c: app/slot.c on the build host (plan 11: the run time logic of our two program
 * slots). slot.c, platform/flash.c and platform/slottab.c are the real code; stage 1, the
 * running slot, the keys, the audio beeps, the software timer and the reset are fakes.
 *
 *   1  slot_boot: no record, the inactive slot and the two sources that must agree (XIP window and
 *      table), the boot marks, the revert after 3 marks and the reset, the record closed by the next
 *      boot (no loop), a revert refused (no header, change note, no slot) and a confirmation after
 *      it, a trial of a slot that does not run, confirmed, closed and damaged records
 *   2  slot_switch: refusals (header, table, flash failures), the generation, and a power cut after
 *      every stage 1 erase and page program of a whole switch (both directions, after no record and
 *      after a confirmed one): each snapshot is booted as stage 1 would (the table's PROG), then
 *      slot_boot, then the invariant: the old slot runs and the record is not an open trial of it,
 *      or the new slot runs on trial (generation + 1) with the old slot as its way back. A table
 *      sector without PROG ("no table", R2) is allowed only inside the table rewrite
 *   3  slot_note_change: refused during a trial, once per slot, full notes, a noted slot refused
 *      by the swap and the revert
 *   4  slot_key_boot: plus held 3 s, released earlier, the other slot may not start
 *   5  the confirmation timer: not before 60 s, tests failed, a sound playing, written once, a
 *      write that fails and is tried again, no timer, the BT=1 host rule (only in the BT=1 binary)
 *   6  slot_cmd: the SLOT line, SETUP, SWAP
 *   7  every stage 1 write and erase of every case lies in the trial sector, the table sector or
 *      the inactive slot (checked in the fake stage 1 itself), and whole chip compares
 *   8  the swap by hand (plus key, SLOT SWAP; unit 1, plan 11 step 5.4): a TBXM trial of the
 *      target with generation + 1 before the table swap, plus ignored on the target's first boot
 *      and honoured from the second, a target that never confirms reverted after 3 boots (no new
 *      trial, no swap after the close), refusals before any write, power cuts after every stage 1
 *      erase and program
 *   9  plan 14, the update link's jobs (slot_job): LAYOUT (summary, entries, what each program slot
 *      holds, read 4 KiB per call), SETUP (as SLOT SETUP, its refusals); the helper's ops refused in
 *      the normal build without any write (and flash.c's refusal of RELOCATE and BACK)
 *  10  MAINT=1 only (the maintenance helper): flash.c's helper region (set once from the slot that
 *      runs, its refusals) and its asset read guard (every edge), RELOCATE (case B of plan 14: the
 *      copy, the table byte for byte as the stock updater leaves a virgin unit, slot A stock, blank,
 *      ours or anything else; a copy cut after the erase of sector 0, after a failed page 0 write
 *      and after 50 sectors, each followed by a RELOCATE that ends byte exact; every refusal before
 *      any write; failing writes and erases), TARGET 1 (refused "done" over a golden stock slot,
 *      any tail), STOCK, BACK TO STOCK (the golden table byte for byte from 14 and 15 entries, slot
 *      A or B running; from the stock slot (case B) RELOCATE's table change alone with a stock
 *      program in slot A, refused without one; its refusals: no golden stock, a trial, an unknown
 *      table), the guards gone after a table write
 *  11  MAINT=1 only, plan 15 (WRITE VOICE): flash.c's read exception (whole reads inside the VOICE
 *      region only, every edge; the other asset ranges still refused) and its VOICE writers
 *      (refused outside the region and unaligned before stage 1, both ends written and verified
 *      through the exception); upds_hal_voice, TARGET 2's header check (a good header with and
 *      without a list, a bad index, a bad list, the wrong length, the table's VOICE entry not
 *      the golden one; the used bytes taken from the table; nothing written); the VOICE job (good
 *      with and without a list, the golden VOICE, a data byte changed, the header erased, the
 *      list damaged, the table entry changed; 4 KiB summed per call, nothing written); the commit
 *      (VOICE arg 1, review M1): without a kept header, the header written over blank pages the
 *      last page first, again (kept, nothing written), a data byte wrong (why=sum), header pages
 *      with other bytes or another header (why=head), a failing page program (page 0 stays blank),
 *      a refused TARGET 2 drops the kept header. Group 9 of the normal builds: TARGET 2, the check
 *      and the commit refused (maint) without a flash read
 * Built three times by check.sh (BT=0, BT=1, and BT=1 MAINT=1). Argument: the golden dump (its stock
 * program for the golden CRC; groups 9 and 10 skip those checks without it). Exit code 0 when
 * everything passes.
 */
#include <setjmp.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* ---- stage 1 replaced ----------------------------------------------------------------- */

#define STAGE1_H
#define FLASH_HOST
#define S1_THUNK_LIT 0x008011C4U
#define R_IRQ_MASK   0x00401000U

static uint32_t fake_irq_mask = 0x00180000U, fake_thunk = 0x00805011U, fake_other;
static uint32_t cpsr_i;

static volatile uint32_t *fake_reg(uint32_t a)
{
	if (a == R_IRQ_MASK)
		return &fake_irq_mask;
	if (a == S1_THUNK_LIT)
		return &fake_thunk;
	return &fake_other;
}
#define REG32(a) (*fake_reg(a))

static uint8_t *chip;			/* 16 MiB behind the stage 1 stubs */
static uint32_t s1_reads, s1_writes, s1_erases, s1_bad_irq, s1_fail_writes;
static uint32_t s1_erase_budget = 0xFFFFFFFFU;	/* erase attempts that succeed, then all fail */
static uint32_t s1_violations, s1_first_bad;
static uint32_t allow_slot;		/* the inactive slot the test allows writes to, 0: none */
static uint32_t allow_voice;		/* 1: writes to the VOICE region allowed (plan 15) */
static void (*s1_after)(uint32_t kind, uint32_t addr);	/* 1 erase, 2 page program, after success */

/* every erase and page program must lie in the trial sector, the table sector or the allowed slot */
static void s1_range_check(uint32_t addr, uint32_t len)
{
	uint32_t end = addr + len;

	/* the trial sector 0xC17000, the table sector 0x6000, a slot of 0xDF000 bytes (the values of
	 * platform.h, which is included below) */
	if ((addr >= 0x00C17000U && end <= 0x00C18000U) || (addr >= 0x6000U && end <= 0x7000U) ||
	    (allow_slot && addr >= allow_slot && end <= allow_slot + 0xDF000U) ||
	    (allow_voice && addr >= 0x0012A000U && end <= 0x006C0000U))
		return;
	if (!s1_violations++)
		s1_first_bad = addr;
}

static void s1_check_irq(void)
{
	if (!cpsr_i || fake_irq_mask != 0)
		s1_bad_irq++;
}

static uint32_t s1_hw_flash_read_pages(uint32_t page, void *buf, uint32_t n)
{
	s1_check_irq();
	s1_reads++;
	if (((uintptr_t)buf & 3) || page > 0xFFFF || page * 256U + n * 256U > 0x1000000U)
		return 0;
	memcpy(buf, chip + page * 256U, n * 256U);
	return 1;
}

static uint32_t s1_hw_flash_write_pages(uint32_t page, const void *buf, uint32_t n)
{
	const uint8_t *b = buf;
	uint32_t i;

	s1_check_irq();
	s1_writes++;
	if (s1_fail_writes) {
		s1_fail_writes--;
		return 0;
	}
	if ((uintptr_t)buf & 3)
		return 0;
	s1_range_check(page * 256U, n * 256U);
	for (i = 0; i < n * 256U; i++)
		chip[page * 256U + i] &= b[i];
	if (s1_after)
		s1_after(2, page * 256U);
	return 1;
}

static uint32_t s1_hw_flash_erase_4k(uint32_t sector)
{
	s1_check_irq();
	s1_erases++;
	if (s1_erase_budget != 0xFFFFFFFFU) {
		if (!s1_erase_budget)
			return 0;
		s1_erase_budget--;
	}
	s1_range_check(sector * 4096U, 4096);
	memset(chip + sector * 4096U, 0xFF, 4096);
	if (s1_after)
		s1_after(1, sector * 4096U);
	return 1;
}

#include "platform.h"
#include "app.h"
#include "drivers.h"
#include "audio.h"
#include "updproto.h"
#if BT
#include "bt_host.h"
#endif

const struct irq_patch upd_thunk_patch = { S1_THUNK_LIT, 0x00209E19U, 0x00805011U };

/* ---- the rest of the platform, faked ------------------------------------------------------ */

static uint64_t fake_us;
static uint32_t now_ms;

uint32_t crit_enter(void)
{
	uint32_t old = cpsr_i ? CPSR_I : 0;

	cpsr_i = 1;
	return old;
}

void crit_exit(uint32_t saved)
{
	cpsr_i = saved & CPSR_I ? 1 : 0;
}

uint64_t uptime_us(void) { return fake_us += 7; }
uint32_t uptime_ms(void) { return now_ms; }
void wdt_feed(void) { }
void ev_register(uint16_t type, ev_handler fn) { (void)type; (void)fn; }
int ev_post(uint16_t type, uint16_t aux, uint32_t arg) { (void)type; (void)aux; (void)arg; return 0; }

/* the log: every line (log_printf and log_bare) is kept, to look for what was said */
static char logtext[1 << 16];
static uint32_t loglen;

static void log_add(const char *fmt, va_list ap)
{
	int n;

	if (loglen > sizeof(logtext) - 400)
		return;
	n = vsnprintf(logtext + loglen, 380, fmt, ap);
	if (n > 0)
		loglen += (uint32_t)(n > 379 ? 379 : n);
	logtext[loglen++] = '\n';
	logtext[loglen] = 0;
}

void log_printf(const char *fmt, ...)
{
	va_list ap;

	va_start(ap, fmt);
	log_add(fmt, ap);
	va_end(ap);
}

void log_bare(const char *fmt, ...)
{
	va_list ap;

	va_start(ap, fmt);
	log_add(fmt, ap);
	va_end(ap);
}

int fmt_snprintf(char *buf, uint32_t size, const char *fmt, ...)
{
	va_list ap;
	int n;

	va_start(ap, fmt);
	n = vsnprintf(buf, size, fmt, ap);
	va_end(ap);
	return n;
}

static void log_clear(void)
{
	loglen = 0;
	logtext[0] = 0;
}

static int log_has(const char *s)
{
	return strstr(logtext, s) != 0;
}

void *mem_alloc(uint32_t n) { return malloc(n); }
void mem_free(void *p) { free(p); }

/* the running slot as the XIP window and the table say */
static uint32_t host_run, host_xip;
uint32_t upd_running_slot(void) { return host_run; }
uint32_t upd_xip_slot(void) { return host_xip; }

/* power_soft_reset never returns on the unit: here it jumps back to with_reset() */
static jmp_buf rst_jb;
static int rst_armed;
static uint32_t reset_calls;

void power_soft_reset(void)
{
	reset_calls++;
	if (!rst_armed) {
		printf("FAIL power_soft_reset called outside with_reset\n");
		exit(3);
	}
	longjmp(rst_jb, 1);
}

/* keys: plus (or another code) is held while the time is before key_release_at */
static uint32_t key_code_held = KEY_CODE_UP, key_release_at;

uint32_t keys_held_now(uint32_t *mv)
{
	*mv = 3300;
	return now_ms < key_release_at ? key_code_held : KEY_NONE;
}

void delay_ms(uint32_t ms) { now_ms += ms; }

/* audio: the beeps asked for; busy for busy_polls loop passes (or always when audio_forced) */
static uint32_t beeps[8], nbeeps, busy_polls, audio_forced, loop_passes;

int audio_beep(uint32_t n)
{
	if (nbeeps < 8)
		beeps[nbeeps++] = n;
	busy_polls = 3;
	return 0;
}

uint32_t audio_busy(void)
{
	if (audio_forced)
		return 1;
	return busy_polls ? busy_polls-- : 0;
}

void platform_loop_once(void)
{
	loop_passes++;
	now_ms++;
}

/* one software timer; advance_to() runs it as the tick would */
static struct {
	int active;
	uint64_t due_us, period_us;
	uint32_t delay_us;
	swt_cb cb;
	void *arg;
} ft;
static int ft_fail;
static uint32_t ft_starts;

int timer_start(uint32_t delay_us, uint32_t period_us, swt_cb cb, void *arg)
{
	if (ft_fail)
		return -1;
	ft.active = 1;
	ft.delay_us = delay_us;
	ft.due_us = (uint64_t)now_ms * 1000U + delay_us;
	ft.period_us = period_us;
	ft.cb = cb;
	ft.arg = arg;
	ft_starts++;
	return 0;
}

void timer_stop(int id)
{
	(void)id;
	ft.active = 0;
}

static void advance_to(uint32_t ms)
{
	while (ft.active && ft.due_us <= (uint64_t)ms * 1000U) {
		now_ms = (uint32_t)(ft.due_us / 1000U);
		ft.cb(0, ft.arg);
		if (ft.active)
			ft.due_us += ft.period_us;
	}
	now_ms = ms;
}

#if BT
static struct settings fake_set;
static uint32_t fake_bt_state = BT_ST_OFF;

const struct settings *settings_get(void) { return &fake_set; }
uint32_t bt_host_state(void) { return fake_bt_state; }
#endif

#include "../platform/flash.c"
#include "../app/slot.c"

/* ---- checks --------------------------------------------------------------------------- */

static int failures, checks, xfails;

#define CHECK(cond, ...) do {						\
	checks++;							\
	if (!(cond)) {							\
		failures++;						\
		printf("FAIL %s:%d: ", __FILE__, __LINE__);		\
		printf(__VA_ARGS__);					\
		printf("\n");						\
	}								\
} while (0)

/* a check the firmware fails: reported, not counted as a failure */
#define XFAIL(cond, ...) do {						\
	checks++;							\
	if (!(cond)) {							\
		xfails++;						\
		printf("XFAIL firmware: ");				\
		printf(__VA_ARGS__);					\
		printf("\n");						\
	}								\
} while (0)

static int group_c0, group_f0;

static void group_begin(void)
{
	group_c0 = checks;
	group_f0 = failures;
}

static void group_end(const char *name)
{
	CHECK(s1_violations == 0, "%s: %lu stage 1 writes outside trial sector, table sector and "
	      "allowed slot (first %08lx)", name, UL(s1_violations), UL(s1_first_bad));
	CHECK(s1_bad_irq == 0, "%s: stage 1 called with IRQs on", name);
	printf("  %-52s %4d checks, %d failed\n", name, checks - group_c0, failures - group_f0);
}

/* ---- the golden file table as our install leaves it ------------------------------------ */

/* the first 452 bytes of the golden file table (flash 0x6000; the rest of
 * the sector is 0xFF): 14 entries, PROG at 0x6C0000 (entry 4) */
static const uint8_t golden_table[452] = {
	0x0e, 0x00, 0x00, 0x00, 0x01, 0x01, 0x42, 0x49, 0x4f, 0x53, 0x31, 0x00, 0x18, 0x00, 0x00, 0x00,
	0x00, 0x80, 0x00, 0x00, 0x00, 0x50, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0xff, 0xff, 0xff, 0xff,
	0x00, 0x01, 0x00, 0x00, 0x01, 0x01, 0x47, 0x49, 0x46, 0x00, 0x00, 0x00, 0x20, 0x00, 0x00, 0x00,
	0x00, 0xe0, 0x00, 0x00, 0x00, 0x80, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0xff, 0xff, 0xff, 0xff,
	0x00, 0x02, 0x00, 0x00, 0x01, 0x01, 0x46, 0x4f, 0x4e, 0x54, 0x00, 0x00, 0x50, 0x04, 0x00, 0x00,
	0x00, 0x60, 0x01, 0x00, 0x60, 0x30, 0x11, 0x00, 0x00, 0x00, 0x00, 0x00, 0xff, 0xff, 0xff, 0xff,
	0x01, 0x03, 0x00, 0x00, 0x01, 0x00, 0x56, 0x4f, 0x49, 0x43, 0x45, 0x00, 0x58, 0x16, 0x00, 0x00,
	0x00, 0xa0, 0x12, 0x00, 0x00, 0x67, 0x58, 0x00, 0x00, 0x00, 0x00, 0x00, 0xff, 0xff, 0xff, 0xff,
	0x00, 0x04, 0x00, 0x00, 0x01, 0x01, 0x50, 0x52, 0x4f, 0x47, 0x00, 0x00, 0x7c, 0x03, 0x00, 0x00,
	0x00, 0x00, 0x6c, 0x00, 0xb0, 0x26, 0x0d, 0x00, 0x00, 0x00, 0x00, 0x00, 0xff, 0xff, 0xff, 0xff,
	0x00, 0x05, 0x00, 0x00, 0x01, 0x01, 0x42, 0x4f, 0x41, 0x52, 0x44, 0x00, 0x04, 0x00, 0x00, 0x00,
	0x00, 0xf0, 0x79, 0x00, 0x40, 0x03, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0xff, 0xff, 0xff, 0xff,
	0x01, 0x06, 0x00, 0x00, 0x01, 0x01, 0x50, 0x52, 0x4f, 0x47, 0x31, 0x00, 0x7c, 0x03, 0x00, 0x00,
	0x00, 0x00, 0x7a, 0x00, 0xb0, 0x26, 0x0d, 0x00, 0x00, 0x00, 0x00, 0x00, 0xff, 0xff, 0xff, 0xff,
	0x00, 0x07, 0x00, 0x00, 0x01, 0x01, 0x42, 0x4f, 0x41, 0x52, 0x31, 0x00, 0x04, 0x00, 0x00, 0x00,
	0x00, 0xf0, 0x87, 0x00, 0x40, 0x03, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0xff, 0xff, 0xff, 0xff,
	0x01, 0x08, 0x00, 0x00, 0x01, 0x01, 0x50, 0x46, 0x49, 0x4c, 0x45, 0x00, 0x40, 0x01, 0x00, 0x00,
	0x00, 0x00, 0x88, 0x00, 0x00, 0x00, 0x05, 0x00, 0x00, 0x00, 0x00, 0x00, 0xff, 0xff, 0xff, 0xff,
	0x01, 0x09, 0x00, 0x00, 0x01, 0x01, 0x4c, 0x45, 0x41, 0x56, 0x45, 0x00, 0xc0, 0x07, 0x00, 0x00,
	0x00, 0x00, 0x8d, 0x00, 0x00, 0xf0, 0x1e, 0x00, 0x00, 0x00, 0x00, 0x00, 0xff, 0xff, 0xff, 0xff,
	0x01, 0x0a, 0x00, 0x00, 0x01, 0x01, 0x4d, 0x4f, 0x56, 0x49, 0x45, 0x00, 0x80, 0x05, 0x00, 0x00,
	0x00, 0x00, 0xac, 0x00, 0x00, 0x00, 0x16, 0x00, 0x00, 0x00, 0x00, 0x00, 0xff, 0xff, 0xff, 0xff,
	0x01, 0x0b, 0x00, 0x00, 0x01, 0x01, 0x50, 0x49, 0x43, 0x00, 0x00, 0x00, 0x00, 0x01, 0x00, 0x00,
	0x00, 0x00, 0xc2, 0x00, 0x00, 0x00, 0x04, 0x00, 0x00, 0x00, 0x00, 0x00, 0xff, 0xff, 0xff, 0xff,
	0x01, 0x0c, 0x00, 0x00, 0x01, 0x01, 0x41, 0x4c, 0x41, 0x52, 0x4d, 0x00, 0x00, 0x0c, 0x00, 0x00,
	0x00, 0x00, 0xc6, 0x00, 0x00, 0x00, 0x30, 0x00, 0x00, 0x00, 0x00, 0x00, 0xff, 0xff, 0xff, 0xff,
	0x01, 0x0d, 0x00, 0x00, 0x01, 0x01, 0x44, 0x49, 0x56, 0x4d, 0x00, 0x00, 0x80, 0x02, 0x00, 0x00,
	0x00, 0x00, 0xf6, 0x00, 0x00, 0x00, 0x08, 0x00, 0x00, 0x00, 0x00, 0x00, 0xff, 0xff, 0xff, 0xff,
	0x01, 0x0e, 0x00, 0x00,
};

static void set_name(uint8_t *t, uint32_t i, const char *n)
{
	uint32_t k, end = 0;

	for (k = 0; k < 6; k++) {
		if (!n[k])
			end = 1;
		t[4 + 32 * i + 2 + k] = end ? 0 : (uint8_t)n[k];
	}
}

static void table_installed(uint8_t *t)
{
	memset(t, 0xFF, FLASH_TABLE_BYTES);
	memcpy(t, golden_table, sizeof(golden_table));
	set_name(t, 4, "PROG1");
	set_name(t, 5, "BOAR1");
	set_name(t, 6, "PROG");
	set_name(t, 7, "BOARD");
}

static void put32(uint8_t *p, uint32_t v)
{
	p[0] = (uint8_t)v;
	p[1] = (uint8_t)(v >> 8);
	p[2] = (uint8_t)(v >> 16);
	p[3] = (uint8_t)(v >> 24);
}

static uint32_t get32(const uint8_t *p)
{
	return (uint32_t)p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24;
}

/* ---- fixtures ---------------------------------------------------------------------------- */

static uint8_t *ref;			/* a copy of the chip to compare with */

/* The chip: the installed table (setup: the 15 entry table with PROGB; prog: the slot the table's
 * PROG names), the stock program's id, our header in slot A and B as asked, no trial record. */
static void fx(int setup, uint32_t prog, int hdr_a, int hdr_b)
{
	uint8_t t[FLASH_TABLE_BYTES], u[FLASH_TABLE_BYTES];

	memset(chip, 0xFF, FLASH_SIZE);
	table_installed(t);
	if (setup) {
		if (slot_table_build(SLOT_TAB_SETUP, SLOT_A, t, u) != SLOT_TAB_OK)
			abort();
		memcpy(t, u, sizeof(t));
		if (prog == SLOT_B) {
			if (slot_table_build(SLOT_TAB_SWAP, SLOT_A, t, u) != SLOT_TAB_OK)
				abort();
			memcpy(t, u, sizeof(t));
		}
	} else if (prog != SLOT_A) {
		abort();
	}
	memcpy(chip + FLASH_TABLE, t, FLASH_TABLE_BYTES);
	memcpy(chip + SLOT_STOCK, SLOT_STOCK_ID, sizeof(SLOT_STOCK_ID) - 1);
	if (hdr_a)
		memcpy(chip + SLOT_A, SLOT_HEADER, SLOT_HEADER_LEN);
	if (hdr_b)
		memcpy(chip + SLOT_B, SLOT_HEADER, SLOT_HEADER_LEN);
	s1_fail_writes = 0;
	s1_erase_budget = 0xFFFFFFFFU;
	s1_after = 0;
	allow_slot = 0;
	allow_voice = 0;
	key_code_held = KEY_CODE_UP;
	key_release_at = 0;
	audio_forced = 0;
	ft_fail = 0;
	nbeeps = 0;
	now_ms = 0;
#if BT
	memset(&fake_set, 0, sizeof(fake_set));
	/* the helper confirms only with the radio working, whatever the setting
	 * (plan 14): its binary runs the other groups with the host on */
	fake_bt_state = MAINT ? BT_ST_ON : BT_ST_OFF;
#endif
}

/* the trial record bytes written directly (hand: the TBXM header of a swap by hand) */
static void trial_put_by(uint32_t slot, uint32_t gen, uint32_t marks, int conf, int closed, uint32_t hand)
{
	uint8_t *r = chip + FLASH_TRIAL_START;
	uint32_t i;

	memset(r, 0xFF, SLOT_NOTES_AT);
	slot_trial_header(r, slot, gen, hand);
	for (i = 0; i < marks; i++)
		r[SLOT_TRIAL_MARK_AT + i] = 0;
	if (conf)
		put32(r + SLOT_TRIAL_CONF_AT, 0);
	if (closed)
		put32(r + SLOT_TRIAL_CLOSE_AT, 0);
}

static void trial_put(uint32_t slot, uint32_t gen, uint32_t marks, int conf, int closed)
{
	trial_put_by(slot, gen, marks, conf, closed, 0);
}

static void trial_damaged(void)
{
	uint8_t *r = chip + FLASH_TRIAL_START;

	trial_put(SLOT_A, 1, 0, 0, 0);
	r[5] ^= 0x10;			/* the CRC no longer matches */
}

static void note_put(uint32_t slot)
{
	uint8_t *n = chip + FLASH_TRIAL_START + SLOT_NOTES_AT;

	put32(n + 4 * slot_notes_used(n), slot);
}

static struct slot_trial trial_now(void)
{
	struct slot_trial t;

	slot_trial_parse(chip + FLASH_TRIAL_START, &t);
	return t;
}

static uint32_t table_prog(void)
{
	return slot_table_find(chip + FLASH_TABLE, "PROG");
}

static uint32_t wr_ops(void)
{
	return s1_writes + s1_erases;
}

static uint32_t notes_used_now(void)
{
	return slot_notes_used(chip + FLASH_TRIAL_START + SLOT_NOTES_AT);
}

static void ref_save(void)
{
	memcpy(ref, chip, FLASH_SIZE);
}

/* the number of sectors that differ from ref outside the trial sector, the table sector and the
 * slot allowed (0: none) */
static uint32_t outside_diff(int trial_ok, int table_ok, uint32_t slot_ok)
{
	uint32_t s, n = 0, a;

	for (s = 0; s < FLASH_SIZE / FLASH_SECTOR; s++) {
		a = s * FLASH_SECTOR;
		if ((trial_ok && a == FLASH_TRIAL_START) || (table_ok && a == FLASH_TABLE) ||
		    (slot_ok && a >= slot_ok && a < slot_ok + SLOT_SIZE))
			continue;
		n += memcmp(chip + a, ref + a, FLASH_SECTOR) != 0;
	}
	return n;
}

/* a boot of slot_boot as stage 1 leaves it: the XIP window and the table agree unless asked */
static void boot_fn(void) { slot_boot(); }
static void keyboot_fn(void) { slot_key_boot(); }
static void cmd_swap_fn(void) { slot_cmd(CMD_SLOT_SWAP); }

static uint32_t with_reset(void (*fn)(void))
{
	volatile uint32_t before = reset_calls;

	rst_armed = 1;
	if (!setjmp(rst_jb))
		fn();
	rst_armed = 0;
	return reset_calls - before;
}

static void unit_reset(uint32_t run, uint32_t xip)
{
	host_run = run;
	host_xip = xip;
	memset(&sl, 0, sizeof(sl));
	guard_set = guard_running = guard_inactive = 0;
#if MAINT
	maint_set = maint_region = maint_running = 0;
#endif
	ft.active = 0;
	log_clear();
}

/* returns the number of resets asked for */
static uint32_t boot(uint32_t run, uint32_t xip)
{
	unit_reset(run, xip);
	return with_reset(boot_fn);
}

/* ---- 1: slot_boot -------------------------------------------------------------------------- */

static void test_boot(void)
{
	struct slot_trial t;
	uint32_t i, ops, rs;

	group_begin();

	/* no record, with and without PROGB */
	fx(1, SLOT_A, 1, 1);
	ref_save();
	ops = wr_ops();
	rs = boot(SLOT_A, SLOT_A);
	CHECK(rs == 0 && wr_ops() == ops, "no record: nothing written, no reset");
	CHECK(flash_slot_inactive() == SLOT_B && sl.other == SLOT_B && sl.progb, "A running, PROGB: "
	      "the inactive slot is B");
	CHECK(outside_diff(0, 0, 0) == 0, "no record: the chip is unchanged");
	fx(1, SLOT_B, 1, 1);
	rs = boot(SLOT_B, SLOT_B);
	CHECK(rs == 0 && flash_slot_inactive() == SLOT_A, "B running: the inactive slot is A");
	fx(0, SLOT_A, 1, 1);
	ops = wr_ops();
	rs = boot(SLOT_A, SLOT_A);
	CHECK(rs == 0 && wr_ops() == ops && !sl.progb && flash_slot_inactive() == SLOT_B,
	      "table without PROGB: nothing written; the inactive slot is still B (see report)");
	CHECK(slot_running() == SLOT_A, "slot_running: the table agrees");

	/* the two sources must agree and name A or B */
	fx(1, SLOT_A, 1, 1);
	boot(SLOT_A, SLOT_B);
	CHECK(flash_slot_inactive() == 0 && sl.other == 0, "XIP window B, table A: no inactive slot");
	boot(SLOT_B, SLOT_B);
	CHECK(flash_slot_inactive() == 0 && sl.other == 0 && slot_running() == 0,
	      "running B, table A: no inactive slot, slot_running 0");
	boot(SLOT_A, SLOT_A);
	CHECK(flash_slot_inactive() == SLOT_B, "A, A, table A: B (control)");
	boot(SLOT_STOCK, SLOT_STOCK);
	CHECK(flash_slot_inactive() == 0, "running the stock program: no inactive slot");
	boot(0, 0);
	CHECK(flash_slot_inactive() == 0, "no running slot: no inactive slot");
	fx(1, SLOT_B, 1, 1);
	boot(SLOT_A, SLOT_A);
	CHECK(flash_slot_inactive() == 0, "running A, table B: no inactive slot");

	/* the stock program found in an entry (PROG1) by its id: it lies in neither slot here */
	fx(1, SLOT_A, 1, 1);
	boot(SLOT_A, SLOT_A);
	CHECK(sl.stock == SLOT_STOCK, "the stock program is found by its id at 0x6C0000");

	/* open trial of the running slot: one mark per boot */
	for (i = 0; i < 3; i++) {
		fx(1, SLOT_A, 1, 1);
		trial_put(SLOT_A, 4, i, 0, 0);
		ref_save();
		ops = wr_ops();
		rs = boot(SLOT_A, SLOT_A);
		t = trial_now();
		CHECK(rs == 0 && t.state == SLOT_TRIAL_OPEN && t.marks == i + 1 && t.gen == 4 &&
		      wr_ops() == ops + 1, "open trial with %lu marks: one mark added (now %lu)", UL(i),
		      UL(t.marks));
		CHECK(outside_diff(1, 0, 0) == 0 && table_prog() == SLOT_A,
		      "mark %lu: only the trial sector changed, the table stays", UL(i));
	}
	/* a whole run of boots from a fresh trial: 3 boots count, the 4th reverts */
	fx(1, SLOT_A, 1, 1);
	trial_put(SLOT_A, 1, 0, 0, 0);
	for (i = 1; i <= 3; i++) {
		rs = boot(SLOT_A, SLOT_A);
		CHECK(rs == 0 && trial_now().marks == i, "boot %lu of the trial counted", UL(i));
	}
	ref_save();
	rs = boot(SLOT_A, SLOT_A);
	CHECK(rs == 1 && table_prog() == SLOT_B, "4th boot without confirmation: the table names B, "
	      "reset called once");
	CHECK(log_has("slot: file table swapped (trial not confirmed)"), "the revert is logged");
	t = trial_now();
	CHECK(t.state == SLOT_TRIAL_OPEN && t.slot == SLOT_A && t.marks == 3,
	      "the record is still the open trial of A at the reset");
	CHECK(outside_diff(0, 1, 0) == 0, "the revert changed only the table");
	/* the next boot (B runs): the record is closed, no more swaps */
	ops = wr_ops();
	rs = boot(SLOT_B, SLOT_B);
	t = trial_now();
	CHECK(rs == 0 && t.state == SLOT_TRIAL_CLOSED && wr_ops() == ops + 1 && table_prog() == SLOT_B,
	      "the next boot of B closes the record (one program), no reset");
	CHECK(flash_slot_inactive() == SLOT_A, "B runs: the inactive slot is A");
	ops = wr_ops();
	for (i = 0; i < 3; i++)
		rs += boot(SLOT_B, SLOT_B);
	CHECK(rs == 0 && wr_ops() == ops && table_prog() == SLOT_B, "more boots of B: nothing written");
	/* even if the unit is put back on A by hand: the record is closed, no revert and no mark */
	fx(1, SLOT_A, 1, 1);
	trial_put(SLOT_A, 1, 3, 0, 1);
	ops = wr_ops();
	rs = boot(SLOT_A, SLOT_A);
	CHECK(rs == 0 && wr_ops() == ops && table_prog() == SLOT_A, "closed record of A, 3 marks: no loop");

	/* the revert wanted, the other slot may not start: normal boot, logged */
	fx(1, SLOT_A, 1, 0);
	trial_put(SLOT_A, 2, 3, 0, 0);
	ref_save();
	ops = wr_ops();
	rs = boot(SLOT_A, SLOT_A);
	CHECK(rs == 0 && wr_ops() == ops && table_prog() == SLOT_A && outside_diff(0, 0, 0) == 0,
	      "revert with no header in B: no swap, no reset, nothing written");
	CHECK(log_has("not done: image"), "the refusal (image) is logged");
	slot_start(1);
	advance_to(60000);
	t = trial_now();
	CHECK(t.state == SLOT_TRIAL_CONFIRMED && t.marks == 3, "the trial is confirmed after the refused "
	      "revert");
	fx(1, SLOT_A, 1, 1);
	trial_put(SLOT_A, 2, 3, 0, 0);
	note_put(SLOT_B);
	ops = wr_ops();
	rs = boot(SLOT_A, SLOT_A);
	CHECK(rs == 0 && wr_ops() == ops && table_prog() == SLOT_A, "revert with a change note for B: "
	      "no swap, no reset");
	CHECK(log_has("not done: noted"), "the refusal (noted) is logged");
	slot_start(1);
	advance_to(60000);
	CHECK(trial_now().state == SLOT_TRIAL_CONFIRMED, "confirmation after the noted refusal");
	fx(1, SLOT_A, 1, 1);
	trial_put(SLOT_A, 2, 3, 0, 0);
	ops = wr_ops();
	rs = boot(SLOT_A, SLOT_B);	/* the XIP window disagrees: no inactive slot */
	CHECK(rs == 0 && wr_ops() == ops && table_prog() == SLOT_A && log_has("not done: noslot"),
	      "revert without an inactive slot: no swap, logged (noslot)");
	/* a note for A does not stop a revert to B */
	fx(1, SLOT_A, 1, 1);
	trial_put(SLOT_A, 2, 3, 0, 0);
	note_put(SLOT_A);
	rs = boot(SLOT_A, SLOT_A);
	CHECK(rs == 1 && table_prog() == SLOT_B, "a note for the running slot does not stop the revert");

	/* an open trial of a slot that does not run: closed */
	fx(1, SLOT_A, 1, 1);
	trial_put(SLOT_B, 3, 1, 0, 0);
	ops = wr_ops();
	rs = boot(SLOT_A, SLOT_A);
	t = trial_now();
	CHECK(rs == 0 && t.state == SLOT_TRIAL_CLOSED && wr_ops() == ops + 1 && table_prog() == SLOT_A,
	      "open trial of B while A runs: closed, no swap, no reset");
	ops = wr_ops();
	boot(SLOT_A, SLOT_A);
	CHECK(wr_ops() == ops, "and the next boot writes nothing");
	/* and with 3 marks: a trial of the other slot that never started is closed, not reverted */
	fx(1, SLOT_A, 1, 1);
	trial_put(SLOT_B, 3, 3, 0, 0);
	rs = boot(SLOT_A, SLOT_A);
	CHECK(rs == 0 && trial_now().state == SLOT_TRIAL_CLOSED && table_prog() == SLOT_A,
	      "open trial of B with 3 marks while A runs: closed, no revert");

	/* confirmed, closed, damaged, none: nothing written */
	fx(1, SLOT_A, 1, 1);
	trial_put(SLOT_A, 3, 3, 1, 0);
	ref_save();
	ops = wr_ops();
	rs = boot(SLOT_A, SLOT_A);
	CHECK(rs == 0 && wr_ops() == ops && outside_diff(0, 0, 0) == 0 && trial_now().state ==
	      SLOT_TRIAL_CONFIRMED, "confirmed record (3 marks): nothing written");
	fx(1, SLOT_A, 1, 1);
	trial_put(SLOT_B, 3, 2, 0, 1);
	ops = wr_ops();
	rs = boot(SLOT_A, SLOT_A);
	CHECK(rs == 0 && wr_ops() == ops, "closed record: nothing written");
	fx(1, SLOT_A, 1, 1);
	trial_damaged();
	ref_save();
	ops = wr_ops();
	rs = boot(SLOT_A, SLOT_A);
	CHECK(rs == 0 && wr_ops() == ops && trial_now().state == SLOT_TRIAL_DAMAGED &&
	      outside_diff(0, 0, 0) == 0, "damaged record: nothing written");
	/* confirmed record of the other slot and of a stale generation: nothing */
	fx(1, SLOT_B, 1, 1);
	trial_put(SLOT_A, 3, 1, 1, 0);
	ops = wr_ops();
	rs = boot(SLOT_B, SLOT_B);
	CHECK(rs == 0 && wr_ops() == ops, "confirmed record of A while B runs: nothing written");

	/* a mark that cannot be written: logged, the boot goes on */
	fx(1, SLOT_A, 1, 1);
	trial_put(SLOT_A, 5, 1, 0, 0);
	s1_fail_writes = 3;
	rs = boot(SLOT_A, SLOT_A);
	CHECK(rs == 0 && trial_now().marks == 1 && log_has("boot mark not written"),
	      "a mark that fails to write: logged, no reset");
	s1_fail_writes = 0;
	group_end("1 slot_boot");
}

/* ---- 2: slot_switch and power cuts -------------------------------------------------------- */

#define MAX_SNAP 12
static struct snap {
	uint8_t *data;
	uint32_t kind, addr;
} snaps[MAX_SNAP];
static uint32_t nsnap;

static void snap_take(uint32_t kind, uint32_t addr)
{
	if (nsnap >= MAX_SNAP)
		return;
	snaps[nsnap].data = malloc(FLASH_SIZE);
	memcpy(snaps[nsnap].data, chip, FLASH_SIZE);
	snaps[nsnap].kind = kind;
	snaps[nsnap].addr = addr;
	nsnap++;
}

static void snaps_free(void)
{
	uint32_t i;

	for (i = 0; i < nsnap; i++)
		free(snaps[i].data);
	nsnap = 0;
}

static int snap_in_table(uint32_t i)
{
	return snaps[i].addr >= FLASH_TABLE && snaps[i].addr < FLASH_TABLE + FLASH_SECTOR;
}

/* A whole switch from the slot run, power cut after every stage 1 erase and page program.
 * prior: 0 no record, 1 confirmed record of generation 9, 2 damaged. how: 0 slot_switch (the
 * update link), 1 plus held at power on, 2 SLOT SWAP (the swaps by hand: a TBXM record; on the
 * target's first boot plus is ignored). */
static void switch_cuts(uint32_t run, uint32_t prior, uint32_t how, const char *name)
{
	uint32_t other = run == SLOT_A ? SLOT_B : SLOT_A, gen_want = prior == 1 ? 10 : 1;
	uint32_t i, r, n_old = 0, n_new = 0, n_none = 0, seen_new = 0, bad_flip = 0, prog, rs, nt;
	struct slot_trial t;
	const char *why;
	uint8_t *final;

	fx(1, run, 1, 1);
	if (prior == 1)
		trial_put(run, 9, 2, 1, 0);
	else if (prior == 2)
		trial_damaged();
	boot(run, run);
	ref_save();
	allow_slot = 0;
	nsnap = 0;
	s1_after = snap_take;
	if (how) {
		now_ms = 0;
		key_release_at = 100000;
		r = with_reset(how == 1 ? keyboot_fn : cmd_swap_fn) == 1 ? UPD_R_OK : UPD_R_TABLE;
		key_release_at = 0;
	} else {
		r = slot_switch(NULL);
	}
	s1_after = 0;
	CHECK(r == UPD_R_OK, "%s: switch result %lu", name, UL(r));
	CHECK(nsnap >= 4 && nsnap < MAX_SNAP, "%s: %lu snapshots (trial erase, header, table erase, 2 table "
	      "pages)", name, UL(nsnap));
	CHECK(table_prog() == other, "%s: the table names the new slot", name);
	t = trial_now();
	CHECK(t.state == SLOT_TRIAL_OPEN && t.slot == other && t.gen == gen_want && t.marks == 0 && t.hand == !!how,
	      "%s: record open for the new slot, generation %lu (got %lu), %s", name, UL(gen_want), UL(t.gen),
	      how ? "TBXM" : "TBXT");
	CHECK(nsnap >= 2 && snaps[0].kind == 1 && snaps[0].addr == FLASH_TRIAL_START && snaps[1].kind == 2 &&
	      snaps[1].addr == FLASH_TRIAL_START && !snap_in_table(0) && !snap_in_table(1),
	      "%s: the trial sector erased and its header written before the table", name);
	CHECK(outside_diff(1, 1, 0) == 0, "%s: only the trial sector and the table sector changed", name);
	final = malloc(FLASH_SIZE);
	memcpy(final, chip, FLASH_SIZE);
	CHECK(!memcmp(final, snaps[nsnap - 1].data, FLASH_SIZE), "%s: the last snapshot is the end state",
	      name);
	nt = nsnap;
	for (i = 0; i < nt; i++) {
		memcpy(chip, snaps[i].data, FLASH_SIZE);
		prog = table_prog();
		if (!prog) {
			/* stage 1 finds no PROG: the unit would not boot (R2); only inside the rewrite */
			n_none++;
			CHECK(snap_in_table(i), "%s snap %lu (%s %08lx): no PROG outside the table rewrite", name,
			      UL(i), snaps[i].kind == 1 ? "erase" : "write", UL(snaps[i].addr));
			continue;
		}
		CHECK(prog == run || prog == other, "%s snap %lu: PROG %08lx is one of ours", name, UL(i),
		      UL(prog));
		rs = boot(prog, prog);
		t = trial_now();
		CHECK(rs == 0, "%s snap %lu: no reset", name, UL(i));
		if (prog == run) {
			n_old++;
			CHECK(!(t.state == SLOT_TRIAL_OPEN && t.slot == run), "%s snap %lu: old slot runs, the "
			      "record is not an open trial of it (state %s)", name, UL(i), slot_trial_name(t.state));
			CHECK(!seen_new, "%s snap %lu: the old slot after the new one", name, UL(i));
			if (seen_new)
				bad_flip++;
			CHECK(flash_slot_inactive() == other, "%s snap %lu: the new slot is inactive", name, UL(i));
		} else {
			n_new++;
			seen_new = 1;
			CHECK(t.state == SLOT_TRIAL_OPEN && t.slot == other && t.gen == gen_want && t.marks == 1,
			      "%s snap %lu: new slot on trial, generation %lu, 1 mark (state %s gen %lu marks %lu)",
			      name, UL(i), UL(gen_want), slot_trial_name(t.state), UL(t.gen), UL(t.marks));
			CHECK(t.hand == !!how, "%s snap %lu: the record says %s", name, UL(i), how ? "by hand" : "update");
			why = other_ok();
			CHECK(flash_slot_inactive() == run && !why, "%s snap %lu: the way back (old slot) may start "
			      "(%s)", name, UL(i), why ? why : "ok");
			if (how) {
				/* plus still held from the swap: ignored on this first boot */
				now_ms = 0;
				key_release_at = 100000;
				rs = with_reset(keyboot_fn);
				key_release_at = 0;
				CHECK(rs == 0 && table_prog() == other && log_has("plus ignored: first boot after a swap by hand"),
				      "%s snap %lu: plus held on the first boot of the target: ignored", name, UL(i));
			}
			/* the new build confirms itself */
			slot_start(1);
			advance_to(61000);
			CHECK(trial_now().state == SLOT_TRIAL_CONFIRMED, "%s snap %lu: confirmed", name, UL(i));
		}
	}
	CHECK(n_old >= 2 && n_new >= 1 && n_none >= 1 && bad_flip == 0,
	      "%s: snapshots: %lu old slot, %lu new slot, %lu no table", name, UL(n_old), UL(n_new),
	      UL(n_none));
	free(final);
	snaps_free();
}

static void test_switch(void)
{
	uint32_t r, ops;
	struct slot_trial t;
	uint8_t before[FLASH_TRIAL_SIZE];

	group_begin();
	switch_cuts(SLOT_A, 0, 0, "A to B, no record");
	switch_cuts(SLOT_B, 0, 0, "B to A, no record");
	switch_cuts(SLOT_A, 1, 0, "A to B, confirmed gen 9");
	switch_cuts(SLOT_B, 1, 0, "B to A, confirmed gen 9");
	switch_cuts(SLOT_A, 2, 0, "A to B, damaged record");

	/* refused without our header: nothing written */
	fx(1, SLOT_A, 1, 0);
	trial_put(SLOT_A, 3, 1, 1, 0);
	boot(SLOT_A, SLOT_A);
	ref_save();
	ops = wr_ops();
	r = slot_switch(NULL);
	CHECK(r == UPD_R_IMAGE && wr_ops() == ops && outside_diff(0, 0, 0) == 0,
	      "no header in the new slot: image, nothing written");
	fx(1, SLOT_A, 1, 1);
	memcpy(chip + SLOT_B, "TIMEBOX custom PROX ", SLOT_HEADER_LEN);
	boot(SLOT_A, SLOT_A);
	CHECK(slot_switch(NULL) == UPD_R_IMAGE, "a header that differs in its last byte: image");
	/* no inactive slot */
	fx(1, SLOT_A, 1, 1);
	boot(SLOT_A, SLOT_B);
	ops = wr_ops();
	CHECK(slot_switch(NULL) == UPD_R_NOSLOT && wr_ops() == ops, "no inactive slot: noslot, nothing written");

	/* a table that cannot be swapped: the record is untouched */
	fx(0, SLOT_A, 1, 1);			/* not set up: 14 entries */
	trial_put(SLOT_A, 6, 1, 1, 0);
	boot(SLOT_A, SLOT_A);
	memcpy(before, chip + FLASH_TRIAL_START, sizeof(before));
	ref_save();
	ops = wr_ops();
	r = slot_switch(NULL);
	CHECK(r == UPD_R_TABLE && wr_ops() == ops && !memcmp(before, chip + FLASH_TRIAL_START, sizeof(before)),
	      "table not set up: table, the record untouched, no stage 1 write");
	fx(1, SLOT_A, 1, 1);
	trial_put(SLOT_A, 6, 1, 1, 0);
	chip[FLASH_TABLE + 4 + 32 * 3 + 2] = 'X';	/* VOICE renamed */
	boot(SLOT_A, SLOT_A);
	memcpy(before, chip + FLASH_TRIAL_START, sizeof(before));
	ops = wr_ops();
	r = slot_switch(NULL);
	CHECK(r == UPD_R_TABLE && wr_ops() == ops && !memcmp(before, chip + FLASH_TRIAL_START, sizeof(before)),
	      "a table with another name: table, the record untouched");
	fx(1, SLOT_A, 1, 1);
	trial_put(SLOT_A, 6, 1, 1, 0);
	chip[FLASH_TABLE + 0x300] = 0x55;	/* slottab.c sees 512 bytes; flash.c wants the rest blank */
	boot(SLOT_A, SLOT_A);
	memcpy(before, chip + FLASH_TRIAL_START, sizeof(before));
	ops = wr_ops();
	r = slot_switch(NULL);
	CHECK(r == UPD_R_TABLE, "table sector with a stray byte after the 512 table bytes: table");
	CHECK(table_prog() == SLOT_A, "that table still names slot A");
	/* the pre-check is flash.c's own (flash_table_check): refused before the record is touched */
	CHECK(wr_ops() == ops && !memcmp(before, chip + FLASH_TRIAL_START, sizeof(before)),
	      "the stray byte is seen before any write: the old record and the notes kept");
	t = trial_now();
	CHECK(t.state != SLOT_TRIAL_OPEN || t.slot != SLOT_B, "no trial of B was started");
	chip[FLASH_TABLE + 0x300] = 0xFF;

	/* the generation */
	{
		static const struct { int kind; uint32_t gen, want; } g[] = {
			{ 0, 0, 1 }, { 1, 7, 8 }, { 2, 0, 1 }, { 3, 4, 5 }, { 4, 2, 3 }, { 5, 9, 10 },
		};
		uint32_t k;

		for (k = 0; k < sizeof(g) / sizeof(g[0]); k++) {
			fx(1, SLOT_A, 1, 1);
			if (g[k].kind == 1)
				trial_put(SLOT_A, g[k].gen, 1, 1, 0);	/* confirmed */
			else if (g[k].kind == 2)
				trial_damaged();
			else if (g[k].kind == 3)
				trial_put(SLOT_A, g[k].gen, 0, 0, 1);	/* closed */
			else if (g[k].kind == 4)
				trial_put(SLOT_B, g[k].gen, 0, 0, 0);	/* open, of the other slot */
			else if (g[k].kind == 5)
				trial_put(SLOT_B, g[k].gen, 0, 1, 1);	/* closed and confirmed */
			boot(SLOT_A, SLOT_A);
			if (g[k].kind == 4)
				CHECK(trial_now().state == SLOT_TRIAL_CLOSED, "closed by the boot");
			r = slot_switch(NULL);
			t = trial_now();
			CHECK(r == UPD_R_OK && t.state == SLOT_TRIAL_OPEN && t.slot == SLOT_B && t.gen == g[k].want,
			      "generation after record kind %d (gen %lu): %lu (want %lu)", g[k].kind, UL(g[k].gen),
			      UL(t.gen), UL(g[k].want));
		}
	}

	/* the notes are erased with the new trial: the slot just verified is no longer noted */
	fx(1, SLOT_A, 1, 1);
	boot(SLOT_A, SLOT_A);
	note_put(SLOT_B);
	CHECK(other_ok() && !strcmp(other_ok(), "noted"), "B noted: not startable");
	r = slot_switch(NULL);
	CHECK(r == UPD_R_OK && notes_used_now() == 0, "switch: the notes are gone with the sector");

	/* flash failures */
	fx(1, SLOT_A, 1, 1);
	trial_put(SLOT_A, 3, 1, 1, 0);
	boot(SLOT_A, SLOT_A);
	s1_erase_budget = 0;				/* the trial erase fails */
	ops = s1_writes;
	r = slot_switch(NULL);
	s1_erase_budget = 0xFFFFFFFFU;
	CHECK(r == UPD_R_TRIAL && table_prog() == SLOT_A && s1_writes == ops,
	      "trial sector erase fails: trial, the table untouched");
	fx(1, SLOT_A, 1, 1);
	trial_put(SLOT_A, 3, 1, 1, 0);
	boot(SLOT_A, SLOT_A);
	s1_fail_writes = 3;				/* the header program fails (3 tries) */
	r = slot_switch(NULL);
	s1_fail_writes = 0;
	t = trial_now();
	CHECK(r == UPD_R_TRIAL && table_prog() == SLOT_A && t.state == SLOT_TRIAL_NONE,
	      "header write fails: trial, the table untouched, no record (erased)");
	fx(1, SLOT_A, 1, 1);
	trial_put(SLOT_A, 3, 1, 1, 0);
	boot(SLOT_A, SLOT_A);
	s1_erase_budget = 1;				/* the trial erase works, every table erase fails */
	r = slot_switch(NULL);
	s1_erase_budget = 0xFFFFFFFFU;
	t = trial_now();
	CHECK(r == UPD_R_TABLE && table_prog() == SLOT_A && t.state == SLOT_TRIAL_OPEN && t.slot == SLOT_B,
	      "table rewrite fails: table; the record is open for B and the table names A");
	CHECK(log_has("the trial record is closed at the next boot"), "the failed switch is logged");
	ops = boot(SLOT_A, SLOT_A);
	CHECK(ops == 0 && trial_now().state == SLOT_TRIAL_CLOSED, "the next boot of A closes it");
	CHECK(flash_slot_inactive() == SLOT_B, "A can be updated again");
	group_end("2 slot_switch, power cuts");
}

/* ---- 3: slot_note_change ----------------------------------------------------------------- */

static void test_notes(void)
{
	uint32_t r, ops, i, e0;
	uint8_t *n;

	group_begin();
	fx(1, SLOT_A, 1, 1);
	boot(SLOT_A, SLOT_A);
	ref_save();
	/* written once per slot */
	r = slot_note_change(SLOT_B);
	n = chip + FLASH_TRIAL_START + SLOT_NOTES_AT;
	CHECK(r == UPD_R_OK && notes_used_now() == 1 && get32(n) == SLOT_B, "first note for B written");
	CHECK(outside_diff(1, 0, 0) == 0, "only the trial sector changed");
	ops = wr_ops();
	r = slot_note_change(SLOT_B);
	CHECK(r == UPD_R_OK && wr_ops() == ops && notes_used_now() == 1, "a second call adds nothing");
	r = slot_note_change(SLOT_A);
	CHECK(r == UPD_R_OK && notes_used_now() == 2 && get32(n + 4) == SLOT_A,
	      "another slot gets its own note");
	/* a noted slot is refused by the swap command and by the revert */
	ops = wr_ops();
	log_clear();
	CHECK(with_reset(cmd_swap_fn) == 0 && log_has("@@SLOT swap err=noted") && wr_ops() == ops &&
	      table_prog() == SLOT_A, "SLOT SWAP to a noted slot: err=noted, no reset, nothing written");
	CHECK(other_ok() && !strcmp(other_ok(), "noted"), "other_ok says noted");
	/* during a trial of the running slot: refused, nothing written */
	fx(1, SLOT_A, 1, 1);
	trial_put(SLOT_A, 2, 1, 0, 0);
	boot(SLOT_A, SLOT_A);
	ref_save();
	ops = wr_ops();
	r = slot_note_change(SLOT_B);
	CHECK(r == UPD_R_TRIAL && wr_ops() == ops && outside_diff(0, 0, 0) == 0,
	      "running slot on trial: trial, nothing written");
	/* confirmed: allowed, and the record stays */
	fx(1, SLOT_A, 1, 1);
	trial_put(SLOT_A, 2, 1, 1, 0);
	boot(SLOT_A, SLOT_A);
	r = slot_note_change(SLOT_B);
	CHECK(r == UPD_R_OK && notes_used_now() == 1 && trial_now().state == SLOT_TRIAL_CONFIRMED,
	      "confirmed record: the note is added, the record stays");
	/* an open trial of the other slot (stale) does not stop a note: boot closed it */
	fx(1, SLOT_A, 1, 1);
	trial_put(SLOT_B, 2, 0, 0, 0);
	boot(SLOT_A, SLOT_A);
	CHECK(slot_note_change(SLOT_B) == UPD_R_OK && notes_used_now() == 1, "stale trial of B: note added");
	/* full notes: the sector is erased first, only when no trial of the running slot is open */
	fx(1, SLOT_A, 1, 1);
	trial_put(SLOT_A, 5, 1, 1, 0);
	for (i = 0; i < SLOT_NOTES; i++)
		put32(chip + FLASH_TRIAL_START + SLOT_NOTES_AT + 4 * i, 0x00AB0000U + i);
	boot(SLOT_A, SLOT_A);
	CHECK(notes_used_now() == SLOT_NOTES, "64 notes, none for a slot of ours");
	s1_erase_budget = 0;
	e0 = s1_erases;
	r = slot_note_change(SLOT_B);
	s1_erase_budget = 0xFFFFFFFFU;
	CHECK(r == UPD_R_FLASH && notes_used_now() == SLOT_NOTES && s1_erases > e0,
	      "full, the erase fails: flash, the notes stay");
	e0 = s1_erases;
	r = slot_note_change(SLOT_B);
	CHECK(r == UPD_R_OK && s1_erases == e0 + 1 && notes_used_now() == 1 && get32(chip +
	      FLASH_TRIAL_START + SLOT_NOTES_AT) == SLOT_B, "full, no trial open: the sector erased, the "
	      "new note first");
	CHECK(trial_now().state == SLOT_TRIAL_NONE, "the old record went with the sector");
	fx(1, SLOT_A, 1, 1);
	trial_put(SLOT_A, 5, 1, 0, 0);
	for (i = 0; i < SLOT_NOTES; i++)
		put32(chip + FLASH_TRIAL_START + SLOT_NOTES_AT + 4 * i, 0x00AB0000U + i);
	boot(SLOT_A, SLOT_A);
	ref_save();
	e0 = s1_erases;
	r = slot_note_change(SLOT_B);
	CHECK(r == UPD_R_TRIAL && s1_erases == e0 && notes_used_now() == SLOT_NOTES &&
	      outside_diff(0, 0, 0) == 0, "full while the running slot is on trial: refused, no erase");
	/* the 64th note fits without an erase */
	fx(1, SLOT_A, 1, 1);
	trial_put(SLOT_A, 5, 1, 1, 0);
	for (i = 0; i < SLOT_NOTES - 1; i++)
		put32(chip + FLASH_TRIAL_START + SLOT_NOTES_AT + 4 * i, 0x00AB0000U + i);
	boot(SLOT_A, SLOT_A);
	e0 = s1_erases;
	r = slot_note_change(SLOT_B);
	CHECK(r == UPD_R_OK && s1_erases == e0 && notes_used_now() == SLOT_NOTES,
	      "63 notes: the 64th is written without an erase");
	group_end("3 slot_note_change");
}

/* ---- 4: slot_key_boot -------------------------------------------------------------------- */

static void test_key(void)
{
	uint32_t t0, rs, ops;

	group_begin();
	/* held for 3 s */
	fx(1, SLOT_A, 1, 1);
	boot(SLOT_A, SLOT_A);
	ref_save();
	now_ms = 1000;
	t0 = now_ms;
	key_release_at = t0 + 100000;
	nbeeps = 0;
	log_clear();
	rs = with_reset(keyboot_fn);
	CHECK(rs == 1 && table_prog() == SLOT_B, "plus held: the table swapped, reset called");
	CHECK(nbeeps == 1 && beeps[0] == 5, "the \"up\" beep (5), nothing else (%lu beeps)", UL(nbeeps));
	CHECK(now_ms - t0 >= 3000 && now_ms - t0 < 3200, "after 3 s, not before (%lu ms)", UL(now_ms - t0));
	CHECK(outside_diff(1, 1, 0) == 0, "only the trial sector and the table changed");
	CHECK(log_has("plus key at power on"), "logged");
	/* the next boot (B): a trial by hand of B, this boot counted */
	ops = wr_ops();
	CHECK(boot(SLOT_B, SLOT_B) == 0 && wr_ops() == ops + 1 && trial_now().hand && trial_now().marks == 1,
	      "next boot: the trial by hand of B counts its first boot");
	/* released after 1 s */
	fx(1, SLOT_A, 1, 1);
	boot(SLOT_A, SLOT_A);
	ref_save();
	now_ms = 5000;
	t0 = now_ms;
	key_release_at = t0 + 1000;
	nbeeps = 0;
	ops = wr_ops();
	rs = with_reset(keyboot_fn);
	CHECK(rs == 0 && nbeeps == 0 && wr_ops() == ops && table_prog() == SLOT_A, "released after 1 s: "
	      "normal boot, no beep, nothing written");
	CHECK(log_has("released after"), "the release is logged");
	/* released just before 3 s (at 2950 ms) and just after (3001 ms) */
	fx(1, SLOT_A, 1, 1);
	boot(SLOT_A, SLOT_A);
	now_ms = 0;
	key_release_at = 2950;
	nbeeps = 0;
	rs = with_reset(keyboot_fn);
	CHECK(rs == 0 && nbeeps == 0 && table_prog() == SLOT_A, "released at 2.95 s: normal boot");
	fx(1, SLOT_A, 1, 1);
	boot(SLOT_A, SLOT_A);
	now_ms = 0;
	key_release_at = 3001;
	nbeeps = 0;
	rs = with_reset(keyboot_fn);
	CHECK(rs == 1 && nbeeps == 1 && table_prog() == SLOT_B, "held to 3.001 s: swapped");
	/* not held at power on, or another key */
	fx(1, SLOT_A, 1, 1);
	boot(SLOT_A, SLOT_A);
	now_ms = 0;
	key_release_at = 0;
	ops = wr_ops();
	rs = with_reset(keyboot_fn);
	CHECK(rs == 0 && nbeeps == 0 && wr_ops() == ops, "no key: nothing");
	key_release_at = 100000;
	key_code_held = KEY_CODE_UP + 1;
	rs = with_reset(keyboot_fn);
	CHECK(rs == 0 && nbeeps == 0 && wr_ops() == ops && now_ms == 0, "another key held: nothing, no wait");
	key_code_held = KEY_CODE_UP;
	/* held, the other slot may not start: error beep, no swap */
	fx(1, SLOT_A, 1, 0);
	boot(SLOT_A, SLOT_A);
	ref_save();
	now_ms = 0;
	key_release_at = 100000;
	nbeeps = 0;
	log_clear();
	rs = with_reset(keyboot_fn);
	CHECK(rs == 0 && nbeeps == 1 && beeps[0] == 7 && table_prog() == SLOT_A && outside_diff(0, 0, 0) == 0,
	      "no header in B: the \"error\" beep (7), no swap, no reset, nothing written");
	CHECK(log_has("other slot cannot start (image)"), "logged with the reason");
	fx(1, SLOT_A, 1, 1);
	boot(SLOT_A, SLOT_A);
	note_put(SLOT_B);
	now_ms = 0;
	key_release_at = 100000;
	nbeeps = 0;
	rs = with_reset(keyboot_fn);
	CHECK(rs == 0 && nbeeps == 1 && beeps[0] == 7 && table_prog() == SLOT_A,
	      "B has a change note: the \"error\" beep, no swap");
	fx(1, SLOT_A, 1, 1);
	boot(SLOT_A, SLOT_B);			/* no inactive slot */
	now_ms = 0;
	key_release_at = 100000;
	nbeeps = 0;
	rs = with_reset(keyboot_fn);
	CHECK(rs == 0 && nbeeps == 1 && beeps[0] == 7 && table_prog() == SLOT_A,
	      "no inactive slot: the \"error\" beep, no swap");
	/* plus during a trial of the running slot is a way back too */
	fx(1, SLOT_A, 1, 1);
	trial_put(SLOT_A, 2, 1, 0, 0);
	boot(SLOT_A, SLOT_A);
	now_ms = 0;
	key_release_at = 100000;
	nbeeps = 0;
	rs = with_reset(keyboot_fn);
	CHECK(rs == 1 && table_prog() == SLOT_B, "plus during a trial: back to B");
	CHECK(boot(SLOT_B, SLOT_B) == 0 && trial_now().state == SLOT_TRIAL_OPEN && trial_now().slot == SLOT_B &&
	      trial_now().hand && trial_now().gen == 3, "and B runs on a trial by hand (generation 3)");
	/* the first boot of a trial of an update (TBXT): plus is a way back at once */
	fx(1, SLOT_A, 1, 1);
	trial_put(SLOT_A, 2, 0, 0, 0);
	boot(SLOT_A, SLOT_A);
	now_ms = 0;
	key_release_at = 100000;
	rs = with_reset(keyboot_fn);
	CHECK(rs == 1 && table_prog() == SLOT_B && !log_has("plus ignored"),
	      "first boot of an update's trial: plus swaps back");
	group_end("4 slot_key_boot");
}

/* ---- 5: confirmation --------------------------------------------------------------------- */

static void test_confirm(void)
{
	struct slot_trial t;
	uint32_t w;

	group_begin();
	/* before 60 s nothing; the first poll is at 60 s, then every 5 s */
	fx(1, SLOT_B, 1, 1);
	trial_put(SLOT_B, 3, 0, 0, 0);
	boot(SLOT_B, SLOT_B);
	ref_save();
	now_ms = 2000;
	slot_start(1);
	CHECK(ft.active && ft.delay_us == 58000U * 1000U && ft.period_us == 5000000U,
	      "timer: first call after 60 s of uptime (58 s from 2 s), then every 5 s");
	advance_to(59999);
	CHECK(trial_now().state == SLOT_TRIAL_OPEN && trial_now().marks == 1, "59.999 s: not confirmed");
	w = s1_writes;
	advance_to(60000);
	t = trial_now();
	CHECK(t.state == SLOT_TRIAL_CONFIRMED && s1_writes == w + 1 && !ft.active,
	      "60 s: confirmed with one page program, the timer stopped");
	CHECK(log_has("confirmed after 60 s") && outside_diff(1, 0, 0) == 0, "logged; only the record");
	advance_to(300000);
	CHECK(s1_writes == w + 1 && trial_now().state == SLOT_TRIAL_CONFIRMED, "later: written once");
	/* tests failed: never confirmed */
	fx(1, SLOT_A, 1, 1);
	trial_put(SLOT_A, 3, 1, 0, 0);
	boot(SLOT_A, SLOT_A);
	slot_start(0);
	w = s1_writes;
	advance_to(600000);
	CHECK(trial_now().state == SLOT_TRIAL_OPEN && s1_writes == w && ft.active,
	      "self tests failed: never confirmed, the timer keeps polling, nothing written");
	/* a sound playing: still confirmed */
	fx(1, SLOT_A, 1, 1);
	trial_put(SLOT_A, 3, 1, 0, 0);
	boot(SLOT_A, SLOT_A);
	audio_forced = 1;
	slot_start(1);
	advance_to(60000);
	CHECK(trial_now().state == SLOT_TRIAL_CONFIRMED && audio_busy(), "a sound playing: confirmed anyway");
	audio_forced = 0;
	/* started late (a long boot): the first poll at once */
	fx(1, SLOT_A, 1, 1);
	trial_put(SLOT_A, 3, 1, 0, 0);
	boot(SLOT_A, SLOT_A);
	now_ms = 90000;
	slot_start(1);
	CHECK(ft.active && ft.delay_us == 0, "uptime past 60 s: the first poll at once");
	advance_to(90000);
	CHECK(trial_now().state == SLOT_TRIAL_CONFIRMED, "and confirmed");
	/* a confirmation write that fails is tried again 5 s later */
	fx(1, SLOT_A, 1, 1);
	trial_put(SLOT_A, 3, 1, 0, 0);
	boot(SLOT_A, SLOT_A);
	slot_start(1);
	s1_fail_writes = 3;
	advance_to(60000);
	CHECK(trial_now().state == SLOT_TRIAL_OPEN && ft.active && log_has("confirmation not written"),
	      "the write fails: still open, logged, the timer goes on");
	s1_fail_writes = 0;
	advance_to(65000);
	CHECK(trial_now().state == SLOT_TRIAL_CONFIRMED && !ft.active, "5 s later: confirmed");
	/* no trial, a trial of the other slot, a confirmed one: no timer */
	fx(1, SLOT_A, 1, 1);
	boot(SLOT_A, SLOT_A);
	ft_starts = 0;
	slot_start(1);
	CHECK(ft_starts == 0 && !ft.active, "no record: no timer");
	fx(1, SLOT_A, 1, 1);
	trial_put(SLOT_B, 3, 0, 0, 0);
	boot(SLOT_A, SLOT_A);
	slot_start(1);
	CHECK(ft_starts == 0, "a trial of the other slot (closed at boot): no timer");
	fx(1, SLOT_A, 1, 1);
	trial_put(SLOT_A, 3, 1, 1, 0);
	boot(SLOT_A, SLOT_A);
	slot_start(1);
	CHECK(ft_starts == 0, "confirmed: no timer");
	/* no software timer */
	fx(1, SLOT_A, 1, 1);
	trial_put(SLOT_A, 3, 1, 0, 0);
	boot(SLOT_A, SLOT_A);
	ft_fail = 1;
	log_clear();
	slot_start(1);
	CHECK(log_has("never confirmed") && sl.timer == 0 && trial_now().state == SLOT_TRIAL_OPEN,
	      "no timer: logged, still open (the boot count then reverts it)");
	ft_fail = 0;
#if BT
	/* BT=1: with the setting bt on, the host must work */
	fx(1, SLOT_A, 1, 1);
	trial_put(SLOT_A, 3, 1, 0, 0);
	boot(SLOT_A, SLOT_A);
	fake_set.bt = 1;
	fake_bt_state = BT_ST_STARTING;
	slot_start(1);
	advance_to(120000);
	CHECK(trial_now().state == SLOT_TRIAL_OPEN && ft.active,
	      "bt on, host starting: not confirmed after 120 s");
	fake_bt_state = BT_ST_OFF;
	advance_to(130000);
	CHECK(trial_now().state == SLOT_TRIAL_OPEN, "bt on, host off: not confirmed");
	fake_bt_state = BT_ST_ON;
	advance_to(134999);
	CHECK(trial_now().state == SLOT_TRIAL_OPEN, "just before the next poll: still open");
	advance_to(135000);
	CHECK(trial_now().state == SLOT_TRIAL_CONFIRMED, "bt on, host ON: confirmed at the next poll");
	fx(1, SLOT_A, 1, 1);
	trial_put(SLOT_A, 3, 1, 0, 0);
	boot(SLOT_A, SLOT_A);
	fake_set.bt = 0;
	fake_bt_state = BT_ST_OFF;
	slot_start(1);
	advance_to(60000);
	if (MAINT) {
		CHECK(trial_now().state == SLOT_TRIAL_OPEN, "the helper, bt setting off, host off: not "
		      "confirmed (its radio must work)");
		fake_bt_state = BT_ST_ON;
		advance_to(65000);
	}
	CHECK(trial_now().state == SLOT_TRIAL_CONFIRMED, "bt setting off: the host state does not matter"
	      "%s", MAINT ? " (the helper: once the host works)" : "");
	fx(1, SLOT_A, 1, 1);
	trial_put(SLOT_A, 3, 1, 0, 0);
	boot(SLOT_A, SLOT_A);
	fake_set.bt = 1;
	fake_bt_state = BT_ST_ON;
	audio_forced = 1;
	slot_start(1);
	advance_to(60000);
	CHECK(trial_now().state == SLOT_TRIAL_CONFIRMED, "bt on, host ON, a sound playing: confirmed");
	audio_forced = 0;
	fx(1, SLOT_A, 1, 1);
	trial_put(SLOT_A, 3, 1, 0, 0);
	boot(SLOT_A, SLOT_A);
	fake_set.bt = 1;
	fake_bt_state = BT_ST_ON;
	slot_start(0);
	advance_to(120000);
	CHECK(trial_now().state == SLOT_TRIAL_OPEN, "bt host ON but the self tests failed: not confirmed");
#else
	printf("  (5: the BT=1 host rule is compiled only in the BT=1 binary, run next to this one)\n");
#endif
	group_end("5 confirmation");
}

/* ---- 6: slot_cmd ------------------------------------------------------------------------- */

static void test_cmd(void)
{
	char want[160];
	uint32_t rs, ops;

	group_begin();
	fx(1, SLOT_A, 1, 1);
	boot(SLOT_A, SLOT_A);
	log_clear();
	slot_cmd(CMD_SLOT);
	snprintf(want, sizeof(want), "@@SLOT running=A off=007a0000 other=009e0000 progb=yes trial=none gen=0 "
		 "build=%s by=none\n", BUILD_ID);
	CHECK(log_has(want), "SLOT line, no record: %s", logtext);
	fx(1, SLOT_B, 1, 1);
	trial_put(SLOT_B, 12, 2, 0, 0);
	boot(SLOT_B, SLOT_B);			/* this boot adds a mark: 3 */
	log_clear();
	slot_cmd(CMD_SLOT);
	snprintf(want, sizeof(want), "@@SLOT running=B off=009e0000 other=007a0000 progb=yes trial=3/3 gen=12 "
		 "build=%s by=update\n", BUILD_ID);
	CHECK(log_has(want), "SLOT line, B on trial 3/3, gen 12: %s", logtext);
	fx(0, SLOT_A, 1, 1);
	trial_put(SLOT_A, 3, 1, 1, 0);
	boot(SLOT_A, SLOT_A);
	log_clear();
	slot_cmd(CMD_SLOT);
	snprintf(want, sizeof(want), "@@SLOT running=A off=007a0000 other=009e0000 progb=no trial=confirmed "
		 "gen=3 build=%s by=update\n", BUILD_ID);
	CHECK(log_has(want), "SLOT line, no PROGB, confirmed: %s", logtext);
	fx(1, SLOT_B, 1, 1);
	trial_put_by(SLOT_B, 4, 0, 0, 0, 1);
	boot(SLOT_B, SLOT_B);
	log_clear();
	slot_cmd(CMD_SLOT);
	snprintf(want, sizeof(want), "@@SLOT running=B off=009e0000 other=007a0000 progb=yes trial=1/3 gen=4 "
		 "build=%s by=hand\n", BUILD_ID);
	CHECK(log_has(want), "SLOT line, B on a trial by hand 1/3: %s", logtext);
	fx(1, SLOT_A, 1, 1);
	trial_put(SLOT_A, 3, 0, 0, 1);
	boot(SLOT_A, SLOT_A);
	log_clear();
	slot_cmd(CMD_SLOT);
	CHECK(log_has("trial=closed gen=3"), "SLOT line, closed");
	fx(1, SLOT_A, 1, 1);
	trial_damaged();
	boot(SLOT_A, SLOT_A);
	log_clear();
	slot_cmd(CMD_SLOT);
	CHECK(log_has("trial=damaged gen=0") && log_has(" by=none\n"), "SLOT line, damaged");
	fx(1, SLOT_A, 1, 1);
	boot(SLOT_A, SLOT_B);
	log_clear();
	slot_cmd(CMD_SLOT);
	CHECK(log_has("running=A off=007a0000 other=00000000 progb=yes"), "SLOT line, no inactive slot");
	boot(0, 0);
	log_clear();
	slot_cmd(CMD_SLOT);
	CHECK(log_has("running=? off=00000000 other=00000000"), "SLOT line, no running slot");

	/* SETUP: ok, then done */
	fx(0, SLOT_A, 1, 1);
	boot(SLOT_A, SLOT_A);
	ref_save();
	log_clear();
	slot_cmd(CMD_SLOT_SETUP);
	CHECK(log_has("@@SLOT setup ok") && chip[FLASH_TABLE] == 15 && sl.progb &&
	      slot_table_find(chip + FLASH_TABLE, "PROGB") == SLOT_B, "SETUP: ok, 15 entries, progb seen");
	CHECK(outside_diff(0, 1, 0) == 0, "SETUP changed only the table sector");
	ops = wr_ops();
	log_clear();
	slot_cmd(CMD_SLOT_SETUP);
	CHECK(log_has("@@SLOT setup err=table:done") && !log_has("setup ok") && wr_ops() == ops,
	      "SETUP again: err=table:done, nothing written");
	log_clear();
	slot_cmd(CMD_SLOT);
	CHECK(log_has("progb=yes"), "the SLOT line after SETUP: progb=yes");
	/* SETUP with the other slot running (B: PROG not at A): refused by the table rules */
	fx(0, SLOT_A, 1, 1);
	boot(SLOT_A, SLOT_B);			/* no guard running slot: flash.c refuses */
	ops = wr_ops();
	log_clear();
	slot_cmd(CMD_SLOT_SETUP);
	CHECK(log_has("@@SLOT setup err=table:running") && wr_ops() == ops,
	      "SETUP with the sources disagreeing: err=table:running, nothing written");

	/* SWAP during a trial: it is a way back */
	fx(1, SLOT_A, 1, 1);
	trial_put(SLOT_A, 2, 1, 0, 0);
	boot(SLOT_A, SLOT_A);
	ref_save();
	log_clear();
	rs = with_reset(cmd_swap_fn);
	CHECK(rs == 1 && log_has("@@SLOT swap ok") && table_prog() == SLOT_B,
	      "SWAP during a trial: ok, reset called, the table names B");
	CHECK(!log_has("swap err") && outside_diff(1, 1, 0) == 0, "no error line; only the record and the table changed");
	CHECK(boot(SLOT_B, SLOT_B) == 0 && trial_now().state == SLOT_TRIAL_OPEN && trial_now().slot == SLOT_B &&
	      trial_now().hand && trial_now().gen == 3 && trial_now().marks == 1,
	      "the next boot counts the trial by hand of B (generation 3)");
	/* SWAP on a confirmed build and back again */
	fx(1, SLOT_A, 1, 1);
	boot(SLOT_A, SLOT_A);
	rs = with_reset(cmd_swap_fn);
	CHECK(rs == 1 && table_prog() == SLOT_B, "SWAP from A: B");
	boot(SLOT_B, SLOT_B);
	rs = with_reset(cmd_swap_fn);
	CHECK(rs == 1 && table_prog() == SLOT_A, "SWAP from B: A (the way back and forth)");
	/* refusals */
	fx(1, SLOT_A, 1, 0);
	boot(SLOT_A, SLOT_A);
	ops = wr_ops();
	log_clear();
	rs = with_reset(cmd_swap_fn);
	CHECK(rs == 0 && log_has("@@SLOT swap err=image") && wr_ops() == ops, "SWAP: no header: err=image");
	fx(1, SLOT_A, 1, 1);
	boot(SLOT_A, SLOT_B);
	log_clear();
	rs = with_reset(cmd_swap_fn);
	CHECK(rs == 0 && log_has("@@SLOT swap err=noslot") && wr_ops() == ops, "SWAP: no slot: err=noslot");
	fx(0, SLOT_A, 1, 1);
	boot(SLOT_A, SLOT_A);
	ops = wr_ops();
	log_clear();
	rs = with_reset(cmd_swap_fn);
	CHECK(rs == 0 && log_has("@@SLOT swap err=table:notset") && wr_ops() == ops && table_prog() == SLOT_A,
	      "SWAP before SETUP: err=table:notset, nothing written");
	group_end("6 slot_cmd");
}

/* ---- 8: the swap by hand starts a trial ---------------------------------------------------- */

static void test_hand(void)
{
	struct slot_trial t;
	uint32_t i, rs, ops;
	uint8_t before[FLASH_TRIAL_SIZE];

	group_begin();
	/* plus at power on, A confirmed (generation 4): a TBXM trial of B, generation 5, then the swap */
	fx(1, SLOT_A, 1, 1);
	trial_put(SLOT_A, 4, 1, 1, 0);
	note_put(0x00AB0000U);			/* a note of no slot of ours: goes with the sector */
	boot(SLOT_A, SLOT_A);
	ref_save();
	now_ms = 0;
	key_release_at = 100000;
	rs = with_reset(keyboot_fn);
	t = trial_now();
	CHECK(rs == 1 && table_prog() == SLOT_B && t.state == SLOT_TRIAL_OPEN && t.slot == SLOT_B && t.gen == 5 &&
	      t.hand && t.marks == 0 && !memcmp(chip + FLASH_TRIAL_START, "TBXM", 4),
	      "plus: TBXM record of B, generation 5, then the table names B (state %s gen %lu)",
	      slot_trial_name(t.state), UL(t.gen));
	CHECK(notes_used_now() == 0 && outside_diff(1, 1, 0) == 0, "the notes went with the sector; nothing "
	      "else changed outside the record and the table");
	CHECK(log_has("slot: trial of slot B (009e0000, generation 5) by hand, file table swapped (plus key at "
		      "power on)"), "logged");
	/* the first boot of B: one mark, plus still held (567 ms on unit 1, here held on) is ignored */
	CHECK(boot(SLOT_B, SLOT_B) == 0 && trial_now().marks == 1, "first boot of B: mark 1");
	ops = wr_ops();
	now_ms = 0;
	key_release_at = 100000;
	nbeeps = 0;
	rs = with_reset(keyboot_fn);
	CHECK(rs == 0 && nbeeps == 0 && wr_ops() == ops && table_prog() == SLOT_B && now_ms == 0 &&
	      log_has("slot: plus ignored: first boot after a swap by hand"),
	      "first boot: plus held 3 s and more is ignored at once, no beep, nothing written");
	/* the second boot: plus leads back to A, as a new trial by hand (generation 6) */
	CHECK(boot(SLOT_B, SLOT_B) == 0 && trial_now().marks == 2, "second boot of B: mark 2");
	now_ms = 0;
	key_release_at = 100000;
	rs = with_reset(keyboot_fn);
	t = trial_now();
	CHECK(rs == 1 && table_prog() == SLOT_A && t.state == SLOT_TRIAL_OPEN && t.slot == SLOT_A && t.gen == 6 &&
	      t.hand && !log_has("plus ignored"), "second boot: plus honoured, back to A on a trial by hand (gen %lu)",
	      UL(t.gen));
	/* a target that never confirms: 3 boots counted, the 4th reverts with a plain table swap */
	fx(1, SLOT_A, 1, 1);
	boot(SLOT_A, SLOT_A);
	now_ms = 0;
	key_release_at = 100000;
	rs = with_reset(keyboot_fn);
	key_release_at = 0;
	CHECK(rs == 1 && trial_now().hand && trial_now().gen == 1, "no record before: the trial by hand is generation 1");
	for (i = 1; i <= 3; i++) {
		rs = boot(SLOT_B, SLOT_B);
		slot_start(1);			/* the timer runs, but the unit resets before 60 s */
		advance_to(20000);
		CHECK(rs == 0 && trial_now().marks == i && trial_now().state == SLOT_TRIAL_OPEN,
		      "target boot %lu counted, not confirmed", UL(i));
	}
	memcpy(before, chip + FLASH_TRIAL_START, sizeof(before));
	ref_save();
	rs = boot(SLOT_B, SLOT_B);
	CHECK(rs == 1 && table_prog() == SLOT_A && log_has("slot: file table swapped (trial not confirmed)"),
	      "4th boot of the target: reverted to A, reset");
	CHECK(!memcmp(before, chip + FLASH_TRIAL_START, sizeof(before)) && outside_diff(0, 1, 0) == 0,
	      "the automatic revert writes no new trial: the record is untouched, only the table changed");
	ops = wr_ops();
	rs = boot(SLOT_A, SLOT_A);
	t = trial_now();
	CHECK(rs == 0 && t.state == SLOT_TRIAL_CLOSED && t.slot == SLOT_B && t.hand && wr_ops() == ops + 1,
	      "the next boot of A closes the trial by hand of B");
	ops = wr_ops();
	for (i = 0; i < 4; i++)
		rs += boot(SLOT_A, SLOT_A);
	CHECK(rs == 0 && wr_ops() == ops && table_prog() == SLOT_A, "more boots of A: no swap, nothing written");
	/* a confirmed target: the trial by hand ends as any trial */
	fx(1, SLOT_A, 1, 1);
	boot(SLOT_A, SLOT_A);
	rs = with_reset(cmd_swap_fn);
	boot(SLOT_B, SLOT_B);
	slot_start(1);
	advance_to(60000);
	t = trial_now();
	CHECK(rs == 1 && t.state == SLOT_TRIAL_CONFIRMED && t.hand && t.slot == SLOT_B,
	      "SLOT SWAP, then 60 s on B: the trial by hand is confirmed");
	CHECK(boot(SLOT_B, SLOT_B) == 0 && trial_now().state == SLOT_TRIAL_CONFIRMED, "and stays");

	/* SLOT SWAP: the same record; on the first boot of the target SLOT SWAP still works */
	fx(1, SLOT_B, 1, 1);
	trial_put(SLOT_A, 7, 0, 0, 1);		/* a closed trial of A: A was rejected once */
	boot(SLOT_B, SLOT_B);
	ref_save();
	log_clear();
	rs = with_reset(cmd_swap_fn);
	t = trial_now();
	CHECK(rs == 1 && log_has("@@SLOT swap ok") && table_prog() == SLOT_A && t.state == SLOT_TRIAL_OPEN &&
	      t.slot == SLOT_A && t.gen == 8 && t.hand, "SLOT SWAP to a slot rejected before: TBXM trial of A, "
	      "generation 8");
	CHECK(outside_diff(1, 1, 0) == 0, "SLOT SWAP: only the record and the table changed");
	boot(SLOT_A, SLOT_A);
	log_clear();
	rs = with_reset(cmd_swap_fn);
	t = trial_now();
	CHECK(rs == 1 && table_prog() == SLOT_B && t.slot == SLOT_B && t.gen == 9 && t.hand,
	      "SLOT SWAP on the first boot of a trial by hand: allowed (generation 9)");
	/* the rejected build started by hand and never confirmed: reverted, not kept */
	fx(1, SLOT_B, 1, 1);
	trial_put(SLOT_A, 7, 0, 0, 1);
	boot(SLOT_B, SLOT_B);
	rs = with_reset(cmd_swap_fn);
	for (i = 0; i < 3; i++)
		rs += boot(SLOT_A, SLOT_A);
	rs += boot(SLOT_A, SLOT_A);
	CHECK(rs == 2 && table_prog() == SLOT_B, "the rejected build, started by SLOT SWAP: reverted after 3 boots");
	CHECK(boot(SLOT_B, SLOT_B) == 0 && trial_now().state == SLOT_TRIAL_CLOSED && trial_now().slot == SLOT_A,
	      "and its trial closed");

	/* refusals before any write: the record untouched */
	fx(0, SLOT_A, 1, 1);			/* not set up */
	trial_put(SLOT_A, 3, 1, 1, 0);
	boot(SLOT_A, SLOT_A);
	memcpy(before, chip + FLASH_TRIAL_START, sizeof(before));
	ops = wr_ops();
	now_ms = 0;
	key_release_at = 100000;
	nbeeps = 0;
	rs = with_reset(keyboot_fn);
	CHECK(rs == 0 && wr_ops() == ops && !memcmp(before, chip + FLASH_TRIAL_START, sizeof(before)) &&
	      log_has("the other slot cannot start (table:notset)"), "plus, table not set up: refused before the "
	      "record is touched (table:notset)");
	fx(1, SLOT_A, 1, 1);
	trial_put(SLOT_A, 3, 1, 1, 0);
	chip[FLASH_TABLE + 0x300] = 0x55;	/* the rest of the table sector not blank */
	boot(SLOT_A, SLOT_A);
	memcpy(before, chip + FLASH_TRIAL_START, sizeof(before));
	ops = wr_ops();
	log_clear();
	rs = with_reset(cmd_swap_fn);
	CHECK(rs == 0 && wr_ops() == ops && !memcmp(before, chip + FLASH_TRIAL_START, sizeof(before)) &&
	      log_has("@@SLOT swap err=table:") && table_prog() == SLOT_A,
	      "SLOT SWAP, a stray byte in the table sector: refused before any write");
	fx(1, SLOT_A, 1, 1);
	trial_put(SLOT_A, 3, 1, 1, 0);
	note_put(SLOT_B);
	boot(SLOT_A, SLOT_A);
	memcpy(before, chip + FLASH_TRIAL_START, sizeof(before));
	ops = wr_ops();
	log_clear();
	rs = with_reset(cmd_swap_fn);
	CHECK(rs == 0 && wr_ops() == ops && !memcmp(before, chip + FLASH_TRIAL_START, sizeof(before)) &&
	      log_has("@@SLOT swap err=noted"), "SLOT SWAP to a noted slot: the record and its notes kept");
	/* flash failures */
	fx(1, SLOT_A, 1, 1);
	trial_put(SLOT_A, 3, 1, 1, 0);
	boot(SLOT_A, SLOT_A);
	s1_erase_budget = 0;			/* the trial erase fails */
	ops = s1_writes;
	log_clear();
	rs = with_reset(cmd_swap_fn);
	s1_erase_budget = 0xFFFFFFFFU;
	CHECK(rs == 0 && log_has("@@SLOT swap err=trial") && table_prog() == SLOT_A && s1_writes == ops,
	      "the trial erase fails: err=trial, the table untouched");
	fx(1, SLOT_A, 1, 1);
	trial_put(SLOT_A, 3, 1, 1, 0);
	boot(SLOT_A, SLOT_A);
	s1_fail_writes = 3;			/* the header program fails (3 tries) */
	log_clear();
	rs = with_reset(cmd_swap_fn);
	s1_fail_writes = 0;
	CHECK(rs == 0 && log_has("@@SLOT swap err=trial") && table_prog() == SLOT_A &&
	      trial_now().state == SLOT_TRIAL_NONE, "the header write fails: err=trial, the table untouched");
	fx(1, SLOT_A, 1, 1);
	boot(SLOT_A, SLOT_A);
	s1_erase_budget = 1;			/* the trial erase works, every table erase fails */
	log_clear();
	rs = with_reset(cmd_swap_fn);
	s1_erase_budget = 0xFFFFFFFFU;
	t = trial_now();
	CHECK(rs == 0 && log_has("@@SLOT swap err=table:") && table_prog() == SLOT_A && t.state == SLOT_TRIAL_OPEN &&
	      t.slot == SLOT_B, "the table rewrite fails: err=table, the record of B open and the table names A");
	CHECK(boot(SLOT_A, SLOT_A) == 0 && trial_now().state == SLOT_TRIAL_CLOSED, "the next boot of A closes it");

	/* power cuts in a swap by hand, both ways, both triggers */
	switch_cuts(SLOT_A, 0, 1, "plus A to B, no record");
	switch_cuts(SLOT_B, 1, 1, "plus B to A, confirmed gen 9");
	switch_cuts(SLOT_A, 2, 1, "plus A to B, damaged record");
	switch_cuts(SLOT_A, 1, 2, "SWAP A to B, confirmed gen 9");
	switch_cuts(SLOT_B, 0, 2, "SWAP B to A, no record");
	group_end("8 swap by hand");
}

/* ---- 9, 10: plan 14 ------------------------------------------------------------------------ */

static uint8_t *stock_prog;		/* the golden dump's stock slot (0xDF000 bytes), NULL: none */
static char jtext[UPDS_TEXT];
static uint32_t jcalls;

/* slot_job until it is done: the reason, its fields in jtext, the calls in jcalls */
static uint32_t job(uint32_t type, uint32_t arg)
{
	uint32_t r, first = 1;

	jcalls = 0;
	do {
		jtext[0] = 0;
		r = slot_job(type, arg, first, jtext, sizeof(jtext));
		first = 0;
		jcalls++;
	} while (r == UPD_R_MORE && jcalls < 5000);
	return r;
}

static int text_has(const char *w)
{
	return strstr(jtext, w) != 0;
}

/* our image in a slot: the header with build id, then a pattern of n bytes, the rest 0xFF */
static void image_put(uint32_t slot, const char *id, uint32_t n, uint32_t seed)
{
	uint32_t i;

	memset(chip + slot, 0xFF, SLOT_SIZE);
	for (i = 0; i < n; i++)
		chip[slot + i] = (uint8_t)(i * seed + (i >> 9));
	memcpy(chip + slot, SLOT_HEADER, SLOT_HEADER_LEN);
	memcpy(chip + slot + SLOT_HEADER_LEN, id, strlen(id) + 1);
}

/* the golden stock program in a slot (tail: as in the dump, or 0xFF from UPD_STOCK_LEN on) */
static void stock_put(uint32_t slot, int ff_tail)
{
	memcpy(chip + slot, stock_prog, SLOT_SIZE);
	if (ff_tail)
		memset(chip + slot + UPD_STOCK_LEN, 0xFF, SLOT_SIZE - UPD_STOCK_LEN);
}

static void table_golden(uint8_t *t)
{
	memset(t, 0xFF, FLASH_TABLE_BYTES);
	memcpy(t, golden_table, sizeof(golden_table));
}

static void test_jobs(void)
{
	uint8_t t[FLASH_TABLE_BYTES];
	char want[128];
	uint32_t r, ops, crc;

	group_begin();
	/* LAYOUT: the summary of the set up table, slot A running */
	fx(1, SLOT_A, 1, 1);
	memcpy(chip + FLASH_TABLE + FLASH_SECTOR, chip + FLASH_TABLE, FLASH_TABLE_BYTES);
	chip[FLASH_TABLE + FLASH_SECTOR + 9] ^= 1;	/* the copy at 0x7000 differs */
	boot(SLOT_A, SLOT_A);
	ops = wr_ops();
	r = job(UPD_LAYOUT, UPD_ITEM_SUMMARY);
	snprintf(want, sizeof(want), "n=15 t6000=%08lx t7000=%08lx xip=007a0000 prog=007a0000 progb=1 "
		 "trial=none maint=%d", UL(slot_crc32(0, chip + FLASH_TABLE, FLASH_TABLE_BYTES)),
		 UL(slot_crc32(0, chip + FLASH_TABLE + FLASH_SECTOR, FLASH_TABLE_BYTES)), MAINT);
	CHECK(r == UPD_R_OK && !strcmp(jtext, want) && jcalls == 1, "LAYOUT summary: %s", jtext);
	r = job(UPD_LAYOUT, UPD_ITEM_ENTRY + 6);
	CHECK(r == UPD_R_OK && !strcmp(jtext, "e=6 name=PROG off=007a0000 resv=892 used=000d26b0"),
	      "LAYOUT entry 6: %s", jtext);
	r = job(UPD_LAYOUT, UPD_ITEM_ENTRY + 14);
	CHECK(r == UPD_R_OK && !strcmp(jtext, "e=14 name=PROGB off=009e0000 resv=892 used=000d26b0"),
	      "LAYOUT entry 14: %s", jtext);
	r = job(UPD_LAYOUT, UPD_ITEM_ENTRY + 9);
	CHECK(r == UPD_R_OK && !strcmp(jtext, "e=9 name=LEAVE off=008d0000 resv=1088 used=0010f000"),
	      "LAYOUT entry 9 (LEAVE shortened): %s", jtext);
	CHECK(job(UPD_LAYOUT, UPD_ITEM_ENTRY + 15) == UPD_R_BOUNDS &&
	      job(UPD_LAYOUT, 1) == UPD_R_BOUNDS && job(UPD_LAYOUT, UPD_ITEM_SLOT + 3) == UPD_R_BOUNDS,
	      "LAYOUT items out of range: bounds");
	/* what each program slot holds, 4 KiB per call */
	image_put(SLOT_A, "g1234567-test", 0x9000, 7);
	r = job(UPD_LAYOUT, UPD_ITEM_SLOT + 1);
	crc = slot_crc32(0, chip + SLOT_A, UPD_STOCK_LEN);
	snprintf(want, sizeof(want), "slot=007a0000 holds=ours crc=%08lx ff=1 id=g1234567-test", UL(crc));
	CHECK(r == UPD_R_OK && !strcmp(jtext, want) && jcalls == SLOT_SIZE / FLASH_SECTOR,
	      "LAYOUT slot A: %s (%lu calls)", jtext, UL(jcalls));
	memset(chip + SLOT_B, 0xFF, SLOT_SIZE);
	r = job(UPD_LAYOUT, UPD_ITEM_SLOT + 2);
	CHECK(r == UPD_R_OK && text_has("slot=009e0000 holds=blank") && text_has("ff=1 id=-"),
	      "LAYOUT slot B blank: %s", jtext);
	chip[SLOT_B + SLOT_SIZE - 1] = 0;
	r = job(UPD_LAYOUT, UPD_ITEM_SLOT + 2);
	CHECK(r == UPD_R_OK && text_has("holds=other") && text_has("ff=0 id=-"),
	      "LAYOUT slot B with one byte at its end: other, ff=0: %s", jtext);
	r = job(UPD_LAYOUT, UPD_ITEM_SLOT + 0);
	CHECK(r == UPD_R_OK && text_has("slot=006c0000 holds=other") && text_has("id=-"),
	      "LAYOUT stock slot with only the id: other (CRC): %s", jtext);
	if (stock_prog) {
		stock_put(SLOT_STOCK, 0);
		r = job(UPD_LAYOUT, UPD_ITEM_SLOT + 0);
		CHECK(r == UPD_R_OK && !strcmp(jtext, "slot=006c0000 holds=stock crc=705f562a ff=0 "
					       "id=PROGV1.0.0.8"), "LAYOUT stock slot, golden: %s", jtext);
		stock_put(SLOT_STOCK, 1);
		r = job(UPD_LAYOUT, UPD_ITEM_SLOT + 0);
		CHECK(r == UPD_R_OK && text_has("holds=stock crc=705f562a ff=1"),
		      "LAYOUT stock slot, golden with 0xFF after it: %s", jtext);
	}
	CHECK(wr_ops() == ops, "LAYOUT writes nothing");
	/* LAYOUT of the table as the stock updater leaves a unit with a vendor update (case B) */
	fx(0, SLOT_A, 1, 1);
	table_golden(t);
	memcpy(chip + FLASH_TABLE, t, FLASH_TABLE_BYTES);
	boot(0, SLOT_STOCK);
	r = job(UPD_LAYOUT, UPD_ITEM_SUMMARY);
	CHECK(r == UPD_R_OK && text_has("n=14 ") && text_has("xip=006c0000 prog=006c0000 progb=0"),
	      "LAYOUT summary, helper at the stock slot: %s", jtext);
	r = job(UPD_LAYOUT, UPD_ITEM_ENTRY + 4);
	CHECK(r == UPD_R_OK && !strcmp(jtext, "e=4 name=PROG off=006c0000 resv=892 used=000d26b0"),
	      "LAYOUT entry 4: %s", jtext);

	/* SETUP over the link: as SLOT SETUP */
	fx(0, SLOT_A, 1, 1);
	boot(SLOT_A, SLOT_A);
	ref_save();
	r = job(UPD_SETUP, 0);
	CHECK(r == UPD_R_OK && chip[FLASH_TABLE] == 15 && slot_table_find(chip + FLASH_TABLE, "PROGB") ==
	      SLOT_B && sl.progb && outside_diff(0, 1, 0) == 0, "SETUP over the link: PROGB, only the table");
	CHECK(log_has("slot: setup over Bluetooth"), "logged");
	ops = wr_ops();
	r = job(UPD_SETUP, 0);
	CHECK(r == UPD_R_TABLE && !strcmp(jtext, "why=done") && wr_ops() == ops, "SETUP again: table "
	      "why=done, nothing written (%s)", jtext);
	fx(0, SLOT_A, 1, 1);
	boot(SLOT_A, SLOT_B);
	ops = wr_ops();
	r = job(UPD_SETUP, 0);
	CHECK(r == UPD_R_TABLE && !strcmp(jtext, "why=running") && wr_ops() == ops,
	      "SETUP with the sources disagreeing: why=running (%s)", jtext);
	CHECK(job(UPD_TARGET, UPD_TGT_INACTIVE) == UPD_R_OK, "TARGET 0 in any build");
	/* SETUP refused where BACK could not undo LEAVE's shortening exactly */
	fx(0, SLOT_A, 1, 1);
	put32(chip + FLASH_TABLE + 4 + 32 * 9 + 16, 0x100000);
	boot(SLOT_A, SLOT_A);
	r = job(UPD_LAYOUT, UPD_ITEM_ENTRY + 9);
	CHECK(r == UPD_R_OK && !strcmp(jtext, "e=9 name=LEAVE off=008d0000 resv=1984 used=00100000"),
	      "LAYOUT shows LEAVE's used bytes before SETUP: %s", jtext);
	ops = wr_ops();
	r = job(UPD_SETUP, 0);
	CHECK(r == UPD_R_TABLE && !strcmp(jtext, "why=leave") && wr_ops() == ops,
	      "SETUP with LEAVE used 0x100000: why=leave, nothing written (%s)", jtext);
#if !MAINT
	/* the helper's ops: refused, nothing read or written */
	fx(1, SLOT_A, 1, 1);
	boot(SLOT_A, SLOT_A);
	ops = wr_ops();
	CHECK(job(UPD_TARGET, UPD_TGT_STOCK) == UPD_R_MAINT && job(UPD_STOCK, 0) == UPD_R_MAINT &&
	      job(UPD_RELOCATE, 0) == UPD_R_MAINT && job(UPD_BACK, 0) == UPD_R_MAINT &&
	      jcalls == 1 && wr_ops() == ops, "normal build: TARGET 1, STOCK, RELOCATE, BACK: maint");
	{
		static uint8_t h[UPD_VOICE_HEAD];
		uint32_t r0 = s1_reads;

		memcpy(h, chip + FLASH_VOICE_START, sizeof(h));
		jtext[0] = 0;
		CHECK(upds_hal_voice(h, sizeof(h), jtext, sizeof(jtext)) == UPD_R_MAINT && !jtext[0] &&
		      job(UPD_VOICE, UPD_VOICE_CHECK) == UPD_R_MAINT && jcalls == 1 &&
		      job(UPD_VOICE, UPD_VOICE_COMMIT) == UPD_R_MAINT && jcalls == 1 && s1_reads == r0 &&
		      wr_ops() == ops,
		      "normal build: TARGET 2 (the VOICE header) and VOICE: maint, nothing read or written");
	}
	{
		uint8_t work[2 * FLASH_TABLE_BYTES];
		uint32_t why;

		CHECK(flash_table_check(SLOT_TAB_BACK, work, &why) == FLASH_E_TABLE && why == SLOT_TAB_E_OP &&
		      flash_table_rewrite(SLOT_TAB_RELOCATE, work, &why) == FLASH_E_TABLE &&
		      why == SLOT_TAB_E_OP && wr_ops() == ops,
		      "normal build: flash.c refuses RELOCATE and BACK (op)");
	}
#endif
	group_end("9 plan 14 jobs (LAYOUT, SETUP)");
}

#if MAINT
static void maint_boot_as(uint32_t run, uint32_t xip)
{
	boot(run, xip);
}

static void test_maint(void)
{
	uint8_t t[FLASH_TABLE_BYTES], u[FLASH_TABLE_BYTES], g[FLASH_TABLE_BYTES], b[64];
	uint32_t r, ops, i;

	group_begin();
	/* the asset read guard: every edge */
	{
		static const struct { uint32_t a, n, refused; const char *what; } rd[] = {
			{ 0x0000DF00U, 0x100, 0, "BIOS1's end" }, { 0x0000E000U, 1, 1, "GIF" },
			{ 0x0000DFFFU, 2, 1, "across into GIF" }, { 0x00016000U, 4, 1, "FONT" },
			{ 0x00129FFFU, 2, 1, "across FONT into VOICE" },
			{ 0x006BFFFFU, 2, 1, "across VOICE into the stock slot" },
			{ 0x006C0000U, 64, 0, "the stock slot" }, { 0x0079F000U, 64, 0, "BOARD" },
			{ 0x00880000U, 64, 0, "PFILE" }, { 0x008D0000U, 64, 0, "LEAVE" },
			{ 0x00ABFFC0U, 64, 0, "slot B's last bytes" }, { 0x00ABFFFFU, 2, 1, "across into MOVIE" },
			{ 0x00AC0100U, 4, 1, "MOVIE" }, { 0x00C16FFFU, 1, 1, "MOVIE below the trial sector" },
			{ 0x00C17000U, 64, 0, "the trial sector" }, { 0x00C18000U, 64, 0, "the keys" },
			{ 0x00C1FFC0U, 64, 0, "the settings' end" }, { 0x00C1FFFFU, 2, 1, "across into PIC" },
			{ 0x00C20000U, 4, 1, "PIC" }, { 0x00C60000U, 4, 1, "ALARM" }, { 0x00F60000U, 4, 1, "DIVM" },
			{ 0x00FFFFFFU, 1, 1, "the last byte" }, { 0x00006000U, 64, 0, "the table" },
		};

		fx(1, SLOT_A, 1, 1);
		for (i = 0; i < sizeof(rd) / sizeof(rd[0]); i++) {
			uint32_t r0 = s1_reads;

			CHECK(flash_read(rd[i].a, b, rd[i].n) == !rd[i].refused &&
			      (s1_reads == r0) == rd[i].refused, "read %s %08lx+%lu: %s", rd[i].what,
			      UL(rd[i].a), UL(rd[i].n), rd[i].refused ? "refused before stage 1" : "read");
		}
	}
	/* the helper's region: set once from the slot that runs */
	unit_reset(0, 0);
	CHECK(flash_maint_set(SLOT_STOCK) == SLOT_A && flash_maint_set(SLOT_A) == SLOT_A &&
	      flash_maint_region() == SLOT_A, "running the stock slot: slot A, set once");
	unit_reset(0, 0);
	CHECK(flash_maint_set(SLOT_A) == SLOT_STOCK, "running A: the stock slot");
	unit_reset(0, 0);
	CHECK(flash_maint_set(SLOT_B) == SLOT_STOCK, "running B: the stock slot");
	unit_reset(0, 0);
	CHECK(flash_maint_set(0) == 0 && flash_maint_set(SLOT_A) == 0, "nothing runs: none, set once");
	unit_reset(0, 0);
	CHECK(flash_maint_set(0x00AC0000U) == 0, "another slot: none");
	unit_reset(0, 0);
	fx(1, SLOT_A, 1, 1);
	flash_maint_set(SLOT_A);
	ops = wr_ops();
	CHECK(flash_maint_erase(SLOT_A) == FLASH_E_BOUNDS && flash_maint_erase(SLOT_B) == FLASH_E_BOUNDS &&
	      flash_maint_erase(SLOT_BOARD) == FLASH_E_BOUNDS && flash_maint_erase(FLASH_TABLE) == FLASH_E_BOUNDS &&
	      flash_maint_erase(SLOT_STOCK + SLOT_SIZE) == FLASH_E_BOUNDS &&
	      flash_maint_erase(SLOT_STOCK - FLASH_SECTOR) == FLASH_E_BOUNDS &&
	      flash_maint_erase(SLOT_STOCK + 0x100) == FLASH_E_ALIGN &&
	      flash_maint_write(SLOT_A, b) == FLASH_E_BOUNDS && flash_maint_write(SLOT_STOCK + 0x10, b) ==
	      FLASH_E_ALIGN && flash_maint_write(SLOT_STOCK + SLOT_SIZE - 0x80, b) == FLASH_E_BOUNDS &&
	      wr_ops() == ops, "running A: the running slot, slot B, BOARD, the table, the stock slot's "
	      "neighbours refused before stage 1");
	allow_slot = SLOT_STOCK;
	memset(u, 0x3C, sizeof(u));
	CHECK(flash_maint_erase(SLOT_STOCK + SLOT_SIZE - FLASH_SECTOR) == FLASH_OK &&
	      flash_maint_write(SLOT_STOCK + SLOT_SIZE - FLASH_PAGE, u) == FLASH_OK &&
	      chip[SLOT_STOCK + SLOT_SIZE - 1] == 0x3C, "the stock slot's last sector erased and written");
	allow_slot = 0;
	unit_reset(0, 0);
	ops = wr_ops();
	CHECK(flash_maint_erase(SLOT_A) == FLASH_E_BOUNDS && flash_maint_erase(SLOT_STOCK) == FLASH_E_BOUNDS &&
	      wr_ops() == ops, "nothing before flash_maint_set");

	if (!stock_prog) {
		printf("  (no golden dump: RELOCATE, STOCK and BACK with the stock program skipped)\n");
		group_end("10 the helper (MAINT)");
		return;
	}
	/* RELOCATE, case B: the helper at the stock slot, the golden table, slot A golden stock */
	fx(0, SLOT_A, 0, 0);
	table_golden(g);
	memcpy(chip + FLASH_TABLE, g, FLASH_TABLE_BYTES);
	image_put(SLOT_STOCK, "h-maint", 0xB1234, 13);
	stock_put(SLOT_A, 0);
	maint_boot_as(0, SLOT_STOCK);
	CHECK(flash_maint_region() == SLOT_A && !sl.other && log_has("RELOCATE may copy it to slot A"),
	      "boot at the stock slot: region slot A, no inactive slot");
	ref_save();
	allow_slot = SLOT_A;
	r = job(UPD_RELOCATE, 0);
	table_installed(t);
	CHECK(r == UPD_R_OK && !memcmp(chip + SLOT_A, chip + SLOT_STOCK, SLOT_SIZE),
	      "RELOCATE: slot A is the helper's slot byte for byte (%lu, %s)", UL(r), jtext);
	CHECK(!memcmp(chip + FLASH_TABLE, t, FLASH_TABLE_BYTES), "RELOCATE: the table is the stock updater's "
	      "table of a virgin unit (case A) byte for byte");
	CHECK(outside_diff(0, 1, SLOT_A) == 0 && !memcmp(chip + SLOT_STOCK, ref + SLOT_STOCK, SLOT_SIZE),
	      "RELOCATE changed only slot A and the table");
	CHECK(jcalls > 3 * SLOT_SIZE / FLASH_SECTOR && jcalls <= 4 * SLOT_SIZE / FLASH_SECTOR + 3,
	      "RELOCATE in pieces (scan, an erase and the writes of each sector, the read back): %lu "
	      "calls", UL(jcalls));
	{
		char w[48];

		snprintf(w, sizeof(w), "crc=%08lx was=stock", UL(slot_crc32(0, chip + SLOT_A, SLOT_SIZE)));
		CHECK(!strcmp(jtext, w) && log_has("slot: relocate: slot A holds stock"), "RELOCATE "
		      "reply %s, logged", jtext);
	}
	ops = wr_ops();
	CHECK(flash_maint_region() == 0 && job(UPD_RELOCATE, 0) == UPD_R_RUNNING && wr_ops() == ops,
	      "after the table write the region is gone: a second RELOCATE refused (running)");
	allow_slot = 0;
	/* the next boot runs slot A: case A, the region is the stock slot */
	boot(SLOT_A, SLOT_A);
	CHECK(sl.other == SLOT_B && flash_maint_region() == SLOT_STOCK && !sl.stock,
	      "the boot after RELOCATE: slot A runs, B inactive, the stock slot the helper's region");
	/* slot A blank, or ours: copied too; only sectors that differ are written */
	for (i = 0; i < 2; i++) {
		fx(0, SLOT_A, 0, 0);
		memcpy(chip + FLASH_TABLE, g, FLASH_TABLE_BYTES);
		image_put(SLOT_STOCK, "h-maint", 0xB1234, 13);
		if (i)
			image_put(SLOT_A, "h-maint", 0xB1234, 13);	/* an earlier copy, the same */
		chip[SLOT_A + 0x5000] ^= i ? 0x10 : 0;		/* differs in one sector */
		maint_boot_as(0, SLOT_STOCK);
		allow_slot = SLOT_A;
		ops = s1_erases;
		r = job(UPD_RELOCATE, 0);
		CHECK(r == UPD_R_OK && !memcmp(chip + SLOT_A, chip + SLOT_STOCK, SLOT_SIZE) &&
		      !memcmp(chip + FLASH_TABLE, t, FLASH_TABLE_BYTES) && s1_erases - ops == (i ? 2U : 1U),
		      "RELOCATE over %s slot A: copied, erases %lu", i ? "an older copy of" : "a blank",
		      UL(s1_erases - ops));
		allow_slot = 0;
	}
	/* refusals before any write */
	{
		static const struct { uint32_t at; uint8_t v; uint32_t r; const char *why, *what; } bad[] = {
			{ 0, 15, UPD_R_TABLE, "why=count", "15 entries" },
			{ 4 + 32 * 11 + 14, 0xC3, UPD_R_TABLE, "why=layout", "PIC moved" },
			{ 4 + 32 * 9 + 8, 0xC1, UPD_R_TABLE, "why=layout", "LEAVE's size" },
			{ 4 + 32 * 14 + 2, 'P', UPD_R_TABLE, "why=tail", "a byte of a 15th entry" },
			{ 4 + 32 * 2 + 2, 'P', UPD_R_TABLE, "why=names", "FONT renamed" },
		};

		for (i = 0; i < sizeof(bad) / sizeof(bad[0]); i++) {
			fx(0, SLOT_A, 0, 0);
			memcpy(chip + FLASH_TABLE, g, FLASH_TABLE_BYTES);
			chip[FLASH_TABLE + bad[i].at] = bad[i].v;
			image_put(SLOT_STOCK, "h-maint", 0x1000, 13);
			maint_boot_as(0, SLOT_STOCK);
			ref_save();
			r = job(UPD_RELOCATE, 0);
			CHECK(r == bad[i].r && !strcmp(jtext, bad[i].why) && outside_diff(0, 0, 0) == 0,
			      "RELOCATE refused, %s: %s, nothing written", bad[i].what, jtext);
		}
	}
	/* the names as on a virgin unit (case A) while running the stock slot: table:names */
	fx(0, SLOT_A, 0, 0);
	image_put(SLOT_STOCK, "h-maint", 0x1000, 13);
	maint_boot_as(0, SLOT_STOCK);
	CHECK(sl.table == SLOT_A && flash_maint_region() == 0, "XIP stock, table PROG slot A: no region");
	ref_save();
	CHECK(job(UPD_RELOCATE, 0) == UPD_R_RUNNING && outside_diff(0, 0, 0) == 0,
	      "RELOCATE with the table naming slot A: running");
	/* the helper running from slot A (case A): RELOCATE refused */
	fx(0, SLOT_A, 1, 1);
	boot(SLOT_A, SLOT_A);
	ref_save();
	CHECK(job(UPD_RELOCATE, 0) == UPD_R_RUNNING && !strcmp(jtext, "xip=007a0000") &&
	      outside_diff(0, 0, 0) == 0, "RELOCATE from slot A: running (%s)", jtext);
	/* slot A holds anything else (another stock version): taken, reported (review 2026-11-14) */
	fx(0, SLOT_A, 0, 0);
	memcpy(chip + FLASH_TABLE, g, FLASH_TABLE_BYTES);
	image_put(SLOT_STOCK, "h-maint", 0x1000, 13);
	memcpy(chip + SLOT_A, "PROGV1.0.0.8", 12);	/* a stock id, not the golden CRC */
	chip[SLOT_A + 0x20000] = 0x12;
	maint_boot_as(0, SLOT_STOCK);
	allow_slot = SLOT_A;
	r = job(UPD_RELOCATE, 0);
	allow_slot = 0;
	CHECK(r == UPD_R_OK && text_has("was=other") && !memcmp(chip + SLOT_A, chip + SLOT_STOCK, SLOT_SIZE) &&
	      !memcmp(chip + FLASH_TABLE, t, FLASH_TABLE_BYTES),
	      "RELOCATE over another program: copied, it says what slot A held (%s)", jtext);
	/* an interrupted RELOCATE (a lost link or a power cut after the erase of sector 0, a page 0
	 * write that fails, after 50 sectors): slot A is neither stock nor ours; RELOCATE again ends in
	 * the case A table with slot A the helper byte for byte */
	for (i = 0; i < 3; i++) {
		static const char *const how[] = { "the erase of sector 0", "a failed page 0 write",
						   "50 sectors" };
		uint32_t e0, first = 1, n = 0;

		fx(0, SLOT_A, 0, 0);
		memcpy(chip + FLASH_TABLE, g, FLASH_TABLE_BYTES);
		image_put(SLOT_STOCK, "h-maint", 0xB1234, 13);
		stock_put(SLOT_A, 0);
		maint_boot_as(0, SLOT_STOCK);
		allow_slot = SLOT_A;
		e0 = s1_erases;
		if (i == 1)
			s1_fail_writes = WRITE_TRIES;
		do {		/* the job until the cut, no further call: the link is gone */
			jtext[0] = 0;
			r = slot_job(UPD_RELOCATE, 0, first, jtext, sizeof(jtext));
			first = 0;
			n++;
		} while (r == UPD_R_MORE && (i == 1 || s1_erases - e0 < (i == 2 ? 50U : 1U)) && n < 5000);
		s1_fail_writes = 0;
		CHECK(i == 1 ? r == UPD_R_FLASH && text_has("at=007a0000") : r == UPD_R_MORE,
		      "cut after %s (%lu %s)", how[i], UL(r), jtext);
		/* sector 0: erased (cut 1, 2), or the helper's first bytes (cut 3: a partial copy) */
		CHECK(!memcmp(chip + FLASH_TABLE, g, FLASH_TABLE_BYTES) &&
		      (i == 2 ? !memcmp(chip + SLOT_A, chip + SLOT_STOCK, FLASH_SECTOR) &&
		       memcmp(chip + SLOT_A, chip + SLOT_STOCK, SLOT_SIZE) : chip[SLOT_A] == 0xFF),
		      "cut after %s: the table unchanged, slot A partly done", how[i]);
		r = job(UPD_LAYOUT, UPD_ITEM_SLOT + 1);
		CHECK(r == UPD_R_OK && text_has(i == 2 ? "holds=ours" : "holds=other"),
		      "cut after %s: slot A is no stock program (%s)", how[i], jtext);
		/* the next link (or the next boot of the helper) */
		maint_boot_as(0, SLOT_STOCK);
		r = job(UPD_RELOCATE, 0);
		CHECK(r == UPD_R_OK && text_has(i == 2 ? "was=ours" : "was=other") &&
		      !memcmp(chip + SLOT_A, chip + SLOT_STOCK, SLOT_SIZE)
		      && !memcmp(chip + FLASH_TABLE, t, FLASH_TABLE_BYTES),
		      "cut after %s, RELOCATE again: slot A the helper, the case A table byte for byte (%s)",
		      how[i], jtext);
		allow_slot = 0;
	}
	/* a write failing in the copy: flash, the table unchanged */
	fx(0, SLOT_A, 0, 0);
	memcpy(chip + FLASH_TABLE, g, FLASH_TABLE_BYTES);
	image_put(SLOT_STOCK, "h-maint", 0x8000, 13);
	maint_boot_as(0, SLOT_STOCK);
	allow_slot = SLOT_A;
	s1_fail_writes = 1000;
	r = job(UPD_RELOCATE, 0);
	s1_fail_writes = 0;
	CHECK(r == UPD_R_FLASH && text_has("at=007a0000") && !memcmp(chip + FLASH_TABLE, g, FLASH_TABLE_BYTES),
	      "RELOCATE with failing writes: flash (%s), the table unchanged", jtext);
	/* an erase failing (slot A golden stock: every sector with data is erased first) */
	stock_put(SLOT_A, 0);
	s1_erase_budget = 0;
	r = job(UPD_RELOCATE, 0);
	s1_erase_budget = 0xFFFFFFFFU;
	CHECK(r == UPD_R_FLASH && text_has("at=007a0000") && !memcmp(chip + FLASH_TABLE, g, FLASH_TABLE_BYTES),
	      "RELOCATE with a failing erase: flash (%s), the table unchanged", jtext);
	allow_slot = 0;

	/* TARGET 1: running A or B with a table of ours; refused at the stock slot */
	fx(0, SLOT_A, 1, 1);
	boot(SLOT_A, SLOT_A);
	CHECK(job(UPD_TARGET, UPD_TGT_STOCK) == UPD_R_OK && log_has("writes the stock slot"),
	      "TARGET 1, slot A running (14 entries)");
	CHECK(job(UPD_TARGET, 7) == UPD_R_BOUNDS, "TARGET 7: bounds");
	fx(1, SLOT_B, 1, 1);
	boot(SLOT_B, SLOT_B);
	CHECK(job(UPD_TARGET, UPD_TGT_STOCK) == UPD_R_OK, "TARGET 1, slot B running (15 entries)");
	fx(0, SLOT_A, 0, 0);
	memcpy(chip + FLASH_TABLE, g, FLASH_TABLE_BYTES);
	maint_boot_as(0, SLOT_STOCK);
	CHECK(job(UPD_TARGET, UPD_TGT_STOCK) == UPD_R_RUNNING, "TARGET 1 at the stock slot: running");
	fx(1, SLOT_A, 1, 1);
	boot(SLOT_A, SLOT_A);
	chip[FLASH_TABLE + 4 + 32 * 12 + 14] ^= 1;	/* ALARM moved after the boot */
	CHECK(job(UPD_TARGET, UPD_TGT_STOCK) == UPD_R_TABLE && !strcmp(jtext, "why=layout"),
	      "TARGET 1 with an unknown table: %s", jtext);

	/* STOCK: the golden program with 0xFF after it */
	fx(1, SLOT_A, 1, 1);
	boot(SLOT_A, SLOT_A);
	stock_put(SLOT_STOCK, 1);
	CHECK(job(UPD_STOCK, 0) == UPD_R_OK && !strcmp(jtext, "crc=705f562a id=1 ff=1"),
	      "STOCK: golden, 0xFF after it (%s)", jtext);
	stock_put(SLOT_STOCK, 0);
	CHECK(job(UPD_STOCK, 0) == UPD_R_STOCK && !strcmp(jtext, "crc=705f562a id=1 ff=0"),
	      "STOCK: golden as in the dump (zeros after it): stock (%s)", jtext);
	stock_put(SLOT_STOCK, 1);
	chip[SLOT_STOCK + 0x40000] ^= 1;
	CHECK(job(UPD_STOCK, 0) == UPD_R_STOCK && text_has("id=1 ff=1"), "STOCK: one bit off (%s)", jtext);
	memset(chip + SLOT_STOCK, 0xFF, SLOT_SIZE);
	CHECK(job(UPD_STOCK, 0) == UPD_R_STOCK && text_has("id=0"), "STOCK: blank (%s)", jtext);

	/* BACK: 15 entries, slot A runs; the golden table byte for byte */
	for (i = 0; i < 3; i++) {
		fx(i != 2, i == 1 ? SLOT_B : SLOT_A, 1, 1);
		stock_put(SLOT_STOCK, 0);
		if (i == 1)
			boot(SLOT_B, SLOT_B);
		else
			boot(SLOT_A, SLOT_A);
		ref_save();
		r = job(UPD_BACK, 0);
		CHECK(r == UPD_R_OK && !memcmp(chip + FLASH_TABLE, g, FLASH_TABLE_BYTES),
		      "BACK from %s: the golden table byte for byte (%lu %s)", i == 0 ? "15 entries, A" :
		      i == 1 ? "15 entries, B" : "14 entries, A", UL(r), jtext);
		CHECK(outside_diff(0, 1, 0) == 0 && log_has("back to stock: file table golden"),
		      "BACK changed only the table");
		ops = wr_ops();
		CHECK(flash_slot_inactive() == 0 && flash_maint_region() == 0 &&
		      flash_slot_erase(i == 1 ? SLOT_A : SLOT_B) == FLASH_E_BOUNDS &&
		      job(UPD_TARGET, UPD_TGT_STOCK) == UPD_R_RUNNING && job(UPD_BACK, 0) != UPD_R_OK &&
		      wr_ops() == ops, "after BACK no slot, region or table write until the reboot");
	}
	/* BACK refusals, nothing written */
	fx(1, SLOT_A, 1, 1);
	boot(SLOT_A, SLOT_A);
	ref_save();
	CHECK(job(UPD_BACK, 0) == UPD_R_STOCK && text_has("id=1") && outside_diff(0, 0, 0) == 0,
	      "BACK without the golden stock program: stock (%s)", jtext);
	fx(1, SLOT_A, 1, 1);
	stock_put(SLOT_STOCK, 0);
	trial_put(SLOT_A, 3, 1, 0, 0);
	boot(SLOT_A, SLOT_A);
	ref_save();
	CHECK(job(UPD_BACK, 0) == UPD_R_TRIAL && outside_diff(0, 0, 0) == 0,
	      "BACK while the running build is on trial: trial");
	fx(1, SLOT_A, 1, 1);
	stock_put(SLOT_STOCK, 0);
	trial_put(SLOT_A, 3, 1, 1, 0);
	boot(SLOT_A, SLOT_A);
	CHECK(job(UPD_BACK, 0) == UPD_R_OK, "BACK after the trial was confirmed");
	fx(1, SLOT_A, 1, 1);
	stock_put(SLOT_STOCK, 0);
	boot(SLOT_A, SLOT_B);
	ref_save();
	CHECK(job(UPD_BACK, 0) == UPD_R_TABLE && !strcmp(jtext, "why=running") && outside_diff(0, 0, 0) == 0,
	      "BACK with the sources disagreeing: why=running");
	fx(1, SLOT_A, 1, 1);
	stock_put(SLOT_STOCK, 0);
	chip[FLASH_TABLE + 4 + 32 * 1 + 12] ^= 1;	/* GIF moved */
	boot(SLOT_A, SLOT_A);
	ref_save();
	CHECK(job(UPD_BACK, 0) == UPD_R_TABLE && !strcmp(jtext, "why=layout") && outside_diff(0, 0, 0) == 0,
	      "BACK with an unknown table: why=layout");
	/* BACK while the helper runs from the stock slot (case B): RELOCATE's table change, no copy */
	for (i = 0; i < 2; i++) {
		fx(0, SLOT_A, 0, 0);
		memcpy(chip + FLASH_TABLE, g, FLASH_TABLE_BYTES);
		image_put(SLOT_STOCK, "h-maint", 0x8000, 13);
		stock_put(SLOT_A, 0);
		if (i)
			chip[SLOT_A + 0x40000] ^= 0x40;	/* another stock version: any CRC */
		maint_boot_as(0, SLOT_STOCK);
		ref_save();
		r = job(UPD_BACK, 0);
		table_installed(t);
		CHECK(r == UPD_R_OK && !memcmp(chip + FLASH_TABLE, t, FLASH_TABLE_BYTES) &&
		      outside_diff(0, 1, 0) == 0 && log_has("back to stock from the stock slot"),
		      "case B BACK (%s): the table as before the stock update, only the table changed",
		      i ? "another stock version in slot A" : "the golden stock in slot A");
		ops = wr_ops();
		CHECK(flash_maint_region() == 0 && job(UPD_RELOCATE, 0) == UPD_R_RUNNING && wr_ops() == ops,
		      "after the case B BACK no more table or slot change");
	}
	{
		static const char *const what[] = { "sector 0 erased (a RELOCATE began)", "our image",
						    "blank" };

		for (i = 0; i < 3; i++) {
			fx(0, SLOT_A, 0, 0);
			memcpy(chip + FLASH_TABLE, g, FLASH_TABLE_BYTES);
			image_put(SLOT_STOCK, "h-maint", 0x8000, 13);
			stock_put(SLOT_A, 0);
			if (i == 0)
				memset(chip + SLOT_A, 0xFF, FLASH_SECTOR);
			else if (i == 1)
				image_put(SLOT_A, "h-maint", 0x8000, 13);
			else
				memset(chip + SLOT_A, 0xFF, SLOT_SIZE);
			maint_boot_as(0, SLOT_STOCK);
			ref_save();
			r = job(UPD_BACK, 0);
			CHECK(r == UPD_R_CONTENT && text_has("holds=nostock") && outside_diff(0, 0, 0) == 0,
			      "case B BACK refused, slot A %s: content, nothing written", what[i]);
		}
	}
	fx(0, SLOT_A, 0, 0);
	memcpy(chip + FLASH_TABLE, g, FLASH_TABLE_BYTES);
	chip[FLASH_TABLE + 4 + 32 * 11 + 14] ^= 1;	/* PIC moved */
	image_put(SLOT_STOCK, "h-maint", 0x8000, 13);
	stock_put(SLOT_A, 0);
	maint_boot_as(0, SLOT_STOCK);
	ref_save();
	CHECK(job(UPD_BACK, 0) == UPD_R_TABLE && !strcmp(jtext, "why=layout") && outside_diff(0, 0, 0) == 0,
	      "case B BACK with an unknown table: why=layout, nothing written");
	/* TARGET 1 refused when the stock slot holds the golden program already, any tail */
	for (i = 0; i < 3; i++) {
		fx(0, SLOT_A, 1, 1);
		boot(SLOT_A, SLOT_A);
		stock_put(SLOT_STOCK, i == 1);
		if (i == 2)
			chip[SLOT_STOCK + 0x1000] ^= 1;
		ops = wr_ops();
		r = job(UPD_TARGET, UPD_TGT_STOCK);
		CHECK(i == 2 ? r == UPD_R_OK : r == UPD_R_DONE && !strcmp(jtext, "crc=705f562a"),
		      "TARGET 1, the stock slot %s: %s (%s)", i == 0 ? "golden as dumped" : i == 1 ?
		      "golden, 0xFF after it" : "one bit off", i == 2 ? "ok" : "done", jtext);
		CHECK(wr_ops() == ops && jcalls == SLOT_SIZE / FLASH_SECTOR + 1, "TARGET 1 reads, writes "
		      "nothing (%lu calls)", UL(jcalls));
	}
	/* the kept check of flash.c sees a byte RELOCATE or BACK may not change */
	table_installed(t);
	memcpy(u, t, sizeof(u));
	u[4 + 32 * 8 + 20] ^= 1;	/* PFILE */
	CHECK(maint_kept(SLOT_TAB_RELOCATE, t, t) && !maint_kept(SLOT_TAB_RELOCATE, t, u) &&
	      !maint_kept(SLOT_TAB_BACK, t, u), "maint_kept: PFILE's bytes are kept");
	memcpy(u, t, sizeof(u));
	u[4 + 32 * 9 + 8] ^= 1;		/* LEAVE's size */
	CHECK(!maint_kept(SLOT_TAB_RELOCATE, t, u) && maint_kept(SLOT_TAB_BACK, t, u),
	      "maint_kept: LEAVE's size only for BACK");
	memcpy(u, t, sizeof(u));
	u[4 + 32 * 5 + 3] ^= 1;		/* BOAR1's name */
	CHECK(maint_kept(SLOT_TAB_RELOCATE, t, u) && maint_kept(SLOT_TAB_BACK, t, u),
	      "maint_kept: the names of entries 4 to 7 may change");
	memcpy(u, t, sizeof(u));
	u[4 + 32 * 5 + 12] ^= 1;	/* BOAR1's offset */
	CHECK(!maint_kept(SLOT_TAB_BACK, t, u) && !maint_kept(SLOT_TAB_RELOCATE, t, u),
	      "maint_kept: entry 5's offset is kept");
	group_end("10 the helper (MAINT)");
}

/* ---- 11: plan 15, WRITE VOICE ------------------------------------------------------------- */

static uint8_t *voice_gold;		/* the golden dump's VOICE region, NULL: none */

/* a TBXS list of n sounds (entries 32.., names "sound <i>"), default def, into header h */
static void list_put(uint8_t *h, uint32_t n, uint32_t def)
{
	uint8_t *p = h + VOICE_LIST_AT;
	uint32_t i, k = VOICE_LIST_HEAD + n * VOICE_LIST_ENTRY;

	memset(p, 0, VOICE_DATA - VOICE_LIST_AT);
	memcpy(p, "TBXS", 4);
	p[4] = 1;
	p[5] = (uint8_t)n;
	p[6] = (uint8_t)def;
	for (i = 0; i < n; i++) {
		p[VOICE_LIST_HEAD + VOICE_LIST_ENTRY * i] = (uint8_t)(32 + i);
		snprintf((char *)p + VOICE_LIST_HEAD + VOICE_LIST_ENTRY * i + 1, VOICE_LIST_NAME, "sound %u",
			 (unsigned)(i + 1) & 0xFFU);
	}
	put32(p + k, slot_crc32(0, p, k));
}

#define VOICE_LEN (VOICE_ENTRIES * 0x100U)	/* the data of voice_put */

/* a VOICE file in the chip's VOICE region (the rest 0xFF) and its header in h: 52 entries of 0x100
 * bytes, a data pattern, its sum; n sounds listed (0: no list), default def */
static void voice_put(uint8_t *h, uint32_t n, uint32_t def)
{
	uint8_t *v = chip + FLASH_VOICE_START;
	uint32_t i;

	memset(v, 0xFF, FLASH_VOICE_SIZE);
	memset(h, 0, VOICE_DATA);
	for (i = 0; i < VOICE_ENTRIES; i++) {
		put32(h + 8 * i, VOICE_DATA + 0x100U * i);
		put32(h + 8 * i + 4, 0x100U);
	}
	for (i = 0; i < VOICE_LEN; i++)
		v[VOICE_DATA + i] = (uint8_t)(i * 7 + (i >> 8));
	put32(h + VOICE_SUM_AT, voice_sum32(0, v + VOICE_DATA, VOICE_LEN));
	put32(h + VOICE_SUM_AT + 4, VOICE_LEN);
	if (n)
		list_put(h, n, def);
	memcpy(v, h, VOICE_DATA);
}

/* the page programs of the commit, in order */
static uint32_t pg_at[8], npg;

static void pg_record(uint32_t kind, uint32_t addr)
{
	if (kind == 2 && npg < 8)
		pg_at[npg++] = addr;
}

static uint32_t voice_hdr(const uint8_t *h, uint32_t len)
{
	jtext[0] = 0;
	return upds_hal_voice(h, len, jtext, sizeof(jtext));
}

static void test_voice(void)
{
	static uint8_t h[VOICE_DATA], g[VOICE_DATA], b[FLASH_PAGE];
	uint8_t *big;
	char want[128];
	uint32_t r, ops, i, v0, rd;

	group_begin();
	/* the read exception: whole reads inside the VOICE region, nothing else */
	{
		static const struct { uint32_t a, n, refused; const char *what; } rdv[] = {
			{ 0x0012A000U, 4, 0, "VOICE's first bytes" }, { 0x00129FFFU, 1, 1, "FONT's last byte" },
			{ 0x00129FFFU, 2, 1, "across FONT into VOICE" }, { 0x00129000U, 0x1001, 1, "FONT's last sector and VOICE's first byte" },
			{ 0x006BFFFFU, 1, 0, "VOICE's last byte" }, { 0x006BFF00U, 0x100, 0, "VOICE's last page" },
			{ 0x006BFFFFU, 2, 1, "across VOICE into the stock slot" },
			{ 0x0012A000U, FLASH_VOICE_SIZE, 0, "the whole region" },
			{ 0x0012A000U, FLASH_VOICE_SIZE + 1, 1, "the region and one byte" },
			{ 0x0000E000U, 0x00200000U, 1, "GIF to inside VOICE" }, { 0x00016000U, 4, 1, "FONT" },
			{ 0x0000E000U, 4, 1, "GIF" }, { 0x00AC0000U, 4, 1, "MOVIE" }, { 0x00C20000U, 4, 1, "PIC" },
			{ 0x00C60000U, 4, 1, "ALARM" }, { 0x00F60000U, 4, 1, "DIVM" },
		};

		big = malloc(FLASH_VOICE_SIZE + 1);
		if (!big)
			abort();
		fx(1, SLOT_A, 1, 1);
		for (i = 0; i < sizeof(rdv) / sizeof(rdv[0]); i++) {
			uint32_t r0 = s1_reads;

			CHECK(flash_read(rdv[i].a, big, rdv[i].n) == !rdv[i].refused &&
			      (s1_reads == r0) == rdv[i].refused, "read %s %08lx+%lx: %s", rdv[i].what,
			      UL(rdv[i].a), UL(rdv[i].n), rdv[i].refused ? "refused before stage 1" : "read");
		}
		free(big);
	}
	CHECK(flash_voice_range_ok(FLASH_VOICE_START, FLASH_VOICE_SIZE) &&
	      !flash_voice_range_ok(FLASH_VOICE_START, FLASH_VOICE_SIZE + 1) &&
	      !flash_voice_range_ok(FLASH_VOICE_START - 1, 1) && flash_voice_range_ok(SLOT_STOCK - 1, 1) &&
	      !flash_voice_range_ok(SLOT_STOCK, 1) && !flash_voice_range_ok(0xFFFFFFFFU, 2),
	      "flash_voice_range_ok: both ends, no overflow");
	/* the VOICE writers: refused outside the region before stage 1, both ends written */
	fx(1, SLOT_A, 1, 1);
	boot(SLOT_A, SLOT_A);
	ops = wr_ops();
	v0 = s1_violations;
	memset(b, 0x3C, sizeof(b));
	CHECK(flash_voice_erase(FLASH_VOICE_START - FLASH_SECTOR) == FLASH_E_BOUNDS &&
	      flash_voice_erase(SLOT_STOCK) == FLASH_E_BOUNDS && flash_voice_erase(FLASH_TABLE) == FLASH_E_BOUNDS &&
	      flash_voice_erase(SLOT_B) == FLASH_E_BOUNDS && flash_voice_erase(FLASH_STORE_START) == FLASH_E_BOUNDS &&
	      flash_voice_erase(FLASH_TRIAL_START) == FLASH_E_BOUNDS && flash_voice_erase(0xFFFFF000U) == FLASH_E_BOUNDS &&
	      flash_voice_erase(FLASH_VOICE_START + 0x100) == FLASH_E_ALIGN &&
	      flash_voice_write(FLASH_VOICE_START - FLASH_PAGE, b) == FLASH_E_BOUNDS &&
	      flash_voice_write(SLOT_STOCK, b) == FLASH_E_BOUNDS && flash_voice_write(SLOT_B, b) == FLASH_E_BOUNDS &&
	      flash_voice_write(FLASH_VOICE_START + 0x10, b) == FLASH_E_ALIGN &&
	      flash_voice_write(FLASH_VOICE_START + FLASH_VOICE_SIZE - 0x80, b) == FLASH_E_BOUNDS &&
	      wr_ops() == ops, "VOICE writers: below and above the region, the stock slot, slot B, the table, "
	      "the store, the trial sector, unaligned: refused before stage 1");
	CHECK(flash_maint_erase(FLASH_VOICE_START) == FLASH_E_BOUNDS &&
	      flash_maint_write(SLOT_STOCK - FLASH_PAGE, b) == FLASH_E_BOUNDS &&
	      flash_slot_erase(FLASH_VOICE_START) == FLASH_E_BOUNDS && wr_ops() == ops,
	      "the helper's region and the inactive slot's writers never reach VOICE");
	allow_voice = 1;
	CHECK(flash_voice_erase(FLASH_VOICE_START) == FLASH_OK &&
	      flash_voice_erase(FLASH_VOICE_START + FLASH_VOICE_SIZE - FLASH_SECTOR) == FLASH_OK &&
	      flash_voice_write(FLASH_VOICE_START, b) == FLASH_OK &&
	      flash_voice_write(FLASH_VOICE_START + FLASH_VOICE_SIZE - FLASH_PAGE, b) == FLASH_OK &&
	      chip[FLASH_VOICE_START] == 0x3C && chip[SLOT_STOCK - 1] == 0x3C && chip[SLOT_STOCK] == 'P' &&
	      chip[FLASH_VOICE_START + FLASH_PAGE] == 0xFF && s1_violations == v0,
	      "VOICE's first and last sector erased and written, each verified through the read exception");
	allow_voice = 0;

	/* TARGET 2: the header check (upds_hal_voice), nothing written */
	fx(1, SLOT_A, 1, 1);
	boot(SLOT_A, SLOT_A);
	voice_put(h, 6, 5);
	ops = wr_ops();
	r = voice_hdr(h, VOICE_DATA);
	snprintf(want, sizeof(want), "sounds=6 default=5 list=tbxs length=%lu sum=%08lx", UL(VOICE_LEN),
		 UL(get32(h + VOICE_SUM_AT)));
	CHECK(r == UPD_R_OK && !strcmp(jtext, want) && log_has("the new header checked"),
	      "TARGET 2, a header with a list of 6: %s", jtext);
	voice_put(h, 0, 0);
	r = voice_hdr(h, VOICE_DATA);
	CHECK(r == UPD_R_OK && !strncmp(jtext, "sounds=12 default=8 list=stock ", 31),
	      "TARGET 2, a header without a list: the stock list (%s)", jtext);
	memcpy(g, h, VOICE_DATA);
	put32(g + 8 * 10 + 4, 0);
	CHECK(voice_hdr(g, VOICE_DATA) == UPD_R_VOICE && !strcmp(jtext, "why=index code=-2"),
	      "TARGET 2, an entry of size 0: %s", jtext);
	put32(g + 8 * 10 + 4, 0x100);
	put32(g + VOICE_SUM_AT + 4, 0x586700U);
	CHECK(voice_hdr(g, VOICE_DATA) == UPD_R_VOICE && !strcmp(jtext, "why=index code=-3"),
	      "TARGET 2, the data length past the used bytes: %s", jtext);
	memset(g, 0xFF, VOICE_DATA);
	CHECK(voice_hdr(g, VOICE_DATA) == UPD_R_VOICE && !strcmp(jtext, "why=index code=-2"),
	      "TARGET 2, an erased header: %s", jtext);
	voice_put(h, 6, 5);
	memcpy(g, h, VOICE_DATA);
	g[VOICE_LIST_AT + VOICE_LIST_HEAD + 3] ^= 1;
	CHECK(voice_hdr(g, VOICE_DATA) == UPD_R_VOICE && !strcmp(jtext, "why=list code=-7"),
	      "TARGET 2, a list with a bad CRC: %s", jtext);
	memcpy(g, h, VOICE_DATA);
	g[VOICE_LIST_AT + 6] = 7;
	CHECK(voice_hdr(g, VOICE_DATA) == UPD_R_VOICE && !strcmp(jtext, "why=list code=-4"),
	      "TARGET 2, a default above the count: %s", jtext);
	CHECK(voice_hdr(h, VOICE_DATA - 1) == UPD_R_LEN && voice_hdr(h, VOICE_DATA + FLASH_PAGE) == UPD_R_LEN,
	      "TARGET 2 with another length: len");
	/* the table's VOICE entry must be the golden one; its used bytes are taken */
	{
		static const struct { uint32_t at, v; const char *what; } tb[] = {
			{ 12, 0x0012B000U, "VOICE moved" }, { 8, 0x1657U, "VOICE's size" },
			{ 16, 0x00596001U, "used past the region" }, { 2, 0x4F4F4F4FU, "VOICE renamed" },
		};

		for (i = 0; i < sizeof(tb) / sizeof(tb[0]); i++) {
			fx(1, SLOT_A, 1, 1);
			put32(chip + FLASH_TABLE + 4 + 32 * 3 + tb[i].at, tb[i].v);
			boot(SLOT_A, SLOT_A);
			voice_put(h, 6, 5);
			CHECK(voice_hdr(h, VOICE_DATA) == UPD_R_VOICE && !strcmp(jtext, "why=table") &&
			      job(UPD_VOICE, 0) == UPD_R_VOICE && !strcmp(jtext, "why=table"),
			      "TARGET 2 and VOICE with the table's entry changed (%s): why=table", tb[i].what);
		}
		fx(1, SLOT_A, 1, 1);
		put32(chip + FLASH_TABLE + 4 + 32 * 3 + 16, 0x3000);	/* used: below the entries' end */
		boot(SLOT_A, SLOT_A);
		voice_put(h, 6, 5);
		CHECK(voice_hdr(h, VOICE_DATA) == UPD_R_VOICE && !strcmp(jtext, "why=index code=-2"),
		      "TARGET 2 checks against the table's used bytes (0x3000): %s", jtext);
	}
	CHECK(wr_ops() == ops, "the header checks wrote nothing");

	/* VOICE: the region read back, checked, summed 4 KiB per call */
	fx(1, SLOT_A, 1, 1);
	boot(SLOT_A, SLOT_A);
	voice_put(h, 6, 5);
	ops = wr_ops();
	rd = s1_reads;
	r = job(UPD_VOICE, 0);
	snprintf(want, sizeof(want), "sounds=6 default=5 list=tbxs length=%lu sum=%08lx", UL(VOICE_LEN),
		 UL(get32(h + VOICE_SUM_AT)));
	CHECK(r == UPD_R_OK && !strcmp(jtext, want) && jcalls == 1 + (VOICE_LEN + FLASH_SECTOR - 1) / FLASH_SECTOR &&
	      log_has("check: sounds=6"), "VOICE with a list of 6: %s (%lu calls)", jtext, UL(jcalls));
	CHECK(s1_reads > rd && wr_ops() == ops, "VOICE reads, writes nothing");
	voice_put(h, 0, 0);
	r = job(UPD_VOICE, 0);
	CHECK(r == UPD_R_OK && !strncmp(jtext, "sounds=12 default=8 list=stock ", 31),
	      "VOICE without a list: %s", jtext);
	voice_put(h, 6, 5);
	i = chip[FLASH_VOICE_START + VOICE_DATA + VOICE_LEN - 1];
	chip[FLASH_VOICE_START + VOICE_DATA + VOICE_LEN - 1] ^= 0x20;
	r = job(UPD_VOICE, 0);
	snprintf(want, sizeof(want), "why=sum sum=%08lx stored=%08lx",
		 UL(get32(h + VOICE_SUM_AT) - i + (i ^ 0x20)), UL(get32(h + VOICE_SUM_AT)));
	CHECK(r == UPD_R_VOICE && !strcmp(jtext, want) && log_has("MISMATCH"),
	      "VOICE with the last data byte changed: %s", jtext);
	voice_put(h, 6, 5);
	chip[FLASH_VOICE_START + VOICE_DATA + VOICE_LEN] = 0;	/* after the data: not summed */
	CHECK(job(UPD_VOICE, 0) == UPD_R_OK, "VOICE: a byte after the data is not part of it");
	memset(chip + FLASH_VOICE_START, 0xFF, FLASH_SECTOR);
	r = job(UPD_VOICE, 0);
	CHECK(r == UPD_R_VOICE && !strcmp(jtext, "why=index code=-2") && jcalls == 1,
	      "VOICE with its first sector erased (an interrupted write): %s", jtext);
	voice_put(h, 6, 5);
	chip[FLASH_VOICE_START + VOICE_LIST_AT + VOICE_LIST_HEAD + 20] ^= 1;
	r = job(UPD_VOICE, 0);
	CHECK(r == UPD_R_VOICE && !strcmp(jtext, "why=list code=-7"), "VOICE with a damaged list: %s", jtext);
	CHECK(wr_ops() == ops, "VOICE wrote nothing");
	if (voice_gold) {
		memcpy(chip + FLASH_VOICE_START, voice_gold, FLASH_VOICE_SIZE);
		r = job(UPD_VOICE, 0);
		snprintf(want, sizeof(want), "sounds=12 default=8 list=stock length=%lu sum=%08lx",
			 UL(get32(voice_gold + VOICE_SUM_AT + 4)), UL(get32(voice_gold + VOICE_SUM_AT)));
		CHECK(r == UPD_R_OK && !strcmp(jtext, want) &&
		      jcalls == 1 + (get32(voice_gold + VOICE_SUM_AT + 4) + FLASH_SECTOR - 1) / FLASH_SECTOR,
		      "VOICE, the golden VOICE: %s (%lu calls)", jtext, UL(jcalls));
		CHECK(voice_hdr(voice_gold, VOICE_DATA) == UPD_R_OK && !strcmp(jtext, want),
		      "TARGET 2 with the golden header: %s", jtext);
	} else {
		printf("  (no golden dump: the golden VOICE skipped)\n");
	}

	/* the commit (VOICE arg 1, review M1): the data summed against the header TARGET 2 kept,
	 * then the header programmed into its blank pages, the last page first */
	fx(1, SLOT_A, 1, 1);
	boot(SLOT_A, SLOT_A);
	vc.held = 0;
	voice_put(h, 6, 5);
	memset(chip + FLASH_VOICE_START, 0xFF, VOICE_DATA);	/* the data written, the header not */
	ops = wr_ops();
	CHECK(job(UPD_VOICE, UPD_VOICE_COMMIT) == UPD_R_VOICE && !strcmp(jtext, "why=nohead") && wr_ops() == ops,
	      "commit without a header from TARGET 2: why=nohead, nothing written");
	CHECK(job(UPD_VOICE, 2) == UPD_R_BOUNDS, "VOICE arg 2: bounds");
	CHECK(voice_hdr(h, VOICE_DATA) == UPD_R_OK && vc.held, "TARGET 2: the header kept");
	allow_voice = 1;
	npg = 0;
	s1_after = pg_record;
	r = job(UPD_VOICE, UPD_VOICE_COMMIT);
	s1_after = 0;
	snprintf(want, sizeof(want), "sounds=6 default=5 list=tbxs length=%lu sum=%08lx head=written",
		 UL(VOICE_LEN), UL(get32(h + VOICE_SUM_AT)));
	CHECK(r == UPD_R_OK && !strcmp(jtext, want) && !memcmp(chip + FLASH_VOICE_START, h, VOICE_DATA) &&
	      wr_ops() - ops == 4 && jcalls == 1 + (VOICE_LEN + FLASH_SECTOR - 1) / FLASH_SECTOR,
	      "commit over a blank header: the data's sum right, the header written: %s", jtext);
	CHECK(npg == 4 && pg_at[0] == FLASH_VOICE_START + 0x300 && pg_at[1] == FLASH_VOICE_START + 0x200 &&
	      pg_at[2] == FLASH_VOICE_START + 0x100 && pg_at[3] == FLASH_VOICE_START,
	      "the header pages programmed the last first (page 0, the index's start, last)");
	CHECK(log_has("commit: sounds=6"), "the commit logged");
	ops = wr_ops();
	r = job(UPD_VOICE, UPD_VOICE_COMMIT);
	CHECK(r == UPD_R_OK && !strcmp(jtext + strlen(jtext) - 10, " head=kept") && wr_ops() == ops,
	      "commit again: the header there already, nothing written (%s)", jtext);
	CHECK(job(UPD_VOICE, UPD_VOICE_CHECK) == UPD_R_OK, "the committed VOICE checks");
	/* the data's sum wrong: refused, the header pages stay blank */
	memset(chip + FLASH_VOICE_START, 0xFF, VOICE_DATA);
	chip[FLASH_VOICE_START + VOICE_DATA + 0x2000] ^= 0x01;
	ops = wr_ops();
	r = job(UPD_VOICE, UPD_VOICE_COMMIT);
	CHECK(r == UPD_R_VOICE && !strncmp(jtext, "why=sum ", 8) && wr_ops() == ops &&
	      chip[FLASH_VOICE_START] == 0xFF && chip[FLASH_VOICE_START + 0x3FF] == 0xFF &&
	      log_has("commit refused, nothing written"), "commit with a data byte wrong: %s, nothing written",
	      jtext);
	chip[FLASH_VOICE_START + VOICE_DATA + 0x2000] ^= 0x01;
	/* header pages neither blank nor the held header: refused, nothing written */
	chip[FLASH_VOICE_START + 0x250] = 0x00;
	r = job(UPD_VOICE, UPD_VOICE_COMMIT);
	CHECK(r == UPD_R_VOICE && !strcmp(jtext, "why=head") && wr_ops() == ops && chip[FLASH_VOICE_START] == 0xFF,
	      "commit over header pages with other bytes: why=head, nothing written");
	memcpy(chip + FLASH_VOICE_START, g, VOICE_DATA);	/* another header (g: a damaged copy of h) */
	r = job(UPD_VOICE, UPD_VOICE_COMMIT);
	CHECK(r == UPD_R_VOICE && !strcmp(jtext, "why=head") && wr_ops() == ops,
	      "commit over another whole header: why=head, nothing written");
	/* a page program failing: flash, page 0 still blank (no valid VOICE) */
	memset(chip + FLASH_VOICE_START, 0xFF, VOICE_DATA);
	s1_fail_writes = WRITE_TRIES;
	r = job(UPD_VOICE, UPD_VOICE_COMMIT);
	s1_fail_writes = 0;
	CHECK(r == UPD_R_FLASH && !strcmp(jtext, "at=0012a300") && chip[FLASH_VOICE_START] == 0xFF &&
	      job(UPD_VOICE, UPD_VOICE_CHECK) == UPD_R_VOICE && !strcmp(jtext, "why=index code=-2"),
	      "a failing page program: flash at the last header page, no valid VOICE");
	/* a refused TARGET 2 drops the kept header */
	memcpy(g, h, VOICE_DATA);
	put32(g + 8 * 3 + 4, 0);
	CHECK(voice_hdr(g, VOICE_DATA) == UPD_R_VOICE && !vc.held &&
	      job(UPD_VOICE, UPD_VOICE_COMMIT) == UPD_R_VOICE && !strcmp(jtext, "why=nohead"),
	      "a refused TARGET 2: no header kept, commit why=nohead");
	allow_voice = 0;
	group_end("11 WRITE VOICE (MAINT)");
}
#endif

int main(int argc, char **argv)
{
	FILE *f;

	chip = calloc(1, FLASH_SIZE);
	ref = calloc(1, FLASH_SIZE);
	if (!chip || !ref)
		return 2;
	if (argc > 1 && (f = fopen(argv[1], "rb")) != 0) {
		stock_prog = malloc(SLOT_SIZE);
		if (!stock_prog || fseek(f, (long)SLOT_STOCK, SEEK_SET) ||
		    fread(stock_prog, 1, SLOT_SIZE, f) != SLOT_SIZE)
			return 2;
#if MAINT
		voice_gold = malloc(FLASH_VOICE_SIZE);
		if (!voice_gold || fseek(f, (long)FLASH_VOICE_START, SEEK_SET) ||
		    fread(voice_gold, 1, FLASH_VOICE_SIZE, f) != FLASH_VOICE_SIZE)
			return 2;
#endif
		fclose(f);
	}
	printf("host_slot (BT=%d, MAINT=%d):\n", BT, MAINT);
	test_boot();
	test_switch();
	test_notes();
	test_key();
	test_confirm();
	test_cmd();
	test_hand();
	test_jobs();
#if MAINT
	test_maint();
	test_voice();
#endif
	printf("host_slot: %d of %d checks failed (%d XFAIL: firmware faults reported, not counted)\n",
	       failures, checks, xfails);
	return failures ? 1 : 0;
}
