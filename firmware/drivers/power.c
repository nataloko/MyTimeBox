/*
 * power.c: the vendor power related register writes, copied in the vendor
 * order with the PROG address of each original instruction. Verified on
 * the unit with hello (notes 3.6.2): the unit stays on after the power key
 * is released. Vendor call chain at boot:
 *   app_entry 0x2012B4 -> app_hw_init 0x20DED2:
 *     hw_pinmux_set_pinlist 0x23E6B2      (pinmux_init in pinmux.c)
 *     hw_pmu_init_core(1) 0x231234        (pmu_init_core below)
 *     hw_sys_regs_init 0x22DCC8           (sys_regs_init below)
 *     app_power_on_check 0x20DD02         (power_on_check_part below,
 *                                          then disp_screen_init 0x229ABE
 *                                          = screen_bringup in screen.c)
 *     app_wdt_start 0x2044B8              (wdt_start in wdt.c, called by
 *                                          main before power_init)
 *
 * Which of these writes keeps the unit powered is not isolated
 * (00-overview.md section 10, rank 1); the whole sequence does (hello).
 * Evidence: the vendor app_power_on_check powers the unit off
 * actively (app_power_off 0x20D998 -> hw_pmu_power_down 0x802938:
 * watchdog 7, 0x4000CC |= 1) when ONOFF is released within BOARD
 * sys[1] = 500 ms, which only makes sense if the supply stays on without
 * the key once the firmware runs. No GPIO "power hold" was found. The
 * candidates copied here are the PMU LDO sequence, the 0x4000CC bit 1
 * clear then set at the start of app_power_on_check, and GPIO14 high.
 *
 * Power off (power_off_now, power_soft_reset at the end of the file):
 * the second half of the vendor app_power_off and its hw_soft_reset.
 */
#include "platform.h"
#include "drivers.h"
#include "stage1.h"
#include "audio.h"
#include "bt.h"
#if CTRL_OWN
#include "ctrl.h"
#endif

#define CC REG32(R_PMU_CC)

/* hw_pmu_init_core(1) 0x231234 and what it calls. */
static void pmu_init_core(void)
{
	/* hw_pmu_ldo_init 0x22E654 */
	CC &= ~0x200U;				/* 0x22E658..0x22E65E */
	delay_ms(1);				/* 0x22E662 hw_delay_ms(1) */
	CC = (CC & ~0x1C0U) | 0x180;		/* 0x22E666..0x22E674, LDO33 select 6 */
	delay_ms(50);				/* 0x22E678 hw_delay_ms(50) */
	CC |= 0x30;				/* 0x22E67C..0x22E682 */
	/* 0x22E624, tail of hw_pmu_ldo_init */
	REG8(R_BT_470001) = 0;			/* 0x22E62C strb */
	REG32(R_ANA_D8) = 0x1000;		/* 0x22E634 */
	s1_ana_d8_set_a00();			/* 0x22E636 -> 0x802084 */
	REG32(R_SYS_08) &= ~0x1000U;		/* 0x22E63E..0x22E642 */
	s1_hw_clk_gate(4, 0);			/* 0x22E648 -> 0x802800 */
	s1_hw_clk_module_reset(4);		/* 0x22E64E -> 0x8027B0 */
	/* hw_pmu_ldo_enable(1) 0x22E86C */
	CC &= ~0x30U;				/* 0x22E878 */
	/* hw_pmu_set_ldo_x(7) 0x22E6A0 */
	CC = (CC & ~0x7000U) | 0x7000;		/* 0x22E6A2..0x22E6AE */
	REG32(R_ANA_C8) |= 0x4000;		/* 0x22E6B4..0x22E6BA */
	/* 0x231256: vendor prints "pmu init core:" 7 */
	log_printf("power: pmu init core, 0x4000cc=%08lx", CC);
	/* hw_pmu_set_ldo33_sel(6) 0x22E70A, called from 0x231260 */
	CC = (CC & ~0x1C0U) | (6U << 6);	/* 0x22E714..0x22E720 */
	/* hw_otp_read_trim 0x24284A (0x231266): not copied, it only reads the
	 * OTP trim bytes for Bluetooth (0x400090/0x400094) and prints them. */
}

