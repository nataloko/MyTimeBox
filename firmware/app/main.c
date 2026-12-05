/*
 * main.c: timebox, a clock for the Divoom Timebox Evo.
 *
 * Reached from stage 1 boot_main through thunk 0x804030 -> app_entry
 * (0x2012B4, fixed.c), in SVC mode on the stage 1 SVC stack (top
 * 0x81ED00), with MMU and caches on, UART0 open at 115200, timer A
 * started by the DrvLib hook and the watchdog left running by the boot
 * ROM.
 *
 * Boot: platform bring up, watchdog (vendor start(6)), updater, flash
 * access layer, the running slot and the trial record (plan 11, slot.c:
 * a build on trial counts its boots and goes back to the other slot after
 * 3 without confirmation), power, IRQs, the settings from
 * the flash store, the clock (measured; switched to the stock 240 MHz
 * point when the setting clock is 240, platform/cpuclk.c), screen power on
 * (UART2 opened at the clock now set), the audio registers as found and the
 * amplifier pin rule (block 6, reads only: audio_boot), plus held at
 * power on for 3 s (a beep, then the other slot starts), the observe only
 * readings of the block 4 drivers (keys, battery and charger, RTC:
 * clock_boot), the file table
 * and the animation index (media_boot, reads only), the VOICE prompt index
 * (voice_boot, reads only; its checksum runs in the background), self
 * tests while the GD32 boots, then the
 * clock app (clock.c, display modes in media.c) and the main loop with:
 *   - a 4 Hz display timer (boot page for 5 s, then the clock),
 *   - the 20 ms key scan, 2 s battery sampling, 60 s RTC sync,
 *   - a heartbeat log every 5 s (while Bluetooth audio streams: one summary
 *     line every 30 s instead),
 *   - BT=1 builds (Bluetooth stage 2, bt/bt_host.c): the key region read
 *     and its inactive bank erased ahead, then the radio and BTstack
 *     started 5 s later when the setting bt is on (and audio is idle);
 *     BTstack's run loop once per main loop pass,
 *   - the updater's UART0 RX poll in the main loop (platform.c, updater.c):
 *     the line "@@TBX UPDATE" enters update mode, other "@@TBX ..." lines
 *     are host commands (commands.c),
 *   - WDT_TEST builds only: feeding stops at 20 s of uptime and a line is
 *     logged every 100 ms until the watchdog resets the unit,
 *   - TRIAL_FAIL builds only (plan 11 step 5.4): a soft reset at 20 s of
 *     uptime, so a trial of this build is never confirmed and the trial
 *     logic reverts it after 3 boots (after slot_boot, plan R10).
 *
 * MAINT builds (the maintenance helper, plan 14, README "Maintenance
 * helper"): the same boot up to the self tests, with app/maint.c in place
 * of the clock app: no clock_boot, media_boot or voice_boot (nothing reads
 * the asset regions), maint_boot reads only the file table; maint_start
 * draws the helper's screen and takes the keys and the host commands; the
 * slot logic, the plus key, the trial confirmation, the watchdog and the
 * radio (with the update link) as in the normal build.
 */
#include "app.h"
#include "drivers.h"
#include "stage1.h"
#include "audio.h"
#include "bt.h"
#include "bt_host.h"

#ifndef WDT_TEST
#define WDT_TEST 0
#endif
#ifndef TRIAL_FAIL
#define TRIAL_FAIL 0
#endif

#define HEARTBEAT_US      5000000
#define WDT_TEST_STOP_US  20000000
#define WDT_TEST_LOG_US   100000
#define TRIAL_FAIL_US     20000000

/* Image header at 0x200000. Stage 1 never reads PROG's header
 * (01-boot.md 4.4); this only identifies the image in a flash dump. */
const char image_header[] __attribute__((section(".image_header"), used)) =
	"TIMEBOX custom PROG " BUILD_ID;

