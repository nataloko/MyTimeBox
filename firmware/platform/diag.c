/*
 * diag.c: timing figures for the Bluetooth bring up (README "Bluetooth
 * stage 0"), all measured with timer A (1 us, down counter):
 *   - the longest critical section: time with CPSR I set, from the
 *     outermost crit_enter to its crit_exit (cpu.S calls diag_crit_begin
 *     and diag_crit_end), and the address it returned to; the WFI of the
 *     idle loop restarts the clock (an IRQ ends the sleep at once, so a
 *     sleep is no IRQ latency); flash.c's stage 1 calls are inside such
 *     sections and also measured by flash.c per operation
 *   - per IRQ line the longest handler run, and the longest irq_dispatch
 *     entry (irq.c)
 * plus diag_get, which collects these with the IRQ counts, the stack high
 * water marks and flash.c's figures for the heartbeat and @@TBX STATUS.
 *
 * Its .bss lives here, linked after updater.c and updproto.c, and not in
 * cpu.S or irq.c: the files before the updater keep their .bss, so the
 * updater's RAM code keeps its addresses and bytes.
 */
#include "platform.h"
#include "stage1.h"

static uint32_t isr_max[32];
static uint32_t entry_max;
static uint32_t crit_t0, crit_max, crit_at;

/* microseconds from count a to count b of the down counter */
static uint32_t elapsed(uint32_t a, uint32_t b)
{
	if (a > TIMER_A_RELOAD)
		a = TIMER_A_RELOAD;
	if (b > TIMER_A_RELOAD)
		b = TIMER_A_RELOAD;
	return b <= a ? a - b : a + TIMER_A_RELOAD - b;
}

void diag_crit_begin(void)
{
	crit_t0 = timer_a_count();
}

void diag_crit_end(uint32_t caller)
{
	uint32_t d = elapsed(crit_t0, timer_a_count());

	if (d > crit_max) {
		crit_max = d;
		crit_at = caller;
	}
}

/* the clock measurement's loops (cpuclk.c) hold IRQs off on purpose */
void diag_crit_reset(void)
{
	uint32_t s = crit_enter();

	crit_max = 0;
	crit_at = 0;
	crit_exit(s);
}

void diag_isr_done(uint32_t line, uint32_t t0, uint32_t t1)
{
	uint32_t d = elapsed(t0, t1);

	if (line < 32 && d > isr_max[line])
		isr_max[line] = d;
}

void diag_entry_done(uint32_t t0, uint32_t t1)
{
	uint32_t d = elapsed(t0, t1);

	if (d > entry_max)
		entry_max = d;
}

void diag_get(struct diag *d)
{
	struct flash_stats fs;
	uint32_t s, i;

	flash_get_stats(&fs);
	s = crit_enter();
	d->isr_max_line = 0;
	for (i = 0; i < 32; i++) {
		d->irq_count[i] = irq_count(i);
		d->isr_max_us[i] = isr_max[i];
		if (isr_max[i] > isr_max[d->isr_max_line])
			d->isr_max_line = i;
	}
	d->entry_max_us = entry_max;
	d->crit_max_us = crit_max;
	d->crit_at = crit_at;
	crit_exit(s);
	d->flash_max_us = 0;
	for (i = 0; i < FLASH_OPS; i++)
		if (fs.max_off_us[i] > d->flash_max_us)
			d->flash_max_us = fs.max_off_us[i];
	d->irqoff_max_us = d->crit_max_us > d->flash_max_us ? d->crit_max_us : d->flash_max_us;
	d->svc_used = stack_svc_used();
	d->svc_size = stack_svc_size();
	d->irq_used = stack_irq_used();
	d->irq_size = stack_irq_size();
	d->canaries_ok = stack_canaries_ok();
}