/* hw_sys_regs_init 0x22DCC8, every access in order. */
static void sys_regs_init(void)
{
	uint32_t v;

	REG32(R_SYS_08) = (REG32(R_SYS_08) & ~0x1FU) | 0x19;	/* 0x22DCCE..0x22DCD8 */
	/* hw_adc_clk_off 0x28A3B4 */
	REG32(R_SYS_08) |= 0x20;
	REG32(R_ANA_C8) &= ~0x04000000U;
	/* hw_adc_mux_pre 0x28A3EC */
	REG32(R_SYS_08) &= ~0x40U;
	REG32(R_SYS_08) |= 0x40;
	REG32(R_ANA_C8) &= ~0x02000000U;
	REG32(R_ANA_C8) |= 0x02000000;
	REG32(R_PINMUX1) |= 0x80000000;				/* 0x22DCE2..0x22DCEC */
	REG32(R_PINMUX3) |= 0x30;				/* 0x22DCEE..0x22DCF8 */
	v = REG32(R_ANA_C8);					/* 0x22DCFA..0x22DD20 */
	v &= ~0x02000000U;
	v |= 0x00030000 | 0x00040000 | 0x00080000 | 0x01000000 | 0x00800000;
	v &= ~(0x00400000U | 0x00200000U | 0x00100000U);
	REG32(R_ANA_C8) = v;
	v |= 0x02000000;					/* 0x22DD22..0x22DD26 */
	REG32(R_ANA_C8) = v;
	(void)REG32(R_GPIO_24);					/* 0x22DD28..0x22DD40 */
	REG32(R_GPIO_24) = 0;
	v = REG32(R_GPIO_24);
	REG32(R_GPIO_24) = v | 0x5001E;
	(void)REG32(R_GPIO_2C);					/* 0x22DD42..0x22DD50 */
	REG32(R_GPIO_2C) = 0;
	v = REG32(R_GPIO_2C);
	REG32(R_GPIO_2C) = v | 0xC8012C;
	REG32(R_SARADC_EN) &= ~0x380000U;			/* 0x22DD52..0x22DD5E */
	v = REG32(R_SARADC_EN);					/* 0x22DD60..0x22DD62 */
	REG32(R_SARADC_EN) = v;
	/* hw_adc_clk_on 0x28A3D0 */
	REG32(R_SYS_08) &= ~0x20U;
	REG32(R_ANA_C8) |= 0x04000000;
	REG32(R_ANA_C0) |= 1;					/* 0x22DD68..0x22DD6E */
}

/* Start of app_power_on_check 0x20DD02, up to disp_screen_init. */
static void power_on_check_part(void)
{
	/* 0x20DD04 -> 0x23EA90: bit 1 cleared, then set */
	CC &= ~0x2U;
	CC |= 0x2;
	/* 0x20DD0A -> 0x22E68A(0): bit 9 cleared */
	CC &= ~0x200U;
	/* Not copied: hw_rtc_init(0) 0x29B6D0 (0x20DD10, analog bus register 8
	 * bit 0 cleared, RTC), the ADC battery sampling (reads only), the
	 * boot key combos and the key and RTC alarm checks. */
	/* 0x20DDD2..0x20DDDE: GPIO14 output, high */
	s1_hw_gpio_set_dir(14, 1);
	s1_hw_gpio_write(14, 1);
	/* hw_pa_enable(0) 0x20DE2A is a no-op at this point in the vendor
	 * flow (BOARD gpio pointer 0x8030D0 still 0), so nothing to copy. */
}

void power_init(void)
{
	log_printf("power: PLL 0x400004=%08lx", REG32(R_PLL));
	log_printf("power: 0x4000cc before=%08lx", CC);
	log_printf("power: 0x4000c8 before=%08lx", REG32(R_ANA_C8));
	pinmux_init();
	pmu_init_core();
	log_printf("power: pmu ldo33 select done, 0x4000cc=%08lx", CC);
	sys_regs_init();
	log_printf("power: sys regs init done, 0x4000c8=%08lx", REG32(R_ANA_C8));
	power_on_check_part();
	log_printf("power: power on check part done, 0x4000cc=%08lx", CC);
	log_printf("power: GPIO14 high, 0x401028=%08lx", REG32(R_GPIO_OUT));
}

/* ---- power off ----------------------------------------------------------- */

#define WDT_ENABLE  0x40000000U
#define WDT_KICK    0x80000000U
#define ANA_REG_CTL 0xDU

