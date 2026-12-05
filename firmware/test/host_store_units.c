/*
 * host_store_units.c: the settings store on the build host.
 *
 *   - store_crc32 against the zlib check values
 *   - settings records: encode, decode, defaults, out of range fields,
 *     another version, versions 1 to 3 loading into version 4; plan 24:
 *     the fixed sizes, version 12 (10 alarms, in use and the snooze, the
 *     holiday's 10 bits) round trip, its out of range alarm fields, version
 *     11 and older records migrating with every field kept, store_find
 *   - app/store.c on a simulated NOR flash (program only clears bits,
 *     erase sets a 4 KiB sector to 0xFF): open, append, the ring over
 *     the 4 sectors and around again
 *   - power cuts: for each of 70 appends (the ring wraps once, every
 *     sector is erased at least once) the power is cut after every byte
 *     of the erase (0..4096) and of the page write (0..256): the store
 *     opened afterwards must give the old or the new record (the new one
 *     when the write completed), and appends after the cut must work.
 *     Then 20,000 cuts at random points that leave every unfinished byte
 *     in a random state between old and new (erase: some bits set,
 *     program: some bits cleared). Then a write whose read back fails
 *     and an erase that fails: the old record survives, the next page or
 *     sector is used
 *   - save schedule and wear: 48 simulated hours of key presses in
 *     bursts and quiet periods, checked once a second as the target
 *     does: never two writes within 30 s, none sooner than 5 s after a
 *     change, the last change always saved; erases per sector
 *   - platform/flash.c with stage 1 stubbed: erase and write outside the
 *     store region, unaligned, or without the erase path patch are
 *     refused before any stage 1 call; IRQs are off at the CPU and in
 *     0x401000 during every stage 1 call and restored after; a failed
 *     read back is reported; reads anywhere in the chip, in 1 KiB
 *     chunks, unaligned (also across the VOICE region's ends); the VOICE
 *     range check of plan 15 (its writers and the helper's read exception
 *     in test/host_slot.c group 11)
 *   - plan 11 (platform/slottab.c, flash.c): the file table SETUP and SWAP
 *     on the golden table as our install leaves it (exact bytes, every
 *     other byte unchanged, entries that do not overlap, the result read
 *     by app/assets.c), every refusal (another count, name, offset, size,
 *     tail, running slot, already set up, not set up); flash.c's slot
 *     guard (nothing before flash_slots_set, only the inactive slot, never
 *     the running slot, the stock program, a BOARD copy, the table; set
 *     once; slot A or B running; the stock installed into a slot of
 *     ours), the trial sector, flash_table_rewrite (only sector 0x6000
 *     changes, the copy at 0x7000 and stage 1 never; refused tables and
 *     sectors without any stage 1 call; write and verify failures; the
 *     stock entries check); the trial record (states, the boot decision,
 *     power cuts at every byte and bit of the header and of the words,
 *     change notes)
 *   - plan 14 (platform/slottab.c): RELOCATE (the golden names to ours,
 *     byte for byte the table the stock updater leaves a virgin unit) and
 *     BACK (every table of ours, 14 or 15 entries, slot A or B running, to
 *     the golden table byte for byte), every refusal; flash.c of a normal
 *     build refuses both before any stage 1 call
 * Exit code 0 when everything passes.
 */
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* ---- platform/flash.c with stage 1 replaced ------------------------------------------ */

#define STAGE1_H
#define FLASH_HOST
#define S1_THUNK_LIT 0x008011C4U
#define R_IRQ_MASK   0x00401000U

static uint32_t fake_irq_mask = 0x00180000U, fake_thunk = 0x00805011U, fake_other;
static uint32_t cpsr_i, crit_depth;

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
static uint32_t s1_reads, s1_writes, s1_erases, s1_bad_irq, s1_fail_writes, s1_fail_erases;
static uint32_t s1_corrupt_write;	/* program leaves this many bytes unchanged */
static uint32_t max_read_pages;

static uint32_t s1_clears_i = 1;

static void s1_check_irq(void)
{
	if (!cpsr_i || fake_irq_mask != 0)
		s1_bad_irq++;
	if (s1_clears_i)
		cpsr_i = 0;		/* stage 1 boot_print may clear CPSR I */
}

static uint32_t s1_hw_flash_read_pages(uint32_t page, void *buf, uint32_t n)
{
	s1_check_irq();
	s1_reads++;
	if (n > max_read_pages)
		max_read_pages = n;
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
	for (i = s1_corrupt_write; i < n * 256U; i++)
		chip[page * 256U + i] &= b[i];
	return 1;
}

static uint32_t s1_hw_flash_erase_4k(uint32_t sector)
{
	s1_check_irq();
	s1_erases++;
	if (s1_fail_erases) {
		s1_fail_erases--;
		return 0;
	}
	memset(chip + sector * 4096U, 0xFF, 4096);
	return 1;
}

#include "platform.h"
#include "app.h"
#include "audio.h"

const struct irq_patch upd_thunk_patch = { S1_THUNK_LIT, 0x00209E19U, 0x00805011U };

static uint64_t fake_us;
static uint32_t events_posted, last_ev_aux, last_ev_arg;

uint32_t crit_enter(void)
{
	uint32_t old = cpsr_i ? CPSR_I : 0;

	cpsr_i = 1;
	crit_depth++;
	return old;
}

void crit_exit(uint32_t saved)
{
	cpsr_i = saved & CPSR_I ? 1 : 0;
}

uint64_t uptime_us(void) { return fake_us += 7; }
void wdt_feed(void) { }
void ev_register(uint16_t type, ev_handler fn) { (void)type; (void)fn; }
void log_printf(const char *fmt, ...) { (void)fmt; }

int ev_post(uint16_t type, uint16_t aux, uint32_t arg)
{
	if (type == EV_FLASH) {
		events_posted++;
		last_ev_aux = aux;
		last_ev_arg = arg;
	}
	return 0;
}

#include "../platform/flash.c"

/* ---- checks --------------------------------------------------------------------------- */

static int failures, checks;

#define CHECK(cond, ...) do {						\
	checks++;							\
	if (!(cond)) {							\
		failures++;						\
		printf("FAIL %s:%d: ", __FILE__, __LINE__);		\
		printf(__VA_ARGS__);					\
		printf("\n");						\
	}								\
} while (0)

static uint32_t rng = 12345;

static uint32_t rnd(void)
{
	rng ^= rng << 13;
	rng ^= rng >> 17;
	rng ^= rng << 5;
	return rng;
}

static void test_crc(void)
{
	CHECK(store_crc32(0, "123456789", 9) == 0xCBF43926U, "CRC32 check value");
	CHECK(store_crc32(0, "", 0) == 0, "CRC32 of nothing");
	CHECK(store_crc32(store_crc32(0, "1234", 4), "56789", 5) == 0xCBF43926U,
	      "CRC32 in two parts");
}

/* the period choice of D9: minute of the day m, the night from f to t */
static uint32_t night_at(uint32_t f, uint32_t t, uint32_t known, uint32_t m, uint32_t on)
{
	struct settings s;

	settings_default(&s);
	s.bright_auto = (uint8_t)on;
	s.night_from = (uint16_t)f;
	s.night_to = (uint16_t)t;
	return bright_is_night(&s, known, m);
}

/* plan 17: settings version 9, the volumes on the 0.5 dB curve; a record
 * of version 8 or older converts them from the vendor curve, once */
static void test_settings_v9(const struct settings *d)
{
	static const uint8_t olds[] = { 0, 1, 2, 3, 12, 15, 44, 80, 100 };
	static const uint8_t news[] = { 0, 1, 1, 4, 32, 39, 64, 87, 100 };
	static const uint8_t vers[] = { 7, 6, 2, 1 };
	static const uint32_t lens[] = { SETTINGS_V7_BYTES, SETTINGS_V6_BYTES, SETTINGS_V2_BYTES,
					 SETTINGS_V1_BYTES };
	struct settings s, r, r2;
	uint8_t b[SETTINGS_BYTES], b2[SETTINGS_BYTES];
	uint32_t i;

	CHECK(SETTINGS_VERSION == 12, "settings version 12");
	for (i = 0; i < sizeof(olds); i++)
		CHECK(aud_vol_from_v8(olds[i]) == news[i], "old volume %u -> %u (%u)", olds[i], news[i],
		      aud_vol_from_v8(olds[i]));
	/* version 8: the main volume and both alarm volumes */
	s = *d;
	s.volume = 12;
	s.alarm[0].on = 1;
	s.alarm[0].vol = 15;
	s.alarm[1].vol = 80;
	settings_encode(&s, b);
	b[0] = 8;
	CHECK(settings_decode(b, SETTINGS_V9_BYTES, &r) == 0 && r.volume == 32 && r.alarm[0].vol == 39 &&
	      r.alarm[1].vol == 87 && r.alarm[0].on && r.bright == s.bright,
	      "version 8 record: volume 12, alarms 15 and 80 load as 32, 39 and 87 (%u %u %u)",
	      r.volume, r.alarm[0].vol, r.alarm[1].vol);
	/* saved as version 12, loaded again: not converted twice */
	CHECK(settings_encode(&r, b2) == SETTINGS_BYTES && b2[0] == 12 && b2[8] == 32 &&
	      b2[SETTINGS_V5_BYTES + 5] == 39 && b2[SETTINGS_V5_BYTES + ALARM_BYTES + 5] == 87,
	      "saved as version 12 with 32, 39 and 87");
	CHECK(settings_decode(b2, SETTINGS_BYTES, &r2) == 0 && !memcmp(&r2, &r, sizeof(r)),
	      "the version 12 record loads as it is (not converted again)");
	/* version 9 (44 bytes) with the old numbers: kept; version 10 too */
	b[0] = 9;
	CHECK(settings_decode(b, SETTINGS_V9_BYTES, &r) == 0 && r.volume == 12 && r.alarm[0].vol == 15 &&
	      r.alarm[1].vol == 80, "version 9 record: 12, 15 and 80 kept");
	b[0] = 10;
	CHECK(settings_decode(b, SETTINGS_V9_BYTES, &r) == -1, "version 10 with 44 bytes: -1");
	b[0] = 9;
	CHECK(settings_decode(b, SETTINGS_V10_BYTES, &r) == -1, "version 9 with 54 bytes: -1");
	/* 0 stays 0, 100 stays 100 */
	s.volume = 0;
	s.alarm[0].vol = 100;
	s.alarm[1].vol = 1;
	settings_encode(&s, b);
	b[0] = 8;
	CHECK(settings_decode(b, SETTINGS_V9_BYTES, &r) == 0 && r.volume == 0 && r.alarm[0].vol == 100 &&
	      r.alarm[1].vol == 1, "version 8: 0, 100 and 1 stay");
	/* older versions convert too (the fields they hold) */
	s.volume = 44;
	s.alarm[0].vol = 15;
	s.alarm[1].vol = 80;
	for (i = 0; i < sizeof(vers); i++) {
		settings_encode(&s, b);
		b[0] = vers[i];
		CHECK(settings_decode(b, lens[i], &r) == 0 && r.volume == (vers[i] >= 2 ? 64 : 55) &&
		      r.alarm[0].vol == 39 && r.alarm[1].vol == (vers[i] >= 6 ? 87 : 39),
		      "version %u record: volume %u, alarms %u %u", vers[i], r.volume, r.alarm[0].vol,
		      r.alarm[1].vol);
	}
	/* an out of range volume: the default, converted as well (the unit played it) */
	settings_encode(&s, b);
	b[0] = 8;
	b[8] = 101;
	CHECK(settings_decode(b, SETTINGS_V9_BYTES, &r) == 1 && r.volume == 55,
	      "version 8, volume 101: the default 30, converted (55)");
	b[0] = 9;
	CHECK(settings_decode(b, SETTINGS_V9_BYTES, &r) == 1 && r.volume == SETTINGS_VOLUME_DEFAULT,
	      "version 9, volume 101: the default");
	b[0] = 10;
	b[48] = 3;		/* the default mask 0x3FF of version 12 would be out of range in 10 and 11 */
	CHECK(settings_decode(b, SETTINGS_V10_BYTES, &r) == 1 && r.volume == SETTINGS_VOLUME_DEFAULT,
	      "version 10, volume 101: the default");
	b[0] = 11;
	CHECK(settings_decode(b, SETTINGS_V11_BYTES, &r) == 1 && r.volume == SETTINGS_VOLUME_DEFAULT,
	      "version 11, volume 101: the default");
	b[0] = 12;
	CHECK(settings_decode(b, SETTINGS_BYTES, &r) == 1 && r.volume == SETTINGS_VOLUME_DEFAULT,
	      "version 12, volume 101: the default");
}

/* plan 23: settings version 11, auto connect; version 10 and older records load it on */
static void test_settings_v11(const struct settings *d)
{
	struct settings s, r;
	uint8_t b[SETTINGS_BYTES];
	uint32_t v;

	CHECK(d->auto_connect == 1, "defaults: auto connect on");
	s = *d;
	s.auto_connect = 0;
	s.loudness = 1;
	CHECK(settings_encode(&s, b) == SETTINGS_BYTES && b[0] == 12 && b[53] == 1 && b[54] == 0,
	      "version 12 encode: auto connect at byte 54 as in version 11");
	CHECK(settings_decode(b, SETTINGS_BYTES, &r) == 0 && r.auto_connect == 0 && !memcmp(&r, &s, sizeof(r)),
	      "version 12 round trip: auto connect off kept");
	b[0] = 11;
	b[48] = 3;		/* version 11's mask is 1..3 (the default 0x3FF of version 12 is not) */
	CHECK(settings_decode(b, SETTINGS_V11_BYTES, &r) == 0 && r.auto_connect == 0 && r.loudness == 1,
	      "version 11 record (55 bytes): auto connect off kept");
	s.auto_connect = 1;
	settings_encode(&s, b);
	CHECK(settings_decode(b, SETTINGS_BYTES, &r) == 0 && r.auto_connect == 1, "version 12: auto connect on kept");
	/* older records (a stored one at the boot, or a backup through SETTINGS LOAD): auto connect on */
	s.auto_connect = 0;
	settings_encode(&s, b);
	b[0] = 10;
	b[48] = 3;
	CHECK(settings_decode(b, SETTINGS_V10_BYTES, &r) == 0 && r.auto_connect == 1 && r.loudness == 1 &&
	      r.bright == s.bright, "version 10 record (54 bytes): auto connect on, the rest as stored");
	for (v = 9; v >= 8; v--) {
		b[0] = (uint8_t)v;
		CHECK(settings_decode(b, SETTINGS_V9_BYTES, &r) == 0 && r.auto_connect == 1,
		      "version %u record: auto connect on", (unsigned)v);
	}
	b[0] = 7;
	CHECK(settings_decode(b, SETTINGS_V7_BYTES, &r) == 0 && r.auto_connect == 1, "version 7 record: auto connect on");
	/* wrong lengths, an out of range value */
	b[0] = 11;
	CHECK(settings_decode(b, SETTINGS_V10_BYTES, &r) == -1, "version 11 with 54 bytes: -1");
	b[0] = 10;
	CHECK(settings_decode(b, SETTINGS_V11_BYTES, &r) == -1, "version 10 with 55 bytes: -1");
	b[0] = 11;
	CHECK(settings_decode(b, SETTINGS_BYTES, &r) == -1, "version 11 with 120 bytes: -1");
	settings_encode(&s, b);
	b[54] = 2;
	CHECK(settings_decode(b, SETTINGS_BYTES, &r) == 1 && r.auto_connect == 1 && r.loudness == 1,
	      "version 12, auto connect 2: the default (on), counted");
}

