/*
 * slot.c: our two program slots at run time (plan 11,
 * analysis/bt/11-bt-update-plan.md sections 3.1 and 3.3, README "Bluetooth
 * update"): which slot runs, the trial boot of a new build and its
 * automatic revert, the ways back by hand, and the SLOT host commands.
 * The pure parts (file table operations, trial record) are in
 * platform/slottab.c; every flash write goes through platform/flash.c.
 *
 * Boot (slot_boot, right after flash_init): the XIP window (updater.c)
 * and the file table's PROG must agree and be SLOT_A or SLOT_B; only then
 * flash.c gets the inactive slot (the other one, not
 * the stock program, which is found by its "PROGV1.0.0.8" header). Then
 * the trial record: an open trial of a slot that does not run is closed
 * (power loss between the record and the table swap, a revert, a table
 * swap that failed after the record); an open trial of the running slot counts this boot, or after
 * SLOT_TRIAL_BOOTS boots without confirmation swaps back and reboots.
 *
 * Confirmation (slot_start, a timer): from SLOT_CONFIRM_MS of uptime on,
 * once the self tests passed and, in a BT=1 build with the setting bt on,
 * the Bluetooth host works (also while music plays).
 *
 * Ways back by hand (D4): plus held at power on for SLOT_KEY_MS (checked
 * after audio_boot: the "up" beep, then the swap and a reboot; the "error"
 * beep if the other slot cannot be started), and "@@TBX SLOT SWAP" (also
 * during a trial). Both swap only to a slot that starts with our image
 * header and has no change note (a Bluetooth link that changed it without
 * a switch since the last trial started), and the automatic revert too.
 * A swap by hand starts a trial of the other slot (record magic TBXM), so
 * a build that never confirms is reverted as after a SWITCH; on the first
 * boot of that trial plus is ignored (still held from the swap). The
 * automatic revert only swaps the table: the next boot closes the record.
 *
 * Plan 14 (analysis/bt/14-unit2-plan.md 4.2, README "Maintenance helper"):
 * the update link's LAYOUT and SETUP (every build) and the helper's
 * TARGET 1, STOCK, RELOCATE and BACK (MAINT builds; the normal build
 * answers UPD_R_MAINT), slot_job below. A slot is read 4 KiB per main
 * loop pass (scan_step), RELOCATE copies one 4 KiB sector per pass
 * (copy_sector), so BTstack and the controller run between them. Each table
 * change is one table_op (flash.c's dry run, write, read back, the old
 * table back on failure).
 *
 * Plan 15 (analysis/app/15-alarm-sounds-plan.md 3.6, WRITE VOICE; the
 * helper only, else UPD_R_MAINT): upds_hal_voice checks the header TARGET
 * 2 carries (the table's VOICE entry is the golden one, then voicefmt.c's
 * index and sound list rules with its used bytes) before updstep.c lets
 * ERASE, WRITE and CRC at the VOICE region, and keeps it in RAM; the
 * VOICE job (arg 0) reads the region's header back, checks it the same
 * way and sums its data 4 KiB per pass (voice_sum32) against the stored
 * sum32; VOICE arg 1, the commit, sums the data against the held header
 * and only then programs the header (commit_head; the host never writes
 * it: updstep.c refuses every WRITE below it).
 *
 * Host commands (commands.c):
 *   @@TBX SLOT        "@@SLOT running=<A|B|?> off=<hex> other=<hex|00000000>
 *                     progb=<yes|no> trial=<none|<n>/3|confirmed|closed|
 *                     damaged> gen=<n> build=<id> by=<hand|update|none>"
 *                     (by: the trial record from a swap by hand or a SWITCH)
 *   @@TBX SLOT SWAP   "@@SLOT swap ok" and a reboot, or "@@SLOT swap err=<why>"
 *   @@TBX SLOT SETUP  the first table change (PROGB, LEAVE shortened):
 *                     "@@SLOT setup ok" or "@@SLOT setup err=<why>"
 */
#include "app.h"
#include "drivers.h"
#include "audio.h"
#include "updproto.h"
#if BT
#include "bt_host.h"
#endif

#define UL(x) ((unsigned long)(x))
#define SLOT_CONFIRM_MS   60000U	/* plan 11 3.3 */
#define CONFIRM_POLL_US   5000000U
#define SLOT_KEY_MS       3000U		/* plus held this long at power on (D4) */
#define KEY_POLL_MS       50U
#define BEEP_WAIT_MS      2000U
#define BEEP_UP           5U		/* audio_beeps: "up" */
#define BEEP_ERROR        7U		/* "error" */

_Static_assert(SLOT_A == UPD_SLOT_A && SLOT_B == UPD_SLOT_B && SLOT_SIZE == UPD_SLOT_SIZE &&
	       SLOT_STOCK == UPD_SLOT_STOCK, "slot constants of slottab.c and updproto.h differ");
_Static_assert(FLASH_VOICE_START == UPD_VOICE_START && FLASH_VOICE_SIZE == UPD_VOICE_SIZE &&
	       VOICE_DATA == UPD_VOICE_HEAD, "VOICE constants of platform.h, app.h and updproto.h differ");

static struct {
	uint32_t running;		/* the XIP window (upd_running_slot) */
	uint32_t xip;			/* the XIP window as read (upd_xip_slot), any slot */
	uint32_t table;			/* the table's PROG */
	uint32_t other;			/* the inactive slot of flash.c, 0: none */
	uint32_t progb;			/* the table has PROGB */
	uint32_t stock;			/* offset of the stock program, 0: not found */
	uint32_t tests_ok;
	int timer;			/* confirmation timer id + 1 */
	struct slot_trial trial;
} sl;

static char slot_letter(uint32_t a)
{
	return a == SLOT_A ? 'A' : a == SLOT_B ? 'B' : '?';
}

static uint32_t read_trial(void)
{
	uint8_t rec[SLOT_TRIAL_BYTES];

	if (!flash_read(FLASH_TRIAL_START, rec, sizeof(rec)))
		return 0;
	slot_trial_parse(rec, &sl.trial);
	return 1;
}

/* the table: PROG, PROGB, the stock program (the entry whose program
 * starts with SLOT_STOCK_ID: PROG1, or another name after a vendor
 * update). raw: FLASH_TABLE_BYTES. 1 read. */
