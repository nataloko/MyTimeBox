/*
 * audio.h: the audio output path (block 6, firmware/README.md "Block 6").
 *
 *   source (tone, beeps, raw PCM, later an MP3 decoder)
 *     -> audio.c: main context fills a ring of 0x200 byte stereo blocks
 *        (volume, mono to stereo, 0 -> 1 as the vendor feeder 0x802488)
 *     -> L2 DMA transmit of one block at a time (audio_hw.c), the next
 *        one started from the L2 DMA completion IRQ (line 0)
 *     -> on chip DAC and headphone driver (vendor bring up, audio_hw.c)
 *     -> speaker amplifier, enable pin BOARD gpio[3] = GPIO17 (or 24)
 *
 * Pure parts (audiologic.c, audio_src.c) run on the host in the tests;
 * audio.c runs there too against a model of the hardware (test/host_audio.c);
 * audio_hw.c is the only file that touches registers.
 */
#ifndef AUDIO_H
#define AUDIO_H

#include <stdint.h>

/* ---- PCM source interface ----------------------------------------------------
 *
 * Anything that produces signed 16 bit PCM frames at its own sample rate:
 * the built in tone and beep sources below, raw PCM in memory and later an
 * MP3 decoder. All calls are made in main context by audio.c.
 *
 *   open(s)   called once by audio_play_source; sets s->rate (Hz) and
 *             s->channels (1 or 2) if they are only known now (a decoder
 *             reads the first frame header here). 0 = ok, else refused.
 *   fill(s, buf, frames)
 *             write up to frames frames into buf (interleaved L, R if
 *             channels == 2; frames * channels samples); return how many
 *             were written. Fewer than asked, 0 included, means "nothing
 *             more right now": audio.c calls again later (on the next
 *             block completion) and the DMA plays silence if the ring runs
 *             dry (counted as underruns). AUDIO_FILL_END means the stream
 *             is over (nothing written in that call).
 *   close(s)  called once when the stream ended, was stopped or replaced.
 *
 * The rate must be one the DAC divider can produce exactly (audio_rate_ok;
 * every common rate 8000..48000 is, see aud_sr_calc); it is fixed for the
 * whole stream (a decoder that meets a rate change ends the stream and the
 * caller starts a new one). There is no resampling.
 */
#define AUDIO_FILL_END (-1)

struct audio_source {
	const char *name;
	uint32_t rate;			/* Hz */
	uint32_t channels;		/* 1 or 2 */
	int (*open)(struct audio_source *s);
	int32_t (*fill)(struct audio_source *s, int16_t *buf, uint32_t frames);
	void (*close)(struct audio_source *s);
	void *ctx;			/* for the source's own use */
};

/* ---- audio.c: the player (main context unless marked) ------------------------ */

#define EV_AUDIO           3U		/* platform level event (EV_TIMERS 1, EV_FLASH 2) */
#define AUDIO_BLOCK_BYTES  0x200U	/* DMA block, vendor aud_pcm_open(0, 0x1000, 0x200) */
#define AUDIO_BLOCK_FRAMES (AUDIO_BLOCK_BYTES / 4U)	/* 128 stereo frames */
#define AUDIO_RING_BLOCKS  16U		/* 8 KiB from the heap while the DAC is open */
#define AUDIO_RATE_DEFAULT 22050U	/* the vendor prompts' rate (stock log "dac sr = 0x5622") */
#define AUDIO_LEAD_MS      20U		/* lead in when the amplifier is already on (not used) */
#define AUDIO_AMP_WAKE_MS  250U		/* lead in silence after the amplifier goes on: it plays
					 * nothing for about 200 ms after its enable pin rises
					 * (measured by ear on the unit, notes 3.6.8) */
#define AUDIO_WARM_MS      2000U	/* after a sound: silence fed, amplifier kept on, so a
					 * new sound at the same rate starts at once */
#define AUDIO_HOLD_MS      2000U	/* then DMA stopped, amplifier off, DAC still powered */
#define AUDIO_VOLUME_DEFAULT 55U	/* plan 17: the old 30 on the 0.5 dB curve */

