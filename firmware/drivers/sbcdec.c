/*
 * sbcdec.c: SBC frame header and one frame decode (Bluetooth stage 3,
 * README "Bluetooth stage 3"; interface in sbcdec.h).
 *
 * Decoder: Bluedroid / Open Interface fixed point SBC decoder
 * (third_party/sbc-bluedroid, Apache-2.0, from BTstack v1.8.3), built in
 * ARM state with -O2 (build.sh); its state is one block of
 * CODEC_DATA_WORDS(2, SBC_CODEC_FAST_FILTER_BUFFERS) words (subband samples
 * of one frame and the synthesis history of both channels) plus its
 * context, together sbc_dec_size() bytes, allocated by the caller. Output
 * is interleaved 16 bit stereo (pcmStride 2: a mono stream is copied to
 * both channels by the decoder). The state is cleared and the decoder
 * reset at the first frame and whenever the format changes.
 *
 * Frame length (A2DP 1.3 section 12.9, the SBC frame header): 4 header
 * bytes, 4 bits of scale factor per subband and channel, then the samples:
 * mono and dual channel blocks x channels x bitpool bits, stereo blocks x
 * bitpool, joint stereo subbands (the join bits) + blocks x bitpool, padded
 * to whole bytes.
 */
#include "platform.h"
#include "sbcdec.h"
#include "oi_codec_sbc.h"

struct sbc_dec {
	OI_CODEC_SBC_DECODER_CONTEXT ctx;
	OI_UINT32 data[CODEC_DATA_WORDS(2, SBC_CODEC_FAST_FILTER_BUFFERS)];
	uint32_t fmt;			/* rate, mode, subbands of the stream; 0 = none */
};

static const uint16_t rates[4] = { 16000, 32000, 44100, 48000 };

int sbc_hdr_parse(const uint8_t *b, uint32_t n, struct sbc_hdr *h)
{
	uint32_t ch, max, bits;

	if (n < SBC_HDR_LEN || b[0] != SBC_SYNC)
		return -1;
	h->rate = rates[b[1] >> 6];
	h->blocks = 4U * ((uint32_t)(b[1] >> 4 & 3) + 1U);
	h->mode = (uint32_t)(b[1] >> 2) & 3U;
	h->snr = (uint32_t)(b[1] >> 1) & 1U;
	h->subbands = b[1] & 1 ? 8U : 4U;
	h->bitpool = b[2];
	ch = h->mode == SBC_MONO ? 1U : 2U;
	h->channels = ch;
	h->samples = h->blocks * h->subbands;
	max = (h->mode == SBC_MONO || h->mode == SBC_DUAL ? 16U : 32U) * h->subbands;
	if (h->bitpool < 2 || h->bitpool > max || h->bitpool > SBC_BITPOOL_MAX)
		return -1;
	if (h->mode == SBC_MONO || h->mode == SBC_DUAL)
		bits = h->blocks * ch * h->bitpool;
	else if (h->mode == SBC_STEREO)
		bits = h->blocks * h->bitpool;
	else
		bits = h->subbands + h->blocks * h->bitpool;
	h->len = SBC_HDR_LEN + 4U * h->subbands * ch / 8U + (bits + 7U) / 8U;
	return h->len <= SBC_FRAME_MAX ? 0 : -1;
}

uint32_t sbc_dec_size(void)
{
	return sizeof(struct sbc_dec);
}

void sbc_dec_init(struct sbc_dec *d)
{
	d->fmt = 0;
}

enum sbc_err sbc_decode(struct sbc_dec *d, const uint8_t *f, uint32_t n, int16_t *pcm,
			uint32_t *frames)
{
	struct sbc_hdr h;
	const OI_BYTE *p = f;
	OI_UINT32 left, bytes = SBC_FRAME_SAMPLES * 2U * sizeof(int16_t);
	OI_STATUS s;
	uint32_t fmt;

	*frames = 0;
	if (sbc_hdr_parse(f, n, &h))
		return SBC_E_HEADER;
	if (h.len > n)
		return SBC_E_SHORT;
	left = h.len;
	fmt = 0x80000000U | h.rate << 8 | h.mode << 4 | h.subbands;
	if (fmt != d->fmt) {
		/* OI_CODEC_SBC_DecoderReset leaves the synthesis history and its
		 * offset as they are: from a fresh heap block that is garbage in
		 * the first frame (BTstack's wrapper clears it first, too) */
		memset(&d->ctx, 0, sizeof(d->ctx));
		memset(d->data, 0, sizeof(d->data));
		if (OI_CODEC_SBC_DecoderReset(&d->ctx, d->data, sizeof(d->data), 2, 2, FALSE) !=
		    OI_OK)
			return SBC_E_DECODE;
		d->fmt = fmt;
	}
	s = OI_CODEC_SBC_DecodeFrame(&d->ctx, &p, &left, pcm, &bytes);
	if (s == OI_CODEC_SBC_CHECKSUM_MISMATCH)
		return SBC_E_CRC;
	if (s != OI_OK || p != f + h.len)
		return SBC_E_DECODE;
	*frames = bytes / (2U * sizeof(int16_t));
	return SBC_OK;
}

static const char *const err_names[] = { "ok", "header", "short", "crc", "decode" };

const char *sbc_err_name(uint32_t e)
{
	return e < sizeof(err_names) / sizeof(err_names[0]) ? err_names[e] : "?";
}