/* plan 21: settings version 10, the holiday, the visualiser, the face and loudness */
static void test_settings_v10(const struct settings *d)
{
	struct settings s, r;
	uint8_t b[SETTINGS_BYTES], v9[SETTINGS_V9_BYTES];
	uint32_t i;

	CHECK(!d->holiday_from && !d->holiday_to && d->holiday_mask == HOLIDAY_ALL && d->vis_style == 0 &&
	      d->vis_rainbow == 0 && d->face == 0 && d->night_face == 0 && d->loudness == 0,
	      "defaults: no holiday (mask all 10), style 0, clock colour, face 0, night face off, loudness off");
	s = *d;
	s.holiday_from = 9500;
	s.holiday_to = 9512 + 256;
	s.holiday_mask = 2;
	s.vis_style = 5;
	s.vis_rainbow = 1;
	s.face = 4;
	s.night_face = 1;
	s.loudness = 1;
	s.music_anim = MUSIC_VIS;
	CHECK(settings_encode(&s, b) == SETTINGS_BYTES && b[0] == 12 && b[12] == 2 && b[44] == (9500 & 255) &&
	      b[45] == 9500 >> 8 && b[46] == (9768 & 255) && b[47] == 9768 >> 8 && b[48] == 2 &&
	      b[49] == 5 && b[50] == 1 && b[51] == 4 && b[52] == 1 && b[53] == 1 && b[119] == 0,
	      "version 12 encode: the plan 21 fields at bytes 44 to 53, music_anim 2 at byte 12");
	CHECK(settings_decode(b, SETTINGS_BYTES, &r) == 0 && !memcmp(&r, &s, sizeof(r)),
	      "version 12 round trip with the plan 21 fields");
	b[0] = 10;
	CHECK(settings_decode(b, SETTINGS_V10_BYTES, &r) == 0 && !memcmp(&r, &s, sizeof(r)),
	      "version 10 record (54 bytes): the plan 21 fields as stored");
	b[0] = 12;
	/* versions 9 and 8 (44 bytes): the new fields default, the rest as before */
	memcpy(v9, b, sizeof(v9));
	v9[12] = 1;
	for (i = 9; i >= 8; i--) {
		v9[0] = (uint8_t)i;
		CHECK(settings_decode(v9, SETTINGS_V9_BYTES, &r) == 0 && r.holiday_from == 0 &&
		      r.holiday_to == 0 && r.holiday_mask == HOLIDAY_ALL && r.vis_style == 0 && r.vis_rainbow == 0 &&
		      r.face == 0 && r.night_face == 0 && r.loudness == 0 && r.music_anim == 1 &&
		      r.bright == s.bright && r.mode == s.mode,
		      "version %u record: plan 21 fields default", (unsigned)i);
	}
	/* music_anim 2 is version 10 only */
	v9[0] = 9;
	v9[12] = 2;
	CHECK(settings_decode(v9, SETTINGS_V9_BYTES, &r) == 1 && r.music_anim == 0,
	      "version 9, music_anim 2: default, counted");
	b[12] = 3;
	CHECK(settings_decode(b, SETTINGS_BYTES, &r) == 1 && r.music_anim == 0,
	      "version 12, music_anim 3: default, counted");
	/* out of range fields default one by one (the holiday as a whole) */
	{
		static const struct { uint32_t at, v; } bad[] = {
			{ 48, 0 }, { 119, 4 }, { 119, 0x80 }, { 49, 12 }, { 50, 2 }, { 51, 6 }, { 52, 2 },
			{ 53, 2 },
		};

		for (i = 0; i < sizeof(bad) / sizeof(bad[0]); i++) {
			settings_encode(&s, b);
			b[bad[i].at] = (uint8_t)bad[i].v;
			CHECK(settings_decode(b, SETTINGS_BYTES, &r) == 1 && r.holiday_from == s.holiday_from &&
			      r.music_anim == MUSIC_VIS, "byte %u = %u: one field defaults, counted",
			      (unsigned)bad[i].at, (unsigned)bad[i].v);
		}
	}
	settings_encode(&s, b);
	b[48] = 0;
	settings_decode(b, SETTINGS_BYTES, &r);
	CHECK(r.holiday_mask == HOLIDAY_ALL && r.vis_style == 5 && r.face == 4, "mask 0: all, the others kept");
	/* plan 24: a version 11 record's mask is 1..3 (2 alarms); 4 was out of range there */
	settings_encode(&s, b);
	b[0] = 11;
	b[48] = 4;
	CHECK(settings_decode(b, SETTINGS_V11_BYTES, &r) == 1 && r.holiday_mask == HOLIDAY_ALL &&
	      r.holiday_from == 9500, "version 11, mask 4: the default, counted");
	b[48] = 3;
	CHECK(settings_decode(b, SETTINGS_V11_BYTES, &r) == 0 && r.holiday_mask == HOLIDAY_ALL,
	      "version 11, mask 3 (both alarms: every alarm then): every alarm now (0x3FF)");
	b[48] = 1;
	CHECK(settings_decode(b, SETTINGS_V11_BYTES, &r) == 0 && r.holiday_mask == 1, "version 11, mask 1: alarm 1");
	b[48] = 2;
	CHECK(settings_decode(b, SETTINGS_V11_BYTES, &r) == 0 && r.holiday_mask == 2, "version 11, mask 2: alarm 2");
	b[0] = 10;
	b[48] = 3;
	CHECK(settings_decode(b, SETTINGS_V10_BYTES, &r) == 0 && r.holiday_mask == HOLIDAY_ALL,
	      "version 10, mask 3: every alarm (0x3FF)");
	settings_encode(&s, b);
	b[49] = 12;
	b[51] = 9;
	CHECK(settings_decode(b, SETTINGS_BYTES, &r) == 2 && r.vis_style == 0 && r.face == 0 &&
	      r.vis_rainbow == 1 && r.night_face == 1, "style 12 and face 9: both default, counted twice");
	/* the holiday: both 0, from <= to; from 0 with a to, a to before the from, to 0: refused as a whole */
	settings_encode(&s, b);
	b[44] = b[45] = b[46] = b[47] = 0;
	CHECK(settings_decode(b, SETTINGS_BYTES, &r) == 0 && !r.holiday_from && !r.holiday_to &&
	      r.holiday_mask == 2, "no holiday (0, 0): fine, the mask kept");
	b[46] = 5;
	CHECK(settings_decode(b, SETTINGS_BYTES, &r) == 1 && !r.holiday_from && !r.holiday_to,
	      "from 0, to 5: no holiday, counted");
	settings_encode(&s, b);
	b[46] = b[47] = 0;
	CHECK(settings_decode(b, SETTINGS_BYTES, &r) == 1 && !r.holiday_from && !r.holiday_to,
	      "from set, to 0: no holiday, counted");
	settings_encode(&s, b);
	b[46] = (uint8_t)(9499 & 255);
	b[47] = 9499 >> 8;
	CHECK(settings_decode(b, SETTINGS_BYTES, &r) == 1 && !r.holiday_from && !r.holiday_to,
	      "to before from: no holiday, counted");
	settings_encode(&s, b);
	b[46] = b[44];
	b[47] = b[45];
	CHECK(settings_decode(b, SETTINGS_BYTES, &r) == 0 && r.holiday_from == 9500 && r.holiday_to == 9500,
	      "one day (from = to): fine");
	/* the face to show (pure): the night flag needs automatic brightness and the night */
	settings_default(&s);
	s.face = 3;
	s.night_face = 1;
	s.bright_auto = 1;			/* night 22:00 to 07:00 */
	CHECK(face_show(&s, 1, 23 * 60) == FACE_NIGHT && face_show(&s, 1, 3 * 60) == FACE_NIGHT &&
	      face_show(&s, 1, 12 * 60) == 3 && face_show(&s, 1, 7 * 60) == 3 &&
	      face_show(&s, 1, 22 * 60 - 1) == 3 && face_show(&s, 1, 22 * 60) == FACE_NIGHT,
	      "night face: at night with the flag and automatic brightness, else the chosen face");
	CHECK(face_show(&s, 0, 23 * 60) == 3, "night face: time not known: the chosen face");
	s.bright_auto = 0;
	CHECK(face_show(&s, 1, 23 * 60) == 3, "night face: no automatic brightness: the chosen face");
	s.bright_auto = 1;
	s.night_face = 0;
	CHECK(face_show(&s, 1, 23 * 60) == 3, "night flag off: the chosen face at night");
	s.face = FACE_NIGHT;
	CHECK(face_show(&s, 1, 12 * 60) == FACE_NIGHT, "face 5 chosen: shown by day too");
	s.loudness = 1;
	CHECK(loudness_on(&s) == 1 && loudness_on(d) == 0, "loudness accessor");
}

/* plan 24: settings version 12, 10 alarms with in use and the snooze, the holiday's 10 bits;
 * version 11 and older records migrate (alarms 1 and 2 in use, 9 min, no limit; 3..10 free) */
static void test_settings_v12(const struct settings *d)
{
	struct settings s, r, w;
	uint8_t b[SETTINGS_BYTES], v11[SETTINGS_V11_BYTES], b2[SETTINGS_BYTES];
	uint32_t i, ok;

	/* the defaults */
	for (i = ok = 0; i < ALARMS; i++)
		ok += !d->alarm[i].on && d->alarm[i].snooze == 9 && alarm_times(&d->alarm[i]) == 0 &&
		      alarm_used(&d->alarm[i]) == (i < 2) && d->alarm[i].hour == (i == 1 ? 9 : 7) &&
		      d->alarm[i].days == (i == 1 ? 0x60 : 0x1F) && d->alarm[i].sound == ALARM_SOUND_DEFAULT &&
		      d->alarm[i].vol == ALARM_VOL_DEFAULT && !d->alarm[i].min;
	CHECK(ok == ALARMS && ALARMS == 10 && d->holiday_mask == 0x3FF,
	      "defaults: 10 alarms off, 1 and 2 in use, 3..10 free (07:00 Monday to Friday), 9 min snooze, "
	      "no limit; the holiday mask all 10");
	/* a full record: every alarm different, the snooze fields, the mask's bits 8 and 9 */
	s = *d;
	for (i = 0; i < ALARMS; i++) {
		s.alarm[i].on = (uint8_t)(i & 1);
		s.alarm[i].hour = (uint8_t)(i + 5);
		s.alarm[i].min = (uint8_t)(i * 6 + 1);
		s.alarm[i].days = (uint8_t)(0x7F - i);
		s.alarm[i].sound = (uint8_t)(i + 1);
		s.alarm[i].vol = (uint8_t)(i * 10 + 3);
		s.alarm[i].use = (uint8_t)((i % 16) << 4 | ALARM_USED);
		s.alarm[i].snooze = (uint8_t)(i * 6 + 1);
	}
	s.alarm[9].snooze = 60;
	s.alarm[9].use = 15 << 4 | ALARM_USED;
	s.alarm[4].on = 0;
	s.alarm[4].use = 0;			/* a free one */
	s.alarm[4].snooze = 0;			/* snooze off */
	s.holiday_from = 9500;
	s.holiday_to = 9510;
	s.holiday_mask = 0x305;			/* alarms 1, 3, 9 and 10 */
	CHECK(settings_encode(&s, b) == 120 && b[0] == 12 && b[13] == 0 && b[14] == 5 && b[19] == ALARM_USED &&
	      b[20] == 1 && b[21] == 1 && b[27] == (1 << 4 | ALARM_USED) && b[28] == 7 && b[55] == 0 &&
	      b[56] == 7 && b[57] == 13 && b[61] == (2 << 4 | ALARM_USED) && b[62] == 13 &&
	      b[55 + 2 * 8 + 6] == 0 && b[55 + 2 * 8 + 7] == 0 && b[111] == 1 && b[112] == 14 &&
	      b[113] == 55 && b[117] == (15 << 4 | ALARM_USED) && b[118] == 60 && b[48] == 5 && b[119] == 3 &&
	      b[54] == 1, "version 12 encode: alarms 1, 2 at 13..28, 3..10 at 55..118 (byte 6 in use and the "
	      "times, byte 7 the minutes), the mask's bits 8..15 at 119");
	CHECK(settings_decode(b, SETTINGS_BYTES, &r) == 0 && !memcmp(&r, &s, sizeof(r)) &&
	      settings_encode(&r, b2) == SETTINGS_BYTES && !memcmp(b, b2, SETTINGS_BYTES),
	      "version 12 round trip: every alarm, the snooze fields, the 10 bit mask");
	/* out of range: that alarm defaults (alarm 3: free, off), the others kept, counted once */
	{
		static const struct { uint32_t at, v; const char *what; } bad[] = {
			{ 55 + 8 + 6, 0x03, "byte 6 bit 1" }, { 55 + 8 + 6, 0x09, "byte 6 bit 3" },
			{ 55 + 8 + 7, 61, "61 min" }, { 55 + 8 + 7, 255, "255 min" }, { 55 + 8 + 6, 0x30, "on, not in use" },
			{ 55 + 8 + 1, 24, "hour 24" }, { 55 + 8 + 5, 101, "volume 101" },
		};

		for (i = ok = 0; i < sizeof(bad) / sizeof(bad[0]); i++) {
			settings_encode(&s, b);
			b[bad[i].at] = (uint8_t)bad[i].v;
			if (settings_decode(b, SETTINGS_BYTES, &r) == 1 && !memcmp(&r.alarm[3], &d->alarm[3], 8) &&
			    !alarm_used(&r.alarm[3]) && !memcmp(&r.alarm[2], &s.alarm[2], 8) &&
			    !memcmp(&r.alarm[4], &s.alarm[4], 8) && r.holiday_mask == s.holiday_mask)
				ok++;
			else
				CHECK(0, "alarm 4, %s: that alarm defaults, counted", bad[i].what);
		}
		CHECK(ok == sizeof(bad) / sizeof(bad[0]), "alarm 4 out of range (byte 6 bits 1..3, more than 60 min, "
		      "on but not in use, hour, volume): that alarm defaults (free, off), the rest kept, counted once");
	}
	settings_encode(&s, b);
	b[55 + 8 + 6] = 0;			/* off, free, any snooze: fine */
	b[55 + 8] = 0;
	CHECK(settings_decode(b, SETTINGS_BYTES, &r) == 0 && !r.alarm[3].on && !alarm_used(&r.alarm[3]),
	      "a free alarm that is off: fine");
	/* the holiday mask: 1..0x3FF */
	settings_encode(&s, b);
	b[48] = 0;
	b[119] = 2;
	CHECK(settings_decode(b, SETTINGS_BYTES, &r) == 0 && r.holiday_mask == 0x200, "mask 0x200 (alarm 10 only): fine");
	b[119] = 4;
	CHECK(settings_decode(b, SETTINGS_BYTES, &r) == 1 && r.holiday_mask == HOLIDAY_ALL && r.holiday_from == 9500,
	      "mask 0x400: the default (all), counted");
	b[48] = 0;
	b[119] = 0;
	CHECK(settings_decode(b, SETTINGS_BYTES, &r) == 1 && r.holiday_mask == HOLIDAY_ALL, "mask 0: the default, counted");

	/* migration: a version 11 record (55 bytes) loads with every field kept, alarms 1 and 2 in use
	 * with a 9 min snooze and no limit (their spare bytes ignored), 3..10 free; the record saved
	 * from it is version 12 with the same first 55 bytes but the version and the alarms' bytes 6, 7 */
	s = *d;
	s.bright = 11;
	s.mode = MODE_TEXT;
	s.hour12 = 1;
	s.hour_auto = 0;
	s.hour_rgb[0] = 0x12;
	s.hour_rgb[1] = 0x34;
	s.hour_rgb[2] = 0x56;
	s.minute_auto = 1;
	memset(s.minute_rgb, 0, 3);
	s.font = 2;
	s.anim_file = AS_ALARM;
	s.anim = 0x123;
	s.volume = 77;
	s.keyclick = 1;
	s.bt = 0;
	s.clock = 120;
	s.music_anim = MUSIC_VIS;
	s.alarm[0] = (struct alarm_rec){ 1, 6, 45, 0x1F, 8, 20, ALARM_USED, 9 };
	s.alarm[1] = (struct alarm_rec){ 1, 0, 0, 0, 0, 100, ALARM_USED, 9 };
	s.bright_auto = 1;
	s.night_bright = 3;
	s.night_from = 1300;
	s.night_to = 400;
	s.holiday_from = 9500;
	s.holiday_to = 9512;
	s.holiday_mask = 2;
	s.vis_style = 7;
	s.vis_rainbow = 1;
	s.face = 3;
	s.night_face = 1;
	s.loudness = 1;
	s.auto_connect = 0;
	settings_encode(&s, b);
	memcpy(v11, b, sizeof(v11));
	v11[0] = 11;
	v11[19] = 0xAA;				/* the old spare bytes: written 0, ignored when read */
	v11[20] = 0x55;
	v11[27] = v11[28] = 0;
	CHECK(settings_decode(v11, SETTINGS_V11_BYTES, &r) == 0 && !memcmp(&r, &s, sizeof(r)),
	      "version 11 record: every field kept, alarms 1 and 2 in use (9 min, no limit), 3..10 free");
	for (i = 2, ok = 0; i < ALARMS; i++)
		ok += !memcmp(&r.alarm[i], &d->alarm[i], sizeof(r.alarm[i])) && !alarm_used(&r.alarm[i]);
	CHECK(ok == 8 && alarm_used(&r.alarm[0]) && alarm_used(&r.alarm[1]) && r.alarm[0].snooze == 9 &&
	      !alarm_times(&r.alarm[0]) && r.holiday_mask == 2, "... alarms 3..10 at their defaults (free), the mask kept");
	settings_encode(&r, b2);
	v11[19] = ALARM_USED;
	v11[20] = 9;
	v11[27] = ALARM_USED;
	v11[28] = 9;
	CHECK(b2[0] == 12 && !memcmp(b2 + 1, v11 + 1, SETTINGS_V11_BYTES - 1) && b2[119] == 0,
	      "saved again: version 12, bytes 1..54 as the version 11 record (alarms' bytes 6, 7: in use, 9 min)");
	/* the same alarms in older versions: 10, 9, 7, 6 */
	{
		static const uint8_t vers[] = { 10, 9, 8, 7, 6 };
		static const uint32_t lens[] = { SETTINGS_V10_BYTES, SETTINGS_V9_BYTES, SETTINGS_V9_BYTES,
						 SETTINGS_V7_BYTES, SETTINGS_V6_BYTES };

		for (i = ok = 0; i < sizeof(vers); i++) {
			v11[0] = vers[i];
			settings_decode(v11, lens[i], &w);
			ok += w.alarm[0].on && w.alarm[0].hour == 6 && alarm_used(&w.alarm[0]) && w.alarm[0].snooze == 9 &&
			      alarm_used(&w.alarm[1]) && !alarm_used(&w.alarm[2]) && !alarm_used(&w.alarm[9]);
		}
		CHECK(ok == sizeof(vers), "versions 10 to 6: alarms 1 and 2 in use with the default snooze, 3..10 free");
	}
	v11[0] = 5;
	CHECK(settings_decode(v11, SETTINGS_V5_BYTES, &w) >= 0 && !memcmp(w.alarm, d->alarm, sizeof(w.alarm)),
	      "version 5: every alarm at its defaults (1 and 2 in use)");
	/* the lengths: version 12 only with 120 bytes, 11 only with 55 */
	v11[0] = 12;
	CHECK(settings_decode(v11, SETTINGS_V11_BYTES, &w) == -1, "version 12 with 55 bytes: -1");
	settings_encode(&s, b);
	b[0] = 13;
	CHECK(settings_decode(b, SETTINGS_BYTES, &w) == -1, "version 13 (a newer build's): -1");
	CHECK(settings_decode(b, 121, &w) == -1 && settings_decode(b, 119, &w) == -1, "121 and 119 bytes: -1");
}

