/*
 * effects.c: the sound effects (plan 16 D7, README "Sound effects"): short
 * tone sequences for unit on, unit off, Bluetooth connected and Bluetooth
 * disconnected, played through the beeps of drivers/audio_src.c (no MP3:
 * the decoder does not fit in the heap beside the radio, but a beep needs
 * only the 8 KiB ring, as the key click). Not in the maintenance helper.
 *
 * The rule (aud_fx_gate, drivers/audiologic.c, host tested): only with the
 * key click setting on, never while an alarm rings or pauses, never while
 * the charge page has the display dark, an A2DP stream plays or the player
 * plays any sound (skipped, not queued). The level is the volume setting,
 * as the key click.
 *
 * Callers: main.c (on, after the self tests), clock.c power_off (off,
 * waits for it), bt/bt_host.c (connect and disconnect), "@@TBX EFFECT"
 * (audiocmd.c). Main context only.
 */
#include "app.h"
#include "audio.h"
#if BT
#include "bt_host.h"
#endif

#define FX_OFF_WAIT_MS 1200U		/* bound of the wait for the off effect: the amplifier
					 * wake up (250 ms) and its 420 ms, with margin */
#define FX_OFF_TAIL_MS 130U		/* the ring still holds up to 93 ms when the source ends */

const char *effect_play(uint32_t fx)
{
	struct aud_fx_ctx c;
	const char *why, *name = aud_fx_name(fx);

	if (!name)
		return "bad effect";
	c.keyclick = settings_get()->keyclick;
	c.ring = (uint8_t)alarm_ringing();
	c.pause = (uint8_t)alarm_paused();
	c.display_off = (uint8_t)clock_display_off();
#if BT
	c.stream = (uint8_t)bt_host_streaming();
#else
	c.stream = 0;
#endif
	c.busy = (uint8_t)audio_busy();
	why = aud_fx_gate(&c);
	if (!why && audio_beep(AUDIO_FX_BEEP + fx))
		why = "start failed";
	if (why)
		log_printf("fx: %s skipped (%s)", name, why);
	else
		log_printf("fx: %s", name);
	return why;
}

/* Unit off, before the power is cut. quiet: an alarm rang or paused when the
 * power key was held (clock.c has stopped it since). Waits for the sound,
 * bounded, pumping the main loop (the ring is refilled from events). */
void effect_off(uint32_t quiet)
{
	uint32_t t0 = uptime_ms();

	if (quiet || effect_play(AUDIO_FX_OFF))
		return;
	while (audio_busy() && uptime_ms() - t0 < FX_OFF_WAIT_MS)
		platform_loop_once();
	t0 = uptime_ms();
	while (uptime_ms() - t0 < FX_OFF_TAIL_MS)
		platform_loop_once();
}
