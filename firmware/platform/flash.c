/*
 * flash.c: the firmware's own access to the SPI flash through the stage 1
 * page API (stage1.h), outside update mode. Readers: the asset reader
 * (file table, animations, font; app/assets.c, app/media.c) and the
 * settings store (app/store.c, app/settings.c). This is the only flash
 * code module that erases or writes (check.py: the stage 1 erase and
 * write routines are referenced only by the updater's RAM code and by the
 * two RAM wrappers here).
 *
 * Why the stage 1 API: the flash window at 0x200000 shows only the
 * running program slot (XIP window register 0x440008), so the resources
 * at other flash offsets cannot be read through it.
 *
 * Interrupts: every stage 1 flash routine pauses XIP while it runs
 * (hw_spi_enter_cmd_mode 0x802AEC), and the IRQ entry, the ISRs and the
 * log all live in the flash window. So around every stage 1 call the IRQs
 * are off at the CPU (CPSR I) and at the controller (0x401000 = 0): the
 * error path of the stage 1 routines reaches boot_error_print 0x802854 ->
 * boot_print, which clears CPSR I in SVC mode (0x800C58), and the
 * controller mask keeps every line out even then. CPSR I is set again
 * before the mask is restored. Nothing is logged inside; each section is
 * one stage 1 call (a 1 KiB read, one 4 KiB erase, one 256 byte page
 * write), the watchdog is fed between them, and the time with IRQs off is
 * measured with timer A (flash_get_stats, heartbeat). Timer A keeps
 * counting, so the uptime stays exact (reads < 2 s apart); a missed tick
 * IRQ only delays software timers.
 *
 * Erase and write: only inside [FLASH_STORE_START, + FLASH_STORE_SIZE)
 * (the settings store: flash_store_erase, flash_store_write) and, in
 * Bluetooth stage 2, inside [FLASH_KEYS_START, + FLASH_KEYS_SIZE) (the key
 * region: flash_keys_erase, flash_program_bytes), checked before every
 * stage 1 call, whatever the caller asks; each pair of functions accepts
 * only its own region. Plan 11 (README "Bluetooth update") adds three:
 * the trial record sector (flash_trial_erase, flash_trial_program), the
 * inactive slot of ours (flash_slot_erase, flash_slot_write: 4 KiB
 * erases and page writes in the other of SLOT_A and SLOT_B, set once at
 * boot, never the running slot, the stock program or a BOARD copy) and
 * the file table sector (flash_table_rewrite: only a table it built
 * itself from the one it just read, through slottab.c). Plan 14, MAINT
 * builds only (the maintenance helper): one more region, set once at boot
 * (flash_maint_set: slot A while the helper runs from the stock slot, the
 * stock slot while it runs from slot A or B; flash_maint_erase,
 * flash_maint_write), the table operations RELOCATE and BACK, and reads
 * of the asset regions refused (flash_asset_range), except whole reads
 * inside the VOICE region, which the helper alone may rewrite (plan 15:
 * flash_voice_erase, flash_voice_write; their verify, the update link's
 * blank check and CRC and the VOICE check read it back). The erase
 * path of stage 1 calls PROG 0x209E18 through the thunk literal 0x8011C4
 * (stage1.h), which upd_init points at upd_s1_no_audio in RAM; the
 * literal is checked before every erase, as the updater does. The stage 1
 * erase and program routines stop waiting for the flash after 100,000
 * status reads (hw_flash_wait_ready 0x80057A) and may return while the
 * chip is still busy; returning to the flash window then would execute
 * garbage. So the two calls run from RAM wrappers (section .flashram,
 * copied by platform_early_init, checked by check.py like .ramcode) that
 * retry like the updater does (the chip ignores commands while busy; the
 * retry's own wait covers the rest) and return only after a success or
 * the last try. Every erase is read back blank and every page read back
 * and compared. Failures are counted and posted as EV_FLASH; the handler
 * logs them afterwards in main context.
 */
