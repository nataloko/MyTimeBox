/*
 * slottab.c: our two program slots (plan 11, analysis/bt/11-bt-update-plan.md
 * section 3, README "Bluetooth update"), pure code shared by the firmware
 * and the host tests (test/host_store_units.c):
 *
 *   - the file table operations: SETUP (a 15th entry PROGB for slot B,
 *     LEAVE shortened so it ends where slot B starts) and SWAP (the names
 *     PROG and PROGB exchanged, as the vendor's fs_ota_swap_slot_names
 *     0x2006A4 exchanges PROG and PROG1); plan 14, the helper's RELOCATE
 *     (the stock updater's name swap of PROG / PROG1 and BOARD / BOAR1,
 *     from the golden names to ours) and BACK (back to the golden table).
 *     Each one refuses any table that is not exactly the layout it
 *     expects; flash.c writes the result (flash_table_rewrite) and checks
 *     again that the bytes the operation must not touch are unchanged.
 *   - the trial record: its parser (TBXT for a SWITCH, TBXM for a swap by
 *     hand) and the boot decision (count this boot,
 *     revert after SLOT_TRIAL_BOOTS boots without confirmation, close a
 *     record whose slot does not run).
 *
 * File table (stage 1 boot_find_file 0x8005F4, app/assets.c): byte 0 =
 * entry count; entry i at +4 + 32 i: +0 two attribute bytes, +2 name (6
 * chars, NUL padded), +8 u32 reserved KiB, +12 u32 flash offset, +16 u32
 * used bytes, +20..+27 as the vendor wrote them; +28..+31 hold the next
 * entry's flag. Stage 1 reads at most 15 entries (512 bytes).
 */
#include "platform.h"

#define ENTRIES_OLD 14U
#define ENTRIES_NEW 15U
#define SLOT_KIB    (SLOT_SIZE / 1024U)		/* 892 */
#define LEAVE_KIB   1984U			/* golden LEAVE: 0x8D0000 + 0x1F0000 */
#define LEAVE_NEW   ((SLOT_B - SLOT_LEAVE) / 1024U)	/* 1088: ends at SLOT_B */

/* The table's layout: name (a second name where our install swapped
 * BOARD and BOAR1 and where PROG and PROGB change places), reserved KiB,
 * flash offset in 4 KiB units; entry 14 only after a SETUP. Numbers only
 * in the table (check.py reads its words as possible addresses). */
static const char *const names[ENTRIES_NEW][2] = {
	{ "BIOS1", 0 }, { "GIF", 0 }, { "FONT", 0 }, { "VOICE", 0 }, { "PROG1", 0 },
	{ "BOAR1", "BOARD" }, { "PROG", "PROGB" }, { "BOARD", "BOAR1" }, { "PFILE", 0 },
	{ "LEAVE", 0 }, { "MOVIE", 0 }, { "PIC", 0 }, { "ALARM", 0 }, { "DIVM", 0 },
	{ "PROGB", "PROG" },
};

static const struct {
	uint16_t kib, sec;
} layout[ENTRIES_NEW] = {
	{ 24, 0x008 }, { 32, 0x00E }, { 1104, 0x016 }, { 5720, 0x12A },
	{ SLOT_KIB, SLOT_STOCK >> 12 }, { 4, SLOT_BOARD >> 12 }, { SLOT_KIB, SLOT_A >> 12 },
	{ 4, SLOT_BOAR1 >> 12 }, { 320, 0x880 }, { LEAVE_KIB, SLOT_LEAVE >> 12 }, { 1408, 0xAC0 },
	{ 256, 0xC20 }, { 3072, 0xC60 }, { 640, 0xF60 }, { SLOT_KIB, SLOT_B >> 12 },
};

static uint32_t rd32(const uint8_t *p)
{
	return (uint32_t)p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24;
}

static void wr32(uint8_t *p, uint32_t v)
{
	p[0] = (uint8_t)v;
	p[1] = (uint8_t)(v >> 8);
	p[2] = (uint8_t)(v >> 16);
	p[3] = (uint8_t)(v >> 24);
}

/* the 6 name bytes equal name, NUL padded */
static uint32_t name_is(const uint8_t *e, const char *name)
{
	uint32_t k, end = 0;

	for (k = 0; k < 6; k++) {
		if (!name[k])
			end = 1;
		if (e[2 + k] != (end ? 0 : (uint8_t)name[k]))
			return 0;
	}
	return 1;
}

