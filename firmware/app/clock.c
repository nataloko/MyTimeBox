/*
 * clock.c: the clock app. Pages on the 16x16 matrix (clockface.c,
 * display.c), keys, brightness, the software clock kept from the RTC,
 * battery sampling, power off and offline charge.
 *
 * Pages: "boot" (the platform demo picture with the self test row, 5 s
 * after the display comes on), "clock" (the clock face: HH over MM and the
 * seconds bar, or another of the six faces of clockface.c, face_now()),
 * "status" (battery percent and charge state, 10 s, then the clock),
 * "charge-off" (offline charge: display off, see power_off).
 *
 * The main page ("clock" page) shows the display mode of the settings
 * (media.c): the clock face drawn here, or the animation player or the
 * scrolling text of media.c (media_activate on the main page only); while
 * Bluetooth music streams with the music display VIS, the visualiser of
 * vis.c (plan 21; the overlays below still go over it).
 *
 * Keys (BOARD codes, keys.c; which physical button has which code is
 * what the key learning log is for): the vendor uses ladder keys 1 and 3
 * for volume down and up (events 0x5F / 0x60, 07-storage-app.md 9.4) and
 * key 0 for the alarm key (its boot combo enters mass boot; the stock log
 * shows code 3 as [KEY:60,n]), key 5 for play / mode (event 0x66) and
 * key 4 for play / pause (0x67), so here:
 *   code 3 press or repeat: brightness up      code 1: brightness down
 *   code 0 press: status page on / off
 *   code 0 held 2 s: the alarm menu (plan 12 D6, app/alarm.c); held on to
 *       6 s (BT=1): the menu closes, Bluetooth pairing mode for 120 s
 *       (stage 2); the press has toggled the status page already
 *   code 5 short: next display mode            code 5 long: previous mode
 *   code 4 short: next animation               code 4 long: previous one
 *   code 2 short: 12 / 24 h                    code 2 long: next clock colour
 *   code 6 (ONOFF) long press (2 s): power off
 * While the phone is connected for audio (AVRCP up, Bluetooth stage 5,
 * plan 3.4, D3, D4 as decided at step 5.3):
 *   code 3 / 1 press, held 2 s and every 250 ms after: volume up / down
 *       to the next of the 25 key steps (vol_key_step; the phone's slider follows)
 *   code 2 short: pause the phone if it reports playing, else play
 *   code 4 (sun) short: next track             code 4 long: previous track
 *   the other keys as above (code 5 has no button on this unit).
 * While an alarm rings (plan 12 D4) the clock key snoozes and any other key
 * stops it; in the alarm menu minus, plus, the clock key and the sun key
 * work the menu (alarm.c).
 * The decision is key_action (drivers/hwlogic.c, host tested); on_key
 * does it.
 * With the key click setting on (KEYCLICK, off by default) every press
 * plays beep 0 (audio.c; not over another sound).
 * Short means released before the long press time (the action comes on
 * the release, so a long press does not also do the short action).
 *
 * Alarm overlay (plan 12): a ringing alarm or the alarm menu draws over
 * any page (alarm_draw), before the volume overlay; animations and text
 * pause meanwhile. A ring on the charge-off page switches the display on
 * (the boot sequence of main.c) and off again when it pauses or ends
 * (clock_alarm_screen). The clock face has an alarm dot at (0,7) while an
 * alarm is on, blinking without a valid time (no alarm can ring then) and
 * while an alarm pauses (a snooze: any key but the clock key ends it).
 *
 * Volume overlay (stage 5 D5): every volume change from a key, the phone
 * or a host command shows the volume (number and bar, clockface.c) for
 * 1.3 s over whatever shows, then that again; an animation or the
 * scrolling text pause meanwhile (media_pause).
 * Brightness steps are the 15 GD32 levels (G2-link.md 4.4, thresholds 6,
 * 13, .., 100 %), never 0 (display off); the level comes from the
 * settings (default 6 = 40 %). Brightness, mode, animation and the clock
 * options are saved in the settings store (settings.c).
 * Automatic brightness (plan 16 D9): with it on, the display heads for the
 * night level from night_from to night_to and the day level (the saved
 * level) otherwise, one level every 2 s (the battery timer's tick); the
 * keys and BRIGHT set the level of the current period.
 *
 * Time: seconds since 2000-01-01 00:00:00 local time (caltime.c), kept as
 * RTC time at a sync point plus uptime since then; the RTC is read at
 * boot, again after the self tests (does it count?), and every 60 s (the
 * difference is logged when it is 2 s or more, a stuck RTC is logged and
 * the software clock keeps running). The RTC shows whole seconds only, so
 * the sync point is the moment its seconds change (its tick): a read
 * started just before it waits for it (README "RTC"), so rtcedge.c times
 * a read a few ms before the expected tick and the main loop waits only
 * that long; the software clock's seconds then start with the RTC's. A
 * write (TIME, the alarm menu) restarts the RTC's second: the software
 * clock starts its second when the time arrives, the RTC a moment later.
 * The display frames come FRAME_LAG_US after each quarter of the software
 * clock's second, so a new minute shows when it starts.
 *
 * Power off (vendor app_power_off 0x20D998): if the charger is plugged
 * (GPIO20 = 1) the vendor does not power off but enters its offline
 * charge loop (app_offline_charge 0x20D80A: display off, wait; power key
 * pressed: soft reset, i.e. boot again; charger unplugged: back to
 * app_power_off through a reset, which then powers off). The same here,
 * without the loop: the page becomes "charge-off", the display is off,
 * the main loop keeps running (heartbeat, updater, commands), a power
 * key press resets (power_soft_reset) and an unplugged charger (seen by
 * the 2 s battery sampling) powers off (power_off_now). Without the
 * charger: black frame, command 5, then power_off_now.
 */