static uint32_t read_table(uint8_t *raw)
{
	static const char *const names[] = { "PROG1", "PROG", "PROGB" };
	char id[sizeof(SLOT_STOCK_ID) - 1];
	uint32_t i, k, a;

	if (!flash_read(FLASH_TABLE, raw, FLASH_TABLE_BYTES))
		return 0;
	sl.table = slot_table_find(raw, "PROG");
	sl.progb = slot_table_find(raw, "PROGB") != 0;
	sl.stock = 0;
	for (i = 0; i < 3 && !sl.stock; i++) {
		a = slot_table_find(raw, names[i]);
		if (!a || !flash_read(a, id, sizeof(id)))
			continue;
		for (k = 0; k < sizeof(id) && id[k] == SLOT_STOCK_ID[k]; k++)
			;
		if (k == sizeof(id))
			sl.stock = a;
	}
	return 1;
}

/* The other slot may be started: it is set, starts with our header and
 * has no change note. NULL or the reason. */
static const char *other_ok(void)
{
	uint8_t b[SLOT_NOTES * 4];
	uint32_t k;

	if (!sl.other)
		return "noslot";
	if (!flash_read(sl.other, b, SLOT_HEADER_LEN))
		return "flash";
	for (k = 0; k < SLOT_HEADER_LEN && b[k] == (uint8_t)SLOT_HEADER[k]; k++)
		;
	if (k < SLOT_HEADER_LEN)
		return "image";
	if (!flash_read(FLASH_TRIAL_START + SLOT_NOTES_AT, b, sizeof(b)))
		return "flash";
	return slot_notes_has(b, sl.other) ? "noted" : 0;
}

/* NULL for FLASH_OK, else "table:<slottab reason or flash error>" */
static const char *table_why(enum flash_err e, uint32_t r)
{
	static char why[24];

	if (e == FLASH_OK)
		return 0;
	fmt_snprintf(why, sizeof(why), "table:%s", e == FLASH_E_TABLE ? slot_tab_err_name(r) :
		     flash_err_name(e));
	return why;
}

/* The table operation op; NULL or the reason ("table:<slottab reason>").
 * work: 2 * FLASH_TABLE_BYTES, NULL: taken from the heap (slot_switch passes
 * the update link's, plan 25 finding 11). The only caller of
 * flash_table_rewrite (check.py): not inlined. */
static __attribute__((noinline)) const char *table_op(uint32_t op, uint8_t *work)
{
	uint8_t *own = 0;
	enum flash_err e;
	uint32_t r = 0;

	if (!work && !(work = own = mem_alloc(2 * FLASH_TABLE_BYTES)))
		return "heap";
	e = flash_table_rewrite(op, work, &r);
	if (e == FLASH_OK && op == SLOT_TAB_SETUP)
		read_table(work);
	if (own)
		mem_free(own);
	return table_why(e, r);
}

/* the generation of a new trial */
static uint32_t next_gen(void)
{
	return sl.trial.state != SLOT_TRIAL_NONE && sl.trial.state != SLOT_TRIAL_DAMAGED ?
	       sl.trial.gen + 1 : 1;
}

/* the automatic revert: swap PROG and PROGB if the other slot may start,
 * no new trial (the next boot closes the record); NULL done (the caller
 * reboots), else the reason */
static const char *swap(const char *why)
{
	const char *r = other_ok();

	if (!r)
		r = table_op(SLOT_TAB_SWAP, 0);
	if (r)
		log_printf("slot: swap to %08lx (%s) not done: %s", UL(sl.other), why, r);
	else
		log_printf("slot: file table swapped (%s): slot %c (%08lx) starts after the reboot",
			   why, slot_letter(sl.other), UL(sl.other));
	return r;
}

/* A swap by hand (plus key, SLOT SWAP): a trial of the other slot, as
 * slot_switch: every check first (the slot may start, the table swap
 * possible), then the sector erased, the TBXM header, the table swap. The
 * erase also takes the change notes, which is safe: other_ok refused a
 * noted target, and the running slot has no note (a slot is noted only
 * while it is the inactive one, and no swap goes to a noted slot). NULL
 * done (the caller reboots), else the reason. Not inlined: check.py looks
 * for its calls. */
static __attribute__((noinline)) const char *swap_by_hand(const char *why)
{
	uint8_t hdr[16];		/* the trial record header */
	const char *r = other_ok();
	uint32_t gen = 0, k = 0;
	enum flash_err e;
	uint8_t *work;

	if (!r) {
		work = mem_alloc(2 * FLASH_TABLE_BYTES);
		if (!work)
			return "heap";
		e = flash_table_check(SLOT_TAB_SWAP, work, &k);
		mem_free(work);
		r = table_why(e, k);
	}
	if (!r) {
		gen = next_gen();
		slot_trial_header(hdr, sl.other, gen, 1);
		if (flash_trial_erase() != FLASH_OK || flash_trial_program(0, hdr, sizeof(hdr)) != FLASH_OK)
			r = "trial";
		read_trial();
	}
	if (!r)
		r = table_op(SLOT_TAB_SWAP, 0);
	if (r)
		log_printf("slot: swap to %08lx (%s) not done: %s", UL(sl.other), why, r);
	else
		log_printf("slot: trial of slot %c (%08lx, generation %lu) by hand, file table swapped "
			   "(%s): it starts after the reboot", slot_letter(sl.other), UL(sl.other),
			   UL(gen), why);
	return r;
}

static void program_trial(uint32_t at, const char *what)
{
	static const uint8_t zero[4];
	enum flash_err e = flash_trial_program(at, zero, at >= SLOT_TRIAL_CONF_AT ? 4 : 1);

	if (e != FLASH_OK)
		log_printf("slot: trial record: %s not written: %s", what, flash_err_name(e));
	read_trial();
}

