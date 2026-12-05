/*
 * host_alarm.c: the alarms of plan 12 (app/alarm.c) on the host, with the
 * real settings (app/settings.c, store.c) on a simulated settings region,
 * the real key logic (drivers/hwlogic.c), calendar (platform/caltime.c),
 * software timers (platform/swtimer.c) and clock face (app/clockface.c),
 * on a fake clock: time is a counter, the wall clock a base plus it.
 *
 *   host_alarm            built with BT=1 and with BT=0 (check.sh)
 *
 * The player, the voice prompts, the radio, the display switch and the RTC
 * are models that record what alarm.c asks of them: a beep plays 700 ms, a
 * prompt 30 s (refused only when a test says so: voice.c refuses by
 * memory since plan 18); the radio (BT=1) is on or off, with links, our
 * sink (a stream that plays) and the phone's stream (A2DP started), which
 * a pause (AVRCP) or a close ends after the delay a test sets;
 * bt_host_pause / resume act on it as bt_host.c does (resume only with the
 * setting bt on). The heap's largest free block is a figure (plan 18:
 * 28,272 with the radio on in clock mode, as measured on unit 1), less the
 * audio ring while audio holds it and the animation index while it is
 * loaded (the animation mode, not held).
 * alarm.c and settings.c are included, so a reboot can zero their RAM as
 * the unit's boot does (the settings region stays).
 *
 * Groups: the pure helpers (minute and weekday match for every day choice,
 * the ramp, the pauses, the day choices, the next alarm); settings version
 * 6 (round trip, version 5 records load with the alarms off, a bad record
 * field); the trigger on the fake clock (each day choice on each weekday,
 * once alarms, midnight, Sunday to Monday, the time set back and forward
 * across the alarm minute, two alarms at the same minute, no valid time, a
 * reboot during a ring); the ring sequence (unanswered rings and pauses,
 * snoozes, stops, the ramp, the VOICE fallback to the beep, the radio pause
 * and restart, an update link and a power off ending it); the save rule
 * (an alarm change with a link up and with a stream); the key menu and the
 * clock set with the keys; the host commands; the pictures. Review fixes
 * (2026-11-14): a once alarm saved within a second of its ring and kept
 * over a reset right after it; an alarm turned off ends its ring or
 * pause; a paused alarm keeps its place when another one rings (07:00
 * snoozed, 07:05); the beep and no radio stop while an update link is up;
 * the "paused until" of a pause just over. Plan 18 (R2 to R4): the ring
 * with the radio on in clock and animation mode (the index released and
 * back), the five rings with the radio on, a stream paused first (and
 * closed when the pause does not end it), the radio pause when the heap is
 * short or the stream does not end, ALARM SNOOZE. Plan 24: alarm 10 rings,
 * three alarms at one minute, the menu over AL1..AL10 and CLK, a free alarm
 * edited with the keys (in use, default snooze), the ring screen's number
 * (1, 2, 9, 10), snoozes of 3 and 30 min, a limit of 2 and 1, the snooze off,
 * no limit, snoozed= in the state line, SET with and without the snooze pair,
 * CLEAR (also of a kept pause), the holiday for alarms 3 and 10, one kept
 * pause (the older one ends), the longest alarm list against the app link's
 * reply buffer, the settings log lines; the boot with a version 11 record
 * (not written back), newer records (the newest older one loads), only newer
 * records (defaults), 10 alarms in use over a reboot.
 * Exit code 0 when everything passes.
 */
#define _GNU_SOURCE
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "platform.h"
#include "drivers.h"
#include "app.h"
#include "audio.h"
#include "bt.h"
#include "bt_host.h"

static int failures, checks;

#define CHECK(cond, ...) do {						\
	checks++;							\
	if (!(cond)) {							\
		failures++;						\
		printf("FAIL ");					\
		printf(__VA_ARGS__);					\
		printf("\n");						\
	} else if (verbose) {						\
		printf("ok   ");					\
		printf(__VA_ARGS__);					\
		printf("\n");						\
	}								\
} while (0)

static int verbose;

/* ---- time and timers ------------------------------------------------------------------ */

static uint64_t now_us = 1000000;
static struct swt_set timers;

uint32_t crit_enter(void) { return 0; }
void crit_exit(uint32_t saved) { (void)saved; }
uint64_t uptime_us(void) { return now_us; }
uint32_t uptime_ms(void) { return (uint32_t)(now_us / 1000U); }
void delay_ms(uint32_t ms) { now_us += (uint64_t)ms * 1000U; }
int timer_start(uint32_t delay_us, uint32_t period_us, swt_cb cb, void *arg)
{
	return swt_start(&timers, now_us, delay_us, period_us, cb, arg);
}
void timer_stop(int id) { swt_stop(&timers, id); }

/* the wall clock: valid or not, base seconds since 2000 at base_us */
static uint32_t clk_valid, clk_base_s;
static uint64_t clk_base_us;

uint32_t clock_now(struct caltime *t)
{
	if (!clk_valid)
		return 0;
	cal_from_seconds(clk_base_s + (uint32_t)((now_us - clk_base_us) / 1000000U), t);
	return 1;
}

void clock_set_time(const struct caltime *t, uint64_t at_us)
{
	clk_base_s = cal_to_seconds(t);
	clk_base_us = at_us;
	clk_valid = 1;
}

static uint32_t secs(uint32_t y, uint32_t mo, uint32_t d, uint32_t h, uint32_t mi, uint32_t s)
{
	struct caltime t = { (uint16_t)y, (uint8_t)mo, (uint8_t)d, (uint8_t)h, (uint8_t)mi, (uint8_t)s, 0 };

	return cal_to_seconds(&t);
}

static void set_clock_s(uint32_t s)
{
	clk_base_s = s;
	clk_base_us = now_us;
	clk_valid = 1;
}

static uint32_t clock_s(void)
{
	return clk_base_s + (uint32_t)((now_us - clk_base_us) / 1000000U);
}

/* ---- the log ------------------------------------------------------------------------------ */

static char logbuf[1 << 20];
static uint32_t log_len;

static void vlog(const char *fmt, va_list ap)
{
	int n;

	if (log_len > sizeof(logbuf) - 400)
		log_len = 0;
	n = vsnprintf(logbuf + log_len, sizeof(logbuf) - log_len - 2, fmt, ap);
	if (n > 0)
		log_len += (uint32_t)n < sizeof(logbuf) - log_len - 2 ? (uint32_t)n : 0;
	logbuf[log_len++] = '\n';
	logbuf[log_len] = 0;
	if (verbose > 1)
		printf("     | %.*s", 300, logbuf + log_len - (n > 0 ? n : 0) - 1);
}

void log_printf(const char *fmt, ...)
{
	va_list ap;

	va_start(ap, fmt);
	vlog(fmt, ap);
	va_end(ap);
}

void log_bare(const char *fmt, ...)
{
	va_list ap;

	va_start(ap, fmt);
	vlog(fmt, ap);
	va_end(ap);
}

static uint32_t log_mark(void) { return log_len; }
static int log_since(uint32_t at, const char *s) { return strstr(logbuf + at, s) != 0; }
static uint32_t log_count(uint32_t at, const char *s)
{
	const char *p = logbuf + at;
	uint32_t n = 0;

	while ((p = strstr(p, s)) != 0) {
		n++;
		p++;
	}
	return n;
}

/* the last line from at that starts with s, into out */
static int log_line(uint32_t at, const char *s, char *out, size_t n)
{
	const char *p = logbuf + at, *q, *last = 0, *e;

	while ((q = strstr(p, s)) != 0) {
		last = q;
		p = q + 1;
	}
	if (!last)
		return 0;
	e = strchr(last, '\n');
	snprintf(out, n, "%.*s", (int)(e ? e - last : (long)strlen(last)), last);
	return 1;
}

/* ---- the player and the voice prompts --------------------------------------------- */

static struct {
	uint64_t end_us;		/* plays until then */
	char what[16];			/* "beep 3", "voice 39" */
	uint32_t vol;			/* the last audio_set_volume */
	uint32_t vol_calls;
	uint32_t beeps, voices, voice_refused, stops, releases;
	uint32_t rings;			/* of the voices: opened by voice_ring (loop mode) */
	uint32_t voice_fail;		/* voice_play refuses (-3) */
	uint32_t gapless;		/* voice_ring's sound has a gapless tag: plays until stopped */
	const char *sum_state;		/* voice_sum_state(), NULL: "ok" */
	uint64_t idle_us;		/* audio.c's ring memory freed then (2 s hold after the drain) */
} au;

#define AU_HOLD_US 2200000U		/* the drain and audio.c's 2 s hold (AUDIO_HOLD_MS) */

static struct {
	uint32_t on, links, streaming;
	uint32_t pauses, resumes, starts, avrcp_volumes;
	uint32_t phone;			/* plan 18: the phone streams (A2DP started) */
	uint64_t phone_end_us;		/* it stops then (after a pause or a close), 0 never */
	uint32_t end_after_pause_ms;	/* 0: the pause does not end it */
	uint32_t rc_pauses;
} radio;

uint32_t audio_busy(void) { return now_us < au.end_us; }
void audio_stop(void)
{
	if (audio_busy()) {
		au.stops++;
		au.idle_us = now_us + AU_HOLD_US;
	} else if (au.end_us && au.end_us + AU_HOLD_US > au.idle_us) {
		au.idle_us = au.end_us + AU_HOLD_US;	/* the hold after a sound that ended */
	}
	au.end_us = 0;
	radio.streaming = 0;		/* our sink closed (bt_host_streaming), its buffers freed */
}
/* plan 18: stopped and the ring memory freed now (no hold): idle at once */
void audio_release(void)
{
	if (audio_busy())
		au.stops++;
	au.end_us = 0;
	au.idle_us = 0;
	au.releases++;
	radio.streaming = 0;
}
/* playing, then the hold (DAC on, the ring memory still allocated), then idle */
void audio_get_status(struct audio_status *st)
{
	uint64_t idle = au.end_us ? au.end_us + AU_HOLD_US : 0;

	memset(st, 0, sizeof(*st));
	if (au.idle_us > idle)
		idle = au.idle_us;
	st->state = now_us < au.end_us ? AUDIO_PLAY : now_us < idle ? AUDIO_HOLD : AUDIO_IDLE;
}
void audio_set_volume(uint32_t v)
{
	au.vol = v;
	au.vol_calls++;
}
void audio_set_loudness(uint32_t on) { (void)on; }
int audio_beep(uint32_t n)
{
	au.beeps++;
	snprintf(au.what, sizeof(au.what), "beep %u", n);
	au.end_us = now_us + 700000U;
	return 0;
}

/* ---- the heap and the animation index (plan 18) ------------------------------------------ */

#define LARGEST_CLOCK 28272U		/* radio on, clock mode, unit 1 (plan 18 section 2) */
#define INDEX_HEAP    6988U		/* the animation index, 6,980 bytes and its header */
static struct {
	uint32_t largest;		/* with the radio on, clock mode, audio idle */
	uint32_t anim;			/* the animation mode: the index is loaded unless held */
	uint32_t held, holds, releases;
} hp;

void media_hold_alarm(uint32_t on)
{
	if (on && !hp.held)
		hp.holds++;
	if (!on && hp.held)
		hp.releases++;
	hp.held = on;
}

void mem_stats(struct heap_stats *st)
{
	struct audio_status a;
	uint32_t l = hp.largest;

	audio_get_status(&a);
	if (a.state != AUDIO_IDLE)
		l -= AUDIO_RING_BLOCKS * AUDIO_BLOCK_BYTES + HEAP_HDR;
	if (hp.anim && !hp.held)
		l -= INDEX_HEAP;
	memset(st, 0, sizeof(*st));
	st->largest = l;
}

/* ---- the radio (BT=1) --------------------------------------------------------------------- */

static uint32_t upd_link;		/* an update link is up (bt_upd.c) */
#if BT
uint32_t bt_upd_state(void) { return upd_link ? BT_UPD_LINK : BT_UPD_OFF; }
uint32_t bt_radio_on(void) { return radio.on; }
uint32_t bt_hw_hosted(void) { return 1; }
uint32_t own_session(void) { return 0; }	/* settings.c's RAW_RADIO: no OWN START session */
void own_stop(const char *why) { (void)why; }	/* settings_flush: no OWN session to stop */
uint32_t bt_host_links(void) { return radio.on ? radio.links : 0; }
uint32_t bt_host_streaming(void) { return radio.on && radio.streaming; }
uint32_t bt_host_ring_stream(uint32_t op)
{
	if (radio.phone && radio.phone_end_us && now_us >= radio.phone_end_us)
		radio.phone = 0;
	if (!radio.on || !radio.phone)
		return 0;
	if (op == BT_RS_PAUSE) {
		radio.rc_pauses++;
		if (radio.end_after_pause_ms)
			radio.phone_end_us = now_us + radio.end_after_pause_ms * 1000ULL;
	}
	return 1;
}
void bt_stop(const char *why) { (void)why; radio.on = radio.links = radio.streaming = radio.phone = 0; }
void bt_host_avrcp_volume(uint32_t v) { (void)v; radio.avrcp_volumes++; }
uint32_t bt_host_pause(const char *why)
{
	uint32_t was = radio.on;

	(void)why;
	radio.pauses++;
	if (radio.streaming)
		au.end_us = 0;		/* host_down: the stream stops */
	radio.on = radio.links = radio.streaming = radio.phone = 0;
	return was;
}
void bt_host_resume(const char *why)
{
	(void)why;
	radio.resumes++;
	if (!radio.on && settings_get()->bt) {
		radio.on = 1;
		radio.starts++;
	}
}
#endif

int voice_play(uint32_t n)
{
	if (au.voice_fail) {
		au.voice_refused++;
		return -3;
	}
	au.voices++;
	snprintf(au.what, sizeof(au.what), "voice %u", n);
	au.end_us = now_us + 30000000U;
	return 0;
}

/* plan 16 D6: a tagged sound loops inside the player until stopped; an untagged one plays once */
int voice_ring(uint32_t n)
{
	int r = voice_play(n);

	if (!r) {
		au.rings++;
		if (au.gapless)
			au.end_us = ~0ULL;
	}
	return r ? r : (int)au.gapless;
}

/* VOICE's background checksum as voice.c reports it (au.sum_state, else "ok") */
const char *voice_sum_state(void)
{
	return au.sum_state ? au.sum_state : "ok";
}

/* plan 15: the sound list (voice.c's job; voicefmt.c is tested in host_voice.c): the stock list unless a test sets one */
static struct voice_sounds snd_list;
static void set_list(uint32_t n, uint32_t def)
{
	uint32_t i;

	memset(&snd_list, 0, sizeof(snd_list));
	if (!n)
		return;			/* the stock list again */
	snd_list.n = (uint8_t)n;
	snd_list.def = (uint8_t)def;
	snd_list.listed = 1;
	for (i = 0; i < n; i++)
		snd_list.entry[i] = (uint8_t)(i + 1);	/* sound i + 1 = VOICE entry i + 1 */
}
const struct voice_sounds *voice_sounds(void)
{
	if (!snd_list.n)
		voicefmt_stock(&snd_list);
	return &snd_list;
}
uint32_t voice_entry_size(uint32_t e) { return 100U + e; }
int voice_sound_name(uint32_t n, char *out)
{
	const struct voice_sounds *l = voice_sounds();

	if (n < 1 || n > l->n)
		return -1;
	snprintf(out, VOICE_LIST_NAME + 1, "%s %u", l->listed ? "tune" : "stock", n);
	return 0;
}

/* ---- the display, the RTC and the analog bus --------------------------------------------- */

static uint32_t screen_on_calls, screen_off_calls;
void clock_alarm_screen(uint32_t on)
{
	if (on)
		screen_on_calls++;
	else
		screen_off_calls++;
}

static struct caltime rtc_t;
static uint32_t rtc_writes, rtc_ok = 1, ana[16];
uint32_t rtc_write(const struct caltime *t)
{
	rtc_writes++;
	rtc_t = *t;
	return rtc_ok;
}
uint32_t rtc_read(struct caltime *t, uint32_t raw[3])
{
	*t = rtc_t;
	rtc_cal_to_regs(t, raw);
	return 1;
}
uint32_t ana_set_wait_limit(uint32_t us) { (void)us; return 0; }
uint32_t ana_read(uint32_t reg, uint32_t *val) { *val = ana[reg & 15]; return 1; }
uint32_t ana_write(uint32_t reg, uint32_t data) { ana[reg & 15] = data & ANA_DATA_MASK; return 1; }

/* ---- the settings region ------------------------------------------------------------------- */

static uint8_t region[FLASH_STORE_SIZE];
static uint32_t flash_writes;

uint32_t flash_read(uint32_t addr, void *dst, uint32_t len)
{
	if (addr < FLASH_STORE_START || addr + len > FLASH_STORE_START + FLASH_STORE_SIZE)
		return 0;
	memcpy(dst, region + addr - FLASH_STORE_START, len);
	return 1;
}
enum flash_err flash_store_erase(uint32_t addr)
{
	memset(region + addr - FLASH_STORE_START, 0xFF, FLASH_SECTOR);
	return FLASH_OK;
}
enum flash_err flash_store_write(uint32_t addr, const void *page)
{
	uint32_t i;
	const uint8_t *p = page;

	for (i = 0; i < FLASH_PAGE; i++)
		region[addr - FLASH_STORE_START + i] &= p[i];
	flash_writes++;
	return FLASH_OK;
}

const char *media_mode_name(uint32_t mode) { (void)mode; return "clock"; }

/* the code under test, included so a reboot can zero its RAM */
/* plan 24 review: this build on trial (slot.c): the settings are not written meanwhile */
static uint32_t fake_trial;
uint32_t slot_on_trial(void) { return fake_trial; }

#include "../app/settings.c"
#include "../app/alarm.c"

static void tick(int id, void *arg)
{
	(void)id;
	(void)arg;
	alarm_tick();
}

/* the unit's boot as far as the alarms go: RAM zeroed (bss), the settings read */
static void boot(void)
{
	memset(&rg, 0, sizeof(rg));
	memset(&mn, 0, sizeof(mn));
	memset(fired, 0, sizeof(fired));
	memset(&held, 0, sizeof(held));
	memset(&store, 0, sizeof(store));
	memset(&cur, 0, sizeof(cur));
	memset(&sched, 0, sizeof(sched));
	alarm_dirty = 0;
	memset(&au, 0, sizeof(au));
	swt_init(&timers);
	settings_boot();
	audio_set_volume(settings_get()->volume);
	settings_start();
	timer_start(250000, 250000, tick, 0);	/* clock.c's frame timer drives alarm_tick */
}

static void run_ms(uint32_t ms)
{
	uint32_t i;

	for (i = 0; i < ms; i += 10) {
		now_us += 10000U;
		swt_run(&timers, now_us);
	}
}

static void set_alarm(uint32_t n, uint32_t on, uint32_t h, uint32_t m, uint32_t days, uint32_t snd,
		      uint32_t vol)
{
	struct settings s = *settings_get();

	s.alarm[n].on = (uint8_t)on;
	s.alarm[n].hour = (uint8_t)h;
	s.alarm[n].min = (uint8_t)m;
	s.alarm[n].days = (uint8_t)days;
	s.alarm[n].sound = (uint8_t)snd;
	s.alarm[n].vol = (uint8_t)vol;
	s.alarm[n].use |= ALARM_USED;	/* plan 24: set means in use (an alarm on must be) */
	settings_update(&s, 0);
}

/* plan 24: alarm n's snooze: minutes (0 off) and times (0 no limit) */
static void set_snooze(uint32_t n, uint32_t mins, uint32_t times)
{
	struct settings s = *settings_get();

	s.alarm[n].snooze = (uint8_t)mins;
	s.alarm[n].use = (uint8_t)(times << 4 | ALARM_USED);
	settings_update(&s, 0);
}