#include "app.h"
#include "drivers.h"
#include "stage1.h"
#include "audio.h"
#include "bt_host.h"
#include "vis.h"
#include "rtcedge.h"
#if CTRL_OWN
#include "ctrl.h"
#endif

#define FRAME_PERIOD_US 250000
#define BAT_PERIOD_US   2000000
#define RTC_SYNC_US     60000000
#define FRAME_LAG_US    3000U		/* frames this long after each quarter second */
#define BOOT_PAGE_MS    5000U
#define STATUS_PAGE_MS  10000U
#define RESEND_MS       5000U
#define KEY_STATUS      KEY_CODE_STATUS
#define KEY_BRIGHT_UP   KEY_CODE_UP
#define KEY_BRIGHT_DOWN KEY_CODE_DOWN
#define KEY_POWER       KEY_CODE_POWER
#define KEY_MODE        KEY_CODE_MODE
#define KEY_ANIM        KEY_CODE_ANIM
#define KEY_OPTIONS     KEY_CODE_PLAY
#define VOL_OVERLAY_MS  1300U		/* the volume overlay (stage 5 D5, as the stock) */
#define VOL_REDRAW_MS   100U		/* a new value redraws at once, at most this often */
#define BT_PIXEL        (7 * 16 + 15)	/* column 15, row 7: free on the clock face */
#define ALARM_PIXEL     (7 * 16)	/* column 0, row 7 (plan 12) */

enum page { PAGE_BOOT, PAGE_CLOCK, PAGE_STATUS, PAGE_OFF };
static const char *const page_names[] = { "boot", "clock", "status", "charge-off" };
static const uint8_t bright_pct[15] = {
	6, 13, 20, 26, 33, 40, 46, 53, 60, 66, 73, 80, 86, 93, 100,
};

static enum page page;
static uint32_t page_until_ms, tests_ok, bright;	/* no .data: set in clock_boot */
static uint8_t pix[256], last_pix[256], pal[FACE_MAXCOL][3], last_pal[FACE_MAXCOL][3];
static uint32_t last_send_ms, sent, was_media, fcol, last_fcol;	/* colours of this and the sent frame */

static uint32_t sw_valid, sw_base_s;
static uint64_t sw_base_us;
static uint32_t rtc_prev_s, rtc_prev_valid, rtc_stuck;
static struct rtc_edge edge;		/* the search for the RTC's tick (rtcedge.c) */
static int edge_timer, frame_id;	/* -1: none (set in clock_boot) */
static uint32_t sw_aligned;		/* the software clock starts its seconds with the RTC's */
static uint32_t edge_report;		/* log this search's result (after a time was set) */
static uint64_t frame_due_us;		/* a moment the frame timer fires at (its phase) */

