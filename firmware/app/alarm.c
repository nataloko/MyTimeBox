/*
 * alarm.c: the alarms (plan 12, analysis/app/12-alarm-plan.md, README
 * "Alarms"). Ten alarms in the settings (version 6: two; plan 24, version 12:
 * ten, each in use or free, with its own snooze; store.c), the ring,
 * the alarm menu on the keys, the host commands "@@TBX ALARM ...". Linked
 * into the upper code region in both builds (build.sh, timebox.ld).
 *
 * Trigger (3.2): every 250 ms (alarm_tick, from clock.c's frame timer); with a valid time only (clock_now), an
 * alarm that is on rings when the current minute is its minute and the
 * weekday is one of its days (0: any day, once). Each alarm remembers the
 * minute it last rang (since 2000, RAM), so the same minute never rings it
 * twice: a time set back over it or an RTC resync across it does not ring
 * again; a jump forward over the minute does not ring it late, and a
 * minute the unit was off or had no valid time is not rung later. A once
 * alarm turns itself off when it rings (saved). Two alarms at the same
 * minute ring once (the lower number); an alarm due while one rings is
 * counted as rung by it; one due during the pause of another rings, and
 * the paused one keeps its place: its pause goes on when the new ring is
 * over (it rings at once if its time came meanwhile). One such interrupted
 * pause is kept: when a third alarm interrupts a pause while one is kept,
 * the kept one ends (logged as missed; plan 24). Turning an alarm off (the
 * menu, ALARM OFF) or freeing it (ALARM CLEAR) ends its ring or pause.
 * A reboot loses the ring (RAM only); if the unit is up again within the
 * alarm minute, the alarm rings again (a crash must not silence it).
 *
 * Ring (3.3, D3 to D5, D8): the alarm's sound looped (plan 16 D6: a sound
 * with a gapless tag loops inside the player, voice_ring; any other, or a
 * stream that ended, is restarted when the player is idle; a sound is a
 * VOICE prompt). Plan 18 R2, R3: the radio stays on for the ring, so the
 * phone and the app keep the unit (the app can snooze or stop it). At the
 * ring start the animation index is released (media_hold_alarm, back
 * when the ring stops or pauses) and the sound playing stopped with its
 * ring memory freed at once (audio_release: a music stream's buffers go
 * with it, and a ring memory held between them and the rest would split
 * the heap). If the phone streams, it is paused (AVRCP, as the play key)
 * and the sound starts at once: its media packets are dropped while the
 * sink is closed, its A2DP and AVRCP stay, and while the alarm rings a new
 * stream start is refused (bt_host.c). Then, if the largest free block of
 * the heap holds the MP3 source (MP3_SRC_HEAP, for a sound), the audio
 * ring and RING_MARGIN, the sound plays beside the radio; if not, the radio is paused for the
 * ring as before plan 18 (bt_host_pause; bt_host_resume when the ring
 * stops or pauses, D7 then pages the phone). Each path is logged. Music
 * is not resumed after the ring (R5). While an update link is up the
 * radio stays and the beep rings. If
 * the prompt does not start, or VOICE's background checksum is BAD
 * (plan 15: a damaged or half written VOICE), beep 3 is played for the
 * rest of that ring.
 * The volume ramps from 10 % of the alarm's volume to it over
 * ALARM_RAMP_MS through the player's digital gain only (audio_set_volume:
 * no settings change, no AVRCP message); the music volume comes back at
 * the end. A ring lasts ALARM_RING_MS; unanswered it pauses 5, 5, 10, 10
 * min (plan 16 D1) and rings again, ALARM_RINGS rings in all. The clock key snoozes:
 * a pause of the alarm's snooze minutes (plan 24; 9 by default); a snooze is not
 * counted as unanswered and starts the count of unanswered rings afresh (so a snoozed
 * alarm always rings again); ALARM SNOOZE does the same from the app (plan 18 R4). Plan
 * 24: a snooze reads the alarm's snooze minutes and times as they are at that moment
 * (a change while it rings counts at once); the snoozes used are counted for the ring
 * sequence (kept through its pauses, not reset by such a change); with the snooze off,
 * or its times used up, the clock key stops the ring as any other key and ALARM SNOOZE
 * replies "err nosnooze".
 * Any other key, ALARM STOP, an update link opening (bt_upd.c) or a power
 * off ends it; during a pause the first press of any key but the clock
 * key ends it and does nothing else (as the stock), and the clock face's
 * alarm dot blinks. The picture (alarm_draw): the time flashing, the alarm
 * number in red 3x5 digits in the dark half of each flash (plan 24; until then dots in
 * row 15, which counted to 2 only); on the charge-off page clock.c switches the
 * display on for each ring and off for the pauses.
 *
 * Holiday (plan 21): one period in the settings, from to to (days since
 * 2000-01-01, both included) for the alarms of its mask. On those days the
 * alarms do not trigger (a once alarm stays on and rings on the first
 * matching minute after it); a ring that is snoozed or pausing when the
 * period starts goes on; a period that is over clears itself at the first
 * tick with a valid time (saved with the alarms). While it covers today the
 * alarm lines say holiday=<last day>, the next alarm skips it and the clock
 * face's alarm dot is not shown for an alarm it pauses.
 *
 * Menu (3.4, D6, D7): the clock key held 2 s. Top: AL1 .. AL10, CLK (minus,
 * plus), the clock key enters, the sun key leaves. An alarm: on / off,
 * hour (blinking), minute, days (the four choices of D2, a row of 7
 * pixels Monday first), sound (0 is the beep "B"; preview at a low
 * volume), volume (number and bar, preview at that volume). The clock key
 * confirms a field, which is applied at once (saved by settings.c), and
 * goes to the next; the sun key goes back to the top without the field;
 * a change confirmed on a free alarm puts it in use with the default snooze
 * (plan 24; the snooze is set in the app only);
 * ALARM_MENU_MS without a key closes the menu. CLK: hour, minute; the
 * second confirm writes the RTC (seconds 0, the date kept, or 2026-01-01
 * without a valid time). A VOICE preview needs the radio off: with the
 * radio on the beep previews instead (stopping the radio for a preview
 * would drop the phone); no preview while a stream plays.
 *
 * Arguments of %lu are cast to unsigned long (the same source runs on the
 * host in test/host_alarm.c, host_cmd.c and host_bt.c).
 */
