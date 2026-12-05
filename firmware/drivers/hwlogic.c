/*
 * hwlogic.c: the pure logic of the block 4 drivers (no hardware), unit
 * tested on the host (test/host_drv.c; the CRC4 also against the vendor
 * machine code itself, test/check_crc4.py):
 *   - CRC4 and frame layout of the analog die bus (anabus.c)
 *   - RTC register fields <-> calendar time (rtc.c)
 *   - BOARD key section, ladder classification, the key state machine
 *     (keys.c)
 *   - what a key event does and the volume key step (app/clock.c)
 *   - ADC sample filters and battery percent (adc.c, battery.c)
 */
#include "platform.h"
#include "drivers.h"

/* ---- analog bus ------------------------------------------------------------ */

/* Vendor 0x28A7A0, bit for bit: eight state bytes s[0..7] on the stack,
 * all 0 at the start; for each of the n bits of v from bit n-1 down:
 *   s0 = bit ^ s7, s1 = s4, s2 = s7 ^ s5, s3 = s6,
 *   s4 = s0, s5 = s1, s6 = s2, s7 = s3
 * result = s7 << 3 | s6 << 2 | s5 << 1 | s4. With c = that result after
 * each step this is the update below (c3 = s7 .. c0 = s4). */
uint32_t ana_crc4(uint32_t v, uint32_t n)
{
	uint32_t c = 0, fb;

	while (n--) {
		fb = (v >> n & 1) ^ (c >> 3 & 1);
		c = fb | (c & 1) << 1 | ((c >> 1 ^ c >> 3) & 1) << 2 | (c >> 2 & 1) << 3;
	}
	return c;
}

/* Low 22 bits of a write frame (vendor 0x28A68C..0x28A6B2): register
 * [21:18], data [17:4], CRC4 over bits 22..0 of (reg << 18 | data << 4). */
uint32_t ana_write_frame(uint32_t reg, uint32_t data)
{
	uint32_t v = (reg & 0xF) << 18 | (data & ANA_DATA_MASK) << 4;

	return v | ana_crc4(v, 23);
}

/* ---- RTC fields (vendor hw_rtc_get_time 0x22E93E, set 0x22E8CE) ---------------- */

void rtc_regs_to_cal(const uint32_t r[3], struct caltime *t)
{
	t->sec = (uint8_t)(r[0] & 0x3F);
	t->min = (uint8_t)(r[0] >> 6 & 0x3F);
	t->hour = (uint8_t)(r[1] & 0x1F);
	t->day = (uint8_t)(r[1] >> 5 & 0x1F);
	t->wday = (uint8_t)(r[1] >> 10 & 7);
	t->month = (uint8_t)(r[2] & 0xF);
	t->year = (uint16_t)((r[2] >> 4 & 0x7F) + CAL_EPOCH_YEAR);
}

void rtc_cal_to_regs(const struct caltime *t, uint32_t r[3])
{
	r[0] = (t->sec & 0x3FU) | (t->min & 0x3FU) << 6;
	r[1] = (t->hour & 0x1FU) | (t->day & 0x1FU) << 5 | (t->wday & 7U) << 10;
	r[2] = (t->month & 0xFU) | ((t->year - CAL_EPOCH_YEAR) & 0x7FU) << 4;
}

/* ---- keys ------------------------------------------------------------------- */

static uint32_t u16le(const uint8_t *p)
{
	return p[0] | (uint32_t)p[1] << 8;
}

/* Vendor layout (hw_key_init 0x29B5A4, scan 0x23F430; 03-hwdrv.md 4.6):
 * +0 ADC pin, +1 number of ladder keys, +2 u16 lowest valid mV, +4 u16
 * highest valid mV, +6 + 6i {u16 min mV, u16 max mV, u8 code, 0},
 * +0x36 number of GPIO keys, +0x37 + 3i {pin, active level, code}. */
int key_board_parse(const uint8_t *sec, uint32_t len, struct key_board *kb)
{
	uint32_t i;

	memset(kb, 0, sizeof(*kb));
	if (len < 0x37 || sec[1] > KEY_LADDER_MAX || sec[0x36] > 1 ||
	    (sec[0x36] && len < 0x3A))
		return -1;
	kb->adc_pin = sec[0];
	kb->n = sec[1];
	kb->lo_mv = (uint16_t)u16le(sec + 2);
	kb->hi_mv = (uint16_t)u16le(sec + 4);
	for (i = 0; i < kb->n; i++) {
		kb->k[i].min_mv = (uint16_t)u16le(sec + 6 + 6 * i);
		kb->k[i].max_mv = (uint16_t)u16le(sec + 8 + 6 * i);
		kb->k[i].code = sec[10 + 6 * i];
	}
	kb->gpio_n = sec[0x36];
	if (kb->gpio_n) {
		kb->gpio_pin = sec[0x37];
		kb->gpio_level = sec[0x38];
		kb->gpio_code = sec[0x39];
	}
	return 0;
}

