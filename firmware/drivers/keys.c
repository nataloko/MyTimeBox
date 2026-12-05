/*
 * keys.c: the key ladder on SAR ADC pin 0x36 and the ONOFF key (pin 0x38),
 * scanned from a 20 ms software timer (main context).
 *
 * Vendor model (03-hwdrv.md 4.6, 07-storage-app.md 9.4): BOARD "key"
 * section (board.c) with six ladder windows in mV and one GPIO key; the
 * vendor scan 0x23F430 reads hw_adc_read_ain_mv six times, drops the
 * largest and smallest and divides by 4, then takes the first window that
 * holds the value; it re-reads after 10 ms before it believes a change.
 * Here: the same six readings and classification (hwlogic.c), a change is
 * taken after 2 equal scans (40 ms), long press after 2 s, then repeats
 * every 250 ms (key_track_step). ONOFF: stage 1 hw_gpio_read(0x38) =
 * 0x401010 bit 24 (0x80180C), 1 = pressed (BOARD level 1; hello saw it).
 *
 * Identifiers are the BOARD key codes: 0..5 ladder, 6 ONOFF. The stock
 * log prints vendor events instead ([KEY:%x,%d] at 0x203DBC prints the
 * event code of the BOARD map, e.g. 0x47 for code 6, 0x60 for the long
 * press of code 3); every event here logs both, with the ADC reading.
 *
 * Key learning log: for the first 60 s after boot and for the time asked
 * by "@@TBX KEYLOG <s>", every change of the ladder reading (15 mV or
 * more, at most every 100 ms; another class at once) and of ONOFF is
 * logged with the raw value.
 */
#include "platform.h"
#include "drivers.h"
#include "stage1.h"

#define SCAN_US         20000
#define LEARN_BOOT_MS   60000UL
#define LEARN_STEP_MV   15U
#define LEARN_GAP_MS    100U		/* at most 10 lines/s for mV changes alone */
#define MAP_OFF         0x4C		/* event map in the key section */

static struct key_board kb;
static struct key_track ladder, onoff;
static uint16_t ev_type;
/* no initialised .data in this firmware: the codes are set in keys_init */
static uint32_t cur_mv, cur_raw, cur_code, cur_onoff, events;
static uint32_t learn_until_ms, learn_mv, learn_code, learn_onoff, learn_last_ms;

static const char *const type_name[] = { "?", "press", "long", "repeat", "release" };

/* BOARD event map entry {code, short, long, double} of a key, or NULL.
 * Vendor 0x23F50E: a press gives "short"; a long press (and its repeats,
 * the stock [KEY:60,1] / [KEY:60,2] lines) gives "long", or "short" when
 * "long" is 0xFF; "double" (not 0xFF) is posted when the same key comes
 * again within 500 ms (0x23F56A, inferred: double press). */
static const uint8_t *map_entry(uint32_t code)
{
	const uint8_t *m = board_key + MAP_OFF;
	uint32_t i;

	for (i = 0; i < (uint32_t)kb.n + kb.gpio_n && MAP_OFF + 4 * i + 4 <= BOARD_KEY_LEN; i++)
		if (m[4 * i] == code)
			return m + 4 * i;
	return 0;
}

static uint32_t vendor_event(uint32_t code, uint32_t type)
{
	const uint8_t *e = map_entry(code);

	if (!e)
		return 0xFF;
	if ((type == KEY_LONG || type == KEY_REPEAT) && e[2] != 0xFF)
		return e[2];
	return e[1];
}

static void sample(uint32_t *mv, uint32_t *raw)
{
	uint32_t m[6], r[6], i;

	for (i = 0; i < 6; i++)
		m[i] = adc_ain_read(&r[i]);
	*mv = filt6(m);
	*raw = filt6(r);
}

static uint32_t onoff_level(void)
{
	return s1_hw_gpio_read(kb.gpio_pin) == kb.gpio_level;
}

static void learn_log(uint32_t now)
{
	uint32_t d = cur_mv > learn_mv ? cur_mv - learn_mv : learn_mv - cur_mv;

	if ((int32_t)(learn_until_ms - now) <= 0)
		return;
	if (cur_code == learn_code && cur_onoff == learn_onoff &&
	    (d < LEARN_STEP_MV || now - learn_last_ms < LEARN_GAP_MS))
		return;
	learn_last_ms = now;
	learn_mv = cur_mv;
	learn_code = cur_code;
	learn_onoff = cur_onoff;
	if (cur_code == KEY_NONE)
		log_printf("keys: learn adc %lu mV raw %lu class -, onoff %lu", cur_mv,
			   cur_raw, cur_onoff);
	else
		log_printf("keys: learn adc %lu mV raw %lu class %lu, onoff %lu", cur_mv,
			   cur_raw, cur_code, cur_onoff);
}