#include "app.h"
#include "drivers.h"
#include "audio.h"
#include "mp3src.h"
#if BT
#include "bt_host.h"
#define RADIO_ON()  bt_radio_on()
#define STREAMING() bt_host_streaming()
#define UPD_LINK()  (bt_upd_state() != BT_UPD_OFF)
#define PHONE_STREAM(op) bt_host_ring_stream(op)
#else
#define RADIO_ON()  0
#define STREAMING() 0
#define UPD_LINK()  0
#define PHONE_STREAM(op) 0U
#endif

#define UL(x) ((unsigned long)(x))
#define BEEP_ALARM   3U			/* audio_beeps[3] "alarm" */
#define PREVIEW_VOL  28U		/* the sound field previews this quietly (10 before plan 17) */
#define RTC_WAIT_US  2000000U		/* the analog bus wait of rtc.c */
#define RTC_ALM_ON   0x2000U		/* bit 13 of RTC registers 3..5 (FUN_0022e99e) */
#define DAY_S        86400U
#define RING_HEAP    (AUDIO_RING_BLOCKS * AUDIO_BLOCK_BYTES + HEAP_HDR)	/* audio.c's ring */
#define RING_MARGIN  512U		/* plan 18 R2: left free beside the sound */

enum { R_IDLE, R_RING, R_PAUSE };
enum { F_ON, F_HOUR, F_MIN, F_DAYS, F_SOUND, F_VOL, F_COUNT };
enum { C_BLACK, C_WHITE, C_GREEN, C_GREY };

/* D2: every day, Monday to Friday, Saturday and Sunday, once */
static const uint8_t day_choices[4] = { 0x7F, 0x1F, 0x60, 0 };
static const char *const day_names[4] = { "ALL", "M-F", "S-S", "ONCE" };
static const uint8_t menu_pal[4][3] = { { 0, 0, 0 }, { 255, 255, 255 }, { 0, 255, 0 },
					{ 40, 40, 40 } };
/* 3x5 letters of the menu, bit 2 = left column */
static const char letter_set[] = "ABCDEFKLMNOSVY";
static const uint8_t letters[14][5] = {
	{ 2, 5, 7, 5, 5 }, { 6, 5, 6, 5, 6 }, { 7, 4, 4, 4, 7 }, { 6, 5, 5, 5, 6 },
	{ 7, 4, 6, 4, 7 }, { 7, 4, 6, 4, 4 }, { 5, 5, 6, 5, 5 }, { 4, 4, 4, 4, 7 },
	{ 5, 7, 7, 5, 5 }, { 7, 5, 5, 5, 5 }, { 7, 5, 5, 5, 7 }, { 7, 4, 7, 1, 7 },
	{ 5, 5, 5, 5, 2 }, { 5, 5, 2, 2, 2 },
};

static struct {
	uint8_t state, n;		/* R_*, the alarm (0..ALARMS - 1) */
	uint8_t missed;			/* unanswered rings since the start or the last snooze */
	uint8_t snoozed;		/* plan 24: snoozes in this ring sequence */
	uint8_t radio;			/* the radio was stopped for this ring */
	uint8_t resume;			/* the radio is started again once audio is idle */
	uint8_t beep;			/* the prompt failed: the beep for the rest of the ring */
	uint32_t t0, until;		/* uptime ms: this ring began; the ring or the pause ends */
} rg;
/* the pause of an alarm another one's ring interrupted: it goes on after that ring */
static struct {
	uint8_t on, n, missed, snoozed;
	uint32_t until;
} held;
static uint32_t fired[ALARMS];		/* minute since 2000 + 1 the alarm last rang, 0 never */

static struct {
	uint8_t open, item, level, field, preview;
	uint8_t hour, min;		/* CLK: the time being set */
	struct alarm_rec w;		/* the alarm being set */
	uint32_t key_ms;
} mn;

/* ---- pure ------------------------------------------------------------------------- */

uint32_t alarm_due(const struct alarm_rec *a, const struct caltime *t)
{
	return a->on && a->hour == t->hour && a->min == t->min &&
	       (!a->days || (a->days >> (t->wday + 6U) % 7U & 1U));
}

uint32_t alarm_ramp(uint32_t vol, uint32_t ms)
{
	uint32_t lo = vol / 10U;

	if (ms >= ALARM_RAMP_MS)
		return vol;
	return lo + (vol - lo) * ms / ALARM_RAMP_MS;
}

uint32_t alarm_pause_ms(uint32_t missed)
{
	/* plan 16 D1: the pause after the 1st .. 4th unanswered ring, in minutes */
	static const uint8_t pause_min[ALARM_RINGS - 1] = { 5, 5, 10, 10 };

	return missed >= 1 && missed < ALARM_RINGS ? pause_min[missed - 1] * 60000U : 0;
}

uint32_t alarm_days_step(uint32_t days, uint32_t up)
{
	uint32_t i;

	for (i = 0; i < 4 && day_choices[i] != days; i++)
		;
	if (i == 4)
		i = up ? 3 : 0;		/* another mask (host command): plus gives every day */
	return day_choices[(i + (up ? 1 : 3)) % 4];
}

/* plan 21: days since 2000-01-01 of a time; the holiday covers alarm i on that day; it is over */
uint32_t holiday_day(const struct caltime *t)
{
	return cal_to_seconds(t) / DAY_S;
}

uint32_t holiday_hits(const struct settings *s, uint32_t i, uint32_t day)
{
	return s->holiday_from && day >= s->holiday_from && day <= s->holiday_to &&
	       (s->holiday_mask >> i & 1U);
}

uint32_t holiday_over(const struct settings *s, uint32_t day)
{
	return s->holiday_from && day > s->holiday_to;
}

/* hs: the settings whose holiday days are skipped, or NULL */
static uint32_t next_alarm(const struct settings *hs, const struct alarm_rec *a, uint32_t now_s,
			   uint32_t *at_s)
{
	struct caltime t;
	uint32_t i, d, tries, found, at = 0, best = 0, best_at = 0, day0 = now_s / DAY_S;

	for (i = 0; i < ALARMS; i++) {
		if (!a[i].on)
			continue;
		found = 0;
		for (d = tries = 0; tries < 8 && !found; d++, tries++) {
			if (hs && holiday_hits(hs, i, day0 + d)) {
				d = hs->holiday_to - day0;	/* on to the day after it */
				tries--;
				continue;
			}
			at = (day0 + d) * DAY_S + a[i].hour * 3600U + a[i].min * 60U;
			if (at / 60U <= now_s / 60U)
				continue;
			cal_from_seconds(at, &t);
			found = alarm_due(&a[i], &t);
		}
		if (found && (!best || at < best_at)) {
			best = i + 1;
			best_at = at;
		}
	}
	*at_s = best_at;
	return best;
}

