/*
 * store.c: a small record store in a few flash sectors that survives a
 * power loss at any point, the settings record and the save schedule.
 * Pure code: the flash goes through struct store_hal (flash.c on the
 * target; a simulated NOR flash with power cuts at every byte boundary of
 * every erase and write in test/host_store_units.c).
 *
 * Layout: a ring of 256 byte pages over the region (FLASH_STORE_*, 4
 * sectors of 4 KiB = 64 pages), one record per page:
 *   +0  u32 magic "TBS1"
 *   +4  u32 sequence number (1, 2, ...; the highest valid one is newest)
 *   +8  u16 payload length, +10 u16 its complement
 *   +12 payload, then u32 CRC32 (zlib) of bytes 0 .. 12 + length - 1
 *   rest 0xFF
 * Open: scan every page, keep the valid record with the highest sequence
 * number; the next write goes to the page after it.
 * Append: the page after the newest record; at the start of a sector the
 * sector is erased first, but never the sector that holds the newest
 * record (the ring would have to wrap all the way, which fails instead);
 * a page that does not read blank (a write cut short) is skipped; every
 * write is read back by the HAL. A power cut during an erase leaves the
 * newest record untouched in another sector; during a write the new page
 * fails its CRC and the newest record is still the old one. So a read
 * after any cut yields the old or the new record, never neither.
 * Wear: a sector is erased once per 16 records, so with the save schedule
 * below (at most one write per 30 s) each sector sees at most one erase
 * per 32 minutes of continuous changes.
 *
 * Settings record (payload, SETTINGS_BYTES): version, brightness level,
 * mode, 12 h flag, clock colour (versions up to 6; written 0 from 7), animation file, animation number (u16),
 * volume, key click (version 2), bt (version 3), clock in MHz, 120 or 240
 * (version 4), music_anim 0 or 1 (version 5), then (version 6, plan 12)
 * the ALARMS alarm records of 8 bytes: on, hour, minute, days (bit 0
 * Monday .. bit 6 Sunday, 0 once), sound, volume, two spare bytes written
 * 0, then (version 7, plan 16) 9 bytes: hour colour auto flag (0 or 1) and
 * its R, G, B, minute colour auto flag and its R, G, B, clock font, then
 * (version 8, plan 16 D9) 6 bytes: bright_auto (0 or 1), night level
 * (1..15), night_from and night_to (u16 each, minutes of the day, < 1440);
 * version 9 has the same fields, its volumes on the 0.5 dB curve (README
 * "Volume curve"): a record of version 8 or older loads its volume and the
 * alarm volumes converted to the same loudness (aud_vol_from_v8); version 10
 * (plan 21) adds 10 bytes at 44: holiday from and to (u16 each, days since
 * 2000-01-01, both 0: none, else from <= to), the holiday's alarm mask (1..3),
 * visualiser style (0..11), its colour mode (0 clock, 1 rainbow), face (0..5),
 * night face flag, loudness (0 or 1); music_anim may be 2 from version 10; version 11
 * (plan 23) adds 1 byte at 54: auto connect (0 or 1; a version 10 or older record loads
 * it on, the default). Version 12 (plan 24, 120 bytes) keeps bytes 0..54 as version 11
 * and adds alarms 3..10 at 55..118 (8 bytes each as alarms 1 and 2) and the holiday's
 * alarm bits 8..15 at 119 (its mask 1..0x3FF, bits 0..7 stay at 48); in every alarm
 * record byte 6 is now bit 0 in use, bits 4..7 the snooze times (0 no limit, 1..15),
 * bits 1..3 0, and byte 7 the snooze minutes (0 off, 1..60); an alarm that is on must be
 * in use. A version 11 or older record loads alarms 1 and 2 in use with a 9 min snooze
 * and no limit (their spare bytes ignored), alarms 3..10 free, and its holiday mask
 * 1 or 2 as it is, 3 (both alarms, which was every alarm) as 0x3FF. A record
 * of version 6 or older loads its clock colour as the hour colour (0: auto,
 * 1..6: that preset's RGB), the minute white, font 0. Out of range fields are set to their defaults one by one (an alarm
 * with any field out of range as a whole, so it is off); an older record
 * loads with the newer fields at their defaults (version 5: both alarms
 * off).
 *
 * Save schedule: a change marks the settings dirty; they are written once
 * nothing changed for SAVE_QUIET_MS and the previous write is at least
 * SAVE_MIN_GAP_MS old (also a failed write counts, so a failing flash is
 * not hammered).
 */