static void name_set(uint8_t *e, const char *name)
{
	uint32_t k, end = 0;

	for (k = 0; k < 6; k++) {
		if (!name[k])
			end = 1;
		e[2 + k] = end ? 0 : (uint8_t)name[k];
	}
}

static const uint8_t *entry(const uint8_t *raw, uint32_t i)
{
	return raw + 4 + 32 * i;
}

uint32_t slot_table_find(const uint8_t *raw, const char *name)
{
	uint32_t i;

	for (i = 0; i < raw[0] && i < ENTRIES_NEW; i++)
		if (name_is(entry(raw, i), name))
			return rd32(entry(raw, i) + 12);
	return 0;
}

/* entries 0..n-1 as layout (LEAVE with leave_kib), the bytes from the end
 * of entry n-1 (+4 its flag word, which belongs to the next entry) blank */
static uint32_t check_layout(const uint8_t *raw, uint32_t n, uint32_t leave_kib)
{
	const uint8_t *e;
	uint32_t i, kib, used;

	if (raw[0] != n)
		return SLOT_TAB_E_COUNT;
	for (i = 0; i < n; i++) {
		e = entry(raw, i);
		if (!name_is(e, names[i][0]) && !(names[i][1] && name_is(e, names[i][1])))
			return SLOT_TAB_E_NAMES;
		kib = i == 9 ? leave_kib : layout[i].kib;
		used = rd32(e + 16);
		if (rd32(e + 8) != kib || rd32(e + 12) != (uint32_t)layout[i].sec << 12 ||
		    used > kib * 1024U)
			return SLOT_TAB_E_LAYOUT;
	}
	/* one BOARD and one BOAR1; before the setup PROG at slot A, after it
	 * one PROG and one PROGB */
	if (name_is(entry(raw, 5), "BOARD") == name_is(entry(raw, 7), "BOARD"))
		return SLOT_TAB_E_NAMES;
	if (n == ENTRIES_OLD ? !name_is(entry(raw, 6), "PROG") :
	    name_is(entry(raw, 6), "PROG") == name_is(entry(raw, 14), "PROG"))
		return SLOT_TAB_E_NAMES;
	for (i = 4 + 32 * n; i < FLASH_TABLE_BYTES; i++)
		if (raw[i] != 0xFF)
			return SLOT_TAB_E_TAIL;
	return SLOT_TAB_OK;
}

/* entries 4 to 7 carry the golden names (PROG at SLOT_STOCK, its BOARD
 * at entry 5): the table the stock updater leaves on a unit that took a
 * vendor update before (or the golden table itself) */
static uint32_t golden_names(const uint8_t *raw)
{
	return name_is(entry(raw, 4), "PROG") && name_is(entry(raw, 5), "BOARD") &&
	       name_is(entry(raw, 6), "PROG1") && name_is(entry(raw, 7), "BOAR1");
}

