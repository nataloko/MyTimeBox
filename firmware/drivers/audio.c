/*
 * audio.c: the audio player (README "Block 6"). Portable: every register
 * access is in audio_hw.c behind the aud_hal_* functions, so this file
 * runs unchanged on the host against a model of the DAC and the L2 DMA
 * (test/host_audio.c, test/check_audio.py).
 *
 * Data path: the source fills a staging block in main context; it is
 * converted (volume, mono to stereo, 0 -> 1) into a ring of
 * AUDIO_RING_BLOCKS blocks of 0x200 bytes (heap, only while the DAC is
 * open). The L2 DMA sends one block at a time; its completion (IRQ line
 * 0, audio_hw.c) calls audio_dma_done, which starts the next block, or a
 * block of silence if the ring is empty (an underrun: counted, the DMA
 * never stops while a source plays), and posts EV_AUDIO so the main loop
 * refills the ring. The ISR does nothing else (no logging, no source
 * calls). While the transmit runs, the DAC still plays the previous block
 * out of its L2 buffer: double buffering as the vendor feeder 0x802488.
 *
 * Order (vendor aud_voicetip_play 0x211736, aud_pcm_api_start 0x20E06A,
 * aud_pcm_api_stop 0x20E09E, 05-audio.md 5.1):
 *   start: DAC open (clock, digital, VCM, L2 buffer, path, HP ON with the
 *          output shorted, gain) if it is closed; sample rate if it
 *          changed; AUDIO_AMP_WAKE_MS of silence, then the source's
 *          blocks; DMA start, and the amplifier on right after it (the
 *          vendor switches it on just before the first DMA start). The
 *          amplifier on this unit plays nothing for about 200 ms after
 *          it goes on, so the lead in is that long; with a 20 ms lead
 *          in every sound lost its first 200 ms and a key click was
 *          never heard (notes 3.6.8).
 *   end:   the source's last block, then AUDIO_WARM_MS of silence with
 *          the amplifier still on: a new sound at the same rate in that
 *          time replaces the silence at once, without a lead in (warm
 *          start: the DMA and the amplifier keep running). Then the ring
 *          drains, the DMA stops; amplifier off first (vendor order),
 *          then after AUDIO_HOLD_MS without a new sound the DAC is closed
 *          (path off, HP OFF, DAC digital off, clock gated, L2 buffer
 *          freed) and the ring memory returned. The amplifier is never
 *          on without a running DMA.
 * Completion is by IRQ; if line 0 never fires (or storms, audio_hw.c) the
 * player switches to polling the engine from a 2 ms software timer and
 * says so in the log. A DMA that does not complete within AUDIO_STALL_MS
 * stops the playback (logged, counted).
 */
#include "platform.h"
#include "drivers.h"
#include "audio.h"
#if BT
#include "bt.h"
#endif
#if CTRL_OWN
#include "ctrl.h"
#endif

#define POLL_US        2000U		/* service timer while the DMA runs */
#define IRQ_GRACE_MS   30U		/* no IRQ this long after a finished block: poll */
#define AUDIO_STALL_MS 500U

static struct aud_ring ring;
static uint8_t *ring_mem;
static int16_t silence[AUDIO_BLOCK_FRAMES * 2] __attribute__((aligned(8)));
static int16_t stage[AUDIO_BLOCK_FRAMES * 2] __attribute__((aligned(4)));
static uint32_t staged;			/* frames in stage */

static struct audio_source *src;	/* open source, NULL when none */
static const char *src_name;
static uint32_t state;			/* enum audio_state */
static uint32_t rate, channels, volume, gain_cur, vol_cur;	/* vol_cur: volume of gain_cur */
static uint32_t dac_on, dac_rate, amp_on, amp_pending, lead_left, lead_in_left;
static uint32_t pa_pin, pa_variant, polled;
static struct aud_sr sr;
static struct aud_loud loud;		/* plan 21 loudness: coefficients, filter state */
static audio_tap_fn tap;		/* plan 21 visualiser: sees the samples, NULL: none */
static int poll_id, hold_id;		/* timer id + 1, 0 = none (no .data) */
static uint32_t starts, stalls, errors;
static volatile uint32_t ev_pending, last_done_ms;
/* longest time between two DMA completions in a row since the last start
 * (Bluetooth stage 4, plan R6: the next block starts from the completion
 * IRQ, so a late IRQ shows here as a gap above the block period) */