/* plan 16 D9: settings version 8 (9 since plan 17), the automatic brightness */
static void test_settings_v8(const struct settings *d)
{
	struct settings s, r;
	uint8_t b[SETTINGS_BYTES];
	uint32_t i, cur;

	CHECK(!d->bright_auto && d->night_bright == 1 && d->night_from == 22 * 60 && d->night_to == 7 * 60,
	      "defaults: automatic brightness off, night level 1, 22:00 to 07:00");
	s = *d;
	s.bright_auto = 1;
	s.night_bright = 4;
	s.night_from = 23 * 60 + 15;
	s.night_to = 6 * 60 + 5;
	CHECK(settings_encode(&s, b) == SETTINGS_BYTES && b[0] == 12 && b[38] == 1 && b[39] == 4 &&
	      b[40] == (1395 & 255) && b[41] == 1395 >> 8 && b[42] == 365 - 256 && b[43] == 1,
	      "version 12 encode: the six bytes after the colours and the font");
	CHECK(settings_decode(b, SETTINGS_BYTES, &r) == 0 && !memcmp(&r, &s, sizeof(r)), "version 12 round trip");
	b[0] = 8;
	b[8] = 30;		/* the volume and the alarm volumes on the vendor curve */
	b[SETTINGS_V5_BYTES + 5] = b[SETTINGS_V5_BYTES + ALARM_BYTES + 5] = 15;
	r = s;
	r.volume = 55;
	r.alarm[0].vol = r.alarm[1].vol = 39;
	CHECK(settings_decode(b, SETTINGS_V9_BYTES, &s) == 0 && !memcmp(&r, &s, sizeof(r)),
	      "version 8 record: the same fields, the volumes converted");
	s = r;
	/* migration: a version 7 record (38 bytes) loads with the automatic brightness off */
	b[0] = 7;
	CHECK(settings_decode(b, SETTINGS_V7_BYTES, &r) == 0 && !r.bright_auto && r.night_bright == 1 &&
	      r.night_from == 1320 && r.night_to == 420 && r.bright == s.bright && r.font == s.font &&
	      r.hour_auto == s.hour_auto, "version 7 record: loads, automatic brightness at its defaults");
	CHECK(settings_decode(b, SETTINGS_V9_BYTES, &r) == -1, "version 7 with 44 bytes: -1");
	/* an older record too (version 6 from the same bytes, version 1) */
	b[0] = 6;
	CHECK(settings_decode(b, SETTINGS_V6_BYTES, &r) == 0 && !r.bright_auto && r.night_bright == 1 &&
	      r.night_from == 1320 && r.night_to == 420, "version 6 record: automatic brightness at its defaults");
	b[0] = 1;
	CHECK(settings_decode(b, SETTINGS_V1_BYTES, &r) == 0 && !r.bright_auto && r.night_bright == 1 &&
	      r.night_from == 1320 && r.night_to == 420, "version 1 record: automatic brightness at its defaults");
	/* out of range: the four fields default together, counted once */
	settings_encode(&s, b);
	b[38] = 2;
	CHECK(settings_decode(b, SETTINGS_BYTES, &r) == 1 && !r.bright_auto && r.night_bright == 1 &&
	      r.night_from == 1320 && r.night_to == 420, "auto flag 2: the four fields default, counted");
	settings_encode(&s, b);
	b[39] = 0;
	CHECK(settings_decode(b, SETTINGS_BYTES, &r) == 1 && !r.bright_auto, "night level 0: defaults, counted");
	b[39] = 16;
	CHECK(settings_decode(b, SETTINGS_BYTES, &r) == 1 && !r.bright_auto, "night level 16: defaults, counted");
	settings_encode(&s, b);
	b[40] = 1440 & 255;
	b[41] = 1440 >> 8;
	CHECK(settings_decode(b, SETTINGS_BYTES, &r) == 1 && r.night_from == 1320, "from 1440: defaults, counted");
	settings_encode(&s, b);
	b[43] = 6;
	CHECK(settings_decode(b, SETTINGS_BYTES, &r) == 1 && r.night_to == 420, "to 1536: defaults, counted");

	/* the period choice: night across midnight (22:00 to 07:00) */
	CHECK(night_at(1320, 420, 1, 1319, 1) == 0 && night_at(1320, 420, 1, 1320, 1) == 1 &&
	      night_at(1320, 420, 1, 1439, 1) == 1 && night_at(1320, 420, 1, 0, 1) == 1 &&
	      night_at(1320, 420, 1, 419, 1) == 1 && night_at(1320, 420, 1, 420, 1) == 0 &&
	      night_at(1320, 420, 1, 720, 1) == 0, "night 22:00 to 07:00: from inclusive, to exclusive");
	/* a night inside one day (01:00 to 05:00) */
	CHECK(night_at(60, 300, 1, 59, 1) == 0 && night_at(60, 300, 1, 60, 1) == 1 &&
	      night_at(60, 300, 1, 299, 1) == 1 && night_at(60, 300, 1, 300, 1) == 0 &&
	      night_at(60, 300, 1, 1380, 1) == 0, "night 01:00 to 05:00 inside one day");
	/* equal times: no night; auto off: no night; time not known: the day level */
	CHECK(night_at(600, 600, 1, 600, 1) == 0 && night_at(0, 0, 1, 0, 1) == 0 &&
	      night_at(1320, 420, 1, 1400, 0) == 0 && night_at(1320, 420, 0, 1400, 1) == 0,
	      "equal times, auto off, time unknown: no night");
	/* the extremes of the day */
	CHECK(night_at(0, 1, 1, 0, 1) == 1 && night_at(0, 1, 1, 1, 1) == 0 && night_at(1439, 0, 1, 1439, 1) == 1 &&
	      night_at(1439, 0, 1, 0, 1) == 0, "one minute nights at the edges of the day");

	/* levels */
	s = *d;
	s.bright = 9;
	s.night_bright = 2;
	s.bright_auto = 1;
	CHECK(bright_level(&s, 1, 23 * 60) == 2 && bright_level(&s, 1, 12 * 60) == 9 &&
	      bright_level(&s, 0, 23 * 60) == 9, "level: night 2, day 9, time unknown: day");
	s.bright_auto = 0;
	CHECK(bright_level(&s, 1, 23 * 60) == 9, "auto off: always the saved level");
	/* BRIGHT n while auto is on sets the level of the current period */
	s.bright_auto = 1;
	bright_set_level(&s, 1, 23 * 60, 5);
	CHECK(s.night_bright == 5 && s.bright == 9, "BRIGHT 5 at night: the night level, the day level kept");
	bright_set_level(&s, 1, 12 * 60, 11);
	CHECK(s.night_bright == 5 && s.bright == 11, "BRIGHT 11 by day: the day level, the night level kept");
	bright_set_level(&s, 0, 23 * 60, 12);
	CHECK(s.night_bright == 5 && s.bright == 12, "BRIGHT 12 without a clock: the day level");
	s.bright_auto = 0;
	bright_set_level(&s, 1, 23 * 60, 3);
	CHECK(s.night_bright == 5 && s.bright == 3, "auto off: BRIGHT sets the saved level as before");
	/* one level per step, up and down, from every start to every target, then it stays */
	for (cur = 1; cur <= 15; cur++) {
		for (i = 1; i <= 15; i++) {
			uint32_t x = cur, n = 0;

			while (x != i && n < 20) {
				uint32_t nx = bright_step_to(x, i);

				if (nx != x + 1 && nx + 1 != x)
					n = 99;
				x = nx;
				n++;
			}
			if (x != i || n != (cur > i ? cur - i : i - cur) || bright_step_to(x, i) != i) {
				CHECK(0, "stepping from %u to %u: %u steps", (unsigned)cur, (unsigned)i, (unsigned)n);
				return;
			}
		}
	}
	CHECK(1, "stepping: one level per step from every level to every level, then it stays");
}

