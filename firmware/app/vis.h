/*
 * vis.h: the music visualiser (plan 21, README "Music visualiser (plan 21)").
 *
 * Pure parts (analysis and drawing, host tested in test/host_vis.c) and the
 * glue that runs them while Bluetooth music streams with the music display
 * setting VIS (app/vis.c).
 */
#ifndef VIS_H
#define VIS_H

#include <stdint.h>

#define VIS_BANDS     16U		/* log spaced, 60 Hz .. 5 kHz */
#define VIS_FPS       20U		/* frames a second (VIS_FRAME_US apart) */
#define VIS_FRAME_US  50000U
#define VIS_HOPS      40U		/* analysis results a second */
#define VIS_RES_N     6U		/* results waiting for their play time */
#define VIS_LEVEL_MAX 256U		/* a level of 256 fills the 16 rows */
#define VIS_MAXCOL    16U		/* colours of a frame at most (4 bits a pixel) */
#define VIS_FIR_N     48U		/* taps of the decimation filter */
#define VIS_DEC       4U		/* the input rate to the decimated rate (11,025 or 12,000 Hz) */
#define VIS_LOW       8U		/* bands 0..7 run at a quarter of the decimated rate */
#define VIS_WAVE_N    40U		/* waveform columns kept (24 to find the start, 16 shown) */
#define VIS_SCOPE_N   16U		/* left and right pairs a result (every 64th input frame) */
#define VIS_SPARKS    24U		/* particles of the sparks */
#define VIS_RIPPLES   4U		/* rings of the ripples */

enum { VIS_BARS, VIS_MIRROR, VIS_METER, VIS_WATERFALL, VIS_PULSE, VIS_WAVE, VIS_SUNBURST, VIS_FIRE,
       VIS_SPARK, VIS_RIPPLE, VIS_SCOPE, VIS_EQ, VIS_NSTYLES };

/* the filter tables (vis.c): the decimation low pass (half of its symmetric
 * taps, Q15) and the band filters (44.1 and 48 kHz input; a1, a2, a3, Q30) */
extern const int16_t vis_fir[VIS_FIR_N / 2];
extern const int32_t vis_svf[2][VIS_BANDS][3];
/* 16 directions clockwise from straight up, x and y of a step of 256 (sunburst, sparks) */
extern const int16_t vis_dir[16][2];

/* one analysis result: what plays at due_us */
struct vis_res {
	uint64_t due_us;
	uint8_t band[VIS_BANDS];	/* 0..255, VIS_LEVEL_MAX - 1 at the top */
	uint8_t lv[2];			/* left and right level, same scale */
	int8_t wave[16];		/* the waveform, -127..127 */
	uint8_t beat;			/* 0: none, else a beat of that strength (1..255) */
	int8_t sx[VIS_SCOPE_N], sy[VIS_SCOPE_N];	/* left and right samples, -127..127 */
};

/* the analysis of one stream (1,144 bytes on the ARM, on the heap while it runs) */
struct vis_an {
	uint32_t rate, hop;		/* input rate, decimated samples a hop (a multiple of 4) */
	uint32_t hop_u, lo_u;		/* log2 of hop and of hop / 4, Q8 */
	uint32_t us_q20;		/* microseconds an input frame, Q20 */
	const int32_t (*coef)[3];	/* the band filters for this rate */
	int16_t fir[2 * VIS_FIR_N];	/* the last mono input samples, a ring written twice
					 * (at i and i + VIS_FIR_N), so the window is in one piece */
	uint32_t fir_pos, phase, n;	/* ring position, input frames to the next output, hop count */
	int16_t lo[8];			/* the last decimated samples for the low bands' filter */
	uint32_t lo_pos;
	int32_t s[VIS_BANDS][2];	/* the band filters' two integrators each */
	uint32_t mag[VIS_BANDS];	/* band magnitude (|output| >> 8) summed over the hop */
	uint32_t ch[2];			/* left and right |sample| summed over the hop */
	uint32_t frames;		/* input frames of the hop */
	int32_t wsum;			/* the waveform column being summed */
	uint32_t wn;			/* samples in it (4 make a column) */
	int16_t wave[VIS_WAVE_N];	/* the last waveform columns, a ring */
	uint32_t wpos;			/* where the next column goes (the oldest) */
	int32_t ref, mref, wpk;		/* automatic gains: bands, meter (log2 Q8), wave (peak) */
	int32_t bavg;			/* the bass's running average (log2 Q8) */
	uint32_t bquiet;		/* hops until the next beat may come (refractory time) */
	int16_t scope[VIS_SCOPE_N][2];	/* the last left and right pairs, a ring */
	uint32_t spos, sphase;		/* where the next pair goes; input frames to it */
	int32_t spk;			/* the scope's peak gain */
	uint32_t beats;			/* beats found */
	struct vis_res res[VIS_RES_N];	/* waiting results, oldest first */
	uint32_t nres;
	uint32_t made, dropped;		/* results made; dropped (the queue was full) */
};