#include "app.h"
#include "audio.h"

uint32_t store_crc32(uint32_t crc, const void *p, uint32_t n)
{
	const uint8_t *b = p;
	uint32_t k;

	crc = ~crc;
	while (n--) {
		crc ^= *b++;
		for (k = 0; k < 8; k++)
			crc = crc >> 1 ^ (0xEDB88320U & (0U - (crc & 1)));
	}
	return ~crc;
}

static uint32_t get32(const uint8_t *p)
{
	return (uint32_t)p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 |
	       (uint32_t)p[3] << 24;
}

static void put32(uint8_t *p, uint32_t v)
{
	p[0] = (uint8_t)v;
	p[1] = (uint8_t)(v >> 8);
	p[2] = (uint8_t)(v >> 16);
	p[3] = (uint8_t)(v >> 24);
}

/* payload length of a valid record in page b, or -1 */
static int32_t record_len(const uint8_t *b)
{
	uint32_t len = (uint32_t)b[8] | (uint32_t)b[9] << 8;
	uint32_t inv = (uint32_t)b[10] | (uint32_t)b[11] << 8;

	if (get32(b) != STORE_MAGIC || (len ^ inv) != 0xFFFF || len > STORE_PAYLOAD_MAX ||
	    !get32(b + 4))
		return -1;
	if (store_crc32(0, b, STORE_HDR + len) != get32(b + STORE_HDR + len))
		return -1;
	return (int32_t)len;
}

static uint32_t blank(const uint8_t *b)
{
	uint32_t i;

	for (i = 0; i < FLASH_PAGE; i++)
		if (b[i] != 0xFF)
			return 0;
	return 1;
}

static uint32_t next_page(const struct store *s, uint32_t p)
{
	p += FLASH_PAGE;
	return p >= s->base + s->size ? s->base : p;
}

uint32_t store_open(struct store *s, const struct store_hal *hal, uint32_t base,
		    uint32_t size, uint8_t *payload, uint32_t max)
{
	uint8_t b[FLASH_PAGE];
	uint32_t p, seq, n = 0, i;
	int32_t len;

	memset(s, 0, sizeof(*s));
	s->hal = hal;
	s->base = base;
	s->size = size;
	s->next = base;
	for (p = base; p < base + size; p += FLASH_PAGE) {
		if (!hal->read(p, b, FLASH_PAGE)) {
			s->invalid++;
			continue;
		}
		len = record_len(b);
		if (len < 0) {
			if (blank(b))
				s->blank++;
			else
				s->invalid++;
			continue;
		}
		s->valid++;
		seq = get32(b + 4);
		if (seq <= s->seq)
			continue;
		s->seq = seq;
		s->at = p;
		n = (uint32_t)len < max ? (uint32_t)len : max;
		for (i = 0; i < n; i++)
			payload[i] = b[STORE_HDR + i];
	}
	if (s->seq)
		s->next = next_page(s, s->at);
	return n;
}

int store_append(struct store *s, const uint8_t *payload, uint32_t len)
{
	uint8_t b[FLASH_PAGE], r[FLASH_PAGE];
	uint32_t p = s->next, tries, i, sector_at = s->at & ~(FLASH_SECTOR - 1);

	if (len > STORE_PAYLOAD_MAX)
		return -1;
	memset(b, 0xFF, sizeof(b));
	put32(b, STORE_MAGIC);
	put32(b + 4, s->seq + 1);
	b[8] = (uint8_t)len;
	b[9] = (uint8_t)(len >> 8);
	b[10] = (uint8_t)~len;
	b[11] = (uint8_t)(~len >> 8);
	for (i = 0; i < len; i++)
		b[STORE_HDR + i] = payload[i];
	put32(b + STORE_HDR + len, store_crc32(0, b, STORE_HDR + len));

	for (tries = 0; tries < s->size / FLASH_PAGE; tries++, p = next_page(s, p)) {
		if (s->seq && (p & ~(FLASH_SECTOR - 1)) == sector_at && p <= s->at)
			break;		/* wrapped round to the newest record */
		if (!(p & (FLASH_SECTOR - 1))) {
			s->erases++;
			if (s->hal->erase(p)) {
				s->failures++;
				p = (p | (FLASH_SECTOR - 1)) + 1 - FLASH_PAGE;	/* next sector */
				continue;
			}
		} else if (!s->hal->read(p, r, FLASH_PAGE) || !blank(r)) {
			s->skipped++;
			continue;
		}
		s->writes++;
		if (s->hal->write(p, b)) {
			s->failures++;
			continue;
		}
		s->seq++;
		s->at = p;
		s->next = next_page(s, p);
		return 0;
	}
	s->failures++;
	return -1;
}