uint32_t alarm_next(const struct alarm_rec *a, uint32_t now_s, uint32_t *at_s)
{
	return next_alarm(0, a, now_s, at_s);
}

uint32_t alarm_next_h(const struct settings *s, uint32_t now_s, uint32_t *at_s)
{
	return next_alarm(s, s->alarm, now_s, at_s);
}

/* ---- the ring ----------------------------------------------------------------------- */

static const struct alarm_rec *rec(uint32_t i)
{
	return &settings_get()->alarm[i];
}

static void set_rec(uint32_t i, const struct alarm_rec *r, const char *why)
{
	struct settings s = *settings_get();

	s.alarm[i] = *r;
	settings_update(&s, why);
}

/* plan 15: sound n (1..count) plays the list's entry n; a saved sound above the count
 * plays the list's default (the alarm stays on) */
static uint32_t sound_entry(uint32_t snd)
{
	const struct voice_sounds *l = voice_sounds();

	return l->entry[(snd >= 1 && snd <= l->n ? snd : l->def) - 1];
}

static void play(void)
{
	uint32_t snd = rec(rg.n)->sound;
	int r;

	if (snd && !rg.beep && voice_sum_state()[0] == 'B') {
		/* plan 15 review M1a: VOICE's data does not match its sum32 (a write
		 * that stopped, a damaged chip): no MP3 from it. While the check is
		 * pending the sound plays. ("BAD" is the only state starting with B) */
		rg.beep = 1;
		log_printf("alarm: sound %lu: VOICE's checksum is BAD: the beep instead", UL(snd));
	}
	if (snd && !rg.beep) {
		r = voice_ring(sound_entry(snd));
		if (r > 0)
			log_printf("alarm: sound %lu (voice %lu) loops gapless", UL(snd),
				   UL(sound_entry(snd)));
		if (r >= 0)
			return;
		rg.beep = 1;
		log_printf("alarm: sound %lu (voice %lu) did not start (%d): the beep instead",
			   UL(snd), UL(sound_entry(snd)), r);
	}
	audio_beep(BEEP_ALARM);
}

/* plan 18 R2, R3: the sound with the radio on when the heap has room for it,
 * else the radio paused for the ring (D3) */
static void start(void)
{
#if BT
	struct heap_stats h;
	struct audio_status st;
	uint32_t need = RING_MARGIN, shortm;

	if (RADIO_ON() && !UPD_LINK()) {
		if (rec(rg.n)->sound && !rg.beep)
			need += MP3_SRC_HEAP;
		audio_get_status(&st);
		if (st.state == AUDIO_IDLE)
			need += RING_HEAP;
		mem_stats(&h);
		shortm = h.largest < need;
		log_printf("alarm: %s (largest free %lu, need %lu)", shortm ?
			   "radio paused for the ring: short of memory" : "ring with the radio on",
			   UL(h.largest), UL(need));
		if (shortm)
			rg.radio = (uint8_t)bt_host_pause("alarm");
	}
#endif
	play();
}

/* the sound off, the music volume back; the radio again unless radio = 0 */
static void quiet(uint32_t radio)
{
	audio_stop();
	audio_set_volume(settings_get()->volume);
	clock_alarm_screen(0);
	media_hold_alarm(0);
	/* not at once: the radio's 22,000 byte heap needs the audio ring
	 * (8 KiB) freed, which audio.c does 2 s after the sound drained; the
	 * ring sits in the room the radio left, so before that the start fails
	 * ("no room in the heap", unit 1 2026-11-14 in animation mode).
	 * alarm_tick starts it once audio is idle */
	if (rg.radio && radio)
		rg.resume = 1;	/* set only: a stop after a snooze keeps the start the snooze asked for */
	rg.radio = 0;
}

/* the radio again after a ring, once audio is idle (the ring memory freed) */
static void resume_radio(void)
{
#if BT
	struct audio_status st;

	if (!rg.resume)
		return;
	audio_get_status(&st);
	if (st.state != AUDIO_IDLE)
		return;
	rg.resume = 0;
	bt_host_resume("alarm over");
#endif
}

static void menu_close(const char *why);

static void ring(uint32_t n, uint32_t fresh, const char *why)
{
	const struct alarm_rec *a = rec(n);
	uint32_t now = uptime_ms();

	menu_close("an alarm rings");
	if (rg.resume) {		/* the radio is still off from the last ring */
		rg.resume = 0;
		rg.radio = 1;
	}
	if (fresh)
		rg.missed = rg.snoozed = 0;
	rg.state = R_RING;
	rg.n = (uint8_t)n;
	rg.beep = 0;
	rg.t0 = now;
	rg.until = now + ALARM_RING_MS;
	log_printf("alarm: %lu rings (%s): sound %u, volume %u, %lu unanswered so far", UL(n + 1), why,
		   a->sound, a->vol, UL(rg.missed));
	if (a->sound && UPD_LINK()) {
		rg.beep = 1;	/* the tune would stop the radio and break the update */
		log_printf("alarm: an update link is up: the beep, the radio stays on");
	}
	clock_alarm_screen(1);
	media_hold_alarm(1);		/* plan 18 R2: the animation index's heap for the sound */
	audio_release();		/* a tone, a prompt, the music: stopped, all their memory freed */
	audio_set_volume(alarm_ramp(a->vol, 0));
	if (RADIO_ON() && !UPD_LINK())
		(void)PHONE_STREAM(BT_RS_PAUSE);	/* the phone paused; its packets dropped meanwhile */
	start();
}

static void pause_for(uint32_t ms, const char *why)
{
	quiet(1);
	rg.state = R_PAUSE;
	rg.until = uptime_ms() + ms;
	log_printf("alarm: %lu %s: rings again in %lu min", UL(rg.n + 1), why, UL(ms / 60000U));
}

/* the ring sequence of rg and the kept pause of held change places (held.on unchanged) */
static void swap_held(void)
{
	uint8_t n = rg.n, missed = rg.missed, snoozed = rg.snoozed;
	uint32_t until = rg.until;

	rg.n = held.n;
	rg.missed = held.missed;
	rg.snoozed = held.snoozed;
	rg.until = held.until;
	held.n = n;
	held.missed = missed;
	held.snoozed = snoozed;
	held.until = until;
}

static void end(const char *why, uint32_t radio)
{
	quiet(radio);
	log_printf("alarm: %lu over (%s)", UL(rg.n + 1), why);
	rg.state = R_IDLE;
	if (!held.on || !radio)
		return;
	/* the interrupted pause goes on (the tick rings it if its time came) */
	held.on = 0;
	rg.state = R_PAUSE;
	swap_held();
	log_printf("alarm: %lu: its pause goes on", UL(rg.n + 1));
}

