/*
 * mic.c: the microphone, a polled one shot capture at 8000 Hz, mono, 16
 * bit (plan 20 M8.0, the noise as an entropy source: OWN ENTROPY MIC in
 * ctrl/ctrl_cmd.c). Written from the study note analysis/bt/ctrl/m8-mic.md
 * alone (clean room); "note 2.1" etc. name its sections and steps. The
 * register values are the note's FACT steps; what goes beyond the note is
 * marked (inferred) here.
 *
 * Who shares what with the DAC driver (audio_hw.c, note 6):
 *   - mic_open refuses while the player is not idle (a sound, its warm
 *     silence or hold, a tone, A2DP, an alarm: all of them run through
 *     audio.c), and mic_block_done reports MIC_EAUDIO as soon as the
 *     player leaves idle during a capture (its HP OFF at the end would set
 *     0x4000C0 bits 1:0 under us, note 6); the caller then closes.
 *   - 0x4000C0, 0x4000C4, 0x4000D4, 0x400024 and 0x410000 are changed by
 *     read modify write only; 0x410000 with CPSR I set, as audio_hw.c and
 *     stage 1's hw_l2_buf_select do.
 *   - The L2 buffer of DMA id 0 comes from stage 1's allocator, like the
 *     DAC's (id 1): the owner bits keep the two slots apart, so the DAC
 *     never gets ours while we hold it. Only a large slot (0x200 bytes) is
 *     taken, as the stock always records 0x200 byte blocks.
 *   - Interrupt line 0 (audio_hw.c's l2_isr): masked from the start of a
 *     block to its end, see mic_start_block and end_block.
 */
#include "platform.h"
#include "drivers.h"
#include "stage1.h"
#include "audio.h"

#ifndef MIC_RD
#define MIC_RD(a)       REG32(a)
#define MIC_WR(a, v)    (REG32(a) = (v))
#define MIC_DCACHE()    s1_dcache_clean_inv()
#define MIC_ADDR(p)     ((uint32_t)(p))
#endif

#define R_ADC_DIV       0x00400020U	/* den << 16 | num (note 3.3) */
#define R_ADC_CLK       0x00400024U	/* 20:19 off, 18 apply, 17 latch, 16 enable, [15:0] (note 3) */
#define R_ADC_CFG       0x00490000U	/* = 3 at init; 14 two channels, 15 mono (note 2.1.5, 3.9) */
#define R_L2_RX_BUF     0x00410038U	/* the L2 side (note 4, one block 5) */
#define R_L2_RX_ADDR    0x0041003CU	/* the RAM side, address [17:0] */

#define MIC_ID          0U		/* DMA id 0 (note 2.1.6) */
#define MIC_CLK_ID      6U		/* hw_clk_gate(6, 1) (note 2.1.1) */
#define MIC_RATE        8000U
#define MIC_LATCH_US    20000U		/* the stock waits on bit 17 without a timeout (note 3.5) */
#define MIC_BLOCK_US    500000U		/* a block takes 32 ms at 8 kHz (note 6.4: about 0.5 s) */
#define C0              0x004000C0U	/* R_ANA_C0 */
#define C4              0x004000C4U	/* R_ANA_C4 */
#define BIT(n)          (1U << (n))
#define UL(x)           ((unsigned long)(x))	/* the same source runs on the host */

static struct {
	uint32_t open, running, unmask, stuck;
	uint32_t l2_addr, l2_size, l2_slot, have_l2;
	uint64_t t0;
} mic;

static void set(uint32_t reg, uint32_t bits)
{
	MIC_WR(reg, MIC_RD(reg) | bits);
}

static void clr(uint32_t reg, uint32_t bits)
{
	MIC_WR(reg, MIC_RD(reg) & ~bits);
}

/* bit clears within us microseconds; 1 ok */
static uint32_t wait_clear(uint32_t reg, uint32_t bit, uint32_t us)
{
	uint64_t t0 = uptime_us();

	while (MIC_RD(reg) & bit)
		if (uptime_us() - t0 > us)
			return 0;
	return 1;
}

/* the player has the DAC (any state but idle) */
static uint32_t audio_in_use(void)
{
	struct audio_status st;

	audio_get_status(&st);
	return st.state != AUDIO_IDLE || st.dac_open;
}