static void test_settings(void)
{
	struct settings s, d, r;
	uint8_t b[SETTINGS_BYTES];
	uint32_t i;

	settings_default(&d);
	CHECK(d.bright == 6 && d.mode == MODE_CLOCK && !d.hour12 &&
	      d.anim_file == AS_MOVIE && !d.anim && d.volume == SETTINGS_VOLUME_DEFAULT &&
	      !d.keyclick, "defaults");
	CHECK(d.hour_auto == 1 && !d.hour_rgb[0] && !d.hour_rgb[1] && !d.hour_rgb[2] &&
	      d.minute_auto == 0 && d.minute_rgb[0] == 255 && d.minute_rgb[1] == 255 &&
	      d.minute_rgb[2] == 255 && d.font == 0, "defaults: hour auto, minute white, font 0");
	memset(&s, 0, sizeof(s));
	s.bright = 15;
	s.mode = MODE_TEXT;
	s.hour12 = 1;
	s.hour_rgb[0] = 0x12;
	s.hour_rgb[1] = 0x34;
	s.hour_rgb[2] = 0x56;
	s.minute_auto = 1;
	s.font = FACE_FONTS - 1;
	s.anim_file = AS_ALARM;
	s.anim = 0x1234;
	s.volume = 77;
	s.keyclick = 1;
	s.clock = 240;
	s.bright_auto = 1;
	s.night_bright = 3;
	s.night_from = 1320;
	s.night_to = 420;
	s.holiday_mask = HOLIDAY_ALL;
	CHECK(settings_encode(&s, b) == SETTINGS_BYTES && b[0] == SETTINGS_VERSION &&
	      b[8] == 77 && b[9] == 1 && b[11] == 240, "encode");
	CHECK(settings_decode(b, SETTINGS_BYTES, &r) == 0 && !memcmp(&r, &s, sizeof(r)),
	      "round trip");
	b[1] = 0;
	b[2] = MODE_COUNT;
	b[3] = 2;
	b[SETTINGS_V6_BYTES] = 2;
	CHECK(settings_decode(b, SETTINGS_BYTES, &r) == 4 && r.bright == d.bright &&
	      r.mode == d.mode && r.hour12 == d.hour12 && r.hour_auto == d.hour_auto &&
	      r.minute_auto == d.minute_auto && !memcmp(r.minute_rgb, d.minute_rgb, 3) &&
	      r.anim_file == AS_ALARM && r.anim == 0x1234, "4 fields out of range: defaults");
	b[1] = 16;
	b[5] = AS_NFILES;
	CHECK(settings_decode(b, SETTINGS_BYTES, &r) == 5 && r.anim_file == d.anim_file &&
	      r.anim == 0, "bad file: default animation");
	settings_encode(&s, b);
	b[0] = SETTINGS_VERSION + 1;
	CHECK(settings_decode(b, SETTINGS_BYTES, &r) == -1 && !memcmp(&r, &d, sizeof(r)),
	      "another version: -1 and the defaults");
	CHECK(settings_decode(b, SETTINGS_BYTES - 1, &r) == -1, "wrong length: -1");
	/* version 2 adds volume and key click; version 1 records (block 5)
	 * still load, the new fields at their defaults */
	settings_encode(&s, b);
	b[8] = 101;
	b[9] = 2;
	CHECK(settings_decode(b, SETTINGS_BYTES, &r) == 2 && r.volume == d.volume &&
	      r.keyclick == d.keyclick && r.bright == 15, "volume, key click out of range");
	settings_encode(&s, b);
	b[0] = 1;
	CHECK(settings_decode(b, SETTINGS_V1_BYTES, &r) == 0 && r.bright == 15 &&
	      r.mode == MODE_TEXT && r.anim == 0x1234 && d.volume == 55 && r.volume == 55 &&
	      r.keyclick == d.keyclick, "version 1 record: loaded, new fields default (the volume "
	      "default 55, the old 30 on the new curve, not converted again)");
	CHECK(settings_decode(b, SETTINGS_BYTES, &r) == -1, "version 1 with 10 bytes: -1");
	b[0] = 2;
	CHECK(settings_decode(b, SETTINGS_V1_BYTES, &r) == -1, "version 2 with 8 bytes: -1");
	/* version 3 adds bt (Bluetooth stage 2): default on; version 2 loads */
	CHECK(d.bt == 1, "bt default on");
	settings_encode(&s, b);
	b[0] = 2;
	CHECK(settings_decode(b, SETTINGS_V2_BYTES, &r) == 0 && r.volume == 85 && r.bt == 1,
	      "version 2 record: loaded, bt default, volume 77 converted (85)");
	CHECK(settings_decode(b, SETTINGS_V3_BYTES, &r) == -1, "version 2 with 11 bytes: -1");
	settings_encode(&s, b);
	b[10] = 2;
	CHECK(settings_decode(b, SETTINGS_BYTES, &r) == 1 && r.bt == 1, "bt out of range");
	/* version 4 adds clock (Bluetooth stage 4a): default 240; versions 3,
	 * 2 and 1 load with it */
	CHECK(d.clock == 240 && SETTINGS_CLOCK_DEFAULT == 240, "clock default 240 (D2)");
	settings_encode(&s, b);
	b[0] = 3;
	b[10] = 0;
	CHECK(settings_decode(b, SETTINGS_V3_BYTES, &r) == 0 && r.bt == 0 && r.volume == 85 &&
	      r.anim == 0x1234 && r.clock == 240, "version 3 record: loaded, clock default");
	CHECK(settings_decode(b, SETTINGS_BYTES, &r) == -1, "version 3 with 12 bytes: -1");
	b[0] = 2;
	CHECK(settings_decode(b, SETTINGS_V2_BYTES, &r) == 0 && r.bt == 1 && r.clock == 240,
	      "version 2 record: bt and clock default");
	b[0] = 1;
	CHECK(settings_decode(b, SETTINGS_V1_BYTES, &r) == 0 && r.bright == 15 &&
	      r.volume == 55 && r.bt == 1 && r.clock == 240,
	      "version 1 record: every newer field default");
	b[0] = SETTINGS_VERSION;
	CHECK(settings_decode(b, SETTINGS_V3_BYTES, &r) == -1, "version 9 with 11 bytes: -1");
	settings_encode(&s, b);
	b[11] = 120;
	CHECK(settings_decode(b, SETTINGS_BYTES, &r) == 0 && r.clock == 120,
	      "a stored 120 stays 120");
	b[11] = 200;
	CHECK(settings_decode(b, SETTINGS_BYTES, &r) == 1 && r.clock == 240 && r.bt == 0,
	      "clock 200 out of range: default");
	b[11] = 0;
	CHECK(settings_decode(b, SETTINGS_BYTES, &r) == 1 && r.clock == 240, "clock 0: default");
	/* version 5 adds music_anim (Bluetooth stage 4b): default 0 (the clock face) */
	CHECK(d.music_anim == 0 && SETTINGS_V5_BYTES == 13, "music_anim default 0, version 5: 13 bytes");
	s.music_anim = 1;
	CHECK(settings_encode(&s, b) == SETTINGS_BYTES && b[0] == SETTINGS_VERSION && b[11] == 240 &&
	      b[12] == 1, "encode: music_anim at byte 12");
	CHECK(settings_decode(b, SETTINGS_BYTES, &r) == 0 && !memcmp(&r, &s, sizeof(r)) &&
	      r.music_anim == 1, "round trip with music_anim");
	b[0] = 4;
	CHECK(settings_decode(b, SETTINGS_V4_BYTES, &r) == 0 && r.clock == 240 && r.volume == 85 &&
	      r.music_anim == 0, "version 4 record: loaded, music_anim default");
	CHECK(settings_decode(b, SETTINGS_V5_BYTES, &r) == -1, "version 4 with 13 bytes: -1");
	settings_encode(&s, b);
	b[0] = 5;
	CHECK(settings_decode(b, SETTINGS_V4_BYTES, &r) == -1, "version 5 with 12 bytes: -1");
	CHECK(settings_decode(b, SETTINGS_V5_BYTES, &r) == 0 && r.music_anim == 1 &&
	      !memcmp(r.alarm, d.alarm, 5) && !memcmp(&r.alarm[1], &d.alarm[1], 5) &&
	      !r.alarm[0].on && !r.alarm[1].on && r.alarm[0].vol == 39 && r.alarm[1].vol == 39,
	      "version 5 record: loaded, the alarms default (off; plan 12, test/host_alarm.c), "
	      "their volume 15 converted (39)");
	CHECK(settings_decode(b, SETTINGS_BYTES, &r) == -1, "version 5 with the full length: -1");
	b[12] = 2;
	CHECK(settings_decode(b, SETTINGS_V5_BYTES, &r) == 1 && r.music_anim == 0 && r.clock == 240,
	      "music_anim 2 out of range: default, counted");
	/* version 7 (plan 16 D2, D8): hour and minute colours and the font; a version 6
	 * record loads its clock colour (byte 4) as the hour colour */
	CHECK(SETTINGS_V6_BYTES == 29 && SETTINGS_V7_BYTES == 38 && SETTINGS_V9_BYTES == 44 &&
	      SETTINGS_V10_BYTES == 54 && SETTINGS_V11_BYTES == 55 && SETTINGS_BYTES == 120 &&
	      SETTINGS_BYTES <= STORE_PAYLOAD_MAX,
	      "version 6: 29 bytes, version 7: 38, versions 8 and 9: 44, version 10: 54, version 11: 55, "
	      "version 12: 120 (fixed numbers since plan 24, within the store's %u)", (unsigned)STORE_PAYLOAD_MAX);
	s.alarm[0].on = 1;
	s.alarm[0].hour = 6;
	s.alarm[0].min = 45;
	s.alarm[0].days = 0x1F;
	s.alarm[0].sound = 8;
	s.alarm[0].vol = 15;
	s.alarm[0].use = ALARM_USED;	/* plan 24: an alarm that is on is in use */
	CHECK(settings_encode(&s, b) == SETTINGS_BYTES && b[4] == 0 && b[29] == 0 && b[30] == 0x12 &&
	      b[31] == 0x34 && b[32] == 0x56 && b[33] == 1 && b[34] == 0 && b[35] == 0 &&
	      b[36] == 0 && b[37] == FACE_FONTS - 1, "encode: the colours and the font after the alarms");
	CHECK(settings_decode(b, SETTINGS_BYTES, &r) == 0 && !memcmp(&r, &s, sizeof(r)),
	      "round trip with colours, font and an alarm");
	b[0] = 6;
	b[4] = 3;
	CHECK(settings_decode(b, SETTINGS_V6_BYTES, &r) == 0 && !r.hour_auto &&
	      r.hour_rgb[0] == 0 && r.hour_rgb[1] == 255 && r.hour_rgb[2] == 0 && !r.minute_auto &&
	      r.minute_rgb[0] == 255 && r.minute_rgb[1] == 255 && r.minute_rgb[2] == 255 &&
	      r.font == 0 && r.alarm[0].on == 1 && r.alarm[0].min == 45 && r.bright == 15 &&
	      r.anim == 0x1234, "version 6, colour 3: hour green, minute white, font 0");
	CHECK(settings_decode(b, SETTINGS_V7_BYTES, &r) == -1, "version 6 with 38 bytes: -1");
	b[4] = 0;
	CHECK(settings_decode(b, SETTINGS_V6_BYTES, &r) == 0 && r.hour_auto == 1 &&
	      !r.hour_rgb[0] && !r.hour_rgb[1] && !r.hour_rgb[2] && !r.minute_auto,
	      "version 6, colour 0: hour auto");
	for (i = 1; i <= FACE_CLOCK_COLOURS; i++) {
		b[4] = (uint8_t)i;
		CHECK(settings_decode(b, SETTINGS_V6_BYTES, &r) == 0 && !r.hour_auto &&
		      !memcmp(r.hour_rgb, settings_preset_rgb(i), 3) && settings_hour_preset(&r) == i,
		      "version 6, colour %u: that preset", i);
	}
	b[4] = FACE_CLOCK_COLOURS + 1;
	CHECK(settings_decode(b, SETTINGS_V6_BYTES, &r) == 1 && r.hour_auto == 1,
	      "version 6, colour 7: out of range, hour auto, counted");
	b[0] = 5;
	b[4] = 2;
	CHECK(settings_decode(b, SETTINGS_V5_BYTES, &r) == 0 && !r.hour_auto &&
	      !memcmp(r.hour_rgb, settings_preset_rgb(2), 3) && !r.minute_auto,
	      "version 5, colour 2: the hour colour red as well");
	settings_encode(&s, b);
	b[0] = SETTINGS_VERSION;
	CHECK(settings_decode(b, SETTINGS_V6_BYTES, &r) == -1, "version 9 with 29 bytes: -1");
	b[SETTINGS_V6_BYTES + 4] = 2;
	CHECK(settings_decode(b, SETTINGS_BYTES, &r) == 1 && r.hour_auto == d.hour_auto &&
	      r.minute_auto == d.minute_auto && r.font == s.font,
	      "minute flag 2: both colours default, counted");
	settings_encode(&s, b);
	b[SETTINGS_V6_BYTES + 8] = FACE_FONTS;
	CHECK(settings_decode(b, SETTINGS_BYTES, &r) == 1 && r.font == 0 && r.minute_auto == 1,
	      "font 5 out of range: font 0, counted");
	b[SETTINGS_V6_BYTES] = 1;
	b[SETTINGS_V6_BYTES + 8] = 0;
	CHECK(settings_decode(b, SETTINGS_BYTES, &r) == 0 && r.hour_auto == 1 && !r.hour_rgb[0] &&
	      !r.hour_rgb[1] && !r.hour_rgb[2], "hour auto: the stored RGB is dropped");
	settings_set_hour_preset(&r, 5);
	CHECK(!r.hour_auto && settings_hour_preset(&r) == 5, "preset 5 set and found again");
	r.hour_rgb[0] ^= 1;
	CHECK(settings_hour_preset(&r) == 0, "a custom colour is no preset: 0");
	settings_set_hour_preset(&r, 0);
	CHECK(r.hour_auto && !r.hour_rgb[0] && !settings_preset_rgb(0) &&
	      !settings_preset_rgb(FACE_CLOCK_COLOURS + 1), "preset 0: auto");
	test_settings_v8(&d);
	test_settings_v9(&d);
	test_settings_v10(&d);
	test_settings_v11(&d);
	test_settings_v12(&d);
}

/* ---- simulated NOR flash with power cuts -------------------------------------------------- */

#define BASE  FLASH_STORE_START
#define SIZE  FLASH_STORE_SIZE

static uint8_t nor[SIZE];
static int64_t budget = -1;	/* byte steps of erase / program left; -1 = no cut */
static uint32_t cut, random_cut, steps;
static uint32_t nor_erases[SIZE / FLASH_SECTOR];

/* one byte of an erase or program; returns 0 when the power is cut here */
static uint32_t step(uint8_t *cell, uint8_t want, uint32_t erase)
{
	if (cut)
		return 0;
	if (budget == 0) {
		cut = 1;
		if (random_cut)		/* the byte being changed ends half way */
			*cell = erase ? (uint8_t)(*cell | (rnd() & 0xFF)) :
					(uint8_t)(*cell & (want | (rnd() & 0xFF)));
		return 0;
	}
	if (budget > 0)
		budget--;
	steps++;
	*cell = erase ? 0xFF : (uint8_t)(*cell & want);
	return 1;
}

static uint32_t nor_read(uint32_t addr, void *dst, uint32_t len)
{
	if (cut || addr < BASE || addr + len > BASE + SIZE)
		return 0;
	memcpy(dst, nor + addr - BASE, len);
	return 1;
}

static uint32_t nor_erase(uint32_t addr)
{
	uint32_t i;

	if (cut || addr < BASE || addr + FLASH_SECTOR > BASE + SIZE || addr & 0xFFF)
		return 1;
	nor_erases[(addr - BASE) / FLASH_SECTOR]++;
	for (i = 0; i < FLASH_SECTOR; i++)
		if (!step(&nor[addr - BASE + i], 0xFF, 1))
			return 1;
	return 0;
}

static uint32_t nor_write(uint32_t addr, const void *page)
{
	const uint8_t *p = page;
	uint32_t i;

	if (cut || addr < BASE || addr + FLASH_PAGE > BASE + SIZE || addr & 0xFF)
		return 1;
	for (i = 0; i < FLASH_PAGE; i++)
		if (!step(&nor[addr - BASE + i], p[i], 0))
			return 1;
	return memcmp(nor + addr - BASE, p, FLASH_PAGE) ? 1 : 0;
}

static const struct store_hal nor_hal = { nor_read, nor_erase, nor_write };

/* payload j: 8 bytes that differ for every j, sometimes longer */
static uint32_t payload(uint32_t j, uint8_t *b)
{
	uint32_t n = 8 + (j % 5) * 9, i;

	for (i = 0; i < n; i++)
		b[i] = (uint8_t)(j * 31 + i * 7 + (j >> 8));
	return n;
}

/* open and say which payload it holds: j, -1 none, -2 something else */
static int32_t which(int32_t j_old, int32_t j_new)
{
	struct store s;
	uint8_t got[STORE_PAYLOAD_MAX], want[STORE_PAYLOAD_MAX];
	uint32_t n = store_open(&s, &nor_hal, BASE, SIZE, got, sizeof(got)), m;

	if (!n)
		return -1;
	if (j_new >= 0 && (m = payload((uint32_t)j_new, want)) == n && !memcmp(got, want, n))
		return j_new;
	if (j_old >= 0 && (m = payload((uint32_t)j_old, want)) == n && !memcmp(got, want, n))
		return j_old;
	return -2;
}

/* store_find tests: the payloads of 8 bytes (payload j with j % 5 == 0); none */
static uint32_t short_payload(const uint8_t *p, uint32_t n)
{
	(void)p;
	return n == 8;
}

static uint32_t no_payload(const uint8_t *p, uint32_t n)
{
	(void)p;
	(void)n;
	return 0;
}

static void test_store_basic(void)
{
	struct store s;
	uint8_t b[STORE_PAYLOAD_MAX], b2[STORE_PAYLOAD_MAX];
	uint32_t j, n, erases = 0, k;

	memset(nor, 0xFF, sizeof(nor));
	memset(nor_erases, 0, sizeof(nor_erases));
	CHECK(store_open(&s, &nor_hal, BASE, SIZE, b, sizeof(b)) == 0 && s.seq == 0 &&
	      s.blank == 64 && s.next == BASE, "empty store: no record, 64 blank pages");
	for (j = 0; j < 200; j++) {
		n = payload(j, b);
		if (store_append(&s, b, n)) {
			CHECK(0, "append %u failed", j);
			break;
		}
	}
	CHECK(s.seq == 200 && s.at == BASE + (199 % 64) * FLASH_PAGE, "200 appends: seq 200 at "
	      "page %u", (s.at - BASE) / FLASH_PAGE);
	for (k = 0; k < 4; k++)
		erases += nor_erases[k];
	CHECK(erases == 13 && s.erases == 13, "13 sector erases for 200 records (%u)", erases);
	CHECK(which(198, 199) == 199, "open gives the newest");
	n = store_open(&s, &nor_hal, BASE, SIZE, b, sizeof(b));
	CHECK(n == payload(199, b2) && !memcmp(b, b2, n) && s.valid == 56 && s.blank == 8 &&
	      s.seq == 200, "reopen: 56 valid pages, 8 blank (sector 0 erased for record "
	      "193), newest seq 200");
	CHECK(s.next == BASE + (200 % 64) * FLASH_PAGE, "next page after the newest");
	n = payload(0, b);
	CHECK(store_append(&s, b, STORE_PAYLOAD_MAX + 1) == -1, "payload too long refused");
	/* a full region of valid records in every page: the ring still moves on */
	CHECK(store_append(&s, b, n) == 0 && s.seq == 201, "append after reopen");
	/* corrupt the newest: the one before it wins */
	nor[s.at - BASE + STORE_HDR] ^= 1;
	CHECK(which(199, 0) == 199, "newest corrupted: the previous record");
	/* garbage in the next page: skipped */
	memset(nor, 0xFF, sizeof(nor));
	store_open(&s, &nor_hal, BASE, SIZE, b, sizeof(b));
	n = payload(1, b);
	store_append(&s, b, n);
	nor[2 * FLASH_PAGE] = 0x12;		/* page after next is not blank */
	n = payload(2, b);
	store_append(&s, b, n);
	n = payload(3, b);
	CHECK(store_append(&s, b, n) == 0 && s.at == BASE + 3 * FLASH_PAGE && s.skipped == 1,
	      "a page that does not read blank is skipped");
	CHECK(which(2, 3) == 3, "and the record after it is found");
	/* plan 24, store_find: the newest record a test takes, the store itself unchanged */
	memset(nor, 0xFF, sizeof(nor));
	store_open(&s, &nor_hal, BASE, SIZE, b, sizeof(b));
	for (j = 0; j < 100; j++) {
		n = payload(j, b);
		store_append(&s, b, n);
	}
	k = s.at;
	n = store_find(&s, short_payload, b, sizeof(b), &j);
	CHECK(n == payload(95, b2) && !memcmp(b, b2, n) && j == 96 && s.seq == 100 && s.at == k,
	      "store_find: the newest record of 8 bytes is record 96 (seq %u), the store unchanged", j);
	CHECK(store_find(&s, no_payload, b, sizeof(b), &j) == 0 && j == 0, "store_find: none taken: 0");
	nor[(96 % 64) * FLASH_PAGE - FLASH_PAGE + STORE_HDR] ^= 1;	/* record 96 (seq 96) damaged */
	n = store_find(&s, short_payload, b, sizeof(b), &j);
	CHECK(n == payload(90, b2) && !memcmp(b, b2, n) && j == 91, "store_find: a damaged record is passed "
	      "over (seq %u)", j);
}

/* Run appends 0..n-1 from a blank store; for append j cut the power at
 * every byte step, check, then go on from the uncut state. */
