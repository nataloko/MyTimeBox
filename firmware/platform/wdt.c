/*
 * wdt.c: the watchdog 0x400048, used the vendor way.
 *
 * Vendor code (Thumb, PROG; the Ghidra decompile collapses the start into
 * one store, the disassembly has three):
 *   hw_wdt_stop  0x22EC0C  0x400048 = 0
 *   hw_wdt_start 0x22EBC2  t clamped to 7; 0x400048 &= ~7 (0x22EBD4..
 *                          0x22EBDA); 0x400048 = 0x40000000 | t (0x22EBDC..
 *                          0x22EBE4, 0x400048 << 27 = 0x40000000); 0x400048
 *                          |= 0x80000000 (0x22EBE6..0x22EBEC)
 *   hw_wdt_kick  0x22EBF4  0x400048 |= 0x80000000
 *   app_wdt_start 0x2044B8 = stop, start(6); app_wdt_feed 0x2044CE = kick,
 *   called first in every main loop pass (0x28EB66).
 * All of them run with CPSR I set (0x26F0EC / 0x26F0F4).
 * Readings on the unit (hello-run1 log): 0x403E2055 at entry, i.e. the
 * boot ROM leaves it running (stage 1 has no reference to 0x400048), and
 * 0x003E1F30 right after writing 0: bit 30 reads back as "enabled", the
 * low 22 bits change on their own (a counter, inferred). With start(6)
 * the timeout is 12.7 s (WDT_TEST build on the unit, 2026-11-11: three
 * resets, each 12,733..12,811 ms after the last feed).
 *
 * The feed is the vendor read modify write. The vendor feeds once per main
 * loop pass, i.e. at most about once per tick; wdt_feed keeps to that
 * pattern (at most once per ms) even when called from tight wait loops.
 */
#include "platform.h"
#include "stage1.h"

#define WDT_ENABLE   0x40000000U
#define WDT_KICK     0x80000000U
#define FEED_MIN_US  1000

static uint32_t feeding_on;
static uint32_t feeds;
static uint64_t last_feed;

uint32_t wdt_read(void)
{
	return REG32(R_WDT);
}

void wdt_start(uint32_t t)
{
	uint32_t s;

	if (t > 7)
		t = 7;
	s = crit_enter();
	REG32(R_WDT) = 0;
	REG32(R_WDT) &= ~7U;
	REG32(R_WDT) = WDT_ENABLE | t;
	REG32(R_WDT) |= WDT_KICK;
	crit_exit(s);
	feeding_on = 1;
	last_feed = uptime_us();
}

void wdt_feed(void)
{
	uint64_t now;
	uint32_t s;

	if (!feeding_on)
		return;
	now = uptime_us();
	if (now - last_feed < FEED_MIN_US)
		return;
	last_feed = now;
	s = crit_enter();
	REG32(R_WDT) |= WDT_KICK;
	crit_exit(s);
	feeds++;
}

void wdt_feeding(uint32_t on)
{
	feeding_on = on;
}

uint32_t wdt_feeds(void)
{
	return feeds;
}