/* Vendor 0x23F45E..0x23F4A6: inside [lo, hi], first entry in table order
 * whose window holds mv (windows that touch, 205 for codes 1 and 5, go to
 * the earlier entry). */
uint32_t key_classify(const struct key_board *kb, uint32_t mv)
{
	uint32_t i;

	if (mv < kb->lo_mv || mv > kb->hi_mv)
		return KEY_NONE;
	for (i = 0; i < kb->n; i++)
		if (kb->k[i].min_mv <= mv && mv <= kb->k[i].max_mv)
			return kb->k[i].code;
	return KEY_NONE;
}

void key_track_init(struct key_track *t)
{
	memset(t, 0, sizeof(*t));
	t->cur = KEY_NONE;
	t->cand = KEY_NONE;
	t->wait_release = 1;
}

static void ev(struct key_ev *out, uint32_t *n, uint32_t type, uint32_t code,
	       uint32_t held)
{
	out[*n].type = (uint8_t)type;
	out[*n].code = (uint8_t)code;
	out[*n].held_ms = held;
	(*n)++;
}

/* One scan. A new reading must repeat for KEY_DEBOUNCE scans before it is
 * taken. Going from one key straight to another gives a release and a
 * press. A key that is down when tracking starts is ignored until it has
 * been released once (the power key is still held when the firmware
 * starts). At most 3 events per step. */
uint32_t key_track_step(struct key_track *t, uint32_t code, uint32_t now_ms,
			struct key_ev *out)
{
	uint32_t n = 0, held;

	if (code != t->cand) {
		t->cand = (uint8_t)code;
		t->count = 1;
	} else if (t->count < KEY_DEBOUNCE) {
		t->count++;
	}
	if (t->count >= KEY_DEBOUNCE) {
		if (t->cand != t->cur) {
			if (t->cur != KEY_NONE && !t->wait_release)
				ev(out, &n, KEY_RELEASE, t->cur, now_ms - t->down_ms);
			t->cur = t->cand;
			if (t->cur != KEY_NONE && !t->wait_release) {
				t->down_ms = now_ms;
				t->long_sent = 0;
				ev(out, &n, KEY_PRESS, t->cur, 0);
			}
		}
		if (t->cur == KEY_NONE)
			t->wait_release = 0;
	}
	if (t->cur != KEY_NONE && !t->wait_release) {
		held = now_ms - t->down_ms;
		if (!t->long_sent && held >= KEY_LONG_MS) {
			t->long_sent = 1;
			t->next_ms = now_ms + KEY_REPEAT_MS;
			ev(out, &n, KEY_LONG, t->cur, held);
		} else if (t->long_sent && (int32_t)(now_ms - t->next_ms) >= 0) {
			t->next_ms += KEY_REPEAT_MS;
			ev(out, &n, KEY_REPEAT, t->cur, held);
		}
	}
	return n;
}

/* ---- what a key does (Bluetooth stage 5, plan 3.4) ------------------------- */

/* Short means released before the long press time (the short action comes
 * on the release, so a long press does not also do it). While AVRCP is up
 * (D3) plus and minus step the volume on the press, at 2 s (the long
 * press) and on every repeat after it (every 250 ms: the first repeat comes
 * 250 ms after the long press, so 2 s gives one step only); the play key
 * pauses or plays the phone; the sun (animation) key skips to the next
 * track, held 2 s to the previous one (D4 as decided at step 5.3: the unit
 * has no button on the mode code 5, notes block 4); every other key stays
 * as without AVRCP. Plan 12 adds a ringing alarm and the alarm menu as
 * contexts. No switch: check.py would read a Thumb case table as
 * data. */
