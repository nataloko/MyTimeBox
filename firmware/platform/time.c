/*
 * time.c: timer A (time base), timer B (tick), uptime, delays.
 *
 * Both timers are programmed exactly as the vendor hw_timer_init 0x29B754:
 *   0x29B770..0x29B786  0x400010 |= 3, then bits 16, 17 cleared and set
 *                       (clock gate and reset pulse of both timers)
 *   0x29B788..0x29B7A0  0x400030 = 0x1E8480, then |= 0x4C000000 (19 << 26)
 *   0x29B7A2..0x29B7AE  0x400038 = 10,       then |= 0x4C000000
 *   0x29B7B0..0x29B7C0  0x401000 |= 0x80000, then |= 0x100000 (lines 19, 20)
 * and acknowledged like the vendor ISRs: 0x400030 |= 1 << 28 (timer A,
 * 0x802120..0x80212A, line 19), 0x400038 |= 1 << 28 (timer B, 0x8020B0..
 * 0x8020BC, line 20). Bit 29 of 0x400030 reads as "wrapped, not yet
 * acknowledged" (0x802200 adds the 2 s when it is set and the count is
 * above 0x1B7740); the same layout is assumed for timer B (inferred).
 *
 * Timer A: 1 MHz, reload 2,000,000, confirmed on the unit (notes 3.6.2).
 *
 * Timer B, the tick: reload 10 with the same control bits. Its period is
 * not measured anywhere; 1 ms is inferred from the vendor code:
 *   - the micro task tick is a soft timer of 10 timer B ticks
 *     (kern_microtask_create 0x22FA0A: kern_softtimer_start(10, 1, 0x801531)),
 *     and the soft timer counts timer B interrupts (0x8020D4..0x8020E2);
 *   - movie playback creates a micro task with period frame_time / 10
 *     (disp_movie_play_start 0x22CB62: rt_udiv10 of the frame time, default
 *     500, built in frames 1000), and the Divoom frame time is in ms;
 *   so one micro task period is 10 ms, one soft timer tick 1 ms, and timer
 *   B counts at 10 kHz (a different clock or prescaler from timer A's 1 MHz;
 *   inferred). With timer A's clock, reload 10 would be 100 kHz.
 * MEASURED on the unit (notes 3.6.3, 2026-11-10): timer B counts at 10 kHz
 * and its period is (reload + 1) counts, so the vendor reload 10 gives
 * 909 Hz (self test: 908.998 Hz against timer A). The vendor tick is
 * therefore 1.1 ms; we use reload 9 (TICK_RELOAD) for an exact 1 kHz.
 * The firmware therefore measures before it trusts it: tick_preflight
 * polls the pending flag with the line masked and platform.c rescales the
 * reload if the rate is far from 1 kHz; the self test then measures the
 * interrupt rate against timer A over 1 s. Software timer deadlines are in
 * microseconds of uptime (swtimer.c), so the tick rate only changes how
 * soon a due timer is noticed, never how long it waits.
 */
#include "platform.h"
#include "stage1.h"

#define TIMER_START    0x4C000000U	/* 0x29B796..0x29B7A0 */
#define TIMER_ACK      (1U << 28)
#define TIMER_PENDING  (1U << 29)
#define TIMER_COUNT    0x3FFFFFU	/* 22 bit count (0x802210..0x802212) */

static struct uptime clock;
static volatile uint32_t ticks;
static volatile uint32_t wraps;
static volatile uint32_t timers_posted;	/* an EV_TIMERS is queued */
static void (*volatile once_fn)(uint32_t tick);
static uint32_t reload_b;
static enum tick_mode mode;

/* Register writes of hw_timer_init 0x29B754 for timer A, same order
 * (0x29B770..0x29B7A0), without the IRQ enable; the clock gate and reset
 * pulse cover timer B too. Runs from the DrvLib hook, before .bss is set
 * up, so it uses no globals. */
void timer_a_start(void)
{
	REG32(R_CLK_GATE2) |= 0x3;
	REG32(R_CLK_GATE2) &= ~0x30000U;
	REG32(R_CLK_GATE2) |= 0x30000;
	REG32(R_TIMER_A) = TIMER_A_RELOAD;
	REG32(R_TIMER_A) |= TIMER_START;
}

/* The count is read until two reads agree (at most 8 tries), so a torn
 * read of the free running counter cannot be taken for a wrap (which would
 * add 2 s). Not seen on the unit; cheap insurance. No .bss use. */