#include "platform.h"
#include "stage1.h"

#ifndef BT
#define BT 0
#endif

#ifndef FLASH_HOST
#define FLASH_RAM __attribute__((section(".flashram"), noinline, long_call))
#else
#define FLASH_RAM
#endif

#define ERASE_TRIES  8U		/* 8 x up to 100,000 status reads */
#define WRITE_TRIES  3U

static uint32_t bounce[FLASH_READ_CHUNK / 4];	/* 4 byte aligned for stage 1 */
static uint32_t wpage[FLASH_PAGE / 4];
static uint32_t vpage[FLASH_PAGE / 4];
static struct flash_stats st;
static uint32_t guard_running, guard_inactive, guard_set;	/* plan 11, flash_slots_set */
#if MAINT
static uint32_t maint_region, maint_set, maint_running;	/* plan 14, flash_maint_set */
#endif

uint32_t flash_ram_erase(uint32_t sector) FLASH_RAM;
uint32_t flash_ram_program(uint32_t page, const void *buf) FLASH_RAM;

/* ---- RAM: the stage 1 erase and program calls -------------------------------- */

/* Returns the number of tries used (1 = first try), 0 if all failed. */
FLASH_RAM uint32_t flash_ram_erase(uint32_t sector)
{
	uint32_t i;

	for (i = 0; i < ERASE_TRIES; i++)
		if (s1_hw_flash_erase_4k(sector))
			return i + 1;
	return 0;
}

FLASH_RAM uint32_t flash_ram_program(uint32_t page, const void *buf)
{
	uint32_t i;

	for (i = 0; i < WRITE_TRIES; i++)
		if (s1_hw_flash_write_pages(page, buf, 1))
			return i + 1;
	return 0;
}

/* ---- interrupts off around one stage 1 call ----------------------------------- */

struct irq_off {
	uint32_t cpsr, mask;
	uint64_t t0;
};

static void irq_off(struct irq_off *o)
{
	o->cpsr = crit_enter();
	o->mask = REG32(R_IRQ_MASK);
	REG32(R_IRQ_MASK) = 0;
	o->t0 = uptime_us();
}

static void irq_on(struct irq_off *o, uint32_t op)
{
	uint32_t us = (uint32_t)(uptime_us() - o->t0);

	(void)crit_enter();		/* stage 1 may have cleared CPSR I */
	REG32(R_IRQ_MASK) = o->mask;
	crit_exit(o->cpsr);
	if (us > st.max_off_us[op])
		st.max_off_us[op] = us;
	st.calls[op]++;
}

static void report(uint32_t op, enum flash_err err, uint32_t addr)
{
	if (err == FLASH_E_BOUNDS || err == FLASH_E_ALIGN || err == FLASH_E_PATCH ||
	    err == FLASH_E_TABLE)
		st.refused++;
	else
		st.errors++;
	st.last_op = op;
	st.last_err = err;
	st.last_addr = addr;
	ev_post(EV_FLASH, (uint16_t)(op | err << 8), addr);
}

/* ---- reads ------------------------------------------------------------------------ */

/* Plan 14: the asset regions of the golden table (GIF, FONT, VOICE up to
 * the stock slot; MOVIE up to our trial sector; PIC, ALARM, DIVM): the
 * helper never reads them, so it can rewrite them later while it runs */
static const uint32_t assets[3][2] = {
	{ 0x0000E000U, SLOT_STOCK }, { 0x00AC0000U, FLASH_TRIAL_START }, { 0x00C20000U, FLASH_SIZE },
};

uint32_t flash_asset_range(uint32_t addr, uint32_t len)
{
	uint32_t k;

	for (k = 0; k < 3; k++)
		if (addr < assets[k][1] && (len > assets[k][0] || addr > assets[k][0] - len))
			return 1;
	return 0;
}