/* plan 14: RELOCATE and BACK (see platform.h) */
static uint32_t build_maint(uint32_t op, uint32_t running, const uint8_t *old, uint8_t *out)
{
	static const char *const golden[4] = { "PROG", "BOARD", "PROG1", "BOAR1" };
	static const char *const ours[4] = { "PROG1", "BOAR1", "PROG", "BOARD" };
	uint32_t i, r, n = old[0], used;
	uint8_t *e;

	if (op == SLOT_TAB_RELOCATE) {
		if (n != ENTRIES_OLD)
			return SLOT_TAB_E_COUNT;
		/* check_layout with entry 6 renamed: the same rules, the golden names */
		if (!golden_names(old))
			return SLOT_TAB_E_NAMES;
		for (i = 0; i < FLASH_TABLE_BYTES; i++)
			out[i] = old[i];
		for (i = 0; i < 4; i++)
			name_set(out + 4 + 32 * (4 + i), ours[i]);
		r = check_layout(out, ENTRIES_OLD, LEAVE_KIB);
		if (r != SLOT_TAB_OK)
			return r;
		if (running != SLOT_STOCK || slot_table_find(old, "PROG") != SLOT_STOCK)
			return SLOT_TAB_E_RUNNING;
		return SLOT_TAB_OK;
	}
	if (n != ENTRIES_OLD && n != ENTRIES_NEW)
		return SLOT_TAB_E_COUNT;
	r = check_layout(old, n, n == ENTRIES_OLD ? LEAVE_KIB : LEAVE_NEW);
	if (r != SLOT_TAB_OK)
		return r;
	if (slot_table_find(old, "PROG") != running || (running != SLOT_A && running != SLOT_B))
		return SLOT_TAB_E_RUNNING;
	for (i = 0; i < FLASH_TABLE_BYTES; i++)
		out[i] = old[i];
	for (i = 0; i < 4; i++)
		name_set(out + 4 + 32 * (4 + i), golden[i]);
	if (n == ENTRIES_NEW) {
		/* LEAVE back to its golden size, its used bytes keep their
		 * distance to the end (the inverse of SETUP's: 0x10F000 of
		 * 0x110000 -> 0x1EF000 of 0x1F0000) */
		e = out + 4 + 32 * 9;
		used = rd32(e + 16);
		wr32(e + 8, LEAVE_KIB);
		wr32(e + 16, used + (LEAVE_KIB - LEAVE_NEW) * 1024U);
		/* no entry 14 (its 28 bytes of SETUP; +28..+31 stayed blank) */
		for (i = 4 + 32 * ENTRIES_OLD; i < FLASH_TABLE_BYTES; i++)
			out[i] = 0xFF;
		out[0] = ENTRIES_OLD;
	}
	return SLOT_TAB_OK;
}

uint32_t slot_table_build(uint32_t op, uint32_t running, const uint8_t *old, uint8_t *out)
{
	uint8_t *e;
	uint32_t i, r, used, gap;

	if (op == SLOT_TAB_RELOCATE || op == SLOT_TAB_BACK)
		return build_maint(op, running, old, out);
	if (op != SLOT_TAB_SETUP && op != SLOT_TAB_SWAP)
		return SLOT_TAB_E_OP;
	if (op == SLOT_TAB_SETUP && old[0] == ENTRIES_NEW)
		return SLOT_TAB_E_DONE;
	if (op == SLOT_TAB_SWAP && old[0] == ENTRIES_OLD)
		return SLOT_TAB_E_NOTSET;
	r = op == SLOT_TAB_SETUP ? check_layout(old, ENTRIES_OLD, LEAVE_KIB) :
		check_layout(old, ENTRIES_NEW, LEAVE_NEW);
	if (r != SLOT_TAB_OK)
		return r;
	/* the entry named PROG is the slot that runs (and so a slot of ours) */
	if (slot_table_find(old, "PROG") != running || (running != SLOT_A && running != SLOT_B))
		return SLOT_TAB_E_RUNNING;
	for (i = 0; i < FLASH_TABLE_BYTES; i++)
		out[i] = old[i];
	if (op == SLOT_TAB_SWAP) {
		e = out + 4 + 32 * 6;
		name_set(e, name_is(e, "PROG") ? "PROGB" : "PROG");
		e = out + 4 + 32 * 14;
		name_set(e, name_is(e, "PROG") ? "PROGB" : "PROG");
		return SLOT_TAB_OK;
	}
	/* SETUP: LEAVE ends at SLOT_B; its used bytes keep their distance to
	 * the end (golden: 0x1EF000 of 0x1F0000 -> 0x10F000 of 0x110000).
	 * Only where that is exact both ways (more used than the shortened
	 * size): BACK adds the difference again (plan 14 review) */
	e = out + 4 + 32 * 9;
	used = rd32(e + 16);
	if (used <= LEAVE_NEW * 1024U)
		return SLOT_TAB_E_LEAVE;
	gap = LEAVE_KIB * 1024U - used;
	used = LEAVE_NEW * 1024U - gap;
	wr32(e + 8, LEAVE_NEW);
	wr32(e + 16, used);
	/* entry 14: bytes +0..+27 of the PROG entry (attributes, reserved
	 * size, used bytes, the vendor's +20..+27), the name PROGB and the
	 * offset SLOT_B; its +28..+31 (a 16th entry's flag) stay blank */
	e = out + 4 + 32 * 14;
	for (i = 0; i < 28; i++)
		e[i] = out[4 + 32 * 6 + i];
	name_set(e, "PROGB");
	wr32(e + 12, SLOT_B);
	out[0] = ENTRIES_NEW;
	return SLOT_TAB_OK;
}

