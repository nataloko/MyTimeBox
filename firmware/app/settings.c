/*
 * settings.c: the app's settings (brightness, display mode, animation,
 * clock options) in the record store (store.c) in the flash region
 * FLASH_STORE_START.. (flash.c; README "Flash map" says why that region).
 *
 * Changes log the whole settings line, except quiet ones (why NULL: the
 * volume, which logs its own short line, app/volume.c).
 *
 * Boot: the newest valid record, or the defaults if there is none (a
 * fresh unit) or it is not of this version (version 1 records of block 5
 * load, with the volume and key click of block 6 at their defaults;
 * version 2 records load with bt at its default, on; version 3 records
 * with clock at its default, 240; version 7 records with the automatic
 * brightness off, plan 16 D9; version 10 records with auto connect on, plan 23; version 11
 * and older records with alarms 1 and 2 in use, 9 min snooze, no limit, and alarms 3..10
 * free, plan 24). A record of another version (a newer build's, after a trial went back or a
 * downgrade) is not lost: the newest older record this build reads loads instead (plan 24),
 * the defaults only when there is none. Nothing is written at the boot: a record of an older
 * version is saved as the current one only with the next real change, so a trial that goes
 * back to the older build still finds its record; and while this build's trial is open
 * (slot.c, plan 11: not yet confirmed) no change is written at all, not even by the power off
 * flush (a change of that minute is lost, accepted): it waits for the confirmation and is
 * saved at once after it (plan 24 review). Records of version 6 and older load their
 * clock colour as the hour colour (plan 16 D2). Records of version 8 and
 * older load their volume and alarm volumes converted to the same loudness
 * on the 0.5 dB curve (plan 17, store.c). Changes (keys, host commands)
 * only mark the settings dirty; a once a second timer writes them when
 * the save schedule allows it (store.c: 5 s after the last change, at
 * most every 30 s), never while a sound plays and never while an A2DP
 * stream plays. Until 2026-11-14 (Bluetooth stage 2, decision D9) no save
 * ran while any Bluetooth link was up, so a change made with the phone
 * connected (even the radio setting itself) was lost at a reboot; the
 * user chose to save with a link up when no stream plays (as the alarms,
 * plan 12 3.5): one page program, at most one 36 ms erase per 16 saves,
 * which the radio survives idle (plan 11 F2: 400 ms masked idle, 100 ms
 * streaming). The raw probe mode of stage 1 (no host) still holds every
 * save until "bt off". Plan 12 (3.5): a change of
 * the alarms is saved at the next timer second with no sound playing and
 * no A2DP stream, link up or not, without the 5 s quiet time and the 30 s
 * gap, and a power off (or the charge page's reset, or an update link's
 * reboot, bt_upd.c) saves it whatever the gap. Power off saves other pending
 * changes if the 30 s rule allows it (settings_flush, which stops the
 * radio first), else the last changes are lost.
 */
#include "app.h"
#include "audio.h"
#if BT
#include "bt_host.h"
#include "ctrl.h"
/* the stage 1 probe mode (the radio on without the host) or, since plan 20
 * M4.2, an OWN START session */
#define RAW_RADIO()  ((bt_radio_on() && !bt_hw_hosted()) || own_session())
#define STREAMING()  bt_host_streaming()
#elif CTRL_OWN
#include "ctrl.h"
#define RAW_RADIO()  own_radio_on()	/* plan 20 M2: no erase while our controller runs */
#define STREAMING()  0
#else
#define RAW_RADIO()  0
#define STREAMING()  0
#endif

static struct store store;
static struct settings cur;
static struct save_sched sched;
static uint32_t alarm_dirty;		/* the pending change includes the alarms */
static uint32_t stored_version;		/* the record's version in the store (0: none loaded) */
static uint32_t trial_held;		/* plan 24 review: a change waited for the trial's
					 * confirmation (saved at once after it) */
static uint32_t trial_logged;		/* "not saved while the trial runs" said this boot */

static uint32_t hal_erase(uint32_t addr)
{
	return flash_store_erase(addr);
}

static uint32_t hal_write(uint32_t addr, const void *page)
{
	return flash_store_write(addr, page);
}

static const struct store_hal hal = { flash_read, hal_erase, hal_write };

/* "auto" or "RRGGBB" */
static const char *colour_str(char *buf, uint32_t is_auto, const uint8_t *rgb)
{
	if (is_auto)
		return "auto";
	fmt_snprintf(buf, 8, "%02X%02X%02X", rgb[0], rgb[1], rgb[2]);
	return buf;
}

/* plan 24: alarms from + 1 .. from + 5 on one line ("free" for those not in use; the snooze
 * as minutes x times, 0 off, x0 no limit): at most about 280 of the log's 320 bytes */
