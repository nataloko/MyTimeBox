/*
 * audiocmd.c: the audio host commands (block 6), called by cmd_handle
 * (commands.c) in main context; replies are single "@@" lines
 * (tools/tbx.py tone, beep, volume, audio, keyclick):
 *
 *   @@TBX TONE <hz> <ms> [rate]
 *       sine of hz (20..20000, below rate / 2) for ms (1..60000) at rate
 *       (4000..48000, default 22050), peak -12 dBFS before the volume:
 *       "@@TONE ok hz=<hz> ms=<ms> rate=<rate> setsr=<rate the divider
 *       gives> amp=<peak> vol=<0..100>", "@@TONE err hz <hz> rate <rate>"
 *       (hz too high for the rate), "@@TONE err start rate <rate>" (no
 *       exact divider, DAC bring up failed: the log says why)
 *   @@TBX BEEP <n>
 *       built in sound n (0 click, 1 beep, 2 double, 3 alarm, 4 chime,
 *       5 up, 6 down, 7 error, 8 to 11 the sound effects): "@@BEEP ok n=<n> name=<name> ms=<length>",
 *       "@@BEEP err n=<n> count=<sounds>", "@@BEEP err start n=<n>"
 *   @@TBX VOLUME <0..100>
 *       "@@VOLUME ok <v> gain=<Q15 gain>"; saved in the settings (volume.c:
 *       one short log line; in BT=1 builds the phone is told over AVRCP)
 *   @@TBX AUDIO               "@@AUDIO state=.. (see status_line)"
 *   @@TBX AUDIO STOP          stops (lead out, amplifier off), then the same
 *                             line as "@@AUDIO stop state=.."
 *   @@TBX AUDIO DUMP          logs the audio registers (reads only), then
 *                             "@@AUDIO dump state=.."
 *   @@TBX AUDIO PA <17|24>    amplifier pin (only while no sound plays),
 *                             then "@@AUDIO pa state=.."
 *   @@TBX KEYCLICK <0|1>      "@@KEYCLICK ok <0|1>"; saved in the settings
 *   @@TBX EFFECT ON|OFF|CONNECT|DISCONNECT
 *       a sound effect through its gate (effects.c): "@@EFFECT ok <name>" or
 *       "@@EFFECT err <reason>" (keyclick off, alarm ring, alarm pause, display
 *       off, streaming, busy, start failed)
 *   @@TBX PLAY VOICE <n>      voice prompt n (block 7, voice.c): "@@PLAY ok
 *       VOICE <n> addr=<hex> bytes=<n> rate=<Hz> ch=<n> kbps=<first frame>
 *       lead=<bytes before it> ram=<decoder bytes> heap=<with headers>",
 *       "@@PLAY err novoice" (no VOICE index), "@@PLAY err noentry VOICE
 *       <n> count=<n>", "@@PLAY err start VOICE <n>" (the log says why)
 *   @@TBX MP3BENCH <n> [frames]
 *       decodes up to frames frames (default 100) of prompt n without
 *       output, timed with timer A: "@@MP3BENCH ok n=<n> frames=<decoded>
 *       errors= resyncs= lead= rate= ch= kbps=<min>-<max> reads=
 *       bytes= cold=<min>/<avg>/<max> warm=<min>/<avg>/<max> (us per
 *       MP3Decode call: the first 3 of the stream, the rest) readmax=<us>
 *       ram= heap= sum=<VOICE checksum: none|pending|ok|BAD> end=<frames
 *       (as many as asked) or why it ended earlier>", "@@MP3BENCH err novoice|busy", "@@MP3BENCH err noentry
 *       n=<n> count=<n>", "@@MP3BENCH err open n=<n>"
 *
 * TONE and BEEP while Bluetooth audio streams (BT=1 builds, stage 4 D6:
 * either would cut the stream): "@@TONE err streaming", "@@BEEP err
 * streaming n=<n>".
 *
 * Every AUDIO reply comes after a line with the decoder figures of the
 * current or last prompt (the AUDIO line itself is unchanged, and a log
 * line holds at most 255 characters): "@@MP3 src=<voice|none> frames=
 * errors= resyncs= lead= samples= cold=<max us of the first 3>
 * avg=<us> max=<us> (warm) readmax=<us> end=<why it ended|playing>", and
 * in BT=1 builds then the Bluetooth stream's sink (current or last,
 * bt/bt_host.c): "@@A2DP a2dp=<off|connected|open|streaming> rate=
 * bitpool= sink=<closed|buffering|playing> streams= packets= lost= bad=
 * frag= badin= overruns= dropped= underruns= level=<us> qmin=<us>
 * qmax=<us> ppm= ppmmin= ppmmax= inserts= drops= dec=<avg us>
 * dmagap=<longest us between two DMA completions> delay=<0.1 ms sent>
 * nosink= refused=".
 *
 * Arguments of %lu are cast to unsigned long (the same source runs on the
 * host in test/host_audio.c).
 */