static volatile uint32_t gap_max_us, gap_armed;
static volatile uint64_t last_done_us;
static const uint8_t *volatile restart;	/* block the ISR could not start (engine busy) */

static struct audio_tone tone;
static struct audio_notes notes;

static void service(void);

/* ---- ISR side ------------------------------------------------------------------------ */

void audio_dma_done(void)
{
	const uint8_t *b = aud_ring_done(&ring);
	uint64_t now = uptime_us();

	if (gap_armed && now - last_done_us > gap_max_us)
		gap_max_us = (uint32_t)(now - last_done_us);
	gap_armed = b != 0;
	last_done_us = now;
	last_done_ms = (uint32_t)(now / 1000U);
	if (b && !aud_hal_dma_start(b, AUDIO_BLOCK_BYTES))
		restart = b;
	if (!ev_pending && ev_post(EV_AUDIO, 0, 0) == 0)
		ev_pending = 1;
}

/* ---- main context ------------------------------------------------------------------- */

static void amp(uint32_t on, const char *why)
{
	if (amp_on == on)
		return;
	aud_hal_amp(pa_pin, on);
	amp_on = on;
	log_printf("audio: amplifier %s (GPIO%lu %s): %s", on ? "on" : "off", pa_pin,
		   on ? "high" : "low", why);
}

static void source_close(const char *why)
{
	if (!src)
		return;
	if (src->close)
		src->close(src);
	log_printf("audio: source %s closed (%s): %lu blocks, %lu underruns", src_name, why,
		   ring.done, ring.underruns);
	src = 0;
}

static void push_stage(uint32_t frames)
{
	int16_t *out = (int16_t *)aud_ring_slot(&ring);
	uint32_t g = aud_gain(volume);

	/* the visualiser looks at the source's samples before the volume, timed by
	 * the blocks queued in front of these */
	if (tap)
		tap(src, stage, frames, channels, aud_ring_queued(&ring) * AUDIO_BLOCK_FRAMES);
	/* loudness on: the shelves of the louder end of the ramp (the smaller
	 * boost), so they never lift its gain past full scale */
	aud_loud_convert(&loud, out, stage, frames, channels, gain_cur, g,
			 volume > vol_cur ? volume : vol_cur);
	if (frames < AUDIO_BLOCK_FRAMES)
		aud_silence(out + frames * 2, AUDIO_BLOCK_FRAMES - frames);
	gain_cur = g;
	vol_cur = volume;
	aud_ring_push(&ring);
	staged = 0;
}

static void push_silence(void)
{
	aud_silence((int16_t *)aud_ring_slot(&ring), AUDIO_BLOCK_FRAMES);
	aud_ring_push(&ring);
}

static void begin_drain(void)
{
	state = AUDIO_DRAIN;
	lead_left = aud_blocks_for_ms(AUDIO_WARM_MS, rate, 2);
}

/* Fill the ring: the lead in silence, the source, then the warm silence. */
static void refill(void)
{
	int32_t n;

	while (aud_ring_free(&ring)) {
		if (state == AUDIO_PLAY && lead_in_left) {
			push_silence();
			lead_in_left--;
		} else if (state == AUDIO_PLAY) {
			n = src->fill(src, stage + staged * channels, AUDIO_BLOCK_FRAMES - staged);
			if (n < 0 || (uint32_t)n > AUDIO_BLOCK_FRAMES - staged) {
				if (n != AUDIO_FILL_END) {
					errors++;
					log_printf("audio: source %s fill returned %ld: ended",
						   src_name, (long)n);
				}
				if (staged)
					push_stage(staged);
				source_close("end of stream");
				begin_drain();
				continue;
			}
			staged += (uint32_t)n;
			if (staged == AUDIO_BLOCK_FRAMES)
				push_stage(staged);
			else
				return;		/* nothing more right now */
		} else if (state == AUDIO_DRAIN && lead_left) {
			push_silence();
			if (!--lead_left)
				ring.stop_when_empty = 1;
		} else {
			return;
		}
	}
}

