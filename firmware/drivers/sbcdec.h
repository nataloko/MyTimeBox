/*
 * sbcdec.h: SBC frames (Bluetooth stage 3, README "Bluetooth stage 3").
 *
 * A thin API over the vendored Bluedroid decoder (third_party/sbc-bluedroid,
 * Apache-2.0, built in ARM state by build.sh): the frame header (pure, so the
 * jitter queue can check and size frames before they are queued) and the
 * decode of exactly one frame to interleaved 16 bit stereo PCM (mono
 * streams are duplicated to both channels). A2DP media payloads carry
 * several frames; the caller splits them (a2dp.c).
 *
 * Pure apart from the decoder: runs on the host in the tests
 * (test/host_sbc.c, test/check_sbc.py against ffmpeg).
 */
#ifndef SBCDEC_H
#define SBCDEC_H

#include <stdint.h>

#define SBC_SYNC          0x9CU
#define SBC_HDR_LEN       4U
#define SBC_FRAME_SAMPLES 128U		/* most per frame: 16 blocks x 8 subbands */
#define SBC_FRAME_MAX     524U		/* longest frame: dual channel, 8 subbands, 16
					 * blocks, bitpool 128 */
#define SBC_BITPOOL_MAX   250U		/* A2DP's maximum (the format allows 256) */

enum sbc_mode { SBC_MONO, SBC_DUAL, SBC_STEREO, SBC_JOINT };

struct sbc_hdr {
	uint32_t rate;			/* 16000, 32000, 44100, 48000 */
	uint32_t blocks;		/* 4, 8, 12, 16 */
	uint32_t mode;			/* enum sbc_mode */
	uint32_t channels;		/* 1 (mono) or 2 */
	uint32_t snr;			/* allocation method: 0 loudness, 1 SNR */
	uint32_t subbands;		/* 4 or 8 */
	uint32_t bitpool;
	uint32_t len;			/* frame bytes, header included */
	uint32_t samples;		/* PCM frames per channel: blocks x subbands */
};

/* Parse the 4 header bytes at b (n bytes available). 0 if they are an SBC
 * header with a bitpool the format allows (2..16 x subbands for mono and
 * dual channel, 2..32 x subbands for stereo and joint stereo, at most
 * SBC_BITPOOL_MAX); -1 otherwise. The CRC is checked by sbc_decode. */
int sbc_hdr_parse(const uint8_t *b, uint32_t n, struct sbc_hdr *h);

enum sbc_err {
	SBC_OK, SBC_E_HEADER, SBC_E_SHORT, SBC_E_CRC, SBC_E_DECODE,
};

struct sbc_dec;			/* decoder state, sbc_dec_size() bytes (heap) */

uint32_t sbc_dec_size(void);
void sbc_dec_init(struct sbc_dec *d);
/* Decode the frame at f (n bytes, exactly one frame or more) into pcm
 * (SBC_FRAME_SAMPLES x 2 int16, interleaved L R), *frames = PCM frames
 * written. The decoder is reset when the rate, mode or subbands change
 * (its filter state belongs to one stream format). */
enum sbc_err sbc_decode(struct sbc_dec *d, const uint8_t *f, uint32_t n, int16_t *pcm,
			uint32_t *frames);
const char *sbc_err_name(uint32_t e);

#endif