void slot_boot(void)
{
	uint8_t *raw = mem_alloc(FLASH_TABLE_BYTES);
	uint32_t ok, act;

	sl.running = upd_running_slot();
	if (!raw || !read_table(raw))
		sl.table = 0;
	mem_free(raw);
	/* two independent sources: what stage 1 mapped and the table's PROG */
	ok = sl.running == sl.table && upd_xip_slot() == sl.table &&
	     (sl.running == SLOT_A || sl.running == SLOT_B);
	sl.other = flash_slots_set(ok ? sl.running : 0, sl.stock);
	sl.xip = upd_xip_slot();
#if MAINT
	/* plan 14: the helper's one more write region */
	log_printf("slot: helper: XIP window %08lx, table PROG %08lx: %s", UL(sl.xip), UL(sl.table),
		   flash_maint_set(ok ? sl.running : sl.xip == sl.table && sl.xip == SLOT_STOCK ?
				   SLOT_STOCK : 0) == SLOT_A ? "RELOCATE may copy it to slot A" :
		   flash_maint_region() ? "WRITE STOCK may write the stock slot" :
		   "no RELOCATE, no WRITE STOCK");
#endif
	read_trial();
	log_printf("slot: running slot %c %08lx (table PROG %08lx, XIP %08lx), other slot %08lx "
		   "(%s), PROGB %s, stock program at %08lx; trial record %08lx: %s, slot %08lx, "
		   "generation %lu, boots %lu", slot_letter(sl.running), UL(sl.running),
		   UL(sl.table), UL(upd_xip_slot()), UL(sl.other), sl.other ? "Bluetooth updates go there" :
		   "no Bluetooth update", sl.progb ? "present" : "absent", UL(sl.stock),
		   UL(FLASH_TRIAL_START), slot_trial_name(sl.trial.state), UL(sl.trial.slot),
		   UL(sl.trial.gen), UL(sl.trial.marks));
	act = slot_trial_action(&sl.trial, sl.running);
	if (act == SLOT_ACT_CLOSE) {
		log_printf("slot: the trial of slot %08lx is over: that slot does not run",
			   UL(sl.trial.slot));
		program_trial(SLOT_TRIAL_CLOSE_AT, "close");
	} else if (act == SLOT_ACT_COUNT) {
		program_trial(SLOT_TRIAL_MARK_AT + sl.trial.marks, "boot mark");
		log_printf("slot: trial boot %lu of %u (generation %lu): confirmed after %u s of "
			   "normal running", UL(sl.trial.marks), SLOT_TRIAL_BOOTS, UL(sl.trial.gen),
			   SLOT_CONFIRM_MS / 1000U);
	} else if (act == SLOT_ACT_REVERT) {
		log_printf("slot: %u boots of this build without confirmation: back to the other slot",
			   SLOT_TRIAL_BOOTS);
		if (!swap("trial not confirmed"))
			power_soft_reset();
	}
}

/* Pump the main loop while the beep plays (its blocks come from events) */
static void beep(uint32_t n)
{
	uint32_t t0 = uptime_ms();

	audio_beep(n);
	while (audio_busy() && uptime_ms() - t0 < BEEP_WAIT_MS)
		platform_loop_once();
}

void slot_key_boot(void)
{
	uint32_t mv, t0;
	const char *r;

	if (keys_held_now(&mv) != KEY_CODE_UP)
		return;
	/* still held from the swap by hand that started this build: the keys
	 * driver ignores it until it is released; from the next boot on plus
	 * leads back again */
	if (sl.trial.state == SLOT_TRIAL_OPEN && sl.trial.hand && sl.trial.slot == sl.running &&
	    sl.trial.marks <= 1) {
		log_printf("slot: plus ignored: first boot after a swap by hand");
		return;
	}
	log_printf("slot: plus held at power on (%lu mV): held for %u s, the other slot starts",
		   UL(mv), SLOT_KEY_MS / 1000U);
	t0 = uptime_ms();
	while (uptime_ms() - t0 < SLOT_KEY_MS) {
		delay_ms(KEY_POLL_MS);
		if (keys_held_now(&mv) != KEY_CODE_UP) {
			log_printf("slot: plus released after %lu ms: normal boot", UL(uptime_ms() - t0));
			return;
		}
	}
	r = other_ok();
	beep(r ? BEEP_ERROR : BEEP_UP);
	if (!r && !(r = swap_by_hand("plus key at power on")))
		power_soft_reset();
	log_printf("slot: the other slot cannot start (%s): normal boot", r);
}

static void confirm(int id, void *arg)
{
	(void)id;
	(void)arg;
	/* also while music plays (D7 resumes it at every boot): one page
	 * program, about 0.8 ms with the IRQs masked */
	if (!sl.tests_ok)
		return;
#if BT
	/* the helper starts its radio whatever the setting (plan 14) */
	if ((MAINT || settings_get()->bt) && bt_host_state() != BT_ST_ON)
		return;
#endif
	program_trial(SLOT_TRIAL_CONF_AT, "confirmation");
	if (sl.trial.state != SLOT_TRIAL_CONFIRMED)
		return;
	log_printf("slot: trial of slot %c (generation %lu) confirmed after %lu s",
		   slot_letter(sl.running), UL(sl.trial.gen), UL(uptime_ms() / 1000U));
	timer_stop(sl.timer - 1);
	sl.timer = 0;
}

void slot_start(uint32_t tests_ok)
{
	uint32_t ms = uptime_ms();
	int id;

	sl.tests_ok = tests_ok;
	if (sl.trial.state != SLOT_TRIAL_OPEN || sl.trial.slot != sl.running)
		return;
	id = timer_start(ms < SLOT_CONFIRM_MS ? (SLOT_CONFIRM_MS - ms) * 1000U : 0, CONFIRM_POLL_US,
			 confirm, 0);
	sl.timer = id + 1;
	if (id < 0)
		log_printf("slot: no software timer: this trial is never confirmed");
}

/* ---- Bluetooth update (bt/bt_upd.c) -------------------------------------------------------- */

uint32_t slot_note_change(uint32_t slot)
{
	uint8_t notes[SLOT_NOTES * 4];
	uint32_t n;

	if (!read_trial() || !flash_read(FLASH_TRIAL_START + SLOT_NOTES_AT, notes, sizeof(notes)))
		return UPD_R_FLASH;
	/* the other slot is the way back while this one is on trial */
	if (sl.trial.state == SLOT_TRIAL_OPEN && sl.trial.slot == sl.running)
		return UPD_R_TRIAL;
	if (slot_notes_has(notes, slot))
		return UPD_R_OK;
	n = slot_notes_used(notes);
	if (n == SLOT_NOTES) {
		/* full: no trial is open, the record holds only history */
		if (flash_trial_erase() != FLASH_OK)
			return UPD_R_FLASH;
		n = 0;
	}
	if (flash_trial_program(SLOT_NOTES_AT + 4 * n, &slot, 4) != FLASH_OK)
		return UPD_R_FLASH;
	log_printf("slot: slot %08lx changed over Bluetooth (note %lu)", UL(slot), UL(n));
	read_trial();
	return UPD_R_OK;
}

/* SWITCH (the inactive slot verified by its CRC): the trial record of the
 * other slot, then the table swap; the caller reboots after its reply */
/* work: 2 * FLASH_TABLE_BYTES for the table check, NULL: taken from the heap. Plan 25 finding 11
 * (2026-11-20): the update link passes its frame buffer, idle while the switch runs, since a 1 KiB
 * allocation failed there while an A2DP stream held the heap (an update with nothing to write never
 * pauses the phone) and the switch was refused as "table" */