const char *mic_strerror(int e)
{
	static const char *const s[] = { "ok", "busy", "args", "open", "closed", "l2", "rate",
					 "latch", "buf", "dma", "timeout", "audio" };

	return e <= 0 && -e < (int)(sizeof(s) / sizeof(s[0])) ? s[-e] : "?";
}

static uint32_t gcd(uint32_t a, uint32_t b)
{
	while (b) {
		uint32_t t = a % b;

		a = b;
		b = t;
	}
	return a;
}

/* hw_adc_calc_divider (note 3): osr 512 up to 24000 Hz, else 256; num / den
 * = asic / (rate x osr) reduced, both doubled if num is odd; num below
 * 0xFFFF (the stock's condition) and den in 16 bits (inferred: the field
 * 0x400020 [31:16]). 1 ok. */
uint32_t mic_divider(uint32_t asic, uint32_t rate, struct mic_div *d)
{
	uint32_t g, f;

	if (!asic || !rate || rate > 48000U)
		return 0;
	d->osr = rate <= 24000U ? 512U : 256U;
	f = rate * d->osr;
	g = gcd(asic, f);
	d->num = asic / g;
	d->den = f / g;
	if (d->num & 1) {
		d->num *= 2U;
		d->den *= 2U;
	}
	if (d->num >= 0xFFFFU || d->den > 0xFFFFU)
		return 0;
	d->set_sr = (uint32_t)((uint64_t)(asic / d->num) * d->den / d->osr);
	return 1;
}

/* hw_adc_set_samplerate (note 3), the register writes 1..9, mono */
static int set_rate(const struct mic_div *d)
{
	clr(R_ADC_CLK, BIT(18));		/* 3.1 */
	clr(R_ADC_CLK, BIT(16));		/* 3.2 */
	MIC_WR(R_ADC_DIV, d->den << 16 | d->num);	/* 3.3 */
	MIC_WR(R_ADC_CLK, (MIC_RD(R_ADC_CLK) & 0xFFFF0000U) | (0x10000U - d->num) >> 1);	/* 3.4 */
	if (!wait_clear(R_ADC_CLK, BIT(17), MIC_LATCH_US))	/* 3.5 */
		return MIC_ELATCH;
	set(R_ADC_CLK, BIT(17));
	if (!wait_clear(R_ADC_CLK, BIT(17), MIC_LATCH_US))
		return MIC_ELATCH;
	set(R_ADC_CLK, BIT(16));		/* 3.6 */
	if (d->osr == 256U)			/* 3.7 */
		set(R_AUD_D4, BIT(16));
	else
		clr(R_AUD_D4, BIT(16));
	set(R_ADC_CLK, BIT(18));		/* 3.8 */
	MIC_WR(C4, (MIC_RD(C4) & ~(BIT(22) | BIT(27))) | BIT(23) | BIT(26) | BIT(16) | BIT(15));	/* 3.9 mono */
	MIC_WR(R_ADC_CFG, (MIC_RD(R_ADC_CFG) & ~BIT(14)) | BIT(15));
	return 0;
}

/* the block ends: receive start bit cleared (the stock ISR's acknowledge,
 * note 4) and line 0 unmasked again if mic_start_block masked it, both
 * with CPSR I set, so no IRQ comes between the two. After bit 18 is
 * cleared the stock's ISR condition (bit 18 set, 0x410040 bit 13 clear)
 * no longer holds, so an l2_isr run after the unmask cannot take a stale
 * receive for a completion. If the line 0 status were latched rather than
 * following that condition (note 9.6, open), the unmask would run l2_isr
 * once with nothing to do: it tests the transmit (bit 16) first and calls
 * the DAC feeder only for a transmit of its own that ended, and a cleared
 * bit 18 is no receive; it only counts one "other" (its storm guard masks
 * line 0 after 1000 of those in a row without a transmit completion). That
 * is safe, and keeping the line masked instead would stall a playback that
 * started meanwhile, so the line is unmasked whatever the status reads.
 * The line is masked only if it was enabled at the start; mic_open
 * refuses while the player has the DAC, and the idle player keeps line 0
 * masked, so in the normal case nothing is unmasked here at all. */