uint32_t store_find(const struct store *s, uint32_t (*ok)(const uint8_t *payload, uint32_t len),
		    uint8_t *payload, uint32_t max, uint32_t *seq)
{
	uint8_t b[FLASH_PAGE];
	uint32_t p, q, n = 0, i;
	int32_t len;

	*seq = 0;
	for (p = s->base; p < s->base + s->size; p += FLASH_PAGE) {
		if (!s->hal->read(p, b, FLASH_PAGE) || (len = record_len(b)) < 0)
			continue;
		q = get32(b + 4);
		if (q <= *seq || !ok(b + STORE_HDR, (uint32_t)len))
			continue;
		*seq = q;
		n = (uint32_t)len < max ? (uint32_t)len : max;
		for (i = 0; i < n; i++)
			payload[i] = b[STORE_HDR + i];
	}
	return n;
}

/* ---- settings ------------------------------------------------------------------------- */

_Static_assert(SETTINGS_BYTES == 120U && SETTINGS_HOLIDAY_HI == 119U, "the version 12 layout");
_Static_assert(SETTINGS_BYTES <= STORE_PAYLOAD_MAX, "the settings record fits one store page");
_Static_assert(sizeof(struct alarm_rec) == ALARM_BYTES, "an alarm record is ALARM_BYTES");

/* plan 12: off, alarm 2 at 09:00 Saturday and Sunday, the others at 07:00 Monday to
 * Friday, the default sound and volume; plan 24: alarms 1 and 2 in use (the two of the
 * earlier versions), 3..10 free; every one a 9 min snooze, no limit */
void settings_alarm_default(struct alarm_rec *a, uint32_t i)
{
	memset(a, 0, sizeof(*a));
	a->hour = (uint8_t)(i == 1 ? 9 : 7);
	a->days = (uint8_t)(i == 1 ? 0x60 : 0x1F);
	a->sound = ALARM_SOUND_DEFAULT;
	a->vol = ALARM_VOL_DEFAULT;
	a->use = (uint8_t)(i < SETTINGS_OLD_ALARMS ? ALARM_USED : 0);
	a->snooze = ALARM_SNOOZE_DEFAULT;
}

/* where alarm i is in a record: 1 and 2 at 13 (since version 6), 3..10 at 55 (version 12) */
static uint32_t alarm_at(uint32_t i)
{
	return i < SETTINGS_OLD_ALARMS ? SETTINGS_V5_BYTES + i * ALARM_BYTES :
	       SETTINGS_ALARMS_AT + (i - SETTINGS_OLD_ALARMS) * ALARM_BYTES;
}

static const uint8_t preset_rgb[FACE_CLOCK_COLOURS][3] = {
	{ 255, 255, 255 }, { 255, 0, 0 }, { 0, 255, 0 }, { 0, 96, 255 },
	{ 255, 200, 0 }, { 0, 255, 255 },
};

const uint8_t *settings_preset_rgb(uint32_t n)
{
	return n >= 1 && n <= FACE_CLOCK_COLOURS ? preset_rgb[n - 1] : 0;
}

uint32_t settings_hour_preset(const struct settings *s)
{
	uint32_t n;

	if (s->hour_auto)
		return 0;
	for (n = 1; n <= FACE_CLOCK_COLOURS; n++)
		if (!memcmp(s->hour_rgb, preset_rgb[n - 1], 3))
			return n;
	return 0;
}

void settings_set_hour_preset(struct settings *s, uint32_t n)
{
	s->hour_auto = n < 1 || n > FACE_CLOCK_COLOURS;
	if (s->hour_auto)
		memset(s->hour_rgb, 0, sizeof(s->hour_rgb));
	else
		memcpy(s->hour_rgb, preset_rgb[n - 1], 3);
}