/* Plan 15: the VOICE file of the golden table, inside the first asset
 * range (so the read exception below opens nothing else) and below the
 * stock slot, sector aligned */
_Static_assert(FLASH_VOICE_START == 0x0012A000U && FLASH_VOICE_SIZE == 0x1658U * 1024U &&
	       FLASH_VOICE_START + FLASH_VOICE_SIZE == SLOT_STOCK && FLASH_VOICE_START >= 0x0000E000U &&
	       !((FLASH_VOICE_START | FLASH_VOICE_SIZE) & (FLASH_SECTOR - 1)),
	       "VOICE is not the golden entry ending at the stock slot");

uint32_t flash_voice_range_ok(uint32_t addr, uint32_t len)
{
	return addr >= FLASH_VOICE_START && len <= FLASH_VOICE_SIZE &&
	       addr - FLASH_VOICE_START <= FLASH_VOICE_SIZE - len;
}

uint32_t flash_read(uint32_t addr, void *dst, uint32_t len)
{
	uint8_t *d = dst;
	const uint8_t *b = (const uint8_t *)bounce;
	struct irq_off o;
	uint32_t a, skip, n, ok, i;

	if (addr >= FLASH_SIZE || len > FLASH_SIZE - addr ||
	    (MAINT && len && flash_asset_range(addr, len) && !flash_voice_range_ok(addr, len))) {
		report(FLASH_OP_READ, FLASH_E_BOUNDS, addr);
		return 0;
	}
	while (len) {
		a = addr & ~(FLASH_PAGE - 1);
		skip = addr - a;
		n = (skip + len + FLASH_PAGE - 1) & ~(FLASH_PAGE - 1);
		if (n > FLASH_READ_CHUNK)
			n = FLASH_READ_CHUNK;
		irq_off(&o);
		ok = s1_hw_flash_read_pages(a >> 8, bounce, n >> 8);
		irq_on(&o, FLASH_OP_READ);
		if (!ok) {
			report(FLASH_OP_READ, FLASH_E_STAGE1, a);
			return 0;
		}
		n -= skip;
		if (n > len)
			n = len;
		for (i = 0; i < n; i++)
			d[i] = b[skip + i];
		st.bytes_read += n;
		d += n;
		addr += n;
		len -= n;
		wdt_feed();
	}
	return 1;
}

/* ---- the settings store region ------------------------------------------------------ */

uint32_t flash_store_range_ok(uint32_t addr, uint32_t len)
{
	return addr >= FLASH_STORE_START && len <= FLASH_STORE_SIZE &&
	       addr - FLASH_STORE_START <= FLASH_STORE_SIZE - len;
}

static uint32_t patch_ok(void)
{
	return REG32(upd_thunk_patch.addr) == upd_thunk_patch.new;
}

/* One 4 KiB sector, range and alignment already checked: the patch
 * check, the erase, then read back blank. */
static enum flash_err erase_sector(uint32_t addr)
{
	struct irq_off o;
	uint32_t tries, a, i;

	if (!patch_ok()) {
		report(FLASH_OP_ERASE, FLASH_E_PATCH, addr);
		return FLASH_E_PATCH;
	}
	irq_off(&o);
	tries = flash_ram_erase(addr >> 12);
	irq_on(&o, FLASH_OP_ERASE);
	wdt_feed();
	if (tries > 1)
		st.retries += tries - 1;
	if (!tries) {
		report(FLASH_OP_ERASE, FLASH_E_STAGE1, addr);
		return FLASH_E_STAGE1;
	}
	for (a = addr; a < addr + FLASH_SECTOR; a += FLASH_PAGE) {
		if (!flash_read(a, vpage, FLASH_PAGE))
			return FLASH_E_STAGE1;
		for (i = 0; i < FLASH_PAGE / 4; i++)
			if (vpage[i] != 0xFFFFFFFFU) {
				report(FLASH_OP_ERASE, FLASH_E_VERIFY, addr);
				return FLASH_E_VERIFY;
			}
	}
	return FLASH_OK;
}