/* Fade the first block not yet started down to 0 and drop the ones after
 * it, so a stop or a replacement does not cut the wave (one block, about
 * 6 ms at 22050 Hz). */
static void fade_cut(void)
{
	uint32_t s = crit_enter(), i, n;
	int16_t *b;

	n = ring.tail + (ring.inflight == AUD_INFLIGHT_RING ? 1U : 0U);
	if (ring.head != n && ring.head - n <= ring.nblk) {
		b = (int16_t *)(ring.mem + (n % ring.nblk) * AUDIO_BLOCK_BYTES);
		for (i = 0; i < AUDIO_BLOCK_FRAMES * 2; i++) {
			b[i] = (int16_t)(b[i] * (int32_t)(AUDIO_BLOCK_FRAMES - 1 - i / 2) /
					 (int32_t)AUDIO_BLOCK_FRAMES);
			if (!b[i])
				b[i] = 1;
		}
		ring.head = n + 1;
	}
	crit_exit(s);
}

/* ms since the last DMA completion. The ISR's time is read before the
 * clock, and the difference is taken as signed: a completion between the
 * two reads then gives 0. Reading the clock first let such a completion
 * make the unsigned difference wrap to about 4e9 ms, which stopped sounds
 * as "DMA stalled: no completion for 0 ms" about once in 40 on the unit
 * (notes 3.6.8). */
static uint32_t since_done_ms(void)
{
	uint32_t last = last_done_ms;
	int32_t d = (int32_t)(uptime_ms() - last);

	return d < 0 ? 0 : (uint32_t)d;
}

static void timer_poll(int id, void *arg)
{
	(void)id;
	(void)arg;
	service();
}

static void hold_expired(int id, void *arg)
{
	(void)id;
	hold_id = 0;
	if (state != AUDIO_HOLD)
		return;
	aud_hal_dac_close();
	dac_on = 0;
	dac_rate = 0;
	mem_free(ring_mem);
	ring_mem = 0;
	state = AUDIO_IDLE;
	if (arg)
		log_printf("audio: released: DAC closed, ring memory freed");
	else
		log_printf("audio: idle %lu ms: DAC closed, ring memory freed", (unsigned long)AUDIO_HOLD_MS);
}

static void stop_timers(void)
{
	if (poll_id)
		timer_stop(poll_id - 1);
	poll_id = 0;
}

/* The DMA is stopped (ring drained, or halted): amplifier off, hold. */
static void to_hold(const char *why)
{
	uint32_t irqs, other, hp;

	amp(0, why);
	amp_pending = 0;
	aud_hal_irq(0);
	stop_timers();
	if (aud_hal_dma_wait_idle(20000))
		log_printf("audio: DMA still busy after the drain");
	aud_hal_stats(&irqs, &other, &hp);
	state = AUDIO_HOLD;
	log_printf("audio: stopped (%s): %lu blocks, %lu underruns, line 0 IRQs %lu (other "
		   "%lu), %s; DAC kept on for %lu ms", why, ring.done, ring.underruns, irqs, other,
		   polled || hp ? "polled" : "IRQ driven", (unsigned long)AUDIO_HOLD_MS);
	if (hold_id)
		timer_stop(hold_id - 1);
	hold_id = timer_start(AUDIO_HOLD_MS * 1000U, 0, hold_expired, 0) + 1;
}

/* Stop the DMA now (replacement, stall, error): amplifier off first. */
static void halt(const char *why)
{
	uint32_t s, t0 = uptime_ms();

	if (state != AUDIO_PLAY && state != AUDIO_DRAIN)
		return;
	amp(0, why);
	fade_cut();
	s = crit_enter();
	ring.stop_when_empty = 1;
	if (ring.inflight == AUD_INFLIGHT_NONE)
		ring.stopped = 1;
	crit_exit(s);
	while (!ring.stopped && uptime_ms() - t0 < 50) {
		if (polled) {
			s = crit_enter();
			if (aud_hal_dma_poll())
				audio_dma_done();
			crit_exit(s);
		}
	}
	source_close(why);
	to_hold(why);
}