static void test_power_cuts(void)
{
	static uint8_t snap[SIZE], ok_state[SIZE];
	struct store s;
	uint8_t b[STORE_PAYLOAD_MAX];
	uint32_t j, c, n, total, cases = 0, bad = 0, recover_bad = 0, olds = 0, news = 0;
	uint32_t erase_appends = 0;
	int32_t w;

	memset(nor, 0xFF, sizeof(nor));
	for (j = 0; j < 70; j++) {
		memcpy(snap, nor, sizeof(nor));
		/* the length of this append in byte steps, without a cut */
		store_open(&s, &nor_hal, BASE, SIZE, b, sizeof(b));
		steps = 0;
		budget = -1;
		n = payload(j, b);
		store_append(&s, b, n);
		total = steps;
		memcpy(ok_state, nor, sizeof(nor));
		if (total > FLASH_PAGE)
			erase_appends++;
		for (c = 0; c <= total; c++) {
			memcpy(nor, snap, sizeof(nor));
			store_open(&s, &nor_hal, BASE, SIZE, b, sizeof(b));
			budget = c;
			cut = 0;
			n = payload(j, b);
			store_append(&s, b, n);
			cut = 0;		/* power back, a new boot */
			budget = -1;
			w = which(j ? (int32_t)j - 1 : -1, (int32_t)j);
			cases++;
			if (c == total ? w != (int32_t)j :
			    !(w == (int32_t)j || w == (j ? (int32_t)j - 1 : -1))) {
				if (bad++ < 5)
					printf("append %u cut after %u of %u steps: got %d\n", j, c,
					       total, w);
			}
			if (w == (int32_t)j)
				news++;
			else
				olds++;
			/* the store keeps working after the cut */
			store_open(&s, &nor_hal, BASE, SIZE, b, sizeof(b));
			n = payload(1000 + j, b);
			if (store_append(&s, b, n) || which(-1, 1000 + (int32_t)j) != 1000 + (int32_t)j)
				recover_bad++;
		}
		memcpy(nor, ok_state, sizeof(nor));
	}
	printf("power cuts: %u cuts in 70 appends (%u with a sector erase), old record after "
	       "%u, new after %u\n", cases, erase_appends, olds, news);
	CHECK(erase_appends >= 5, "the 70 appends erase every sector and wrap (%u erases)",
	      erase_appends);
	CHECK(bad == 0, "after every cut the old or the new record (%u wrong)", bad);
	CHECK(recover_bad == 0, "after every cut the next append works (%u failed)", recover_bad);

	/* random cuts with half changed bytes, over a long run */
	memset(nor, 0xFF, sizeof(nor));
	bad = recover_bad = 0;
	random_cut = 1;
	for (j = 0; j < 20000; j++) {
		memcpy(snap, nor, sizeof(nor));
		store_open(&s, &nor_hal, BASE, SIZE, b, sizeof(b));
		steps = 0;
		budget = -1;
		n = payload(5000 + j, b);
		store_append(&s, b, n);
		total = steps;
		memcpy(ok_state, nor, sizeof(nor));
		memcpy(nor, snap, sizeof(nor));
		store_open(&s, &nor_hal, BASE, SIZE, b, sizeof(b));
		budget = rnd() % (total + 1);
		cut = 0;
		n = payload(5000 + j, b);
		store_append(&s, b, n);
		cut = 0;
		budget = -1;
		w = which(j ? 5000 + (int32_t)j - 1 : -1, 5000 + (int32_t)j);
		if (!(w == 5000 + (int32_t)j || w == (j ? 5000 + (int32_t)j - 1 : -1)))
			bad++;
		/* go on from the state the cut left (no repair) half the time */
		if (rnd() & 1)
			memcpy(nor, ok_state, sizeof(nor));
		else if (w != 5000 + (int32_t)j) {
			store_open(&s, &nor_hal, BASE, SIZE, b, sizeof(b));
			n = payload(5000 + j, b);
			if (store_append(&s, b, n))
				recover_bad++;
		}
	}
	random_cut = 0;
	CHECK(bad == 0, "20,000 random cuts with half changed bytes: old or new (%u wrong)", bad);
	CHECK(recover_bad == 0, "and the store keeps working (%u failed)", recover_bad);
}

/* the HAL fails: a write that does not read back, an erase that fails */
static uint32_t fail_write_left, fail_erase_left;

static uint32_t flaky_write(uint32_t addr, const void *page)
{
	if (fail_write_left) {
		fail_write_left--;
		nor[addr - BASE] &= 0x7F;	/* the page is now neither blank nor valid */
		return 1;
	}
	return nor_write(addr, page);
}

static uint32_t flaky_erase(uint32_t addr)
{
	if (fail_erase_left) {
		fail_erase_left--;
		return 1;
	}
	return nor_erase(addr);
}

static const struct store_hal flaky_hal = { nor_read, flaky_erase, flaky_write };

static void test_failures(void)
{
	struct store s;
	uint8_t b[STORE_PAYLOAD_MAX];
	uint32_t n, j;

	memset(nor, 0xFF, sizeof(nor));
	store_open(&s, &flaky_hal, BASE, SIZE, b, sizeof(b));
	for (j = 0; j < 15; j++) {
		n = payload(j, b);
		store_append(&s, b, n);
	}
	fail_write_left = 1;
	n = payload(15, b);
	CHECK(store_append(&s, b, n) == 0 && s.failures == 1 && s.at == BASE + 16 * FLASH_PAGE,
	      "failed write: next page (sector 1) used, page 15 left");
	CHECK(which(14, 15) == 15, "the new record is found");
	fail_erase_left = 1;
	store_open(&s, &flaky_hal, BASE, SIZE, b, sizeof(b));
	for (j = 16; j < 31; j++) {
		n = payload(j, b);
		store_append(&s, b, n);
	}
	CHECK(s.at == BASE + 31 * FLASH_PAGE, "sector 1 full");
	n = payload(31, b);
	CHECK(store_append(&s, b, n) == 0 && s.at == BASE + 3 * FLASH_SECTOR,
	      "failed erase of sector 2: sector 3 used");
	CHECK(which(30, 31) == 31, "and found");
	/* everything fails: the newest record is never erased */
	fail_erase_left = 100;
	fail_write_left = 100;
	n = payload(32, b);
	CHECK(store_append(&s, b, n) == -1, "all pages fail: -1");
	CHECK(which(31, 32) == 31, "the old record survives");
	fail_erase_left = fail_write_left = 0;
}

/* ---- save schedule and wear ------------------------------------------------------------------ */

static void test_wear(void)
{
	struct store s;
	struct save_sched q = { 0 };
	uint8_t b[STORE_PAYLOAD_MAX];
	uint32_t now, next_change = 1000, burst = 0, value = 0, saved_value = 0;
	uint32_t writes = 0, last_write = 0, min_gap = 0xFFFFFFFFU, min_quiet = 0xFFFFFFFFU;
	uint32_t last_change = 0, k, max_erases = 0, unsaved_end, n;
	const uint32_t hours = 48, end = hours * 3600000U;

	memset(nor, 0xFF, sizeof(nor));
	memset(nor_erases, 0, sizeof(nor_erases));
	store_open(&s, &nor_hal, BASE, SIZE, b, sizeof(b));
	for (now = 0; now <= end + 60000; now += 1000) {
		/* changes: bursts of key presses 0.2..2 s apart, then quiet 1 s .. 30 min */
		while (now < end && now >= next_change) {
			value++;
			last_change = next_change;
			sched_change(&q, next_change);
			if (burst) {
				burst--;
				next_change += 200 + rnd() % 1800;
			} else {
				burst = rnd() % 20;
				next_change += 1000 + rnd() % (rnd() & 1 ? 30000 : 1800000);
			}
		}
		if (sched_due(&q, now)) {
			if (writes && now - last_write < min_gap)
				min_gap = now - last_write;
			if (now - last_change < min_quiet)
				min_quiet = now - last_change;
			b[0] = (uint8_t)value;
			b[1] = (uint8_t)(value >> 8);
			b[2] = (uint8_t)(value >> 16);
			if (store_append(&s, b, 3) == 0)
				saved_value = value;
			sched_done(&q, now);
			writes++;
			last_write = now;
		}
	}
	unsaved_end = q.dirty;
	for (k = 0; k < 4; k++)
		if (nor_erases[k] > max_erases)
			max_erases = nor_erases[k];
	printf("wear: %u h of changes (%u values): %u writes, shortest gap %u ms, shortest "
	       "quiet %u ms, erases per sector at most %u\n", hours, value, writes, min_gap,
	       min_quiet, max_erases);
	CHECK(min_gap >= SAVE_MIN_GAP_MS, "never two writes within 30 s (%u ms)", min_gap);
	CHECK(min_quiet >= SAVE_QUIET_MS, "never sooner than 5 s after a change (%u ms)", min_quiet);
	CHECK(!unsaved_end && saved_value == value, "the last change is saved");
	CHECK(writes <= end / SAVE_MIN_GAP_MS + 1, "at most one write per 30 s");
	CHECK(max_erases <= writes / 64 + 2, "erases per sector %u <= writes / 64 + 2", max_erases);
	n = store_open(&s, &nor_hal, BASE, SIZE, b, sizeof(b));
	CHECK(n == 3 && (uint32_t)(b[0] | b[1] << 8 | b[2] << 16) == (value & 0xFFFFFF),
	      "the store holds the last value");

	/* rules one by one */
	memset(&q, 0, sizeof(q));
	CHECK(!sched_due(&q, 100000), "nothing to save");
	sched_change(&q, 1000);
	CHECK(!sched_due(&q, 5999) && sched_due(&q, 6000), "5 s after the first change");
	sched_done(&q, 6000);
	sched_change(&q, 7000);
	CHECK(!sched_due(&q, 35999) && sched_due(&q, 36000), "30 s after the previous write");
	sched_change(&q, 34000);
	CHECK(!sched_due(&q, 38999) && sched_due(&q, 39000), "5 s after a later change");
	CHECK(sched_allowed(&q, 36000) && !sched_allowed(&q, 35999), "rate rule alone");
}

/* ---- flash.c: bounds, patch, interrupts -------------------------------------------------------- */

static void test_flash_layer(void)
{
	uint8_t page[FLASH_PAGE], odd[FLASH_PAGE + 1], big[3000];
	struct flash_stats st;
	uint32_t i, before;

	chip = malloc(FLASH_SIZE);
	for (i = 0; i < FLASH_SIZE; i++)
		chip[i] = (uint8_t)(i * 7 + (i >> 9));
	memset(page, 0x5A, sizeof(page));

	/* refusals: no stage 1 call */
	struct { uint32_t addr; enum flash_err want; const char *what; } er[] = {
		{ FLASH_STORE_START - FLASH_SECTOR, FLASH_E_BOUNDS, "sector below the store" },
		{ FLASH_STORE_START + FLASH_STORE_SIZE, FLASH_E_BOUNDS, "sector after the store" },
		{ 0, FLASH_E_BOUNDS, "flash 0 (stage 1)" },
		{ 0x6000, FLASH_E_BOUNDS, "file table" },
		{ 0x7A0000, FLASH_E_BOUNDS, "own slot" },
		{ 0xFFFFF000U, FLASH_E_BOUNDS, "wrapping address" },
		{ FLASH_STORE_START + 0x100, FLASH_E_ALIGN, "unaligned sector" },
	};
	for (i = 0; i < sizeof(er) / sizeof(er[0]); i++) {
		before = s1_erases;
		CHECK(flash_store_erase(er[i].addr) == er[i].want && s1_erases == before,
		      "erase refused: %s", er[i].what);
	}
	struct { uint32_t addr; enum flash_err want; const char *what; } wr[] = {
		{ FLASH_STORE_START - FLASH_PAGE, FLASH_E_BOUNDS, "page below the store" },
		{ FLASH_STORE_START + FLASH_STORE_SIZE, FLASH_E_BOUNDS, "page after the store" },
		{ 0x7A0000, FLASH_E_BOUNDS, "own slot" },
		{ 0xFFFFFF00U, FLASH_E_BOUNDS, "wrapping address" },
		{ FLASH_STORE_START + 0x10, FLASH_E_ALIGN, "unaligned page" },
	};
	for (i = 0; i < sizeof(wr) / sizeof(wr[0]); i++) {
		before = s1_writes;
		CHECK(flash_store_write(wr[i].addr, page) == wr[i].want && s1_writes == before,
		      "write refused: %s", wr[i].what);
	}
	CHECK(flash_store_range_ok(FLASH_STORE_START, FLASH_STORE_SIZE) &&
	      !flash_store_range_ok(FLASH_STORE_START, FLASH_STORE_SIZE + 1) &&
	      !flash_store_range_ok(FLASH_STORE_START + FLASH_STORE_SIZE - 1, 2) &&
	      !flash_store_range_ok(0xFFFFFFFFU, 2), "range check without overflow");
	fake_thunk = 0x00209E19U;
	before = s1_erases;
	CHECK(flash_store_erase(FLASH_STORE_START) == FLASH_E_PATCH && s1_erases == before,
	      "erase without the erase path patch refused");
	fake_thunk = 0x00805011U;
	CHECK(events_posted >= 13 && (last_ev_aux & 0xFF) == FLASH_OP_ERASE &&
	      last_ev_aux >> 8 == FLASH_E_PATCH && last_ev_arg == FLASH_STORE_START,
	      "refusals posted as EV_FLASH (%u)", events_posted);

	/* erase, write, verify */
	cpsr_i = 0;
	fake_irq_mask = 0x00180000U;
	CHECK(flash_store_erase(FLASH_STORE_START + FLASH_SECTOR) == FLASH_OK, "erase in the store");
	for (i = 0; i < FLASH_SECTOR; i++)
		if (chip[FLASH_STORE_START + FLASH_SECTOR + i] != 0xFF)
			break;
	CHECK(i == FLASH_SECTOR, "sector erased");
	for (i = 0; i < sizeof(odd); i++)
		odd[i] = (uint8_t)(i * 3);
	CHECK(flash_store_write(FLASH_STORE_START + FLASH_SECTOR + 0x300, odd + 1) == FLASH_OK &&
	      !memcmp(chip + FLASH_STORE_START + FLASH_SECTOR + 0x300, odd + 1, FLASH_PAGE),
	      "write from an unaligned buffer");
	CHECK(s1_bad_irq == 0, "IRQs off at the CPU and in 0x401000 during every stage 1 call");
	CHECK(fake_irq_mask == 0x00180000U && cpsr_i == 0, "0x401000 and CPSR I restored");
	s1_corrupt_write = 1;
	memset(chip + FLASH_STORE_START + FLASH_SECTOR + 0x400, 0xFF, FLASH_PAGE);
	page[0] = 0x00;
	CHECK(flash_store_write(FLASH_STORE_START + FLASH_SECTOR + 0x400, page) == FLASH_E_VERIFY,
	      "read back mismatch reported");
	s1_corrupt_write = 0;
	s1_clears_i = 0;		/* retries inside one section (I stays as stage 1 left it) */
	s1_fail_erases = 2;
	before = s1_erases;
	CHECK(flash_store_erase(FLASH_STORE_START) == FLASH_OK && s1_erases == before + 3,
	      "an erase that times out is retried (3 tries)");
	s1_fail_erases = 100;
	CHECK(flash_store_erase(FLASH_STORE_START) == FLASH_E_STAGE1, "erase failing 8 times");
	s1_fail_erases = 0;
	s1_fail_writes = 100;
	CHECK(flash_store_write(FLASH_STORE_START, page) == FLASH_E_STAGE1, "write failing 3 times");
	s1_fail_writes = 0;
	s1_clears_i = 1;
	flash_get_stats(&st);
	CHECK(st.refused == 13 && st.errors == 3 && st.retries >= 2, "stats: refused %u errors %u "
	      "retries %u", st.refused, st.errors, st.retries);

	/* Bluetooth stage 2: the key region below the store, through its own
	 * two functions only; any length at any offset, nothing else changes */
	{
		uint8_t *copy = malloc(FLASH_SIZE);
		const uint32_t a = FLASH_KEYS_START + FLASH_SECTOR;
		uint32_t zero = 0;

		CHECK(FLASH_KEYS_START + FLASH_KEYS_SIZE == FLASH_STORE_START,
		      "key region 0xC18000..0xC1BFFF right below the store");
		before = s1_erases + s1_writes;
		CHECK(flash_keys_erase(FLASH_KEYS_START - FLASH_SECTOR) == FLASH_E_BOUNDS &&
		      flash_keys_erase(FLASH_STORE_START) == FLASH_E_BOUNDS &&
		      flash_keys_erase(FLASH_KEYS_START + 0x100) == FLASH_E_ALIGN &&
		      flash_store_erase(FLASH_KEYS_START) == FLASH_E_BOUNDS &&
		      flash_program_bytes(FLASH_KEYS_START - 1, page, 2) == FLASH_E_BOUNDS &&
		      flash_program_bytes(FLASH_STORE_START - 1, page, 2) == FLASH_E_BOUNDS &&
		      flash_program_bytes(0xFFFFFFFFU, page, 2) == FLASH_E_BOUNDS &&
		      flash_store_write(FLASH_KEYS_START, page) == FLASH_E_BOUNDS &&
		      s1_erases + s1_writes == before,
		      "key region: erases and writes outside it, store calls inside it refused");
		CHECK(flash_keys_range_ok(FLASH_KEYS_START, FLASH_KEYS_SIZE) &&
		      !flash_keys_range_ok(FLASH_KEYS_START, FLASH_KEYS_SIZE + 1) &&
		      !flash_keys_range_ok(0xFFFFFFFFU, 2), "key range check without overflow");
		memcpy(copy, chip, FLASH_SIZE);
		CHECK(flash_keys_erase(a) == FLASH_OK, "erase in the key region");
		memset(copy + a, 0xFF, FLASH_SECTOR);
		for (i = 0; i < sizeof(big); i++)
			big[i] = (uint8_t)(i * 5 + 1);
		before = s1_writes;
		CHECK(flash_program_bytes(a + 250, big, 300) == FLASH_OK && s1_writes == before + 3 &&
		      !memcmp(chip + a + 250, big, 300), "300 bytes at offset 250: three page "
		      "programs, read back");
		memcpy(copy + a + 250, big, 300);
		CHECK(flash_program_bytes(a + 252, &zero, 4) == FLASH_OK && !memcmp(chip + a + 252,
		      &zero, 4), "zeros over written bytes (a deleted TLV tag)");
		memset(copy + a + 252, 0, 4);
		CHECK(flash_program_bytes(a + 252, big, 1) == FLASH_E_VERIFY,
		      "a 1 over a 0 fails the read back");
		CHECK(!memcmp(copy, chip, FLASH_SIZE), "nothing else in the chip changed");
		free(copy);
	}

	/* reads anywhere, unaligned, in chunks of at most 1 KiB */
	CHECK(flash_read(0x16000 + 5, big, sizeof(big)) && !memcmp(big, chip + 0x16005, sizeof(big)),
	      "unaligned read of 3000 bytes");
	CHECK(max_read_pages == FLASH_READ_CHUNK / FLASH_PAGE, "read chunks of at most 1 KiB (%u pages)",
	      max_read_pages);
	CHECK(flash_read(FLASH_SIZE - 3, big, 3) && !memcmp(big, chip + FLASH_SIZE - 3, 3),
	      "last bytes of the chip");
	CHECK(!flash_read(FLASH_SIZE - 3, big, 4) && !flash_read(FLASH_SIZE, big, 1),
	      "reads beyond the chip refused");
	/* plan 15: the VOICE region's range (the helper's read exception and writers, host_slot.c
	 * group 11); the normal build reads VOICE and its neighbours as any other offset */
	CHECK(flash_voice_range_ok(FLASH_VOICE_START, FLASH_VOICE_SIZE) &&
	      !flash_voice_range_ok(FLASH_VOICE_START, FLASH_VOICE_SIZE + 1) &&
	      !flash_voice_range_ok(FLASH_VOICE_START - 1, 2) &&
	      flash_voice_range_ok(FLASH_VOICE_START + FLASH_VOICE_SIZE - 1, 1) &&
	      !flash_voice_range_ok(FLASH_VOICE_START + FLASH_VOICE_SIZE - 1, 2) &&
	      !flash_voice_range_ok(SLOT_STOCK, 1) && !flash_voice_range_ok(0xFFFFFFFFU, 2) &&
	      FLASH_VOICE_START + FLASH_VOICE_SIZE == SLOT_STOCK,
	      "VOICE range check: 0x12A000..0x6BFFFF, both ends, no overflow, ends at the stock slot");
	CHECK(flash_read(FLASH_VOICE_START - 2, big, 4) && !memcmp(big, chip + FLASH_VOICE_START - 2, 4) &&
	      flash_read(SLOT_STOCK - 2, big, 4) && !memcmp(big, chip + SLOT_STOCK - 2, 4),
	      "normal build: reads across VOICE's ends as anywhere else");
	CHECK(s1_bad_irq == 0, "IRQs off during every read");
	free(chip);
}