static void log_alarms(uint32_t from)
{
	const struct alarm_rec *a;
	char b[300];
	uint32_t i, n = 0;

	for (i = from; i < from + 5U && i < ALARMS; i++) {
		a = &cur.alarm[i];
		if (alarm_used(a))
			n += (uint32_t)fmt_snprintf(b + n, sizeof(b) - n, "%s%u %s %02u:%02u days %u sound %u "
						    "vol %u snooze %ux%u", n ? ", " : "", (unsigned)(i + 1),
						    a->on ? "on" : "off", a->hour, a->min, a->days, a->sound,
						    a->vol, a->snooze, (unsigned)alarm_times(a));
		else
			n += (uint32_t)fmt_snprintf(b + n, sizeof(b) - n, "%s%u free", n ? ", " : "",
						    (unsigned)(i + 1));
	}
	log_printf("settings: alarms %s", b);
}

static void log_settings(const char *what)
{
	char hbuf[8], mbuf[8];

	log_printf("settings: %s: bright level %u (auto %u night %u %u..%u), mode %s, %s h, clock colours hour %s minute %s, font %u, "
		   "animation %s %u, volume %u, key click %s, bt %s, clock at boot %u MHz, "
		   "music display %s", what,
		   cur.bright, cur.bright_auto, cur.night_bright, cur.night_from, cur.night_to,
		   media_mode_name(cur.mode), cur.hour12 ? "12" : "24", colour_str(hbuf, cur.hour_auto, cur.hour_rgb),
		   colour_str(mbuf, cur.minute_auto, cur.minute_rgb), cur.font,
		   as_file_names[cur.anim_file], cur.anim, cur.volume,
		   cur.keyclick ? "on" : "off", cur.bt ? "on" : "off", cur.clock,
		   cur.music_anim == MUSIC_VIS ? "vis" : cur.music_anim ? "anim" : "clock");
	/* the alarms (plan 24: 10, five to a line) and the version 10 and 11 fields (plans 21, 23)
	 * on lines of their own: one line would pass the log's 320 bytes */
	log_alarms(0);
	log_alarms(5);
	log_printf("settings: holiday %u..%u alarms %03x, visualiser %u %s, face %u night %u, loudness %u, "
		   "auto connect %u", cur.holiday_from, cur.holiday_to, cur.holiday_mask, cur.vis_style,
		   cur.vis_rainbow ? "rainbow" : "clock", cur.face, cur.night_face, cur.loudness,
		   cur.auto_connect);
}

/* plan 24, store_find: a record this build reads */
static uint32_t readable(const uint8_t *b, uint32_t len)
{
	struct settings s;

	return settings_decode(b, len, &s) >= 0;
}

void settings_boot(void)
{
	uint8_t b[STORE_PAYLOAD_MAX];
	uint32_t n, seq;
	int fixed = -1;

	n = store_open(&store, &hal, FLASH_STORE_START, FLASH_STORE_SIZE, b, sizeof(b));
	log_printf("settings: store %08lx..%08lx: %lu valid, %lu invalid, %lu blank "
		   "pages; newest seq %lu at %08lx, next %08lx",
		   (unsigned long)store.base, (unsigned long)(store.base + store.size - 1),
		   (unsigned long)store.valid, (unsigned long)store.invalid,
		   (unsigned long)store.blank, (unsigned long)store.seq,
		   (unsigned long)store.at, (unsigned long)store.next);
	if (n)
		fixed = settings_decode(b, n, &cur);
	else
		settings_default(&cur);
	if (n && fixed < 0) {
		/* plan 24: a newer build's record (a trial that went back, a downgrade): the newest
		 * older record this build reads, else the defaults; nothing is written now, so the
		 * newer record stays the newest until the next save */
		log_printf("settings: record of another version (%u bytes, version %u): looking for "
			   "an older one", (unsigned)n, b[0]);
		n = store_find(&store, readable, b, sizeof(b), &seq);
		if (n)
			fixed = settings_decode(b, n, &cur);
		if (fixed >= 0)
			log_printf("settings: the older record seq %lu (%u bytes, version %u) loaded",
				   (unsigned long)seq, (unsigned)n, b[0]);
		else
			log_printf("settings: no older record of a version this build reads: defaults");
	}
	if (fixed > 0)
		log_printf("settings: %d fields out of range, set to their defaults", fixed);
	stored_version = fixed >= 0 ? b[0] : 0;
	log_settings(fixed >= 0 ? "loaded" : "defaults");
	audio_set_loudness(loudness_on(&cur));
}

static void save(uint32_t now)
{
	uint8_t b[SETTINGS_BYTES];
	uint32_t n = settings_encode(&cur, b);
	uint32_t erases = store.erases;

	if (store_append(&store, b, n)) {
		log_printf("settings: save FAILED (writes %lu, failures %lu): the "
			   "previous record stays; next try in %lu s",
			   (unsigned long)store.writes, (unsigned long)store.failures,
			   (unsigned long)(SAVE_MIN_GAP_MS / 1000));
	} else {
		log_printf("settings: saved seq %lu at %08lx%s", (unsigned long)store.seq,
			   (unsigned long)store.at,
			   store.erases != erases ? " (sector erased first)" : "");
		stored_version = SETTINGS_VERSION;
	}
	sched_done(&sched, now);
	alarm_dirty = 0;
	trial_held = 0;
}