void settings_default(struct settings *s)
{
	uint32_t i;

	memset(s, 0, sizeof(*s));	/* the padding too: records compare with memcmp */
	s->bright = 6;			/* 40 %, as the platform demo */
	s->mode = MODE_CLOCK;
	s->hour12 = 0;
	s->hour_auto = 1;
	s->minute_auto = 0;
	memset(s->minute_rgb, 255, sizeof(s->minute_rgb));
	s->font = 0;
	s->night_bright = 1;
	s->night_from = NIGHT_FROM_DEFAULT;
	s->night_to = NIGHT_TO_DEFAULT;
	s->anim_file = AS_MOVIE;
	s->anim = 0;
	s->volume = SETTINGS_VOLUME_DEFAULT;
	s->keyclick = 0;
	s->bt = 1;			/* radio on at boot (decision D5) */
	s->clock = SETTINGS_CLOCK_DEFAULT;
	s->music_anim = 0;		/* the clock face while music plays */
	s->holiday_mask = HOLIDAY_ALL;	/* for when a holiday is set */
	s->auto_connect = 1;		/* plan 23: page the last phone */
	for (i = 0; i < ALARMS; i++)
		settings_alarm_default(&s->alarm[i], i);
}

uint32_t bright_is_night(const struct settings *s, uint32_t known, uint32_t minute)
{
	uint32_t f = s->night_from, t = s->night_to;

	if (!s->bright_auto || !known || f == t)
		return 0;
	return f < t ? minute >= f && minute < t : minute >= f || minute < t;
}

uint32_t bright_level(const struct settings *s, uint32_t known, uint32_t minute)
{
	return bright_is_night(s, known, minute) ? s->night_bright : s->bright;
}

void bright_set_level(struct settings *s, uint32_t known, uint32_t minute, uint32_t level)
{
	if (bright_is_night(s, known, minute))
		s->night_bright = (uint8_t)level;
	else
		s->bright = (uint8_t)level;
}

uint32_t bright_step_to(uint32_t cur, uint32_t target)
{
	return cur < target ? cur + 1 : cur > target ? cur - 1 : cur;
}

uint32_t face_show(const struct settings *s, uint32_t known, uint32_t minute)
{
	return s->night_face && bright_is_night(s, known, minute) ? FACE_NIGHT : s->face;
}

uint32_t settings_encode(const struct settings *s, uint8_t *b)
{
	const struct alarm_rec *a;
	uint8_t *p;
	uint32_t i;

	b[0] = SETTINGS_VERSION;
	b[1] = s->bright;
	b[2] = s->mode;
	b[3] = s->hour12;
	b[4] = 0;
	b[5] = s->anim_file;
	b[6] = (uint8_t)s->anim;
	b[7] = (uint8_t)(s->anim >> 8);
	b[8] = s->volume;
	b[9] = s->keyclick;
	b[10] = s->bt;
	b[11] = s->clock;
	b[12] = s->music_anim;
	for (i = 0; i < ALARMS; i++) {
		a = &s->alarm[i];
		p = b + alarm_at(i);
		p[0] = a->on;
		p[1] = a->hour;
		p[2] = a->min;
		p[3] = a->days;
		p[4] = a->sound;
		p[5] = a->vol;
		p[6] = a->use;
		p[7] = a->snooze;
	}
	p = b + SETTINGS_V6_BYTES;
	p[0] = s->hour_auto;
	memcpy(p + 1, s->hour_rgb, 3);
	p[4] = s->minute_auto;
	memcpy(p + 5, s->minute_rgb, 3);
	p[8] = s->font;
	p = b + SETTINGS_V7_BYTES;
	p[0] = s->bright_auto;
	p[1] = s->night_bright;
	p[2] = (uint8_t)s->night_from;
	p[3] = (uint8_t)(s->night_from >> 8);
	p[4] = (uint8_t)s->night_to;
	p[5] = (uint8_t)(s->night_to >> 8);
	p = b + SETTINGS_V9_BYTES;
	p[0] = (uint8_t)s->holiday_from;
	p[1] = (uint8_t)(s->holiday_from >> 8);
	p[2] = (uint8_t)s->holiday_to;
	p[3] = (uint8_t)(s->holiday_to >> 8);
	p[4] = (uint8_t)s->holiday_mask;
	p[5] = s->vis_style;
	p[6] = s->vis_rainbow;
	p[7] = s->face;
	p[8] = s->night_face;
	p[9] = s->loudness;
	b[SETTINGS_V10_BYTES] = s->auto_connect;
	b[SETTINGS_HOLIDAY_HI] = (uint8_t)(s->holiday_mask >> 8);
	return SETTINGS_BYTES;
}

