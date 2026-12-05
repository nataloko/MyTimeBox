/*
 * rtc.c: the RTC on the analog die, through anabus.c. Vendor routines
 * (disassembly of 04_PROG.bin):
 *
 *   hw_rtc_init(on) 0x29B6D0: prints "RTC:ANYKA"; 0x400068 |= 1 << 25,
 *     |= 1 << 24; reg 8 bit 0 set (on) or cleared (on = 0, the boot calls
 *     from app_power_on_check 0x20DD02 and 0x20DCA8); hw_rtc_wait_ready
 *     0x29B670: reg 0xF |= 0x2000, read reg 0xF until bit 13 is clear,
 *     then 0x400068 &= ~(1 << 25); prints "## rtc init"
 *   hw_rtc_get_time 0x22E93E: reg 0xD |= 0x10 (latch, inferred), then
 *     reg 0: sec [5:0], min [11:6]; reg 1: hour [4:0], day [9:5], weekday
 *     [12:10]; reg 2: month [3:0], year - 2000 [10:4]
 *   set time 0x22E8CE (called through 0x20E14A when the phone app sets
 *     the time, "Fwl_RTCSetTime ok"): the same three registers written,
 *     then reg 0xD |= 8 and reg 0xD read until bit 3 is clear
 *   alarm 0x22EA32 / 0x22E99E: regs 3, 4, 5, same layout, bit 13 = enable;
 *     not used here
 *   reg 0xD: bits 1 and 5 are event flags the analog IRQ 18 handler
 *     0x28A728 clears by writing them back, bit 13 a write error flag
 *     (0x28A6CA)
 *
 * The time format is calendar fields, not a counter: the year field is 7
 * bits from 2000 (2000..2127), the weekday 0 = Sunday (vendor 0x22CD0E).
 * The firmware keeps seconds since 2000-01-01 00:00:00 local time
 * (caltime.c) and converts.
 *
 * Writes at boot are only those of the vendor's own boot call
 * hw_rtc_init(0), and only after the registers were dumped with reads
 * alone; the time registers are written only by the host command
 * "@@TBX TIME" (app/commands.c).
 */
#include "platform.h"
#include "drivers.h"
#include "stage1.h"

#ifndef ANA_RD
#define ANA_RD(a)       REG32(a)
#define ANA_WR(a, v)    (REG32(a) = (v))
#endif

#define REG_CTL         RTC_REG_LATCH_CTL
#define CTL_APPLY       0x08U		/* 0x22E928: set after writing regs 0..2 */
#define CTL_LATCH       0x10U		/* 0x22E94A: set before reading regs 0..2 */
#define REG_ON          8U
#define REG_SYNC        0xFU
#define SYNC_BIT        0x2000U		/* 0x29B67C: 1 << 13 */
#define POLL_US         100000U
/* Bus wait limit for the RTC routines: the vendor waits forever; 10 ms
 * was too short for the sync at boot (notes 3.6.8). */
#define RTC_WAIT_US     2000000U

/* Read reg until (value & bit) == 0 or POLL_US passed; returns the time
 * taken in us, or POLL_US if it never cleared or the bus failed. */
static uint32_t wait_clear(uint32_t reg, uint32_t bit, uint32_t *last)
{
	uint64_t t0 = uptime_us();
	uint32_t us;

	for (;;) {
		us = (uint32_t)(uptime_us() - t0);
		if (!ana_read(reg, last))
			return POLL_US;
		if (!(*last & bit))
			return us;
		if (us >= POLL_US)
			return POLL_US;
	}
}

void rtc_dump(const char *what)
{
	uint32_t v[16], i, ok = 1;

	for (i = 0; i < 16 && ok; i++)
		ok = ana_read(i, &v[i]);
	if (!ok) {
		log_printf("rtc: regs %s: bus timeout at reg %lu, 0x400068=%08lx",
			   what, i - 1, ANA_RD(R_ANA_BUS));
		return;
	}
	log_printf("rtc: regs %s: 0-7 %04lx %04lx %04lx %04lx %04lx %04lx %04lx %04lx",
		   what, v[0], v[1], v[2], v[3], v[4], v[5], v[6], v[7]);
	log_printf("rtc: regs %s: 8-f %04lx %04lx %04lx %04lx %04lx %04lx %04lx %04lx",
		   what, v[8], v[9], v[10], v[11], v[12], v[13], v[14], v[15]);
}