extern uint32_t __bss_start[], __bss_end[];
extern uint8_t __heap_start[], __heap_end[];

void timebox_main(void) __attribute__((noreturn));

/* Bluetooth stage 0 figures (diag.c): IRQ off maxima, per line handler
 * maxima for the lines that ran (line:count/max us) */
static void diag_heartbeat(void)
{
	struct diag d;
	char buf[160];
	uint32_t i, n = 0;

	diag_get(&d);
	for (i = 0; i < 32 && n + 24 < sizeof(buf); i++)
		if (d.irq_count[i] || d.isr_max_us[i])
			n += (uint32_t)fmt_snprintf(buf + n, sizeof(buf) - n, " %lu:%lu/%lu", i,
						    d.irq_count[i], d.isr_max_us[i]);
	buf[n] = 0;
	log_printf("hb: irq off max %lu us (crit %lu us at %08lx, flash %lu us), isr max %lu us "
		   "line %lu, entry max %lu us; line:count/max us%s", d.irqoff_max_us,
		   d.crit_max_us, d.crit_at, d.flash_max_us, d.isr_max_us[d.isr_max_line],
		   d.isr_max_line, d.entry_max_us, n ? buf : " none");
}

#if BT
static uint32_t stream_beats;		/* heartbeats skipped since the last summary line */
#endif
#define PLAY_LINE_S 10U			/* while a sound plays: one short line this often */
static uint32_t play_beats;

static void heartbeat(int id, void *arg)
{
	struct platform_stats ps;
	struct heap_stats hs;
	struct upd_link_stats us;
	uint32_t ms = uptime_ms();

	(void)id;
	(void)arg;
	if (!MAINT && sbcplay_busy())
		return;		/* its lines would block the main loop for tens of ms */
#if BT
	if (bt_host_streaming()) {
		/* speaker mode (Bluetooth stage 4b, plan F8): the block would wait
		 * for room in the log ring for tens of ms while the radio's receive
		 * ring fills; one summary line every BT_A2DP_LINE_S instead, and the
		 * block again from the first heartbeat after the stream */
		if (++stream_beats >= BT_A2DP_LINE_S * 1000000U / HEARTBEAT_US) {
			stream_beats = 0;
			bt_host_stream_line();
		}
		return;
	}
	stream_beats = 0;
#endif
	if (audio_busy()) {
		/* a sound plays (an alarm tune, a prompt, a tone): plan 20 M8.2 S3,
		 * device 1: the block below (about 1.6 KB) waited for room in the
		 * 1 KB log ring for 73 to 90 ms, longer than the audio ring's 70 ms of
		 * queued blocks, and an alarm tune underran once per heartbeat; one
		 * short line every PLAY_LINE_S instead, the block again after it */
		if (++play_beats >= PLAY_LINE_S * 1000000U / HEARTBEAT_US) {
			struct audio_status a;

			play_beats = 0;
			audio_get_status(&a);
			mem_stats(&hs);
			log_printf("hb: playing %s, volume %lu, %lu blocks, %lu underruns, queued %lu; heap free "
				   "%lu largest %lu", a.src, (unsigned long)a.volume, (unsigned long)a.blocks,
				   (unsigned long)a.underruns, (unsigned long)a.queued, (unsigned long)hs.free,
				   (unsigned long)hs.largest);
		}
		return;
	}
	play_beats = 0;
	platform_get_stats(&ps);
	mem_stats(&hs);
	upd_get_stats(&us);
	log_printf("hb: up %lu.%03lu s, ticks %lu, irq19 %lu irq20 %lu entries %lu "
		   "spurious %lu (lines %08lx)", ms / 1000, ms % 1000, tick_count(),
		   irq_count(IRQ_TIMER_A), irq_count(IRQ_TIMER_B), irq_entries(),
		   irq_spurious(), irq_spurious_bits());
	log_printf("hb: events posted %lu dispatched %lu dropped %lu max depth %lu, "
		   "loops %lu idle %lu, frames %lu, log drops %lu waits %lu",
		   platform_evq.posted, ps.dispatched, platform_evq.dropped,
		   platform_evq.max_depth, ps.loops, ps.idles, screen_frames(),
		   log_dropped(), log_waits());
	log_printf("hb: heap used %lu free %lu largest %lu, wdt feeds %lu reg %08lx, "
		   "stack svc %lu/%lu irq %lu/%lu bytes, canaries %s", hs.used,
		   hs.free, hs.largest, wdt_feeds(), wdt_read(), stack_svc_used(),
		   stack_svc_size(), stack_irq_used(), stack_irq_size(),
		   stack_canaries_ok() ? "ok" : "BROKEN");
	log_printf("hb: upd rx %s, bytes %lu ignored %lu magic %lu cmds %lu, ring index "
		   "%lu, status flags seen %08lx, status %08lx", us.ok ? "on" : "OFF",
		   us.bytes, us.ignored, us.magic, us.cmds, us.index, us.flags, us.status);
	diag_heartbeat();
	if (MAINT) {
		maint_heartbeat();
	} else {
		clock_heartbeat();
		voice_heartbeat();
	}
#if BT
	bt_host_heartbeat();
#endif
}

