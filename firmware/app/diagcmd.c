/*
 * diagcmd.c: host command replies of Bluetooth stage 0 (README "Bluetooth
 * stage 0"), called from cmd_handle (commands.c) in main context:
 *
 *   @@TBX STATUS, before the "@@STATUS" line: the figures of diag.c, one
 *       "@@IRQ <line> count=<n> max=<us>us" per IRQ line that ran, then
 *       "@@DIAG svcstk=<used>/<size> irqstk=<used>/<size> canaries=ok|BROKEN
 *        critmax=<us>us critat=<hex> flashmax=<us>us irqoffmax=<us>us
 *        isrmax=<us>us isrline=<n> entrymax=<us>us"
 *       (maxima since boot; until plan 20 M8.4 also bt=, the boot check
 *       of the BBLib2 ranges)
 *   @@TBX BTDUMP
 *       read only: one "@@BTREG <name> <addr> <value>" per register as it
 *       is read (so a read that hangs the bus shows which one), value
 *       "abort" if the read took a data abort (probe_read32, as the vector
 *       page probe), "timeout" if the analog bus did not answer; then
 *       "@@BTDUMP regs=14 aborts=<n> gated=<n> radio=<off|on>" (until
 *       plan 20 M8.4 also image=, as bt= above). The registers of analysis/bt/05-radio-power.md
 *       2.4 and step R1: chip id, 0x400010 (BB clock bits 8, 9, BB reset
 *       bits 24, 25), 0x400068 (analog bus, bit 24), 0x4000C8 (RF clock
 *       reset bit 4, enable bit 9), 0x4000CC (LDO), analog reg 0xF (0x2000
 *       before BB init in stock), the IRQ mask and status (line 9), then
 *       the BB block, its native clock, RF regs 0x00, 0x10, 0x14 (TX
 *       config 0x4E37, 0xF0C2) and 0x3C (trim 0x7655). Reading the BB or
 *       RF block while its clock is gated hangs the bus until the watchdog
 *       resets the unit (notes 3.6.8, stage 1 plan F3), so those six print
 *       "gated" unless the radio is on (Bluetooth stage 1, ctrl/ctrl_hci.c).
 *       Nothing is written (the analog read is a bus frame, as every RTC
 *       read).
 *
 * Arguments of %lu are cast to unsigned long: the same source runs on the
 * host in the tbx.py simulation (test/host_cmd.c).
 */
#include "app.h"
#include "drivers.h"
#include "stage1.h"
#include "bt.h"

#define UL(x) ((unsigned long)(x))

void diag_cmd_status(void)
{
	struct diag d;
	uint32_t i;

	diag_get(&d);
	for (i = 0; i < 32; i++)
		if (d.irq_count[i] || d.isr_max_us[i])
			log_bare("@@IRQ %lu count=%lu max=%luus", UL(i), UL(d.irq_count[i]),
				 UL(d.isr_max_us[i]));
	log_bare("@@DIAG svcstk=%lu/%lu irqstk=%lu/%lu canaries=%s critmax=%luus critat=%08lx "
		 "flashmax=%luus irqoffmax=%luus isrmax=%luus isrline=%lu entrymax=%luus",
		 UL(d.svc_used), UL(d.svc_size), UL(d.irq_used), UL(d.irq_size),
		 d.canaries_ok ? "ok" : "BROKEN", UL(d.crit_max_us), UL(d.crit_at),
		 UL(d.flash_max_us), UL(d.irqoff_max_us), UL(d.isr_max_us[d.isr_max_line]),
		 UL(d.isr_max_line), UL(d.entry_max_us));
}

/* in reading order; ANA_REG_F stands for the analog register (not an
 * address: the analog die is read over its bus, anabus.c); from
 * BTREG_GATED on only while the radio is on */
#define ANA_REG_F 0xFU
#define BTREG_GATED 8U
static const struct {
	uint32_t addr;
	const char *name;
} btregs[] = {
	{ R_CHIP_ID, "chip_id" },
	{ R_CLK_GATE2, "clk_gate2" },
	{ R_ANA_BUS, "ana_bus" },
	{ R_ANA_C8, "ana_c8" },
	{ R_PMU_CC, "pmu_cc" },
	{ ANA_REG_F, "ana_reg_f" },
	{ R_IRQ_MASK, "irq_mask" },
	{ R_IRQ_STATUS, "irq_status" },
	{ R_BB_BASE, "bb_0000" },
	{ R_BB_CLOCK, "bb_clock" },
	{ R_RF_BASE, "rf_00" },
	{ R_RF_10, "rf_10" },
	{ R_RF_14, "rf_14" },
	{ R_RF_TRIM, "rf_3c" },
};

void diag_cmd_btdump(void)
{
	uint32_t i, v, ok, aborts = 0, gated = 0;
	char val[12];
#if BT
	uint32_t radio = bt_radio_on();
#else
	uint32_t radio = 0;
#endif

	/* a read that hangs the bus ends in a watchdog reset, which nothing
	 * flushes: every line goes out before the next read, so the log shows
	 * where it stopped (notes 3.6.8) */
	log_flush();
	for (i = 0; i < sizeof(btregs) / sizeof(btregs[0]); i++) {
		v = 0;
		if (i >= BTREG_GATED && !radio) {
			gated++;
			log_bare("@@BTREG %s %08lx gated", btregs[i].name, UL(btregs[i].addr));
			log_flush();
			continue;
		}
		if (btregs[i].addr == ANA_REG_F) {
			ok = ana_read(ANA_REG_F, &v);
		} else {
			ok = probe_read32(btregs[i].addr, &v);
			aborts += !ok;
		}
		if (ok)
			fmt_snprintf(val, sizeof(val), "%08lx", UL(v));
		else
			fmt_snprintf(val, sizeof(val), "%s",
				     btregs[i].addr == ANA_REG_F ? "timeout" : "abort");
		log_bare("@@BTREG %s %08lx %s", btregs[i].name, UL(btregs[i].addr), val);
		log_flush();
	}
	log_bare("@@BTDUMP regs=%lu aborts=%lu gated=%lu radio=%s", UL(i), UL(aborts),
		 UL(gated), radio ? "on" : "off");
}