static void frames_align(void);
static uint32_t boot_rtc_ms;
static uint32_t ovl_on, ovl_vol, ovl_until_ms, ovl_post_ms;	/* the volume overlay */
static uint32_t alarm_ovl, alarm_lit;	/* the alarm overlay shows; the display is on for it on
					 * the charge-off page */
static uint8_t key_ring, key_pair;	/* this press went down in a ring; it started pairing */

/* ---- software clock ---------------------------------------------------------- */

uint32_t clock_now(struct caltime *t)
{
	if (!sw_valid)
		return 0;
	cal_from_seconds(sw_base_s + (uint32_t)((uptime_us() - sw_base_us) / 1000000U), t);
	return 1;
}

/* The software clock shows second s from uptime at_us on. */
static void sw_set(uint32_t s, uint64_t at_us)
{
	sw_base_s = s;
	sw_base_us = at_us;
	sw_valid = 1;
	rtc_prev_s = s;
	rtc_prev_valid = 1;
	rtc_stuck = 0;
	frames_align();
}

/* Read the RTC; returns 1 and its seconds if it holds a valid time. */
static uint32_t rtc_seconds(uint32_t *s, struct caltime *t, uint32_t raw[3])
{
	if (!rtc_read(t, raw) || !cal_valid(t))
		return 0;
	*s = cal_to_seconds(t);
	return 1;
}

static void edge_read(int id, void *arg);

static void edge_stop(void)
{
	if (edge_timer >= 0)
		timer_stop(edge_timer);
	edge_timer = -1;
}

static void edge_at(uint64_t at_us)
{
	uint64_t now = uptime_us();

	edge_timer = timer_start(at_us > now ? (uint32_t)(at_us - now) : 1U, 0, edge_read, 0);
	if (edge_timer < 0)
		log_printf("rtc: sync: no timer free, the search stops");
}

/* One read of the search, now: timed, and what it tells. */
static void edge_step(void)
{
	struct caltime t;
	uint32_t raw[3], s, ok, r, second, now_s;
	uint64_t t0, t1, at;
	int32_t moved, ds;	/* ms (no constant that looks like a flash address to
				 * check.py), whole seconds */
	char w[24];

	t0 = uptime_us();
	ok = rtc_seconds(&s, &t, raw);
	t1 = uptime_us();
	if (!ok) {
		if (!rtc_stuck++)
			log_printf("rtc: sync: no valid time (regs 0-2 %04lx %04lx %04lx), "
				   "software clock %s", raw[0], raw[1], raw[2],
				   sw_valid ? "keeps running" : "not set");
		return;
	}
	r = rtc_edge_read(&edge, s, t0, t1, &at, &second);
	if (r == RTC_EDGE_MORE) {
		edge_at(at);
		return;
	}
	if (r == RTC_EDGE_BAD) {
		if (!rtc_stuck++)
			log_printf("rtc: sync: RTC NOT advancing (no tick in %lu reads, still %04lx "
				   "%04lx %04lx), software clock %s", (unsigned long)edge.reads,
				   raw[0], raw[1], raw[2], sw_valid ? "keeps running" : "set from it");
		if (!sw_valid)
			sw_set(s, t0);
		sw_aligned = 0;
		return;
	}
	/* found: the RTC's second `second` started at `at` */
	moved = 0;
	if (sw_valid && at >= sw_base_us) {
		now_s = sw_base_s + (uint32_t)((at - sw_base_us) / 1000000U);
		ds = (int32_t)(second - now_s);
		if (ds >= 2 || ds <= -2) {
			cal_from_seconds(second, &t);
			cal_format(w, sizeof(w), &t);
			log_printf("rtc: sync: RTC %s, software clock off by %ld s, set to "
				   "the RTC", w, (long)-ds);
			moved = ds > 0 ? 9999 : -9999;
		} else {
			moved = ds * 1000 - (int32_t)((at - sw_base_us) % 1000000U / 1000U);
		}
	}
	if (!sw_aligned || edge_report || moved > 20 || moved < -20)
		log_printf("rtc: tick found after %lu reads (the last waited %lu us), the clock "
			   "moved %ld ms", (unsigned long)edge.reads, (unsigned long)(t1 - t0),
			   (long)moved);
	edge_report = 0;
	sw_set(second, at);
	sw_aligned = 1;
}