#if WDT_TEST
static uint32_t wdt_stop_ms;

static void wdt_test_log(int id, void *arg)
{
	(void)id;
	(void)arg;
	log_printf("wdt-test: %lu ms without feed, 0x400048=%08lx",
		   uptime_ms() - wdt_stop_ms, wdt_read());
}

static void wdt_test_stop(int id, void *arg)
{
	(void)id;
	(void)arg;
	wdt_feeding(0);
	wdt_stop_ms = uptime_ms();
	log_printf("wdt-test: feeding stopped, 0x400048=%08lx; the last "
		   "wdt-test line before the stage 1 INIT line gives the timeout",
		   wdt_read());
	timer_start(WDT_TEST_LOG_US, WDT_TEST_LOG_US, wdt_test_log, 0);
}
#endif

#if TRIAL_FAIL
static void trial_fail(int id, void *arg)
{
	(void)id;
	(void)arg;
	log_printf("trial-fail: test build, soft reset at %lu ms (never confirmed)",
		   (unsigned long)uptime_ms());
	power_soft_reset();
}
#endif

/* The setting clock is 240 and the play key is not held. Not the clock
 * key (code 0): the stock firmware enters the ROM mass boot when it is
 * held at power on (notes 3.6.1; hw_enter_rom_massboot 0x8028A4 is stage 1
 * code, so the check may run under this firmware too). The key scan does
 * not run yet: two direct readings of the ladder (keys_held_now). */
static uint32_t clock_step_wanted(void)
{
	uint32_t mv, code;

	if (settings_get()->clock != 240)
		return 0;
	code = keys_held_now(&mv);
	if (code != KEY_CODE_PLAY)
		return 1;
	log_printf("clock: play key held at power on (%lu mV): the 240 MHz step is skipped "
		   "this boot, the setting stays 240", mv);
	return 0;
}

static uint32_t until_next(uint32_t period_us)
{
	return period_us - (uint32_t)(uptime_us() % period_us);
}