/* One page from wpage, range and alignment already checked: program,
 * then read back and compare bytes from..to-1 (the whole page for the
 * store; only the new bytes for flash_program_bytes). */
static enum flash_err program_page(uint32_t addr, uint32_t from, uint32_t to)
{
	const uint8_t *w = (const uint8_t *)wpage, *v = (const uint8_t *)vpage;
	struct irq_off o;
	uint32_t tries, i;

	irq_off(&o);
	tries = flash_ram_program(addr >> 8, wpage);
	irq_on(&o, FLASH_OP_WRITE);
	wdt_feed();
	if (tries > 1)
		st.retries += tries - 1;
	if (!tries) {
		report(FLASH_OP_WRITE, FLASH_E_STAGE1, addr);
		return FLASH_E_STAGE1;
	}
	if (!flash_read(addr, vpage, FLASH_PAGE))
		return FLASH_E_STAGE1;
	for (i = from; i < to; i++)
		if (v[i] != w[i]) {
			report(FLASH_OP_WRITE, FLASH_E_VERIFY, addr + i);
			return FLASH_E_VERIFY;
		}
	return FLASH_OK;
}

enum flash_err flash_store_erase(uint32_t addr)
{
	if (!flash_store_range_ok(addr, FLASH_SECTOR)) {
		report(FLASH_OP_ERASE, FLASH_E_BOUNDS, addr);
		return FLASH_E_BOUNDS;
	}
	if (addr & (FLASH_SECTOR - 1)) {
		report(FLASH_OP_ERASE, FLASH_E_ALIGN, addr);
		return FLASH_E_ALIGN;
	}
	return erase_sector(addr);
}

enum flash_err flash_store_write(uint32_t addr, const void *page)
{
	const uint8_t *s = page;
	uint8_t *w = (uint8_t *)wpage;
	uint32_t i;

	if (!flash_store_range_ok(addr, FLASH_PAGE)) {
		report(FLASH_OP_WRITE, FLASH_E_BOUNDS, addr);
		return FLASH_E_BOUNDS;
	}
	if (addr & (FLASH_PAGE - 1)) {
		report(FLASH_OP_WRITE, FLASH_E_ALIGN, addr);
		return FLASH_E_ALIGN;
	}
	for (i = 0; i < FLASH_PAGE; i++)
		w[i] = s[i];
	return program_page(addr, 0, FLASH_PAGE);
}

/* ---- the key region (Bluetooth stage 2) --------------------------------------------------- */

uint32_t flash_keys_range_ok(uint32_t addr, uint32_t len)
{
	return addr >= FLASH_KEYS_START && len <= FLASH_KEYS_SIZE &&
	       addr - FLASH_KEYS_START <= FLASH_KEYS_SIZE - len;
}

enum flash_err flash_keys_erase(uint32_t addr)
{
	if (!flash_keys_range_ok(addr, FLASH_SECTOR)) {
		report(FLASH_OP_ERASE, FLASH_E_BOUNDS, addr);
		return FLASH_E_BOUNDS;
	}
	if (addr & (FLASH_SECTOR - 1)) {
		report(FLASH_OP_ERASE, FLASH_E_ALIGN, addr);
		return FLASH_E_ALIGN;
	}
	return erase_sector(addr);
}

/* Any length at any offset, one page program per 256 byte page touched:
 * the page buffer is 0xFF (programming a 1 leaves a bit as it is) with
 * the new bytes at their offsets; only those bytes are compared after.
 * Programming can only clear bits, so a byte that needs a 1 where the
 * flash holds a 0 fails the read back (FLASH_E_VERIFY); the key store
 * (btstack_tlv_flash_bank.c) writes only to erased bytes, or zeros over
 * a tag to delete it. */