static void edge_read(int id, void *arg)
{
	(void)id;
	(void)arg;
	edge_timer = -1;
	edge_step();
}

/* A search for the RTC's tick: near the software clock's next second when
 * its seconds start with the RTC's (they drift apart by a few ms a minute
 * at most), else from a read now (which may wait up to half a second). */
static void edge_begin(void)
{
	uint64_t now = uptime_us(), g;

	edge_stop();
	if (sw_valid && sw_aligned && now >= sw_base_us) {
		g = sw_base_us + ((now - sw_base_us) / 1000000U + 1) * 1000000U;
		if (g < now + RTC_EDGE_LEAD_US + 10000U)
			g += 1000000U;
		edge_at(rtc_edge_guess(&edge, g, sw_base_s + (uint32_t)((g - sw_base_us) /
									1000000U)));
	} else {
		rtc_edge_full(&edge);
		edge_step();
	}
}

void clock_set_time(const struct caltime *t, uint64_t at_us)
{
	edge_stop();
	sw_set(cal_to_seconds(t), at_us);
	/* the write restarted the RTC's second: it ticks about a second after
	 * at_us, with this clock; a search shows how close (logged) */
	sw_aligned = 1;
	edge_report = 1;
	edge_begin();
}

static void rtc_sync(int id, void *arg)
{
	(void)id;
	(void)arg;
	if (edge_timer < 0)
		edge_begin();
}

/* ---- display -------------------------------------------------------------------- */

static uint32_t same(const uint8_t *a, const uint8_t *b, uint32_t n)
{
	while (n--)
		if (*a++ != *b++)
			return 0;
	return 1;
}

static void set_page(enum page p, uint32_t for_ms)
{
	page = p;
	page_until_ms = for_ms ? uptime_ms() + for_ms : 0;
	sent = 0;
	log_printf("clock: page %s", clock_page_name());
	media_activate(p == PAGE_CLOCK);
}

static void frame_timer(int id, void *arg)
{
	(void)id;
	(void)arg;
	ev_post(EV_FRAME, 0, uptime_ms());
	alarm_tick();		/* plan 12: the alarms' 250 ms tick, no timer of their own */
}

/* The frames to FRAME_LAG_US after each quarter of the software clock's
 * second, so a new second or minute is drawn as it starts. Restarted only
 * when more than 2 ms off: each restart shortens or stretches one frame
 * and one alarm tick. */
static void frames_align(void)
{
	uint64_t now = uptime_us(), want;
	int64_t d;

	if (frame_id < 0 || !sw_valid)
		return;
	want = sw_base_us + FRAME_LAG_US;
	if (want <= now)
		want += ((now - want) / FRAME_PERIOD_US + 1) * FRAME_PERIOD_US;
	d = (int64_t)(want - frame_due_us) % FRAME_PERIOD_US;
	if (d < 0)
		d += FRAME_PERIOD_US;
	if (d <= 2000 || d >= FRAME_PERIOD_US - 2000)
		return;
	timer_stop(frame_id);
	frame_due_us = want;
	frame_id = timer_start((uint32_t)(want - now), FRAME_PERIOD_US, frame_timer, 0);
}