/* every alarm off (1 and 2 in use, 3..10 free, as the defaults), idle, fresh counts */
static void quiet_unit(void)
{
	struct settings s;
	uint32_t i;

	alarm_off("test");
	set_alarm(0, 0, 7, 0, 0x1F, 0, 15);
	set_alarm(1, 0, 9, 0, 0x60, 0, 15);
	set_snooze(0, 9, 0);
	set_snooze(1, 9, 0);
	s = *settings_get();
	for (i = 2; i < ALARMS; i++)
		settings_alarm_default(&s.alarm[i], i);
	settings_update(&s, 0);
	memset(fired, 0, sizeof(fired));
	memset(&held, 0, sizeof(held));
	memset(&au, 0, sizeof(au));
	memset(&radio, 0, sizeof(radio));
	memset(&hp, 0, sizeof(hp));
	hp.largest = LARGEST_CLOCK;
	upd_link = 0;
	clk_valid = 0;
	run_ms(300);
}

static uint32_t ringing_n(void)
{
	return rg.state == R_RING ? rg.n + 1U : 0;
}

/* a Monday: 2026-11-16 */
#define MON 16U
static uint32_t day_s(uint32_t wday_from_monday, uint32_t h, uint32_t m, uint32_t s)
{
	return secs(2026, 11, MON + wday_from_monday, h, m, s);
}

/* ---- pure ----------------------------------------------------------------------------- */

static void test_pure(void)
{
	static const uint8_t choices[4] = { 0x7F, 0x1F, 0x60, 0 };
	struct alarm_rec a[ALARMS];
	struct caltime t;
	uint32_t c, d, want, at, n, v;

	cal_from_seconds(day_s(0, 7, 0, 0), &t);
	CHECK(t.wday == 1, "2026-11-16 is a Monday (wday %u)", t.wday);
	memset(a, 0, sizeof(a));
	/* every day choice on every weekday, at the minute and one minute off */
	for (c = 0; c < 4; c++)
		for (d = 0; d < 7; d++) {
			a[0].on = 1;
			a[0].hour = 7;
			a[0].min = 0;
			a[0].days = choices[c];
			cal_from_seconds(day_s(d, 7, 0, 30), &t);
			want = !choices[c] || (choices[c] >> d & 1);
			CHECK(alarm_due(&a[0], &t) == want, "due: choice %02x weekday %u (Monday 0): %u", choices[c],
			      d, want);
			cal_from_seconds(day_s(d, 7, 1, 0), &t);
			CHECK(!alarm_due(&a[0], &t), "due: choice %02x weekday %u, 07:01: no", choices[c], d);
			cal_from_seconds(day_s(d, 6, 59, 59), &t);
			CHECK(!alarm_due(&a[0], &t), "due: choice %02x weekday %u, 06:59:59: no", choices[c], d);
			a[0].on = 0;
			cal_from_seconds(day_s(d, 7, 0, 0), &t);
			CHECK(!alarm_due(&a[0], &t), "due: off never rings");
		}
	/* the days one by one: bit 0 Monday .. bit 6 Sunday */
	for (d = 0; d < 7; d++) {
		a[0].on = 1;
		a[0].days = (uint8_t)(1U << d);
		for (c = 0; c < 7; c++) {
			cal_from_seconds(day_s(c, 7, 0, 0), &t);
			CHECK(alarm_due(&a[0], &t) == (c == d), "due: mask bit %u on weekday %u", d, c);
		}
	}
	/* the ramp: 10 % at the start, linear to the volume at 60 s */
	CHECK(alarm_ramp(15, 0) == 1 && alarm_ramp(15, 60000) == 15 && alarm_ramp(15, 600000) == 15 &&
	      alarm_ramp(100, 0) == 10 && alarm_ramp(100, 30000) == 55 && alarm_ramp(100, 59999) == 99 &&
	      alarm_ramp(0, 0) == 0 && alarm_ramp(0, 70000) == 0 && alarm_ramp(9, 0) == 0 &&
	      alarm_ramp(9, 60000) == 9, "ramp values");
	for (v = 0, c = 1; v <= 100; v++)
		for (d = 0; d <= 61000; d += 1000)
			if (alarm_ramp(v, d) < v / 10 || alarm_ramp(v, d) > v ||
			    (d && alarm_ramp(v, d) < alarm_ramp(v, d - 1000)))
				c = 0;
	CHECK(c, "ramp: between 10 %% and the volume, never down");
	/* plan 16 D1: 5, 5, 10, 10 min after the 1st .. 4th unanswered ring, over after the 5th */
	CHECK(alarm_pause_ms(1) == 300000 && alarm_pause_ms(2) == 300000 && alarm_pause_ms(3) == 600000 &&
	      alarm_pause_ms(4) == 600000 && alarm_pause_ms(5) == 0 && alarm_pause_ms(9) == 0 &&
	      alarm_pause_ms(0) == 0, "pauses 5, 5, 10, 10 min, 5 rings");
	/* the day choices of the menu, both ways, and another mask */
	CHECK(alarm_days_step(0x7F, 1) == 0x1F && alarm_days_step(0x1F, 1) == 0x60 &&
	      alarm_days_step(0x60, 1) == 0 && alarm_days_step(0, 1) == 0x7F &&
	      alarm_days_step(0x7F, 0) == 0 && alarm_days_step(0, 0) == 0x60 &&
	      alarm_days_step(0x05, 1) == 0x7F && alarm_days_step(0x05, 0) == 0,
	      "day choices: every day, Monday to Friday, Saturday and Sunday, once");
	/* the next alarm */
	memset(a, 0, sizeof(a));
	CHECK(!alarm_next(a, day_s(0, 6, 0, 0), &at), "next: none on");
	a[0] = (struct alarm_rec){ 1, 7, 0, 0x1F, 8, 15, ALARM_USED, 9 };
	a[1] = (struct alarm_rec){ 1, 9, 0, 0x60, 8, 15, ALARM_USED, 9 };
	n = alarm_next(a, day_s(0, 6, 0, 0), &at);
	CHECK(n == 1 && at == day_s(0, 7, 0, 0), "next: Monday 06:00: alarm 1 today");
	n = alarm_next(a, day_s(0, 7, 0, 0), &at);
	CHECK(n == 1 && at == day_s(1, 7, 0, 0), "next: Monday 07:00:00: the minute is not next, Tuesday");
	n = alarm_next(a, day_s(4, 8, 0, 0), &at);
	CHECK(n == 2 && at == day_s(5, 9, 0, 0), "next: Friday 08:00: alarm 2 on Saturday");
	n = alarm_next(a, day_s(6, 9, 30, 0), &at);
	CHECK(n == 1 && at == day_s(7, 7, 0, 0), "next: Sunday 09:30: alarm 1 on Monday");
	a[0].on = 0;
	a[1] = (struct alarm_rec){ 1, 0, 0, 0, 0, 15, ALARM_USED, 9 };
	n = alarm_next(a, day_s(2, 23, 59, 30), &at);
	CHECK(n == 2 && at == day_s(3, 0, 0, 0), "next: once at 00:00 from 23:59:30: midnight");
}

/* ---- settings version 6 ----------------------------------------------------------------- */

static void test_settings_v6(void)
{
	struct settings s, r, d;
	uint8_t b[SETTINGS_BYTES], b2[SETTINGS_BYTES];
	uint32_t i;

	settings_default(&d);
	CHECK(SETTINGS_VERSION == 12 && SETTINGS_V6_BYTES == 29 && sizeof(struct alarm_rec) == ALARM_BYTES,
	      "version 12 (version 6: 29 bytes), 8 byte alarms");
	CHECK(!d.alarm[0].on && d.alarm[0].hour == 7 && !d.alarm[0].min && d.alarm[0].days == 0x1F &&
	      d.alarm[0].sound == 8 && d.alarm[0].vol == ALARM_VOL_DEFAULT && !d.alarm[1].on && d.alarm[1].hour == 9 &&
	      d.alarm[1].days == 0x60 && d.alarm[1].sound == ALARM_SOUND_DEFAULT,
	      "defaults: off, 07:00 Monday to Friday and 09:00 Saturday and Sunday, sound 8, volume 39");
	s = d;
	s.alarm[0] = (struct alarm_rec){ 1, 23, 59, 0x55, 12, 100, ALARM_USED, 9 };
	s.alarm[1] = (struct alarm_rec){ 1, 0, 0, 0, 0, 0, ALARM_USED, 9 };
	CHECK(settings_encode(&s, b) == SETTINGS_BYTES && b[0] == 12 && b[13] == 1 && b[14] == 23 &&
	      b[15] == 59 && b[16] == 0x55 && b[17] == 12 && b[18] == 100 && b[19] == ALARM_USED && b[20] == 9 &&
	      b[21] == 1 && !b[22] && !b[25], "encode: the alarms from byte 13 (plan 24: byte 6 in use, 7 the snooze)");
	CHECK(settings_decode(b, SETTINGS_BYTES, &r) == 0 && settings_encode(&r, b2) == SETTINGS_BYTES &&
	      !memcmp(b, b2, sizeof(b)) && !memcmp(r.alarm, s.alarm, sizeof(r.alarm)), "version 6 round trip");
	/* a version 5 record: the alarms default (off), their volume and the
	 * volume converted from the vendor curve (15 -> 39, 30 -> 55) */
	b[0] = 5;
	b[8] = 30;
	d.alarm[0].vol = d.alarm[1].vol = 39;
	CHECK(settings_decode(b, SETTINGS_V5_BYTES, &r) == 0 && !memcmp(r.alarm, d.alarm, sizeof(r.alarm)) &&
	      r.volume == 55, "version 5 record: loaded, both alarms default (off, volume 39 as a default "
	      "is not converted again), the stored volume 30 converted to 55");
	d.alarm[0].vol = d.alarm[1].vol = ALARM_VOL_DEFAULT;
	CHECK(settings_decode(b, SETTINGS_V6_BYTES, &r) == -1, "version 5 with 29 bytes: -1");
	b[0] = 6;
	CHECK(settings_decode(b, SETTINGS_V5_BYTES, &r) == -1, "version 6 with 13 bytes: -1");
	CHECK(settings_decode(b, SETTINGS_V6_BYTES, &r) == 0 && !memcmp(r.alarm, s.alarm, sizeof(r.alarm)) &&
	      r.hour_auto == 1 && !r.minute_auto, "version 6 record: the alarms kept, colours default");
	/* a field out of range: that alarm defaults (off), the other kept, counted once */
	for (i = 0; i < 6; i++) {
		settings_encode(&s, b);
		b[13 + i] = (uint8_t)(i == 0 ? 2 : i == 1 ? 24 : i == 2 ? 60 : i == 3 ? 0x80 : i == 4 ? 33 : 101);
		CHECK(settings_decode(b, SETTINGS_BYTES, &r) == 1 && !memcmp(&r.alarm[0], &d.alarm[0], 8) &&
		      !memcmp(&r.alarm[1], &s.alarm[1], 8), "alarm field %u out of range: alarm 1 default (off)", i);
	}
	settings_encode(&s, b);
	b[0] = 11;
	b[48] = 3;		/* a version 11 record: its holiday mask 1..3 */
	b[19] = 0xAA;
	b[20] = 0x55;
	CHECK(settings_decode(b, SETTINGS_V11_BYTES, &r) == 0 && !memcmp(r.alarm, s.alarm, sizeof(r.alarm)),
	      "version 11: the spare bytes ignored (in use, 9 min snooze, no limit)");
}

/* ---- the trigger -------------------------------------------------------------------------- */

static uint32_t settings_decode_stored_off(uint32_t n);
static int stored_alarm_is(uint32_t n, const struct alarm_rec *a);

static void test_trigger(void)
{
	static const uint8_t choices[4] = { 0x7F, 0x1F, 0x60, 0 };
	uint32_t c, d, rang, want, m, saved;

	/* each day choice on each weekday through the timer: 06:59:50 to 07:00:20 */
	for (c = 0; c < 4; c++)
		for (d = 0; d < 7; d++) {
			quiet_unit();
			set_alarm(0, 1, 7, 0, choices[c], 0, 15);
			set_clock_s(day_s(d, 6, 59, 50));
			run_ms(9500);
			CHECK(!ringing_n(), "choice %02x day %u: nothing before 07:00", choices[c], d);
			run_ms(1000);
			rang = ringing_n();
			want = !choices[c] || (choices[c] >> d & 1);
			CHECK(rang == (want ? 1U : 0U), "choice %02x weekday %u: %s at 07:00:00 (ringing %u)",
			      choices[c], d, want ? "rings" : "silent", rang);
			run_ms(20000);
			CHECK(ringing_n() == rang, "choice %02x weekday %u: still %u", choices[c], d, rang);
			if (!choices[c] && want)
				CHECK(!settings_get()->alarm[0].on, "once: it turned itself off when it rang");
		}

	/* a once alarm: rings once, is off afterwards (saved; in a gap of the loop or after the
	 * ring, never while a sound plays), not the next day */
	quiet_unit();
	set_alarm(0, 1, 6, 30, 0, 0, 15);
	run_ms(40000);			/* saved */
	saved = store.seq;
	CHECK(!settings_decode_stored_off(0), "once: stored on");
	set_clock_s(day_s(2, 6, 29, 58));
	run_ms(3000);
	CHECK(ringing_n() == 1 && !settings_get()->alarm[0].on, "once: rings at 06:30, turns itself off");
	alarm_stop("test");
	run_ms(40000);
	CHECK(store.seq > saved && settings_decode_stored_off(0) && !sched.dirty, "once: saved off (seq %u)",
	      store.seq);
	set_clock_s(day_s(3, 6, 29, 58));
	run_ms(5000);
	CHECK(!ringing_n(), "once: not the next day");

	/* midnight and Sunday to Monday */
	quiet_unit();
	set_alarm(0, 1, 0, 0, 0x7F, 0, 15);
	set_clock_s(day_s(6, 23, 59, 55));	/* Sunday */
	run_ms(6000);
	CHECK(ringing_n() == 1, "every day at 00:00: rings at midnight, Sunday to Monday");
	quiet_unit();
	set_alarm(0, 1, 0, 0, 0x1F, 0, 15);
	set_clock_s(day_s(6, 23, 59, 55));
	run_ms(6000);
	CHECK(ringing_n() == 1, "Monday to Friday at 00:00: Sunday 23:59:55 -> rings Monday 00:00");
	quiet_unit();
	set_alarm(0, 1, 0, 0, 0x60, 0, 15);
	set_clock_s(day_s(6, 23, 59, 55));
	run_ms(6000);
	CHECK(!ringing_n(), "Saturday and Sunday at 00:00: Sunday 23:59:55 -> silent on Monday");
	quiet_unit();
	set_alarm(0, 1, 0, 0, 0x60, 0, 15);
	set_clock_s(day_s(4, 23, 59, 55));	/* Friday */
	run_ms(6000);
	CHECK(ringing_n() == 1, "Saturday and Sunday at 00:00: Friday 23:59:55 -> rings Saturday");
	quiet_unit();
	set_alarm(0, 1, 23, 59, 0x40, 0, 15);	/* Sunday only */
	set_clock_s(day_s(6, 23, 58, 59));
	run_ms(2000);
	CHECK(ringing_n() == 1, "Sunday only at 23:59: rings on Sunday");
	alarm_stop("test");
	run_ms(62000);
	CHECK(!ringing_n(), "Sunday only at 23:59: not on Monday 00:00");

	/* the time set back across the alarm minute after it rang: no second ring */
	quiet_unit();
	set_alarm(0, 1, 7, 0, 0x7F, 0, 15);
	set_clock_s(day_s(0, 6, 59, 58));
	run_ms(5000);
	CHECK(ringing_n() == 1, "set back: rings at 07:00");
	alarm_stop("test");
	m = log_mark();
	set_clock_s(day_s(0, 7, 0, 10));	/* back within the minute */
	run_ms(3000);
	CHECK(!ringing_n(), "set back within the minute: no second ring");
	set_clock_s(day_s(0, 6, 59, 30));	/* back over the minute */
	run_ms(65000);
	CHECK(!ringing_n() && !log_since(m, "rings ("), "set back over the minute (an RTC resync): no second ring");
	set_clock_s(day_s(0, 6, 0, 0));		/* an hour back */
	run_ms(1000);
	set_clock_s(day_s(0, 6, 59, 58));
	run_ms(5000);
	CHECK(!ringing_n(), "set back an hour: the same minute of the same day rings once only");
	set_clock_s(day_s(1, 6, 59, 58));
	run_ms(5000);
	CHECK(ringing_n() == 1, "the next day it rings again");

	/* forward across the alarm minute: never late; forward into the minute: rings */
	quiet_unit();
	set_alarm(0, 1, 7, 0, 0x7F, 0, 15);
	set_clock_s(day_s(0, 6, 59, 30));
	run_ms(1000);
	set_clock_s(day_s(0, 7, 1, 0));
	run_ms(65000);
	CHECK(!ringing_n(), "jump from 06:59:31 to 07:01: not rung late");
	set_clock_s(day_s(0, 7, 0, 30));
	run_ms(1000);
	CHECK(ringing_n() == 1, "set back into the alarm minute (not rung yet today): rings");
	quiet_unit();
	set_alarm(0, 1, 7, 0, 0x7F, 0, 15);
	set_clock_s(day_s(0, 6, 30, 0));
	run_ms(1000);
	set_clock_s(day_s(0, 7, 0, 59));
	run_ms(500);
	CHECK(ringing_n() == 1, "jump forward to 07:00:59: rings in its last second");
	quiet_unit();
	set_alarm(0, 1, 7, 0, 0x7F, 0, 15);
	set_clock_s(day_s(0, 6, 0, 0));
	run_ms(500);
	set_clock_s(day_s(0, 8, 0, 0));
	run_ms(120000);
	CHECK(!ringing_n(), "missed while the time jumped (no valid time, unit off): not rung late");

	/* two alarms at the same minute: one ring (alarm 1); a once one among them turns off */
	quiet_unit();
	set_alarm(0, 1, 7, 0, 0x7F, 0, 15);
	set_alarm(1, 1, 7, 0, 0, 3, 40);
	set_clock_s(day_s(0, 6, 59, 58));
	m = log_mark();
	run_ms(5000);
	CHECK(ringing_n() == 1 && log_count(m, "rings (") == 1 && !settings_get()->alarm[1].on,
	      "two alarms at 07:00: one ring (alarm 1), the once alarm 2 off");
	alarm_stop("test");
	run_ms(30000);
	CHECK(!ringing_n() && log_count(m, "rings (") == 1, "two alarms: alarm 2 does not ring after the stop");
	/* an alarm due during a ring is covered by it; during a snooze it rings */
	quiet_unit();
	set_alarm(0, 1, 7, 0, 0x7F, 0, 15);
	set_alarm(1, 1, 7, 2, 0x7F, 0, 15);
	set_clock_s(day_s(0, 6, 59, 58));
	run_ms(5000);
	m = log_mark();
	run_ms(125000);
	CHECK(ringing_n() == 1 && log_since(m, "alarm: 2 due while 1 rings: counted as rung"),
	      "alarm 2 due while alarm 1 rings: counted as rung");
	quiet_unit();
	set_alarm(0, 1, 7, 0, 0x7F, 0, 15);
	set_alarm(1, 1, 7, 2, 0x7F, 0, 15);
	set_clock_s(day_s(0, 6, 59, 58));
	run_ms(5000);
	alarm_key(KA_SNOOZE);
	run_ms(125000);
	CHECK(ringing_n() == 2, "alarm 2 due during the snooze of alarm 1: rings");

	/* no valid time: never rings, whatever the RTC says */
	quiet_unit();
	set_alarm(0, 1, 7, 0, 0x7F, 0, 15);
	set_alarm(1, 1, 0, 0, 0, 0, 15);
	clk_valid = 0;
	run_ms(180000);
	CHECK(!ringing_n() && !au.beeps && alarm_armed(), "no valid time: never rings (armed: %u)", alarm_armed());
	{
		uint8_t pix[256], pal[4][3];

		CHECK(!alarm_draw(pix, pal, 0), "no valid time: no alarm picture");
	}

	/* a reboot during a ring: the ring is lost; within the alarm minute it rings again, after it not */
	quiet_unit();
	set_alarm(0, 1, 7, 0, 0x7F, 0, 15);
	run_ms(6000);
	set_clock_s(day_s(0, 6, 59, 58));
	run_ms(5000);
	CHECK(ringing_n() == 1, "reboot: rings");
	boot();
	set_clock_s(day_s(0, 7, 0, 30));	/* the RTC read at boot */
	run_ms(1000);
	CHECK(ringing_n() == 1, "reboot within the alarm minute: it rings again (a crash must not silence it)");
	run_ms(40000);
	boot();
	set_clock_s(day_s(0, 7, 1, 10));
	run_ms(65000);
	CHECK(!ringing_n() && settings_get()->alarm[0].on, "reboot after the alarm minute: silent until its next day");
	set_clock_s(day_s(1, 6, 59, 59));
	run_ms(3000);
	CHECK(ringing_n() == 1, "reboot: the next day it rings");
}