uint32_t slot_switch(uint8_t *work)
{
	uint8_t id[SLOT_HEADER_LEN];	/* the slot's first bytes */
	uint8_t hdr[16];		/* the trial record header */
	uint32_t k, gen, why, e, ret;
	const char *r;
	uint8_t *own = 0;

	if (!sl.other)
		return UPD_R_NOSLOT;
	if (!flash_read(sl.other, id, sizeof(id)))
		return UPD_R_FLASH;
	for (k = 0; k < SLOT_HEADER_LEN && id[k] == (uint8_t)SLOT_HEADER[k]; k++)
		;
	if (k < SLOT_HEADER_LEN)
		return UPD_R_IMAGE;
	/* the swap must be possible before the record is written: every
	 * check of the rewrite (the table, the rest of its sector, the stock
	 * entries), no write */
	if (!work && !(work = own = mem_alloc(2 * FLASH_TABLE_BYTES))) {
		log_printf("slot: switch refused: no %u bytes free for the table check",
			   2U * FLASH_TABLE_BYTES);
		return UPD_R_TABLE;
	}
	/* the work buffer is kept to the end: the table swap after the trial record must not
	 * run short of memory either */
	e = flash_table_check(SLOT_TAB_SWAP, work, &why);
	if (e != FLASH_OK) {
		log_printf("slot: switch refused: the table check failed (flash %lu, why %lu)", UL(e),
			   UL(why));
		ret = UPD_R_TABLE;
		goto out;
	}
	/* a new trial: the sector erased (the old record and the change
	 * notes), then the header in one page program, read back by flash.c */
	gen = next_gen();
	ret = UPD_R_TRIAL;
	if (flash_trial_erase() != FLASH_OK)
		goto out;
	slot_trial_header(hdr, sl.other, gen, 0);
	if (flash_trial_program(0, hdr, sizeof(hdr)) != FLASH_OK)
		goto out;
	read_trial();
	r = table_op(SLOT_TAB_SWAP, work);
	if (r) {
		log_printf("slot: switch to %08lx: %s (the trial record is closed at the next boot)",
			   UL(sl.other), r);
		ret = UPD_R_TABLE;
		goto out;
	}
	log_printf("slot: switch: trial of slot %c (%08lx, generation %lu) written, file table "
		   "swapped", slot_letter(sl.other), UL(sl.other), UL(gen));
	ret = UPD_R_OK;
out:
	if (own)
		mem_free(own);
	return ret;
}

/* plan 24 review: this build runs on trial and is not confirmed yet (settings.c holds its
 * saves back meanwhile, so a revert still finds the older build's record) */
uint32_t slot_on_trial(void)
{
	return sl.trial.state == SLOT_TRIAL_OPEN && sl.running && sl.trial.slot == sl.running;
}

uint32_t slot_running(void)
{
	return sl.running == sl.table ? sl.running : 0;
}

uint32_t slot_xip(void)
{
	return sl.xip;
}

/* ---- plan 14: LAYOUT, SETUP and the helper's operations (bt/bt_upd.c) ------------------------ */

enum { HOLDS_OTHER, HOLDS_STOCK, HOLDS_OURS, HOLDS_BLANK };
static const char *const holds_names[] = { "other", "stock", "ours", "blank" };
static const uint32_t prog_slots[UPD_ITEM_SLOTS] = { SLOT_STOCK, SLOT_A, SLOT_B };

/* a program slot read 4 KiB per pass: its first bytes, the CRC32 of the
 * stock program's length (or of the whole slot), all 0xFF, all 0xFF from
 * the stock program's length on */
struct scan {
	uint32_t base, pos, end, crc, ff, ff_tail;
	uint8_t head[SLOT_HEADER_LEN + 40];
};

static struct {
	uint32_t phase, pos, crc;
	uint32_t held;			/* RELOCATE: what slot A held (HOLDS_*) */
	struct scan sc;
} jb;

static void scan_start(struct scan *c, uint32_t base, uint32_t end)
{
	c->base = base;
	c->pos = 0;
	c->end = end;
	c->crc = 0;
	c->ff = c->ff_tail = 1;
}

static uint32_t all_ff(const uint8_t *p, uint32_t n)
{
	while (n--)
		if (*p++ != 0xFF)
			return 0;
	return 1;
}

/* UPD_R_MORE, UPD_R_OK (the slot read) or UPD_R_FLASH; the CRC covers
 * bytes 0..end-1 */
static uint32_t scan_step(struct scan *c)
{
	uint8_t b[512];			/* 8 reads of it per pass */
	uint32_t k, n, a;

	for (k = 0; k < FLASH_SECTOR && c->pos < SLOT_SIZE; k += sizeof(b), c->pos += sizeof(b)) {
		if (!flash_read(c->base + c->pos, b, sizeof(b)))
			return UPD_R_FLASH;
		if (!c->pos)
			memcpy(c->head, b, sizeof(c->head));
		n = c->pos >= c->end ? 0 : c->end - c->pos < sizeof(b) ? c->end - c->pos : sizeof(b);
		c->crc = slot_crc32(c->crc, b, n);
		if (!all_ff(b, sizeof(b))) {
			c->ff = 0;
			a = c->pos >= UPD_STOCK_LEN ? 0 : UPD_STOCK_LEN - c->pos;
			if (a < sizeof(b) && !all_ff(b + a, sizeof(b) - a))
				c->ff_tail = 0;
		}
	}
	return c->pos < SLOT_SIZE ? UPD_R_MORE : UPD_R_OK;
}

static uint32_t head_is(const struct scan *c, const char *id, uint32_t n)
{
	uint32_t k;

	for (k = 0; k < n && c->head[k] == (uint8_t)id[k]; k++)
		;
	return k == n;
}

/* what a scanned slot (end UPD_STOCK_LEN) holds */
static uint32_t holds(const struct scan *c)
{
	if (c->ff)
		return HOLDS_BLANK;
	if (head_is(c, UPD_STOCK_ID, UPD_STOCK_ID_LEN) && c->crc == UPD_STOCK_CRC)
		return HOLDS_STOCK;
	if (head_is(c, SLOT_HEADER, SLOT_HEADER_LEN))
		return HOLDS_OURS;
	return HOLDS_OTHER;
}

/* the build id of our image header, the stock id, or "-" */
static void slot_id(const struct scan *c, uint32_t h, char *id, uint32_t size)
{
	uint32_t k = 0, from = h == HOLDS_OURS ? SLOT_HEADER_LEN : 0;
	uint32_t n = h == HOLDS_OURS ? sizeof(c->head) - SLOT_HEADER_LEN : UPD_STOCK_ID_LEN;

	if (h == HOLDS_OURS || h == HOLDS_STOCK)
		for (; k < n && k + 1 < size && c->head[from + k] > ' ' && c->head[from + k] < 0x7F; k++)
			id[k] = (char)c->head[from + k];
	if (!k && size > 1)
		id[k++] = '-';
	id[k] = 0;
}