static enum flash_err program_bytes(uint32_t addr, const uint8_t *s, uint32_t len)
{
	uint8_t *w = (uint8_t *)wpage;
	uint32_t page, off, n, i;
	enum flash_err e;

	while (len) {
		page = addr & ~(FLASH_PAGE - 1);
		off = addr - page;
		n = FLASH_PAGE - off < len ? FLASH_PAGE - off : len;
		for (i = 0; i < FLASH_PAGE; i++)
			w[i] = 0xFF;
		for (i = 0; i < n; i++)
			w[off + i] = s[i];
		e = program_page(page, off, off + n);
		if (e != FLASH_OK)
			return e;
		s += n;
		addr += n;
		len -= n;
	}
	return FLASH_OK;
}

enum flash_err flash_program_bytes(uint32_t addr, const void *src, uint32_t len)
{
	if (!flash_keys_range_ok(addr, len)) {
		report(FLASH_OP_WRITE, FLASH_E_BOUNDS, addr);
		return FLASH_E_BOUNDS;
	}
	return program_bytes(addr, src, len);
}

/* ---- plan 11: the trial record, the inactive slot, the file table ------------------------ */

static uint32_t in_range(uint32_t addr, uint32_t len, uint32_t start, uint32_t size)
{
	return start && addr >= start && len <= size && addr - start <= size - len;
}

uint32_t flash_trial_range_ok(uint32_t addr, uint32_t len)
{
	return in_range(addr, len, FLASH_TRIAL_START, FLASH_TRIAL_SIZE);
}

static enum flash_err erase_in(uint32_t ok, uint32_t addr)
{
	if (!ok) {
		report(FLASH_OP_ERASE, FLASH_E_BOUNDS, addr);
		return FLASH_E_BOUNDS;
	}
	if (addr & (FLASH_SECTOR - 1)) {
		report(FLASH_OP_ERASE, FLASH_E_ALIGN, addr);
		return FLASH_E_ALIGN;
	}
	return erase_sector(addr);
}

enum flash_err flash_trial_erase(void)
{
	return erase_sector(FLASH_TRIAL_START);
}

enum flash_err flash_trial_program(uint32_t off, const void *src, uint32_t len)
{
	if (!flash_trial_range_ok(FLASH_TRIAL_START + off, len) || off >= FLASH_TRIAL_SIZE) {
		report(FLASH_OP_WRITE, FLASH_E_BOUNDS, FLASH_TRIAL_START + off);
		return FLASH_E_BOUNDS;
	}
	return program_bytes(FLASH_TRIAL_START + off, src, len);
}

/* the BOARD copies and the stock slot of the golden table lie outside both */
_Static_assert(SLOT_A + SLOT_SIZE <= SLOT_BOAR1 && SLOT_BOAR1 + FLASH_SECTOR <= SLOT_B &&
	       SLOT_BOARD + FLASH_SECTOR <= SLOT_A && SLOT_STOCK + SLOT_SIZE <= SLOT_BOARD &&
	       SLOT_B + SLOT_SIZE <= FLASH_STORE_START, "slots overlap");

uint32_t flash_slots_set(uint32_t running, uint32_t stock)
{
	uint32_t other = running == SLOT_A ? SLOT_B : running == SLOT_B ? SLOT_A : 0;

	if (guard_set)
		return guard_inactive;
	guard_set = 1;
	if (other && stock && (stock - other < SLOT_SIZE || other - stock < SLOT_SIZE))
		other = 0;		/* the stock program was installed into it */
	guard_running = other ? running : 0;
	guard_inactive = other;
	return other;
}

uint32_t flash_slot_inactive(void)
{
	return guard_inactive;
}

uint32_t flash_slot_range_ok(uint32_t addr, uint32_t len)
{
	return in_range(addr, len, guard_inactive, SLOT_SIZE);
}

