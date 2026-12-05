/*
 * audio_hw.c: the audio registers (README "Block 6"): DAC bring up and
 * sample rate, headphone driver, speaker amplifier pin, L2 DMA transmit and
 * its completion IRQ (line 0). Every write is a copy of a vendor write, in
 * the vendor order, with the address of the original instruction; the
 * Ghidra decompile collapses several of them (0x40002C in hw_dac_init and
 * hw_dac_write_divider), so the disassembly is the reference.
 * Nothing here runs at boot except audio_boot's reads (aud_hal_observe):
 * the first write happens when the first sound starts.
 *
 * Who uses the L2 block (0x410000) besides this file (README "L2 buffers"):
 *   DMA id 4  SPI0 flash reads: large slot from hw_spi0_init 0x804634;
 *             CPU copies (hw_l2_copy 0x801AA0), no DMA transmit
 *   id 7, 8   UART0 TX / RX (stage 1 hw_uart_open(0) at boot): small slots;
 *             TX = CPU copy + the UART's own start (0x8023B8), RX ring
 *             read by updater.c
 *   id 11, 12 UART2 TX / RX (screen.c through hw_uart_open(2)): small slots
 *   id 1      the DAC (here): a large slot (or a small one if none is
 *             free), from the first sound until the DAC is closed
 *   id 0      the ADC (vendor microphone path): not used
 * The transmit channel (0x410004/08/0C, start bit 16) and the receive
 * channel (0x410038/3C/40, bit 18) are used only by the vendor audio
 * feeders: hw_l2dma_start_by_type 0x801EFC has no other caller
 * (calls.tsv), so the DAC owns the transmit channel. Shared is the
 * register 0x410000: hw_l2_buf_select 0x8019FC (UART writes, boot_print)
 * changes its slot and mode fields with CPSR I set and keeps bits 16 and
 * 18; this file changes bit 16 only in the ISR or with CPSR I set, so the
 * two read modify writes never interleave.
 */
#include "platform.h"
#include "drivers.h"
#include "stage1.h"
#include "audio.h"

#define DAC_ID        1U		/* hw_dac_init 0x22DF38: movs r0, #1; hw_l2_alloc_buf */
#define DAC_CLK_ID    5U		/* 0x22DEEA / 0x22DEF0: movs r0, #5 */
#define C0            REG32(R_ANA_C0)
#define C2            REG32(R_DAC_CLK)
#define D4            REG32(R_AUD_D4)
#define BIT(n)        (1U << (n))
#define LATCH_US      20000U		/* the vendor polls up to 1,000,000 times, then hangs */
#define STORM         1000U		/* line 0 IRQs in a row without a completion */

static uint32_t l2_slot, l2_addr, l2_size;	/* l2_size 0: no buffer */
static uint32_t hp_users;		/* vendor byte 0x803268, bit 0 = DAC */
static uint32_t attached;
static volatile uint32_t started;	/* a transmit of ours is running */
static volatile uint32_t irqs, other, other_run, storm;

uint32_t aud_hal_asic_hz(void)
{
	return aud_asic_hz(REG32(R_PLL));
}

/* bit clears within us microseconds; 1 ok */
static uint32_t wait_clear(uint32_t reg, uint32_t bit, uint32_t us)
{
	uint64_t t0 = uptime_us();

	while (REG32(reg) & bit)
		if (uptime_us() - t0 > us)
			return 0;
	return 1;
}

/* hw_dac_vcm_pulse 0x22DECC: 0x4000C0 bit 12 for 100 us */
static void vcm_pulse(void)
{
	C0 |= 0x1000;				/* 0x22DED0..0x22DED6 */
	delay_us(100);				/* 0x22DEDA hw_delay_us(100) */
	C0 &= ~0x1000U;				/* 0x22DEDE..0x22DEE2 */
}