/* hw_wdt_stop 0x22EC0C, then hw_wdt_start(t) 0x22EBC2 (t <= 7): &= ~7,
 * = 0x40000000 | t, |= 0x80000000. */
static void wdt_restart(uint32_t t)
{
	REG32(R_WDT) = 0;
	REG32(R_WDT) &= ~7U;
	REG32(R_WDT) = WDT_ENABLE | t;
	REG32(R_WDT) |= WDT_KICK;
}

/* hw_soft_reset 0x20D7F8: kern_crit_enter (0x8001DA: 0x401000 = 0),
 * hw_wdt_stop, hw_wdt_start(0), spin; t = 0 resets at once (inferred,
 * 02-kernel). First 20 ms for the last log line (boot_print returns once
 * the last chunk is started). */
void power_soft_reset(void)
{
#if BT
	bt_stop("soft reset");	/* Bluetooth stage 2: the phone sees a disconnect */
#endif
#if CTRL_OWN
	own_stop("soft reset");	/* plan 20 M2 */
#endif
	log_flush();		/* the log ring (log.c): its last lines out first */
	delay_ms(20);
	crit_enter();
	REG32(R_IRQ_MASK) = 0;
	wdt_restart(0);
	for (;;)
		;
}

/* app_power_off 0x20D998, from 0x20D9C8 on (the black frame and command 5
 * were sent by screen_power_down; bt_dev_deinit 0x2016BC and the micro
 * task pause 0x26EFCC have nothing to stop here):
 *   0x20D9CC kern_crit_enter (thunk 0x26F02C -> 0x8011C8 -> 0x8001DA:
 *            0x401000 saved and written 0)
 *   0x20D9D2 hw_pmu_set_bit2(1) 0x29B6AC: analog reg 0xD |= 4
 *   0x20D9D8 0x802958(1) (stage 1, leaf): 0x4000CC &= ~0x400, |= 0x800,
 *            &= ~0x800
 *   0x20D9DE hw_pa_enable(0): amplifier pin low (audio_power_off; stage 1
 *            GPIO routines with 0x401000 = 0, as GPIO13 below)
 *   0x20D9E2 disp_screen_power_off 0x229E0C: GPIO13 low, 100 ms
 *   0x20D9E8 100 ms
 *   0x20D9EC hw_pmu_power_down 0x802938: hw_wdt_stop (thunk 0x801198 ->
 *            0x22EC0C), hw_wdt_start(1000) clamped to 7 (thunk 0x8011B0
 *            -> 0x22EBC2), 0x4000CC |= 1, spin
 * The stage 1 routine 0x802938 itself cannot be called: its two thunks
 * jump into the vendor PROG. The vendor's own fallback after it,
 * 2000 ms then hw_soft_reset (0x20D9F0..0x20D9F8), is dead code there
 * because 0x802938 spins; here the wait ends after 2 s with a log line
 * and the soft reset, so a power off that does not cut power shows up on
 * the log and the unit comes back (instead of hanging until watchdog
 * timeout 7, length unknown). */
void power_off_now(void)
{
	uint32_t ctl = 0, ok;
	uint64_t t0;

	crit_enter();
	REG32(R_IRQ_MASK) = 0;
	ok = ana_read(ANA_REG_CTL, &ctl) && ana_write(ANA_REG_CTL, ctl | 4);
	CC &= ~0x400U;
	CC |= 0x800;
	CC &= ~0x800U;
	audio_power_off();
	screen_supply_off();
	delay_ms(100);
	log_printf("power: analog reg 0xd %04lx |= 4 %s, 0x4000cc=%08lx, GPIO13 low; "
		   "watchdog start(7), 0x4000cc |= 1 now", ctl, ok ? "ok" : "FAILED", CC);
	log_flush();		/* the log ring (log.c): every line out before the cut */
	delay_ms(20);
	wdt_restart(7);
	CC |= 1;
	t0 = uptime_us();
	while (uptime_us() - t0 < 2000 * 1000ULL)
		;
	log_printf("power: still running 2 s after 0x4000cc |= 1 (0x4000cc=%08lx, "
		   "0x400048=%08lx, GPIO20 %lu, ONOFF %lu): power was not cut, soft reset",
		   CC, REG32(R_WDT), s1_hw_gpio_read(0x14), s1_hw_gpio_read(0x38));
	power_soft_reset();
}