enum { SZ_NONE, SZ_DONE, SZ_NOSNOOZE };

/* the clock key or ALARM SNOOZE: SZ_DONE a ring was snoozed, SZ_NOSNOOZE one rings but its
 * snooze is off or used up (plan 24), SZ_NONE nothing rings */
static uint32_t snooze(void)
{
	uint32_t mins, times;

	if (rg.state != R_RING)
		return SZ_NONE;
	/* plan 24 review: the alarm's snooze as it is now (a change from the app while it rings
	 * counts at once, so the app's "k left" and the clock key agree); the count stays */
	mins = rec(rg.n)->snooze;
	times = alarm_times(rec(rg.n));
	if (!mins || (times && rg.snoozed >= times))
		return SZ_NOSNOOZE;
	rg.missed = 0;
	rg.snoozed++;
	pause_for(mins * 60000U, "snoozed");
	if (times)
		log_printf("alarm: %lu: snooze %lu of %lu", UL(rg.n + 1), UL(rg.snoozed), UL(times));
	return SZ_DONE;
}

uint32_t alarm_stop(const char *why)
{
	if (rg.state == R_IDLE)
		return 0;
	end(why, 1);
	return 1;
}

void alarm_off(const char *why)
{
	menu_close(why);
	held.on = 0;
	rg.resume = 0;			/* a power off or an update link: no radio start */
	if (rg.state != R_IDLE)
		end(why, 0);
}

/* alarm n was turned off: its ring, pause or interrupted pause ends */
static void turned_off(uint32_t n)
{
	if (held.on && held.n == n) {
		held.on = 0;
		log_printf("alarm: %lu turned off: its pause is over", UL(n + 1));
	}
	if (rg.state != R_IDLE && rg.n == n && !rec(n)->on)
		alarm_stop("turned off");
}

uint32_t alarm_paused(void)
{
	return rg.state == R_PAUSE;
}

uint32_t alarm_ringing(void)
{
	return rg.state == R_RING;
}

/* alarm i is on and the holiday covers today (no valid time: not) */
static uint32_t on_holiday(uint32_t i)
{
	struct caltime t;

	return rec(i)->on && clock_now(&t) && holiday_hits(settings_get(), i, holiday_day(&t));
}

uint32_t alarm_armed(void)
{
	uint32_t i;

	for (i = 0; i < ALARMS; i++)
		if (rec(i)->on && !on_holiday(i))
			return 1;
	return 0;
}

/* a loaded record (settings LOAD) turned alarms off: a ring or pause of one ends */
void alarm_settings_changed(void)
{
	uint32_t i;

	for (i = 0; i < ALARMS; i++)
		if (!rec(i)->on)
			turned_off(i);
}

/* a period that is over clears itself, once (saved with the alarms) */
static void holiday_expire(const struct caltime *t)
{
	struct settings s = *settings_get();

	if (!holiday_over(&s, holiday_day(t)))
		return;
	s.holiday_from = s.holiday_to = 0;
	s.holiday_mask = HOLIDAY_ALL;
	settings_update(&s, "alarm: the holiday is over");
}

/* alarms due now (bits); once alarms off; the lowest rings unless one rings */
static void trigger(const struct caltime *t)
{
	struct alarm_rec r;
	uint32_t i, m = cal_to_seconds(t) / 60U + 1U, hit = 0;

	for (i = 0; i < ALARMS; i++)
		if (alarm_due(rec(i), t) && !holiday_hits(settings_get(), i, holiday_day(t)) &&
		    fired[i] != m) {
			fired[i] = m;
			hit |= 1U << i;
		}
	if (!hit)
		return;
	for (i = 0; i < ALARMS; i++)
		if (hit >> i & 1 && !rec(i)->days) {
			r = *rec(i);
			r.on = 0;
			set_rec(i, &r, "alarm: a once alarm rang");
		}
	for (i = 0; !(hit >> i & 1); i++)
		;
	if (rg.state == R_RING) {
		log_printf("alarm: %lu due while %lu rings: counted as rung", UL(i + 1),
			   UL(rg.n + 1));
		return;
	}
	if (held.on && held.n == i)
		held.on = 0;		/* its own next ring starts afresh */
	if (rg.state == R_PAUSE && rg.n != i) {
		/* plan 24: one interrupted pause is kept; a second one would need keeping: the
		 * kept one ends */
		if (held.on)
			log_printf("alarm: %lu: its pause is over, missed (one interrupted pause is kept: "
				   "%lu's)", UL(held.n + 1), UL(rg.n + 1));
		held.on = 1;
		swap_held();
		log_printf("alarm: %lu due during the pause of %lu: that pause goes on after it",
			   UL(i + 1), UL(held.n + 1));
	}
	ring(i, 1, "its time");
}

void alarm_tick(void)
{
	struct caltime t;
	uint32_t now = uptime_ms(), ms;

	resume_radio();
	if (rg.state == R_PAUSE && held.on && (int32_t)(held.until - rg.until) < 0)
		swap_held();	/* both paused (the new one snoozed): the earlier pause is the one that runs */
	if (clock_now(&t)) {
		holiday_expire(&t);
		trigger(&t);
	}
	if (rg.state == R_RING) {
		if ((int32_t)(now - rg.until) >= 0) {
			rg.missed++;
			ms = alarm_pause_ms(rg.missed);
			if (ms)
				pause_for(ms, "not answered");
			else
				end("not answered", 1);
		} else {
			audio_set_volume(alarm_ramp(rec(rg.n)->vol, now - rg.t0));
			if (!audio_busy())
				play();
		}
	} else if (rg.state == R_PAUSE && (int32_t)(now - rg.until) >= 0) {
		ring(rg.n, 0, "after a pause");
	}
	if (mn.open && now - mn.key_ms >= ALARM_MENU_MS)
		menu_close("no key for 20 s");
	if (mn.preview && !audio_busy()) {
		mn.preview = 0;
		audio_set_volume(settings_get()->volume);
	}
}

/* ---- the menu ------------------------------------------------------------------------- */

uint32_t alarm_menu_open(void)
{
	return mn.open;
}

static void preview_stop(void)
{
	if (!mn.preview)
		return;
	mn.preview = 0;
	audio_stop();
	audio_set_volume(settings_get()->volume);
}

static void menu_close(const char *why)
{
	if (!mn.open)
		return;
	preview_stop();
	mn.open = 0;
	log_printf("alarm: menu closed (%s)", why);
}