static void on_frame(const struct event *e)
{
	struct caltime t;
	struct bat_state b;
	const struct settings *st = settings_get();
	uint32_t ms = e->arg, have;

	if (page == PAGE_OFF && !alarm_lit)
		return;
	if (page_until_ms && (int32_t)(ms - page_until_ms) >= 0)
		set_page(PAGE_CLOCK, 0);
	if (ovl_on && (int32_t)(ms - ovl_until_ms) >= 0) {
		ovl_on = 0;
		if (!alarm_ovl)
			media_pause(0);
		sent = 0;	/* the page again at once (or the animation's next frame) */
	}
	fcol = FACE_COLOURS;
	have = alarm_draw(pix, pal, ms);
	if (have != alarm_ovl) {
		alarm_ovl = have;
		if (!ovl_on)
			media_pause(have);
		sent = 0;
	}
	if (have)
		goto send;
	if (ovl_on) {
		/* the volume overlay over any page (stage 5 D5) */
		have = clock_now(&t);
		face_volume(pix, pal, ovl_vol, have ? &t : 0, st->hour_auto ? 0 : st->hour_rgb);
		goto send;
	}
#if BT
	/* plan 21: the music visualiser sends its own frames (vis.c) */
	if (page == PAGE_CLOCK && vis_draws()) {
		was_media = 1;
		return;
	}
#endif
	if (page == PAGE_CLOCK && media_draws()) {
		was_media = 1;
		return;
	}
	if (was_media) {
		was_media = 0;
		sent = 0;	/* the clock face again at once */
	}
	if (page == PAGE_BOOT) {
		display_render(pix, ms / 1000, ms % 1000 / 250, tests_ok, BUILD_NUM);
		screen_send_frame(pix, display_palette, DISPLAY_COLOURS);
		return;
	}
	if (page == PAGE_STATUS) {
		bat_get(&b);
		face_status(pix, pal, b.samples ? b.pct : 101, b.charger, b.charging);
	} else {
		have = clock_now(&t);
		fcol = face_draw(pix, pal, face_now(st), have ? &t : 0, have ? t.sec : ms / 1000 % 60,
				 st->hour12, st->hour_auto ? 0 : st->hour_rgb,
				 st->minute_auto ? 0 : st->minute_rgb, st->font);
#if BT
		/* Bluetooth stage 2 (plan 3.10): the seconds bar colour (clockface.c
		 * F_C, the last of the four); dark: radio off */
		if (bt_host_pixel(ms))
			pix[BT_PIXEL] = FACE_COLOURS - 1;
#endif
		if (alarm_armed() && ((have && !alarm_paused()) || ms % 1000U < 500U))
			pix[ALARM_PIXEL] = FACE_COLOURS - 1;
	}
send:
	if (sent && fcol == last_fcol && same(pix, last_pix, 256) &&
	    same(pal[0], last_pal[0], fcol * 3) && ms - last_send_ms < RESEND_MS)
		return;
	screen_send_frame(pix, (const uint8_t (*)[3])pal, fcol);
	memcpy(last_pix, pix, 256);
	memcpy(last_pal, pal, fcol * 3);
	last_fcol = fcol;
	last_send_ms = ms;
	sent = 1;
}

/* volume.c's overlay hook: the volume over whatever shows for
 * VOL_OVERLAY_MS after the last change (D5); the animation or the text
 * pause meanwhile. The first change draws at once, later ones at most
 * every VOL_REDRAW_MS (a slider drag), else from the 4 Hz frame timer. */
static void volume_overlay(uint32_t v)
{
	uint32_t now = uptime_ms();

	if (page == PAGE_OFF)
		return;
	ovl_vol = v;
	ovl_until_ms = now + VOL_OVERLAY_MS;
	if (!ovl_on) {
		ovl_on = 1;
		media_pause(1);
	} else if (now - ovl_post_ms < VOL_REDRAW_MS) {
		return;
	}
	ovl_post_ms = now;
	ev_post(EV_FRAME, 0, now);
}

static uint32_t until_next(uint32_t period_us)
{
	return period_us - (uint32_t)(uptime_us() % period_us);
}

/* ---- keys, brightness, power off --------------------------------------------- */

uint32_t clock_display_off(void)
{
	return page == PAGE_OFF;
}

uint32_t clock_bright_pct(void)
{
	return bright_pct[bright - 1];
}

static void bright_apply(uint32_t level)
{
	bright = level;
	log_printf("clock: brightness level %lu = %lu %%", bright, clock_bright_pct());
	screen_cmd(1, clock_bright_pct());
}

/* the keys and the host command BRIGHT (level 1..15): the display at once,
 * saved as the level of the current period (D9) */
void clock_set_bright(uint32_t level, const char *why)
{
	struct settings s = *settings_get();
	struct caltime t = { 0 };
	uint32_t known = clock_now(&t);

	if (level < 1 || level > 15)
		return;
	if (level != bright)
		bright_apply(level);
	bright_set_level(&s, known, t.hour * 60U + t.min, level);
	settings_update(&s, why);
}

/* every 2 s (D9): one level towards the level of the period; dark pages
 * just take it */
static void bright_tick(void)
{
	uint32_t target = bright_now(settings_get());

	if (target == bright)
		return;
	if (page == PAGE_OFF)
		bright = target;
	else
		bright_apply(bright_step_to(bright, target));
}