/* the newest stored record has alarm n equal to *a */
static int stored_alarm_is(uint32_t n, const struct alarm_rec *a)
{
	struct store st;
	struct settings s;
	uint8_t b[STORE_PAYLOAD_MAX];
	uint32_t len = store_open(&st, &hal, FLASH_STORE_START, FLASH_STORE_SIZE, b, sizeof(b));

	return len && settings_decode(b, len, &s) >= 0 && !memcmp(&s.alarm[n], a, sizeof(*a));
}

/* the newest stored record has alarm n off */
static uint32_t settings_decode_stored_off(uint32_t n)
{
	struct store st;
	struct settings s;
	uint8_t b[STORE_PAYLOAD_MAX];
	uint32_t len = store_open(&st, &hal, FLASH_STORE_START, FLASH_STORE_SIZE, b, sizeof(b));

	return len && settings_decode(b, len, &s) >= 0 && !s.alarm[n].on;
}

/* ---- the ring ----------------------------------------------------------------------------- */

static void test_ring(void)
{
	uint32_t m, t0, i, at[8], n = 0, last = 0, vols[5], end_s = 0;

	/* unanswered (plan 16 D1): rings of 5 min at 0, 10, 20, 35, 50 min (pauses 5, 5, 10, 10),
	 * over at 55 min */
	quiet_unit();
	set_alarm(0, 1, 7, 0, 0x7F, 0, 15);
	set_clock_s(day_s(0, 6, 59, 59));
	m = log_mark();
	t0 = clock_s() + 1;
	for (i = 0; i < 70 * 60; i++) {
		run_ms(1000);
		if (ringing_n() && !last && n < 8)
			at[n++] = clock_s() - t0;
		if (!ringing_n() && last && n == 5)
			end_s = clock_s() - t0;
		last = ringing_n();
	}
	CHECK(n == 5 && at[0] <= 1 && at[1] >= 600 && at[1] <= 601 && at[2] >= 1200 && at[2] <= 1201 &&
	      at[3] >= 2100 && at[3] <= 2101 && at[4] >= 3000 && at[4] <= 3001,
	      "unanswered: %u rings at %u, %u, %u, %u, %u s (0, 600, 1200, 2100, 3000)", n,
	      n > 0 ? at[0] : 99, n > 1 ? at[1] : 0, n > 2 ? at[2] : 0, n > 3 ? at[3] : 0, n > 4 ? at[4] : 0);
	CHECK(end_s >= 3300 && end_s <= 3301, "unanswered: the last ring ends at %u s (3300)", end_s);
	CHECK(rg.state == R_IDLE && log_since(m, "alarm: 1 over (not answered)") &&
	      log_count(m, "rings again in 5 min") == 2 && log_count(m, "rings again in 10 min") == 2 &&
	      log_count(m, "rings again in") == 4, "unanswered: pauses 5, 5, 10, 10 min, then over");
	CHECK(screen_on_calls >= 4 && au.vol == settings_get()->volume, "unanswered: the display asked for each ring, "
	      "the music volume back (%u)", au.vol);

	/* snooze: 9 min, not counted: the sequence of 5 unanswered rings starts again after it */
	quiet_unit();
	set_alarm(0, 1, 7, 0, 0x7F, 0, 15);
	set_clock_s(day_s(0, 6, 59, 59));
	run_ms(61000);
	CHECK(ringing_n() == 1, "snooze: ringing");
	t0 = clock_s();
	alarm_key(KA_SNOOZE);
	CHECK(rg.state == R_PAUSE && !audio_busy(), "snooze: paused, quiet");
	run_ms(9 * 60000 - 1000);
	CHECK(!ringing_n(), "snooze: quiet for 9 min");
	run_ms(1500);
	CHECK(ringing_n() == 1 && clock_s() - t0 >= 540 && clock_s() - t0 <= 541, "snooze: rings again after 9 min");
	alarm_key(KA_SNOOZE);
	run_ms(9 * 60000 + 500);
	CHECK(ringing_n() == 1, "snooze twice: rings again");
	m = log_mark();
	run_ms(56 * 60000);
	CHECK(rg.state == R_IDLE && log_count(m, "rings (") == 4 && log_since(m, "over (not answered)"),
	      "after a snooze: 5 unanswered rings, then over (%u more rings)", log_count(m, "rings ("));
	/* stop: any other key; nothing more that day */
	quiet_unit();
	set_alarm(0, 1, 7, 0, 0x7F, 0, 15);
	set_clock_s(day_s(0, 6, 59, 59));
	run_ms(3000);
	alarm_key(KA_ALARM_STOP);
	m = log_mark();
	run_ms(60 * 60000);
	CHECK(rg.state == R_IDLE && !log_since(m, "rings (") && !audio_busy(), "stop: over, quiet for the hour after");
	/* a snooze during a pause does nothing; ALARM STOP ends a pause too */
	quiet_unit();
	set_alarm(0, 1, 7, 0, 0x7F, 0, 15);
	set_clock_s(day_s(0, 6, 59, 59));
	run_ms(3000);
	alarm_key(KA_SNOOZE);
	t0 = rg.until;
	alarm_key(KA_SNOOZE);
	CHECK(rg.state == R_PAUSE && rg.until == t0, "a snooze key while paused: nothing");
	CHECK(alarm_stop("test") && rg.state == R_IDLE && !alarm_stop("again"), "stop ends a pause; nothing to stop then");

	/* the ramp through the timer: 10 % at the start, the volume at 60 s; music volume after */
	quiet_unit();
	set_alarm(0, 1, 7, 0, 0x7F, 0, 80);
	set_clock_s(day_s(0, 6, 59, 59));
	run_ms(1000);
	for (i = 0; !ringing_n() && i < 100; i++)
		run_ms(10);
	vols[0] = au.vol;
	run_ms(15000);
	vols[1] = au.vol;
	run_ms(15000);
	vols[2] = au.vol;
	run_ms(30500);
	vols[3] = au.vol;
	run_ms(60000);
	vols[4] = au.vol;
	CHECK(vols[0] == 8 && vols[1] >= 25 && vols[1] <= 27 && vols[2] >= 43 && vols[2] <= 45 && vols[3] == 80 &&
	      vols[4] == 80, "ramp: %u %u %u %u %u (8 at the start, 80 from 60 s)", vols[0], vols[1], vols[2], vols[3],
	      vols[4]);
	alarm_key(KA_SNOOZE);
	CHECK(au.vol == SETTINGS_VOLUME_DEFAULT && settings_get()->volume == SETTINGS_VOLUME_DEFAULT &&
	      radio.avrcp_volumes == 0,
	      "ramp: the music volume back (%u), the setting not touched, no AVRCP message", au.vol);
	run_ms(9 * 60000 + 500);
	CHECK(ringing_n() && au.vol == 8, "ramp: starts again with the next ring (%u)", au.vol);

	/* the beep loops (restarted when the player is idle) */
	quiet_unit();
	set_alarm(0, 1, 7, 0, 0x7F, 0, 15);
	set_clock_s(day_s(0, 6, 59, 59));
	run_ms(1500);
	m = au.beeps;
	run_ms(10000);
	CHECK(au.beeps - m >= 12 && au.beeps - m <= 14 && !strcmp(au.what, "beep 3"),
	      "sound 0: beep 3 (0.7 s) looped at the next 250 ms tick (%u in 10 s)", au.beeps - m);

	/* a VOICE sound with the radio off: the prompt, looped; it fails: the beep for the rest of the ring */
	quiet_unit();
	set_alarm(0, 1, 7, 0, 0x7F, 8, 15);
	set_clock_s(day_s(0, 6, 59, 59));
	run_ms(2000);
	CHECK(au.voices == 1 && !strcmp(au.what, "voice 39") && !au.beeps, "sound 8: VOICE 39 plays");
	run_ms(31000);
	CHECK(au.voices == 2, "sound 8: looped after its 30 s (%u)", au.voices);
	CHECK(au.rings == 2, "sound 8: the ring opens it in the loop mode (voice_ring, %u)", au.rings);
	alarm_stop("test");
	/* plan 16 D6: a sound with a gapless tag loops inside the player: no restart, the stop ends it */
	quiet_unit();
	set_alarm(0, 1, 7, 0, 0x7F, 8, 15);
	au.gapless = 1;
	set_clock_s(day_s(0, 6, 59, 59));
	m = log_mark();
	run_ms(2000);
	CHECK(au.voices == 1 && au.rings == 1 && audio_busy() && log_since(m, "alarm: sound 8 (voice 39) loops gapless"),
	      "gapless sound 8: plays in the loop mode");
	run_ms(120000);
	CHECK(au.voices == 1 && audio_busy() && ringing_n() == 1, "gapless sound 8: still the first start after "
	      "2 min (%u starts)", au.voices);
	alarm_key(KA_ALARM_STOP);
	CHECK(rg.state == R_IDLE && !audio_busy() && au.stops == 1, "gapless sound 8: the key stops the loop");
	quiet_unit();
	set_alarm(0, 1, 7, 0, 0x7F, 8, 15);
	au.gapless = 1;
	set_clock_s(day_s(0, 6, 59, 59));
	run_ms(2000);
	alarm_key(KA_SNOOZE);
	CHECK(rg.state == R_PAUSE && !audio_busy() && au.stops == 1, "gapless sound 8: a snooze stops the loop");
	run_ms(9 * 60000 + 500);
	CHECK(ringing_n() == 1 && au.voices == 2 && au.rings == 2 && audio_busy(), "gapless sound 8: rings again "
	      "after the snooze, looped again (%u, %u)", au.voices, au.rings);
	alarm_stop("test");
	quiet_unit();
	set_alarm(0, 1, 7, 0, 0x7F, 1, 15);
	au.voice_fail = 1;
	set_clock_s(day_s(0, 6, 59, 59));
	m = log_mark();
	run_ms(2000);
	CHECK(ringing_n() && au.beeps >= 1 && !au.voices && !strcmp(au.what, "beep 3") &&
	      log_since(m, "alarm: sound 1 (voice 34) did not start (-3): the beep instead"),
	      "a prompt that does not start: the beep instead");
	au.voice_fail = 0;
	run_ms(5000);
	CHECK(!au.voices && au.beeps >= 5, "the beep for the rest of that ring (no new try of the prompt)");
	alarm_key(KA_SNOOZE);
	run_ms(9 * 60000 + 500);
	CHECK(au.voices == 1, "the next ring tries the prompt again");

	/* plan 15 review M1a: VOICE's checksum BAD (a damaged or half written VOICE): the beep, no
	 * prompt; still pending: the prompt plays */
	alarm_stop("test");
	quiet_unit();
	set_alarm(0, 1, 7, 0, 0x7F, 8, 15);
	au.sum_state = "BAD";
	set_clock_s(day_s(0, 6, 59, 59));
	m = log_mark();
	run_ms(2000);
	CHECK(ringing_n() && au.beeps >= 1 && !au.voices && !strcmp(au.what, "beep 3") &&
	      log_since(m, "alarm: sound 8: VOICE's checksum is BAD: the beep instead"),
	      "VOICE's checksum BAD: the beep instead of the prompt");
	run_ms(5000);
	CHECK(!au.voices && au.beeps >= 5, "... for the rest of that ring");
	alarm_stop("test");
	quiet_unit();
	set_alarm(0, 1, 7, 0, 0x7F, 8, 15);
	au.sum_state = "pending";
	set_clock_s(day_s(0, 6, 59, 59));
	run_ms(2000);
	CHECK(au.voices == 1 && !strcmp(au.what, "voice 39") && !au.beeps,
	      "VOICE's checksum still pending: the prompt plays");
	alarm_stop("test");
	quiet_unit();
	set_alarm(0, 1, 7, 0, 0x7F, 0, 15);
	au.sum_state = "BAD";
	set_clock_s(day_s(0, 6, 59, 59));
	m = log_mark();
	run_ms(2000);
	CHECK(au.beeps >= 1 && !log_since(m, "checksum is BAD"), "sound 0 (the beep) with the checksum BAD: "
	      "the beep, nothing said");
	alarm_stop("test");
	quiet_unit();

	/* a ring stops a tone or prompt playing */
	quiet_unit();
	audio_beep(5);
	au.end_us = now_us + 5000000U;
	alarm_cmd("RING 2");
	CHECK(ringing_n() == 2 && au.stops >= 1 && !strcmp(au.what, "beep 3"), "a ring stops the sound playing");

	/* the update link and a power off end it, without a radio restart; the menu closes */
	alarm_off("update link");
	CHECK(rg.state == R_IDLE && !audio_busy(), "alarm_off (update link): over, quiet");
	alarm_cmd("RING 1");
	alarm_key(KA_SNOOZE);
	alarm_off("power off");
	run_ms(10 * 60000);
	CHECK(rg.state == R_IDLE, "alarm_off (power off) during a pause: no ring after it");
}

#if BT
/* ---- plan 18: the ring with the radio on; the radio pause and restart (D3) ------------- */

static void test_radio(void)
{
	struct settings s;
	char l[160];
	uint32_t m, r0, need = 512U + MP3_SRC_HEAP + 8200U;

	/* plan 18 R2: a VOICE sound with the radio on, clock mode: the radio stays; snooze, the next ring, stop:
	 * never stopped, never started */
	quiet_unit();
	radio.on = 1;
	radio.links = 1;
	set_alarm(0, 1, 7, 0, 0x7F, 8, 15);
	set_clock_s(day_s(0, 6, 59, 59));
	m = log_mark();
	run_ms(2000);
	snprintf(l, sizeof(l), "alarm: ring with the radio on (largest free %u, need %u)", LARGEST_CLOCK, need);
	CHECK(ringing_n() && !radio.pauses && radio.on && au.voices == 1 && au.rings == 1 && !au.beeps &&
	      log_since(m, l) && need == 26504U, "radio on, clock mode: the prompt plays beside the radio (%s)", l);
	CHECK(hp.held && hp.holds == 1, "the ring holds the animations (the index released)");
	alarm_key(KA_SNOOZE);
	run_ms(3000);
	CHECK(!radio.resumes && !radio.pauses && radio.on && !hp.held && hp.releases == 1,
	      "snooze: the radio untouched, the animations back");
	run_ms(9 * 60000);
	CHECK(ringing_n() && !radio.pauses && radio.on && au.voices == 2 && hp.held, "the next ring: the radio stays on");
	alarm_key(KA_ALARM_STOP);
	run_ms(3000);
	CHECK(!radio.resumes && !radio.pauses && radio.on && !audio_busy() && !hp.held,
	      "stop: the radio untouched, the animations back");
	/* the 5 ring sequence with the radio on */
	quiet_unit();
	radio.on = 1;
	set_alarm(0, 1, 7, 0, 0x7F, 8, 15);
	set_clock_s(day_s(0, 6, 59, 59));
	m = log_mark();
	run_ms(56 * 60000);
	CHECK(rg.state == R_IDLE && !radio.pauses && !radio.resumes && radio.on &&
	      log_count(m, "alarm: ring with the radio on") == 5 && hp.holds == 5 && hp.releases == 5 && !hp.held,
	      "unanswered: 5 rings with the radio on, never stopped (holds %u)", hp.holds);
	/* animation mode: the index (6,980 bytes) is released before the check, so the sound fits */
	quiet_unit();
	radio.on = 1;
	hp.anim = 1;
	set_alarm(0, 1, 7, 0, 0x7F, 8, 15);
	m = log_mark();
	alarm_cmd("RING 1");
	CHECK(ringing_n() && !radio.pauses && au.voices == 1 && hp.held && log_since(m, l),
	      "animation mode: the index released, then the ring with the radio on (%s)", l);
	alarm_stop("test");
	CHECK(!hp.held && hp.releases == 1 && radio.on, "animation mode: the index back when the ring is over");
	/* R3: the heap short (a big allocation): the radio paused for the ring, as before plan 18 */
	quiet_unit();
	radio.on = 1;
	radio.links = 1;
	hp.largest = need - 1;
	set_alarm(0, 1, 7, 0, 0x7F, 8, 15);
	set_clock_s(day_s(0, 6, 59, 59));
	m = log_mark();
	run_ms(2000);
	snprintf(l, sizeof(l), "alarm: radio paused for the ring: short of memory (largest free %u, need %u)",
		 need - 1, need);
	CHECK(ringing_n() && radio.pauses == 1 && !radio.on && au.voices == 1 && !au.beeps && log_since(m, l),
	      "short of memory: the radio paused, the prompt plays (%s)", l);
	alarm_key(KA_SNOOZE);
	run_ms(1000);
	CHECK(radio.resumes == 0 && !radio.on, "snooze: no radio start while audio still holds its ring memory "
	      "(unit 1: 'no room in the heap' in animation mode)");
	run_ms(1500);
	CHECK(radio.resumes == 1 && radio.on && radio.starts == 1, "snooze: the radio starts again once audio is idle");
	run_ms(9 * 60000 + 500);
	CHECK(ringing_n() && radio.pauses == 2 && !radio.on && au.voices == 2, "the next ring: the radio stops again");
	alarm_key(KA_ALARM_STOP);
	CHECK(radio.resumes == 1 && !radio.on, "stop: not yet (audio holds)");
	run_ms(2500);
	CHECK(radio.resumes == 2 && radio.on && !audio_busy(), "stop: the radio starts again (D7 pages the phone)");
	/* a ring while the start still waits: the radio counts as stopped for that ring, starts after it */
	quiet_unit();
	radio.on = 1;
	hp.largest = 20000;
	set_alarm(0, 1, 7, 0, 0x7F, 8, 15);
	alarm_cmd("RING 1");
	alarm_stop("test");
	run_ms(500);
	alarm_cmd("RING 1");
	CHECK(ringing_n() && radio.pauses == 1 && radio.resumes == 0 && !radio.on && rg.radio,
	      "a ring while the start waits: still stopped for it (pauses %u, resumes %u)", radio.pauses, radio.resumes);
	alarm_stop("test");
	run_ms(2500);
	CHECK(radio.resumes == 1 && radio.on, "after that ring the radio starts once");
	/* the setting bt turned off meanwhile: resume leaves it off */
	quiet_unit();
	radio.on = 1;
	hp.largest = 20000;
	set_alarm(0, 1, 7, 0, 0x7F, 8, 15);
	set_clock_s(day_s(0, 6, 59, 59));
	run_ms(2000);
	s = *settings_get();
	s.bt = 0;
	settings_update(&s, 0);
	alarm_stop("test");
	run_ms(2500);
	CHECK(radio.pauses == 1 && radio.resumes == 1 && !radio.on, "setting bt off during the ring: the radio stays off");
	s.bt = 1;
	settings_update(&s, 0);
	/* the radio was off: nothing to stop or restart */
	quiet_unit();
	set_alarm(0, 1, 7, 0, 0x7F, 8, 15);
	set_clock_s(day_s(0, 6, 59, 59));
	m = log_mark();
	run_ms(2000);
	alarm_stop("test");
	CHECK(!radio.pauses && !radio.resumes && !radio.on && au.voices == 1 && !log_since(m, "radio"),
	      "radio off: the prompt plays, nothing about the radio");
	/* R2: the phone streams at the ring: paused (AVRCP), our sink stopped and the audio memory freed at
	 * once (audio_release: a ring held there would split the heap, unit 1 2026-11-15), the sound at once
	 * with the radio on; the phone's A2DP is never closed */
	quiet_unit();
	radio.on = radio.links = radio.streaming = radio.phone = 1;
	radio.end_after_pause_ms = 400;
	au.end_us = now_us + 60000000U;
	set_alarm(0, 1, 7, 0, 0x7F, 8, 15);
	m = log_mark();
	r0 = au.releases;
	alarm_cmd("RING 1");
	snprintf(l, sizeof(l), "alarm: ring with the radio on (largest free %u, need %u)", LARGEST_CLOCK, need);
	CHECK(ringing_n() && radio.rc_pauses == 1 && !radio.streaming && au.releases == r0 + 1 && au.voices == 1 &&
	      !radio.pauses && radio.on && log_since(m, l),
	      "a stream at the ring: the phone paused, our sink stopped and the memory freed, the prompt at once "
	      "(the audio ring counted: %s)", l);
	run_ms(1000);
	CHECK(au.voices == 1 && !radio.pauses && radio.on, "1 s later: the prompt plays on, the radio stays");
	alarm_stop("test");
	/* the pause does not end it: the sound plays all the same, the radio stays, the stream goes on into
	 * the closed sink (its packets dropped) */
	quiet_unit();
	radio.on = radio.links = radio.streaming = radio.phone = 1;
	radio.end_after_pause_ms = 0;
	au.end_us = now_us + 60000000U;
	set_alarm(0, 1, 7, 0, 0x7F, 8, 15);
	m = log_mark();
	alarm_cmd("RING 1");
	run_ms(3000);
	CHECK(au.voices == 1 && radio.rc_pauses == 1 && !radio.pauses && radio.on && radio.phone &&
	      !log_since(m, "radio paused"), "a phone that ignores the pause: the prompt with the radio on all the same");
	alarm_stop("test");
	run_ms(2500);
	CHECK(radio.on && !radio.resumes, "nothing to restart after it");
	radio.phone = 0;
	/* a sound playing at the ring (a prompt): released at once, so the ring memory counts as needed */
	quiet_unit();
	radio.on = radio.links = 1;
	au.end_us = now_us + 60000000U;
	set_alarm(0, 1, 7, 0, 0x7F, 8, 15);
	m = log_mark();
	alarm_cmd("RING 1");
	CHECK(au.voices == 1 && radio.on && log_since(m, l), "a sound at the ring: released, the full need (%s)", l);
	alarm_stop("test");
	/* the beep with the radio on and no stream: the radio stays */
	quiet_unit();
	radio.on = 1;
	radio.links = 1;
	set_alarm(0, 1, 7, 0, 0x7F, 0, 15);
	set_clock_s(day_s(0, 6, 59, 59));
	m = log_mark();
	run_ms(2000);
	snprintf(l, sizeof(l), "alarm: ring with the radio on (largest free %u, need %u)", LARGEST_CLOCK, 512U + 8200U);
	CHECK(ringing_n() && !radio.pauses && radio.on && au.beeps && log_since(m, l), "sound 0, no stream: the radio "
	      "stays on (%s)", l);
	alarm_stop("test");
	/* a beep ring over a stream: the phone paused, then the beep with the radio on */
	quiet_unit();
	radio.on = radio.links = radio.streaming = radio.phone = 1;
	radio.end_after_pause_ms = 100;
	au.end_us = now_us + 60000000U;
	alarm_cmd("RING 1");
	run_ms(500);
	CHECK(!radio.pauses && radio.on && radio.rc_pauses == 1 && !strcmp(au.what, "beep 3"),
	      "a beep ring over a stream: the phone paused, the beep, the radio stays");
	/* the update link (radio on, beep): ends the ring, no restart (the radio is on anyway) */
	quiet_unit();
	radio.on = 1;
	radio.links = 1;
	alarm_cmd("RING 1");
	alarm_off("update link");
	CHECK(rg.state == R_IDLE && !radio.resumes && radio.on && !hp.held, "update link: ring over, the radio untouched");
	/* a power off ends a VOICE ring paused for memory without restarting the radio */
	quiet_unit();
	radio.on = 1;
	hp.largest = 20000;
	set_alarm(0, 1, 7, 0, 0x7F, 8, 15);
	alarm_cmd("RING 1");
	alarm_off("power off");
	CHECK(rg.state == R_IDLE && !radio.resumes && !radio.on && !rg.radio, "power off: ring over, no radio restart");
	/* a VOICE preview with the radio on: the beep instead */
	quiet_unit();
	radio.on = 1;
	alarm_key(KA_MENU);
	alarm_key(KA_MENU_OK);		/* alarm 1 */
	mn.field = F_SOUND;
	alarm_key(KA_MENU_PLUS);
	CHECK(au.beeps == 1 && !au.voices && !au.voice_refused && radio.on && !radio.pauses,
	      "radio on: the sound preview is the beep, the radio stays");
	radio.streaming = 1;
	m = au.beeps;
	alarm_key(KA_MENU_PLUS);
	CHECK(au.beeps == m && !au.voices, "a stream plays: no preview");
	alarm_off("test");
}