/* LAYOUT: the summary, an entry, or (in pieces) a program slot */
static uint32_t layout(uint32_t item, uint32_t first, char *text, uint32_t size)
{
	uint8_t *raw;
	const uint8_t *e;
	uint32_t i, r = UPD_R_OK, crc6, crc7;
	char trial[16], name[7], id[44];

	if (item >= UPD_ITEM_SLOT && item < UPD_ITEM_SLOT + UPD_ITEM_SLOTS) {
		if (first)
			scan_start(&jb.sc, prog_slots[item - UPD_ITEM_SLOT], UPD_STOCK_LEN);
		r = scan_step(&jb.sc);
		if (r != UPD_R_OK)
			return r;
		i = holds(&jb.sc);
		slot_id(&jb.sc, i, id, sizeof(id));
		fmt_snprintf(text, size, "slot=%08lx holds=%s crc=%08lx ff=%u id=%s", UL(jb.sc.base),
			     holds_names[i], UL(jb.sc.crc), (unsigned)jb.sc.ff_tail, id);
		return UPD_R_OK;
	}
	if (item != UPD_ITEM_SUMMARY && (item < UPD_ITEM_ENTRY || item >= UPD_ITEM_ENTRY + 15))
		return UPD_R_BOUNDS;
	raw = mem_alloc(FLASH_TABLE_BYTES);
	if (!raw)
		return UPD_R_FLASH;
	if (!flash_read(FLASH_TABLE + FLASH_SECTOR, raw, FLASH_TABLE_BYTES)) {
		r = UPD_R_FLASH;
	} else if (item == UPD_ITEM_SUMMARY) {
		crc7 = slot_crc32(0, raw, FLASH_TABLE_BYTES);
		if (!flash_read(FLASH_TABLE, raw, FLASH_TABLE_BYTES)) {
			r = UPD_R_FLASH;
		} else {
			crc6 = slot_crc32(0, raw, FLASH_TABLE_BYTES);
			slot_brief(trial, sizeof(trial));
			fmt_snprintf(text, size, "n=%u t6000=%08lx t7000=%08lx xip=%08lx prog=%08lx "
				     "progb=%u trial=%s maint=%u", (unsigned)raw[0], UL(crc6), UL(crc7),
				     UL(sl.xip), UL(slot_table_find(raw, "PROG")),
				     (unsigned)(slot_table_find(raw, "PROGB") != 0), trial, (unsigned)MAINT);
		}
	} else if (!flash_read(FLASH_TABLE, raw, FLASH_TABLE_BYTES)) {
		r = UPD_R_FLASH;
	} else if (item - UPD_ITEM_ENTRY >= raw[0]) {
		r = UPD_R_BOUNDS;
	} else {
		e = raw + 4 + 32 * (item - UPD_ITEM_ENTRY);
		for (i = 0; i < 6; i++)
			name[i] = e[2 + i] > ' ' && e[2 + i] < 0x7F ? (char)e[2 + i] : 0;
		name[6] = 0;
		fmt_snprintf(text, size, "e=%u name=%s off=%08lx resv=%lu used=%08lx",
			     (unsigned)(item - UPD_ITEM_ENTRY), name[0] ? name : "-",
			     UL(e[12] | e[13] << 8 | e[14] << 16 | (uint32_t)e[15] << 24),
			     UL(e[8] | e[9] << 8 | e[10] << 16 | (uint32_t)e[11] << 24),
			     UL(e[16] | e[17] << 8 | e[18] << 16 | (uint32_t)e[19] << 24));
	}
	mem_free(raw);
	return r;
}

/* a table op's reason as reply fields: "why=<slottab reason or flash error>" */
static uint32_t table_reply(const char *r, char *text, uint32_t size)
{
	if (!r)
		return UPD_R_OK;
	fmt_snprintf(text, size, "why=%s", r[0] == 't' && r[5] == ':' ? r + 6 : r);
	return UPD_R_TABLE;
}

#if MAINT
/* RELOCATE: one pass on the stock slot's sector at off and slot A's: equal
 * (UPD_R_OK, done), slot A's not blank (erased: UPD_R_MORE, the next pass
 * looks again), or blank (the pages of the source that are not blank
 * written, each read back: UPD_R_OK). At most one erase or one sector of
 * page programs per main loop pass, as the update link's ERASE and WRITE.
 * Not inlined: check.py looks for its calls */
static __attribute__((noinline)) uint32_t copy_sector(uint32_t off)
{
	uint8_t src[FLASH_PAGE], dst[FLASH_PAGE];
	uint32_t p, same = 1, blank = 1;
	enum flash_err e = FLASH_OK;

	for (p = 0; p < FLASH_SECTOR; p += FLASH_PAGE) {
		if (!flash_read(SLOT_STOCK + off + p, src, sizeof(src)) ||
		    !flash_read(SLOT_A + off + p, dst, sizeof(dst)))
			return UPD_R_FLASH;
		if (memcmp(src, dst, sizeof(src)))
			same = 0;
		if (!all_ff(dst, sizeof(dst)))
			blank = 0;
	}
	if (same)
		return UPD_R_OK;
	if (!blank) {
		e = flash_maint_erase(SLOT_A + off);
		return e == FLASH_OK ? UPD_R_MORE : e == FLASH_E_VERIFY ? UPD_R_VERIFY : UPD_R_FLASH;
	}
	for (p = 0; e == FLASH_OK && p < FLASH_SECTOR; p += FLASH_PAGE) {
		if (!flash_read(SLOT_STOCK + off + p, src, sizeof(src)))
			return UPD_R_FLASH;
		if (!all_ff(src, sizeof(src)))
			e = flash_maint_write(SLOT_A + off + p, src);
	}
	return e == FLASH_OK ? UPD_R_OK : e == FLASH_E_VERIFY ? UPD_R_VERIFY : UPD_R_FLASH;
}

/* RELOCATE's read back: 4 KiB of both slots per pass, equal byte for byte,
 * the CRC32 of each chained (jb.crc the source, jb.sc.crc slot A) */
static uint32_t compare_step(void)
{
	uint8_t src[FLASH_PAGE], dst[FLASH_PAGE];
	uint32_t k;

	for (k = 0; k < FLASH_SECTOR; k += FLASH_PAGE, jb.pos += FLASH_PAGE) {
		if (!flash_read(SLOT_STOCK + jb.pos, src, sizeof(src)) ||
		    !flash_read(SLOT_A + jb.pos, dst, sizeof(dst)))
			return UPD_R_FLASH;
		jb.crc = slot_crc32(jb.crc, src, sizeof(src));
		jb.sc.crc = slot_crc32(jb.sc.crc, dst, sizeof(dst));
		if (memcmp(src, dst, sizeof(src)))
			return UPD_R_VERIFY;
	}
	return jb.pos < SLOT_SIZE ? UPD_R_MORE : UPD_R_OK;
}