/* A new sound while the DMA runs at its rate and the amplifier is on:
 * fade and drop what is queued, close the source, and go on with warm
 * silence (state AUDIO_DRAIN) without stopping the DMA or the amplifier;
 * the new sound then replaces that silence. 1 if so; 0 if the DMA had
 * already run dry (then halted as before: the new sound starts cold). */
static uint32_t cut_warm(const char *why)
{
	uint32_t s, dry;

	fade_cut();
	source_close(why);
	staged = 0;
	lead_in_left = 0;
	s = crit_enter();
	dry = ring.stopped || ring.inflight == AUD_INFLIGHT_NONE;
	if (!dry)
		ring.stop_when_empty = 0;
	crit_exit(s);
	if (dry) {
		halt(why);
		return 0;
	}
	begin_drain();
	return 1;
}

/* Replace what plays: warm if the rate stays and the amplifier is on,
 * otherwise stop it all (amplifier off, DMA stopped). */
static uint32_t replace(uint32_t new_rate)
{
	if (state != AUDIO_PLAY && state != AUDIO_DRAIN)
		return 0;
	if (amp_on && dac_on && dac_rate == new_rate)
		return cut_warm("replaced");
	halt("replaced");
	return 0;
}

static void service(void)
{
	uint32_t s, irqs, other, hp, gap;
	const uint8_t *b;

	ev_pending = 0;
	if (state != AUDIO_PLAY && state != AUDIO_DRAIN)
		return;
	aud_hal_stats(&irqs, &other, &hp);
	if (!polled && (hp || (ring.inflight != AUD_INFLIGHT_NONE && !restart &&
			       !aud_hal_dma_busy() && since_done_ms() > IRQ_GRACE_MS))) {
		polled = 1;
		aud_hal_irq(0);
		log_printf("audio: WARNING %s: completion polled from now on (line 0 IRQs %lu, "
			   "other %lu)", hp ? "line 0 storm, masked" : "no line 0 IRQ for a "
			   "finished block", irqs, other);
	}
	if (polled) {
		s = crit_enter();
		if (aud_hal_dma_poll())
			audio_dma_done();
		crit_exit(s);
		ev_pending = 0;
	}
	b = restart;
	if (b && !aud_hal_dma_busy()) {
		s = crit_enter();
		restart = 0;
		aud_hal_dma_start(b, AUDIO_BLOCK_BYTES);
		crit_exit(s);
	}
	if (amp_pending && ring.done >= 1) {
		amp_pending = 0;
		amp(1, "first block sent, data flows (late start)");
	}
	refill();
	if (state == AUDIO_DRAIN && ring.stopped) {
		to_hold("ring drained");
		return;
	}
	gap = since_done_ms();
	if (ring.inflight != AUD_INFLIGHT_NONE && gap > AUDIO_STALL_MS) {
		stalls++;
		log_printf("audio: DMA stalled: no completion for %lu ms (0x41000c busy %lu), "
			   "stopping", gap, aud_hal_dma_busy());
		ring.inflight = AUD_INFLIGHT_NONE;
		ring.stopped = 1;
		halt("DMA stalled");
	}
}

static void on_event(const struct event *e)
{
	(void)e;
	service();
}