static void bright_step(int up)
{
	if (up ? bright < 15 : bright > 1)
		clock_set_bright(up ? bright + 1 : bright - 1, "key: brightness");
}

/* the keys and the host commands HOUR12, COLOUR, FONT */
void clock_set_face(const struct settings *s, const char *why)
{
	settings_update(s, why);
	sent = 0;
}

/* the key menu steps the hour colour through the presets (auto, white ..
 * cyan; a custom colour counts as auto, so the next is white) */
static void option_step(uint32_t colour)
{
	struct settings s = *settings_get();

	if (colour) {
		settings_set_hour_preset(&s, (settings_hour_preset(&s) + 1U) % (FACE_CLOCK_COLOURS + 1U));
		clock_set_face(&s, "key: clock colour");
	} else {
		s.hour12 = !s.hour12;
		clock_set_face(&s, "key: 12 / 24 h");
	}
}

static void mode_step(int dir)
{
	uint32_t m = media_mode();

	m = dir > 0 ? (m + 1) % MODE_COUNT : (m + MODE_COUNT - 1) % MODE_COUNT;
	media_set_mode(m, dir > 0 ? "key: next mode" : "key: previous mode");
	if (page == PAGE_STATUS)
		set_page(PAGE_CLOCK, 0);
	sent = 0;
}

static void power_off(const char *why)
{
	struct bat_state b;
	uint32_t quiet = alarm_ringing() || alarm_paused();	/* no effect over an alarm */

	bat_sample();
	bat_get(&b);
	log_printf("power: off (%s): battery %lu mV %lu %%, charger %lu, charging %lu",
		   why, b.mv, b.pct, b.charger, b.charging);
	alarm_off("power off");
	audio_stop();
	effect_off(quiet);	/* plan 16 D7: the falling notes, the cut waits for them */
	settings_flush();
	media_activate(0);
	if (b.charger) {
		log_printf("power: charger plugged: offline charge as the vendor "
			   "(app_power_off 0x20d9a8 -> app_offline_charge 0x20d80a): "
			   "display off, unit stays on; power key: reset, charger "
			   "unplugged: power off");
		screen_power_down(100);
		screen_supply_off();
		set_page(PAGE_OFF, 0);
		return;
	}
	screen_power_down(50);
	log_printf("power: no charger: power off as app_power_off 0x20d998");
	power_off_now();
}

/* EV_POWER (commands.c, POWER_CMD_DELAY_MS after the command): at the top of the main loop */
static void on_power(const struct event *e)
{
	if (!e->aux) {
		power_off("POWER OFF");
		power_cmd_done();	/* returns with the charger in: offline charge */
		return;
	}
	log_printf("power: restart (POWER RESTART)");
	audio_stop();
	settings_flush();	/* closes the radio links cleanly (bt_upd.c), then the reset */
	power_soft_reset();
}

#if BT
/* play, pause, next, previous to the phone (AVRCP pass through, queued) */
static void avrcp_key(uint32_t op, const char *what)
{
	uint32_t r = bt_host_avrcp_cmd(op);

	if (r)
		log_printf("clock: key %s: not sent (%02lx)", what, (unsigned long)r);
}
#endif