enum flash_err flash_slot_erase(uint32_t addr)
{
	return erase_in(flash_slot_range_ok(addr, FLASH_SECTOR), addr);
}

enum flash_err flash_slot_write(uint32_t addr, const void *page)
{
	const uint8_t *s = page;
	uint8_t *w = (uint8_t *)wpage;
	uint32_t i;

	if (!flash_slot_range_ok(addr, FLASH_PAGE)) {
		report(FLASH_OP_WRITE, FLASH_E_BOUNDS, addr);
		return FLASH_E_BOUNDS;
	}
	if (addr & (FLASH_PAGE - 1)) {
		report(FLASH_OP_WRITE, FLASH_E_ALIGN, addr);
		return FLASH_E_ALIGN;
	}
	for (i = 0; i < FLASH_PAGE; i++)
		w[i] = s[i];
	return program_page(addr, 0, FLASH_PAGE);
}

/* ---- plan 14: the maintenance helper's region ----------------------------------------- */

#if MAINT
uint32_t flash_maint_set(uint32_t running)
{
	if (maint_set)
		return maint_region;
	maint_set = 1;
	maint_running = running == SLOT_STOCK || running == SLOT_A || running == SLOT_B ? running : 0;
	maint_region = running == SLOT_STOCK ? SLOT_A : maint_running ? SLOT_STOCK : 0;
	return maint_region;
}

uint32_t flash_maint_region(void)
{
	return maint_region;
}

uint32_t flash_maint_range_ok(uint32_t addr, uint32_t len)
{
	return in_range(addr, len, maint_region, SLOT_SIZE);
}

enum flash_err flash_maint_erase(uint32_t addr)
{
	return erase_in(flash_maint_range_ok(addr, FLASH_SECTOR), addr);
}

enum flash_err flash_maint_write(uint32_t addr, const void *page)
{
	const uint8_t *s = page;
	uint8_t *w = (uint8_t *)wpage;
	uint32_t i;

	if (!flash_maint_range_ok(addr, FLASH_PAGE)) {
		report(FLASH_OP_WRITE, FLASH_E_BOUNDS, addr);
		return FLASH_E_BOUNDS;
	}
	if (addr & (FLASH_PAGE - 1)) {
		report(FLASH_OP_WRITE, FLASH_E_ALIGN, addr);
		return FLASH_E_ALIGN;
	}
	for (i = 0; i < FLASH_PAGE; i++)
		w[i] = s[i];
	return program_page(addr, 0, FLASH_PAGE);
}

/* the helper's region never holds the slot that runs, a BOARD copy or slot B */
_Static_assert(SLOT_STOCK + SLOT_SIZE <= SLOT_BOARD && SLOT_BOARD + FLASH_SECTOR <= SLOT_A,
	       "the stock slot and slot A overlap");

/* ---- plan 15: the VOICE region, the helper only ------------------------------------------ */

enum flash_err flash_voice_erase(uint32_t addr)
{
	return erase_in(flash_voice_range_ok(addr, FLASH_SECTOR), addr);
}

enum flash_err flash_voice_write(uint32_t addr, const void *page)
{
	const uint8_t *s = page;
	uint8_t *w = (uint8_t *)wpage;
	uint32_t i;

	if (!flash_voice_range_ok(addr, FLASH_PAGE)) {
		report(FLASH_OP_WRITE, FLASH_E_BOUNDS, addr);
		return FLASH_E_BOUNDS;
	}
	if (addr & (FLASH_PAGE - 1)) {
		report(FLASH_OP_WRITE, FLASH_E_ALIGN, addr);
		return FLASH_E_ALIGN;
	}
	for (i = 0; i < FLASH_PAGE; i++)
		w[i] = s[i];
	return program_page(addr, 0, FLASH_PAGE);
}
#endif

/* The entries 0..5 (BIOS1, GIF, FONT, VOICE, the stock PROG1, BOAR1), 7
 * (BOARD) and 10..13 (MOVIE, PIC, ALARM, DIVM) of the layout slottab.c
 * accepts: no table operation may change a byte of them */
