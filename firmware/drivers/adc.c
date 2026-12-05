/*
 * adc.c: SAR ADC readings, each a copy of the vendor routine in its
 * register order (disassembly of 04_PROG.bin, Thumb, --adjust-vma
 * 0x200000). Read only in the sense of the brief: they only switch the
 * converter's own enables in 0x400008 / 0x4000C8 / 0x401018 around a
 * conversion, exactly as the stock firmware does every time it reads.
 *
 * Converter: 0x401014 |= 0x40000000 starts, bit 30 reads 1 until done
 * (hw_adc_wait_done 0x28A624: up to 0x10000 polls, else the vendor prints
 * "ADC1 conversion may not success!"; here the miss is counted). Results:
 * [9:0] pin 0x36 (key ladder), [19:10] VBAT, [29:20] channel 2.
 * Helpers around every reading: hw_adc_mux_pre 0x28A3EC (0x400008 bit 6
 * cleared then set, 0x4000C8 bit 25 cleared then set), hw_adc_clk_off
 * 0x28A3B4 (0x400008 |= 0x20, 0x4000C8 &= ~bit 26) before, hw_adc_clk_on
 * 0x28A3D0 (the reverse) after.
 *
 * Note: the VBAT reading leaves 0x4000C8 bit 19 cleared (0x28A49E bics of
 * 0x480000), which hw_sys_regs_init had set; the vendor does the same on
 * its first reading, so this is the state the stock firmware runs in.
 */
#include "platform.h"
#include "drivers.h"
#include "stage1.h"

#define ADC_START   0x40000000U
#define ADC_POLLS   0x10000U

static uint32_t timeouts;

static void mux_pre(void)		/* 0x28A3EC */
{
	REG32(R_SYS_08) = (REG32(R_SYS_08) & ~0x40U) | 0x40;
	REG32(R_ANA_C8) = (REG32(R_ANA_C8) & ~0x02000000U) | 0x02000000;
}

static void clk_off(void)		/* 0x28A3B4 */
{
	REG32(R_SYS_08) |= 0x20;
	REG32(R_ANA_C8) &= ~0x04000000U;
}

static void clk_on(void)		/* 0x28A3D0 */
{
	REG32(R_SYS_08) &= ~0x20U;
	REG32(R_ANA_C8) |= 0x04000000;
}

static void wait_done(void)		/* 0x28A624 */
{
	uint32_t i;

	for (i = 0; i < ADC_POLLS; i++)
		if (!(REG32(R_SARADC) & ADC_START))
			return;
	timeouts++;
}

/* hw_adc_read_ain_mv(0x36) 0x28A58C: 0x4000C8 |= 0x200000, 0x401018 |=
 * 0x20, start, wait, [9:0], both enables off again, clock on; mV = LDO33
 * reference (0x2BCA70[0x4000CC [8:6]]) * raw >> 10. */
uint32_t adc_ain_read(uint32_t *raw)
{
	uint32_t v;

	mux_pre();
	clk_off();
	REG32(R_ANA_C8) |= 0x200000;			/* 0x28A5B6..0x28A5BC */
	REG32(R_SARADC_EN) |= 0x20;			/* 0x28A5BE..0x28A5C4 */
	REG32(R_SARADC) |= ADC_START;			/* 0x28A5C6..0x28A5CE */
	wait_done();
	v = REG32(R_SARADC) & 0x3FF;			/* 0x28A5D8..0x28A5E0 */
	REG32(R_ANA_C8) &= ~0x200000U;			/* 0x28A5E8..0x28A5EE */
	REG32(R_SARADC_EN) &= ~0x20U;			/* 0x28A5F0..0x28A5F4 */
	clk_on();
	*raw = v;
	return adc_ref_mv[(REG32(R_PMU_CC) & 0x1C0) >> 6] * v >> 10;	/* 0x28A5FA..0x28A614 */
}