static void preview(uint32_t vol)
{
	if (STREAMING())
		return;
	audio_set_volume(vol);
	mn.preview = 1;
	if (mn.w.sound && !RADIO_ON() && !voice_play(sound_entry(mn.w.sound)))
		return;
	audio_beep(BEEP_ALARM);
}

/* CLK confirmed: the RTC as "@@TBX TIME" writes it, seconds 0, the date kept */
static void set_clock(void)
{
	struct caltime t, got;
	uint32_t raw[3], want;
	uint64_t at;
	char w[24];

	if (!clock_now(&t)) {
		memset(&t, 0, sizeof(t));
		t.year = 2026;
		t.month = 1;
		t.day = 1;
	}
	t.hour = mn.hour;
	t.min = mn.min;
	t.sec = 0;
	want = cal_to_seconds(&t);
	cal_from_seconds(want, &t);	/* the weekday */
	cal_format(w, sizeof(w), &t);
	at = uptime_us();
	if (!rtc_write(&t) || !rtc_read(&got, raw) || !cal_valid(&got) ||
	    cal_to_seconds(&got) - want > 2U) {
		log_printf("alarm: clock %s NOT set: the RTC did not take it (regs 0-2 %04lx "
			   "%04lx %04lx)", w, UL(raw[0]), UL(raw[1]), UL(raw[2]));
		return;
	}
	clock_set_time(&t, at);
	log_printf("alarm: clock set with the keys to %s", w);
}

static void enter(void)
{
	struct caltime t;

	mn.level = 1;
	mn.field = 0;
	if (mn.item < ALARMS) {
		mn.w = *rec(mn.item);
		return;
	}
	if (!clock_now(&t))
		t.hour = t.min = 0;
	mn.hour = t.hour;
	mn.min = t.min;
}

static void confirm(void)
{
	char why[16];

	preview_stop();
	if (mn.item == ALARMS) {
		if (mn.field++)
			set_clock();
	} else {
		if (!alarm_used(&mn.w) && memcmp(&mn.w, rec(mn.item), sizeof(mn.w))) {
			mn.w.use = ALARM_USED;	/* plan 24: a free alarm edited on the device is in use */
			mn.w.snooze = ALARM_SNOOZE_DEFAULT;
		}
		fmt_snprintf(why, sizeof(why), "key: alarm %u", (unsigned)(mn.item + 1));
		set_rec(mn.item, &mn.w, why);
		if (!mn.w.on)
			turned_off(mn.item);
		mn.field++;
	}
	if (mn.field >= (mn.item == ALARMS ? 2 : F_COUNT))
		mn.level = 0;
}

static uint32_t wrap(uint32_t v, uint32_t n, uint32_t up)
{
	return (v + (up ? 1 : n - 1)) % n;
}

static void change(uint32_t up)
{
	struct alarm_rec *w = &mn.w;

	if (mn.item == ALARMS) {
		if (mn.field)
			mn.min = (uint8_t)wrap(mn.min, 60, up);
		else
			mn.hour = (uint8_t)wrap(mn.hour, 24, up);
	} else if (mn.field == F_ON) {
		w->on = !w->on;
	} else if (mn.field == F_HOUR) {
		w->hour = (uint8_t)wrap(w->hour, 24, up);
	} else if (mn.field == F_MIN) {
		w->min = (uint8_t)wrap(w->min, 60, up);
	} else if (mn.field == F_DAYS) {
		w->days = (uint8_t)alarm_days_step(w->days, up);
	} else if (mn.field == F_SOUND) {
		w->sound = (uint8_t)wrap(w->sound, voice_sounds()->n + 1U, up);
		preview(PREVIEW_VOL);
	} else {
		w->vol = (uint8_t)vol_key_step(w->vol, up);
		preview(w->vol);
	}
}

void alarm_key(uint32_t a)
{
	uint32_t z = a == KA_SNOOZE ? snooze() : SZ_NONE;

	if (z == SZ_DONE) {
	} else if (z == SZ_NOSNOOZE) {
		alarm_stop("clock key, no snooze left");	/* plan 24: as any other key */
	} else if (a == KA_ALARM_STOP) {
		alarm_stop("key");
	} else if (a == KA_PAIR) {
		menu_close("pairing mode");
	} else if (a == KA_MENU && rg.state != R_RING && !mn.open) {
		memset(&mn, 0, sizeof(mn));
		mn.open = 1;
		mn.key_ms = uptime_ms();
		log_printf("alarm: menu open");
	} else if (mn.open && a >= KA_MENU_MINUS && a <= KA_MENU_BACK) {
		mn.key_ms = uptime_ms();
		if (a == KA_MENU_BACK) {
			preview_stop();
			if (mn.level)
				mn.level = 0;
			else
				menu_close("sun key");
		} else if (a == KA_MENU_OK) {
			if (mn.level)
				confirm();
			else
				enter();
		} else if (mn.level) {
			change(a == KA_MENU_PLUS);
		} else {
			mn.item = (uint8_t)wrap(mn.item, ALARMS + 1, a == KA_MENU_PLUS);
		}
	}
}

/* ---- pictures ------------------------------------------------------------------------- */

/* 3x5 text at x, y: digits, '-', ' ' and letter_set */
static void text(uint8_t *pix, uint32_t x, uint32_t y, const char *s, uint8_t c)
{
	uint32_t i, r, k;

	for (; *s; s++, x += 4) {
		if (*s >= '0' && *s <= '9') {
			face_put3x5(pix, x, y, (uint32_t)(*s - '0'), c);
		} else if (*s == '-') {
			face_put3x5(pix, x, y, 10, c);
		} else {
			for (i = 0; letter_set[i] && letter_set[i] != *s; i++)
				;
			if (!letter_set[i])
				continue;
			for (r = 0; r < 5; r++)
				for (k = 0; k < 3; k++)
					if (letters[i][r] >> (2 - k) & 1)
						pix[(y + r) * 16 + x + k] = c;
		}
	}
}

static void centred(uint8_t *pix, uint32_t y, const char *s, uint8_t c)
{
	uint32_t n = strlen(s);

	text(pix, (16 - (4 * n - 1)) / 2, y, s, c);
}

/* hh mm in 3x5 at y 9: x 0, 4 and 9, 13; hide 1 the hour, 2 the minute */
static void time4(uint8_t *pix, uint32_t h, uint32_t m, uint32_t hide, uint8_t c)
{
	if (hide != 1) {
		face_put3x5(pix, 0, 9, h / 10U, c);
		face_put3x5(pix, 4, 9, h % 10U, c);
	}
	if (hide != 2) {
		face_put3x5(pix, 9, 9, m / 10U, c);
		face_put3x5(pix, 13, 9, m % 10U, c);
	}
}