static uint32_t stock_kept(const uint8_t *old, const uint8_t *new)
{
	static const uint16_t keep[3][2] = {
		{ 4, 4 + 32 * 6 }, { 4 + 32 * 7, 4 + 32 * 8 }, { 4 + 32 * 10, 4 + 32 * 14 },
	};
	uint32_t i, k;

	for (k = 0; k < 3; k++)
		for (i = keep[k][0]; i < keep[k][1]; i++)
			if (old[i] != new[i])
				return 0;
	return 1;
}

/* Plan 14: the bytes RELOCATE and BACK may change: the names of entries 4
 * to 7; BACK also the count, LEAVE's size and used bytes and everything
 * from entry 14 on. Every other byte stays (also PFILE's and LEAVE's
 * other bytes, unlike stock_kept) */
static uint32_t maint_kept(uint32_t op, const uint8_t *old, const uint8_t *new)
{
	uint32_t i, e, f;

	for (i = 0; i < FLASH_TABLE_BYTES; i++) {
		if (old[i] == new[i])
			continue;
		e = i < 4 ? 0xFF : (i - 4) / 32;	/* the entry and the byte in it */
		f = i < 4 ? 0xFF : (i - 4) % 32;
		if (e >= 4 && e <= 7 && f >= 2 && f < 8)
			continue;		/* a name */
		if (op == SLOT_TAB_BACK && (i == 0 || e >= 14 ||
					    (e == 9 && ((f >= 8 && f < 12) || (f >= 16 && f < 20)))))
			continue;		/* count, entry 14, LEAVE's size and used bytes */
		return 0;
	}
	return 1;
}

static enum flash_err table_refused(uint32_t *why, uint32_t r)
{
	*why = r;
	report(FLASH_OP_WRITE, FLASH_E_TABLE, FLASH_TABLE);
	return FLASH_E_TABLE;
}

/* Every check of flash_table_rewrite, no write: the table read into
 * work, the new one built after it (2 * FLASH_TABLE_BYTES) */
enum flash_err flash_table_check(uint32_t op, uint8_t *work, uint32_t *why)
{
	uint8_t *old = work, *new = work + FLASH_TABLE_BYTES;
	const uint8_t *v = (const uint8_t *)vpage;
	uint32_t a, i, r;

	*why = SLOT_TAB_OK;
	if (!flash_read(FLASH_TABLE, old, FLASH_TABLE_BYTES))
		return FLASH_E_STAGE1;
	/* the rest of the sector is blank (it is in the golden dump and after
	 * every vendor swap): the 2 pages written are then the whole sector */
	for (a = FLASH_TABLE + FLASH_TABLE_BYTES; a < FLASH_TABLE + FLASH_SECTOR; a += FLASH_PAGE) {
		if (!flash_read(a, vpage, FLASH_PAGE))
			return FLASH_E_STAGE1;
		for (i = 0; i < FLASH_PAGE; i++)
			if (v[i] != 0xFF)
				return table_refused(why, SLOT_TAB_E_SECTOR);
	}
#if MAINT
	r = op == SLOT_TAB_RELOCATE ? maint_running : guard_running;
	if (op == SLOT_TAB_RELOCATE && maint_region != SLOT_A)
		r = 0;			/* not running the stock slot, or after a table write */
#else
	if (op == SLOT_TAB_RELOCATE || op == SLOT_TAB_BACK)
		return table_refused(why, SLOT_TAB_E_OP);	/* the helper's only */
	r = guard_running;
#endif
	r = slot_table_build(op, r, old, new);
	if (r != SLOT_TAB_OK)
		return table_refused(why, r);
	if (op == SLOT_TAB_RELOCATE || op == SLOT_TAB_BACK ? !maint_kept(op, old, new) :
	    !stock_kept(old, new))
		return table_refused(why, SLOT_TAB_E_STOCK);
	return FLASH_OK;
}