void timebox_main(void)
{
	uint32_t mask_in = REG32(R_IRQ_MASK), fiq_in = REG32(R_FIQ_MASK);
	uint32_t wdt_in = REG32(R_WDT), sctlr, sp;
	enum tick_mode mode;
	uint32_t tests_ok;

	platform_early_init();
	log_printf("TIMEBOX clock demo %s%s%s%s", BUILD_ID,
		   WDT_TEST ? " (WDT_TEST: feeding stops at 20 s)" : "",
		   TRIAL_FAIL ? " (TRIAL_FAIL: soft reset at 20 s)" : "",
		   MAINT ? " (MAINT: the maintenance helper)" : "");
	sctlr = cpu_get_sctlr();
	sp = cpu_get_sp();
	log_printf("cpu: cpsr=%08lx sctlr=%08lx (V=%lu, vectors at %s), sp=%08lx",
		   cpu_get_cpsr(), sctlr, sctlr >> 13 & 1,
		   sctlr & (1U << 13) ? "0xffff0000" : "0x00000000", sp);
	log_printf("irq: at entry 0x401000=%08lx 0x401004=%08lx; all masked, FIQ "
		   "off", mask_in, fiq_in);
	wdt_start(WDT_TIMEOUT_VENDOR);
	log_printf("wdt: at entry 0x400048=%08lx; vendor start(%lu): %08lx",
		   wdt_in, WDT_TIMEOUT_VENDOR, wdt_read());
	log_printf("ram: .bss %08lx..%08lx, heap %08lx..%08lx (%lu bytes), svc "
		   "stack %08lx..%08lx", (uint32_t)__bss_start, (uint32_t)__bss_end,
		   (uint32_t)__heap_start, (uint32_t)__heap_end,
		   (uint32_t)(__heap_end - __heap_start),
		   (uint32_t)(S1_SVC_CANARY + 4), (uint32_t)S1_SVC_STACK_TOP);
	upd_init();
	flash_init();
	slot_boot();		/* plan 11: the running slot, a trial counted or reverted */
	power_init();
	mode = platform_irq_init();
	settings_boot();
	/* Bluetooth stage 4a: the clock measured, and switched to the stock
	 * 240 MHz point if the setting says so, before UART2 is opened; the
	 * play key held at power on skips the switch for this boot */
	cpuclk_boot(clock_step_wanted());
	screen_power_on();
	audio_boot();
	audio_set_volume(settings_get()->volume);
	slot_key_boot();	/* plan 11 D4: plus held at power on starts the other slot */
	if (MAINT) {
		maint_boot();	/* plan 14: the file table only, no asset read */
	} else {
		clock_boot();
		media_boot();
	}
	tests_ok = selftest_run(mode) == 0;
	/* after the self tests: its background checksum reads 8 KiB of flash
	 * every 10 ms (about 4.6 ms each), which made the 50 ms one shot timer
	 * test fire 3.8 ms late on the unit (notes 3.6.8) */
	if (!MAINT)
		voice_boot();

	screen_wait_ready();
	/* brightness 0..100, from the settings */
	screen_cmd(1, MAINT ? maint_bright_pct() : clock_bright_pct());
	screen_cmd(4, 0);		/* orientation 0 (as sent) */
	screen_cmd(2, 1);		/* display on */
	if (MAINT)
		maint_start(tests_ok);
	else
		clock_start(tests_ok);
	if (!MAINT && tests_ok)
		effect_play(AUDIO_FX_ON);	/* plan 16 D7, after the self tests */
	slot_start(tests_ok);
#if BT
	bt_host_boot();		/* Bluetooth stage 2: key region, radio start 5 s later */
#endif
	timer_start(until_next(HEARTBEAT_US), HEARTBEAT_US, heartbeat, 0);
#if WDT_TEST
	{
		uint64_t now = uptime_us();

		timer_start(now < WDT_TEST_STOP_US ?
			    (uint32_t)(WDT_TEST_STOP_US - now) : 0, 0,
			    wdt_test_stop, 0);
	}
#endif
#if TRIAL_FAIL
	{
		uint64_t now = uptime_us();

		timer_start(now < TRIAL_FAIL_US ? (uint32_t)(TRIAL_FAIL_US - now) : 0, 0,
			    trial_fail, 0);
	}
#endif
	log_printf("main: display at 4 Hz, keys every 20 ms, battery every 2 s, RTC sync "
		   "every 60 s, settings check every 1 s, heartbeat every 5 s, main loop");
	platform_run();
}