/* ---- the save rule (3.5) ---------------------------------------------------------------- */

static void test_save(void)
{
	struct settings s;
	uint32_t seq;

	quiet_unit();
	run_ms(40000);			/* the changes of quiet_unit saved, the 30 s gap over */
	/* since 2026-11-14 a link without a stream does not hold saves back (a radio setting changed with
	 * the phone connected was lost at a reboot, plan 12 step 12.2); the 5 s quiet time and 30 s gap stay
	 * for everything but the alarms */
	radio.on = 1;
	radio.links = 1;
	seq = store.seq;
	s = *settings_get();
	s.bright = s.bright == 6 ? 7 : 6;
	settings_update(&s, "test");
	run_ms(4000);
	CHECK(store.seq == seq && sched.dirty, "a link up, no stream: a brightness change waits its 5 s quiet time");
	run_ms(2000);
	CHECK(store.seq == seq + 1 && !sched.dirty, "a link up, no stream: then saved (the link no longer holds it)");
	alarm_cmd("SET 1 06:45 31 8 20");
	run_ms(1100);
	CHECK(store.seq == seq + 2 && !sched.dirty && settings_decode_stored_off(0) == 0,
	      "a link up, no stream: the alarm change is saved within a second, no quiet time, no 30 s gap");
	/* a stream plays: every change waits until it ends */
	radio.streaming = 1;
	au.end_us = now_us + 120000000U;
	alarm_cmd("OFF 1");
	s = *settings_get();
	s.bright = s.bright == 6 ? 7 : 6;
	settings_update(&s, "test");
	run_ms(60000);
	CHECK(store.seq == seq + 2 && sched.dirty, "a stream plays: the alarm and brightness changes wait");
	radio.streaming = 0;
	au.end_us = 0;
	run_ms(2000);
	CHECK(store.seq == seq + 3 && !sched.dirty && settings_decode_stored_off(0),
	      "the stream over (link still up): saved (both changes in one record)");
	/* a brightness change with the stream over and the link up: saved after the quiet time and the gap */
	s = *settings_get();
	s.bright = s.bright == 6 ? 7 : 6;
	settings_update(&s, "test");
	run_ms(40000);
	CHECK(store.seq == seq + 4 && !sched.dirty, "a later brightness change, link up: saved within the 30 s gap rule");
	radio.links = 0;
	/* never while a sound plays (a ring, a tone), with or without a link */
	radio.on = 0;
	run_ms(40000);
	seq = store.seq;
	au.end_us = now_us + 60000000U;
	alarm_cmd("SET 2 08:15 96 3 40");
	run_ms(50000);
	CHECK(store.seq == seq && sched.dirty, "a sound plays, no link: the alarm change waits");
	au.end_us = 0;
	run_ms(2000);
	CHECK(store.seq == seq + 1 && !sched.dirty, "the sound over: saved");
}
#endif

/* ---- the menu ----------------------------------------------------------------------------------- */

static void keys(const uint32_t *a, uint32_t n)
{
	uint32_t i;

	for (i = 0; i < n; i++) {
		alarm_key(a[i]);
		run_ms(100);
	}
}

static void test_menu(void)
{
	static const uint32_t set1[] = {
		KA_MENU, KA_MENU_OK,			/* alarm 1 */
		KA_MENU_PLUS, KA_MENU_OK,		/* on */
		KA_MENU_MINUS, KA_MENU_MINUS, KA_MENU_MINUS, KA_MENU_MINUS, KA_MENU_MINUS,
		KA_MENU_MINUS, KA_MENU_MINUS, KA_MENU_MINUS, KA_MENU_OK,	/* hour 7 - 8 = 23 */
		KA_MENU_MINUS, KA_MENU_OK,		/* minute 0 - 1 = 59 */
		KA_MENU_PLUS, KA_MENU_OK,		/* Monday to Friday -> Saturday and Sunday */
		KA_MENU_MINUS, KA_MENU_MINUS, KA_MENU_MINUS, KA_MENU_MINUS, KA_MENU_MINUS,
		KA_MENU_OK,				/* sound 0 - 5 = 8 (wraps over 12) */
		KA_MENU_PLUS, KA_MENU_PLUS, KA_MENU_OK,	/* volume 15 -> 16 -> 20 */
	};
	static const uint32_t back[] = {
		KA_MENU, KA_MENU_PLUS, KA_MENU_OK,	/* alarm 2 */
		KA_MENU_PLUS, KA_MENU_OK,		/* on: applied */
		KA_MENU_PLUS, KA_MENU_BACK,		/* hour 10, not confirmed: dropped */
	};
	struct alarm_rec a;
	uint8_t pix[256], pal[4][3], ref[256];
	uint32_t m, lit, i, seq, u;

	quiet_unit();
	run_ms(40000);
	set_clock_s(day_s(2, 12, 0, 0));
	seq = store.seq;
	m = log_mark();
	keys(set1, sizeof(set1) / sizeof(set1[0]));
	a = settings_get()->alarm[0];
	CHECK(a.on && a.hour == 23 && a.min == 59 && a.days == 0x60 && a.sound == 8 && a.vol == 20,
	      "menu: alarm 1 set to on 23:59 Saturday and Sunday, sound 8, volume 20 (%u %u:%u %02x %u %u)",
	      a.on, a.hour, a.min, a.days, a.sound, a.vol);
	CHECK(mn.open && mn.level == 0, "menu: back at the top after the last field");
	CHECK(log_count(m, "key: alarm 1") == 6 && au.beeps == 0 && au.voices == 7 && au.vol == SETTINGS_VOLUME_DEFAULT &&
	      !audio_busy(),
	      "menu: each field applied on its confirm; previews: sounds 12..8 and the volume (prompts, radio off), "
	      "stopped at the confirm, the music volume back");
	run_ms(35000);
	CHECK(store.seq > seq && !sched.dirty && stored_alarm_is(0, &a), "menu: saved (%u records), the stored alarm 1 "
	      "is the one set", store.seq - seq);
	keys(back, sizeof(back) / sizeof(back[0]));
	CHECK(settings_get()->alarm[1].on && settings_get()->alarm[1].hour == 9 && mn.open && !mn.level,
	      "menu: sun in a field: back to the top, the confirmed field stays, the other dropped");
	alarm_key(KA_MENU_BACK);
	CHECK(!mn.open, "menu: sun at the top closes it");
	/* 20 s without a key closes it */
	alarm_key(KA_MENU);
	run_ms(19500);
	CHECK(mn.open, "menu: open after 19.5 s");
	run_ms(1000);
	CHECK(!mn.open, "menu: closed 20 s after the last key");
	/* a ring closes the menu; the menu does not open while ringing */
	alarm_key(KA_MENU);
	alarm_cmd("RING 1");
	CHECK(!mn.open && ringing_n() == 1, "a ring closes the menu");
	alarm_key(KA_MENU);
	CHECK(!mn.open, "the menu does not open while ringing");
	alarm_stop("test");
	/* pairing (the clock key held 6 s) closes it */
	alarm_key(KA_MENU);
	alarm_key(KA_PAIR);
	CHECK(!mn.open, "pairing mode closes the menu");
	/* the clock: hour and minute, the RTC written with seconds 0, the date kept */
	set_clock_s(day_s(2, 12, 34, 56));
	rtc_writes = 0;
	alarm_key(KA_MENU);
	alarm_key(KA_MENU_MINUS);		/* top: CLK (wraps) */
	alarm_key(KA_MENU_OK);
	CHECK(mn.item == ALARMS && mn.hour == 12 && mn.min == 34, "clock: starts from the time now");
	alarm_key(KA_MENU_PLUS);
	alarm_key(KA_MENU_OK);
	alarm_key(KA_MENU_MINUS);
	alarm_key(KA_MENU_MINUS);
	alarm_key(KA_MENU_OK);
	CHECK(rtc_writes == 1 && rtc_t.year == 2026 && rtc_t.month == 11 && rtc_t.day == MON + 2 && rtc_t.hour == 13 &&
	      rtc_t.min == 32 && rtc_t.sec == 0 && rtc_t.wday == 3 && clock_s() == day_s(2, 13, 32, 0),
	      "clock: RTC and clock set to 13:32:00 on the same date (Wednesday)");
	/* without a valid time: 2026-01-01 */
	clk_valid = 0;
	alarm_key(KA_MENU_OK);
	alarm_key(KA_MENU_PLUS);
	alarm_key(KA_MENU_OK);
	alarm_key(KA_MENU_OK);
	CHECK(rtc_writes == 2 && rtc_t.year == 2026 && rtc_t.month == 1 && rtc_t.day == 1 && rtc_t.hour == 1 &&
	      rtc_t.min == 0 && clk_valid, "clock without a valid time: 2026-01-01 01:00");
	/* the RTC refuses: the clock stays */
	rtc_ok = 0;
	m = clock_s();
	i = log_mark();
	alarm_key(KA_MENU_OK);
	alarm_key(KA_MENU_OK);
	alarm_key(KA_MENU_OK);
	CHECK(clock_s() == m && log_since(i, "NOT set"), "the RTC refuses: clock not set");
	rtc_ok = 1;
	alarm_off("test");

	/* pictures: the menu and the ring draw, nothing otherwise */
	quiet_unit();
	CHECK(!alarm_draw(pix, pal, 0), "pictures: none when idle");
	alarm_key(KA_MENU);
	CHECK(alarm_draw(pix, pal, 0), "pictures: the menu");
	for (i = lit = 0; i < 256; i++)
		lit += pix[i] != 0;
	CHECK(lit > 20 && pal[1][0] == 255, "pictures: the top screen has its text (%u pixels)", lit);
	alarm_key(KA_MENU_OK);
	mn.field = F_DAYS;
	mn.w.days = 0x1F;
	alarm_draw(pix, pal, 0);
	for (i = lit = 0; i < 7; i++)
		lit += pix[11 * 16 + 1 + 2 * i] == C_GREEN;
	CHECK(lit == 5 && pix[11 * 16 + 11] == C_GREY, "pictures: the days row shows Monday to Friday");
	alarm_off("test");
	set_clock_s(day_s(0, 7, 5, 0));
	alarm_cmd("RING 2");
	CHECK(alarm_draw(pix, pal, 100) && pal[3][0] == 255 && !pal[3][1], "pictures: the ring");
	for (i = lit = 0; i < 240; i++)
		lit += pix[i] != 0;
	for (i = m = 0; i < 256; i++)
		m += pix[i] == 3;
	CHECK(lit > 30 && !m, "pictures: the time in the bright half (%u pixels), no number", lit);
	/* plan 24: the alarm number in red 3x5 digits in the dark half (the dots counted to 2 only) */
	for (u = 0; u < 4; u++) {
		static const char *const nums[4] = { "1", "2", "9", "10" };
		const char *want = nums[u];
		char c[16];
		uint32_t other = 0, red = 0, x0;

		alarm_off("test");
		snprintf(c, sizeof(c), "RING %s", want);
		alarm_cmd(c);
		alarm_draw(pix, pal, 600);
		memset(ref, 0, sizeof(ref));
		x0 = (16 - (4 * (uint32_t)strlen(want) - 1)) / 2;
		for (i = 0; want[i]; i++)
			face_put3x5(ref, x0 + 4 * i, 5, (uint32_t)(want[i] - '0'), 3);
		for (i = 0; i < 256; i++) {
			other += pix[i] != ref[i];
			red += pix[i] == 3;
		}
		CHECK(ringing_n() == (uint32_t)atoi(want) && !other && red >= 7, "pictures: alarm %s ringing: its number "
		      "in red 3x5 digits at row 5 in the dark half, nothing else (%u red pixels, %u others)", want, red,
		      other);
	}
	alarm_off("test");
}

/* ---- the sound list (plan 15) ---------------------------------------------------------------- */