/* the picture's state between frames */
struct vis_view {
	uint16_t lev[VIS_BANDS], pk[VIS_BANDS];	/* shown levels and peak dots, 0..256 */
	uint8_t hold[VIS_BANDS];	/* frames the peak dot still holds */
	uint16_t mlev[2], mpk[2];	/* the meter */
	uint8_t mhold[2];
	int8_t wave[16];
	int8_t sx[VIS_SCOPE_N], sy[VIS_SCOPE_N];
	uint8_t beat, fresh;		/* the last beat's strength; the scope points are new */
	uint8_t style;			/* the style hist belongs to */
	uint8_t hist[256];		/* waterfall rows (palette index), fire heat (0..255) or
					 * glow (0..7: pulse, sparks, ripples, scope) */
	uint8_t dist[256];		/* each pixel's distance from the centre in half pixels */
	uint32_t rng;			/* the flicker's and the sparks' random numbers */
	struct vis_spark {
		int16_t x, y, vx, vy;	/* Q8 pixels, pixels a frame */
		uint8_t life;		/* frames left, 0: free */
	} sp[VIS_SPARKS];
	uint16_t rip_r[VIS_RIPPLES];	/* ring radius, half pixels Q4 */
	uint8_t rip_life[VIS_RIPPLES];	/* frames left, 0: free */
};

/* 1 if the rate has filter tables (44,100 and 48,000 Hz); the state cleared */
uint32_t vis_an_start(struct vis_an *a, uint32_t rate);
/* frames frames (channels 1 or 2, interleaved) handed to the DAC ring at now_us,
 * with ahead frames queued in front of them (their play time follows) */
void vis_an_feed(struct vis_an *a, const int16_t *pcm, uint32_t frames, uint32_t channels,
		 uint64_t now_us, uint32_t ahead);
/* the results due by until_us merged into r (bands and levels: the largest, wave:
 * the latest) and taken off the queue; how many */
uint32_t vis_an_take(struct vis_an *a, uint64_t until_us, struct vis_res *r);

void vis_view_reset(struct vis_view *v);
/* one frame: r the merged new results (NULL: none, the levels fall) */
void vis_view_step(struct vis_view *v, const struct vis_res *r, uint32_t style);
/* the picture of style into pix (palette indices) and pal (VIS_MAXCOL entries);
 * rainbow 0: rgb (the hour colour) shaded by level, 1: the rainbow; returns the
 * colours used */
uint32_t vis_render(struct vis_view *v, uint32_t style, uint32_t rainbow, const uint8_t *rgb,
		    uint8_t *pix, uint8_t (*pal)[3]);

/* ---- the glue (app/vis.c, BT=1 builds) ------------------------------------------------ */

struct audio_source;
/* bt_host.c: the A2DP sink's source when a stream starts, NULL when it closed */
void vis_stream(const struct audio_source *s);
/* the music display setting may have changed (MUSICDISP, SETTINGS LOAD) */
void vis_update(void);
/* clock.c: the visualiser owns the main page (it sends its own frames) */
uint32_t vis_draws(void);

struct vis_stats {
	uint32_t run, frames, same, busy, results, dropped, nomem;
};
void vis_get_stats(struct vis_stats *s);

#endif