/* every check of a table op, no write: NULL or the reason */
static const char *table_dry(uint32_t op)
{
	uint8_t *work = mem_alloc(2 * FLASH_TABLE_BYTES);
	enum flash_err e;
	uint32_t why = 0;

	if (!work)
		return "heap";
	e = flash_table_check(op, work, &why);
	mem_free(work);
	return table_why(e, why);
}

static uint32_t relocate(uint32_t first, char *text, uint32_t size)
{
	uint32_t r;

	if (first) {
		jb.phase = 0;
		if (flash_maint_region() != SLOT_A) {
			fmt_snprintf(text, size, "xip=%08lx", UL(sl.xip));
			return UPD_R_RUNNING;
		}
		r = table_reply(table_dry(SLOT_TAB_RELOCATE), text, size);
		if (r != UPD_R_OK)
			return r;
		scan_start(&jb.sc, SLOT_A, UPD_STOCK_LEN);
		jb.phase = 1;
		return UPD_R_MORE;
	}
	if (jb.phase == 1) {		/* what slot A holds, for the reply and the log */
		r = scan_step(&jb.sc);
		if (r != UPD_R_OK)
			return r;
		/* Any content is taken (review 2026-11-14): with the helper at the
		 * stock slot and the golden names (the table check above), slot A
		 * is the vendor's inactive stock copy or a copy of ours that an
		 * earlier RELOCATE began (a lost link, a power cut, a failed
		 * write); refusing it would leave no way on. WRITE STOCK puts the
		 * stock program back at 0x6C0000 afterwards. */
		jb.held = holds(&jb.sc);
		log_printf("slot: relocate: slot A holds %s (CRC %08lx): copying the helper there",
			   holds_names[jb.held], UL(jb.sc.crc));
		jb.phase = 2;
		jb.pos = 0;
		return UPD_R_MORE;
	}
	if (jb.phase == 2) {		/* the copy: an erase or a sector's writes per pass */
		r = copy_sector(jb.pos);
		if (r == UPD_R_MORE)
			return r;
		if (r != UPD_R_OK) {
			fmt_snprintf(text, size, "at=%08lx", UL(SLOT_A + jb.pos));
			return r;
		}
		jb.pos += FLASH_SECTOR;
		if (jb.pos < SLOT_SIZE)
			return UPD_R_MORE;
		jb.phase = 3;
		jb.pos = jb.crc = jb.sc.crc = 0;
		return UPD_R_MORE;
	}
	if (jb.phase == 3) {		/* both slots read back: equal, the same CRC */
		r = compare_step();
		if (r == UPD_R_MORE)
			return r;
		if (r != UPD_R_OK || jb.sc.crc != jb.crc) {
			fmt_snprintf(text, size, "at=%08lx", UL(SLOT_A + jb.pos));
			return r != UPD_R_OK ? r : UPD_R_VERIFY;
		}
		jb.phase = 4;
		return UPD_R_MORE;
	}
	r = table_reply(table_op(SLOT_TAB_RELOCATE, 0), text, size);
	log_printf("slot: relocate: helper copied to slot A (CRC %08lx), file table %s", UL(jb.crc),
		   r == UPD_R_OK ? "swapped: slot A starts after the reboot" : "NOT changed");
	if (r == UPD_R_OK)
		fmt_snprintf(text, size, "crc=%08lx was=%s", UL(jb.crc), holds_names[jb.held]);
	return r;
}

/* STOCK and BACK: the stock slot's id and CRC (strict: the rest 0xFF too) */
static uint32_t stock_scan(uint32_t first, uint32_t strict, char *text, uint32_t size)
{
	uint32_t r;

	if (first)
		scan_start(&jb.sc, SLOT_STOCK, UPD_STOCK_LEN);
	r = scan_step(&jb.sc);
	if (r != UPD_R_OK)
		return r;
	fmt_snprintf(text, size, "crc=%08lx id=%u ff=%u", UL(jb.sc.crc),
		     (unsigned)head_is(&jb.sc, UPD_STOCK_ID, UPD_STOCK_ID_LEN), (unsigned)jb.sc.ff_tail);
	return holds(&jb.sc) == HOLDS_STOCK && (jb.sc.ff_tail || !strict) ? UPD_R_OK : UPD_R_STOCK;
}

/* BACK while the helper runs from the stock slot (case B, the golden
 * names): RELOCATE's table change without a copy, so stage 1 boots slot A
 * again, which must hold a stock program (its id; the vendor version is
 * unknown, so any CRC) and not ours. After a RELOCATE began to copy, slot
 * A holds no stock program: RELOCATE again is the way on then */
static uint32_t back_case_b(char *text, uint32_t size)
{
	uint8_t head[SLOT_HEADER_LEN];
	uint32_t r;

	r = table_reply(table_dry(SLOT_TAB_RELOCATE), text, size);
	if (r != UPD_R_OK)
		return r;
	if (!flash_read(SLOT_A, head, sizeof(head)))
		return UPD_R_FLASH;
	if (memcmp(head, UPD_STOCK_ID, UPD_STOCK_ID_LEN) ||
	    !memcmp(head, SLOT_HEADER, SLOT_HEADER_LEN)) {
		fmt_snprintf(text, size, "slot=%08lx holds=nostock", UL(SLOT_A));
		return UPD_R_CONTENT;
	}
	r = table_reply(table_op(SLOT_TAB_RELOCATE, 0), text, size);
	log_printf("slot: back to stock from the stock slot: file table %s", r == UPD_R_OK ?
		   "named as before the stock update: the stock program in slot A starts after the "
		   "reboot" : "NOT changed");
	if (r == UPD_R_OK)
		fmt_snprintf(text, size, "slot=%08lx", UL(SLOT_A));
	return r;
}

static uint32_t back(uint32_t first, char *text, uint32_t size)
{
	uint32_t r;

	if (first && flash_maint_region() == SLOT_A)
		return back_case_b(text, size);
	if (first) {
		read_trial();
		/* the other slot is this build's way back while it is on trial */
		if (sl.trial.state == SLOT_TRIAL_OPEN && sl.trial.slot == sl.running)
			return UPD_R_TRIAL;
		r = table_reply(table_dry(SLOT_TAB_BACK), text, size);
		if (r != UPD_R_OK)
			return r;
		jb.phase = 1;
	}
	if (jb.phase == 1) {
		r = stock_scan(first, 0, text, size);
		if (r != UPD_R_OK)
			return r;
		jb.phase = 2;
		return UPD_R_MORE;
	}
	text[0] = 0;
	r = table_reply(table_op(SLOT_TAB_BACK, 0), text, size);
	log_printf("slot: back to stock: file table %s", r == UPD_R_OK ?
		   "golden: the stock program starts after the reboot" : "NOT changed");
	return r;
}