static void draw_ring(uint8_t *pix, uint8_t (*pal)[3], uint32_t ms)
{
	struct caltime t;
	uint32_t have = clock_now(&t);
	char b[4];

	face_clock(pix, pal, have ? &t : 0, 0);
	if (ms % 1000U >= 500U)
		memset(pix, 0, 15 * 16);	/* the time flashes */
	memset(pix + 15 * 16, 0, 16);
	pal[3][0] = 255;
	pal[3][1] = 0;
	pal[3][2] = 0;
	/* plan 24: the alarm number in red 3x5 digits in the dark half (the dots of plan 12
	 * counted to 2 only) */
	if (ms % 1000U >= 500U) {
		fmt_snprintf(b, sizeof(b), "%u", (unsigned)(rg.n + 1));
		centred(pix, 5, b, 3);
	}
}

static void draw_menu(uint8_t *pix, uint32_t ms)
{
	const struct alarm_rec *a = mn.level ? &mn.w : rec(mn.item < ALARMS ? mn.item : 0);
	uint32_t blink = ms % 1000U >= 600U, f = mn.level ? mn.field : F_COUNT, i, d;
	struct caltime t;
	char b[8];

	if (mn.item == ALARMS) {
		centred(pix, 1, "CLK", C_WHITE);
		if (mn.level)
			time4(pix, mn.hour, mn.min, blink ? mn.field + 1U : 0, C_WHITE);
		else if (clock_now(&t))
			time4(pix, t.hour, t.min, 0, C_WHITE);
		else
			centred(pix, 9, "----", C_WHITE);
		return;
	}
	fmt_snprintf(b, sizeof(b), "AL%u", mn.item + 1U);
	if (f == F_DAYS) {
		for (i = 0; i < 4 && day_choices[i] != a->days; i++)
			;
		centred(pix, 1, i < 4 ? day_names[i] : "DAY", C_WHITE);
		for (d = 0; d < 7; d++)
			pix[11 * 16 + 1 + 2 * d] = a->days >> d & 1 ? C_GREEN : C_GREY;
	} else if (f == F_SOUND) {
		centred(pix, 1, "SND", C_WHITE);
		if (a->sound)
			fmt_snprintf(b, sizeof(b), "%u", a->sound);
		else
			fmt_snprintf(b, sizeof(b), "B");
		centred(pix, 9, b, C_GREEN);
	} else if (f == F_VOL) {
		centred(pix, 1, "VOL", C_WHITE);
		fmt_snprintf(b, sizeof(b), "%u", a->vol);
		centred(pix, 8, b, C_GREEN);
		for (i = 0; i < 16; i++)
			pix[14 * 16 + i] = pix[15 * 16 + i] =
				i < (a->vol * 16U + 50U) / 100U ? C_GREEN : C_GREY;
	} else if (f == F_ON) {
		centred(pix, 1, b, C_WHITE);
		centred(pix, 9, a->on ? "ON" : "OFF", a->on ? C_GREEN : C_GREY);
	} else {
		/* the top (the alarm's time, green when on) or its hour or minute */
		centred(pix, 1, b, C_WHITE);
		time4(pix, a->hour, a->min, f < F_COUNT && blink ? f : 0,
		      a->on || f < F_COUNT ? C_GREEN : C_GREY);
	}
}

uint32_t alarm_draw(uint8_t *pix, uint8_t (*pal)[3], uint32_t ms)
{
	if (rg.state == R_RING) {
		draw_ring(pix, pal, ms);
		return 1;
	}
	if (!mn.open)
		return 0;
	memset(pix, 0, 256);
	memcpy(pal, menu_pal, sizeof(menu_pal));
	draw_menu(pix, ms);
	return 1;
}

/* ---- host commands (README "Alarms") ---------------------------------------------- */

/* the word w and the spaces after it; NULL if s does not start with it */
static const char *word(const char *s, const char *w)
{
	while (*w && *s == *w) {
		s++;
		w++;
	}
	if (*w || (*s && *s != ' '))
		return 0;
	while (*s == ' ')
		s++;
	return s;
}

/* a decimal number up to max, ended by a space, ':' (skipped) or the end */
static uint32_t num(const char **s, uint32_t *v, uint32_t max)
{
	const char *p = *s;
	uint32_t n = 0;

	*v = 0;
	while (*p >= '0' && *p <= '9' && n < 4) {
		*v = *v * 10U + (uint32_t)(*p++ - '0');
		n++;
	}
	if (!n || *v > max || (*p && *p != ' ' && *p != ':'))
		return 0;
	if (*p == ':')
		p++;
	while (*p == ' ')
		p++;
	*s = p;
	return 1;
}

static uint32_t hhmm(const char **s, uint32_t *h, uint32_t *m)
{
	const char *p = *s;

	return num(&p, h, 23) && p[-1] == ':' && num(&p, m, 59) && (*s = p, 1);
}

/* "YYYY-MM-DD" of a day number */
static void date_text(char *buf, uint32_t day)
{
	struct caltime t;

	cal_from_seconds(day * DAY_S, &t);
	fmt_snprintf(buf, 12, "%04u-%02u-%02u", t.year, t.month, t.day);
}