uint32_t rtc_read(struct caltime *t, uint32_t raw[3])
{
	uint32_t ctl, ok, old = ana_set_wait_limit(RTC_WAIT_US);

	raw[0] = raw[1] = raw[2] = 0;
	ok = ana_read(REG_CTL, &ctl) && ana_write(REG_CTL, ctl | CTL_LATCH) &&
	     ana_read(0, &raw[0]) && ana_read(1, &raw[1]) && ana_read(2, &raw[2]);
	ana_set_wait_limit(old);
	rtc_regs_to_cal(raw, t);
	return ok;
}

uint32_t rtc_write(const struct caltime *t)
{
	uint32_t r[3], ctl, ok, old = ana_set_wait_limit(RTC_WAIT_US);

	rtc_cal_to_regs(t, r);
	ok = ana_write(0, r[0]) && ana_write(1, r[1]) && ana_write(2, r[2]) &&
	     ana_read(REG_CTL, &ctl) && ana_write(REG_CTL, ctl | CTL_APPLY) &&
	     wait_clear(REG_CTL, CTL_APPLY, &ctl) < POLL_US;
	ana_set_wait_limit(old);
	return ok;
}

void rtc_boot(void)
{
	struct caltime t;
	struct ana_stats as;
	uint32_t raw[3], r8 = 0, rf = 0, us, ok, old, step[4] = { 0 };
	uint64_t t0;
	char when[24];

	log_printf("rtc: analog bus at entry 0x400068=%08lx 0x40006c=%08lx",
		   ANA_RD(R_ANA_BUS), ANA_RD(R_ANA_DATA));
	rtc_dump("as found (reads only)");
	ana_enable();
	log_printf("rtc: bus enable as hw_rtc_init 0x29b6de: 0x400068=%08lx",
		   ANA_RD(R_ANA_BUS));
	rtc_dump("after bus enable");
	/* hw_rtc_init(0) 0x29B6F2..0x29B70E, then hw_rtc_wait_ready 0x29B670,
	 * with the bus wait limit raised (the vendor waits forever); each
	 * step timed, a write includes its reg 0xD read back */
	old = ana_set_wait_limit(RTC_WAIT_US);
	t0 = uptime_us();
	ok = ana_read(REG_ON, &r8);
	step[0] = (uint32_t)(uptime_us() - t0);
	ok = ok && ana_write(REG_ON, r8 & ~1U);
	step[1] = (uint32_t)(uptime_us() - t0) - step[0];
	ok = ok && ana_read(REG_SYNC, &rf);
	step[2] = (uint32_t)(uptime_us() - t0) - step[0] - step[1];
	ok = ok && ana_write(REG_SYNC, rf | SYNC_BIT);
	step[3] = (uint32_t)(uptime_us() - t0) - step[0] - step[1] - step[2];
	us = ok ? wait_clear(REG_SYNC, SYNC_BIT, &rf) : POLL_US;
	ANA_WR(R_ANA_BUS, ANA_RD(R_ANA_BUS) & ~(1U << 25));
	ana_set_wait_limit(old);
	ana_get_stats(&as);
	log_printf("rtc: hw_rtc_init(0): reg 8 %04lx -> bit 0 cleared, reg f sync bit "
		   "%s after %lu us (reg f %04lx), bus timeouts %lu write errors %lu",
		   r8, us < POLL_US ? "cleared" : "STUCK", us, rf, as.timeouts,
		   as.write_errors);
	log_printf("rtc: hw_rtc_init(0) steps: read 8 %lu us, write 8 %lu us, read f %lu us, "
		   "write f %lu us; longest bus wait %lu us, 0x400068=%08lx",
		   step[0], step[1], step[2], step[3], as.max_wait_us, ANA_RD(R_ANA_BUS));
	rtc_dump("after hw_rtc_init(0)");
	ok = rtc_read(&t, raw);
	cal_format(when, sizeof(when), &t);
	log_printf("rtc: time %s weekday %u (regs 0-2 %04lx %04lx %04lx)%s%s", when,
		   (unsigned)t.wday, raw[0], raw[1], raw[2], ok ? "" : ", BUS ERROR",
		   cal_valid(&t) ? "" : ", not a valid time (never set?)");
}