const char *slot_tab_err_name(uint32_t e)
{
	static const char *const names[] = {
		"ok", "op", "count", "names", "layout", "tail", "running", "done", "notset",
		"sector", "stock", "leave",
	};

	return e < sizeof(names) / sizeof(names[0]) ? names[e] : "?";
}

/* ---- trial record ------------------------------------------------------------------- */

/* CRC32 (zlib) without a table: 12 bytes once per boot; plan 14 chains it
 * over a program slot, 4 KiB per main loop pass (slot.c) */
uint32_t slot_crc32(uint32_t crc, const uint8_t *p, uint32_t n)
{
	uint32_t c = ~crc, k;

	while (n--) {
		c ^= *p++;
		for (k = 0; k < 8; k++)
			c = c & 1 ? (c >> 1) ^ 0xEDB88320U : c >> 1;
	}
	return ~c;
}

static uint32_t crc32_small(const uint8_t *p, uint32_t n)
{
	return slot_crc32(0, p, n);
}

void slot_trial_header(uint8_t *out, uint32_t slot, uint32_t gen, uint32_t hand)
{
	wr32(out, hand ? SLOT_TRIAL_MAGIC_HAND : SLOT_TRIAL_MAGIC);
	wr32(out + 4, slot);
	wr32(out + 8, gen);
	wr32(out + 12, crc32_small(out, 12));
}

/* A power loss while a word is programmed leaves some of its bits
 * cleared: the header then fails its CRC (damaged: it was written before
 * the table swap, so no trial started), a mark, confirmation or close
 * word with any bit cleared counts as written. */
void slot_trial_parse(const uint8_t *rec, struct slot_trial *t)
{
	uint32_t i, blank = 1;

	t->state = SLOT_TRIAL_NONE;
	t->slot = t->gen = t->marks = t->hand = 0;
	for (i = 0; i < 16; i++)
		if (rec[i] != 0xFF)
			blank = 0;
	if (blank)
		return;
	if ((rd32(rec) != SLOT_TRIAL_MAGIC && rd32(rec) != SLOT_TRIAL_MAGIC_HAND) ||
	    rd32(rec + 12) != crc32_small(rec, 12)) {
		t->state = SLOT_TRIAL_DAMAGED;
		return;
	}
	t->hand = rd32(rec) == SLOT_TRIAL_MAGIC_HAND;
	t->slot = rd32(rec + 4);
	t->gen = rd32(rec + 8);
	for (i = 0; i < SLOT_TRIAL_MARKS; i++)
		if (rec[SLOT_TRIAL_MARK_AT + i] != 0xFF)
			t->marks++;
	if (rd32(rec + SLOT_TRIAL_CLOSE_AT) != 0xFFFFFFFFU)
		t->state = SLOT_TRIAL_CLOSED;
	else if (rd32(rec + SLOT_TRIAL_CONF_AT) != 0xFFFFFFFFU)
		t->state = SLOT_TRIAL_CONFIRMED;
	else
		t->state = SLOT_TRIAL_OPEN;
}

uint32_t slot_trial_action(const struct slot_trial *t, uint32_t running)
{
	if (t->state != SLOT_TRIAL_OPEN)
		return SLOT_ACT_NONE;
	if (t->slot != running)
		return SLOT_ACT_CLOSE;	/* power loss between record and swap, a revert, a failed swap */
	return t->marks >= SLOT_TRIAL_BOOTS ? SLOT_ACT_REVERT : SLOT_ACT_COUNT;
}

const char *slot_trial_name(uint32_t state)
{
	static const char *const names[] = { "none", "damaged", "open", "confirmed", "closed" };

	return state < sizeof(names) / sizeof(names[0]) ? names[state] : "?";
}

uint32_t slot_notes_has(const uint8_t *notes, uint32_t slot)
{
	uint32_t i;

	for (i = 0; i < SLOT_NOTES; i++)
		if (rd32(notes + 4 * i) == slot)
			return 1;
	return 0;
}

uint32_t slot_notes_used(const uint8_t *notes)
{
	uint32_t i;

	for (i = 0; i < SLOT_NOTES && rd32(notes + 4 * i) != 0xFFFFFFFFU; i++)
		;
	return i;
}
