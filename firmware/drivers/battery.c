/*
 * battery.c: battery voltage, charger plug and charge status. Read only:
 * no charger or PMU setting is changed (the PMU charger runs on its own,
 * 03-hwdrv.md 4.8, inferred); the only writes are the vendor's set up of
 * the plug detect pin as an input.
 *
 *   VBAT: adc_vbat_read (vendor 0x28A414), four readings averaged without
 *     the largest and smallest (0x204114 / 0x204240), every 2 s like the
 *     stock "V:" log line, and the last four such values averaged again
 *   percent: linear from BOARD sys[5] = 3300 mV (empty) to 4150 mV (the
 *     vendor's full level in app_battery_level 0x2009D8; its 4200 mV
 *     variant is never selected, hw_gpio_func_get(1) returns 0)
 *   charger plug: GPIO20 (pin 0x14), 1 = plugged (app_power_off 0x20D99C,
 *     app_offline_charge 0x20D80A). Set up as app_power_on_check 0x20DD02
 *     does it (hw_pinmux_release(0x14), hw_gpio_set_dir(0x14, 0) = input,
 *     hw_gpio_pull(0x14, 0)), logged before and after.
 *   charge status: 0x401010 bit 28 (0x22E7CA); in offline charge the
 *     vendor turns its charge LEDs off when it reads 0 (charging finished
 *     or not charging, inferred)
 *   aux: adc_aux_read (vendor "vol:t" at boot, about 4.8 V in the stock
 *     logs; input not known, VBUS inferred), logged for evidence
 */
#include "platform.h"
#include "drivers.h"
#include "stage1.h"

#define GPIO_CHARGER    0x14
#define CHARGE_BIT      (1U << 28)

static struct bat_state st;
static uint32_t ring[4], ring_n, ring_i;

uint32_t bat_charger(void)
{
	return s1_hw_gpio_read(GPIO_CHARGER);
}

static void gpio20_log(const char *when)
{
	log_printf("battery: GPIO20 %s: mux 0x400074 [29:27] = %lu, dir %s, pull bit "
		   "%lu, level %lu", when, REG32(R_PINMUX1) >> 27 & 7,
		   REG32(R_GPIO_DIR) >> GPIO_CHARGER & 1 ? "in" : "out",
		   REG32(R_GPIO_PULL) >> GPIO_CHARGER & 1,
		   REG32(R_GPIO_IN) >> GPIO_CHARGER & 1);
}

void bat_init(void)
{
	uint32_t v[10], raw[10], i;

	gpio20_log("as found");
	pinmux_release(GPIO_CHARGER);
	s1_hw_gpio_set_dir(GPIO_CHARGER, 0);
	s1_hw_gpio_pull(GPIO_CHARGER, 0);
	gpio20_log("after the vendor input set up");
	log_printf("battery: charge status 0x401010=%08lx bit 28 = %lu",
		   REG32(R_GPIO_IN2), REG32(R_GPIO_IN2) >> 28 & 1);
	/* as the vendor boot: ten aux readings ("vol:t"), six VBAT ("cv") */
	for (i = 0; i < 10; i++)
		v[i] = adc_aux_read(&raw[i]);
	log_printf("battery: aux (vendor vol:t) mV %lu %lu %lu %lu %lu %lu %lu %lu %lu %lu",
		   v[0], v[1], v[2], v[3], v[4], v[5], v[6], v[7], v[8], v[9]);
	log_printf("battery: aux raw %lu %lu %lu %lu %lu %lu %lu %lu %lu %lu", raw[0],
		   raw[1], raw[2], raw[3], raw[4], raw[5], raw[6], raw[7], raw[8], raw[9]);
	for (i = 0; i < 6; i++)
		v[i] = adc_vbat_read(&raw[i]);
	log_printf("battery: VBAT mV %lu %lu %lu %lu %lu %lu, raw %lu %lu %lu %lu %lu %lu "
		   "(0x4000c0 bit 2 = %lu: scale %lu), adc timeouts %lu", v[0], v[1], v[2],
		   v[3], v[4], v[5], raw[0], raw[1], raw[2], raw[3], raw[4], raw[5],
		   REG32(R_ANA_C0) >> 2 & 1, REG32(R_ANA_C0) & 4 ? 5200UL : 6000UL,
		   adc_timeouts());
	bat_sample();
}

void bat_sample(void)
{
	uint32_t v[4], i, sum = 0, aux;

	for (i = 0; i < 4; i++)
		v[i] = adc_vbat_read(&st.raw);
	ring[ring_i] = filt4(v);
	ring_i = (ring_i + 1) & 3;
	if (ring_n < 4)
		ring_n++;
	for (i = 0; i < ring_n; i++)
		sum += ring[i];
	st.mv = sum / ring_n;
	st.pct = bat_percent(st.mv, board_sys[BOARD_SYS_EMPTY], BAT_FULL_MV);
	st.level9 = bat_level9(st.mv, board_sys[BOARD_SYS_EMPTY], BAT_FULL_MV);
	st.charger = bat_charger();
	st.charging = REG32(R_GPIO_IN2) & CHARGE_BIT ? 1 : 0;
	st.aux_mv = adc_aux_read(&aux);
	st.samples++;
}

void bat_get(struct bat_state *s)
{
	*s = st;
}