#include "app.h"
#include "drivers.h"
#include "audio.h"
#include "mp3src.h"
#include "bt_host.h"

#define UL(x) ((unsigned long)(x))

static uint32_t avg(const struct mp3_time *t)
{
	return t->n ? (uint32_t)(t->sum / t->n) : 0;
}

static void status_line(const char *what)
{
	static const struct mp3_stats none;
	const struct mp3_src *v = voice_source();
	const struct mp3_stats *m = v ? &v->st : &none;
	struct audio_status st;

	log_bare("@@MP3 src=%s frames=%lu errors=%lu resyncs=%lu lead=%lu samples=%lu cold=%lu "
		 "avg=%lu max=%lu readmax=%lu end=%s", v ? "voice" : "none", UL(m->frames),
		 UL(m->errors), UL(m->resyncs), UL(m->lead), UL(m->samples), UL(m->cold.max),
		 UL(avg(&m->warm)), UL(m->warm.max), UL(m->read_us_max),
		 !v ? "none" : m->end ? m->end : "playing");
#if BT
	bt_host_a2dp_reply();
#endif
	audio_get_status(&st);
	log_bare("@@AUDIO %sstate=%s src=%s rate=%lu setsr=%lu ch=%lu vol=%lu gain=%lu "
		 "amp=%lu pa=%lu variant=%lu dac=%lu blocks=%lu underruns=%lu queued=%lu "
		 "irqs=%lu other=%lu polled=%lu starts=%lu stalls=%lu errors=%lu slot=%lu "
		 "keyclick=%u", what, audio_state_name(st.state), st.src, UL(st.rate),
		 UL(st.set_sr), UL(st.channels), UL(st.volume), UL(st.gain), UL(st.amp),
		 UL(st.pa_pin), UL(st.pa_variant), UL(st.dac_open), UL(st.blocks),
		 UL(st.underruns), UL(st.queued), UL(st.l2_irqs), UL(st.l2_other),
		 UL(st.polled), UL(st.starts), UL(st.stalls), UL(st.errors), UL(st.l2_slot),
		 settings_get()->keyclick);
}

static void tone(const struct cmd *c)
{
	uint32_t rate = c->value3 ? c->value3 : AUDIO_RATE_DEFAULT;
	struct audio_status st;

#if BT
	if (bt_host_streaming()) {	/* it would cut the stream (stage 4 D6) */
		log_bare("@@TONE err streaming");
		return;
	}
#endif
	if (c->value * 2 >= rate) {
		log_bare("@@TONE err hz %lu rate %lu", UL(c->value), UL(rate));
		return;
	}
	if (audio_tone(c->value, c->value2, rate, AUDIO_TONE_AMP_DEFAULT)) {
		log_bare("@@TONE err start rate %lu", UL(rate));
		return;
	}
	audio_get_status(&st);
	log_bare("@@TONE ok hz=%lu ms=%lu rate=%lu setsr=%lu amp=%lu vol=%lu", UL(c->value),
		 UL(c->value2), UL(rate), UL(st.set_sr), UL(AUDIO_TONE_AMP_DEFAULT),
		 UL(audio_volume()));
}

static void beep(uint32_t n)
{
	if (n >= AUDIO_BEEPS) {
		log_bare("@@BEEP err n=%lu count=%lu", UL(n), UL(AUDIO_BEEPS));
		return;
	}
#if BT
	if (bt_host_streaming()) {	/* it would cut the stream (stage 4 D6) */
		log_bare("@@BEEP err streaming n=%lu", UL(n));
		return;
	}
#endif
	if (audio_beep(n)) {
		log_bare("@@BEEP err start n=%lu", UL(n));
		return;
	}
	log_bare("@@BEEP ok n=%lu name=%s ms=%lu", UL(n), audio_beeps[n].name,
		 UL(audio_notes_frames(&audio_beeps[n], AUDIO_RATE_DEFAULT) * 1000U /
		    AUDIO_RATE_DEFAULT));
}