/* ---- plan 11: file table, slot guard, trial record -------------------------------------- */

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

static void table_golden(uint8_t *t)
{
	memset(t, 0xFF, FLASH_TABLE_BYTES);
	memcpy(t, golden_table, sizeof(golden_table));
}

static void set_name(uint8_t *t, uint32_t i, const char *n)
{
	uint32_t k, end = 0;

	for (k = 0; k < 6; k++) {
		if (!n[k])
			end = 1;
		t[4 + 32 * i + 2 + k] = end ? 0 : (uint8_t)n[k];
	}
}

/* as tools/make-flash-patch.py leaves it: PROG <-> PROG1, BOARD <-> BOAR1 */
static void table_installed(uint8_t *t)
{
	table_golden(t);
	set_name(t, 4, "PROG1");
	set_name(t, 5, "BOAR1");
	set_name(t, 6, "PROG");
	set_name(t, 7, "BOARD");
}

static uint32_t u32at(const uint8_t *p)
{
	return (uint32_t)p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24;
}

static void put32(uint8_t *p, uint32_t v)
{
	p[0] = (uint8_t)v;
	p[1] = (uint8_t)(v >> 8);
	p[2] = (uint8_t)(v >> 16);
	p[3] = (uint8_t)(v >> 24);
}

/* the bytes where a and b differ, in at most 64 ranges */
static uint32_t diff_count(const uint8_t *a, const uint8_t *b, uint32_t n)
{
	uint32_t i, c = 0;

	for (i = 0; i < n; i++)
		c += a[i] != b[i];
	return c;
}

static void test_slot_table(void)
{
	uint8_t inst[FLASH_TABLE_BYTES], t[FLASH_TABLE_BYTES], out[FLASH_TABLE_BYTES],
		out2[FLASH_TABLE_BYTES], setup[FLASH_TABLE_BYTES];
	struct as_table at;
	uint32_t i, k, r, ok;

	table_golden(t);
	CHECK(slot_table_find(t, "PROG") == SLOT_STOCK && slot_table_find(t, "PROG1") == SLOT_A &&
	      slot_table_find(t, "LEAVE") == SLOT_LEAVE && !slot_table_find(t, "PROGB"),
	      "slot_table_find on the golden table");
	CHECK(slot_table_build(SLOT_TAB_SETUP, SLOT_STOCK, t, out) == SLOT_TAB_E_NAMES &&
	      slot_table_build(SLOT_TAB_SETUP, SLOT_A, t, out) == SLOT_TAB_E_NAMES,
	      "SETUP refused on the golden table (the stock program runs)");
	table_installed(inst);

	/* SETUP: count 15, LEAVE ends at slot B, entry 14 PROGB; nothing else */
	memset(out, 0xA5, sizeof(out));
	r = slot_table_build(SLOT_TAB_SETUP, SLOT_A, inst, out);
	CHECK(r == SLOT_TAB_OK, "SETUP on the installed table: %s", slot_tab_err_name(r));
	CHECK(out[0] == 15, "15 entries");
	CHECK(u32at(out + 4 + 32 * 9 + 8) == 1088 && u32at(out + 4 + 32 * 9 + 12) == SLOT_LEAVE &&
	      u32at(out + 4 + 32 * 9 + 16) == 0x10F000, "LEAVE: 1088 KiB (0x8D0000..0x9DFFFF), used "
	      "0x10F000");
	CHECK(!memcmp(out + 4 + 32 * 14 + 2, "PROGB\0", 6) && u32at(out + 4 + 32 * 14 + 12) == SLOT_B &&
	      u32at(out + 4 + 32 * 14 + 8) == 892 && u32at(out + 4 + 32 * 14 + 16) == 0xD26B0 &&
	      out[4 + 32 * 14] == 1 && out[4 + 32 * 14 + 1] == 1 &&
	      !memcmp(out + 4 + 32 * 14 + 20, inst + 4 + 32 * 6 + 20, 8),
	      "PROGB: the PROG entry's bytes, name PROGB, offset 0x9E0000, 892 KiB");
	for (i = 4 + 32 * 14 + 28, ok = 1; i < FLASH_TABLE_BYTES; i++)
		ok &= out[i] == 0xFF;
	CHECK(ok, "PROGB's flag word of a 16th entry and the tail stay 0xFF");
	k = 0;
	for (i = 0; i < FLASH_TABLE_BYTES; i++)
		if (out[i] != inst[i] && i != 0 && !(i >= 4 + 32 * 9 + 8 && i < 4 + 32 * 9 + 20) &&
		    !(i >= 4 + 32 * 14 && i < 4 + 32 * 14 + 28))
			k++;
	CHECK(k == 0, "SETUP changes only the count, LEAVE's size and used bytes and entry 14 "
	      "(%u other bytes)", k);
	CHECK(as_table_parse(out, &at) == 0 && at.n == 15 &&
	      as_table_find(&at, "PROGB")->off == SLOT_B, "assets.c parses the new table");
	for (i = 0, ok = 1; i < at.n; i++)
		for (k = i + 1; k < at.n; k++)
			if (at.f[i].off < at.f[k].off + at.f[k].resv && at.f[k].off < at.f[i].off + at.f[i].resv)
				ok = 0;
	CHECK(ok, "no two entries of the new table overlap");
	memcpy(setup, out, sizeof(setup));
	CHECK(slot_table_build(SLOT_TAB_SETUP, SLOT_A, setup, out2) == SLOT_TAB_E_DONE,
	      "SETUP again: refused (done)");
	CHECK(slot_table_build(SLOT_TAB_SETUP, SLOT_B, inst, out2) == SLOT_TAB_E_RUNNING &&
	      slot_table_build(SLOT_TAB_SETUP, SLOT_STOCK, inst, out2) == SLOT_TAB_E_RUNNING &&
	      slot_table_build(SLOT_TAB_SETUP, 0, inst, out2) == SLOT_TAB_E_RUNNING,
	      "SETUP refused unless slot A runs and is PROG");
	CHECK(slot_table_build(0, SLOT_A, inst, out2) == SLOT_TAB_E_OP &&
	      slot_table_build(5, SLOT_A, inst, out2) == SLOT_TAB_E_OP, "unknown operation");

	/* SETUP refusals: anything unexpected */
	{
		struct { uint32_t at; uint8_t v; uint32_t want; const char *what; } bad[] = {
			{ 0, 13, SLOT_TAB_E_COUNT, "13 entries" },
			{ 0, 0xFF, SLOT_TAB_E_COUNT, "a blank table" },
			{ 4 + 32 * 10 + 6, 'X', SLOT_TAB_E_NAMES, "MOVIE renamed" },
			{ 4 + 32 * 2 + 2, 'P', SLOT_TAB_E_NAMES, "FONT renamed" },
			{ 4 + 32 * 11 + 14, 0xC3, SLOT_TAB_E_LAYOUT, "PIC moved" },
			{ 4 + 32 * 9 + 8, 0xC1, SLOT_TAB_E_LAYOUT, "LEAVE's size" },
			{ 4 + 32 * 6 + 14, 0x7B, SLOT_TAB_E_LAYOUT, "PROG moved" },
			{ 4 + 32 * 3 + 18, 0x7F, SLOT_TAB_E_LAYOUT, "VOICE used beyond its size" },
			{ 4 + 32 * 14 + 2, 'P', SLOT_TAB_E_TAIL, "a byte of a 15th entry" },
			{ 511, 0x00, SLOT_TAB_E_TAIL, "the last byte" },
		};
		for (i = 0; i < sizeof(bad) / sizeof(bad[0]); i++) {
			memcpy(t, inst, sizeof(t));
			t[bad[i].at] = bad[i].v;
			r = slot_table_build(SLOT_TAB_SETUP, SLOT_A, t, out2);
			CHECK(r == bad[i].want, "SETUP refused: %s (%s)", bad[i].what, slot_tab_err_name(r));
		}
		memcpy(t, inst, sizeof(t));
		set_name(t, 5, "BOARD");
		CHECK(slot_table_build(SLOT_TAB_SETUP, SLOT_A, t, out2) == SLOT_TAB_E_NAMES,
		      "SETUP refused: two entries named BOARD");
		memcpy(t, inst, sizeof(t));
		set_name(t, 6, "PROGB");
		CHECK(slot_table_build(SLOT_TAB_SETUP, SLOT_A, t, out2) == SLOT_TAB_E_NAMES,
		      "SETUP refused: no PROG at slot A");
		memcpy(t, inst, sizeof(t));
		t[4 + 32 * 13 + 28] = 0x55;	/* DIVM's flag word of the next entry */
		CHECK(slot_table_build(SLOT_TAB_SETUP, SLOT_A, t, out2) == SLOT_TAB_OK &&
		      out2[4 + 32 * 13 + 28] == 0x55, "DIVM's +28 (entry 14's flag) is kept as it is");
	}

	/* SWAP: the names of entries 6 and 14 only, back and forth */
	r = slot_table_build(SLOT_TAB_SWAP, SLOT_A, setup, out);
	CHECK(r == SLOT_TAB_OK && slot_table_find(out, "PROG") == SLOT_B &&
	      slot_table_find(out, "PROGB") == SLOT_A && slot_table_find(out, "PROG1") == SLOT_STOCK,
	      "SWAP with slot A running: PROG is slot B");
	CHECK(diff_count(out, setup, FLASH_TABLE_BYTES) <= 8, "SWAP changes only name bytes (%u)",
	      diff_count(out, setup, FLASH_TABLE_BYTES));
	for (i = 0, k = 0; i < FLASH_TABLE_BYTES; i++)
		if (out[i] != setup[i] && !((i >= 4 + 32 * 6 + 2 && i < 4 + 32 * 6 + 8) ||
					    (i >= 4 + 32 * 14 + 2 && i < 4 + 32 * 14 + 8)))
			k++;
	CHECK(k == 0, "only the names of entries 6 and 14 change");
	CHECK(slot_table_build(SLOT_TAB_SWAP, SLOT_A, out, out2) == SLOT_TAB_E_RUNNING,
	      "SWAP refused when PROG is not the running slot");
	r = slot_table_build(SLOT_TAB_SWAP, SLOT_B, out, out2);
	CHECK(r == SLOT_TAB_OK && !memcmp(out2, setup, FLASH_TABLE_BYTES),
	      "SWAP back with slot B running gives the set up table byte for byte");
	CHECK(slot_table_build(SLOT_TAB_SWAP, SLOT_A, inst, out2) == SLOT_TAB_E_NOTSET,
	      "SWAP refused before the setup");
	{
		struct { uint32_t at; uint8_t v; uint32_t want; const char *what; } bad[] = {
			{ 0, 16, SLOT_TAB_E_COUNT, "16 entries" },
			{ 4 + 32 * 14 + 14, 0x9F, SLOT_TAB_E_LAYOUT, "PROGB moved" },
			{ 4 + 32 * 9 + 9, 0x07, SLOT_TAB_E_LAYOUT, "LEAVE back to its old size" },
			{ 4 + 32 * 4 + 6, '2', SLOT_TAB_E_NAMES, "PROG1 renamed" },
			{ 4 + 32 * 15, 0x00, SLOT_TAB_E_TAIL, "a byte after entry 14" },
			{ 4 + 32 * 1 + 12, 0x01, SLOT_TAB_E_LAYOUT, "GIF moved" },
		};
		for (i = 0; i < sizeof(bad) / sizeof(bad[0]); i++) {
			memcpy(t, setup, sizeof(t));
			t[bad[i].at] = bad[i].v;
			r = slot_table_build(SLOT_TAB_SWAP, SLOT_A, t, out2);
			CHECK(r == bad[i].want, "SWAP refused: %s (%s)", bad[i].what, slot_tab_err_name(r));
		}
		memcpy(t, setup, sizeof(t));
		set_name(t, 14, "PROG");
		CHECK(slot_table_build(SLOT_TAB_SWAP, SLOT_A, t, out2) == SLOT_TAB_E_NAMES,
		      "SWAP refused: two entries named PROG");
		memcpy(t, setup, sizeof(t));
		set_name(t, 14, "PROGC");
		CHECK(slot_table_build(SLOT_TAB_SWAP, SLOT_A, t, out2) == SLOT_TAB_E_NAMES,
		      "SWAP refused: entry 14 named PROGC");
	}
}