uint32_t timer_a_count(void)
{
	uint32_t a = REG32(R_TIMER_A_CNT) & TIMER_COUNT, b = a, n;

	for (n = 0; n < 8; n++) {
		b = REG32(R_TIMER_A_CNT) & TIMER_COUNT;
		if (a == b)
			break;
		a = b;
	}
	return b;
}

void time_init(void)
{
	uptime_reset(&clock, timer_a_count());
}

uint64_t uptime_us(void)
{
	uint32_t s = crit_enter();
	uint64_t v = uptime_advance(&clock, timer_a_count());

	crit_exit(s);
	return v;
}

uint32_t uptime_ms(void)
{
	return (uint32_t)(uptime_us() / 1000);
}

void delay_us(uint32_t us)
{
	uint64_t end = uptime_us() + us;

	while (uptime_us() < end)
		wdt_feed();
}

void delay_ms(uint32_t ms)
{
	delay_us(ms * 1000);
}

/* Timer B as the vendor (0x29B7A2..0x29B7AE), without the IRQ enable. */
void tick_timer_start(uint32_t reload)
{
	reload_b = reload;
	REG32(R_TIMER_B) = reload;
	REG32(R_TIMER_B) |= TIMER_START;
}

uint32_t tick_reload(void)
{
	return reload_b;
}

uint32_t tick_preflight(uint32_t window_us)
{
	uint32_t n = 0, st0, st1 = 0, st2 = 0, ctrl, stuck = 0;
	uint64_t t0;

	REG32(R_TIMER_B) |= TIMER_ACK;
	st0 = REG32(R_IRQ_STATUS);
	t0 = uptime_us();
	while (uptime_us() - t0 < window_us) {
		if (!(REG32(R_TIMER_B) & TIMER_PENDING))
			continue;
		if (!n)
			st1 = REG32(R_IRQ_STATUS);
		REG32(R_TIMER_B) |= TIMER_ACK;
		if (!n)
			st2 = REG32(R_IRQ_STATUS);
		/* A flag still set right after its ack is not the pending
		 * flag assumed here: no estimate rather than a wrong one. */
		if (REG32(R_TIMER_B) & TIMER_PENDING) {
			stuck = 1;
			break;
		}
		n++;
	}
	ctrl = REG32(R_TIMER_B);
	log_printf("tick: preflight, reload %lu, %lu pending flags in %lu us%s, "
		   "0x400038=%08lx", reload_b, n, window_us,
		   stuck ? " (bit 29 stays set after the ack: no estimate)" : "",
		   ctrl);
	log_printf("tick: 0x401008 before=%08lx, at first flag=%08lx, after its "
		   "ack=%08lx", st0, st1, st2);
	if (stuck)
		return 0;
	return (uint32_t)((uint64_t)n * 1000000 / window_us);
}

/* EV_TIMERS: posted once, cleared when the main loop handles it. */
static void tick_work(uint64_t now)
{
	if (!timers_posted && now >= swt_next_due(&platform_timers)) {
		timers_posted = 1;
		if (ev_post(EV_TIMERS, 0, 0) < 0)
			timers_posted = 0;	/* queue full: retry next tick */
	}
}

/* Line 20, like kern_tick_isr 0x8020B0: acknowledge first. */
static void tick_isr(void)
{
	void (*fn)(uint32_t) = once_fn;

	REG32(R_TIMER_B) |= TIMER_ACK;
	ticks++;
	if (fn) {
		once_fn = 0;
		fn(ticks);
	}
	tick_work(uptime_advance(&clock, timer_a_count()));
}

/* Line 19, like hw_timer0_isr 0x802120 (which also adds 2 to the stage 1
 * seconds word 0x803954; not done here, see stage1.h hw_delay_us). */
static void timer_a_isr(void)
{
	REG32(R_TIMER_A) |= TIMER_ACK;
	wraps++;
	(void)uptime_advance(&clock, timer_a_count());
}

void time_attach_irqs(void)
{
	irq_attach(IRQ_TIMER_A, timer_a_isr);
	irq_attach(IRQ_TIMER_B, tick_isr);
}

void tick_set_mode(enum tick_mode m)
{
	mode = m;
}

enum tick_mode tick_get_mode(void)
{
	return mode;
}

uint32_t tick_count(void)
{
	return ticks;
}

uint32_t timer_a_wraps(void)
{
	return wraps;
}

void tick_call_once(void (*fn)(uint32_t tick))
{
	once_fn = fn;
}

void tick_poll(void)
{
	tick_work(uptime_us());
}

/* Main loop side of EV_TIMERS (platform.c). */
void time_run_timers(void)
{
	timers_posted = 0;
	swt_run(&platform_timers, uptime_us());
}