/* hw_adc_read_vbat_mv(1) 0x28A414 (the argument both callers pass,
 * 0x204220 and app_battery_start_check 0x20DF58): IRQ lines 19 and 23 masked during the reading
 * (0x28A436..0x28A440, restored at 0x28A4AE..0x28A4B6), 0x4000C8 bits 19
 * and 22 set and bit 24 cleared, 0x401018 |= 0x40, 20 us, start, wait,
 * [19:10], then 0x401018 &= ~0x40, 0x4000C8 bits 19, 22 cleared and bit
 * 24 set; mV = raw * 6000 >> 10, or * 5200 when 0x4000C0 bit 2 is set. */
uint32_t adc_vbat_read(uint32_t *raw)
{
	uint32_t s, saved, v;

	s = crit_enter();
	saved = REG32(R_IRQ_MASK) & 0x880000;
	REG32(R_IRQ_MASK) &= ~0x880000U;
	crit_exit(s);
	mux_pre();
	clk_off();
	REG32(R_ANA_C8) = (REG32(R_ANA_C8) | 0x480000) & ~0x01000000U;	/* 0x28A450..0x28A45E */
	REG32(R_SARADC_EN) |= 0x40;					/* 0x28A464..0x28A46A */
	delay_us(20);							/* 0x28A46E */
	REG32(R_SARADC) |= ADC_START;					/* 0x28A472..0x28A47E */
	wait_done();
	v = REG32(R_SARADC) << 12 >> 22;				/* 0x28A486..0x28A48C */
	REG32(R_SARADC_EN) &= ~0x40U;					/* 0x28A490..0x28A496 */
	REG32(R_ANA_C8) = (REG32(R_ANA_C8) & ~0x480000U) | 0x01000000;	/* 0x28A498..0x28A4A4 */
	clk_on();
	s = crit_enter();
	REG32(R_IRQ_MASK) |= saved;
	crit_exit(s);
	*raw = v;
	return v * (REG32(R_ANA_C0) & 4 ? 5200U : 6000U) >> 10;		/* 0x28A4BC..0x28A4CC */
}

/* hw_adc_read_aux_mv 0x28A4E0 (vendor: "vol:t" at boot, 10 readings,
 * about 4.7 to 4.9 V in both stock logs; which input it is, is not known,
 * VBUS / USB 5 V inferred): IRQ lines 19 and 23 masked, 0x4000C8 bit 24
 * cleared and bit 20 set, 0x401018 |= 0x10, start, wait, [29:20], then
 * 0x4000C8 = old value with bit 20 cleared and bit 24 set, 0x401018 &=
 * ~0x10; same scale as VBAT. */
uint32_t adc_aux_read(uint32_t *raw)
{
	uint32_t s, saved, v, c8;

	s = crit_enter();
	saved = REG32(R_IRQ_MASK) & 0x880000;			/* 0x28A4E2..0x28A4FC */
	REG32(R_IRQ_MASK) &= ~0x880000U;
	crit_exit(s);
	mux_pre();
	clk_off();
	c8 = REG32(R_ANA_C8);
	REG32(R_ANA_C8) = (c8 & ~0x01000000U) | 0x100000;		/* 0x28A508..0x28A51C */
	REG32(R_SARADC_EN) |= 0x10;					/* 0x28A51E..0x28A526 */
	REG32(R_SARADC) |= ADC_START;					/* 0x28A528..0x28A530 */
	wait_done();
	v = (REG32(R_SARADC) & 0x3FFFFFFF) >> 20;			/* 0x28A536..0x28A53A */
	REG32(R_ANA_C8) = (c8 & ~0x00100000U) | 0x01000000;		/* 0x28A53C..0x28A546 */
	REG32(R_SARADC_EN) &= ~0x10U;					/* 0x28A548..0x28A550 */
	clk_on();
	s = crit_enter();
	REG32(R_IRQ_MASK) |= saved;
	crit_exit(s);
	*raw = v;
	return v * (REG32(R_ANA_C0) & 4 ? 5200U : 6000U) >> 10;
}

uint32_t adc_timeouts(void)
{
	return timeouts;
}