/* TARGET 1: the stock slot, named PROG1 in a table of ours, while slot A
 * or B runs (flash.c's region) */
static uint32_t target_stock(uint32_t first, char *text, uint32_t size)
{
	uint8_t *raw;
	uint32_t r;

	if (!first) {
		/* a golden program there already (any tail): nothing to write, and
		 * an erase would only destroy it (review 2026-11-14) */
		r = scan_step(&jb.sc);
		if (r != UPD_R_OK)
			return r;
		if (holds(&jb.sc) == HOLDS_STOCK) {
			fmt_snprintf(text, size, "crc=%08lx", UL(jb.sc.crc));
			return UPD_R_DONE;
		}
		log_printf("slot: the update link writes the stock slot %08lx (PROG1) now", UL(SLOT_STOCK));
		return UPD_R_OK;
	}
	raw = mem_alloc(2 * FLASH_TABLE_BYTES);
	if (flash_maint_region() != SLOT_STOCK) {
		mem_free(raw);
		fmt_snprintf(text, size, "xip=%08lx", UL(sl.xip));
		return UPD_R_RUNNING;
	}
	if (!raw)
		return UPD_R_FLASH;
	/* a table BACK would take: one of ours with PROG at the slot that runs
	 * (and so PROG1 at the stock slot) */
	r = !flash_read(FLASH_TABLE, raw, FLASH_TABLE_BYTES) ? SLOT_TAB_E_SECTOR :
	    slot_table_build(SLOT_TAB_BACK, slot_running(), raw, raw + FLASH_TABLE_BYTES);
	if (r == SLOT_TAB_OK && slot_table_find(raw, "PROG1") != SLOT_STOCK)
		r = SLOT_TAB_E_NAMES;
	mem_free(raw);
	if (r != SLOT_TAB_OK) {
		fmt_snprintf(text, size, "why=%s", slot_tab_err_name(r));
		return UPD_R_TABLE;
	}
	scan_start(&jb.sc, SLOT_STOCK, UPD_STOCK_LEN);
	return UPD_R_MORE;
}

/* ---- plan 15: WRITE VOICE ------------------------------------------------------------------ */

static struct {
	struct voice_index v;
	struct voice_sounds l;
	uint32_t used, pos, sum;
	uint32_t held;			/* head is a header TARGET 2 accepted */
	uint8_t head[VOICE_DATA];	/* the header the commit programs */
} vc;

static uint32_t rd32(const uint8_t *p)
{
	return (uint32_t)p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24;
}

/* the table's VOICE entry: the golden one (FLASH_VOICE_START, reserved
 * FLASH_VOICE_SIZE), its used bytes (*used) inside it. NULL or why */
static const char *voice_entry(uint32_t *used)
{
	uint8_t *raw = mem_alloc(FLASH_TABLE_BYTES);
	const uint8_t *e;
	const char *why = "table";
	uint32_t i;

	if (!raw)
		return "heap";
	if (flash_read(FLASH_TABLE, raw, FLASH_TABLE_BYTES))
		for (i = 0; i < raw[0] && i < 15; i++) {
			e = raw + 4 + 32 * i;
			if (memcmp(e + 2, "VOICE", 6))
				continue;
			*used = rd32(e + 16);
			if (rd32(e + 12) == FLASH_VOICE_START && rd32(e + 8) == FLASH_VOICE_SIZE / 1024U &&
			    *used <= FLASH_VOICE_SIZE)
				why = 0;
			break;
		}
	mem_free(raw);
	return why;
}

/* a VOICE header (VOICE_DATA bytes) by voicefmt.c's rules into vc, its
 * fields (and tail) into text: UPD_R_OK or UPD_R_VOICE */
static uint32_t voice_head(const uint8_t *head, const char *tail, char *text, uint32_t size)
{
	int r = voicefmt_check(head, vc.used, &vc.v, &vc.l);

	if (r < 0) {
		fmt_snprintf(text, size, "why=%s code=%d", r < -10 ? "list" : "index", r < -10 ? r + 10 : r);
		return UPD_R_VOICE;
	}
	fmt_snprintf(text, size, "sounds=%u default=%u list=%s length=%lu sum=%08lx%s", (unsigned)vc.l.n,
		     (unsigned)vc.l.def, r ? "stock" : "tbxs", UL(vc.v.length), UL(vc.v.sum), tail);
	return UPD_R_OK;
}

/* the region's header read back and checked (fields with tail) */
static uint32_t voice_read_head(const char *tail, char *text, uint32_t size)
{
	uint8_t *head = mem_alloc(VOICE_DATA);
	uint32_t r;

	if (!head)
		return UPD_R_FLASH;
	r = flash_read(FLASH_VOICE_START, head, VOICE_DATA) ? voice_head(head, tail, text, size) : UPD_R_FLASH;
	mem_free(head);
	return r;
}

/* The commit's last step, after the data's sum32 equals the held
 * header's: the header pages hold that header already (nothing written),
 * or are blank: programmed from RAM, the last page first (a cut leaves
 * page 0, the start of the index, blank: no valid VOICE), each page read
 * back; then the header read back and checked. Header pages that are
 * neither: refused, nothing written. Not inlined: check.py looks for its
 * calls */
static __attribute__((noinline)) uint32_t commit_head(char *text, uint32_t size)
{
	uint8_t b[FLASH_PAGE];
	uint32_t p, same = 1, blank = 1;
	enum flash_err e;

	for (p = 0; p < VOICE_DATA; p += FLASH_PAGE) {
		if (!flash_read(FLASH_VOICE_START + p, b, sizeof(b)))
			return UPD_R_FLASH;
		if (memcmp(b, vc.head + p, sizeof(b)))
			same = 0;
		if (!all_ff(b, sizeof(b)))
			blank = 0;
	}
	if (!same && !blank) {
		fmt_snprintf(text, size, "why=head");
		log_printf("slot: write VOICE: commit refused: the header pages are neither blank nor the "
			   "checked header (erase sector 0 first); nothing written");
		return UPD_R_VOICE;
	}
	for (p = VOICE_DATA; !same && p > 0; p -= FLASH_PAGE) {
		e = flash_voice_write(FLASH_VOICE_START + p - FLASH_PAGE, vc.head + p - FLASH_PAGE);
		if (e != FLASH_OK) {
			fmt_snprintf(text, size, "at=%08lx", UL(FLASH_VOICE_START + p - FLASH_PAGE));
			return e == FLASH_E_VERIFY ? UPD_R_VERIFY : UPD_R_FLASH;
		}
	}
	return voice_read_head(same ? " head=kept" : " head=written", text, size);
}