enum audio_state {
	AUDIO_IDLE,			/* DAC off (clock gated), amplifier off */
	AUDIO_PLAY,			/* DMA running, source open */
	AUDIO_DRAIN,			/* source over: the ring plays out, then AUDIO_WARM_MS of
					 * silence with the amplifier on (warm) */
	AUDIO_HOLD,			/* DMA stopped, amplifier off, DAC still powered */
};

struct audio_status {
	uint32_t state;			/* enum audio_state */
	const char *src;		/* current or last source */
	uint32_t rate, channels, volume, gain;	/* gain: Q15 (aud_gain) */
	uint32_t amp, pa_pin, pa_variant, dac_open, polled;
	uint32_t blocks;		/* DMA blocks completed */
	uint32_t underruns;		/* silence blocks played because the ring was empty */
	uint32_t starts, stalls, errors;
	uint32_t l2_irqs, l2_other;	/* line 0 IRQs; IRQs without a TX completion */
	uint32_t l2_slot, l2_addr, l2_size;
	uint32_t set_sr;		/* rate the divider gives (vendor "set sr") */
	uint32_t queued;		/* blocks in the ring */
	uint32_t dma_gap_us;		/* longest time between two DMA completions in a row
					 * since the sound started (the block period plus how
					 * late the completion IRQ ran) */
};

/* Boot, observe only: logs the audio registers as stage 1 left them,
 * runs the vendor's amplifier pin choice on the ADC (as app_power_on_check
 * does at every boot), attaches the line 0 ISR (line stays masked). No
 * audio register is written. */
void audio_boot(void);
/* Play a source (replaces the current one at once). 0 ok, -1 refused (bad
 * rate or channels, open failed, DAC bring up failed, no memory). */
int audio_play_source(struct audio_source *src);
void audio_stop(void);			/* stop now: lead out silence, then as at the end */
void audio_release(void);		/* stop now and free the ring memory (plan 18: an alarm ring) */
void audio_set_volume(uint32_t vol);	/* 0..100, digital (vendor table 0x2A2040) */
uint32_t audio_volume(void);
void audio_set_loudness(uint32_t on);	/* plan 21: the loudness setting */
/* plan 21, the music visualiser (app/vis.c): fn sees every block of the source's
 * samples (frames frames of channels interleaved, before the volume) as it goes
 * into the ring, with ahead frames queued in front of it; main context; NULL: none */
typedef void (*audio_tap_fn)(const struct audio_source *s, const int16_t *pcm, uint32_t frames,
			     uint32_t channels, uint32_t ahead);
void audio_set_tap(audio_tap_fn fn);
uint32_t audio_busy(void);		/* a source plays (not in the warm silence after it) */
void audio_get_status(struct audio_status *st);
const char *audio_state_name(uint32_t state);
void audio_set_pa_pin(uint32_t pin);	/* 0x11 or 0x18; only while idle */
void audio_power_off(void);		/* power off path: amplifier off now (vendor 0x20D9DE) */
void audio_heartbeat(void);
void audio_dump(const char *why);	/* log the audio registers (reads only) */

/* Built in sounds (audio_src.c): tone and the beep set; they use static
 * sources, so a new one replaces the one playing. */
int audio_tone(uint32_t hz, uint32_t ms, uint32_t rate, uint32_t amp);
int audio_beep(uint32_t n);
void audio_key_click(void);		/* beep 0, unless something else plays */

/* Sound effects (plan 16 D7, README "Sound effects"): beeps 8 to 11, in the
 * order of enum audio_fx; app/effects.c plays them through the gate below. */
