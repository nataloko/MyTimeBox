/*
 * volume.c: the one volume of the unit (Bluetooth stage 5, plan 3.3,
 * analysis/bt/10-stage5-plan.md). Everything that changes the volume
 * comes here: the phone's slider (AVRCP SetAbsoluteVolume, bt/bt_host.c),
 * the plus and minus keys while the phone is connected for audio
 * (app/clock.c), "@@TBX VOLUME" (app/audiocmd.c) and the settings reset
 * (clock_settings_changed).
 *
 * A slider drag can send dozens of changes a second while music streams,
 * and the main loop must never wait for the log (the DAC ring covers about
 * 46 ms): so the settings update is quiet (no settings line of about 200
 * characters) and one short line "volume: N (phone|key|host)" goes out at
 * most every VOL_LOG_MS; a change inside that time is logged by a one shot
 * timer at its end, so the last value always shows. The settings save
 * waits anyway while a radio link is up (settings.c).
 *
 * The app sets any of the 101 levels (0.5 dB apart); the keys move in key
 * steps of 4 (2 dB) and from a level between two steps go to the nearest
 * one (vol_key_step). The phone's key should do the same, but Android
 * rounds our level to its own step first and then moves one step on: from
 * 41 its minus key sends 36, skipping 40. So the first change from the
 * phone after a level it did not set goes to the key step next to that
 * level (volume_from_phone, vol_phone_step), and bt_host.c tells the phone.
 *
 * Builds with BT=0 too: the keys and VOLUME work without the radio; only
 * the AVRCP notification is behind #if BT. Main context only. Arguments
 * of %lu are cast to unsigned long (the same source runs on the host).
 */
#include "app.h"
#include "audio.h"
#include "drivers.h"
#if BT
#include "bt_host.h"
#if !MAINT
#include "vis.h"
#endif
#endif

#define UL(x) ((unsigned long)(x))

static const char *const origin_names[] = { "phone", "key", "host", "reset" };

static void (*overlay)(uint32_t v);
static uint32_t by_phone;		/* the phone set the volume last (none since the boot) */
static uint32_t log_ms, logged, pend, pend_v, pend_origin;
static int log_timer1;			/* timer id + 1, 0: none */

static void log_now(uint32_t v, uint32_t origin)
{
	log_printf("volume: %lu (%s)", UL(v), origin_names[origin]);
	log_ms = uptime_ms();
	logged = 1;
	pend = 0;
}

static void log_late(int id, void *arg)
{
	(void)id;
	(void)arg;
	log_timer1 = 0;
	if (pend)
		log_now(pend_v, pend_origin);
}

static void log_limited(uint32_t v, uint32_t origin)
{
	uint32_t since = uptime_ms() - log_ms;

	if (!logged || since >= VOL_LOG_MS) {
		log_now(v, origin);
		return;
	}
	pend = 1;
	pend_v = v;
	pend_origin = origin;
	if (!log_timer1)
		log_timer1 = timer_start((VOL_LOG_MS - since) * 1000U, 0, log_late, 0) + 1;
}

void volume_set(uint32_t v, uint32_t origin)
{
	struct settings s = *settings_get();

	if (v > 100)
		v = 100;
	if (origin > VOL_RESET)
		origin = VOL_HOST;
	by_phone = origin == VOL_PHONE;
	audio_set_volume(v);
	if (s.volume != v) {
		uint32_t zero = !s.volume != !v;	/* reaches or leaves 0 */

		s.volume = (uint8_t)v;
		settings_update(&s, 0);
#if BT && !MAINT
		if (zero)
			vis_update();	/* at 0 the phone mutes: the clock face, not the visualiser */
#else
		(void)zero;
#endif
	}
#if BT
	if (origin != VOL_PHONE)
		bt_host_avrcp_volume(v);
#endif
	if (origin == VOL_RESET)
		return;
	log_limited(v, origin);
	if (overlay)
		overlay(v);
}

uint32_t volume_from_phone(uint32_t v)
{
	uint32_t cur = settings_get()->volume, r = by_phone ? v : vol_phone_step(cur, v);

	if (r != v)
		log_printf("volume: the phone's %lu after the fine %lu goes to the key step %lu", UL(v), UL(cur),
			   UL(r));
	volume_set(r, VOL_PHONE);
	return r;
}

void volume_set_overlay(void (*fn)(uint32_t v))
{
	overlay = fn;
}