static void test_sounds(void)
{
	static const uint32_t to_sound[] = {
		KA_MENU, KA_MENU_OK,			/* alarm 1 */
		KA_MENU_OK, KA_MENU_OK, KA_MENU_OK, KA_MENU_OK,	/* on, hour, minute, days kept */
	};
	char l[160];
	struct settings s, r;
	uint8_t b[SETTINGS_BYTES];
	uint32_t m, i;

	/* a list of 5 sounds, entries 1..5, default 3: sound n plays entry n */
	set_list(5, 3);
	quiet_unit();
	set_alarm(0, 1, 7, 0, 0x7F, 4, 15);
	set_clock_s(day_s(0, 6, 59, 59));
	run_ms(2000);
	CHECK(au.voices == 1 && !strcmp(au.what, "voice 4") && !au.beeps, "list: sound 4 plays entry 4 (%s)", au.what);
	alarm_stop("test");
	quiet_unit();
	set_alarm(0, 1, 7, 0, 0x7F, 1, 15);
	set_clock_s(day_s(0, 6, 59, 59));
	run_ms(2000);
	CHECK(au.voices == 1 && !strcmp(au.what, "voice 1"), "list: sound 1 plays entry 1 (%s)", au.what);
	alarm_stop("test");
	quiet_unit();
	set_alarm(0, 1, 7, 0, 0x7F, 5, 15);
	set_clock_s(day_s(0, 6, 59, 59));
	run_ms(2000);
	CHECK(!strcmp(au.what, "voice 5"), "list: sound 5, the last, plays entry 5 (%s)", au.what);
	alarm_stop("test");

	/* a saved sound above the count: the list's default, the alarm stays on, nothing is rewritten */
	quiet_unit();
	set_alarm(0, 1, 7, 0, 0x7F, 20, 15);
	set_clock_s(day_s(0, 6, 59, 59));
	m = log_mark();
	run_ms(2000);
	CHECK(ringing_n() && au.voices == 1 && !strcmp(au.what, "voice 3") && !au.beeps,
	      "saved sound 20 of 5: rings the default (entry 3), not the beep (%s)", au.what);
	CHECK(settings_get()->alarm[0].on && settings_get()->alarm[0].sound == 20 &&
	      !log_since(m, "did not start"), "... the alarm stays on, its record is as saved");
	alarm_stop("test");
	CHECK(settings_get()->alarm[0].on && settings_get()->alarm[0].sound == 20,
	      "... also after the ring (stop)");
	/* the same record loaded from the settings region, not set by hand: on, sound 20 survives decode */
	s = *settings_get();
	settings_encode(&s, b);
	CHECK(settings_decode(b, SETTINGS_BYTES, &r) == 0 && r.alarm[0].on && r.alarm[0].sound == 20,
	      "settings load: sound 20 is in range (max %u), the alarm stays on", ALARM_SOUNDS_MAX);
	b[17] = 32;
	CHECK(settings_decode(b, SETTINGS_BYTES, &r) == 0 && r.alarm[0].on && r.alarm[0].sound == 32,
	      "settings load: sound 32 ok");
	b[17] = 33;
	CHECK(settings_decode(b, SETTINGS_BYTES, &r) == 1 && !r.alarm[0].on, "settings load: sound 33: that alarm defaults (off)");
	/* the same with the stock list: sound 13 plays the default (VOICE 39) */
	set_list(0, 0);
	quiet_unit();
	set_alarm(0, 1, 7, 0, 0x7F, 13, 15);
	set_clock_s(day_s(0, 6, 59, 59));
	run_ms(2000);
	CHECK(!strcmp(au.what, "voice 39") && settings_get()->alarm[0].on, "stock list: sound 13 rings sound 8 (VOICE 39), on");
	alarm_stop("test");
	quiet_unit();
	set_alarm(0, 1, 7, 0, 0x7F, 12, 15);
	set_clock_s(day_s(0, 6, 59, 59));
	run_ms(2000);
	CHECK(!strcmp(au.what, "voice 42"), "stock list: sound 12 is VOICE 42 as before (%s)", au.what);
	alarm_stop("test");

	/* a failing sound still falls back to the beep (play() keeps that) with a list as well */
	set_list(3, 1);
	quiet_unit();
	set_alarm(0, 1, 7, 0, 0x7F, 2, 15);
	au.voice_fail = 1;
	set_clock_s(day_s(0, 6, 59, 59));
	m = log_mark();
	run_ms(2000);
	CHECK(ringing_n() && au.beeps >= 1 && !au.voices &&
	      log_since(m, "alarm: sound 2 (voice 2) did not start (-3): the beep instead"),
	      "list: a sound that does not start: the beep instead");
	au.voice_fail = 0;
	alarm_stop("test");

	/* the menu wraps over 0..count: 3 sounds, the sound field starts at 0 */
	set_list(3, 1);
	quiet_unit();
	run_ms(40000);
	set_clock_s(day_s(2, 12, 0, 0));
	set_alarm(0, 0, 7, 0, 0x1F, 0, 15);
	keys(to_sound, sizeof(to_sound) / sizeof(to_sound[0]));
	CHECK(mn.open && mn.field == F_SOUND && mn.w.sound == 0, "menu: at the sound field, sound 0");
	for (i = 1; i <= 5; i++) {
		alarm_key(KA_MENU_PLUS);
		run_ms(100);
		CHECK(mn.w.sound == i % 4, "menu: plus %u: sound %u (wraps 0 1 2 3 0 1)", i, mn.w.sound);
	}
	CHECK(mn.w.sound == 1 && !strcmp(au.what, "voice 1") && !au.rings,
	      "menu: the preview plays entry 1 once, not in the loop mode (%s, %u)", au.what, au.rings);
	alarm_key(KA_MENU_MINUS);
	run_ms(100);
	alarm_key(KA_MENU_MINUS);
	run_ms(100);
	alarm_key(KA_MENU_MINUS);
	run_ms(100);
	CHECK(mn.w.sound == 2 && !strcmp(au.what, "voice 2"), "menu: minus from 0 wraps to the count (%u)", mn.w.sound);
	alarm_key(KA_MENU_BACK);
	alarm_key(KA_MENU_BACK);
	alarm_key(KA_MENU_BACK);
	CHECK(!mn.open, "menu closed");

	/* the full 32: the highest sound plays entry 32 */
	set_list(32, 32);
	quiet_unit();
	set_alarm(0, 1, 7, 0, 0x7F, 32, 15);
	set_clock_s(day_s(0, 6, 59, 59));
	run_ms(2000);
	CHECK(!strcmp(au.what, "voice 32"), "32 sounds: sound 32 plays entry 32 (%s)", au.what);
	alarm_stop("test");

	/* commands: ALARM SOUNDS and the SET limit follow the list */
	set_list(0, 0);
	quiet_unit();
	set_clock_s(day_s(4, 8, 0, 0));
	m = log_mark();
	alarm_cmd("SOUNDS");
	CHECK(log_line(m, "@@SOUNDS", l, sizeof(l)) && !strcmp(l, "@@SOUNDS count=12 default=8 list=stock") &&
	      log_count(m, "@@SOUND n=") == 12, "SOUNDS, stock: %s and 12 lines", l);
	CHECK(log_since(m, "@@SOUND n=1 entry=34 bytes=134 name=stock 1\n") &&
	      log_since(m, "@@SOUND n=8 entry=39 bytes=139 name=stock 8\n") &&
	      log_since(m, "@@SOUND n=12 entry=42 bytes=142 name=stock 12\n") && !log_since(m, "@@ALARM"),
	      "SOUNDS, stock: one line per sound, nothing after");
	set_list(3, 2);
	m = log_mark();
	alarm_cmd("SOUNDS");
	CHECK(log_line(m, "@@SOUNDS", l, sizeof(l)) && !strcmp(l, "@@SOUNDS count=3 default=2 list=tbxs") &&
	      log_count(m, "@@SOUND n=") == 3 && log_since(m, "@@SOUND n=3 entry=3 bytes=103 name=tune 3\n"),
	      "SOUNDS, list: %s and 3 lines", l);
	m = log_mark();
	alarm_cmd("SET 1 06:45 31 3 20");
	CHECK(log_line(m, "@@ALARM", l, sizeof(l)) && !strcmp(l, "@@ALARM ok") && settings_get()->alarm[0].sound == 3,
	      "SET with sound 3 of 3: %s", l);
	m = log_mark();
	alarm_cmd("SET 1 06:50 31 4 20");
	CHECK(log_line(m, "@@ALARM", l, sizeof(l)) && !strcmp(l, "@@ALARM err args") &&
	      settings_get()->alarm[0].hour == 6 && settings_get()->alarm[0].min == 45,
	      "SET with sound 4 of 3: %s, nothing changed", l);
	set_list(32, 1);
	m = log_mark();
	alarm_cmd("SET 1 06:50 31 32 20");
	CHECK(log_line(m, "@@ALARM", l, sizeof(l)) && !strcmp(l, "@@ALARM ok") && settings_get()->alarm[0].sound == 32,
	      "SET with sound 32 of 32: %s", l);
	m = log_mark();
	alarm_cmd("SET 1 06:50 31 33 20");
	CHECK(log_line(m, "@@ALARM", l, sizeof(l)) && !strcmp(l, "@@ALARM err args"), "SET with sound 33: %s", l);
	set_list(0, 0);
	m = log_mark();
	alarm_cmd("SET 1 06:50 31 13 20");
	CHECK(log_line(m, "@@ALARM", l, sizeof(l)) && !strcmp(l, "@@ALARM err args"), "stock list: SET with sound 13: %s", l);
	m = log_mark();
	alarm_cmd("SOUNDS 1");
	CHECK(log_line(m, "@@ALARM", l, sizeof(l)) && !strcmp(l, "@@ALARM err args") && !log_since(m, "@@SOUND"),
	      "SOUNDS with an argument: %s", l);
	set_list(0, 0);
}

/* ---- host commands ------------------------------------------------------------------------- */

static void test_cmds(void)
{
	char l[160];
	uint32_t m;

	quiet_unit();
	set_clock_s(day_s(4, 8, 0, 0));		/* Friday 08:00 */
	m = log_mark();
	alarm_cmd("SET 1 06:45 31 8 20");
	CHECK(log_line(m, "@@ALARM", l, sizeof(l)) && !strcmp(l, "@@ALARM ok"), "SET: %s", l);
	alarm_cmd("SET 2 9:05 96 0 100");
	alarm_cmd("");
	CHECK(log_line(m, "@@ALARM n=1 ", l, sizeof(l)) &&
	      !strcmp(l, "@@ALARM n=1 on=1 time=06:45 days=31 sound=8 vol=20 snooze=9 times=0 set=1"), "list: %s", l);
	CHECK(log_line(m, "@@ALARM n=2", l, sizeof(l)) &&
	      !strcmp(l, "@@ALARM n=2 on=1 time=09:05 days=96 sound=0 vol=100 snooze=9 times=0 set=1"), "list: %s", l);
	CHECK(log_line(m, "@@ALARM n=3", l, sizeof(l)) &&
	      !strcmp(l, "@@ALARM n=3 on=0 time=07:00 days=31 sound=8 vol=39 snooze=9 times=0 set=0") &&
	      log_line(m, "@@ALARM n=10", l, sizeof(l)) &&
	      !strcmp(l, "@@ALARM n=10 on=0 time=07:00 days=31 sound=8 vol=39 snooze=9 times=0 set=0") &&
	      log_count(m, "@@ALARM n=") == 10, "list (plan 24): 10 lines, 3..10 free: %s", l);
	CHECK(log_line(m, "@@ALARM state", l, sizeof(l)) && !strcmp(l, "@@ALARM state=idle next=2 2026-11-21 09:05"),
	      "list: %s", l);
	m = log_mark();
	alarm_cmd("RING 1");
	alarm_cmd("");
	CHECK(log_line(m, "@@ALARM state", l, sizeof(l)) && !strncmp(l, "@@ALARM state=ringing 1 next=", 29) &&
	      !strcmp(l + strlen(l) - 10, " snoozed=0"), "list ringing: %s", l);
	alarm_key(KA_SNOOZE);
	alarm_cmd("");
	CHECK(log_line(m, "@@ALARM state", l, sizeof(l)) && !strncmp(l, "@@ALARM state=paused 1 until 08:09 next=", 40) &&
	      !strcmp(l + strlen(l) - 10, " snoozed=1"), "list paused: %s", l);
	/* plan 18 R4: SNOOZE as the clock key, only on a ringing alarm */
	m = log_mark();
	alarm_cmd("SNOOZE");
	CHECK(log_line(m, "@@ALARM", l, sizeof(l)) && !strcmp(l, "@@ALARM err notringing") && rg.state == R_PAUSE,
	      "SNOOZE during a pause: %s", l);
	alarm_cmd("RING 1");
	m = log_mark();
	run_ms(60000);
	alarm_cmd("SNOOZE");
	CHECK(log_line(m, "@@ALARM", l, sizeof(l)) && !strcmp(l, "@@ALARM ok") && rg.state == R_PAUSE &&
	      !rg.missed && log_since(m, "alarm: 1 snoozed: rings again in 9 min"), "SNOOZE ringing: %s", l);
	alarm_cmd("");
	CHECK(log_line(m, "@@ALARM state", l, sizeof(l)) && !strncmp(l, "@@ALARM state=paused 1 until 08:10 next=", 40),
	      "list snoozed: %s", l);
	m = log_mark();
	alarm_cmd("STOP");
	CHECK(log_line(m, "@@ALARM", l, sizeof(l)) && !strcmp(l, "@@ALARM ok") && rg.state == R_IDLE, "STOP: %s", l);
	m = log_mark();
	alarm_cmd("SNOOZE");
	CHECK(log_line(m, "@@ALARM", l, sizeof(l)) && !strcmp(l, "@@ALARM err notringing") && rg.state == R_IDLE,
	      "SNOOZE idle: %s", l);
	m = log_mark();
	alarm_cmd("STOP");
	CHECK(log_line(m, "@@ALARM", l, sizeof(l)) && !strcmp(l, "@@ALARM err idle"), "STOP idle: %s", l);
	m = log_mark();
	alarm_cmd("OFF 1");
	CHECK(log_line(m, "@@ALARM", l, sizeof(l)) && !strcmp(l, "@@ALARM ok") && !settings_get()->alarm[0].on &&
	      settings_get()->alarm[0].hour == 6, "OFF 1: %s (the rest kept)", l);
	clk_valid = 0;
	m = log_mark();
	alarm_cmd("");
	CHECK(log_line(m, "@@ALARM state", l, sizeof(l)) && !strcmp(l, "@@ALARM state=idle next=none"),
	      "no valid time: %s", l);
	{
		static const char *const bad[] = {
			"SET 11 06:45 31 8 20", "SET 0 06:45 31 8 20", "SET 1 24:00 31 8 20", "SET 1 06:60 31 8 20",
			"SET 1 0645 31 8 20", "SET 1 06:45 128 8 20", "SET 1 06:45 31 13 20", "SET 1 06:45 31 8 101",
			"SET 1 06:45 31 8", "SET 1 06:45 31 8 20 1", "SET 1 06:45 31 8 20 61 0", "SET 1 06:45 31 8 20 9 16",
			"SET 1 06:45 31 8 20 9 1 1", "SET 1 06:45 31 8 20 x 1", "OFF", "OFF 11", "RING 0", "RING 11",
			"RING", "STOP 1", "NOW", "SNOOZE 1", "SNOOZEX", "CLEAR", "CLEAR 0", "CLEAR 11", "CLEAR 1 2",
			"RTC 25:00", "RTC 07:00 1990",
		};
		uint32_t i, n = 0;

		for (i = 0; i < sizeof(bad) / sizeof(bad[0]); i++) {
			m = log_mark();
			alarm_cmd(bad[i]);
			n += log_line(m, "@@ALARM", l, sizeof(l)) && !strcmp(l, "@@ALARM err args");
		}
		CHECK(n == sizeof(bad) / sizeof(bad[0]), "bad arguments: @@ALARM err args (%u of %zu)", n,
		      sizeof(bad) / sizeof(bad[0]));
	}
	/* the RTC alarm registers (step 12.1 only) */
	m = log_mark();
	alarm_cmd("RTC 07:00");
	CHECK(log_line(m, "@@ALARM", l, sizeof(l)) && !strcmp(l, "@@ALARM err notime"), "RTC without a valid time: %s", l);
	set_clock_s(secs(2026, 11, 14, 22, 0, 0));
	m = log_mark();
	alarm_cmd("RTC 07:00");
	CHECK(log_line(m, "@@ALARM", l, sizeof(l)) &&
	      !strcmp(l, "@@ALARM rtc ok regs=2000,21e7,21ab on=1 at=2026-11-15 07:00") && ana[3] == 0x2000 &&
	      ana[4] == 0x21E7 && ana[5] == 0x21AB, "RTC 07:00 at 22:00: tomorrow, year minus 2000: %s", l);
	m = log_mark();
	alarm_cmd("RTC 23:15 1980");
	CHECK(log_line(m, "@@ALARM", l, sizeof(l)) && ana[5] == (0x2000U | 46U << 4 | 11U) && ana[4] == (0x2000U | 14U << 5 | 23U),
	      "RTC 23:15 1980: today, the year as the stock writes it (%s)", l);
	m = log_mark();
	alarm_cmd("RTC OFF");
	CHECK(log_line(m, "@@ALARM", l, sizeof(l)) && !strncmp(l, "@@ALARM rtc ok regs=0000,0000,0000 on=0", 39) &&
	      !ana[3] && !ana[4] && !ana[5], "RTC OFF: %s", l);
	m = log_mark();
	ana[3] = 0x2041;
	alarm_cmd("RTC");
	CHECK(log_line(m, "@@ALARM", l, sizeof(l)) && !strncmp(l, "@@ALARM rtc ok regs=2041,0000,0000 on=1", 39),
	      "RTC: read only: %s", l);
}

/* ---- plan 21: the holiday ---------------------------------------------------------------- */

/* the holiday from the day of the time f to the day of t (seconds since 2000), for the alarms of mask */
static void set_holiday(uint32_t f, uint32_t t, uint32_t mask)
{
	struct settings s = *settings_get();

	s.holiday_from = (uint16_t)(f ? f / DAY_S : 0);
	s.holiday_to = (uint16_t)(t ? t / DAY_S : 0);
	s.holiday_mask = (uint16_t)mask;
	settings_update(&s, 0);
}

/* at 06:59:55 of the day of d (seconds): does alarm 1 (07:00) ring by 07:00:05? stops it */
static uint32_t rings_on(uint32_t d)
{
	uint32_t n;

	set_clock_s(d / DAY_S * DAY_S + 7U * 3600U - 5U);
	run_ms(10000);
	n = ringing_n();
	if (n)
		alarm_stop("test");
	run_ms(300);
	return n;
}