static void play_voice(uint32_t n)
{
	const struct mp3_src *v;
	int r = voice_play(n);

	if (r == -1) {
		log_bare("@@PLAY err novoice");
	} else if (r == -2) {
		log_bare("@@PLAY err noentry VOICE %lu count=%lu", UL(n), UL(voice_index()->n));
	} else if (r == -4) {
		log_bare("@@PLAY err bt VOICE %lu", UL(n));	/* radio on (Bluetooth stage 2) */
	} else if (r) {
		log_bare("@@PLAY err start VOICE %lu", UL(n));
	} else {
		v = voice_source();
		log_bare("@@PLAY ok VOICE %lu addr=%08lx bytes=%lu rate=%lu ch=%lu kbps=%lu "
			 "lead=%lu ram=%lu heap=%lu", UL(n), UL(voice_addr(n)),
			 UL(voice_index()->e[n].size), UL(v->src.rate), UL(v->src.channels),
			 UL(v->st.kbps_first), UL(v->st.lead), UL(v->st.ram), UL(v->st.heap));
	}
}

static void mp3bench(uint32_t n, uint32_t frames)
{
	const struct mp3_src *b;
	const struct mp3_stats *m;
	int r = voice_bench(n, frames);

	if (r == -1 || r == -4 || r == -5) {
		log_bare("@@MP3BENCH err %s", r == -1 ? "novoice" : r == -4 ? "busy" : "bt");
		return;
	}
	if (r == -2) {
		log_bare("@@MP3BENCH err noentry n=%lu count=%lu", UL(n), UL(voice_index()->n));
		return;
	}
	if (r) {
		log_bare("@@MP3BENCH err open n=%lu", UL(n));
		return;
	}
	b = voice_bench_result();
	m = &b->st;
	log_bare("@@MP3BENCH ok n=%lu frames=%lu errors=%lu resyncs=%lu lead=%lu rate=%lu ch=%lu "
		 "kbps=%lu-%lu reads=%lu bytes=%lu cold=%lu/%lu/%lu warm=%lu/%lu/%lu readmax=%lu "
		 "ram=%lu heap=%lu sum=%s end=%s", UL(n), UL(m->frames), UL(m->errors),
		 UL(m->resyncs), UL(m->lead), UL(b->src.rate), UL(b->src.channels),
		 UL(m->kbps_min), UL(m->kbps_max), UL(b->in.reads), UL(b->in.bytes),
		 UL(m->cold.min), UL(avg(&m->cold)), UL(m->cold.max), UL(m->warm.min),
		 UL(avg(&m->warm)), UL(m->warm.max), UL(m->read_us_max), UL(m->ram), UL(m->heap),
		 voice_sum_state(), m->end);
}

void audio_cmd(const struct cmd *c)
{
	struct settings s = *settings_get();

	/* the block 7 commands outside the switch: its case table stays a byte
	 * table (check.py scans literal pools for addresses) */
	if (c->type == CMD_PLAY) {
		play_voice(c->value);
		return;
	}
	if (c->type == CMD_EFFECT) {
		const char *why = effect_play(c->value);

		if (why)
			log_bare("@@EFFECT err %s", why);
		else
			log_bare("@@EFFECT ok %s", aud_fx_name(c->value));
		return;
	}
	if (c->type == CMD_MP3BENCH) {
		mp3bench(c->value, c->value2);
		return;
	}
	switch (c->type) {
	case CMD_TONE:
		tone(c);
		break;
	case CMD_BEEP:
		beep(c->value);
		break;
	case CMD_VOLUME:
		volume_set(c->value, VOL_HOST);	/* with AVRCP up the phone's slider follows */
		log_bare("@@VOLUME ok %lu gain=%lu", UL(audio_volume()),
			 UL(aud_gain(audio_volume())));
		break;
	case CMD_AUDIO:
		status_line("");
		break;
	case CMD_AUDIO_STOP:
		audio_stop();
		status_line("stop ");
		break;
	case CMD_AUDIO_DUMP:
		audio_dump("on request (reads only)");
		status_line("dump ");
		break;
	case CMD_AUDIO_PA:
		audio_set_pa_pin(c->value);
		status_line("pa ");
		break;
	case CMD_KEYCLICK:
		s.keyclick = (uint8_t)c->value;
		settings_update(&s, "host: key click");
		log_bare("@@KEYCLICK ok %lu", UL(c->value));
		break;
	default:
		break;
	}
}