static void list(void)
{
	const struct alarm_rec *a;
	struct caltime t;
	uint32_t i, n, have = clock_now(&t), now_s = have ? cal_to_seconds(&t) : 0, s, hol = 0;
	char st[32], nx[24], hd[12], sz[16];

	date_text(hd, settings_get()->holiday_to);
	for (i = 0; i < ALARMS; i++) {
		a = rec(i);
		/* plan 21: holiday=<last day> while the holiday pauses this alarm today; plan 24:
		 * the snooze minutes and times, set= in use */
		log_bare("@@ALARM n=%lu on=%u time=%02u:%02u days=%u sound=%u vol=%u snooze=%u times=%lu "
			 "set=%lu%s%s", UL(i + 1), a->on, a->hour, a->min, a->days, a->sound, a->vol,
			 a->snooze, UL(alarm_times(a)), UL(alarm_used(a)), on_holiday(i) ? " holiday=" : "",
			 on_holiday(i) ? hd : "");
		hol |= on_holiday(i);
	}
	/* plan 24: the snoozes used in this ring sequence, at the end of the state line */
	sz[0] = 0;
	if (rg.state != R_IDLE)
		fmt_snprintf(sz, sizeof(sz), " snoozed=%u", rg.snoozed);
	if (rg.state == R_RING) {
		fmt_snprintf(st, sizeof(st), "ringing %lu", UL(rg.n + 1));
	} else if (rg.state == R_PAUSE && have) {
		s = (int32_t)(rg.until - uptime_ms()) > 0 ? (rg.until - uptime_ms()) / 1000U : 0;
		cal_from_seconds(now_s + s, &t);
		fmt_snprintf(st, sizeof(st), "paused %lu until %02u:%02u", UL(rg.n + 1), t.hour,
			     t.min);
	} else if (rg.state == R_PAUSE) {
		fmt_snprintf(st, sizeof(st), "paused %lu until --:--", UL(rg.n + 1));
	} else {
		fmt_snprintf(st, sizeof(st), "idle");
	}
	n = have ? alarm_next_h(settings_get(), now_s, &s) : 0;
	if (n) {
		cal_from_seconds(s, &t);
		cal_format(nx, sizeof(nx), &t);
		nx[16] = 0;		/* no seconds */
		log_bare("@@ALARM state=%s next=%lu %s%s%s%s", st, UL(n), nx, hol ? " holiday=" : "",
			 hol ? hd : "", sz);
	} else {
		log_bare("@@ALARM state=%s next=none%s%s%s", st, hol ? " holiday=" : "", hol ? hd : "", sz);
	}
}

/* RTC alarm registers 3..5 for plan step 12.1 only (D9; never used by the
 * alarms, IRQ 17 is not attached): RTC [hh:mm [1980] | OFF]. hh:mm: the
 * next such minute (today or tomorrow), seconds 0, bit 13 set in each
 * register, the year as the time registers keep it (minus 2000; with 1980
 * minus 1980 as the stock FUN_0022e99e writes it, F5); OFF: the three
 * registers 0 as the stock; then (also with no words) the read back. */
static void rtc_alarm(const char *p)
{
	struct caltime t;
	uint32_t r[3] = { 0, 0, 0 }, got[3] = { 0, 0, 0 }, h, m, base = CAL_EPOCH_YEAR, s, i;
	uint32_t ok = 1, wr = *p != 0, old;
	const char *q;
	char w[24];

	if (wr && !((q = word(p, "OFF")) && !*q)) {
		if (!hhmm(&p, &h, &m) || (*p && (!num(&p, &base, 1980) || base != 1980 || *p))) {
			log_bare("@@ALARM err args");
			return;
		}
		if (!clock_now(&t)) {
			log_bare("@@ALARM err notime");
			return;
		}
		s = cal_to_seconds(&t) / DAY_S * DAY_S + h * 3600U + m * 60U;
		if (s <= cal_to_seconds(&t))
			s += DAY_S;
		cal_from_seconds(s, &t);
		r[0] = (t.min & 0x3FU) << 6 | RTC_ALM_ON;
		r[1] = (t.hour & 0x1FU) | (t.day & 0x1FU) << 5 | RTC_ALM_ON;
		r[2] = (t.month & 0xFU) | ((t.year - base) & 0x7FU) << 4 | RTC_ALM_ON;
	}
	old = ana_set_wait_limit(RTC_WAIT_US);
	for (i = 0; i < 3 && wr; i++)
		ok = ok && ana_write(3 + i, r[i]);
	for (i = 0; i < 3; i++)
		ok = ok && ana_read(3 + i, &got[i]);
	ana_set_wait_limit(old);
	rtc_regs_to_cal(got, &t);
	t.sec = 0;
	cal_format(w, sizeof(w), &t);
	w[16] = 0;
	log_printf("alarm: RTC alarm registers %s: %04lx %04lx %04lx", wr ? "written" : "read",
		   UL(got[0]), UL(got[1]), UL(got[2]));
	log_bare("@@ALARM rtc %s regs=%04lx,%04lx,%04lx on=%lu at=%s", ok ? "ok" : "err bus",
		 UL(got[0]), UL(got[1]), UL(got[2]), UL(got[0] >> 13 & 1), w);
}

/* d digits at p into *v; 0 if one is not a digit */
static uint32_t digits(const char *p, uint32_t d, uint32_t *v)
{
	*v = 0;
	while (d--) {
		if (*p < '0' || *p > '9')
			return 0;
		*v = *v * 10U + (uint32_t)(*p++ - '0');
	}
	return 1;
}

/* YYYY-MM-DD and the spaces after it into the day number (days since 2000-01-01, not 0:
 * 0 means no holiday): 0 ok, 1 not that form, 2 not a date (or before 2000-01-02) */
static uint32_t date_arg(const char **s, uint32_t *day)
{
	const char *p = *s;
	struct caltime t;
	uint32_t y, m, d;

	if (!digits(p, 4, &y) || p[4] != '-' || !digits(p + 5, 2, &m) || p[7] != '-' ||
	    !digits(p + 8, 2, &d) || (p[10] && p[10] != ' '))
		return 1;
	if (y < CAL_EPOCH_YEAR || y > CAL_MAX_YEAR || m < 1 || m > 12 || d < 1 ||
	    d > cal_days_in_month(y, m))
		return 2;
	memset(&t, 0, sizeof(t));
	t.year = (uint16_t)y;
	t.month = (uint8_t)m;
	t.day = (uint8_t)d;
	*day = cal_to_seconds(&t) / DAY_S;
	if (!*day)
		return 2;
	p += 10;
	while (*p == ' ')
		p++;
	*s = p;
	return 0;
}

static void holiday_line(void)
{
	const struct settings *s = settings_get();
	char a[12], b[12], l[ALARMS * 3 + 1];
	uint32_t i, n = 0;

	if (!s->holiday_from) {
		log_bare("@@HOLIDAY off");
		return;
	}
	date_text(a, s->holiday_from);
	date_text(b, s->holiday_to);
	l[0] = 0;
	for (i = 0; i < ALARMS; i++)	/* plan 24: the alarm numbers, ascending */
		if (s->holiday_mask >> i & 1U)
			n += (uint32_t)fmt_snprintf(l + n, sizeof(l) - n, "%s%u", n ? "," : "", (unsigned)(i + 1));
	log_bare("@@HOLIDAY from=%s to=%s alarms=%s", a, b, l);
}

/* plan 24: the alarm list of HOLIDAY: "all", "<n>[,<n>...]" (1..ALARMS) or the old word "12"
 * (alarms 1 and 2), the word alone; its mask, 0 if it is none of them */