static void test_holiday(void)
{
	char l[200];
	uint32_t m, seq, i;
	struct settings st;
	struct caltime t;
	uint32_t u, d0 = day_s(4, 0, 0, 0);	/* Friday 2026-11-20 */

	/* pure */
	settings_default(&st);
	CHECK(!holiday_hits(&st, 0, 9000) && !holiday_over(&st, 9000), "pure: no holiday: nothing hit, never over");
	st.holiday_from = 9000;
	st.holiday_to = 9002;
	CHECK(!holiday_hits(&st, 0, 8999) && holiday_hits(&st, 0, 9000) && holiday_hits(&st, 0, 9001) &&
	      holiday_hits(&st, 0, 9002) && !holiday_hits(&st, 0, 9003) && holiday_hits(&st, 1, 9001),
	      "pure: both ends included, mask 3 hits both alarms");
	CHECK(!holiday_over(&st, 9002) && holiday_over(&st, 9003), "pure: over from the day after to");
	st.holiday_mask = 1;
	CHECK(holiday_hits(&st, 0, 9001) && !holiday_hits(&st, 1, 9001), "pure: mask 1: alarm 1 only");
	st.holiday_mask = 2;
	CHECK(!holiday_hits(&st, 0, 9001) && holiday_hits(&st, 1, 9001), "pure: mask 2: alarm 2 only");
	cal_from_seconds(secs(2026, 11, 20, 12, 0, 0), &t);
	CHECK(holiday_day(&t) == secs(2026, 11, 20, 0, 0, 0) / DAY_S, "pure: the day number");

	/* a period over a weekend (Saturday and Sunday), every day alarm at 07:00 */
	quiet_unit();
	set_alarm(0, 1, 7, 0, 0x7F, 0, 15);
	set_holiday(day_s(5, 0, 0, 0), day_s(6, 0, 0, 0), 3);
	CHECK(rings_on(day_s(4, 0, 0, 0)) == 1, "weekend: Friday before the period: rings");
	CHECK(rings_on(day_s(5, 0, 0, 0)) == 0, "weekend: Saturday (first day): no ring");
	CHECK(settings_get()->alarm[0].on && settings_get()->holiday_from, "weekend: the alarm stays on");
	CHECK(rings_on(day_s(6, 0, 0, 0)) == 0, "weekend: Sunday (last day, included): no ring");
	m = log_mark();
	CHECK(rings_on(day_s(7, 0, 0, 0)) == 1, "weekend: Monday, the day after: rings again");
	CHECK(!settings_get()->holiday_from && !settings_get()->holiday_to && settings_get()->holiday_mask == HOLIDAY_ALL &&
	      log_count(m, "alarm: the holiday is over") == 1, "weekend: the period cleared itself, once");

	/* month and year ends, a leap day */
	quiet_unit();
	set_alarm(0, 1, 7, 0, 0x7F, 0, 15);
	set_holiday(secs(2026, 11, 29, 0, 0, 0), secs(2026, 12, 2, 0, 0, 0), 3);
	CHECK(rings_on(secs(2026, 11, 28, 0, 0, 0)) == 1 && rings_on(secs(2026, 11, 29, 0, 0, 0)) == 0 &&
	      rings_on(secs(2026, 11, 30, 0, 0, 0)) == 0 && rings_on(secs(2026, 12, 1, 0, 0, 0)) == 0 &&
	      rings_on(secs(2026, 12, 2, 0, 0, 0)) == 0 && rings_on(secs(2026, 12, 3, 0, 0, 0)) == 1,
	      "month end: 29 Nov to 2 Dec: 28 Nov rings, the four days do not, 3 Dec rings");
	quiet_unit();
	set_alarm(0, 1, 7, 0, 0x7F, 0, 15);
	set_holiday(secs(2026, 12, 30, 0, 0, 0), secs(2027, 1, 2, 0, 0, 0), 3);
	CHECK(rings_on(secs(2026, 12, 29, 0, 0, 0)) == 1 && rings_on(secs(2026, 12, 30, 0, 0, 0)) == 0 &&
	      rings_on(secs(2026, 12, 31, 0, 0, 0)) == 0 && rings_on(secs(2027, 1, 1, 0, 0, 0)) == 0 &&
	      rings_on(secs(2027, 1, 2, 0, 0, 0)) == 0 && rings_on(secs(2027, 1, 3, 0, 0, 0)) == 1,
	      "year end: 30 Dec to 2 Jan: the days between do not ring, 3 Jan rings");
	quiet_unit();
	set_alarm(0, 1, 7, 0, 0x7F, 0, 15);
	set_holiday(secs(2028, 2, 28, 0, 0, 0), secs(2028, 3, 1, 0, 0, 0), 3);
	CHECK(rings_on(secs(2028, 2, 27, 0, 0, 0)) == 1 && rings_on(secs(2028, 2, 29, 0, 0, 0)) == 0 &&
	      rings_on(secs(2028, 3, 1, 0, 0, 0)) == 0 && rings_on(secs(2028, 3, 2, 0, 0, 0)) == 1,
	      "leap year: the 29 Feb inside the period does not ring, 2 Mar rings");

	/* the mask: alarm 1 (07:00) and alarm 2 (07:00 too, rung as the lowest when both) */
	for (u = 1; u <= 3; u++) {
		uint32_t r1, r2;

		quiet_unit();
		set_alarm(0, 1, 7, 0, 0x7F, 0, 15);
		set_holiday(d0, d0, u);
		r1 = rings_on(d0) != 0;
		quiet_unit();
		set_alarm(1, 1, 7, 0, 0x7F, 0, 15);
		set_holiday(d0, d0, u);
		r2 = rings_on(d0) != 0;
		CHECK(r1 == !(u & 1) && r2 == !(u & 2), "mask %u: alarm 1 rings %u, alarm 2 rings %u", u, r1, r2);
	}

	/* a once alarm stays on in the period and rings the day after, then turns itself off */
	quiet_unit();
	set_alarm(0, 1, 7, 0, 0, 0, 15);
	set_holiday(day_s(5, 0, 0, 0), day_s(5, 0, 0, 0), 3);
	CHECK(rings_on(day_s(5, 0, 0, 0)) == 0 && settings_get()->alarm[0].on, "once: in the period: no ring, still on");
	CHECK(rings_on(day_s(6, 0, 0, 0)) == 1 && !settings_get()->alarm[0].on, "once: the day after: rings, then off");

	/* a ring snoozed before the period goes on into it; the next day's ring in it does not come */
	quiet_unit();
	set_alarm(0, 1, 23, 58, 0x7F, 0, 15);
	set_holiday(day_s(4, 0, 0, 0), day_s(4, 0, 0, 0), 3);		/* Friday */
	set_clock_s(day_s(3, 23, 57, 55));
	run_ms(10000);
	CHECK(ringing_n() == 1, "snoozed: Thursday 23:58 rings");
	alarm_key(KA_SNOOZE);
	CHECK(rg.state == R_PAUSE, "snoozed: paused for 9 minutes");
	run_ms(9U * 60000U + 1000U);			/* Friday 00:07: in the period */
	CHECK(clock_s() >= day_s(4, 0, 0, 0) && ringing_n() == 1,
	      "snoozed: the pause ended in the period: rings again (not affected)");
	alarm_stop("test");
	set_clock_s(day_s(4, 23, 57, 55));
	run_ms(10000);
	CHECK(ringing_n() == 0, "snoozed: Friday 23:58, still in the period: no ring");
	/* an unanswered ring pauses and rings again across midnight into the period */
	quiet_unit();
	set_alarm(0, 1, 23, 58, 0x7F, 0, 15);
	set_holiday(day_s(4, 0, 0, 0), day_s(4, 0, 0, 0), 3);
	set_clock_s(day_s(3, 23, 57, 55));
	run_ms(10000);
	run_ms(ALARM_RING_MS + 1000);			/* not answered: pauses 5 min, then rings at 00:05 or so */
	CHECK(rg.state == R_PAUSE, "pause: unanswered, pausing");
	run_ms(5U * 60000U);
	CHECK(clock_s() >= day_s(4, 0, 0, 0) && ringing_n() == 1, "pause: the pause ended in the period: rings again");
	alarm_stop("test");

	/* the period ends and clears itself once, saved with the alarms (not waiting for the 30 s rule) */
	quiet_unit();
	run_ms(40000);
	set_holiday(day_s(4, 0, 0, 0), day_s(5, 0, 0, 0), 2);
	run_ms(1100);
	set_clock_s(day_s(5, 23, 59, 50));
	run_ms(1000);
	CHECK(settings_get()->holiday_from, "clears: the last day: still set");
	seq = store.seq;
	m = log_mark();
	run_ms(12000);					/* Sunday */
	CHECK(!settings_get()->holiday_from && !settings_get()->holiday_to && settings_get()->holiday_mask == HOLIDAY_ALL &&
	      log_count(m, "alarm: the holiday is over") == 1, "clears: the day after: cleared once, mask back to all");
	run_ms(3000);
	CHECK(store.seq > seq && !sched.dirty && log_count(m, "alarm: the holiday is over") == 1,
	      "clears: saved within seconds, no second clearing");

	/* no valid time: the period neither applies nor clears */
	quiet_unit();
	set_alarm(0, 1, 7, 0, 0x7F, 0, 15);
	set_holiday(day_s(0, 0, 0, 0), day_s(0, 0, 0, 0), 3);
	clk_valid = 0;
	run_ms(3000);
	CHECK(settings_get()->holiday_from && alarm_armed() && !ringing_n(),
	      "no time: the holiday stays set, the alarm counts as armed");
	m = log_mark();
	alarm_cmd("");
	CHECK(log_line(m, "@@ALARM n=1 ", l, sizeof(l)) && !strstr(l, "holiday=") &&
	      log_line(m, "@@ALARM state", l, sizeof(l)) && !strcmp(l, "@@ALARM state=idle next=none"),
	      "no time: no holiday= field: %s", l);

	/* the alarm lines and the dot while the period covers today */
	quiet_unit();
	set_alarm(0, 1, 7, 0, 0x7F, 0, 15);
	set_alarm(1, 1, 9, 30, 0x7F, 0, 15);
	set_holiday(day_s(5, 0, 0, 0), day_s(6, 0, 0, 0), 1);		/* Saturday and Sunday, alarm 1 only */
	set_clock_s(day_s(5, 12, 0, 0));
	m = log_mark();
	alarm_cmd("");
	CHECK(log_line(m, "@@ALARM n=1 ", l, sizeof(l)) &&
	      !strcmp(l, "@@ALARM n=1 on=1 time=07:00 days=127 sound=0 vol=15 snooze=9 times=0 set=1 holiday=2026-11-22"),
	      "list: alarm 1 paused: %s", l);
	CHECK(log_line(m, "@@ALARM n=2", l, sizeof(l)) &&
	      !strcmp(l, "@@ALARM n=2 on=1 time=09:30 days=127 sound=0 vol=15 snooze=9 times=0 set=1"),
	      "list: alarm 2 not paused: %s", l);
	CHECK(log_line(m, "@@ALARM state", l, sizeof(l)) &&
	      !strcmp(l, "@@ALARM state=idle next=2 2026-11-22 09:30 holiday=2026-11-22"),
	      "list: the state line: alarm 2 is next, holiday= the last day: %s", l);
	CHECK(alarm_armed(), "dot: alarm 2 is on and not paused: shown");
	set_holiday(day_s(5, 0, 0, 0), day_s(6, 0, 0, 0), 3);
	m = log_mark();
	alarm_cmd("");
	CHECK(log_line(m, "@@ALARM state", l, sizeof(l)) &&
	      !strcmp(l, "@@ALARM state=idle next=1 2026-11-23 07:00 holiday=2026-11-22"),
	      "list: both paused: the next alarm is after the period: %s", l);
	CHECK(!alarm_armed(), "dot: both alarms paused by the holiday: not shown");
	set_clock_s(day_s(7, 12, 0, 0));
	run_ms(1000);
	CHECK(alarm_armed(), "dot: after the period: shown again");
	/* a period longer than the 8 day search of the next alarm */
	quiet_unit();
	set_alarm(0, 1, 7, 0, 0x7F, 0, 15);
	set_holiday(secs(2026, 11, 20, 0, 0, 0), secs(2027, 1, 20, 0, 0, 0), 3);
	set_clock_s(secs(2026, 11, 20, 12, 0, 0));
	m = log_mark();
	alarm_cmd("");
	CHECK(log_line(m, "@@ALARM state", l, sizeof(l)) &&
	      !strcmp(l, "@@ALARM state=idle next=1 2027-01-21 07:00 holiday=2027-01-20"),
	      "list: a two month period: the next alarm is the day after it: %s", l);
	/* turned off by a loaded record: the ring or pause ends */
	quiet_unit();
	set_alarm(0, 1, 7, 0, 0x7F, 0, 15);
	alarm_cmd("RING 1");
	CHECK(ringing_n() == 1, "load: a ring");
	{
		struct settings n = *settings_get();

		n.alarm[0].on = 0;
		settings_update(&n, 0);
		alarm_settings_changed();
	}
	CHECK(rg.state == R_IDLE, "load: alarm 1 off in the loaded record: its ring ends");

	/* the commands */
	quiet_unit();
	set_holiday(0, 0, 3);
	set_clock_s(day_s(4, 8, 0, 0));		/* Friday 2026-11-20 */
	m = log_mark();
	alarm_cmd("HOLIDAY");
	CHECK(log_line(m, "@@HOLIDAY", l, sizeof(l)) && !strcmp(l, "@@HOLIDAY off"), "HOLIDAY alone, none set: %s", l);
	m = log_mark();
	alarm_cmd("HOLIDAY 2026-12-24 2027-01-03");
	CHECK(log_line(m, "@@HOLIDAY", l, sizeof(l)) &&
	      !strcmp(l, "@@HOLIDAY from=2026-12-24 to=2027-01-03 alarms=1,2,3,4,5,6,7,8,9,10") &&
	      settings_get()->holiday_from == secs(2026, 12, 24, 0, 0, 0) / DAY_S &&
	      settings_get()->holiday_to == secs(2027, 1, 3, 0, 0, 0) / DAY_S && settings_get()->holiday_mask == HOLIDAY_ALL,
	      "HOLIDAY two dates: every alarm: %s", l);
	m = log_mark();
	alarm_cmd("HOLIDAY 2026-12-24 2026-12-24 2");
	CHECK(log_line(m, "@@HOLIDAY", l, sizeof(l)) && !strcmp(l, "@@HOLIDAY from=2026-12-24 to=2026-12-24 alarms=2") &&
	      settings_get()->holiday_mask == 2, "HOLIDAY one day, alarm 2: %s", l);
	m = log_mark();
	alarm_cmd("HOLIDAY 2026-11-20 2026-11-21 1");
	CHECK(log_line(m, "@@HOLIDAY", l, sizeof(l)) && !strcmp(l, "@@HOLIDAY from=2026-11-20 to=2026-11-21 alarms=1") &&
	      settings_get()->holiday_mask == 1, "HOLIDAY from today, alarm 1: %s", l);
	m = log_mark();
	alarm_cmd("HOLIDAY 2026-11-10 2026-11-20 12");
	CHECK(log_line(m, "@@HOLIDAY", l, sizeof(l)) && !strcmp(l, "@@HOLIDAY from=2026-11-10 to=2026-11-20 alarms=1,2") &&
	      settings_get()->holiday_mask == 3, "HOLIDAY started before, ends today (not over), the old word 12: alarms "
	      "1 and 2: %s", l);
	m = log_mark();
	alarm_cmd("HOLIDAY");
	CHECK(log_line(m, "@@HOLIDAY", l, sizeof(l)) && !strcmp(l, "@@HOLIDAY from=2026-11-10 to=2026-11-20 alarms=1,2"),
	      "HOLIDAY alone: shows it: %s", l);
	m = log_mark();
	alarm_cmd("HOLIDAY OFF");
	CHECK(log_line(m, "@@HOLIDAY", l, sizeof(l)) && !strcmp(l, "@@HOLIDAY off") && !settings_get()->holiday_from &&
	      !settings_get()->holiday_to && settings_get()->holiday_mask == HOLIDAY_ALL, "HOLIDAY OFF: %s", l);
	{
		static const struct { const char *cmd, *err; } bad[] = {
			{ "HOLIDAY 2026-12-24", "@@ALARM err args" }, { "HOLIDAY 2026-12-24 2027-01-03 11", "@@ALARM err args" },
			{ "HOLIDAY 2026-12-24 2027-01-03 12 1", "@@ALARM err args" }, { "HOLIDAY 2026-12-24 2027-01-03 0", "@@ALARM err args" },
			{ "HOLIDAY 2026-12-24 2027-01-03 1,", "@@ALARM err args" }, { "HOLIDAY 2026-12-24 2027-01-03 ,1", "@@ALARM err args" },
			{ "HOLIDAY 2026-12-24 2027-01-03 1,,2", "@@ALARM err args" }, { "HOLIDAY 2026-12-24 2027-01-03 1, 2", "@@ALARM err args" },
			{ "HOLIDAY 2026-12-24 2027-01-03 100", "@@ALARM err args" }, { "HOLIDAY 2026-12-24 2027-01-03 3,12", "@@ALARM err args" },
			{ "HOLIDAY 2026-12-24 2027-01-03 al", "@@ALARM err args" }, { "HOLIDAY 2026-12-24 2027-01-03 all 1", "@@ALARM err args" },
			{ "HOLIDAY 2026-12-24 2027-1-3", "@@ALARM err args" }, { "HOLIDAY 2026/12/24 2027-01-03", "@@ALARM err args" },
			{ "HOLIDAY 20261224 20270103", "@@ALARM err args" }, { "HOLIDAY ON", "@@ALARM err args" },
			{ "HOLIDAY OFF 1", "@@ALARM err args" }, { "HOLIDAY 2026-02-30 2026-03-05", "@@ALARM err date" },
			{ "HOLIDAY 2026-13-01 2026-13-02", "@@ALARM err date" }, { "HOLIDAY 2026-12-00 2026-12-02", "@@ALARM err date" },
			{ "HOLIDAY 1999-12-30 2026-12-02", "@@ALARM err date" }, { "HOLIDAY 2000-01-01 2026-12-02", "@@ALARM err date" },
			{ "HOLIDAY 2026-12-24 2128-01-01", "@@ALARM err date" }, { "HOLIDAY 2026-12-24 2026-02-29", "@@ALARM err date" },
			{ "HOLIDAY 2027-01-03 2026-12-24", "@@ALARM err order" }, { "HOLIDAY 2026-11-01 2026-11-19", "@@ALARM err past" },
		};

		for (i = 0; i < sizeof(bad) / sizeof(bad[0]); i++) {
			m = log_mark();
			alarm_cmd(bad[i].cmd);
			CHECK(log_line(m, "@@", l, sizeof(l)) && !strcmp(l, bad[i].err) && !settings_get()->holiday_from,
			      "bad: %s -> %s (%s), nothing set", bad[i].cmd, bad[i].err, l);
		}
	}
	/* a leap day is a date in a leap year only */
	m = log_mark();
	alarm_cmd("HOLIDAY 2028-02-29 2028-03-01");
	CHECK(log_line(m, "@@HOLIDAY", l, sizeof(l)) && !strcmp(l, "@@HOLIDAY from=2028-02-29 to=2028-03-01 alarms=1,2,3,4,5,6,7,8,9,10"),
	      "a leap day in a leap year: %s", l);
	alarm_cmd("HOLIDAY OFF");
	/* no valid time: a period in the past cannot be told, accepted */
	clk_valid = 0;
	m = log_mark();
	alarm_cmd("HOLIDAY 2026-01-01 2026-01-05");
	CHECK(log_line(m, "@@HOLIDAY", l, sizeof(l)) && !strcmp(l, "@@HOLIDAY from=2026-01-01 to=2026-01-05 alarms=1,2,3,4,5,6,7,8,9,10"),
	      "no valid time: a past period is accepted: %s", l);
	alarm_cmd("HOLIDAY OFF");
	/* saved at once with the alarms */
	set_clock_s(day_s(4, 8, 0, 0));
	run_ms(40000);
	seq = store.seq;
	alarm_cmd("HOLIDAY 2026-12-24 2027-01-03");
	run_ms(1100);
	CHECK(store.seq > seq && !sched.dirty, "the holiday is saved within a second (as the alarms)");
	boot();
	CHECK(settings_get()->holiday_from == secs(2026, 12, 24, 0, 0, 0) / DAY_S && settings_get()->holiday_mask == HOLIDAY_ALL,
	      "the holiday survives a reboot");
	alarm_cmd("HOLIDAY OFF");
	run_ms(2000);
}

/* ---- review fixes (2026-11-14) ------------------------------------------------------- */

/* 1: a once alarm that rang stays off over a reset right after it (flush), and is saved within
 * a second once the sound is over, whatever the 30 s gap */
static void test_review_save(void)
{
	uint32_t seq;

	quiet_unit();
	run_ms(40000);
	set_alarm(0, 1, 6, 30, 0, 8, 15);
	run_ms(1100);
	seq = store.seq;
	CHECK(!settings_decode_stored_off(0) && !sched.dirty, "save: the once alarm stored on at once");
	set_clock_s(day_s(2, 6, 29, 59));
	run_ms(1500);
	CHECK(ringing_n() == 1 && !settings_get()->alarm[0].on && sched.dirty && store.seq == seq,
	      "save: it rings, off in RAM, not saved while its tune plays");
	alarm_key(KA_ALARM_STOP);
	settings_flush();		/* the charge page's power key: flush, then the reset */
	boot();
	CHECK(!settings_get()->alarm[0].on, "save: stopped and reset at once: off after the reboot");
	/* without a flush: saved within a second of the stop, 10 s after the last save */
	quiet_unit();
	run_ms(40000);
	set_alarm(0, 1, 6, 30, 0, 0, 15);
	run_ms(1100);
	set_clock_s(day_s(3, 6, 29, 59));
	run_ms(1500);
	alarm_key(KA_ALARM_STOP);
	run_ms(1100);
	CHECK(settings_decode_stored_off(0) && !sched.dirty, "save: off in flash within a second of the stop");
	boot();
	CHECK(!settings_get()->alarm[0].on, "save: off after a reboot 1 s later");
	/* a flush saves an alarm change whatever the gap, other changes keep the gap */
	quiet_unit();
	run_ms(40000);
	set_alarm(1, 1, 8, 0, 0x7F, 0, 15);
	run_ms(500);			/* inside the timer second: not yet */
	seq = store.seq;
	settings_flush();
	CHECK(store.seq >= seq && !sched.dirty && settings_decode_stored_off(1) == 0,
	      "save: power off flush saves an alarm change 0.5 s after the last save");
}

/* 2: turning an alarm off ends its ring or pause; the key map during a pause is host_drv's */
static void test_review_off(void)
{
	quiet_unit();
	set_alarm(0, 1, 7, 0, 0x7F, 8, 15);
	set_clock_s(day_s(0, 6, 59, 59));
	run_ms(1500);
	alarm_cmd("OFF 1");
	CHECK(rg.state == R_IDLE && !audio_busy(), "off: ALARM OFF during the ring ends it");
	quiet_unit();
	radio.on = 1;
	set_alarm(0, 1, 7, 0, 0x7F, 8, 15);
	set_clock_s(day_s(0, 6, 59, 59));
	run_ms(1500);
	alarm_key(KA_SNOOZE);
	alarm_key(KA_MENU);
	alarm_key(KA_MENU_OK);		/* alarm 1, field on */
	alarm_key(KA_MENU_PLUS);	/* off */
	alarm_key(KA_MENU_OK);
	run_ms(2500);			/* the radio starts once audio is idle */
	CHECK(rg.state == R_IDLE && radio.on && !settings_get()->alarm[0].on,
	      "off: turned off in the menu during the snooze: the pause is over, the radio on");
	run_ms(10 * 60000);
	CHECK(!ringing_n(), "off: and it does not ring again");
	alarm_off("test");
	/* alarm 2 turned off does not end alarm 1's ring */
	set_alarm(0, 1, 7, 0, 0x7F, 0, 15);
	alarm_cmd("RING 1");
	alarm_cmd("OFF 2");
	CHECK(ringing_n() == 1, "off: another alarm turned off: the ring goes on");
	/* a host SET while the menu is open closes it */
	alarm_off("test");
	alarm_key(KA_MENU);
	alarm_cmd("SET 2 08:00 127 0 20");
	CHECK(!mn.open, "a host ALARM SET closes the menu");
	/* the dot blinks during a pause (clock.c reads alarm_paused) */
	alarm_cmd("RING 2");
	alarm_key(KA_SNOOZE);
	CHECK(alarm_paused() && !alarm_ringing(), "alarm_paused during a snooze");
	alarm_off("test");
	CHECK(!alarm_paused(), "not paused after it");
}