/* plan 24 review: while this build's trial is open (slot.c, not confirmed yet) nothing is
 * written: a revert to the build before still finds its own record. Logged once per boot */
static uint32_t on_trial(void)
{
	if (!slot_on_trial())
		return 0;
	if (!trial_logged)
		log_printf("settings: not saved while the trial runs (saved once it is confirmed)");
	trial_logged = 1;
	return 1;
}

static void save_timer(int id, void *arg)
{
	uint32_t now = uptime_ms();

	(void)id;
	(void)arg;
	/* not while a sound plays: an erase masks every IRQ for tens of ms
	 * (flash.c), the DMA would starve; not while an A2DP stream plays
	 * (a link without a stream is fine, 2026-11-14); not in the raw
	 * probe mode of stage 1.
	 * A change of the alarms (plan 12 3.5) is saved at the first second
	 * with no sound and no stream, link or not, without the quiet time
	 * and the 30 s gap (one page program, at most one 36 ms erase per 16
	 * saves): a once alarm that turned itself off must not come back
	 * after a reset or a power off.
	 * Plan 24 review: nothing while this build's trial is open; a change held
	 * back by it is saved at the first such second after the confirmation */
	if (!sched.dirty || audio_busy())
		return;
	if (on_trial()) {
		trial_held = 1;
		return;
	}
	if (alarm_dirty || trial_held ? !STREAMING() :
	    sched_due(&sched, now) && !STREAMING() && !RAW_RADIO())
		save(now);
}

void settings_start(void)
{
	timer_start(1000000, 1000000, save_timer, 0);
}

const struct settings *settings_get(void)
{
	return &cur;
}

void settings_update(const struct settings *s, const char *why)
{
	if (s->bright == cur.bright && s->mode == cur.mode && s->hour12 == cur.hour12 &&
	    s->hour_auto == cur.hour_auto && !memcmp(s->hour_rgb, cur.hour_rgb, 3) &&
	    s->minute_auto == cur.minute_auto && !memcmp(s->minute_rgb, cur.minute_rgb, 3) &&
	    s->font == cur.font && s->anim_file == cur.anim_file && s->anim == cur.anim &&
	    s->volume == cur.volume && s->keyclick == cur.keyclick && s->bt == cur.bt &&
	    s->clock == cur.clock && s->music_anim == cur.music_anim &&
	    s->bright_auto == cur.bright_auto && s->night_bright == cur.night_bright &&
	    s->night_from == cur.night_from && s->night_to == cur.night_to &&
	    s->holiday_from == cur.holiday_from && s->holiday_to == cur.holiday_to &&
	    s->holiday_mask == cur.holiday_mask && s->vis_style == cur.vis_style &&
	    s->vis_rainbow == cur.vis_rainbow && s->face == cur.face &&
	    s->night_face == cur.night_face && s->loudness == cur.loudness &&
	    s->auto_connect == cur.auto_connect &&
	    !memcmp(s->alarm, cur.alarm, sizeof(cur.alarm)))
		return;
	/* the holiday counts as the alarms (saved at once: a period that cleared itself must
	 * not come back after a reset) */
	if (memcmp(s->alarm, cur.alarm, sizeof(cur.alarm)) || s->holiday_from != cur.holiday_from ||
	    s->holiday_to != cur.holiday_to || s->holiday_mask != cur.holiday_mask)
		alarm_dirty = 1;
	cur = *s;
	audio_set_loudness(loudness_on(&cur));
	sched_change(&sched, uptime_ms());
	if (why)
		log_settings(why);
}

void settings_reset(void)
{
	struct settings d;

	settings_default(&d);
	cur = d;
	audio_set_loudness(loudness_on(&cur));
	sched_change(&sched, uptime_ms());
	alarm_dirty = 1;
	log_settings("reset to the defaults");
}

void settings_flush(void)
{
	uint32_t now = uptime_ms();

#if BT
	bt_stop("power off");
#endif
#if CTRL_OWN
	own_stop("power off");
#endif
	if (!sched.dirty)
		return;
	if (on_trial()) {		/* plan 24 review: accepted, the change is lost */
		log_printf("settings: changes of the last %lu s not saved: the trial runs",
			   (unsigned long)((now - sched.change_ms) / 1000));
		return;
	}
	if (alarm_dirty || sched_allowed(&sched, now))	/* the alarms whatever the gap */
		save(now);
	else
		log_printf("settings: changes of the last %lu s not saved (last write "
			   "%lu s ago, at most one per %lu s)",
			   (unsigned long)((now - sched.change_ms) / 1000),
			   (unsigned long)((now - sched.write_ms) / 1000),
			   (unsigned long)(SAVE_MIN_GAP_MS / 1000));
}

const struct store *settings_store(void)
{
	return &store;
}

uint32_t settings_stored_version(void)
{
	return stored_version;
}

const struct save_sched *settings_sched(void)
{
	return &sched;
}