static uint32_t holiday_mask_arg(const char *p)
{
	const char *q;
	uint32_t mask = 0, v;

	if (((q = word(p, "all")) || (q = word(p, "ALL"))) && !*q)
		return HOLIDAY_ALL;
	if ((q = word(p, "12")) && !*q)
		return 3U;
	for (;;) {
		for (v = 0, q = p; *p >= '0' && *p <= '9' && p - q < 2; p++)
			v = v * 10U + (uint32_t)(*p - '0');
		if (p == q || v < 1 || v > ALARMS)
			return 0;
		mask |= 1U << (v - 1U);
		if (*p == ',') {
			p++;
			continue;
		}
		while (*p == ' ')
			p++;
		return *p ? 0 : mask;
	}
}

/* HOLIDAY [OFF | <from> <to> [<n>[,<n>...] | all | 12]]: errors "@@ALARM err
 * args|date|order|past" */
static void holiday_cmd(const char *p)
{
	struct settings n = *settings_get();
	struct caltime t;
	uint32_t from, to, mask = HOLIDAY_ALL, r, change = *p != 0;
	const char *q;

	if (*p && (q = word(p, "OFF")) && !*q) {
		n.holiday_from = n.holiday_to = 0;
		n.holiday_mask = HOLIDAY_ALL;
	} else if (*p) {
		if ((r = date_arg(&p, &from)) || (r = date_arg(&p, &to))) {
			log_bare(r == 1 ? "@@ALARM err args" : "@@ALARM err date");
			return;
		}
		if (*p && !(mask = holiday_mask_arg(p))) {
			log_bare("@@ALARM err args");
			return;
		}
		if (from > to) {
			log_bare("@@ALARM err order");
			return;
		}
		if (clock_now(&t) && to < holiday_day(&t)) {
			log_bare("@@ALARM err past");
			return;
		}
		n.holiday_from = (uint16_t)from;
		n.holiday_to = (uint16_t)to;
		n.holiday_mask = (uint16_t)mask;
	}
	if (change)
		settings_update(&n, "host command: holiday");
	holiday_line();
}

/* "@@SOUNDS count= default= list=" and a "@@SOUND" line each (plan 15 section 4) */
static void sounds(void)
{
	const struct voice_sounds *l = voice_sounds();
	char name[VOICE_LIST_NAME + 1];
	uint32_t i;

	log_bare("@@SOUNDS count=%lu default=%lu list=%s", UL(l->n), UL(l->def),
		 l->listed ? "tbxs" : "stock");
	for (i = 1; i <= l->n; i++) {
		if (voice_sound_name(i, name))
			name[0] = 0;
		log_bare("@@SOUND n=%lu entry=%lu bytes=%lu name=%s", UL(i), UL(l->entry[i - 1]),
			 UL(voice_entry_size(l->entry[i - 1])), name);
	}
}

void alarm_cmd(const char *s)
{
	struct alarm_rec r;
	uint32_t n, h, m, d, snd, v, z = 0, k = 0, pair = 0;
	const char *p;

	memset(&r, 0, sizeof(r));
	if (!*s) {
		list();
		return;
	}
	if ((p = word(s, "SET"))) {
		/* plan 24: SET <n> <hh:mm> <days> <sound> <vol> [<snooze> <times>]: in use; without
		 * the pair the alarm keeps its snooze */
		if (!num(&p, &n, ALARMS) || !n || !hhmm(&p, &h, &m) || !num(&p, &d, 0x7F) ||
		    !num(&p, &snd, voice_sounds()->n) || !num(&p, &v, 100) ||
		    ((pair = *p != 0) && (!num(&p, &z, ALARM_SNOOZE_MAX) || !num(&p, &k, ALARM_TIMES_MAX))) ||
		    *p) {
			log_bare("@@ALARM err args");
			return;
		}
		r = *rec(n - 1);
		r.on = 1;
		r.hour = (uint8_t)h;
		r.min = (uint8_t)m;
		r.days = (uint8_t)d;
		r.sound = (uint8_t)snd;
		r.vol = (uint8_t)v;
		r.use = (uint8_t)(pair ? k << 4 | ALARM_USED : r.use | ALARM_USED);
		if (pair)
			r.snooze = (uint8_t)z;
		menu_close("host command");
		set_rec(n - 1, &r, "host command: alarm");
	} else if ((p = word(s, "CLEAR"))) {
		/* plan 24: alarm n free again (its defaults, off; out of the holiday's alarms unless
		 * the only one); its ring or pause ends */
		if (!num(&p, &n, ALARMS) || !n || *p) {
			log_bare("@@ALARM err args");
			return;
		}
		settings_alarm_default(&r, n - 1);
		r.use = 0;
		menu_close("host command");
		{
			/* plan 24 review: and out of the holiday's alarms, unless it was the only one */
			struct settings c = *settings_get();

			c.alarm[n - 1] = r;
			if (c.holiday_mask & ~(1U << (n - 1)))
				c.holiday_mask = (uint16_t)(c.holiday_mask & ~(1U << (n - 1)));
			settings_update(&c, "host command: alarm clear");
		}
		turned_off(n - 1);
	} else if ((p = word(s, "HOLIDAY"))) {
		holiday_cmd(p);
		return;
	} else if ((p = word(s, "SOUNDS")) && !*p) {
		sounds();
		return;
	} else if ((p = word(s, "OFF"))) {
		if (!num(&p, &n, ALARMS) || !n || *p) {
			log_bare("@@ALARM err args");
			return;
		}
		r = *rec(n - 1);
		r.on = 0;
		menu_close("host command");
		set_rec(n - 1, &r, "host command: alarm off");
		turned_off(n - 1);
	} else if ((p = word(s, "RING"))) {
		if (!num(&p, &n, ALARMS) || !n || *p) {
			log_bare("@@ALARM err args");
			return;
		}
		ring(n - 1, 1, "host command");
	} else if ((p = word(s, "STOP")) && !*p) {
		if (!alarm_stop("host command")) {
			log_bare("@@ALARM err idle");
			return;
		}
	} else if ((p = word(s, "SNOOZE")) && !*p) {
		v = snooze();			/* plan 18 R4: as the clock key on a ringing alarm */
		if (v != SZ_DONE) {		/* plan 24: the ring goes on without a snooze */
			log_bare(v == SZ_NOSNOOZE ? "@@ALARM err nosnooze" : "@@ALARM err notringing");
			return;
		}
	} else if ((p = word(s, "RTC"))) {
		rtc_alarm(p);
		return;
	} else {
		log_bare("@@ALARM err args");
		return;
	}
	log_bare("@@ALARM ok");
}