enum audio_fx { AUDIO_FX_ON, AUDIO_FX_OFF, AUDIO_FX_CONNECT, AUDIO_FX_DISCONNECT, AUDIO_FX_N };
#define AUDIO_FX_BEEP 8U		/* audio_beeps index of AUDIO_FX_ON */
struct aud_fx_ctx {
	uint8_t keyclick;		/* the key click setting */
	uint8_t ring, pause;		/* an alarm rings, or pauses (snooze, unanswered) */
	uint8_t display_off;		/* the charge page: the unit looks switched off */
	uint8_t stream, busy;		/* an A2DP stream; the player plays a source */
};
/* NULL: the effect may play; else the reason it is skipped (pure) */
const char *aud_fx_gate(const struct aud_fx_ctx *c);
const char *aud_fx_name(uint32_t fx);	/* "on", "off", "connect", "disconnect"; NULL: bad */

/* ---- audio_src.c: sources (pure) --------------------------------------------- */

#define AUDIO_TONE_AMP_DEFAULT 8192U	/* -12 dBFS before the volume */
#define AUDIO_RAMP_MS          5U	/* linear fade in and out of every tone */

struct audio_tone {
	struct audio_source src;
	uint32_t hz, amp;
	uint32_t phase, step;		/* Q32 phase accumulator */
	uint32_t pos, total, ramp;	/* frames */
};

/* Sine of hz at rate for ms, peak amp (0..32767), faded in and out over
 * AUDIO_RAMP_MS (at most half the tone); hz must be below rate / 2, hz 0
 * gives silence. Mono. */
void audio_tone_init(struct audio_tone *t, uint32_t rate, uint32_t hz, uint32_t ms,
		     uint32_t amp);
int16_t audio_sine(uint32_t phase);	/* Q32 phase -> -32767..32767 */

struct audio_note {
	uint16_t hz;			/* 0 = rest */
	uint16_t ms;
};

#define AUDIO_BEEPS 12U
struct audio_beep_def {
	const char *name;
	uint16_t amp;
	uint8_t n;
	struct audio_note note[8];
};
extern const struct audio_beep_def audio_beeps[AUDIO_BEEPS];

struct audio_notes {
	struct audio_source src;
	const struct audio_beep_def *def;
	uint32_t i;			/* current note */
	struct audio_tone tone;
};

void audio_notes_init(struct audio_notes *s, const struct audio_beep_def *def,
		      uint32_t rate);
uint32_t audio_notes_frames(const struct audio_beep_def *def, uint32_t rate);

struct audio_pcm {
	struct audio_source src;
	const int16_t *data;
	uint32_t frames, pos;
};

/* Raw PCM in memory: frames frames of channels interleaved samples. */
void audio_pcm_init(struct audio_pcm *p, const int16_t *data, uint32_t frames,
		    uint32_t rate, uint32_t channels);

/* ---- audiologic.c: pure logic (host tested) ----------------------------------- */

/* DAC clock: vendor hw_dac_set_samplerate 0x22E04A and its helpers. */
#define AUD_OSR_N 8U
extern const uint16_t aud_osr_table[AUD_OSR_N];	/* copy of PROG 0x2BCABC */
extern const uint16_t aud_vol_table[17];	/* copy of PROG 0x2A2040, Q10 (aud_vol_from_v8) */
extern const uint8_t aud_gain_codes[8];	/* copy of PROG 0x2BCA5C (hw_dac_set_out_gain) */
#define AUD_OUT_GAIN_IDX 5U		/* aud_pcm_dac_open_hw 0x23F74C: hw_dac_set_out_gain(5) */
#define AUD_SRC_HZ 120000000U		/* hw_dac_set_src_clock literal 0x22E358 */

struct aud_sr {
	uint32_t asic_hz, rate;
	uint32_t err;			/* vendor fraction error of the best ratio, 0 = exact */
	uint32_t num, den;		/* asic / (rate * osr) = num / den */
	uint32_t idx, osr;		/* oversample table index and ratio */
	uint32_t set_sr;		/* vendor "set sr": asic / num * den / osr */
	uint32_t num_w, den_w;		/* written values after the x10 rule (0x22E088) */
	uint32_t src_div;		/* 0x40002C [31:24] (0x22E2EC) */
	uint32_t r28;			/* 0x400028 = den_w << 16 | num_w (0x22E176) */
	uint32_t r2c_lo;		/* 0x40002C [15:0] = (0x10000 - num_w) >> 1 */
};