/* VOICE: arg 0 the region's header read back and checked, arg 1 (the
 * commit) the held header checked; then the data summed 4 KiB per pass
 * against the header's sum32; the commit then writes the header
 * (commit_head) */
static uint32_t voice_done(uint32_t arg, uint32_t first, char *text, uint32_t size)
{
	uint8_t b[512];
	const char *why;
	uint32_t k, n, r;

	if (first) {
		if (arg != UPD_VOICE_CHECK && arg != UPD_VOICE_COMMIT)
			return UPD_R_BOUNDS;
		vc.pos = vc.sum = 0;
		why = voice_entry(&vc.used);
		if (!why && arg == UPD_VOICE_COMMIT && !vc.held)
			why = "nohead";
		if (why) {
			fmt_snprintf(text, size, "why=%s", why);
			return UPD_R_VOICE;
		}
		r = arg == UPD_VOICE_COMMIT ? voice_head(vc.head, "", text, size) :
		    voice_read_head("", text, size);
		if (r != UPD_R_OK) {
			log_printf("slot: VOICE at %08lx: header %s", UL(FLASH_VOICE_START), text);
			return r;
		}
		text[0] = 0;
		return UPD_R_MORE;
	}
	for (k = 0; k < FLASH_SECTOR && vc.pos < vc.v.length; k += n, vc.pos += n) {
		n = vc.v.length - vc.pos < sizeof(b) ? vc.v.length - vc.pos : sizeof(b);
		if (!flash_read(FLASH_VOICE_START + VOICE_DATA + vc.pos, b, n))
			return UPD_R_FLASH;
		vc.sum = voice_sum32(vc.sum, b, n);
	}
	if (vc.pos < vc.v.length)
		return UPD_R_MORE;
	if (vc.sum != vc.v.sum) {
		fmt_snprintf(text, size, "why=sum sum=%08lx stored=%08lx", UL(vc.sum), UL(vc.v.sum));
		log_printf("slot: VOICE at %08lx: sum32 of %lu data bytes %08lx, stored %08lx: MISMATCH%s",
			   UL(FLASH_VOICE_START), UL(vc.v.length), UL(vc.sum), UL(vc.v.sum),
			   arg == UPD_VOICE_COMMIT ? " (commit refused, nothing written)" : "");
		return UPD_R_VOICE;
	}
	r = arg == UPD_VOICE_COMMIT ? commit_head(text, size) : voice_read_head("", text, size);
	log_printf("slot: VOICE at %08lx %s: %s", UL(FLASH_VOICE_START),
		   arg == UPD_VOICE_COMMIT ? "commit" : "check", r == UPD_R_OK ? text : "FAILED");
	return r;
}
#endif

/* TARGET 2 (updstep.c): the new VOICE header, before any change; kept for
 * the commit when it checks */
uint32_t upds_hal_voice(const uint8_t *head, uint32_t len, char *text, uint32_t size)
{
#if MAINT
	const char *why;
	uint32_t r;

	vc.held = 0;
	if (len != VOICE_DATA)
		return UPD_R_LEN;
	why = voice_entry(&vc.used);
	if (why) {
		fmt_snprintf(text, size, "why=%s", why);
		return UPD_R_VOICE;
	}
	r = voice_head(head, "", text, size);
	if (r == UPD_R_OK) {
		memcpy(vc.head, head, VOICE_DATA);
		vc.held = 1;
	}
	log_printf("slot: write VOICE: the new header %s (%s)%s", r == UPD_R_OK ? "checked" : "REFUSED",
		   text, r == UPD_R_OK ? ": ERASE, WRITE and CRC go to the VOICE region now, the header "
		   "at the commit" : "");
	return r;
#else
	(void)head;
	(void)len;
	(void)text;
	(void)size;
	return UPD_R_MAINT;
#endif
}

uint32_t slot_job(uint32_t type, uint32_t arg, uint32_t first, char *text, uint32_t size)
{
	const char *r;

	if (type == UPD_LAYOUT)
		return layout(arg, first, text, size);
	if (type == UPD_SETUP) {
		r = table_op(SLOT_TAB_SETUP, 0);
		log_printf("slot: setup over Bluetooth (PROGB at %08lx, LEAVE shortened): %s", UL(SLOT_B),
			   r ? r : "done");
		return table_reply(r, text, size);
	}
	if (type == UPD_TARGET && arg == UPD_TGT_INACTIVE)
		return UPD_R_OK;
#if MAINT
	if (type == UPD_TARGET)
		return arg == UPD_TGT_STOCK ? target_stock(first, text, size) : UPD_R_BOUNDS;
	if (type == UPD_STOCK)
		return stock_scan(first, 1, text, size);
	if (type == UPD_RELOCATE)
		return relocate(first, text, size);
	if (type == UPD_BACK)
		return back(first, text, size);
	if (type == UPD_VOICE)
		return voice_done(arg, first, text, size);
#endif
	return UPD_R_MAINT;
}

/* ---- host commands ------------------------------------------------------------------------- */

char slot_brief(char *trial, uint32_t size)
{
	read_trial();
	if (sl.trial.state == SLOT_TRIAL_OPEN && sl.trial.slot == sl.running)
		fmt_snprintf(trial, size, "%lu/%u", UL(sl.trial.marks), SLOT_TRIAL_BOOTS);
	else
		fmt_snprintf(trial, size, "%s", slot_trial_name(sl.trial.state));
	return slot_letter(sl.running);
}

void slot_cmd(uint32_t type)
{
	const char *r;
	char trial[16];

	if (type == CMD_SLOT) {
		slot_brief(trial, sizeof(trial));
		log_bare("@@SLOT running=%c off=%08lx other=%08lx progb=%s trial=%s gen=%lu build=%s "
			 "by=%s", slot_letter(sl.running), UL(sl.running), UL(sl.other),
			 sl.progb ? "yes" : "no", trial, UL(sl.trial.gen), BUILD_ID,
			 sl.trial.state < SLOT_TRIAL_OPEN ? "none" : sl.trial.hand ? "hand" : "update");
	} else if (type == CMD_SLOT_SETUP) {
		r = table_op(SLOT_TAB_SETUP, 0);
		log_printf("slot: setup (PROGB at %08lx, LEAVE shortened): %s", UL(SLOT_B),
			   r ? r : "done");
		if (r)
			log_bare("@@SLOT setup err=%s", r);
		else
			log_bare("@@SLOT setup ok");
	} else if (type == CMD_SLOT_SWAP) {
		r = swap_by_hand("host command");
		if (!r) {
			log_bare("@@SLOT swap ok");
			power_soft_reset();
		}
		log_bare("@@SLOT swap err=%s", r);
	}
}