static void end_block(void)
{
	uint32_t s = crit_enter();

	clr(R_L2_CTL, L2_RX_START);
	if (mic.unmask)
		set(R_IRQ_MASK, BIT(IRQ_L2DMA));
	mic.unmask = 0;
	mic.running = 0;
	crit_exit(s);
}

/* aud_pcm_adc_close_hw and hw_adc_deinit (note 4, "Stop and close"), in
 * that order; for a partial open too */
void mic_close(void)
{
	if (!mic.open)
		return;
	if (mic.running) {
		/* the stock does not wait for a receive in flight (note 4); here
		 * the L2 slot is not freed under a running DMA */
		if (!wait_clear(R_L2_RX_LEN, L2_BUSY, MIC_BLOCK_US)) {
			mic.stuck = 1;
			log_printf("mic: receive still busy at the close (0x410040=%08lx): L2 slot %lu "
				   "kept", UL(MIC_RD(R_L2_RX_LEN)), UL(mic.l2_slot));
		}
		end_block();
	}
	clr(C4, BIT(29));			/* path off */
	/* hw_audio_power(2, 0, 1), the last ADC user: 0x4000C0 bits 1:0 set
	 * only if bits 19:18 are both set (the stock's rule); also never while
	 * the player has the DAC (its HP ON cleared them for the DAC) */
	if ((MIC_RD(C0) & 0xC0000U) == 0xC0000U && !audio_in_use())
		set(C0, 3U);
	MIC_WR(C4, (MIC_RD(C4) & ~(BIT(27) | BIT(26))) | BIT(23) | BIT(22));	/* "ADCS OFF" */
	set(C4, 0xC000U);			/* "MIC OFF" */
	set(R_ADC_CLK, 0x180000U);		/* hw_adc_deinit */
	clr(R_ADC_CFG, BIT(0));
	s1_hw_clk_gate(MIC_CLK_ID, 0);
	if (mic.have_l2 && !mic.stuck)
		l2_free_buf(MIC_ID);
	mic.have_l2 = 0;
	mic.open = 0;
	log_printf("mic: closed, 0x4000c0=%08lx 0x4000c4=%08lx", UL(MIC_RD(C0)), UL(MIC_RD(C4)));
}

int mic_open(uint32_t gain)
{
	struct mic_div d;
	uint32_t v, ok;
	int e;

	if (gain > 10U)
		return MIC_EARGS;
	if (mic.open)
		return MIC_EOPEN;
	if (audio_in_use())
		return MIC_EBUSY;
	if (mic.stuck)				/* an earlier receive never ended: its slot is kept */
		return MIC_EDMA;
	if (!mic_divider(aud_hal_asic_hz(), MIC_RATE, &d))
		return MIC_ERATE;
	mic.open = 1;
	/* hw_adc_init (note 2.1) */
	s1_hw_clk_gate(MIC_CLK_ID, 1);		/* 2.1.1 */
	s1_hw_clk_module_reset(MIC_CLK_ID);	/* 2.1.2 */
	set(C4, BIT(24));			/* 2.1.3 */
	delay_us(100);
	clr(C4, BIT(24));
	clr(R_ADC_CLK, 0x180000U);		/* 2.1.4 */
	MIC_WR(R_ADC_CFG, 3U);			/* 2.1.5 */
	ok = s1_hw_l2_alloc_buf(MIC_ID);	/* 2.1.6 */
	if (ok)
		mic.have_l2 = 1;
	if (!ok || !s1_hw_l2_buf_addr(MIC_ID, &mic.l2_addr, &mic.l2_size, &mic.l2_slot) ||
	    mic.l2_size != MIC_BLOCK) {
		log_printf("mic: adc alloc buf fail (hw_l2_alloc_buf(0) = %lu, slot %lu, %lu bytes; "
			   "0x410030=%08lx)", UL(ok), UL(mic.l2_slot), UL(mic.l2_size), UL(MIC_RD(R_L2_BUF_EN)));
		mic_close();
		return MIC_EL2;
	}
	/* hw_audio_power(2, 0, 0) (note 2.2): no other mic or ADC user */
	clr(C4, 3U << 14);			/* "MIC ON" */
	clr(C0, 3U);				/* "ADCS ON" */
	set(C4, BIT(29));			/* hw_audio_path_enable(2, 0, 0) (note 2.3) */
	/* hw_adc_set_mic_gain (note 2.4): 8..10 become 13..15, the low 3 bits
	 * to [20:18], bit 21 cleared, bit 13 for 8..10 */
	v = gain >= 8U ? gain + 5U : gain;
	MIC_WR(C4, (MIC_RD(C4) & ~(0xFU << 18 | BIT(13))) | (v & 7U) << 18 |
	       (gain >= 8U ? BIT(13) : 0U));
	e = set_rate(&d);			/* note 3 */
	if (e) {
		log_printf("mic: rate latch 0x400024 bit 17 stuck (0x400024=%08lx)", UL(MIC_RD(R_ADC_CLK)));
		mic_close();
		return e;
	}
	v = crit_enter();			/* no stale receive start */
	clr(R_L2_CTL, L2_RX_START);
	crit_exit(v);
	log_printf("mic: open, gain %lu, %lu Hz (asic %lu Hz, osr %lu, num %lu den %lu, set sr %lu); "
		   "L2 slot %lu at %08lx; 0x400020=%08lx 0x400024=%08lx 0x4000c0=%08lx "
		   "0x4000c4=%08lx 0x4000d4=%08lx 0x490000=%08lx", UL(gain), UL(MIC_RATE),
		   UL(aud_hal_asic_hz()), UL(d.osr), UL(d.num), UL(d.den), UL(d.set_sr), UL(mic.l2_slot),
		   UL(mic.l2_addr), UL(MIC_RD(R_ADC_DIV)), UL(MIC_RD(R_ADC_CLK)), UL(MIC_RD(C0)),
		   UL(MIC_RD(C4)), UL(MIC_RD(R_AUD_D4)), UL(MIC_RD(R_ADC_CFG)));
	return 0;
}