/* key_action (hwlogic.c, host tested) decides; this does it */
static void on_key(const struct event *e)
{
	uint32_t code = e->aux & 0xFF, type = e->aux >> EV_KEY_TYPE_SHIFT;
	struct key_ctx c = { 0, 0, 0, 0, 0, 0, 0, 0 };
	uint32_t a;

	if (type == KEY_PRESS)
		key_ring = key_pair = 0;
	c.off = page == PAGE_OFF;
	c.menu = (uint8_t)alarm_menu_open();
	c.ring = (uint8_t)alarm_ringing();
	c.held_ring = key_ring;
	c.pair_sent = key_pair;
	c.pause = (uint8_t)alarm_paused();
#if BT
	c.avrcp = (uint8_t)bt_host_avrcp_up();
	c.playing = (uint8_t)bt_host_avrcp_playing();
#endif
	a = key_action(code, type, e->arg & 0xFFFF, &c);
	if (type == KEY_PRESS && (c.ring || a == KA_ALARM_STOP))
		key_ring = 1;
	if (!c.off && !c.ring && type == KEY_PRESS && settings_get()->keyclick)
		audio_key_click();
	if (a >= KA_MENU) {
		alarm_key(a);
	} else if (a == KA_RESET) {
		log_printf("power: power key in offline charge: reset, as "
			   "app_offline_charge 0x20d80a (hw_soft_reset)");
		settings_flush();	/* plan 12: a once alarm just turned off is kept */
		power_soft_reset();
	} else if (a == KA_POWER_OFF) {
		power_off("power key held 2 s");
	} else if (a == KA_STATUS) {
		set_page(page == PAGE_STATUS ? PAGE_CLOCK : PAGE_STATUS,
			 page == PAGE_STATUS ? 0 : STATUS_PAGE_MS);
	} else if (a == KA_PAIR) {
		key_pair = 1;
		alarm_key(a);	/* the menu opened at 2 s closes */
#if BT
		if (!bt_host_pair(BT_PAIR_S, "clock key held 6 s"))
			log_printf("clock: clock key held 6 s: no pairing mode, the radio is off");
#endif
	} else if (a == KA_BRIGHT_UP || a == KA_BRIGHT_DOWN) {
		bright_step(a == KA_BRIGHT_UP);
	} else if (a == KA_VOL_UP || a == KA_VOL_DOWN) {
		volume_set(vol_key_step(settings_get()->volume, a == KA_VOL_UP), VOL_KEY);
	} else if (a == KA_MODE_NEXT || a == KA_MODE_PREV) {
		mode_step(a == KA_MODE_NEXT ? 1 : -1);
	} else if (a == KA_ANIM_NEXT || a == KA_ANIM_PREV) {
		media_anim_step(a == KA_ANIM_NEXT ? 1 : -1);
		if (page == PAGE_STATUS)
			set_page(PAGE_CLOCK, 0);
	} else if (a == KA_HOUR12 || a == KA_COLOUR) {
		option_step(a == KA_COLOUR);
#if BT
	} else if (a == KA_PLAY) {
		avrcp_key(BT_RC_PLAY, "play");
	} else if (a == KA_PAUSE) {
		avrcp_key(BT_RC_PAUSE, "pause");
	} else if (a == KA_NEXT) {
		avrcp_key(BT_RC_NEXT, "next");
	} else if (a == KA_PREV) {
		avrcp_key(BT_RC_PREV, "previous");
#endif
	}
}

static void bat_timer(int id, void *arg)
{
	(void)id;
	(void)arg;
	bright_tick();
	bat_sample();
	if (page == PAGE_OFF && !bat_charger()) {
		log_printf("power: charger unplugged in offline charge: power off (the "
			   "vendor resets and app_power_on_check then powers off)");
#if BT
		bt_stop("charger unplugged");	/* a radio started on the charge page */
#endif
#if CTRL_OWN
		own_stop("charger unplugged");
#endif
		power_off_now();
	}
}

/* ---- bring up ------------------------------------------------------------------ */

void clock_boot(void)
{
	struct caltime t;
	uint32_t raw[3], s;

	keys_init();
	bat_init();
	edge_timer = frame_id = -1;
	edge_report = sw_aligned = 0;
	rtc_boot();
	if (rtc_seconds(&s, &t, raw))
		sw_set(s, uptime_us());	/* where in the RTC's second: found after the self tests */
	bright = bright_now(settings_get());
	boot_rtc_ms = uptime_ms();
}