int audio_play_source(struct audio_source *s)
{
	struct aud_sr r;
	const uint8_t *b;
	uint32_t n, st, asic, warm;

	if (!s || !s->fill)
		return -1;
	warm = replace(s->rate);
	if (s->open && s->open(s)) {
		log_printf("audio: source %s: open failed", s->name);
		return -1;
	}
	asic = aud_hal_asic_hz();
	if ((s->channels != 1 && s->channels != 2) || aud_sr_calc(asic, s->rate, &r)) {
		log_printf("audio: source %s refused: %lu channels, %lu Hz (no exact DAC "
			   "divider from %lu Hz)", s->name, s->channels, s->rate, asic);
		if (s->close)
			s->close(s);
		return -1;
	}
	if (warm) {
		/* the DMA plays warm silence (state AUDIO_DRAIN): the source
		 * takes over from the next free ring block */
		src = s;
		src_name = s->name;
		channels = s->channels;
		staged = 0;
		gain_cur = aud_gain(volume);
		vol_cur = volume;
		aud_loud_start(&loud, s->rate);
		lead_in_left = 0;
		state = AUDIO_PLAY;
		gap_max_us = 0;
		refill();
		starts++;
		log_printf("audio: play %s: %lu Hz, %lu channel%s, volume %lu (gain %lu/32768), "
			   "warm start (DMA and amplifier running, no lead in)", src_name, rate,
			   channels, channels == 1 ? "" : "s", volume, gain_cur);
		return 0;
	}
	if (!ring_mem) {			/* none after the boot's first power up (DAC on) */
		ring_mem = mem_alloc(AUDIO_RING_BLOCKS * AUDIO_BLOCK_BYTES);
		if (!ring_mem) {
			log_printf("audio: no memory for the ring (%lu bytes)",
				   (unsigned long)(AUDIO_RING_BLOCKS * AUDIO_BLOCK_BYTES));
			goto fail_src;
		}
	}
	if (!dac_on) {
		if (aud_hal_dac_open()) {
			aud_hal_dac_close();
			mem_free(ring_mem);
			ring_mem = 0;
			goto fail_src;
		}
		dac_on = 1;
		dac_rate = 0;
	}
	if (hold_id)
		timer_stop(hold_id - 1);
	hold_id = 0;
	if (dac_rate != s->rate) {
		if (aud_hal_dac_rate(&r)) {
			hold_id = timer_start(0, 0, hold_expired, 0) + 1;
			state = AUDIO_HOLD;
			goto fail_src;
		}
		dac_rate = s->rate;
		sr = r;
	}
	src = s;
	src_name = s->name;
	rate = s->rate;
	channels = s->channels;
	staged = 0;
	gain_cur = aud_gain(volume);
	vol_cur = volume;
	aud_loud_start(&loud, rate);
	restart = 0;
	aud_ring_init(&ring, ring_mem, AUDIO_RING_BLOCKS, (const uint8_t *)silence);
	n = aud_blocks_for_ms(AUDIO_AMP_WAKE_MS, rate, 1);
	lead_in_left = n;
	state = AUDIO_PLAY;
	refill();
	st = crit_enter();
	b = aud_ring_start(&ring);
	last_done_ms = uptime_ms();
	gap_max_us = 0;
	gap_armed = 0;
	if (b)
		aud_hal_dma_start(b, AUDIO_BLOCK_BYTES);
	crit_exit(st);
	if (!polled)
		aud_hal_irq(1);
	if (b)
		amp(1, "DMA started, the lead in covers its wake up");
	else
		amp_pending = 1;	/* nothing queued (cannot happen: the lead in is) */
	starts++;
	poll_id = timer_start(POLL_US, POLL_US, timer_poll, 0) + 1;
	log_printf("audio: play %s: %lu Hz (set sr %lu), %lu channel%s, volume %lu (gain "
		   "%lu/32768), lead in %lu blocks", src_name, rate, sr.set_sr, channels,
		   channels == 1 ? " (duplicated to L and R)" : "s", volume, gain_cur, n);
	return 0;
fail_src:
	errors++;
	if (s->close)
		s->close(s);
	return -1;
}

/* plan 18: stop now and free the ring memory at once (no warm hold): an
 * alarm ring needs the heap in one piece, and the music's ring held between
 * the stream's freed buffers and the rest split it (unit 1, 2026-11-15) */
void audio_release(void)
{
	halt("released");
	if (hold_id) {
		timer_stop(hold_id - 1);
		hold_id = 0;
	}
	if (state == AUDIO_HOLD)
		hold_expired(0, &hold_id);	/* any non null arg: the log says released */
}

void audio_stop(void)
{
	if (state != AUDIO_PLAY)
		return;
	fade_cut();
	source_close("stopped");
	staged = 0;
	begin_drain();
	refill();
}

void audio_set_volume(uint32_t vol)
{
	volume = vol > 100 ? 100 : vol;
}

uint32_t audio_volume(void)
{
	return volume;
}

/* main context, as push_stage: the next block takes it (faded) */
void audio_set_loudness(uint32_t on)
{
	aud_loud_set(&loud, on);
}