/* hw_audio_path_enable(0, 1, 0) 0x22DBC6..0x22DBFC: pulse bit 12, bit 13 */
static void path_on(void)
{
	C0 |= 0x1000;				/* 0x22DBC6..0x22DBCC */
	delay_us(100);				/* 0x22DBD0 */
	C0 &= ~0x1000U;				/* 0x22DBD4..0x22DBD8 */
	C0 |= 0x2000;				/* 0x22DBDA..0x22DBFC (1 << dev << 13) */
}

/* hw_audio_path_enable(0, 1, 1) 0x22DBF8..0x22DBFC */
static void path_off(void)
{
	C0 &= ~0x2000U;
}

/* HP ON 0x801750(0), called by hw_audio_adc_hp_power 0x22DA62 when no
 * other user has the headphone driver on (byte 0x803268 == 0): the output
 * stage is powered with bits 19:18 set (output shorted, inferred), then
 * released. */
static void hp_on(void)
{
	uint32_t mode = REG8(S1_HP_MODE_BYTE);

	C0 &= ~3U;				/* 0x801756..0x80175C (>> 2, << 2) */
	C0 |= 0xC0000;				/* 0x80175E..0x801764 (0x4000C0 << 12) */
	delay_ms(1);				/* 0x801768 hw_delay_ms(1) (0x8021F0) */
	C0 &= ~(mode == 0 ? 0x100U : mode == 1 ? 0x200U : 0x300U);	/* 0x80176C..0x80178C */
	C0 &= ~0xC00U;				/* 0x801792..0x80179A (r0 == 0 branch) */
	C0 |= 0x1000;				/* 0x80179C..0x8017A4 */
	C0 &= ~0x1000U;				/* 0x8017A6..0x8017AA */
	C0 &= ~0xC0000U;			/* 0x8017AC..0x8017B0 */
	log_printf("audio: HP ON (0x801750, mode byte 0x802cee = %lu), 0x4000c0=%08lx",
		   mode, C0);
}

/* hw_audio_adc_hp_power(0, 1, 1) 0x22DAAC..0x22DAE6, last user */
static void hp_off(void)
{
	C0 |= 0xC00;				/* 0x22DAC0..0x22DAC6 */
	C0 |= 0x1000;				/* 0x22DAC8..0x22DAD0 */
	C0 |= 0x300;				/* 0x22DAD2..0x22DADA */
	C0 |= 3;				/* 0x22DADC..0x22DAE0 */
	log_printf("audio: HP OFF, 0x4000c0=%08lx", C0);
}