void clock_start(uint32_t ok)
{
	struct caltime t;
	uint32_t raw[3], s, prev = rtc_prev_s, had = rtc_prev_valid, ms;
	char w[24];

	tests_ok = ok;
	ms = uptime_ms() - boot_rtc_ms;
	if (rtc_seconds(&s, &t, raw)) {
		cal_format(w, sizeof(w), &t);
		log_printf("rtc: %lu ms after the boot reading: %s, advanced %ld s%s", ms, w,
			   had ? (long)(s - prev) : 0L,
			   had && s == prev ? " (RTC NOT advancing?)" : "");
		if (!had || s != prev)
			sw_set(s, uptime_us());
	} else {
		log_printf("rtc: %lu ms after the boot reading: no valid time (regs 0-2 "
			   "%04lx %04lx %04lx): clock shows --:-- until \"@@TBX TIME\"",
			   ms, raw[0], raw[1], raw[2]);
	}
	ev_register(EV_FRAME, on_frame);
	ev_register(EV_KEY, on_key);
	ev_register(EV_POWER, on_power);
	keys_start(EV_KEY);
	ms = until_next(FRAME_PERIOD_US);
	frame_due_us = uptime_us() + ms;
	frame_id = timer_start(ms, FRAME_PERIOD_US, frame_timer, 0);
	timer_start(BAT_PERIOD_US, BAT_PERIOD_US, bat_timer, 0);
	timer_start(RTC_SYNC_US, RTC_SYNC_US, rtc_sync, 0);
	frames_align();
	edge_begin();		/* the RTC's tick, so the seconds start with it */
	upd_set_cmd_handler(cmd_handle);
	volume_set_overlay(volume_overlay);
	settings_start();
	set_page(PAGE_BOOT, BOOT_PAGE_MS);
	log_printf("clock: keys: code %u status page (held 2 s alarm menu, 6 s pairing), %u "
		   "brightness up, %u down, %u held 2 s power off; %u next / long previous mode, "
		   "%u next / long previous animation, %u 12/24 h / long clock colour; host "
		   "commands on (@@TBX TIME/GETTIME/KEYLOG/STATUS/FILES/PLAY/MODE/SETTINGS/TONE/"
		   "BEEP/VOLUME/AUDIO/KEYCLICK/ALARM)",
		   KEY_STATUS, KEY_BRIGHT_UP, KEY_BRIGHT_DOWN, KEY_POWER, KEY_MODE, KEY_ANIM,
		   KEY_OPTIONS);
}

void clock_settings_changed(void)
{
	const struct settings *s = settings_get();

	if (bright_now(s) != bright)
		bright_apply(bright_now(s));
	if (s->mode != media_mode())
		media_set_mode(s->mode, "settings reset");
	volume_set(s->volume, VOL_RESET);	/* the phone follows (AVRCP), no overlay */
#if BT
	vis_update();		/* the music display may have changed (SETTINGS LOAD) */
#endif
	sent = 0;
}

void clock_alarm_screen(uint32_t on)
{
	sent = 0;
	if (page != PAGE_OFF || on == alarm_lit)
		return;
	alarm_lit = on;
	if (on) {
		/* the boot order of main.c: GPIO15 low (as after a reset) while
		 * GPIO13 goes high, UART2 open, GPIO15 high, the GD32's boot wait,
		 * brightness, orientation, display on */
		log_printf("clock: display on for the alarm (charge-off page)");
		screen_gpio15_low();
		screen_power_on();
		screen_wait_ready();
		screen_cmd(1, clock_bright_pct());
		screen_cmd(4, 0);
		screen_cmd(2, 1);
	} else {
		log_printf("clock: display off again (charge-off page)");
		screen_power_down(100);
		screen_supply_off();
	}
}

const char *clock_page_name(void)
{
	return page == PAGE_CLOCK ? media_mode_name(media_mode()) : page_names[page];
}

void clock_heartbeat(void)
{
	struct bat_state b;
	struct keys_state k;
	struct ana_stats a;
	struct caltime t;
	char w[24];

	bat_get(&b);
	keys_get(&k);
	ana_get_stats(&a);
	if (clock_now(&t))
		cal_format(w, sizeof(w), &t);
	else
		fmt_snprintf(w, sizeof(w), "none");
	log_printf("hb: bat %lu mV (raw %lu) %lu %% level %lu%s, charger %lu, charging "
		   "%lu, aux %lu mV; adc timeouts %lu", b.mv, b.raw, b.pct, b.level9,
		   b.mv < board_sys[BOARD_SYS_MIN_START] ? " LOW" : "", b.charger,
		   b.charging, b.aux_mv, adc_timeouts());
	log_printf("hb: keys adc %lu mV raw %lu class %ld, onoff %lu, events %lu, learn "
		   "%lu s; page %s, bright %lu %%, time %s; ana reads %lu writes %lu "
		   "timeouts %lu errors %lu wait max %lu us", k.mv, k.raw,
		   k.code == KEY_NONE ? -1L : (long)k.code, k.onoff, k.events,
		   k.learn_ms_left / 1000, clock_page_name(), clock_bright_pct(), w,
		   a.reads, a.writes, a.timeouts, a.write_errors, a.max_wait_us);
	media_heartbeat();
	audio_heartbeat();
}