void audio_set_tap(audio_tap_fn fn)
{
	tap = fn;
}

uint32_t audio_busy(void)
{
	return state == AUDIO_PLAY;	/* the warm silence after a sound is not busy */
}

void audio_get_status(struct audio_status *st)
{
	uint32_t hp;

	st->state = state;
	st->src = src_name;
	st->rate = dac_on ? dac_rate : 0;
	st->channels = channels;
	st->volume = volume;
	st->gain = aud_gain(volume);
	st->amp = amp_on;
	st->pa_pin = pa_pin;
	st->pa_variant = pa_variant;
	st->dac_open = dac_on;
	aud_hal_stats(&st->l2_irqs, &st->l2_other, &hp);
	st->polled = polled || hp;
	st->blocks = ring.done;
	st->underruns = ring.underruns;
	st->starts = starts;
	st->stalls = stalls;
	st->errors = errors;
	aud_hal_l2_info(&st->l2_slot, &st->l2_addr, &st->l2_size);
	st->set_sr = dac_on ? sr.set_sr : 0;
	st->queued = dac_on ? aud_ring_queued(&ring) : 0;
	st->dma_gap_us = gap_max_us;
}

void audio_set_pa_pin(uint32_t pin)
{
	if (amp_on || (pin != 0x11 && pin != 0x18))
		return;
	pa_pin = pin;
	log_printf("audio: amplifier pin set to GPIO%lu", pin);
}

void audio_power_off(void)
{
	/* app_power_off 0x20D9DE: hw_pa_enable(0), as the vendor whatever
	 * plays (the IRQs are already masked by the caller) */
	if (!pa_pin)
		return;
	aud_hal_amp(pa_pin, 0);
	amp_on = 0;
}

/* updater.c, just before update mode: everything stops without the IRQs
 * that update mode masks; the DAC stays as it is (the update ends in a
 * reset). */
void upd_before_update(void)
{
#if BT
	bt_stop("update mode");		/* Bluetooth stage 1: radio off first */
#endif
#if CTRL_OWN
	own_stop("update mode");	/* plan 20 M2: our own controller off first */
#endif
	if (state != AUDIO_PLAY && state != AUDIO_DRAIN)
		return;
	halt("update mode");
}

static const char *const state_names[] = { "idle", "play", "drain", "hold" };

const char *audio_state_name(uint32_t s)
{
	return s < 4 ? state_names[s] : "?";
}

void audio_heartbeat(void)
{
	struct audio_status st;

	audio_get_status(&st);
	log_printf("hb: audio %s, source %s, %lu Hz, volume %lu, amp %lu (GPIO%lu), blocks %lu "
		   "underruns %lu queued %lu, line 0 IRQs %lu other %lu%s, starts %lu stalls %lu "
		   "errors %lu", audio_state_name(st.state), st.src, st.rate, st.volume, st.amp,
		   st.pa_pin, st.blocks, st.underruns, st.queued, st.l2_irqs, st.l2_other,
		   st.polled ? " (polled)" : "", st.starts, st.stalls, st.errors);
}

void audio_dump(const char *why)
{
	aud_hal_observe(why);
}

/* ---- built in sounds --------------------------------------------------------------- */

int audio_tone(uint32_t hz, uint32_t ms, uint32_t r, uint32_t a)
{
	replace(r);			/* the static tone source may be the one playing */
	audio_tone_init(&tone, r, hz, ms, a);
	return audio_play_source(&tone.src);
}

int audio_beep(uint32_t n)
{
	if (n >= AUDIO_BEEPS)
		return -1;
	replace(AUDIO_RATE_DEFAULT);	/* the static notes source may be the one playing */
	audio_notes_init(&notes, &audio_beeps[n], AUDIO_RATE_DEFAULT);
	return audio_play_source(&notes.src);
}

void audio_key_click(void)
{
	if (audio_busy() && !(src == &notes.src && notes.def == &audio_beeps[0]))
		return;
	audio_beep(0);
}

/* ---- boot --------------------------------------------------------------------------- */