int aud_hal_dac_open(void)
{
	uint32_t ok;

	log_printf("audio: [libk: da open] as aud_pcm_dac_open_hw 0x23f718; before: "
		   "0x40000c=%08lx 0x40002c=%08lx 0x4000c0=%08lx 0x4000d4=%08lx",
		   REG32(R_CLK_GATE), C2, C0, D4);
	/* hw_dac_init 0x22DEE6 */
	s1_hw_clk_gate(DAC_CLK_ID, 1);		/* 0x22DEEC: clock on */
	s1_hw_clk_module_reset(DAC_CLK_ID);	/* 0x22DEF2 */
	C2 &= ~BIT(18);				/* 0x22DEF6..0x22DF02 */
	C2 |= BIT(18);				/* 0x22DF04..0x22DF08 */
	C2 |= 0xFF000000U;			/* 0x22DF0A..0x22DF14 */
	C2 |= BIT(23);				/* 0x22DF16..0x22DF1A */
	D4 |= BIT(17);				/* 0x22DF1C..0x22DF26 */
	REG32(R_DAC_CFG) = 0x2F;		/* 0x22DF28..0x22DF2E */
	REG32(R_DAC_CTL) = 0x13;		/* 0x22DF30..0x22DF32 */
	vcm_pulse();				/* 0x22DF34 */
	ok = s1_hw_l2_alloc_buf(DAC_ID);	/* 0x22DF38 */
	if (!ok || !s1_hw_l2_buf_addr(DAC_ID, &l2_addr, &l2_size, &l2_slot)) {
		log_printf("audio: dac alloc buf fail (hw_l2_alloc_buf(1) = %lu, 0x410030=%08lx)",
			   ok, REG32(R_L2_BUF_EN));
		return -1;
	}
	log_printf("audio: L2 buffer of DMA id 1: slot %lu at %08lx, %lu bytes; 0x410030=%08lx",
		   l2_slot, l2_addr, l2_size, REG32(R_L2_BUF_EN));
	/* aud_pcm_dac_open_hw 0x23F718: path, power, gain */
	path_on();				/* 0x23F73A hw_audio_path_enable(0, 1, 0) */
	log_printf("audio: DAC ON in dac_open");	/* hw_audio_in_bits 0x22D9E0: no write */
	if (!hp_users)				/* 0x23F746 hw_audio_power(0, 1, 0) */
		hp_on();			/* 0x22DA62 */
	else
		C0 &= ~0x1C00U;			/* 0x22DA8A..0x22DAA2 */
	hp_users |= 1;
	/* 0x23F74E hw_dac_set_out_gain(5): 0x22DC60..0x22DC72 */
	C0 = (C0 & ~0x01F00000U) | (uint32_t)aud_gain_codes[AUD_OUT_GAIN_IDX] << 20;
	log_printf("audio: DAC open: 0x40000c=%08lx 0x40002c=%08lx 0x4000c0=%08lx "
		   "0x4000d4=%08lx 0x480000=%08lx 0x480004=%08lx", REG32(R_CLK_GATE), C2, C0, D4,
		   REG32(R_DAC_CTL), REG32(R_DAC_CFG));
	return 0;
}

int aud_hal_dac_rate(const struct aud_sr *r)
{
	uint32_t w;

	/* hw_dac_set_samplerate 0x22E04A */
	path_off();				/* 0x22E058 hw_audio_path_enable(0, 1, 1) */
	delay_us(100);				/* 0x22E05E */
	C2 &= ~BIT(18);				/* 0x22E062..0x22E06E */
	log_printf("audio: dac sr = 0x%08lx, set sr = 0x%08lx (asic %lu Hz, osr %lu index "
		   "%lu, num %lu den %lu)", r->rate, r->set_sr, r->asic_hz, r->osr, r->idx,
		   r->num, r->den);	/* hw_dac_calc_divider 0x22E254..0x22E264 */
	/* hw_dac_set_src_clock 0x22E2EC */
	if (!wait_clear(R_DAC_CLK, BIT(22), LATCH_US)) {
		log_printf("audio: high dac error1: %lu, 0x400004=%08lx", r->src_div, REG32(R_PLL));
		return -1;
	}
	C2 = (C2 & 0x00FFFFFFU) | r->src_div << 24 | BIT(22);	/* 0x22E32A..0x22E336 */
	if (!wait_clear(R_DAC_CLK, BIT(22), LATCH_US)) {
		log_printf("audio: high dac error2: %lu", r->src_div);
		return -1;
	}
	/* hw_dac_write_divider 0x22E15E (num, den after the x10 rule 0x22E088) */
	C2 &= ~BIT(16);				/* 0x22E16E..0x22E174 */
	REG32(R_DAC_DIV) = r->r28;		/* 0x22E176..0x22E17C */
	C2 = (C2 & 0xFFFF0000U) | r->r2c_lo;	/* 0x22E17E..0x22E186 */
	if (!wait_clear(R_DAC_CLK, BIT(17), LATCH_US)) {	/* 0x22E1A2..0x22E1A6 */
		log_printf("audio: dac error (0xa6): 0x40002c=%08lx", C2);
		return -1;
	}
	C2 |= BIT(17);				/* 0x22E1A8..0x22E1B0 */
	if (!wait_clear(R_DAC_CLK, BIT(17), LATCH_US)) {	/* 0x22E1CA..0x22E1CE */
		log_printf("audio: dac error (0xb5): 0x40002c=%08lx", C2);
		return -1;
	}
	C2 |= BIT(16);				/* 0x22E1D0..0x22E1D8 */
	w = D4;					/* 0x22E0AA..0x22E0BA */
	D4 = (w & ~(7U << 18)) | (r->idx & 7) << 18;
	C2 |= BIT(18);				/* 0x22E0BC..0x22E0C4 */
	C0 |= 0x1000;				/* 0x22E0C6..0x22E0CC */
	delay_us(100);				/* 0x22E0D0 */
	C0 &= ~0x1000U;				/* 0x22E0D4..0x22E0D8 */
	delay_us(100);				/* 0x22E0DC */
	path_on();				/* 0x22E0E6 hw_audio_path_enable(0, 1, 0) */
	log_printf("audio: rate %lu Hz: 0x400028=%08lx 0x40002c=%08lx 0x4000d4=%08lx "
		   "0x4000c0=%08lx", r->rate, REG32(R_DAC_DIV), C2, D4, C0);
	return 0;
}