uint32_t aud_asic_hz(uint32_t pll);	/* hw_clk_get_asic_hz 0x23E3C4 */
/* 0 if an exact divider exists (the vendor only stores num / den then;
 * otherwise it would program stale values, so -1 refuses the rate; err,
 * idx and osr are still the vendor's). */
int aud_sr_calc(uint32_t asic_hz, uint32_t rate, struct aud_sr *r);

/* volume 0..100 -> Q15 gain: 0 silent, v at (v - 100) x 0.5 dB, so 100
 * is unity and 1 is -49.5 dB (README "Volume curve") */
#define AUD_GAIN_UNITY 32768U
uint32_t aud_gain(uint32_t vol);
/* a volume of settings version 8 or older (the vendor curve, Q10 linear
 * between the 17 steps of aud_vol_table) -> the volume of the nearest
 * gain in dB on this curve; 0 stays 0, any other value at least 1 */
uint32_t aud_vol_from_v8(uint32_t old);
/* frames frames of 1 or 2 channel input -> stereo out, gain (Q15, at most
 * AUD_GAIN_UNITY) ramped linearly from g0 at the first frame towards g1
 * (reached by the frame after the last), then every 0 sample replaced by 1
 * (vendor feeder 0x802554..0x80255C) */
void aud_convert(int16_t *out, const int16_t *in, uint32_t frames, uint32_t channels,
		 uint32_t g0, uint32_t g1);
void aud_silence(int16_t *out, uint32_t frames);	/* stereo, value 1 (vendor) */

/* Loudness compensation (plan 21, README "Loudness (plan 21)"): a low shelf
 * and a high shelf with poles at 150 Hz and 6 kHz (Q 0.707) before the volume
 * gain, raising bass and treble by 10 / 49.5 and 4 / 49.5 of the volume's
 * attenuation (+10 dB and +4 dB at volume 1, none at 100), so the total
 * gain stays below unity at every frequency. Main context only. */
#define AUD_LOUD_N         2U		/* shelves: bass, treble */
#define AUD_LOUD_BASS_HZ   150U
#define AUD_LOUD_TREBLE_HZ 6000U

struct aud_loud {
	uint32_t want;			/* the setting */
	uint32_t on;			/* the filters are in the path (want, after a fade) */
	uint32_t rate;			/* the source's rate */
	uint32_t c_rate, c_vol;		/* the coefficients were made for these (0: none) */
	int32_t a[AUD_LOUD_N][3];	/* per shelf the filter's a1 a2 a3 (rate), Q30 */
	int32_t m[AUD_LOUD_N][3];	/* per shelf the mix of v0 v1 v2 (volume), Q29 */
	int32_t s[2][AUD_LOUD_N][2];	/* per channel and shelf the two integrators, Q11 */
};

void aud_loud_set(struct aud_loud *f, uint32_t on);	/* from the next block, faded */
/* a source starts at rate: the filters' state cleared, the setting taken as
 * it is (no fade) */
void aud_loud_start(struct aud_loud *f, uint32_t rate);
/* the coefficients for vol (0 counts as 1) at the source's rate, made only
 * when either changed */
void aud_loud_coefs(struct aud_loud *f, uint32_t vol);
/* aud_convert with the shelves of volume vol when the setting is on (pass the
 * louder end of the ramp: its boost is the smaller one); off, exactly
 * aud_convert. The block after a switch fades between the two. */
void aud_loud_convert(struct aud_loud *f, int16_t *out, const int16_t *in, uint32_t frames,
		      uint32_t channels, uint32_t g0, uint32_t g1, uint32_t vol);

/* Ring of DMA blocks: main context produces, the DMA completion consumes.
 * head and tail count blocks (free running); the block at tail is the one
 * being sent while inflight == AUD_INFLIGHT_RING, and stays out of the
 * producer's reach until its completion. */