/* 3: alarm 1 at 07:00 snoozed, alarm 2 at 07:05: alarm 1's pause goes on after alarm 2 */
static void test_review_held(void)
{
	uint32_t m;
	uint32_t c;

	for (c = 0; c < 3; c++) {
		quiet_unit();
		set_alarm(0, 1, 7, 0, 0x7F, 0, 15);
		set_alarm(1, 1, 7, 5, 0x7F, 0, 15);
		set_clock_s(day_s(0, 6, 59, 59));
		run_ms(2000);
		alarm_key(KA_SNOOZE);		/* alarm 1 again at 07:09 */
		run_ms(5 * 60000);
		m = log_mark();
		CHECK(ringing_n() == 2 && held.on && held.n == 0 &&
		      log_since(0, "alarm: 2 due during the pause of 1: that pause goes on after it"),
		      "held %u: 07:05 alarm 2 rings, alarm 1's pause kept", c);
		if (c == 0) {
			run_ms(60000);
			alarm_key(KA_ALARM_STOP);		/* 07:06 */
			CHECK(rg.state == R_PAUSE && rg.n == 0 && log_since(m, "alarm: 1: its pause goes on"),
			      "held: alarm 2 stopped at 07:06: alarm 1 paused again");
			run_ms(2 * 60000 + 30000);		/* 07:08:30 */
			CHECK(!ringing_n(), "held: quiet until 07:09");
			run_ms(35000);
			CHECK(ringing_n() == 1 && clock_s() >= day_s(0, 7, 9, 0) && clock_s() <= day_s(0, 7, 9, 10),
			      "held: alarm 1 rings at 07:09 as its snooze said");
		} else if (c == 1) {
			run_ms(60000);
			alarm_key(KA_SNOOZE);			/* alarm 2 until 07:15 */
			run_ms(3 * 60000 + 5000);		/* 07:06 -> 07:09:06 */
			CHECK(ringing_n() == 1, "held: both paused: alarm 1 (07:09) rings first");
			alarm_key(KA_ALARM_STOP);
			CHECK(rg.state == R_PAUSE && rg.n == 1, "held: alarm 1 stopped: alarm 2's pause goes on");
			run_ms(6 * 60000);
			CHECK(ringing_n() == 2, "held: alarm 2 rings at 07:15");
			alarm_key(KA_ALARM_STOP);
			CHECK(rg.state == R_IDLE && !held.on, "held: all over");
		} else {
			run_ms(4 * 60000);			/* 07:09:01: alarm 2 still rings */
			CHECK(ringing_n() == 2, "held: alarm 2 rings on past alarm 1's 07:09");
			run_ms(60000 + 500);			/* 07:10: alarm 2 unanswered, pauses */
			CHECK(ringing_n() == 1 && held.on && held.n == 1,
			      "held: alarm 2 unanswered at 07:10: alarm 1 (due since 07:09) rings at once, "
			      "alarm 2's pause kept");
			alarm_key(KA_ALARM_STOP);
			CHECK(rg.state == R_PAUSE && rg.n == 1, "held: then alarm 2's pause goes on");
		}
	}
	/* the update link and a power off drop the kept pause */
	quiet_unit();
	set_alarm(0, 1, 7, 0, 0x7F, 0, 15);
	set_alarm(1, 1, 7, 5, 0x7F, 0, 15);
	set_clock_s(day_s(0, 6, 59, 59));
	run_ms(2000);
	alarm_key(KA_SNOOZE);
	run_ms(5 * 60000);
	alarm_off("power off");
	run_ms(10 * 60000);
	CHECK(rg.state == R_IDLE && !held.on, "held: a power off ends both");
	/* list: a pause that just ended shows the current minute, not a time far away */
	quiet_unit();
	set_clock_s(day_s(0, 7, 3, 0));
	alarm_cmd("RING 1");
	alarm_key(KA_SNOOZE);
	rg.until = uptime_ms() - 100;
	m = log_mark();
	alarm_cmd("");
	CHECK(log_since(m, "@@ALARM state=paused 1 until 07:03 "), "list: a pause just over shows now (07:03)");
	alarm_off("test");
}

#if BT
/* 5: an update link is up: the tune would stop the radio: the beep, the radio stays */
static void test_review_upd(void)
{
	uint32_t m;

	quiet_unit();
	radio.on = 1;
	radio.links = 1;
	upd_link = 1;
	set_alarm(0, 1, 7, 0, 0x7F, 8, 15);
	set_clock_s(day_s(0, 6, 59, 59));
	m = log_mark();
	run_ms(3000);
	CHECK(ringing_n() == 1 && radio.on && !radio.pauses && !au.voices && !au.voice_refused && au.beeps >= 2 &&
	      log_since(m, "an update link is up: the beep, the radio stays on"),
	      "update link up: the alarm rings with the beep, the radio is not stopped");
	alarm_key(KA_SNOOZE);
	upd_link = 0;
	run_ms(9 * 60000 + 500);
	CHECK(ringing_n() == 1 && !radio.pauses && radio.on && au.voices == 1,
	      "the link gone: the next ring plays the tune (plan 18: with the radio on)");
	alarm_off("test");
}
#endif

/* ---- plan 24: 10 alarms, the snooze per alarm ------------------------------------------- */

/* alarm 1 rings now (07:00 every day, from 06:59:59 on a Monday) */
static void ring_alarm1(void)
{
	set_alarm(0, 1, 7, 0, 0x7F, 0, 15);
	set_clock_s(day_s(0, 6, 59, 59));
	run_ms(2000);
}

/* the last "@@ALARM ..." reply line from at into l */
static int alarm_reply(uint32_t at, char *l, size_t n)
{
	return log_line(at, "@@ALARM ", l, n);
}

static void test_more_alarms(void)
{
	static const uint32_t walk[] = { KA_MENU };
	uint8_t pix[256], pal[4][3], ref[256];
	char l[400], want[400];
	uint32_t m, i, n, ok, t0;
	struct alarm_rec a;
	struct settings s;

	/* alarm 10 rings at its time; the next alarm and the list name it */
	quiet_unit();
	set_alarm(9, 1, 7, 0, 0x7F, 0, 15);
	set_clock_s(day_s(0, 6, 0, 0));
	m = log_mark();
	alarm_cmd("");
	CHECK(log_line(m, "@@ALARM state", l, sizeof(l)) && !strcmp(l, "@@ALARM state=idle next=10 2026-11-16 07:00"),
	      "alarm 10: the next alarm: %s", l);
	set_clock_s(day_s(0, 6, 59, 59));
	m = log_mark();
	run_ms(2000);
	CHECK(ringing_n() == 10 && log_since(m, "alarm: 10 rings (its time)") && alarm_armed(), "alarm 10 rings at 07:00");
	m = log_mark();
	alarm_cmd("");
	CHECK(log_line(m, "@@ALARM state", l, sizeof(l)) && !strncmp(l, "@@ALARM state=ringing 10 next=10 ", 33) &&
	      strstr(l, " snoozed=0"), "alarm 10 ringing: %s", l);
	alarm_stop("test");
	/* three alarms at the same minute: one ring (the lowest), a once one among them off */
	quiet_unit();
	set_alarm(2, 1, 7, 0, 0x7F, 0, 15);
	set_alarm(4, 1, 7, 0, 0x7F, 0, 15);
	set_alarm(9, 1, 7, 0, 0, 0, 15);
	set_clock_s(day_s(0, 6, 59, 58));
	m = log_mark();
	run_ms(5000);
	CHECK(ringing_n() == 3 && log_count(m, "rings (") == 1 && !settings_get()->alarm[9].on &&
	      settings_get()->alarm[4].on, "alarms 3, 5 and 10 at 07:00: one ring (alarm 3), the once alarm 10 off");
	alarm_stop("test");
	run_ms(30000);
	CHECK(!ringing_n() && log_count(m, "rings (") == 1, "three alarms: no other ring after the stop");

	/* the key menu walks AL1 .. AL10, CLK and round again; AL10's label fits */
	quiet_unit();
	keys(walk, 1);
	for (i = ok = 0; i < ALARMS; i++) {
		snprintf(want, sizeof(want), "AL%u", i + 1);
		alarm_draw(pix, pal, 0);
		memset(ref, 0, sizeof(ref));
		centred(ref, 1, want, C_WHITE);
		ok += mn.item == i && !memcmp(pix, ref, 7 * 16);
		alarm_key(KA_MENU_PLUS);
	}
	CHECK(ok == ALARMS && mn.item == ALARMS, "menu: plus walks AL1 .. AL10 (labels drawn), then CLK");
	alarm_key(KA_MENU_PLUS);
	CHECK(mn.item == 0, "menu: plus after CLK: AL1");
	alarm_key(KA_MENU_MINUS);
	alarm_key(KA_MENU_MINUS);
	CHECK(mn.item == ALARMS - 1, "menu: minus from AL1: CLK, then AL10");
	alarm_draw(pix, pal, 0);
	for (i = n = 0; i < 16; i++)
		n += pix[2 * 16 + i] != 0;
	CHECK(pix[2 * 16 + 0] && pix[2 * 16 + 14] && n > 6, "menu: AL10 is 15 pixels wide, from x 0 to 14");
	alarm_off("test");
	/* a free alarm edited on the device: in use, with the default snooze; looked at only: still free */
	quiet_unit();
	run_ms(40000);
	s = *settings_get();
	s.alarm[4].snooze = 0;			/* free, its snooze off (a record could hold that) */
	settings_update(&s, 0);
	m = log_mark();
	alarm_key(KA_MENU);
	for (i = 0; i < 4; i++)
		alarm_key(KA_MENU_PLUS);
	alarm_key(KA_MENU_OK);			/* AL5 */
	alarm_key(KA_MENU_PLUS);		/* on */
	alarm_key(KA_MENU_OK);
	a = settings_get()->alarm[4];
	CHECK(a.on && alarm_used(&a) && a.snooze == ALARM_SNOOZE_DEFAULT && !alarm_times(&a) &&
	      log_since(m, "settings: alarms 1 off 07:00") && log_since(m, "5 on 07:00 days 31 sound 8 vol 39 snooze 9x0"),
	      "menu: free alarm 5 turned on with the keys: in use, 9 min, no limit (logged as key: alarm 5)");
	CHECK(log_count(m, "key: alarm 5") == 1, "menu: the log names alarm 5");
	alarm_key(KA_MENU_BACK);
	alarm_key(KA_MENU_PLUS);		/* AL6 */
	alarm_key(KA_MENU_OK);
	alarm_key(KA_MENU_OK);			/* on / off confirmed unchanged */
	alarm_key(KA_MENU_OK);			/* the hour unchanged */
	CHECK(!alarm_used(&settings_get()->alarm[5]) && !settings_get()->alarm[5].on,
	      "menu: free alarm 6 looked at, nothing changed: still free");
	alarm_off("test");
	run_ms(2000);
	CHECK(stored_alarm_is(4, &a), "menu: alarm 5 saved in use");

	/* snooze lengths 3 and 30 min */
	for (n = 3; n <= 30; n += 27) {
		quiet_unit();
		set_snooze(0, n, 0);
		ring_alarm1();
		t0 = clock_s();
		m = log_mark();
		alarm_key(KA_SNOOZE);
		snprintf(want, sizeof(want), "alarm: 1 snoozed: rings again in %u min", n);
		CHECK(rg.state == R_PAUSE && log_since(m, want), "snooze %u min: paused (%s)", n, want);
		run_ms(n * 60000U - 1000U);
		CHECK(!ringing_n(), "snooze %u min: quiet until then", n);
		run_ms(1500);
		CHECK(ringing_n() == 1 && clock_s() - t0 >= n * 60U && clock_s() - t0 <= n * 60U + 1U,
		      "snooze %u min: rings again after %u s", n, clock_s() - t0);
		alarm_stop("test");
	}
	/* two times: two snoozes, then the clock key stops it and ALARM SNOOZE says nosnooze */
	quiet_unit();
	set_snooze(0, 5, 2);
	ring_alarm1();
	alarm_key(KA_SNOOZE);
	run_ms(5 * 60000 + 500);
	CHECK(ringing_n() == 1 && rg.snoozed == 1, "times 2: the first snooze, rings again");
	m = log_mark();
	alarm_cmd("SNOOZE");
	CHECK(alarm_reply(m, l, sizeof(l)) && !strcmp(l, "@@ALARM ok") && rg.state == R_PAUSE &&
	      log_since(m, "alarm: 1: snooze 2 of 2"), "times 2: the second (ALARM SNOOZE): %s", l);
	m = log_mark();
	alarm_cmd("");
	CHECK(log_line(m, "@@ALARM state", l, sizeof(l)) && !strncmp(l, "@@ALARM state=paused 1 until ", 29) &&
	      !strcmp(l + strlen(l) - 10, " snoozed=2"), "times 2: the state line counts them: %s", l);
	run_ms(5 * 60000 + 500);
	CHECK(ringing_n() == 1, "times 2: after the last snooze it rings again");
	m = log_mark();
	alarm_cmd("SNOOZE");
	CHECK(alarm_reply(m, l, sizeof(l)) && !strcmp(l, "@@ALARM err nosnooze") && ringing_n() == 1,
	      "times 2: a third ALARM SNOOZE: %s, the ring goes on", l);
	/* unanswered: the sequence goes on without snoozes (not counted as one) */
	run_ms(ALARM_RING_MS + 1000);
	CHECK(rg.state == R_PAUSE && rg.missed == 1 && rg.snoozed == 2, "times 2: unanswered, pauses 5 min (not a snooze)");
	run_ms(5 * 60000);
	CHECK(ringing_n() == 1, "times 2: rings again after the unanswered pause");
	m = log_mark();
	alarm_key(KA_SNOOZE);
	CHECK(rg.state == R_IDLE && log_since(m, "alarm: 1 over (clock key, no snooze left)") && !audio_busy(),
	      "times 2: the third press of the clock key stops it");
	/* unanswered rings do not use up the snoozes: one time, unanswered first, then the snooze */
	quiet_unit();
	set_snooze(0, 5, 1);
	ring_alarm1();
	run_ms(ALARM_RING_MS + 1000);
	run_ms(5 * 60000);
	CHECK(ringing_n() == 1 && rg.missed == 1 && !rg.snoozed, "times 1: unanswered once, rings again");
	alarm_key(KA_SNOOZE);
	CHECK(rg.state == R_PAUSE && rg.snoozed == 1 && !rg.missed, "times 1: the snooze is still there (and starts "
	      "the unanswered count afresh)");
	alarm_stop("test");
	/* snooze off: the clock key stops, ALARM SNOOZE says nosnooze */
	quiet_unit();
	set_snooze(0, 0, 0);
	ring_alarm1();
	m = log_mark();
	alarm_cmd("SNOOZE");
	CHECK(alarm_reply(m, l, sizeof(l)) && !strcmp(l, "@@ALARM err nosnooze") && ringing_n() == 1,
	      "snooze off: ALARM SNOOZE: %s, still ringing", l);
	alarm_key(KA_SNOOZE);
	CHECK(rg.state == R_IDLE, "snooze off: the clock key stops it");
	/* no limit: 20 snoozes of 3 min */
	quiet_unit();
	set_snooze(0, 3, 0);
	ring_alarm1();
	for (i = ok = 0; i < 20; i++) {
		alarm_key(KA_SNOOZE);
		ok += rg.state == R_PAUSE;
		run_ms(3 * 60000 + 500);
		ok += ringing_n() == 1;
	}
	m = log_mark();
	alarm_cmd("");
	CHECK(ok == 40 && log_line(m, "@@ALARM state", l, sizeof(l)) && strstr(l, " snoozed=20"),
	      "no limit: 20 snoozes, each rings again: %s", l);
	alarm_stop("test");
	/* plan 24 review: a snooze reads the alarm's snooze as it is now; the count stays */
	quiet_unit();
	set_snooze(0, 3, 0);
	ring_alarm1();
	set_snooze(0, 0, 0);
	alarm_key(KA_SNOOZE);
	CHECK(rg.state == R_IDLE, "the snooze turned off while it rings: the clock key stops it");
	quiet_unit();
	set_snooze(0, 3, 2);
	ring_alarm1();
	alarm_key(KA_SNOOZE);
	run_ms(3 * 60000 + 500);
	CHECK(ringing_n() == 1 && rg.snoozed == 1, "2 times: one snooze, rings again");
	set_snooze(0, 3, 1);			/* the app: 1 time now */
	m = log_mark();
	alarm_cmd("");
	CHECK(log_line(m, "@@ALARM state", l, sizeof(l)) && strstr(l, " snoozed=1") &&
	      log_line(m, "@@ALARM n=1 ", want, sizeof(want)) && strstr(want, " snooze=3 times=1 "),
	      "times changed to 1 while it rings: the count kept (%s)", l);
	alarm_key(KA_SNOOZE);
	CHECK(rg.state == R_IDLE, "times changed to 1 after one snooze: the next clock key stops it");
	quiet_unit();
	set_snooze(0, 3, 1);
	ring_alarm1();
	alarm_key(KA_SNOOZE);
	run_ms(3 * 60000 + 500);
	set_snooze(0, 5, 2);			/* raised while it rings: one more snooze, of 5 min */
	alarm_key(KA_SNOOZE);
	run_ms(5 * 60000 - 1000);
	CHECK(rg.state == R_PAUSE && rg.snoozed == 2, "times raised to 2 while it rings: one more snooze, 5 min");
	run_ms(1500);
	CHECK(ringing_n() == 1, "... rings again after the new 5 min");
	alarm_stop("test");

	/* SET with and without the snooze pair, CLEAR */
	quiet_unit();
	run_ms(40000);
	set_clock_s(day_s(4, 8, 0, 0));
	m = log_mark();
	alarm_cmd("SET 4 06:30 127 3 50 15 3");
	alarm_cmd("");
	CHECK(log_line(m, "@@ALARM n=4", l, sizeof(l)) &&
	      !strcmp(l, "@@ALARM n=4 on=1 time=06:30 days=127 sound=3 vol=50 snooze=15 times=3 set=1"),
	      "SET 4 with the pair 15 3: %s", l);
	m = log_mark();
	alarm_cmd("SET 4 06:40 127 3 50");
	alarm_cmd("");
	CHECK(log_line(m, "@@ALARM n=4", l, sizeof(l)) &&
	      !strcmp(l, "@@ALARM n=4 on=1 time=06:40 days=127 sound=3 vol=50 snooze=15 times=3 set=1"),
	      "SET 4 without the pair: the snooze kept: %s", l);
	m = log_mark();
	alarm_cmd("SET 7 06:40 127 3 50 0 0");
	alarm_cmd("SET 8 06:40 127 3 50");
	alarm_cmd("");
	CHECK(log_line(m, "@@ALARM n=7", l, sizeof(l)) && strstr(l, " snooze=0 times=0 set=1") &&
	      log_line(m, "@@ALARM n=8", l, sizeof(l)) && strstr(l, " snooze=9 times=0 set=1"),
	      "SET 7 with 0 0: snooze off; SET 8 (free) without the pair: its default snooze, in use");
	alarm_cmd("SET 4 06:40 127 3 50 60 15");
	CHECK(settings_get()->alarm[3].snooze == 60 && alarm_times(&settings_get()->alarm[3]) == 15,
	      "SET 4 with 60 15: the longest");
	alarm_cmd("RING 4");
	m = log_mark();
	alarm_cmd("CLEAR 4");
	settings_alarm_default(&a, 3);
	CHECK(alarm_reply(m, l, sizeof(l)) && !strcmp(l, "@@ALARM ok") && rg.state == R_IDLE &&
	      !memcmp(&settings_get()->alarm[3], &a, sizeof(a)) && !alarm_used(&a),
	      "CLEAR 4 while it rings: %s, the ring over, alarm 4 at its defaults (free)", l);
	m = log_mark();
	alarm_cmd("CLEAR 1");
	alarm_cmd("CLEAR 2");
	alarm_cmd("");
	CHECK(log_line(m, "@@ALARM n=1 ", l, sizeof(l)) &&
	      !strcmp(l, "@@ALARM n=1 on=0 time=07:00 days=31 sound=8 vol=39 snooze=9 times=0 set=0") &&
	      log_line(m, "@@ALARM n=2", l, sizeof(l)) &&
	      !strcmp(l, "@@ALARM n=2 on=0 time=09:00 days=96 sound=8 vol=39 snooze=9 times=0 set=0") &&
	      log_line(m, "@@ALARM n=4", l, sizeof(l)) && strstr(l, " set=0"),
	      "CLEAR 1 and 2: free with their own defaults: %s", l);
	run_ms(1100);
	CHECK(stored_alarm_is(0, &settings_get()->alarm[0]) && stored_alarm_is(3, &settings_get()->alarm[3]) &&
	      !sched.dirty, "CLEAR: saved at once (as the alarms)");
	/* a kept pause of a cleared alarm ends too */
	quiet_unit();
	set_alarm(0, 1, 7, 0, 0x7F, 0, 15);
	set_alarm(5, 1, 7, 2, 0x7F, 0, 15);
	set_clock_s(day_s(0, 6, 59, 59));
	run_ms(2000);
	alarm_key(KA_SNOOZE);
	run_ms(2 * 60000);
	CHECK(ringing_n() == 6 && held.on && held.n == 0, "clear: alarm 6 rings, alarm 1's pause kept");
	alarm_cmd("CLEAR 1");
	CHECK(!held.on && ringing_n() == 6, "CLEAR 1: its kept pause is over, alarm 6 rings on");
	alarm_off("test");

	/* the holiday for alarms 3 and 10 */
	quiet_unit();
	set_clock_s(day_s(4, 6, 0, 0));		/* Friday 2026-11-20 */
	m = log_mark();
	alarm_cmd("HOLIDAY 2026-11-20 2026-11-20 10,3");
	CHECK(log_line(m, "@@HOLIDAY", l, sizeof(l)) && !strcmp(l, "@@HOLIDAY from=2026-11-20 to=2026-11-20 alarms=3,10") &&
	      settings_get()->holiday_mask == 0x204, "HOLIDAY with alarms 10,3: %s (ascending)", l);
	set_alarm(0, 1, 7, 0, 0x7F, 0, 15);
	set_alarm(2, 1, 7, 0, 0x7F, 0, 15);
	set_alarm(9, 1, 7, 0, 0x7F, 0, 15);
	m = log_mark();
	alarm_cmd("");
	CHECK(log_line(m, "@@ALARM n=3", l, sizeof(l)) && strstr(l, " set=1 holiday=2026-11-20") &&
	      log_line(m, "@@ALARM n=10", l, sizeof(l)) && strstr(l, " set=1 holiday=2026-11-20") &&
	      log_line(m, "@@ALARM n=1 ", l, sizeof(l)) && !strstr(l, "holiday="),
	      "holiday 3,10: alarms 3 and 10 say holiday=, alarm 1 not");
	CHECK(rings_on(day_s(4, 0, 0, 0)) == 1, "holiday 3,10: alarm 1 rings (all three at 07:00)");
	set_alarm(0, 0, 7, 0, 0x7F, 0, 15);
	CHECK(rings_on(day_s(4, 0, 0, 0)) == 0, "holiday 3,10: alarms 3 and 10 do not ring on the day");
	CHECK(rings_on(day_s(5, 0, 0, 0)) == 3, "holiday 3,10: the day after, alarm 3 rings");
	m = log_mark();
	alarm_cmd("HOLIDAY 2026-11-28 2026-11-29 all");
	CHECK(log_line(m, "@@HOLIDAY", l, sizeof(l)) &&
	      !strcmp(l, "@@HOLIDAY from=2026-11-28 to=2026-11-29 alarms=1,2,3,4,5,6,7,8,9,10") &&
	      settings_get()->holiday_mask == HOLIDAY_ALL, "HOLIDAY ... all: %s", l);
	alarm_cmd("HOLIDAY 2026-11-28 2026-11-29 1,2,3,4,5,6,7,8,9,10");
	CHECK(settings_get()->holiday_mask == HOLIDAY_ALL, "HOLIDAY with every number: all");
	alarm_cmd("HOLIDAY 2026-11-28 2026-11-29 9");
	CHECK(settings_get()->holiday_mask == 0x100, "HOLIDAY ... 9: alarm 9 only");
	/* plan 24 review: CLEAR takes the alarm out of the holiday's alarms, unless it is the only one */
	alarm_cmd("HOLIDAY 2026-11-28 2026-11-29 3,9");
	alarm_cmd("CLEAR 3");
	CHECK(settings_get()->holiday_mask == 0x100 && settings_get()->holiday_from, "CLEAR 3: out of the holiday "
	      "(3,9 -> 9)");
	alarm_cmd("CLEAR 9");
	CHECK(settings_get()->holiday_mask == 0x100 && settings_get()->holiday_from,
	      "CLEAR 9, the only one left: the mask stays (never 0)");
	alarm_cmd("CLEAR 5");
	CHECK(settings_get()->holiday_mask == 0x100, "CLEAR 5, not in the holiday: the mask unchanged");
	alarm_cmd("HOLIDAY OFF");

	/* one interrupted pause is kept: a second one would need keeping, the kept one ends (missed) */
	quiet_unit();
	set_alarm(0, 1, 7, 0, 0x7F, 0, 15);
	set_alarm(1, 1, 7, 2, 0x7F, 0, 15);
	set_alarm(2, 1, 7, 4, 0x7F, 0, 15);
	set_clock_s(day_s(0, 6, 59, 59));
	run_ms(2000);
	alarm_key(KA_SNOOZE);			/* 1 until 07:09 */
	run_ms(2 * 60000);
	CHECK(ringing_n() == 2 && held.on && held.n == 0, "held: 07:02 alarm 2 rings, alarm 1's pause kept");
	alarm_key(KA_SNOOZE);			/* 2 until 07:11; 1 (07:09) runs, 2 kept */
	run_ms(1000);
	CHECK(rg.state == R_PAUSE && rg.n == 0 && held.on && held.n == 1, "held: both paused: 1 runs, 2 kept");
	m = log_mark();
	run_ms(2 * 60000);			/* 07:04 */
	CHECK(ringing_n() == 3 && held.on && held.n == 0 &&
	      log_since(m, "alarm: 2: its pause is over, missed (one interrupted pause is kept: 1's)"),
	      "held: 07:04 alarm 3 rings: alarm 2's kept pause ends (missed), alarm 1's is kept");
	alarm_key(KA_ALARM_STOP);
	CHECK(rg.state == R_PAUSE && rg.n == 0 && !held.on, "held: alarm 3 stopped: alarm 1's pause goes on");
	m = log_mark();
	run_ms(5 * 60000);			/* 07:09:30 */
	CHECK(ringing_n() == 1, "held: alarm 1 rings at 07:09");
	alarm_key(KA_ALARM_STOP);
	run_ms(3 * 60000);
	CHECK(rg.state == R_IDLE && log_count(m, "rings (") == 1, "held: alarm 2 does not come back at 07:11");
	/* the kept pause keeps its snooze: alarm 1 with 2 times, interrupted, resumed */
	quiet_unit();
	set_alarm(0, 1, 7, 0, 0x7F, 0, 15);
	set_snooze(0, 3, 1);
	set_alarm(1, 1, 7, 1, 0x7F, 0, 15);
	set_clock_s(day_s(0, 6, 59, 59));
	run_ms(2000);
	alarm_key(KA_SNOOZE);			/* 1 until 07:03, its one snooze used */
	run_ms(60000);
	CHECK(ringing_n() == 2 && held.on && held.snoozed == 1, "held keeps the snoozes used");
	alarm_key(KA_ALARM_STOP);
	run_ms(2 * 60000 + 500);
	CHECK(ringing_n() == 1 && rg.snoozed == 1, "held: alarm 1 rings again with its snooze used");
	alarm_key(KA_SNOOZE);
	CHECK(rg.state == R_IDLE, "held: its snooze is used up: the clock key stops it");

	/* the longest alarm list fits the app link's reply buffer (bt_host.c, BT_LE_OUT): 10 alarms in
	 * use, every field at its longest, a holiday today, alarm 10 paused with 15 snoozes */
	quiet_unit();
	set_list(32, 1);
	set_clock_s(secs(2026, 12, 20, 12, 0, 0));
	alarm_cmd("HOLIDAY 2026-12-20 2026-12-31");
	for (i = 0; i < ALARMS; i++) {
		set_alarm(i, 1, 23, i < 9 ? 59 : 58, 0x7F, 32, 100);
		set_snooze(i, 60, 15);
	}
	alarm_cmd("RING 10");
	alarm_key(KA_SNOOZE);
	rg.snoozed = 15;
	m = log_mark();
	alarm_cmd("");
	for (i = n = 0, ok = 1; i < 11; i++) {
		const char *p = logbuf + m, *e;
		uint32_t k;

		for (k = 0; k < i; k++)
			p = strchr(p, '\n') + 1;
		e = strchr(p, '\n');
		n += (uint32_t)(e - p) + 1;
		ok &= !strncmp(p, "@@ALARM ", 8);
	}
	CHECK(ok && log_line(m, "@@ALARM n=10", l, sizeof(l)) &&
	      !strcmp(l, "@@ALARM n=10 on=1 time=23:58 days=127 sound=32 vol=100 snooze=60 times=15 set=1 holiday=2026-12-31") &&
	      log_line(m, "@@ALARM state", want, sizeof(want)) &&
	      !strcmp(want, "@@ALARM state=paused 10 until 13:00 next=10 2027-01-01 23:58 holiday=2026-12-31 snoozed=15"),
	      "the longest list: %s / %s", l, want);
#if BT
	CHECK(n == 1072 && n + sizeof("@@ERR full\n") < BT_LE_OUT, "the longest list (%u bytes) and the room for "
	      "@@ERR full fit the app link's %u byte reply buffer", n, BT_LE_OUT);
#else
	CHECK(n == 1072, "the longest list: %u bytes", n);
#endif
	/* the settings log lines of it stay under the log's 320 bytes (with the 12 byte time stamp) */
	settings_update(settings_get(), "test");
	s = *settings_get();
	s.bright = s.bright == 6 ? 7 : 6;
	log_len = 0;			/* the log buffer starts again here (not inside these lines) */
	m = log_mark();
	settings_update(&s, "test");
	CHECK(log_line(m, "settings: alarms 1 ", l, sizeof(l)) && strlen(l) + 13 < 320 &&
	      !strcmp(l + strlen(l) - 49, "5 on 23:59 days 127 sound 32 vol 100 snooze 60x15") &&
	      log_line(m, "settings: alarms 6 ", want, sizeof(want)) && strlen(want) + 13 < 320 &&
	      !strcmp(want + strlen(want) - 50, "10 on 23:58 days 127 sound 32 vol 100 snooze 60x15"),
	      "the settings log: the alarms on two lines of %zu and %zu bytes (the log line is 320)", strlen(l),
	      strlen(want));
	alarm_off("test");
	alarm_cmd("HOLIDAY OFF");
	set_list(0, 0);
	quiet_unit();
}