void aud_hal_dac_close(void)
{
	/* aud_pcm_dac_close_hw 0x23F76A */
	path_off();				/* 0x23F78E hw_audio_path_enable(0, 1, 1) */
	hp_users &= ~1U;			/* 0x23F79A hw_audio_power(0, 1, 1) */
	if (!hp_users)
		hp_off();
	else
		C0 |= 0x1C00;			/* 0x22DB18..0x22DB2E */
	log_printf("audio: DAC OFF in dac_close");	/* hw_audio_in_bits 0x22D9FE.. */
	/* hw_dac_deinit 0x22DF4E (0x23F7A0) */
	D4 &= ~BIT(17);				/* 0x22DF4E..0x22DF5C */
	REG32(R_DAC_CTL) &= ~1U;		/* 0x22DF5E..0x22DF68 */
	C2 &= ~BIT(23);				/* 0x22DF6A..0x22DF76 */
	s1_hw_clk_gate(DAC_CLK_ID, 0);		/* 0x22DF7C: clock gated */
	l2_free_buf(DAC_ID);			/* 0x22DF82 hw_l2_free_buf(1) (pinmux.c port) */
	l2_slot = l2_addr = l2_size = 0;
}

/* hw_pa_enable(on) 0x204074: hw_gpio_set_dir(pin, 1) (output; stage 1
 * calls the pin mux release port for the pin first), hw_gpio_write(pin,
 * on). The pin is BOARD gpio[3] (0x11) or 0x18 on the variant. */
void aud_hal_amp(uint32_t pin, uint32_t on)
{
	s1_hw_gpio_set_dir(pin, 1);		/* 0x2040B0 / 0x2040BE */
	s1_hw_gpio_write(pin, on ? 1 : 0);	/* 0x2040C8 */
}

void aud_hal_l2_info(uint32_t *slot, uint32_t *addr, uint32_t *size)
{
	*slot = l2_size ? l2_slot : 0x1F;
	*addr = l2_addr;
	*size = l2_size;
}

/* hw_l2dma_start_tx(1, buf, len) 0x801CB8, the DMA id <= 22 branch. The
 * vendor waits up to 1 s for bit 13 (0x801CDE); here the caller retries.
 * Its checks 0x802038 (buffer word aligned, len <= 0x1000) are asserted
 * by the caller's constants. The vendor cleans and invalidates the whole
 * D cache before the start (0x800218); RAM above 0x803000 is write
 * through (page flags 0xFFA, boot_mmu_setup 0x804168), so draining the
 * write buffer is enough. The vendor also stores the id at 0x803988
 * (0x801D4A), read only by 0x801A94, which nothing calls: not copied. */