uint32_t key_action(uint32_t code, uint32_t type, uint32_t held_ms, const struct key_ctx *c)
{
	uint32_t shrt = type == KEY_RELEASE && held_ms < KEY_LONG_MS;
	uint32_t step = type == KEY_PRESS || type == KEY_REPEAT;
	uint32_t pair = type == KEY_REPEAT && held_ms >= KEY_PAIR_MS && !c->pair_sent;

	/* plan 12 D4: while an alarm rings the clock key snoozes and any other
	 * key stops it, on the press; the rest of that press does nothing, but
	 * the power key held still powers off. During a pause (not on the
	 * charge-off page) the press of any key but the clock key stops it in
	 * the same way; the clock key works as usual */
	if (code == KEY_CODE_POWER && type == KEY_LONG && !c->off)
		return KA_POWER_OFF;
	if (c->ring || c->held_ring)
		return type != KEY_PRESS || c->held_ring ? KA_NONE :
		       code == KEY_CODE_STATUS ? KA_SNOOZE : KA_ALARM_STOP;
	if (c->off)
		return code == KEY_CODE_POWER && type == KEY_PRESS ? KA_RESET : KA_NONE;
	if (c->pause && type == KEY_PRESS && code != KEY_CODE_STATUS)
		return KA_ALARM_STOP;	/* consumed: clock.c treats the rest as held_ring */
	if (code == KEY_CODE_POWER)
		return KA_NONE;
	/* D6: the clock key held 2 s opens the alarm menu, held on to 6 s
	 * pairing mode (once per press); in the menu minus and plus choose or
	 * change (press and repeat), a short clock key enters or confirms, the
	 * sun key goes back */
	if (c->menu) {
		if (code == KEY_CODE_STATUS)
			return shrt ? KA_MENU_OK : pair ? KA_PAIR : KA_NONE;
		if (code == KEY_CODE_UP || code == KEY_CODE_DOWN)
			return !step ? KA_NONE : code == KEY_CODE_UP ? KA_MENU_PLUS : KA_MENU_MINUS;
		return code == KEY_CODE_ANIM && type == KEY_PRESS ? KA_MENU_BACK : KA_NONE;
	}
	if (code == KEY_CODE_STATUS)
		return type == KEY_PRESS ? KA_STATUS : type == KEY_LONG ? KA_MENU :
		       pair ? KA_PAIR : KA_NONE;
	if (code == KEY_CODE_UP || code == KEY_CODE_DOWN) {
		if (c->avrcp && (step || type == KEY_LONG))
			return code == KEY_CODE_UP ? KA_VOL_UP : KA_VOL_DOWN;
		if (!c->avrcp && step)
			return code == KEY_CODE_UP ? KA_BRIGHT_UP : KA_BRIGHT_DOWN;
		return KA_NONE;
	}
	if (code == KEY_CODE_MODE)
		return shrt ? KA_MODE_NEXT : type == KEY_LONG ? KA_MODE_PREV : KA_NONE;
	if (code == KEY_CODE_ANIM)
		return shrt ? (c->avrcp ? KA_NEXT : KA_ANIM_NEXT) :
		       type == KEY_LONG ? (c->avrcp ? KA_PREV : KA_ANIM_PREV) : KA_NONE;
	if (code == KEY_CODE_PLAY)
		return shrt ? (!c->avrcp ? KA_HOUR12 : c->playing ? KA_PAUSE : KA_PLAY) :
		       type == KEY_LONG ? KA_COLOUR : KA_NONE;
	return KA_NONE;
}

uint32_t vol_key_step(uint32_t vol, uint32_t up)
{
	if (up)
		return vol >= 96U ? 100U : (vol / 4U + 1U) * 4U;
	return vol > 100U ? 100U : vol ? (vol - 1U) / 4U * 4U : 0U;
}

uint32_t vol_phone_step(uint32_t vol, uint32_t to)
{
	uint32_t c;

	if (vol > 100U)
		vol = 100U;
	if (to > 100U)
		to = 100U;
	if (!(vol % VOL_KEY_STEP) || to == vol)
		return to;
	c = vol_key_step(vol, to > vol);
	if (to > vol)
		return to <= c + VOL_SNAP_MAX ? c : to;
	return to + VOL_SNAP_MAX >= c ? c : to;
}

/* ---- ADC filters and battery ----------------------------------------------- */

/* Vendor key scan 0x23F430: six readings, minus the largest and the
 * smallest, divided by 4. */
uint32_t filt6(const uint32_t v[6])
{
	uint32_t i, sum = 0, lo = v[0], hi = v[0];

	for (i = 0; i < 6; i++) {
		sum += v[i];
		if (v[i] < lo)
			lo = v[i];
		if (v[i] > hi)
			hi = v[i];
	}
	return (sum - lo - hi) >> 2;
}

/* Vendor battery average 0x204240: four readings, minus the largest and
 * the smallest, divided by 2. */
uint32_t filt4(const uint32_t v[4])
{
	uint32_t i, sum = 0, lo = v[0], hi = v[0];

	for (i = 0; i < 4; i++) {
		sum += v[i];
		if (v[i] < lo)
			lo = v[i];
		if (v[i] > hi)
			hi = v[i];
	}
	return (sum - lo - hi) >> 1;
}

/* Linear between BOARD sys[5] (empty) and the vendor full level, clamped
 * to 0..100; 0 below empty. */
uint32_t bat_percent(uint32_t mv, uint32_t empty_mv, uint32_t full_mv)
{
	if (mv <= empty_mv || full_mv <= empty_mv)
		return 0;
	if (mv >= full_mv)
		return 100;
	return (mv - empty_mv) * 100U / (full_mv - empty_mv);
}

/* Vendor app_battery_level 0x2009D8: 0 below empty, else
 * (mv - empty) * 10 / (full - empty), at most 9. */
uint32_t bat_level9(uint32_t mv, uint32_t empty_mv, uint32_t full_mv)
{
	uint32_t l;

	if (mv < empty_mv || full_mv <= empty_mv)
		return 0;
	l = (mv - empty_mv) * 10U / (full_mv - empty_mv);
	return l > 9 ? 9 : l;
}