static void emit(const struct key_ev *e)
{
	uint32_t held = e->held_ms > 0xFFFF ? 0xFFFF : e->held_ms;

	events++;
	log_printf("key: code %u %s (vendor event %02lx), held %lu ms; adc %lu mV raw "
		   "%lu, onoff %lu", (unsigned)e->code, type_name[e->type],
		   vendor_event(e->code, e->type), e->held_ms, cur_mv, cur_raw, cur_onoff);
	ev_post(ev_type, (uint16_t)(e->code | e->type << EV_KEY_TYPE_SHIFT),
		cur_mv << 16 | held);
}

static void scan(int id, void *arg)
{
	struct key_ev ev[3];
	uint32_t now = uptime_ms(), n, i;

	(void)id;
	(void)arg;
	sample(&cur_mv, &cur_raw);
	cur_code = key_classify(&kb, cur_mv);
	cur_onoff = kb.gpio_n ? onoff_level() : 0;
	learn_log(now);
	n = key_track_step(&ladder, cur_code, now, ev);
	for (i = 0; i < n; i++)
		emit(&ev[i]);
	n = key_track_step(&onoff, cur_onoff ? kb.gpio_code : KEY_NONE, now, ev);
	for (i = 0; i < n; i++)
		emit(&ev[i]);
}

void keys_init(void)
{
	uint32_t i;

	cur_code = KEY_NONE;
	learn_code = KEY_NONE;
	if (key_board_parse(board_key, BOARD_KEY_LEN, &kb)) {
		log_printf("keys: BOARD key section not understood, keys off");
		return;
	}
	log_printf("keys: BOARD ladder pin 0x%02x, %u keys, valid %u..%u mV; gpio key "
		   "pin 0x%02x level %u code %u", (unsigned)kb.adc_pin, (unsigned)kb.n,
		   (unsigned)kb.lo_mv, (unsigned)kb.hi_mv, (unsigned)kb.gpio_pin,
		   (unsigned)kb.gpio_level, (unsigned)kb.gpio_code);
	for (i = 0; i <= kb.n; i++) {
		const uint32_t code = i < kb.n ? kb.k[i].code : kb.gpio_code;
		const uint8_t *e = map_entry(code);

		if (i < kb.n)
			log_printf("keys: code %lu %u..%u mV, vendor events short %02x long "
				   "%02x double %02x", code, (unsigned)kb.k[i].min_mv,
				   (unsigned)kb.k[i].max_mv, e ? e[1] : 0xFF,
				   e ? e[2] : 0xFF, e ? e[3] : 0xFF);
		else if (kb.gpio_n)
			log_printf("keys: code %lu ONOFF, vendor events short %02x long %02x "
				   "double %02x", code, e ? e[1] : 0xFF, e ? e[2] : 0xFF,
				   e ? e[3] : 0xFF);
	}
	sample(&cur_mv, &cur_raw);
	cur_code = key_classify(&kb, cur_mv);
	cur_onoff = kb.gpio_n ? onoff_level() : 0;
	log_printf("keys: first reading adc %lu mV raw %lu (reference %lu mV, 0x4000cc "
		   "[8:6] = %lu) class %ld, ONOFF %lu (0x401010=%08lx), adc timeouts %lu",
		   cur_mv, cur_raw, adc_ref_mv[(REG32(R_PMU_CC) & 0x1C0) >> 6],
		   (REG32(R_PMU_CC) & 0x1C0) >> 6,
		   cur_code == KEY_NONE ? -1L : (long)cur_code, cur_onoff,
		   REG32(R_GPIO_IN2), adc_timeouts());
}

uint32_t keys_held_now(uint32_t *mv)
{
	struct key_board b;
	uint32_t raw, c;

	*mv = 0;
	if (key_board_parse(board_key, BOARD_KEY_LEN, &b))
		return KEY_NONE;
	sample(mv, &raw);
	c = key_classify(&b, *mv);
	delay_ms(SCAN_US / 1000);
	sample(mv, &raw);
	return key_classify(&b, *mv) == c ? c : KEY_NONE;
}

void keys_start(uint16_t type)
{
	if (!kb.n && !kb.gpio_n)
		return;
	ev_type = type;
	key_track_init(&ladder);
	key_track_init(&onoff);
	learn_until_ms = LEARN_BOOT_MS;
	learn_mv = 0xFFFF;
	timer_start(SCAN_US, SCAN_US, scan, 0);
	log_printf("keys: scanning every 20 ms; learning log until %lu s of uptime; "
		   "a key held now is ignored until released", LEARN_BOOT_MS / 1000);
}

void keys_learn(uint32_t seconds)
{
	learn_until_ms = uptime_ms() + seconds * 1000U;
	learn_mv = 0xFFFF;		/* log the current reading first */
	if (!seconds)
		learn_until_ms = uptime_ms();
}

void keys_get(struct keys_state *s)
{
	uint32_t now = uptime_ms();

	s->mv = cur_mv;
	s->raw = cur_raw;
	s->code = cur_code;
	s->onoff = cur_onoff;
	s->events = events;
	s->learn_ms_left = (int32_t)(learn_until_ms - now) > 0 ? learn_until_ms - now : 0;
}
