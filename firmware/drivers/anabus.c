/*
 * anabus.c: the serial bus to the analog die (RTC, PMU flags), copied
 * from the vendor routines (disassembly of 04_PROG.bin):
 *
 *   hw_ana_wait_ready 0x28A814: loop while 0x400068 bit 31 is 0 (bit 31 =
 *     idle), then 0x400068 |= 1 << 25 (request)
 *   hw_ana_finish 0x28A830: loop while bit 31 is 0, 0x400068 &= ~(1 << 25),
 *     hw_delay_us(312) (0xFF + 0x39 at 0x28A848)
 *   hw_ana_read(reg << 18) 0x28A65C: wait_ready; 0x400068 = (0x400068 &
 *     0xFF000000) | reg << 18 | 0x2C00000 (bits 25, 23, 22); finish;
 *     result 0x40006C & 0x3FFF
 *   hw_ana_write(reg << 18, data) 0x28A688: crc = CRC4 0x28A7A0 of
 *     (reg << 18 | data << 4) over 23 bits; wait_ready; 0x400068 =
 *     (0x400068 & 0xFF000000) | reg << 18 | data << 4 | crc | 0x2800000
 *     (bits 25, 23); finish; then it reads reg 0xD and prints an error
 *     (string 0x2BCAD8, value 0xB5) if bit 13 is set
 *
 * The vendor loops forever on bit 31; here every wait gives up after the
 * wait limit (default 10 ms, ana_set_wait_limit; counted as a timeout, the
 * frame is not sent or its result not used). The RTC routines raise the
 * limit: cancelling an RTC sync after 10 ms wedged the bus (notes 3.6.8). Registers are reached through ANA_RD / ANA_WR so the host test
 * (test/host_cmd.c) can put an emulated analog die behind them.
 */
#include "platform.h"
#include "drivers.h"
#include "stage1.h"

#ifndef ANA_RD
#define ANA_RD(a)       REG32(a)
#define ANA_WR(a, v)    (REG32(a) = (v))
#endif

#define ANA_IDLE        0x80000000U
#define ANA_REQ         (1U << 25)
#define ANA_ENABLE      (1U << 24)
#define ANA_FRAME_READ  0x2C00000U	/* 0x28A66C: 11 << 22 */
#define ANA_FRAME_WRITE 0x2800000U	/* 0x28A6B6: 5 << 23 */
#define ANA_KEEP        0xFF000000U
#define ANA_WAIT_US     10000U
#define ANA_GAP_US      312U
#define ANA_REG_STATUS  0xDU
#define ANA_WRITE_ERR   (1U << 13)

static struct ana_stats st;
static uint32_t wait_limit;		/* 0 = ANA_WAIT_US (no .data in this firmware) */

uint32_t ana_set_wait_limit(uint32_t us)
{
	uint32_t old = wait_limit;

	wait_limit = us;
	return old;
}

static uint32_t wait_idle(void)
{
	uint64_t t0 = uptime_us();
	uint32_t us, limit = wait_limit ? wait_limit : ANA_WAIT_US;

	for (;;) {
		us = (uint32_t)(uptime_us() - t0);
		if (us > st.max_wait_us)
			st.max_wait_us = us;
		if (ANA_RD(R_ANA_BUS) & ANA_IDLE)
			return 1;
		if (us > limit) {
			st.timeouts++;
			return 0;
		}
		if (us > ANA_WAIT_US)
			wdt_feed();
	}
}

static uint32_t wait_ready(void)	/* 0x28A814 */
{
	if (!wait_idle())
		return 0;
	ANA_WR(R_ANA_BUS, ANA_RD(R_ANA_BUS) | ANA_REQ);
	return 1;
}

static uint32_t finish(void)		/* 0x28A830 */
{
	uint32_t ok = wait_idle();

	ANA_WR(R_ANA_BUS, ANA_RD(R_ANA_BUS) & ~ANA_REQ);
	delay_us(ANA_GAP_US);
	return ok;
}

/* hw_rtc_init 0x29B6DE..0x29B6F0: 0x400068 |= 1 << 25, then |= 1 << 24,
 * before its first register access (bit 24 = bus enable, inferred: no
 * other vendor code sets it except the analog IRQ 13 handler 0x28A76C). */
void ana_enable(void)
{
	ANA_WR(R_ANA_BUS, ANA_RD(R_ANA_BUS) | ANA_REQ);
	ANA_WR(R_ANA_BUS, ANA_RD(R_ANA_BUS) | ANA_ENABLE);
}

uint32_t ana_read(uint32_t reg, uint32_t *val)	/* 0x28A65C */
{
	uint32_t ok;

	*val = 0;
	if (!wait_ready())
		return 0;
	ANA_WR(R_ANA_BUS, (ANA_RD(R_ANA_BUS) & ANA_KEEP) | (reg & 0xF) << 18 |
	       ANA_FRAME_READ);
	ok = finish();
	*val = ANA_RD(R_ANA_DATA) & ANA_DATA_MASK;
	st.reads++;
	return ok;
}

uint32_t ana_write(uint32_t reg, uint32_t data)	/* 0x28A688 */
{
	uint32_t frame = ana_write_frame(reg, data), ok, s;

	if (!wait_ready())
		return 0;
	ANA_WR(R_ANA_BUS, (ANA_RD(R_ANA_BUS) & ANA_KEEP) | frame | ANA_FRAME_WRITE);
	ok = finish();
	st.writes++;
	/* 0x28A6C2..0x28A6D4: reg 0xD bit 13 after every write */
	if (ok && ana_read(ANA_REG_STATUS, &s) && (s & ANA_WRITE_ERR)) {
		st.write_errors++;
		return 0;
	}
	return ok;
}

void ana_get_stats(struct ana_stats *s)
{
	*s = st;
}