/* hw_l2dma_start_rx with the RAM address first (note 4, one block; note
 * 6.4): MIC_BLOCK bytes into buf (word aligned, inside the DMA's 0x3FFFF
 * window above 0x800000). Line 0 is masked first, with CPSR I set around
 * it and the 0x410000 read modify write, so l2_isr never sees this
 * receive end. Not waiting: if a receive still runs, MIC_EDMA. */
int mic_start_block(void *buf)
{
	uint32_t a = MIC_ADDR(buf), s, m;

	if (!mic.open)
		return MIC_ECLOSED;
	if (mic.running || (MIC_RD(R_L2_RX_LEN) & L2_BUSY))
		return MIC_EDMA;
	if ((a & 3U) || a < 0x800000U || a + MIC_BLOCK > 0x840000U)
		return MIC_EBUF;
	MIC_DCACHE();				/* the stock: clean and invalidate all (note 4.4) */
	s = crit_enter();
	m = MIC_RD(R_IRQ_MASK);
	mic.unmask = m & BIT(IRQ_L2DMA);
	if (mic.unmask)
		MIC_WR(R_IRQ_MASK, m & ~BIT(IRQ_L2DMA));
	MIC_WR(R_L2_RX_BUF, (mic.l2_size >> 2) << 20 | (mic.l2_addr - 0x800000U) | 0x80000U);
	MIC_WR(R_L2_RX_ADDR, a & 0x3FFFFU);
	MIC_WR(R_L2_RX_LEN, MIC_BLOCK >> 2 | L2_BUSY);
	set(R_L2_CTL, L2_RX_START);
	mic.running = 1;
	crit_exit(s);
	mic.t0 = uptime_us();
	return 0;
}

/* 1: the block is in buf (D cache invalidated); 0: still running; < 0:
 * an error (MIC_ETIME after MIC_BLOCK_US, MIC_EAUDIO when the player left
 * idle), the caller closes */
int mic_block_done(void)
{
	if (!mic.running)
		return MIC_ECLOSED;
	if (audio_in_use())
		return MIC_EAUDIO;
	if (MIC_RD(R_L2_RX_LEN) & L2_BUSY)
		return uptime_us() - mic.t0 > MIC_BLOCK_US ? MIC_ETIME : 0;
	end_block();
	MIC_DCACHE();				/* lines the CPU read before the DMA wrote (note 6.4) */
	return 1;
}