enum flash_err flash_table_rewrite(uint32_t op, uint8_t *work, uint32_t *why)
{
	uint8_t *old = work, *new = work + FLASH_TABLE_BYTES, *w = (uint8_t *)wpage;
	uint32_t i, k, try;
	enum flash_err e = flash_table_check(op, work, why);

	if (e != FLASH_OK)
		return e;
	for (try = 0; try < 3; try++) {
		e = erase_sector(FLASH_TABLE);
		for (k = 0; e == FLASH_OK && k < FLASH_TABLE_BYTES; k += FLASH_PAGE) {
			for (i = 0; i < FLASH_PAGE; i++)
				w[i] = new[k + i];
			e = program_page(FLASH_TABLE + k, 0, FLASH_PAGE);
		}
		if (e == FLASH_OK) {
			/* the table now boots the other slot: no slot or table
			 * change until the reboot (the inactive slot is the next
			 * boot's program now) */
			if (op != SLOT_TAB_SETUP)
				guard_running = guard_inactive = 0;
#if MAINT
			if (op != SLOT_TAB_SETUP)
				maint_region = maint_running = 0;
#endif
			return FLASH_OK;
		}
	}
	/* three tries failed: the table read at the start, once (no worse
	 * than a blank or half written sector) */
	if (erase_sector(FLASH_TABLE) == FLASH_OK)
		for (k = 0; k < FLASH_TABLE_BYTES; k += FLASH_PAGE) {
			for (i = 0; i < FLASH_PAGE; i++)
				w[i] = old[k + i];
			if (program_page(FLASH_TABLE + k, 0, FLASH_PAGE) != FLASH_OK)
				break;
		}
	return e;
}

/* ---- reporting ------------------------------------------------------------------------- */

void flash_get_stats(struct flash_stats *s)
{
	*s = st;
}

const char *flash_err_name(uint32_t err)
{
	static const char *const names[] = {
		"ok", "bounds", "align", "patch", "stage1", "verify", "table",
	};

	return err < sizeof(names) / sizeof(names[0]) ? names[err] : "?";
}

static void on_flash_error(const struct event *e)
{
	static const char *const ops[FLASH_OPS] = { "read", "erase", "write" };
	uint32_t op = e->aux & 0xFF;

	log_printf("flash: %s at %08lx failed: %s (refused %lu, errors %lu)",
		   op < FLASH_OPS ? ops[op] : "?", (unsigned long)e->arg,
		   flash_err_name(e->aux >> 8), (unsigned long)st.refused,
		   (unsigned long)st.errors);
}

void flash_init(void)
{
	ev_register(EV_FLASH, on_flash_error);
#if BT
	log_printf("flash: reads anywhere through stage 1 (IRQs off per %u byte chunk); "
		   "erase/write only %08lx..%08lx (settings store) and %08lx..%08lx (Bluetooth "
		   "keys), erase path patch %s", FLASH_READ_CHUNK, (unsigned long)FLASH_STORE_START,
		   (unsigned long)(FLASH_STORE_START + FLASH_STORE_SIZE - 1),
		   (unsigned long)FLASH_KEYS_START,
		   (unsigned long)(FLASH_KEYS_START + FLASH_KEYS_SIZE - 1),
		   patch_ok() ? "in place" : "MISSING: erases will be refused");
#else
	log_printf("flash: reads anywhere through stage 1 (IRQs off per %u byte chunk); "
		   "erase/write only %08lx..%08lx (settings store), erase path patch %s",
		   FLASH_READ_CHUNK, (unsigned long)FLASH_STORE_START,
		   (unsigned long)(FLASH_STORE_START + FLASH_STORE_SIZE - 1),
		   patch_ok() ? "in place" : "MISSING: erases will be refused");
#endif
}