/* plan 14: RELOCATE and BACK on the pure builder */
static void test_slot_table_maint(void)
{
	uint8_t g[FLASH_TABLE_BYTES], inst[FLASH_TABLE_BYTES], setup[FLASH_TABLE_BYTES],
		swapped[FLASH_TABLE_BYTES], t[FLASH_TABLE_BYTES], out[FLASH_TABLE_BYTES];
	uint32_t i, r;

	table_golden(g);
	table_installed(inst);
	CHECK(slot_table_build(SLOT_TAB_SETUP, SLOT_A, inst, setup) == SLOT_TAB_OK &&
	      slot_table_build(SLOT_TAB_SWAP, SLOT_A, setup, swapped) == SLOT_TAB_OK, "fixtures");
	/* RELOCATE: golden names -> ours, only the names of entries 4..7 */
	memset(out, 0xA5, sizeof(out));
	r = slot_table_build(SLOT_TAB_RELOCATE, SLOT_STOCK, g, out);
	CHECK(r == SLOT_TAB_OK && !memcmp(out, inst, FLASH_TABLE_BYTES),
	      "RELOCATE on the golden table: the installed table byte for byte (%s)", slot_tab_err_name(r));
	CHECK(diff_count(out, g, FLASH_TABLE_BYTES) <= 4 * 6, "RELOCATE changes only name bytes (%u)",
	      diff_count(out, g, FLASH_TABLE_BYTES));
	CHECK(slot_table_build(SLOT_TAB_RELOCATE, SLOT_A, g, out) == SLOT_TAB_E_RUNNING &&
	      slot_table_build(SLOT_TAB_RELOCATE, 0, g, out) == SLOT_TAB_E_RUNNING,
	      "RELOCATE only while the stock slot runs");
	CHECK(slot_table_build(SLOT_TAB_RELOCATE, SLOT_STOCK, inst, out) == SLOT_TAB_E_NAMES,
	      "RELOCATE on the installed table (case A): names");
	CHECK(slot_table_build(SLOT_TAB_RELOCATE, SLOT_STOCK, setup, out) == SLOT_TAB_E_COUNT,
	      "RELOCATE on 15 entries: count");
	{
		struct { uint32_t at; uint8_t v; uint32_t want; const char *what; } bad[] = {
			{ 0, 13, SLOT_TAB_E_COUNT, "13 entries" },
			{ 4 + 32 * 9 + 8, 0xC1, SLOT_TAB_E_LAYOUT, "LEAVE's size" },
			{ 4 + 32 * 4 + 14, 0x6D, SLOT_TAB_E_LAYOUT, "PROG moved" },
			{ 4 + 32 * 6 + 14, 0x7B, SLOT_TAB_E_LAYOUT, "PROG1 moved" },
			{ 4 + 32 * 0 + 2, 'X', SLOT_TAB_E_NAMES, "BIOS1 renamed" },
			{ 4 + 32 * 14 + 2, 'P', SLOT_TAB_E_TAIL, "a byte of a 15th entry" },
			{ 511, 0x00, SLOT_TAB_E_TAIL, "the last byte" },
			{ 4 + 32 * 4 + 18, 0x7F, SLOT_TAB_E_LAYOUT, "PROG used beyond its size" },
		};
		for (i = 0; i < sizeof(bad) / sizeof(bad[0]); i++) {
			memcpy(t, g, sizeof(t));
			t[bad[i].at] = bad[i].v;
			r = slot_table_build(SLOT_TAB_RELOCATE, SLOT_STOCK, t, out);
			CHECK(r == bad[i].want, "RELOCATE refused: %s (%s)", bad[i].what, slot_tab_err_name(r));
		}
		memcpy(t, g, sizeof(t));
		set_name(t, 5, "BOAR1");
		set_name(t, 7, "BOARD");
		CHECK(slot_table_build(SLOT_TAB_RELOCATE, SLOT_STOCK, t, out) == SLOT_TAB_E_NAMES,
		      "RELOCATE refused: PROG with BOAR1 (names of no table the stock updater leaves)");
	}
	/* BACK: every table of ours to the golden one */
	r = slot_table_build(SLOT_TAB_BACK, SLOT_A, inst, out);
	CHECK(r == SLOT_TAB_OK && !memcmp(out, g, FLASH_TABLE_BYTES), "BACK from the installed table: "
	      "golden (%s)", slot_tab_err_name(r));
	r = slot_table_build(SLOT_TAB_BACK, SLOT_A, setup, out);
	CHECK(r == SLOT_TAB_OK && !memcmp(out, g, FLASH_TABLE_BYTES), "BACK from 15 entries, slot A: "
	      "golden (%s)", slot_tab_err_name(r));
	r = slot_table_build(SLOT_TAB_BACK, SLOT_B, swapped, out);
	CHECK(r == SLOT_TAB_OK && !memcmp(out, g, FLASH_TABLE_BYTES), "BACK from 15 entries, slot B: "
	      "golden (%s)", slot_tab_err_name(r));
	CHECK(slot_table_build(SLOT_TAB_BACK, SLOT_B, setup, out) == SLOT_TAB_E_RUNNING &&
	      slot_table_build(SLOT_TAB_BACK, SLOT_STOCK, g, out) == SLOT_TAB_E_NAMES &&
	      slot_table_build(SLOT_TAB_BACK, SLOT_B, inst, out) == SLOT_TAB_E_RUNNING &&
	      slot_table_build(SLOT_TAB_BACK, 0, inst, out) == SLOT_TAB_E_RUNNING,
	      "BACK refused: PROG not the running slot, the golden table itself, nothing running");
	/* LEAVE's used bytes keep their distance to the end */
	memcpy(t, setup, sizeof(t));
	put32(t + 4 + 32 * 9 + 16, 0x100000);
	CHECK(slot_table_build(SLOT_TAB_BACK, SLOT_A, t, out) == SLOT_TAB_OK &&
	      u32at(out + 4 + 32 * 9 + 16) == 0x1E0000 && u32at(out + 4 + 32 * 9 + 8) == 1984,
	      "BACK: LEAVE 1984 KiB, used 0x100000 -> 0x1E0000");
	{
		struct { uint32_t at; uint8_t v; uint32_t want; const char *what; } bad[] = {
			{ 0, 16, SLOT_TAB_E_COUNT, "16 entries" },
			{ 4 + 32 * 14 + 14, 0x9F, SLOT_TAB_E_LAYOUT, "PROGB moved" },
			{ 4 + 32 * 10 + 6, 'X', SLOT_TAB_E_NAMES, "MOVIE renamed" },
			{ 4 + 32 * 15, 0x00, SLOT_TAB_E_TAIL, "a byte after entry 14" },
			{ 4 + 32 * 13 + 12, 0x01, SLOT_TAB_E_LAYOUT, "DIVM moved" },
		};
		for (i = 0; i < sizeof(bad) / sizeof(bad[0]); i++) {
			memcpy(t, setup, sizeof(t));
			t[bad[i].at] = bad[i].v;
			r = slot_table_build(SLOT_TAB_BACK, SLOT_A, t, out);
			CHECK(r == bad[i].want, "BACK refused: %s (%s)", bad[i].what, slot_tab_err_name(r));
		}
	}
	/* unknown bytes as found: DIVM's flag word of the next entry, an attribute byte */
	memcpy(t, setup, sizeof(t));
	t[4 + 32 * 13 + 28] = 0x55;
	t[4 + 32 * 6] = 0x07;
	r = slot_table_build(SLOT_TAB_BACK, SLOT_A, t, out);
	CHECK(r == SLOT_TAB_OK && out[4 + 32 * 13 + 28] == 0x55 && out[4 + 32 * 6] == 0x07 &&
	      out[0] == 14, "BACK keeps the bytes it does not own as found");
	/* SETUP only where BACK undoes it exactly: LEAVE used above the shortened size */
	{
		static const uint32_t useds[] = { 0, 0x10F000, 0x110000, 0x110001, 0x1EF000, 0x1F0000 };

		for (i = 0; i < sizeof(useds) / sizeof(useds[0]); i++) {
			memcpy(t, inst, sizeof(t));
			put32(t + 4 + 32 * 9 + 16, useds[i]);
			r = slot_table_build(SLOT_TAB_SETUP, SLOT_A, t, setup);
			if (useds[i] <= 0x110000) {
				CHECK(r == SLOT_TAB_E_LEAVE, "SETUP refused, LEAVE used %#x: %s", useds[i],
				      slot_tab_err_name(r));
				continue;
			}
			memcpy(t, g, sizeof(t));	/* BACK gives the golden names */
			put32(t + 4 + 32 * 9 + 16, useds[i]);
			CHECK(r == SLOT_TAB_OK && u32at(setup + 4 + 32 * 9 + 16) == useds[i] - 0xE0000 &&
			      slot_table_build(SLOT_TAB_BACK, SLOT_A, setup, out) == SLOT_TAB_OK &&
			      !memcmp(out, t, FLASH_TABLE_BYTES), "SETUP with LEAVE used %#x, then BACK: "
			      "the golden table with that used value byte for byte", useds[i]);
		}
		CHECK(!strcmp(slot_tab_err_name(SLOT_TAB_E_LEAVE), "leave"), "reason name leave");
	}
	/* RELOCATE then BACK is the golden table again (the round trip of plan 14 step 5) */
	CHECK(slot_table_build(SLOT_TAB_RELOCATE, SLOT_STOCK, g, t) == SLOT_TAB_OK &&
	      slot_table_build(SLOT_TAB_BACK, SLOT_A, t, out) == SLOT_TAB_OK && !memcmp(out, g, sizeof(g)),
	      "RELOCATE, then BACK: golden");
}

static void reset_slots(void)
{
	guard_set = guard_running = guard_inactive = 0;
}

static void test_slot_guard(void)
{
	uint8_t page[FLASH_PAGE], t[FLASH_TABLE_BYTES], want[FLASH_TABLE_BYTES], work[1024];
	uint8_t *copy;
	uint32_t i, before, why;
	enum flash_err e;

	chip = malloc(FLASH_SIZE);
	copy = malloc(FLASH_SIZE);
	for (i = 0; i < FLASH_SIZE; i++)
		chip[i] = (uint8_t)(i * 13 + (i >> 11));
	memset(page, 0x3C, sizeof(page));
	reset_slots();

	/* nothing before flash_slots_set */
	before = s1_erases + s1_writes;
	CHECK(flash_slot_erase(SLOT_B) == FLASH_E_BOUNDS && flash_slot_write(SLOT_B, page) ==
	      FLASH_E_BOUNDS && flash_slot_erase(0) == FLASH_E_BOUNDS &&
	      flash_slot_write(0, page) == FLASH_E_BOUNDS && s1_erases + s1_writes == before &&
	      !flash_slot_inactive(), "no slot write before flash_slots_set (not even at 0)");

	/* slot A runs: B is the inactive slot, set once */
	CHECK(flash_slots_set(SLOT_A, SLOT_STOCK) == SLOT_B && flash_slot_inactive() == SLOT_B,
	      "slot A runs: slot B inactive");
	CHECK(flash_slots_set(SLOT_B, SLOT_STOCK) == SLOT_B && flash_slot_inactive() == SLOT_B,
	      "a second flash_slots_set changes nothing");
	{
		struct { uint32_t addr; enum flash_err want; const char *what; } bad[] = {
			{ SLOT_A, FLASH_E_BOUNDS, "the running slot" },
			{ SLOT_A + SLOT_SIZE - FLASH_SECTOR, FLASH_E_BOUNDS, "the running slot's end" },
			{ SLOT_STOCK, FLASH_E_BOUNDS, "the stock program" },
			{ SLOT_BOARD, FLASH_E_BOUNDS, "BOARD at 0x79F000" },
			{ SLOT_BOAR1, FLASH_E_BOUNDS, "BOARD at 0x87F000" },
			{ SLOT_B - FLASH_SECTOR, FLASH_E_BOUNDS, "the sector before slot B" },
			{ SLOT_B + SLOT_SIZE, FLASH_E_BOUNDS, "the sector after slot B" },
			{ FLASH_TABLE, FLASH_E_BOUNDS, "the file table" },
			{ 0, FLASH_E_BOUNDS, "stage 1" },
			{ FLASH_TRIAL_START, FLASH_E_BOUNDS, "the trial record" },
			{ 0xFFFFF000U, FLASH_E_BOUNDS, "a wrapping address" },
			{ SLOT_B + 0x100, FLASH_E_ALIGN, "an unaligned sector" },
		};
		for (i = 0; i < sizeof(bad) / sizeof(bad[0]); i++) {
			before = s1_erases;
			CHECK(flash_slot_erase(bad[i].addr) == bad[i].want && s1_erases == before,
			      "slot erase refused: %s", bad[i].what);
			if (bad[i].want == FLASH_E_ALIGN)
				continue;	/* a page there is inside slot B */
			before = s1_writes;
			CHECK(flash_slot_write(bad[i].addr + 0x100, page) == bad[i].want &&
			      s1_writes == before, "slot write refused before stage 1: %s", bad[i].what);
		}
		before = s1_writes;
		CHECK(flash_slot_write(SLOT_B + 0x10, page) == FLASH_E_ALIGN && s1_writes == before &&
		      flash_slot_write(SLOT_B + SLOT_SIZE - 0x80, page) == FLASH_E_BOUNDS,
		      "slot write: unaligned page, a page across the end");
		CHECK(flash_slot_range_ok(SLOT_B, SLOT_SIZE) && !flash_slot_range_ok(SLOT_B, SLOT_SIZE + 1) &&
		      !flash_slot_range_ok(0xFFFFFFFFU, 2) && !flash_slot_range_ok(SLOT_A, 1),
		      "slot range check without overflow");
	}
	memcpy(copy, chip, FLASH_SIZE);
	CHECK(flash_slot_erase(SLOT_B) == FLASH_OK && flash_slot_erase(SLOT_B + SLOT_SIZE -
	      FLASH_SECTOR) == FLASH_OK, "erase the first and the last sector of slot B");
	memset(copy + SLOT_B, 0xFF, FLASH_SECTOR);
	memset(copy + SLOT_B + SLOT_SIZE - FLASH_SECTOR, 0xFF, FLASH_SECTOR);
	CHECK(flash_slot_write(SLOT_B + 0x200, page) == FLASH_OK && !memcmp(chip + SLOT_B + 0x200, page,
	      FLASH_PAGE), "a page written and read back");
	memcpy(copy + SLOT_B + 0x200, page, FLASH_PAGE);
	CHECK(flash_slot_write(SLOT_B + 0x200, page) == FLASH_OK, "the same page again (no change)");
	page[0] = 0xFF;
	CHECK(flash_slot_write(SLOT_B + 0x200, page) == FLASH_E_VERIFY, "a 1 over a 0 fails the read back");
	page[0] = 0x3C;
	CHECK(!memcmp(copy, chip, FLASH_SIZE), "nothing outside slot B changed");
	CHECK(s1_bad_irq == 0, "IRQs off during every slot erase and write");

	/* slot B runs: A is the inactive slot */
	reset_slots();
	CHECK(flash_slots_set(SLOT_B, SLOT_STOCK) == SLOT_A, "slot B runs: slot A inactive");
	CHECK(flash_slot_erase(SLOT_A) == FLASH_OK && flash_slot_erase(SLOT_B) == FLASH_E_BOUNDS,
	      "slot A written, slot B (running) refused");
	/* the stock program installed into slot B (a vendor update): no inactive slot */
	reset_slots();
	CHECK(flash_slots_set(SLOT_A, SLOT_B) == 0 && flash_slot_erase(SLOT_B) == FLASH_E_BOUNDS &&
	      flash_slot_erase(SLOT_A) == FLASH_E_BOUNDS, "the stock program in slot B: no slot writes");
	reset_slots();
	CHECK(flash_slots_set(SLOT_STOCK, 0) == 0 && flash_slots_set(0, 0) == 0 &&
	      flash_slot_erase(SLOT_A) == FLASH_E_BOUNDS && flash_slot_erase(SLOT_B) == FLASH_E_BOUNDS,
	      "a running slot that is not ours: no slot writes, also later");

	/* the trial sector */
	before = s1_erases + s1_writes;
	CHECK(flash_trial_program(FLASH_TRIAL_SIZE - 1, page, 2) == FLASH_E_BOUNDS &&
	      flash_trial_program(0xFFFFFFFFU, page, 2) == FLASH_E_BOUNDS &&
	      flash_trial_program(FLASH_TRIAL_SIZE, page, 1) == FLASH_E_BOUNDS &&
	      s1_erases + s1_writes == before, "trial record: bytes outside its sector refused");
	CHECK(FLASH_TRIAL_START + FLASH_TRIAL_SIZE == FLASH_KEYS_START &&
	      flash_trial_range_ok(FLASH_TRIAL_START, FLASH_TRIAL_SIZE) &&
	      !flash_trial_range_ok(FLASH_TRIAL_START - 1, 2) &&
	      !flash_trial_range_ok(FLASH_KEYS_START, 1), "trial sector 0xC17000, right below the keys");
	memcpy(copy, chip, FLASH_SIZE);
	CHECK(flash_trial_erase() == FLASH_OK && flash_trial_program(0x100, page, 3) == FLASH_OK &&
	      !memcmp(chip + FLASH_TRIAL_START + 0x100, page, 3), "trial sector erased, bytes written");
	memset(copy + FLASH_TRIAL_START, 0xFF, FLASH_SECTOR);
	memcpy(copy + FLASH_TRIAL_START + 0x100, page, 3);
	CHECK(!memcmp(copy, chip, FLASH_SIZE), "nothing outside the trial sector changed");

	/* flash_table_rewrite: slot A runs, the installed table */
	reset_slots();
	flash_slots_set(SLOT_A, SLOT_STOCK);
	table_installed(t);
	memcpy(chip + FLASH_TABLE, t, FLASH_TABLE_BYTES);
	memset(chip + FLASH_TABLE + FLASH_TABLE_BYTES, 0xFF, FLASH_SECTOR - FLASH_TABLE_BYTES);
	memcpy(copy, chip, FLASH_SIZE);
	CHECK(slot_table_build(SLOT_TAB_SETUP, SLOT_A, t, want) == SLOT_TAB_OK, "expected setup table");
	before = s1_erases;
	e = flash_table_rewrite(SLOT_TAB_SETUP, work, &why);
	CHECK(e == FLASH_OK && why == SLOT_TAB_OK && s1_erases == before + 1, "SETUP written (%s)",
	      flash_err_name(e));
	memcpy(copy + FLASH_TABLE, want, FLASH_TABLE_BYTES);
	CHECK(!memcmp(copy, chip, FLASH_SIZE), "only the table changed: stage 1, the copy at 0x7000, "
	      "the rest of the sector as before");
	before = s1_erases + s1_writes;
	e = flash_table_rewrite(SLOT_TAB_SETUP, work, &why);
	CHECK(e == FLASH_E_TABLE && why == SLOT_TAB_E_DONE && s1_erases + s1_writes == before,
	      "SETUP again refused before any stage 1 call (%s)", slot_tab_err_name(why));
	e = flash_table_rewrite(SLOT_TAB_SWAP, work, &why);
	CHECK(e == FLASH_OK && slot_table_find(chip + FLASH_TABLE, "PROG") == SLOT_B,
	      "SWAP written: PROG is slot B");
	e = flash_table_rewrite(SLOT_TAB_SWAP, work, &why);
	CHECK(e == FLASH_E_TABLE && why == SLOT_TAB_E_RUNNING, "a second SWAP before the reboot refused");
	/* review 2026-11-14 H1: slot B is the next boot's program now */
	before = s1_erases + s1_writes;
	CHECK(flash_slot_inactive() == 0 && flash_slot_erase(SLOT_B) == FLASH_E_BOUNDS &&
	      flash_slot_write(SLOT_B, chip) == FLASH_E_BOUNDS && s1_erases + s1_writes == before,
	      "after a SWAP no slot erase or write until the reboot");
	reset_slots();
	flash_slots_set(SLOT_B, SLOT_STOCK);
	e = flash_table_rewrite(SLOT_TAB_SWAP, work, &why);
	CHECK(e == FLASH_OK && !memcmp(chip + FLASH_TABLE, want, FLASH_TABLE_BYTES),
	      "SWAP back with slot B running: the set up table again");
	reset_slots();
	before = s1_erases + s1_writes;
	e = flash_table_rewrite(SLOT_TAB_SWAP, work, &why);
	CHECK(e == FLASH_E_TABLE && why == SLOT_TAB_E_RUNNING && s1_erases + s1_writes == before,
	      "no table write without a running slot of ours");
	/* plan 14: a normal build refuses the helper's table operations */
	flash_slots_set(SLOT_A, SLOT_STOCK);
	e = flash_table_rewrite(SLOT_TAB_BACK, work, &why);
	CHECK(e == FLASH_E_TABLE && why == SLOT_TAB_E_OP && s1_erases + s1_writes == before,
	      "normal build: BACK refused (op) before any stage 1 call");
	e = flash_table_rewrite(SLOT_TAB_RELOCATE, work, &why);
	CHECK(e == FLASH_E_TABLE && why == SLOT_TAB_E_OP && s1_erases + s1_writes == before,
	      "normal build: RELOCATE refused (op)");
	reset_slots();
	flash_slots_set(SLOT_A, SLOT_STOCK);
	chip[FLASH_TABLE + 0x800] = 0x00;
	before = s1_erases + s1_writes;
	e = flash_table_rewrite(SLOT_TAB_SWAP, work, &why);
	CHECK(e == FLASH_E_TABLE && why == SLOT_TAB_E_SECTOR && s1_erases + s1_writes == before,
	      "refused when the rest of the table sector is not blank");
	chip[FLASH_TABLE + 0x800] = 0xFF;
	memcpy(t, want, sizeof(t));
	t[4 + 32 * 4 + 20] ^= 1;	/* a byte the stock entries check covers, not the builder */
	CHECK(!stock_kept(want, t), "the stock entries check sees a changed byte of PROG1");
	t[4 + 32 * 4 + 20] ^= 1;
	t[4 + 32 * 6 + 3] ^= 1;
	CHECK(stock_kept(want, t), "the stock entries check ignores PROG's name");
	/* stage 1 failures: retried 3 times; a table left blank is refused later */
	s1_corrupt_write = 1;
	before = s1_erases;
	e = flash_table_rewrite(SLOT_TAB_SWAP, work, &why);
	CHECK(e == FLASH_E_VERIFY && s1_erases == before + 4, "a read back mismatch: 3 tries, "
	      "then the old table once (%s)", flash_err_name(e));
	s1_corrupt_write = 0;
	memcpy(chip + FLASH_TABLE, want, FLASH_TABLE_BYTES);
	/* the 3 tries fail (each first page: WRITE_TRIES stage 1 calls), the
	 * old table goes back (review 2026-11-14, L1) */
	s1_clears_i = 0;		/* retries inside one section, as below */
	s1_fail_writes = 3 * WRITE_TRIES;
	before = s1_erases;
	e = flash_table_rewrite(SLOT_TAB_SWAP, work, &why);
	s1_fail_writes = 0;
	s1_clears_i = 1;
	CHECK(e == FLASH_E_STAGE1 && s1_erases == before + 4 &&
	      !memcmp(chip + FLASH_TABLE, want, FLASH_TABLE_BYTES),
	      "3 failed tries: the table read at the start is written back (%s)", flash_err_name(e));
	CHECK(flash_slot_inactive() == SLOT_B, "a failed swap keeps the inactive slot");
	s1_clears_i = 0;
	s1_fail_writes = 100;
	e = flash_table_rewrite(SLOT_TAB_SWAP, work, &why);
	s1_fail_writes = 0;
	s1_clears_i = 1;
	CHECK(e == FLASH_E_STAGE1 && chip[FLASH_TABLE] == 0xFF, "writes failing: the table is left "
	      "erased (the power loss window of README \"Bluetooth update\")");
	e = flash_table_rewrite(SLOT_TAB_SWAP, work, &why);
	CHECK(e == FLASH_E_TABLE && why == SLOT_TAB_E_COUNT, "an erased table is never written (%s)",
	      slot_tab_err_name(why));
	CHECK(!memcmp(copy, chip, FLASH_TABLE) &&
	      !memcmp(copy + FLASH_TABLE + FLASH_SECTOR, chip + FLASH_TABLE + FLASH_SECTOR,
		      FLASH_SIZE - FLASH_TABLE - FLASH_SECTOR), "nothing outside the table sector changed");
	CHECK(s1_bad_irq == 0, "IRQs off during every table erase and write");
	free(copy);
	free(chip);
	reset_slots();
}