/* a stored volume: version 8 and older on the vendor curve, converted to the
 * same loudness on the 0.5 dB curve where it is read (a default that stands in
 * for a missing or bad field is a number of the new curve already) */
static uint8_t vol_in(const uint8_t *b, uint8_t v)
{
	return (uint8_t)(b[0] < 9 ? aud_vol_from_v8(v) : v);
}

int settings_decode(const uint8_t *b, uint32_t len, struct settings *s)
{
	struct settings d;
	const uint8_t *p;
	uint32_t i, from, to, mask, v12 = b[0] >= 12, n = v12 ? ALARMS : SETTINGS_OLD_ALARMS;
	int fixed = 0;

	settings_default(&d);
	*s = d;
	if (!(len == SETTINGS_BYTES && b[0] == SETTINGS_VERSION) &&
	    !(len == SETTINGS_V11_BYTES && b[0] == 11) &&
	    !(len == SETTINGS_V10_BYTES && b[0] == 10) &&
	    !(len == SETTINGS_V9_BYTES && (b[0] == 9 || b[0] == 8)) &&
	    !(len == SETTINGS_V7_BYTES && b[0] == 7) &&
	    !(len == SETTINGS_V6_BYTES && b[0] == 6) &&
	    !(len == SETTINGS_V5_BYTES && b[0] == 5) &&
	    !(len == SETTINGS_V4_BYTES && b[0] == 4) &&
	    !(len == SETTINGS_V3_BYTES && b[0] == 3) &&
	    !(len == SETTINGS_V2_BYTES && b[0] == 2) &&
	    !(len == SETTINGS_V1_BYTES && b[0] == 1))
		return -1;
	if (b[1] >= 1 && b[1] <= 15)
		s->bright = b[1];
	else
		fixed++;
	if (b[2] < MODE_COUNT)
		s->mode = b[2];
	else
		fixed++;
	if (b[3] <= 1)
		s->hour12 = b[3];
	else
		fixed++;
	if (b[0] < 7) {		/* from version 7 the colours follow the alarms */
		if (b[4] <= FACE_CLOCK_COLOURS)
			settings_set_hour_preset(s, b[4]);
		else
			fixed++;
	}
	if (b[5] < AS_NFILES) {
		s->anim_file = b[5];
		s->anim = (uint16_t)(b[6] | b[7] << 8);
	} else {
		fixed++;
	}
	if (len < SETTINGS_V2_BYTES)
		return fixed;		/* version 1: volume, key click, bt, clock and music_anim default */
	if (b[8] <= 100)
		s->volume = vol_in(b, b[8]);
	else
		fixed++;
	if (b[9] <= 1)
		s->keyclick = b[9];
	else
		fixed++;
	if (len < SETTINGS_V3_BYTES)
		return fixed;		/* version 2: bt and clock default */
	if (b[10] <= 1)
		s->bt = b[10];
	else
		fixed++;
	if (len < SETTINGS_V4_BYTES)
		return fixed;		/* version 3: clock and music_anim default */
	if (b[11] == 120 || b[11] == 240)
		s->clock = b[11];
	else
		fixed++;
	if (len < SETTINGS_V5_BYTES)
		return fixed;		/* version 4: music_anim default */
	if (b[12] <= (b[0] >= 10 ? MUSIC_VIS : MUSIC_ANIM))
		s->music_anim = b[12];
	else
		fixed++;
	if (len < SETTINGS_V6_BYTES)
		return fixed;		/* version 5: the alarms default (off) */
	/* an alarm with a field out of range keeps its defaults (off); before version 12 the
	 * two alarms of the record keep their default use and snooze (in use, 9 min, no limit;
	 * the spare bytes ignored), alarms 3..10 their defaults (free) */
	for (i = 0; i < n; i++) {
		p = b + alarm_at(i);
		if (p[0] > 1 || p[1] > 23 || p[2] > 59 || p[3] > 0x7F || p[4] > ALARM_SOUNDS_MAX ||
		    p[5] > 100 || (v12 && ((p[6] & 0x0EU) || p[7] > ALARM_SNOOZE_MAX ||
					   (p[0] && !(p[6] & ALARM_USED))))) {
			fixed++;
			continue;
		}
		if (v12) {
			s->alarm[i].use = p[6];
			s->alarm[i].snooze = p[7];
		}
		s->alarm[i].on = p[0];
		s->alarm[i].hour = p[1];
		s->alarm[i].min = p[2];
		s->alarm[i].days = p[3];
		s->alarm[i].sound = p[4];
		s->alarm[i].vol = vol_in(b, p[5]);
	}
	if (len < SETTINGS_V7_BYTES)
		return fixed;		/* version 6: the colour of byte 4, minute white, font 0 */
	p = b + SETTINGS_V6_BYTES;
	if (p[0] <= 1 && p[4] <= 1) {
		s->hour_auto = p[0];
		s->minute_auto = p[4];
		memset(s->hour_rgb, 0, 3);	/* auto: the RGB stays 0 0 0 */
		memset(s->minute_rgb, 0, 3);
		if (!p[0])
			memcpy(s->hour_rgb, p + 1, 3);
		if (!p[4])
			memcpy(s->minute_rgb, p + 5, 3);
	} else {
		fixed++;
	}
	if (p[8] < FACE_FONTS)
		s->font = p[8];
	else
		fixed++;
	if (len < SETTINGS_V9_BYTES)
		return fixed;		/* version 7: the automatic brightness defaults (off) */
	p = b + SETTINGS_V7_BYTES;
	if (p[0] <= 1 && p[1] >= 1 && p[1] <= 15 && (p[2] | p[3] << 8) < 1440 &&
	    (p[4] | p[5] << 8) < 1440) {
		s->bright_auto = p[0];
		s->night_bright = p[1];
		s->night_from = (uint16_t)(p[2] | p[3] << 8);
		s->night_to = (uint16_t)(p[4] | p[5] << 8);
	} else {
		fixed++;
	}
	if (len < SETTINGS_V10_BYTES)
		return fixed;		/* versions 8, 9: the plan 21 fields default */
	p = b + SETTINGS_V9_BYTES;
	from = (uint32_t)(p[0] | p[1] << 8);
	to = (uint32_t)(p[2] | p[3] << 8);
	if ((!from && !to) || (from && to >= from)) {
		s->holiday_from = (uint16_t)from;
		s->holiday_to = (uint16_t)to;
	} else {
		fixed++;
	}
	/* the mask: 1..3 before version 12 (2 alarms; 3 was every alarm: the default, the
	 * bare holiday and the word 12, so it loads as every alarm now, plan 24 review),
	 * 1..0x3FF with its bits 8..15 at 119 */
	mask = p[4] | (v12 ? (uint32_t)b[SETTINGS_HOLIDAY_HI] << 8 : 0);
	if (mask >= 1 && mask <= (v12 ? HOLIDAY_ALL : 3U))
		s->holiday_mask = (uint16_t)(!v12 && mask == 3U ? HOLIDAY_ALL : mask);
	else
		fixed++;
	if (p[5] < VIS_STYLES)
		s->vis_style = p[5];
	else
		fixed++;
	if (p[6] <= 1)
		s->vis_rainbow = p[6];
	else
		fixed++;
	if (p[7] < FACES)
		s->face = p[7];
	else
		fixed++;
	if (p[8] <= 1)
		s->night_face = p[8];
	else
		fixed++;
	if (p[9] <= 1)
		s->loudness = p[9];
	else
		fixed++;
	if (len < SETTINGS_V11_BYTES)
		return fixed;		/* version 10: auto connect default (on) */
	if (b[SETTINGS_V10_BYTES] <= 1)
		s->auto_connect = b[SETTINGS_V10_BYTES];
	else
		fixed++;
	return fixed;
}

/* ---- save schedule ---------------------------------------------------------------------- */

void sched_change(struct save_sched *q, uint32_t now_ms)
{
	q->dirty = 1;
	q->change_ms = now_ms;
}

uint32_t sched_allowed(const struct save_sched *q, uint32_t now_ms)
{
	return !q->written || now_ms - q->write_ms >= SAVE_MIN_GAP_MS;
}

uint32_t sched_due(const struct save_sched *q, uint32_t now_ms)
{
	return q->dirty && now_ms - q->change_ms >= SAVE_QUIET_MS && sched_allowed(q, now_ms);
}

void sched_done(struct save_sched *q, uint32_t now_ms)
{
	q->dirty = 0;
	q->written = 1;
	q->write_ms = now_ms;
}