/* The vendor's amplifier pin choice, app_power_on_check 0x20DD02: one ADC
 * channel 2 reading (repeated once if below 1500 mV), ten readings; if
 * their mean is below 1500 mV or they spread more than 300 mV, a hundred
 * more; if those do too, the flag 0x80313C is set and hw_pa_enable
 * 0x204074 drives GPIO 0x18 instead of BOARD gpio[3]. Reads only (the
 * vendor does it at every boot). */
static void pa_choose(void)
{
	uint32_t mv[100], raw, i, first;

	first = adc_aux_read(&raw);
	if (first < 0x5DC)
		adc_aux_read(&raw);
	for (i = 0; i < 10; i++)
		mv[i] = adc_aux_read(&raw);
	pa_variant = aud_pa_variant(mv, 10);
	log_printf("audio: amplifier pin rule (app_power_on_check 0x20dd02): ADC channel 2 "
		   "%lu mV, then %lu %lu %lu %lu %lu %lu %lu %lu %lu %lu mV: %s", first, mv[0],
		   mv[1], mv[2], mv[3], mv[4], mv[5], mv[6], mv[7], mv[8], mv[9],
		   pa_variant ? "low or unstable, second pass" : "normal");
	if (pa_variant) {
		for (i = 0; i < 100; i++)
			mv[i] = adc_aux_read(&raw);
		pa_variant = aud_pa_variant(mv, 100);
		log_printf("audio: second pass of 100 readings: %s", pa_variant ?
			   "variant flag set (vendor 0x80313c = 1)" : "normal");
	}
	pa_pin = pa_variant ? 0x18U : board_gpio[3];
	log_printf("audio: amplifier enable pin GPIO%lu (BOARD gpio[3] = 0x%02x, variant "
		   "0x18); not driven until the first sound", pa_pin, board_gpio[3]);
}

/* The DAC's first power up after a boot clicks in the speaker, the later ones
 * do not (device 2, 2026-11-22: only the first sound after a restart clicked,
 * as loud at any volume; the first open starts with 0x4000C0 bits 19:18 still
 * set from reset, every later one with them clear). The stock powers the DAC
 * up within 2 s of every boot for its power on voice, so its first power up
 * was never heard as a click at the start of music. Here audio_boot does it
 * with the amplifier pin driven low (the vendor's boot does hw_pa_enable(0),
 * app_entry 0x2012B4) and leaves the DAC in hold: hold_expired closes it after
 * AUDIO_HOLD_MS, as after any sound, and a sound before that takes the open
 * DAC (its ring is allocated then). The microphone counts the hold as in use
 * (mic.c), so the generator's first capture tries again a second later. */
static void first_power_up(void)
{
	aud_hal_amp(pa_pin, 0);
	amp_on = 0;
	if (aud_hal_dac_open()) {
		aud_hal_dac_close();
		log_printf("audio: first DAC power up at boot failed (the first sound may click)");
		return;
	}
	dac_on = 1;
	dac_rate = 0;
	state = AUDIO_HOLD;
	hold_id = timer_start(AUDIO_HOLD_MS * 1000U, 0, hold_expired, 0) + 1;
	log_printf("audio: first DAC power up at boot, amplifier off (its click unheard); DAC kept on "
		   "for %lu ms", (unsigned long)AUDIO_HOLD_MS);
}

void audio_boot(void)
{
	struct aud_sr r;
	uint32_t asic = aud_hal_asic_hz();

	aud_silence(silence, AUDIO_BLOCK_FRAMES);
	src_name = "none";
	volume = AUDIO_VOLUME_DEFAULT;
	aud_hal_observe("as found (reads only)");
	aud_sr_calc(asic, AUDIO_RATE_DEFAULT, &r);
	log_printf("audio: asic clock %lu Hz: %lu Hz would give dac sr = 0x%08lx, set sr = "
		   "0x%08lx (osr %lu, num %lu den %lu, 0x400028=%08lx 0x40002c[15:0]=%04lx "
		   "[31:24]=%lu)", asic, r.rate, r.rate, r.set_sr, r.osr, r.num, r.den, r.r28,
		   r.r2c_lo, r.src_div);
	pa_choose();
	ev_register(EV_AUDIO, on_event);
	first_power_up();
}