/* program n bytes of src at rec + at as NOR does, cut after byte k with
 * the bits of byte k cleared only where mask has them */
static void nor_partial(uint8_t *rec, uint32_t at, const uint8_t *src, uint32_t n, uint32_t k,
			uint8_t mask)
{
	uint32_t i;

	for (i = 0; i < n && i < k; i++)
		rec[at + i] &= src[i];
	if (k < n)
		rec[at + k] &= (uint8_t)(src[k] | ~mask);
}

static void test_trial(void)
{
	uint8_t rec[SLOT_TRIAL_BYTES], hdr[16], hhdr[16], notes[SLOT_NOTES * 4];
	static const uint8_t zero[4];
	struct slot_trial t;
	uint32_t i, k, m, opens, wrong, n, h;

	memset(rec, 0xFF, sizeof(rec));
	slot_trial_parse(rec, &t);
	CHECK(t.state == SLOT_TRIAL_NONE && slot_trial_action(&t, SLOT_A) == SLOT_ACT_NONE,
	      "blank record: none, nothing to do");
	slot_trial_header(hdr, SLOT_B, 5, 0);
	CHECK(u32at(hdr) == SLOT_TRIAL_MAGIC && u32at(hdr + 4) == SLOT_B && u32at(hdr + 8) == 5 &&
	      !memcmp(hdr, "TBXT", 4), "header: magic TBXT, slot, generation");
	memcpy(rec, hdr, 16);
	slot_trial_parse(rec, &t);
	CHECK(t.state == SLOT_TRIAL_OPEN && t.slot == SLOT_B && t.gen == 5 && !t.marks && !t.hand,
	      "trial of slot B open, no boot yet, not by hand");
	/* the header of a swap by hand: TBXM, the same fields, covered by the CRC */
	slot_trial_header(hhdr, SLOT_A, 9, 1);
	CHECK(u32at(hhdr) == SLOT_TRIAL_MAGIC_HAND && !memcmp(hhdr, "TBXM", 4) && u32at(hhdr + 4) == SLOT_A &&
	      u32at(hhdr + 8) == 9 && u32at(hhdr + 12) != u32at(hdr + 12), "header by hand: magic TBXM, "
	      "slot, generation, its own CRC");
	memset(rec, 0xFF, sizeof(rec));
	memcpy(rec, hhdr, 16);
	slot_trial_parse(rec, &t);
	CHECK(t.state == SLOT_TRIAL_OPEN && t.slot == SLOT_A && t.gen == 9 && !t.marks && t.hand,
	      "TBXM: open trial of slot A by hand");
	rec[SLOT_TRIAL_MARK_AT] = rec[SLOT_TRIAL_MARK_AT + 1] = rec[SLOT_TRIAL_MARK_AT + 2] = 0;
	slot_trial_parse(rec, &t);
	CHECK(t.hand && t.marks == 3 && slot_trial_action(&t, SLOT_A) == SLOT_ACT_REVERT &&
	      slot_trial_action(&t, SLOT_B) == SLOT_ACT_CLOSE, "TBXM with 3 marks: revert as any trial; "
	      "closed if the other slot runs");
	put32(rec + SLOT_TRIAL_CONF_AT, 0);
	slot_trial_parse(rec, &t);
	CHECK(t.state == SLOT_TRIAL_CONFIRMED && t.hand, "TBXM confirmed");
	memset(rec, 0xFF, sizeof(rec));
	memcpy(rec, hhdr, 16);
	rec[9] ^= 0x01;
	slot_trial_parse(rec, &t);
	CHECK(t.state == SLOT_TRIAL_DAMAGED && !t.hand, "TBXM with a bad CRC: damaged");
	memcpy(rec, hdr, 16);
	memcpy(rec, "TBXM", 4);			/* the magic changed, the CRC of TBXT kept */
	slot_trial_parse(rec, &t);
	CHECK(t.state == SLOT_TRIAL_DAMAGED, "the magic is covered by the CRC: TBXM with TBXT's CRC is damaged");
	memcpy(rec, "TBXX", 4);
	put32(rec + 12, 0);
	slot_trial_parse(rec, &t);
	CHECK(t.state == SLOT_TRIAL_DAMAGED, "another magic: damaged");
	memset(rec, 0xFF, sizeof(rec));
	memcpy(rec, hdr, 16);
	slot_trial_parse(rec, &t);
	CHECK(slot_trial_action(&t, SLOT_A) == SLOT_ACT_CLOSE,
	      "power loss between the record and the swap: slot A runs, the record is closed");
	for (m = 0; m < 6; m++) {
		slot_trial_parse(rec, &t);
		CHECK(t.marks == m && slot_trial_action(&t, SLOT_B) == (m < SLOT_TRIAL_BOOTS ?
		      SLOT_ACT_COUNT : SLOT_ACT_REVERT), "%u boots counted: %s", m,
		      m < SLOT_TRIAL_BOOTS ? "count this one" : "revert");
		rec[SLOT_TRIAL_MARK_AT + m] = 0;
	}
	memset(rec + SLOT_TRIAL_MARK_AT, 0xFF, SLOT_TRIAL_MARKS);
	rec[SLOT_TRIAL_MARK_AT] = 0;
	rec[SLOT_TRIAL_MARK_AT + 1] = 0x7F;	/* a mark cut by a power loss counts */
	slot_trial_parse(rec, &t);
	CHECK(t.marks == 2, "a half written boot mark counts (%u)", t.marks);
	put32(rec + SLOT_TRIAL_CONF_AT, 0xFFFF7FFFU);	/* cut confirmation */
	slot_trial_parse(rec, &t);
	CHECK(t.state == SLOT_TRIAL_CONFIRMED && slot_trial_action(&t, SLOT_B) == SLOT_ACT_NONE,
	      "a half written confirmation counts: confirmed, nothing to do");
	put32(rec + SLOT_TRIAL_CLOSE_AT, 0xFEFFFFFFU);
	slot_trial_parse(rec, &t);
	CHECK(t.state == SLOT_TRIAL_CLOSED && slot_trial_action(&t, SLOT_B) == SLOT_ACT_NONE,
	      "closed wins over confirmed");
	memcpy(rec, hdr, 16);
	memset(rec + 16, 0xFF, sizeof(rec) - 16);
	rec[6] ^= 0x10;
	slot_trial_parse(rec, &t);
	CHECK(t.state == SLOT_TRIAL_DAMAGED && slot_trial_action(&t, SLOT_B) == SLOT_ACT_NONE,
	      "a damaged header: no trial");

	/* power cuts while the header is programmed (TBXT, then TBXM): never
	 * an open trial unless all 16 bytes are in; nothing else than none or
	 * damaged */
	for (h = 0; h < 2; h++) {
		const uint8_t *want = h ? hhdr : hdr;

		opens = wrong = 0;
		for (k = 0; k <= 16; k++)
			for (m = 0; m < 256; m += (k == 16 ? 256 : 1)) {
				memset(rec, 0xFF, sizeof(rec));
				nor_partial(rec, 0, want, 16, k, (uint8_t)m);
				slot_trial_parse(rec, &t);
				if (t.state == SLOT_TRIAL_OPEN)
					opens++;
				if (t.state == SLOT_TRIAL_OPEN ? memcmp(rec, want, 16) != 0 || t.hand != h :
				    t.state != SLOT_TRIAL_NONE && t.state != SLOT_TRIAL_DAMAGED)
					wrong++;
				if (t.state == SLOT_TRIAL_NONE && memcmp(rec, "\xff\xff\xff\xff\xff\xff\xff\xff"
								 "\xff\xff\xff\xff\xff\xff\xff\xff", 16))
					wrong++;
			}
		CHECK(wrong == 0 && opens >= 1, "%s header cut at every byte and bit: open only when complete "
		      "(%u open, %u wrong)", h ? "TBXM" : "TBXT", opens, wrong);
	}
	/* cuts while a word is programmed: unchanged or written, never in between */
	for (k = 0, wrong = 0; k <= 4; k++)
		for (m = 0; m < 256; m++) {
			memcpy(rec, hdr, 16);
			memset(rec + 16, 0xFF, sizeof(rec) - 16);
			nor_partial(rec, SLOT_TRIAL_CONF_AT, zero, 4, k, (uint8_t)m);
			slot_trial_parse(rec, &t);
			n = memcmp(rec + SLOT_TRIAL_CONF_AT, "\xff\xff\xff\xff", 4) != 0;
			if (t.state != (n ? SLOT_TRIAL_CONFIRMED : SLOT_TRIAL_OPEN))
				wrong++;
		}
	CHECK(wrong == 0, "confirmation cut at every byte and bit: open before, confirmed after");

	/* change notes */
	memset(notes, 0xFF, sizeof(notes));
	CHECK(!slot_notes_has(notes, SLOT_A) && slot_notes_used(notes) == 0, "no notes");
	put32(notes, SLOT_B);
	put32(notes + 4, SLOT_A);
	CHECK(slot_notes_has(notes, SLOT_A) && slot_notes_has(notes, SLOT_B) &&
	      slot_notes_used(notes) == 2, "two notes");
	for (i = 0; i < SLOT_NOTES; i++)
		put32(notes + 4 * i, SLOT_B);
	CHECK(slot_notes_used(notes) == SLOT_NOTES && !slot_notes_has(notes, SLOT_A), "notes full");
	CHECK(!strcmp(slot_trial_name(SLOT_TRIAL_OPEN), "open") &&
	      !strcmp(slot_tab_err_name(SLOT_TAB_E_RUNNING), "running"), "names");
}

int main(void)
{
	test_crc();
	test_settings();
	test_store_basic();
	test_power_cuts();
	test_failures();
	test_wear();
	test_flash_layer();
	test_slot_table();
	test_slot_table_maint();
	test_slot_guard();
	test_trial();
	printf("host_store_units: %d of %d checks failed\n", failures, checks);
	return failures ? 1 : 0;
}