uint32_t aud_hal_dma_start(const void *buf, uint32_t len)
{
	uint32_t a = (uint32_t)buf;

	if (REG32(R_L2_TX_LEN) & L2_BUSY)
		return 0;
	cpu_drain_wb();
	REG32(R_L2_TX_ADDR) = a & 0x3FFFFU;	/* 0x801D72..0x801D76 */
	REG32(R_L2_TX_BUF) = (l2_size >> 2) << 20 | (l2_addr - 0x800000U) | 0x80000U;	/* 0x801D78..0x801D82 */
	REG32(R_L2_TX_LEN) = len >> 2 | L2_BUSY;	/* 0x801D84..0x801D8E */
	REG32(R_L2_CTL) |= L2_TX_START;		/* 0x801D90..0x801D96 */
	started = 1;
	return 1;
}

uint32_t aud_hal_dma_busy(void)
{
	return (REG32(R_L2_TX_LEN) & L2_BUSY) != 0;
}

/* Polled completion (CPSR I set by the caller): the test of the vendor
 * ISR 0x801EB6..0x801ED0, also accepted without bit 16 as long as a
 * transmit of ours was started. */
uint32_t aud_hal_dma_poll(void)
{
	if (!started || (REG32(R_L2_TX_LEN) & L2_BUSY))
		return 0;
	REG32(R_L2_CTL) &= ~L2_TX_START;
	started = 0;
	return 1;
}

/* hw_l2dma_stop 0x22E5C0 -> 0x22E4FA for the DAC: while 0x41000C bit 13 is
 * set, hw_l2_buf_select(slot, 0) (0x410004 bit 19 is never set for this
 * transmit, so mode 0), at most 1 s. Here first a plain wait, then that. */
int aud_hal_dma_wait_idle(uint32_t timeout_us)
{
	uint64_t t0;
	uint32_t s;

	if (wait_clear(R_L2_TX_LEN, L2_BUSY, timeout_us))
		goto idle;
	log_printf("audio: transmit still busy after %lu us (0x41000c=%08lx): abort as "
		   "0x22e4fa", timeout_us, REG32(R_L2_TX_LEN));
	t0 = uptime_us();
	while ((REG32(R_L2_TX_LEN) & L2_BUSY) && l2_size) {
		s1_hw_l2_buf_select(l2_slot, 0);	/* 0x22E540 */
		if (uptime_us() - t0 > 1000000U)
			return -1;
	}
	if (REG32(R_L2_TX_LEN) & L2_BUSY)
		return -1;
idle:
	s = crit_enter();
	REG32(R_L2_CTL) &= ~L2_TX_START;	/* else the next line 0 IRQ would see a completion */
	started = 0;
	crit_exit(s);
	return 0;
}

/* Line 0 ISR, the test of hw_l2_isr 0x801EA8: transmit started (bit 16)
 * and not busy: clear bit 16, channel 0, which the vendor callback
 * 0x8025FC (table 0x80260C) sends to the DAC feeder 0x802620. Receive
 * (bit 18, ADC) likewise acknowledged but not used. Anything else is
 * counted; STORM of those in a row mask the line (audio.c then polls). */
static void l2_isr(void)
{
	uint32_t tx = REG32(R_L2_TX_LEN), rx = REG32(R_L2_RX_LEN), c = REG32(R_L2_CTL);

	irqs++;
	if ((c & L2_TX_START) && !(tx & L2_BUSY)) {
		REG32(R_L2_CTL) &= ~L2_TX_START;	/* 0x801ECC..0x801ED0 */
		started = 0;
		other_run = 0;
		audio_dma_done();
		return;
	}
	if ((c & L2_RX_START) && !(rx & L2_BUSY))
		REG32(R_L2_CTL) &= ~L2_RX_START;	/* 0x801EDE..0x801EE2 */
	other++;
	if (++other_run >= STORM) {
		REG32(R_IRQ_MASK) &= ~1U;
		storm = 1;
	}
}