enum { AUD_INFLIGHT_NONE, AUD_INFLIGHT_RING, AUD_INFLIGHT_SILENCE };

struct aud_ring {
	uint8_t *mem;			/* nblk * AUDIO_BLOCK_BYTES */
	const uint8_t *silence;		/* AUDIO_BLOCK_BYTES of silence */
	uint32_t nblk;
	volatile uint32_t head, tail;
	volatile uint32_t inflight;
	volatile uint32_t stop_when_empty;	/* drain: no silence, stop the DMA */
	volatile uint32_t done;		/* blocks completed */
	volatile uint32_t underruns;
	volatile uint32_t stopped;	/* the DMA ran dry while draining */
};

void aud_ring_init(struct aud_ring *q, uint8_t *mem, uint32_t nblk, const uint8_t *silence);
uint32_t aud_ring_free(const struct aud_ring *q);	/* blocks the producer may write */
uint32_t aud_ring_queued(const struct aud_ring *q);	/* written, not yet completed */
uint8_t *aud_ring_slot(struct aud_ring *q);		/* next block to write (free > 0) */
void aud_ring_push(struct aud_ring *q);			/* that block is written */
/* Drop the blocks not yet started (the in flight one stays). Call with
 * the DMA completion masked. */
void aud_ring_flush(struct aud_ring *q);
/* First block to send, NULL if nothing is queued (call with the DMA idle). */
const uint8_t *aud_ring_start(struct aud_ring *q);
/* DMA completion (ISR): frees the block just sent and returns the next one
 * to send: a ring block, the silence block on an underrun, or NULL when
 * draining and the ring is empty (the DMA stops). */
const uint8_t *aud_ring_done(struct aud_ring *q);

/* Vendor amplifier pin choice (app_power_on_check 0x20DD02): readings of
 * the ADC channel 2 in mV. 1 if they mark the board variant with the
 * amplifier on GPIO 0x18: mean below 1500 mV (0x5DC) or max > min + 300. */
uint32_t aud_pa_variant(const uint32_t *mv, uint32_t n);

/* Blocks of silence for ms at rate, at least min. */
uint32_t aud_blocks_for_ms(uint32_t ms, uint32_t rate, uint32_t min);

/* ---- HAL (audio_hw.c on the target, a model in test/host_audio.c) ------------- */

uint32_t aud_hal_asic_hz(void);
int aud_hal_dac_open(void);		/* vendor aud_pcm_dac_open_hw order; 0 ok */
int aud_hal_dac_rate(const struct aud_sr *r);	/* vendor hw_dac_set_samplerate; 0 ok */
void aud_hal_dac_close(void);		/* vendor aud_pcm_dac_close_hw order */
void aud_hal_amp(uint32_t pin, uint32_t on);	/* vendor hw_pa_enable 0x204074 */
/* L2 buffer of the DAC (DMA id 1) after aud_hal_dac_open */
void aud_hal_l2_info(uint32_t *slot, uint32_t *addr, uint32_t *size);
/* Start a transmit of len bytes (ISR safe). 0 if the engine was still busy. */
uint32_t aud_hal_dma_start(const void *buf, uint32_t len);
uint32_t aud_hal_dma_busy(void);
/* Polled completion: 1 if the transmit we started is over (acknowledged). */
uint32_t aud_hal_dma_poll(void);
/* Wait until the engine is idle, aborting as the vendor 0x22E4FA after
 * timeout_us. 0 idle, -1 still busy. */
int aud_hal_dma_wait_idle(uint32_t timeout_us);
void aud_hal_irq(uint32_t on);		/* IRQ line 0 enable */
void aud_hal_stats(uint32_t *irqs, uint32_t *other, uint32_t *polled);
void aud_hal_observe(const char *why);	/* register dump, reads only */
/* called by the HAL when a transmit completed (from the line 0 ISR, or
 * from aud_hal_dma_poll's caller); ISR safe */
void audio_dma_done(void);

#endif