/* ---- plan 24: the boot with records of other versions ---------------------------------- */

/* a record of version v and len bytes appended to the settings region as a unit would */
static void store_raw(const uint8_t *b, uint32_t len)
{
	struct store st;
	uint8_t tmp[STORE_PAYLOAD_MAX];

	store_open(&st, &hal, FLASH_STORE_START, FLASH_STORE_SIZE, tmp, sizeof(tmp));
	store_append(&st, b, len);
}

static void test_boot_versions(void)
{
	struct settings s, d, r;
	uint8_t b[STORE_PAYLOAD_MAX];
	uint32_t m, w0, seq, i, ok;

	/* a version 11 record (2 alarms): loaded, alarms 3..10 free, nothing written at the boot */
	memset(region, 0xFF, sizeof(region));
	settings_default(&s);
	s.bright = 9;
	s.alarm[0] = (struct alarm_rec){ 1, 6, 45, 0x1F, 8, 20, ALARM_USED, 9 };
	s.alarm[1] = (struct alarm_rec){ 1, 9, 30, 0x60, 3, 60, ALARM_USED, 9 };
	s.holiday_mask = 3;		/* stored as 3 in version 11: then both alarms, every alarm */
	settings_encode(&s, b);
	s.holiday_mask = HOLIDAY_ALL;	/* loads as every alarm (plan 24 review) */
	b[0] = 11;
	b[19] = b[20] = b[27] = b[28] = 0;	/* written 0 by version 11 */
	store_raw(b, SETTINGS_V11_BYTES);
	m = log_mark();
	boot();
	w0 = flash_writes;
	CHECK(settings_stored_version() == 11, "SETTINGS version=: the loaded record's, 11 (%lu)",
	      (unsigned long)settings_stored_version());
	CHECK(!memcmp(settings_get(), &s, sizeof(s)) && log_since(m, "settings: loaded:") &&
	      log_since(m, "settings: alarms 1 on 06:45 days 31 sound 8 vol 20 snooze 9x0, 2 on 09:30 days 96 sound 3 "
			"vol 60 snooze 9x0, 3 free, 4 free, 5 free") && log_since(m, "settings: alarms 6 free, 7 free, "
			"8 free, 9 free, 10 free") && store.seq == 1,
	      "boot with a version 11 record: its settings, alarms 1 and 2 in use (9 min), 3..10 free");
	run_ms(120000);
	CHECK(flash_writes == w0 && store.seq == 1 && !sched.dirty,
	      "boot with a version 11 record: nothing written (an older build still finds its record)");
	/* the first real change saves version 12 */
	alarm_cmd("SET 5 05:55 31 8 20 10 2");
	run_ms(1100);
	CHECK(store.seq == 2 && stored_alarm_is(4, &settings_get()->alarm[4]) && settings_stored_version() == 12,
	      "a change: saved (seq 2), version= 12");
	{
		struct store st;
		uint32_t n = store_open(&st, &hal, FLASH_STORE_START, FLASH_STORE_SIZE, b, sizeof(b));

		CHECK(n == 120 && b[0] == 12 && settings_decode(b, n, &r) == 0 && !memcmp(&r, settings_get(), sizeof(r)),
		      "the saved record: version 12, 120 bytes, the settings in RAM");
	}
	s = *settings_get();
	/* a newer build's record (version 13, 130 bytes) on top: the version 12 one loads */
	memset(b, 0x5A, sizeof(b));
	b[0] = 13;
	store_raw(b, 130);
	m = log_mark();
	boot();
	w0 = flash_writes;
	CHECK(store.seq == 3 && !memcmp(settings_get(), &s, sizeof(s)) &&
	      log_since(m, "settings: record of another version (130 bytes, version 13): looking for an older one") &&
	      log_since(m, "settings: the older record seq 2 (120 bytes, version 12) loaded") &&
	      log_since(m, "settings: loaded:"),
	      "boot with a newer record: the newest older one this build reads (seq 2) loads");
	run_ms(60000);
	CHECK(flash_writes == w0 && store.seq == 3, "... and nothing is written at the boot");
	alarm_cmd("OFF 5");
	run_ms(1100);
	seq = store.seq;
	m = log_mark();
	boot();
	CHECK(seq == 4 && store.seq == 4 && !settings_get()->alarm[4].on && !log_since(m, "another version"),
	      "a change after it: saved on top (seq 4), the next boot reads it directly");
	/* several newer records over two older ones (11 then 12): the 12 (the newest older) */
	memset(b, 0x11, sizeof(b));
	b[0] = 14;
	store_raw(b, 200);
	b[0] = 13;
	store_raw(b, 121);
	m = log_mark();
	boot();
	CHECK(store.seq == 6 && !settings_get()->alarm[4].on && settings_get()->alarm[4].snooze == 10 &&
	      log_since(m, "the older record seq 4 (120 bytes, version 12) loaded"),
	      "two newer records on top: seq 4 loads");
	/* only newer records: the defaults, logged */
	memset(region, 0xFF, sizeof(region));
	store_raw(b, 121);
	m = log_mark();
	boot();
	settings_default(&d);
	CHECK(!memcmp(settings_get(), &d, sizeof(d)) && settings_stored_version() == 0 &&
	      log_since(m, "settings: no older record of a version this build reads: defaults") &&
	      log_since(m, "settings: defaults:"), "only a newer record: the defaults");
	/* a version 12 record with 10 alarms in use survives a reboot (120 of the store's 240 bytes) */
	memset(region, 0xFF, sizeof(region));
	boot();
	for (i = 0; i < ALARMS; i++) {
		char c[48];

		snprintf(c, sizeof(c), "SET %u %02u:%02u 127 %u %u %u %u", i + 1, i + 5, i * 5, i + 1, i * 10, i * 6, i);
		alarm_cmd(c);
	}
	alarm_cmd("HOLIDAY 2030-01-01 2030-01-02 9,10");
	run_ms(1100);
	s = *settings_get();
	boot();
	for (i = ok = 0; i < ALARMS; i++)
		ok += settings_get()->alarm[i].on && alarm_used(&settings_get()->alarm[i]) &&
		      settings_get()->alarm[i].snooze == i * 6 && alarm_times(&settings_get()->alarm[i]) == i;
	CHECK(ok == ALARMS && !memcmp(settings_get(), &s, sizeof(s)) && settings_get()->holiday_mask == 0x300,
	      "10 alarms in use, each with its snooze, and the holiday 9,10: the same after a reboot");
	memset(region, 0xFF, sizeof(region));
	boot();
}

/* ---- plan 24 review: no settings writes while this build's trial is open ---------------- */

static void test_trial_saves(void)
{
	struct settings s;
	uint32_t w0, m;

	/* on trial: changes, a holiday that clears itself, a once alarm, the power off flush: nothing written */
	memset(region, 0xFF, sizeof(region));
	fake_trial = 1;
	boot();
	quiet_unit();
	CHECK(settings_stored_version() == 0, "an empty store: version= 0");
	m = log_mark();
	w0 = flash_writes;
	set_clock_s(day_s(0, 12, 0, 0));
	alarm_cmd("SET 3 13:00 0 0 15");			/* a once alarm */
	alarm_cmd("HOLIDAY 2026-11-16 2026-11-16 1");
	s = *settings_get();
	s.bright = 9;
	settings_update(&s, "test");
	run_ms(40000);
	CHECK(flash_writes == w0 && !store.seq && sched.dirty &&
	      log_count(m, "settings: not saved while the trial runs (saved once it is confirmed)") == 1,
	      "trial: an alarm, the holiday and the brightness changed: not written, logged once");
	set_clock_s(day_s(0, 12, 59, 58));
	run_ms(3000);
	CHECK(ringing_n() == 3 && !settings_get()->alarm[2].on, "trial: the once alarm rings and turns itself off");
	alarm_stop("test");
	set_clock_s(day_s(1, 0, 0, 5));
	run_ms(65000);
	CHECK(!settings_get()->holiday_from && flash_writes == w0 && !store.seq,
	      "trial: the holiday over and cleared in RAM, still nothing written");
	settings_flush();
	CHECK(flash_writes == w0 && !store.seq && log_since(m, "not saved: the trial runs"),
	      "trial: the power off flush writes nothing either (logged)");
	/* confirmed: saved at once, with every held change */
	fake_trial = 0;
	run_ms(1100);
	CHECK(flash_writes == w0 + 1 && store.seq == 1 && !sched.dirty && settings_stored_version() == 12,
	      "confirmed: saved at once (one record), version= 12");
	boot();
	CHECK(settings_get()->bright == 9 && !settings_get()->alarm[2].on && alarm_used(&settings_get()->alarm[2]) &&
	      !settings_get()->holiday_from, "confirmed: the record holds the changes of the trial");
	/* a change on trial then a power off: lost (accepted) */
	fake_trial = 1;
	boot();
	s = *settings_get();
	s.bright = 4;
	settings_update(&s, "test");
	settings_flush();
	boot();
	CHECK(settings_get()->bright == 9 && store.seq == 1, "trial: a change then a power off is lost (as accepted)");
	/* no trial: as before (the power off flush saves an alarm change; the quiet time for the rest) */
	fake_trial = 0;
	boot();
	quiet_unit();
	run_ms(40000);
	w0 = flash_writes;
	alarm_cmd("SET 4 06:00 31 0 15");
	run_ms(1100);
	CHECK(flash_writes == w0 + 1 && !sched.dirty, "no trial: an alarm change saved within a second as before");
	s = *settings_get();
	s.bright = 5;
	settings_update(&s, "test");
	settings_flush();
	CHECK(flash_writes == w0 + 1 && sched.dirty, "no trial: the flush keeps the 30 s gap for the brightness as "
	      "before");
	run_ms(40000);
	CHECK(flash_writes == w0 + 2 && !sched.dirty, "no trial: then saved by the rules");
	memset(region, 0xFF, sizeof(region));
	boot();
	quiet_unit();
}

int main(int argc, char **argv)
{
	if (argc > 1 && !strcmp(argv[1], "-v"))
		verbose = 1;
	if (argc > 1 && !strcmp(argv[1], "-vv"))
		verbose = 2;
	memset(region, 0xFF, sizeof(region));
	boot();
	test_pure();
	test_settings_v6();
	test_trigger();
	test_ring();
#if BT
	test_radio();
	test_save();
#endif
	test_menu();
	test_sounds();
	test_cmds();
	test_holiday();
	test_review_save();
	test_review_off();
	test_review_held();
#if BT
	test_review_upd();
#endif
	test_more_alarms();
	test_boot_versions();
	test_trial_saves();
	printf("alarm tests (BT=%d): %d checks, %d failed (pure helpers, settings version 6, trigger, ring "
	       "sequence%s, menu, host commands, pictures, plan 24: 10 alarms, the snooze per alarm, the boot with "
	       "other record versions)\n", BT, checks, failures,
	       BT ? ", radio pause, save rule" : "");
	return failures ? 1 : 0;
}