void aud_hal_irq(uint32_t on)
{
	if (!attached) {
		irq_attach(IRQ_L2DMA, l2_isr);
		attached = 1;
	}
	if (on && !storm)
		irq_line_enable(IRQ_L2DMA);
	else
		irq_line_disable(IRQ_L2DMA);
}

void aud_hal_stats(uint32_t *i, uint32_t *o, uint32_t *polled)
{
	*i = irqs;
	*o = other;
	*polled = storm;
}

/* Reads only. 0x480000 / 0x480004 are read only while the DAC clock is on
 * (0x40000C bit 5 clear): a read of a gated block might not complete. */
void aud_hal_observe(const char *why)
{
	uint32_t gate = REG32(R_CLK_GATE), pll = REG32(R_PLL), dir = REG32(R_GPIO_DIR);
	uint32_t out = REG32(R_GPIO_OUT), in = REG32(R_GPIO_IN), i, n = 0;
	const volatile uint8_t *tab = (const volatile uint8_t *)S1_L2_SLOT_TABLE;
	char slots[13 * 4 + 1];

	log_printf("audio: regs %s: 0x40000c=%08lx (DAC clock %s) 0x400028=%08lx "
		   "0x40002c=%08lx 0x4000c0=%08lx 0x4000c4=%08lx 0x4000d4=%08lx", why, gate,
		   gate & BIT(DAC_CLK_ID) ? "gated" : "on", REG32(R_DAC_DIV), C2, C0,
		   REG32(R_ANA_C4), D4);
	if (gate & BIT(DAC_CLK_ID))
		log_printf("audio: 0x480000 / 0x480004 not read: DAC clock gated");
	else
		log_printf("audio: 0x480000=%08lx 0x480004=%08lx", REG32(R_DAC_CTL),
			   REG32(R_DAC_CFG));
	log_printf("audio: L2 0x410000=%08lx 0x410004=%08lx 0x410008=%08lx 0x41000c=%08lx "
		   "0x410030=%08lx 0x410040=%08lx; owner bits 0x803990=%08lx; 0x401000=%08lx "
		   "0x401008=%08lx", REG32(R_L2_CTL), REG32(R_L2_TX_ADDR), REG32(R_L2_TX_BUF),
		   REG32(R_L2_TX_LEN), REG32(R_L2_BUF_EN), REG32(R_L2_RX_LEN),
		   REG32(S1_L2_OWNER_BITS), REG32(R_IRQ_MASK), REG32(R_IRQ_STATUS));
	for (i = 0; i < 13; i++)		/* u8 table 0x803994, 0x1f = none */
		n += (uint32_t)fmt_snprintf(slots + n, sizeof(slots) - n, " %u", tab[i]);
	log_printf("audio: L2 slot by DMA id 0..12 (1 = DAC, 4 = SPI0, 7/8 = UART0, "
		   "11/12 = UART2; 31 = none):%s", slots);
	log_printf("audio: 0x400004=%08lx (asic %lu Hz), HP mode byte 0x802cee=%u; GPIO17 "
		   "dir %s out %lu in %lu, GPIO24 dir %s out %lu in %lu; 0x400074=%08lx "
		   "([23:21] GPIO17 %lu, [11:9] GPIO24 %lu, bit 31 %lu) 0x401058=%08lx", pll,
		   aud_asic_hz(pll), REG8(S1_HP_MODE_BYTE), dir & BIT(17) ? "in" : "out",
		   out >> 17 & 1, in >> 17 & 1, dir & BIT(24) ? "in" : "out", out >> 24 & 1,
		   in >> 24 & 1, REG32(R_PINMUX1), REG32(R_PINMUX1) >> 21 & 7,
		   REG32(R_PINMUX1) >> 9 & 7, REG32(R_PINMUX1) >> 31, REG32(R_PINMUX3));
}
