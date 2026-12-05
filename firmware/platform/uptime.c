/*
 * uptime.c: 64 bit microsecond uptime from timer A (pure code, host tested).
 *
 * Timer A (0x400034 [21:0]) counts down from TIMER_A_RELOAD at 1 MHz
 * (confirmed on the unit with a stopwatch, notes 3.6.2) and reloads every
 * 2 s. Each call adds the counts elapsed since the previous call, taking
 * one reload into account when the count went up. This is exact as long
 * as consecutive calls are less than 2 s apart; time.c guarantees that
 * with the tick ISR (every 1 ms) and the timer A wrap ISR (every 2 s, line
 * 19), either of which alone is enough.
 *
 * The vendor keeps whole seconds in 0x803954 instead (+2 per wrap in the
 * timer A ISR 0x802120) and patches the wrap race in 0x802200; the delta
 * method has no such race. Whether the counter reloads to TIMER_A_RELOAD
 * or TIMER_A_RELOAD - 1 is not known; the difference is 1 us per 2 s.
 */
#include "platform.h"

void uptime_reset(struct uptime *u, uint32_t count)
{
	u->last = count > TIMER_A_RELOAD ? TIMER_A_RELOAD : count;
	u->us = 0;
}

uint64_t uptime_advance(struct uptime *u, uint32_t count)
{
	uint32_t d;

	/* Before the first reload the count can read above the reload value
	 * (hello read 0x3FFFFE right after the start, hello-run1 log). */
	if (count > TIMER_A_RELOAD)
		count = TIMER_A_RELOAD;
	if (count <= u->last)
		d = u->last - count;
	else
		d = u->last + TIMER_A_RELOAD - count;
	u->last = count;
	u->us += d;
	return u->us;
}
