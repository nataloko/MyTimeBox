/*
 * loopgap.c: how long the main loop is away (Bluetooth stage 3, README
 * "Bluetooth stage 3"). platform_loop_once times every pass that did work
 * (UART0 poll, one event or the due timers) with uptime_us; the WFI sleep is
 * not counted. The longest pass is the longest time anything that only the
 * main loop does (refilling the audio ring, delivering media packets,
 * writing the next display slice) can be late. Pure: the host simulation
 * (test/host_a2dp.c) feeds it its own pass times.
 *
 * Its own file, linked after the updater: its .bss comes after the
 * updater's, whose RAM code refers to its variables by address.
 */
#include "platform.h"

struct loop_gap loop_gap;

static const uint32_t limits[LOOP_GAP_BINS] = { 5000, 10000, 20000, 40000 };

void loop_gap_note(uint32_t us)
{
	uint32_t i;

	if (loop_gap.skip) {
		loop_gap.skip = 0;
		return;
	}
	loop_gap.passes++;
	if (us > loop_gap.max_us)
		loop_gap.max_us = us;
	for (i = 0; i < LOOP_GAP_BINS; i++)
		if (us > limits[i])
			loop_gap.over[i]++;
}

void loop_gap_reset(void)
{
	memset(&loop_gap, 0, sizeof(loop_gap));
	loop_gap.skip = 1;			/* the pass that resets is not counted */
}

uint32_t loop_gap_limit(uint32_t i)
{
	return i < LOOP_GAP_BINS ? limits[i] : 0;
}
