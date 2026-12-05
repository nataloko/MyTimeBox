/* drivers.h: board drivers (power, pin mux, screen from hello; ADC, keys,
 * battery and charger, analog bus, RTC, power off from block 4). */
#ifndef DRIVERS_H
#define DRIVERS_H

#include <stdint.h>

struct caltime;

/* pinmux.c: ports of the vendor pin mux routines that stage 1 calls */
void pinmux_init(void);
void pinmux_release(uint32_t pin);
void pinmux_claim(uint32_t id);
uint32_t pinmux_is_claimed(uint32_t id);
uint32_t l2_free_buf(uint32_t id);

/* power.c: vendor PMU / system register sequence, GPIO14; power off */
void power_init(void);
/* Vendor app_power_off 0x20D998 from the critical section on (the display
 * got its black frame and command 5 already, screen_power_down): 0x401000
 * = 0, analog reg 0xD bit 2, 0x4000CC bits 10/11, GPIO13 low, 100 ms,
 * watchdog start(7), 0x4000CC |= 1. Never returns: if the unit still runs
 * 2 s later it logs that and resets (vendor hw_soft_reset). */
void power_off_now(void) __attribute__((noreturn));
/* Vendor hw_soft_reset 0x20D7F8 (watchdog start(0)), after the log line. */
void power_soft_reset(void) __attribute__((noreturn));

/* screen.c: GD32 link and Divoom frame encoder. Packets are queued and sent
 * in slices of at most SCREEN_CHUNK bytes from a software timer, so a send
 * never blocks the main loop for the packet's wire time (Bluetooth stage
 * 3); screen_set_sliced(0) restores the blocking send (measurements). */
#define SCREEN_CHUNK    128U	/* bytes per UART2 write: one L2 buffer, 5.6 ms of wire */
#define SCREEN_PKT_MAX  1136U	/* longest packet: AA, len, type, 0x44C bytes, BB, 31 zeros */
void screen_power_on(void);
void screen_wait_ready(void);
void screen_cmd(uint32_t type, uint32_t value);
uint32_t screen_send_frame(const uint8_t *pix, const uint8_t (*pal)[3],
			   uint32_t ncol);
uint32_t screen_send_raw(const uint8_t *frame, uint32_t len);	/* type 0 packet */
uint32_t screen_frames(void);
uint32_t screen_tx_room(void);	/* bytes a packet may have and still queue without a wait */
uint32_t screen_tx_busy(void);	/* bytes queued and not yet written */
void screen_flush(void);	/* send everything queued now, then the idle gap (blocks) */
void screen_set_sliced(uint32_t on);
uint32_t screen_sliced(void);

struct screen_tx_stats {
	uint32_t packets, writes;	/* packets queued, UART2 write calls */
	uint32_t waits;			/* sends that blocked because the queue was full */
	uint32_t timer_fails;		/* no software timer: sent blocking instead */
	uint32_t max_queued;		/* most bytes queued */
};

void screen_tx_get(struct screen_tx_stats *st);
/* Display off before power off, as the vendor (app_power_off 0x20D9B0..,
 * app_offline_charge 0x20D80A): black frame, wait_ms, GD32 command 5
 * (the GD32 stops listening until it is reset), 50 ms. Only the power off
 * and offline charge paths call it; afterwards only a reset brings the
 * display back. */
void screen_power_down(uint32_t wait_ms);
/* disp_screen_power_off 0x229E0C: GPIO13 low (matrix board supply), 100 ms. */
void screen_supply_off(void);
/* GPIO15 low as after a reset, before screen_power_on brings the display
 * back for an alarm on the charge-off page (plan 12) */
void screen_gpio15_low(void);

/* ---- hwlogic.c: pure logic, host tested ------------------------------------ */

#define ANA_DATA_MASK   0x3FFFU
uint32_t ana_crc4(uint32_t v, uint32_t nbits);		/* vendor 0x28A7A0 */
uint32_t ana_write_frame(uint32_t reg, uint32_t data);	/* bits 21..0 */
void rtc_regs_to_cal(const uint32_t r[3], struct caltime *t);
void rtc_cal_to_regs(const struct caltime *t, uint32_t r[3]);

#define KEY_NONE        0xFFU
#define KEY_LADDER_MAX  8U
#define KEY_DEBOUNCE    2U		/* equal scans before a change is taken */
#define KEY_LONG_MS     2000U
#define KEY_REPEAT_MS   250U
#define KEY_PAIR_MS     6000U		/* the clock key held this long: pairing mode (plan 12 D6) */

enum key_ev_type { KEY_PRESS = 1, KEY_LONG, KEY_REPEAT, KEY_RELEASE };

struct key_board {
	uint8_t adc_pin;
	uint8_t n;			/* ladder keys */
	uint16_t lo_mv, hi_mv;		/* valid ladder range */
	struct {
		uint16_t min_mv, max_mv;
		uint8_t code;
	} k[KEY_LADDER_MAX];
	uint8_t gpio_n;			/* 0 or 1 */
	uint8_t gpio_pin, gpio_level, gpio_code;
};

struct key_track {
	uint8_t cur;			/* accepted key, KEY_NONE when up */
	uint8_t cand;			/* last reading */
	uint8_t count;			/* scans the reading has been the same */
	uint8_t long_sent;
	uint8_t wait_release;		/* ignore a key held at the start */
	uint32_t down_ms;
	uint32_t next_ms;		/* next repeat */
};

struct key_ev {
	uint8_t type;			/* enum key_ev_type */
	uint8_t code;
	uint32_t held_ms;
};

int key_board_parse(const uint8_t *sec, uint32_t len, struct key_board *kb);
uint32_t key_classify(const struct key_board *kb, uint32_t mv);
void key_track_init(struct key_track *t);
uint32_t key_track_step(struct key_track *t, uint32_t code, uint32_t now_ms,
			struct key_ev *out);
/* What a key event does (app/clock.c on_key executes it; Bluetooth stage
 * 5, plan 3.4). The BOARD key codes of the clock app: */
#define KEY_CODE_STATUS 0U		/* clock key: status page; held 2 s: alarm menu, 6 s: pairing */
#define KEY_CODE_DOWN   1U		/* minus: brightness or volume down */
#define KEY_CODE_UP     3U		/* plus: brightness or volume up */
#define KEY_CODE_ANIM   4U		/* sun: animation; next track (held: previous) while AVRCP is up */
#define KEY_CODE_MODE   5U		/* display mode: no button on this unit (notes block 4) */
#define KEY_CODE_POWER  6U		/* ONOFF: held 2 s powers off */

enum key_act {
	KA_NONE, KA_RESET, KA_POWER_OFF, KA_STATUS, KA_PAIR,
	KA_BRIGHT_UP, KA_BRIGHT_DOWN, KA_MODE_NEXT, KA_MODE_PREV,
	KA_ANIM_NEXT, KA_ANIM_PREV, KA_HOUR12, KA_COLOUR,
	KA_VOL_UP, KA_VOL_DOWN, KA_PLAY, KA_PAUSE, KA_NEXT, KA_PREV,
	/* plan 12 (app/alarm.c): the alarm menu and a ringing alarm */
	KA_MENU, KA_MENU_MINUS, KA_MENU_PLUS, KA_MENU_OK, KA_MENU_BACK, KA_SNOOZE,
	KA_ALARM_STOP,
};

struct key_ctx {
	uint8_t avrcp;			/* the phone is connected for audio (AVRCP up, D3) */
	uint8_t playing;		/* the phone reported "playing" (AVRCP play status) */
	uint8_t off;			/* the charge-off page: only the power key counts */
	uint8_t menu;			/* the alarm menu is open (plan 12) */
	uint8_t ring;			/* an alarm rings (it comes before off and menu) */
	uint8_t held_ring;		/* this key went down while an alarm rang: the rest of
					 * the press does nothing but the power off */
	uint8_t pair_sent;		/* this press of the clock key started pairing already */
	uint8_t pause;			/* an alarm pauses: the first press of any key but the
					 * clock key ends it (as the stock) */
};

/* type: enum key_ev_type; held_ms: of a RELEASE (short below KEY_LONG_MS) */
uint32_t key_action(uint32_t code, uint32_t type, uint32_t held_ms, const struct key_ctx *c);
/* The volume key step: 25 steps of 4 (2 dB each, as one phone step); the
 * next multiple of 4 strictly above (up) or below the volume, 0..100 */
uint32_t vol_key_step(uint32_t vol, uint32_t up);
/* The phone's volume to after a fine volume vol (between two key steps, set by
 * the app): the key step next to vol in the direction of the change, as a key
 * press would give, unless the change goes more than VOL_SNAP_MAX past that
 * step (a drag of the phone's slider); to itself when vol is on a key step.
 * Android rounds a fine volume to its own step and then moves one step on, so
 * without this the phone's key skips the nearest key step half the time.
 * VOL_SNAP_MAX (4 dB) covers one key press of any phone with 13 or more steps */
#define VOL_KEY_STEP 4U
#define VOL_SNAP_MAX 8U
uint32_t vol_phone_step(uint32_t vol, uint32_t to);

uint32_t filt6(const uint32_t v[6]);
uint32_t filt4(const uint32_t v[4]);
uint32_t bat_percent(uint32_t mv, uint32_t empty_mv, uint32_t full_mv);
uint32_t bat_level9(uint32_t mv, uint32_t empty_mv, uint32_t full_mv);

/* ---- board.c: copies of vendor data (checked by check.py) --------------------- */

#define BOARD_KEY_LEN   0x7C
extern const uint8_t board_key[BOARD_KEY_LEN];	/* BOARD file +0xD0 */
extern const uint16_t board_sys[9];		/* BOARD file +0xB4 */
extern const uint32_t adc_ref_mv[8];		/* PROG 0x2BCA70 */
#define BOARD_GPIO_LEN 10
extern const uint8_t board_gpio[BOARD_GPIO_LEN];	/* BOARD file +0xC6; [3] = amplifier pin */
#define BOARD_SYS_ONOFF_MS   1		/* 500: power key hold at power on */
#define BOARD_SYS_OFF_MS     2		/* 2000: power key hold for power off */
#define BOARD_SYS_MIN_START  4		/* 3350 mV: lowest VBAT to start */
#define BOARD_SYS_EMPTY      5		/* 3300 mV: battery level 0 */
#define BAT_FULL_MV          4150U	/* vendor 0x2009F2: 0x1036 */

/* BOARD directory (Bluetooth stage 1): cfg_board_map_init 0x22F468 counts
 * 0x48 / 0xC = 6 entries of a name (8 bytes) and a u32 offset linked at
 * 0x380000; cfg_board_find_section 0x22F4BC compares the name up to its
 * NUL or 8 characters and returns offset - 0x380000 + the file start. The
 * bt record (bt_bb_start_with_trim 0x203F14) holds the RF trim at +0x60
 * and the role byte at +0x61. */
#define BOARD_DIR_BYTES      0x48U
#define BOARD_DIR_ENTRY      12U
#define BOARD_RELOC          0x380000U
#define BOARD_BT_TRIM        0x60U
#define BOARD_BT_ROLE        0x61U
/* Offset of section name in the BOARD file from its directory (the first
 * BOARD_DIR_BYTES of the file); 0 ok, -1 not found. BT=1 and CTRL=own
 * builds only. */
int board_find_section(const uint8_t *dir, const char *name, uint32_t *off);

/* ---- adc.c: SAR ADC, vendor read sequences ------------------------------------ */

uint32_t adc_ain_read(uint32_t *raw);	/* key ladder pin 0x36, mV (0x28A58C) */
uint32_t adc_vbat_read(uint32_t *raw);	/* VBAT, channel [19:10], mV (0x28A414) */
uint32_t adc_aux_read(uint32_t *raw);	/* channel [29:20], mV (0x28A4E0) */
uint32_t adc_timeouts(void);

/* ---- mic.c: microphone, polled one shot capture (plan 20 M8.0) ---------------- */

#define MIC_BLOCK 0x200U		/* bytes a block: 256 samples, 8000 Hz mono 16 bit */
enum {
	MIC_EBUSY = -1,			/* the player has the DAC */
	MIC_EARGS = -2,			/* gain above 10 */
	MIC_EOPEN = -3,			/* already open */
	MIC_ECLOSED = -4,		/* not open, or no block running */
	MIC_EL2 = -5,			/* no large L2 buffer for DMA id 0 */
	MIC_ERATE = -6,			/* no divider for 8000 Hz at this asic clock */
	MIC_ELATCH = -7,		/* 0x400024 bit 17 never cleared */
	MIC_EBUF = -8,			/* buffer not word aligned or outside the DMA window */
	MIC_EDMA = -9,			/* a receive still runs */
	MIC_ETIME = -10,		/* a block did not end within 0.5 s */
	MIC_EAUDIO = -11,		/* the player left idle during the capture */
};
struct mic_div {
	uint32_t osr, num, den, set_sr;
};
/* asic / (rate x osr) as the stock's hw_adc_calc_divider; 1 ok (pure) */
uint32_t mic_divider(uint32_t asic, uint32_t rate, struct mic_div *d);
int mic_open(uint32_t gain);		/* gain 0..10; 0 ok, else MIC_E* */
int mic_start_block(void *buf);		/* MIC_BLOCK bytes, not waiting; 0 ok, else MIC_E* */
int mic_block_done(void);		/* 1 done, 0 running, else MIC_E* (then close) */
void mic_close(void);
const char *mic_strerror(int e);	/* "busy", "timeout", ... */

/* ---- keys.c: key ladder and ONOFF --------------------------------------------- */

#define EV_KEY_TYPE_SHIFT 8
struct keys_state {
	uint32_t mv, raw;		/* last ladder reading (filtered) */
	uint32_t code;			/* its class, KEY_NONE if none */
	uint32_t onoff;			/* ONOFF level, 1 = pressed */
	uint32_t events;
	uint32_t learn_ms_left;
};

/* Parse the BOARD key section and log it; first readings. */
void keys_init(void);
/* Scan every 20 ms from now; key events go to the event queue as
 * ev_type: aux = code | type << 8, arg = mV << 16 | held ms (capped). */
void keys_start(uint16_t ev_type);
void keys_learn(uint32_t seconds);	/* key learning log for that long */
void keys_get(struct keys_state *s);
/* Before keys_init: the ladder key held now, read twice 20 ms apart as
 * the scan would (KEY_NONE if none or the two differ); *mv the second
 * reading. Used at boot for the clock step's skip key (app/main.c). */
#define KEY_CODE_PLAY   2U		/* the play button (notes 3.6, block 4: 9 mV) */
uint32_t keys_held_now(uint32_t *mv);

/* ---- battery.c: VBAT, charger plug (GPIO20), charge status --------------------- */

struct bat_state {
	uint32_t mv;			/* averaged VBAT */
	uint32_t raw;			/* last raw reading */
	uint32_t pct, level9;
	uint32_t charger;		/* GPIO20, 1 = plugged (vendor 0x20D99C) */
	uint32_t charging;		/* 0x401010 bit 28 (vendor 0x22E7CA) */
	uint32_t aux_mv;		/* channel 2 (vendor "vol:" at boot) */
	uint32_t samples;
};

void bat_init(void);			/* log, GPIO20 input as the vendor, boot readings */
void bat_sample(void);			/* one averaged sample (every 2 s) */
void bat_get(struct bat_state *s);
uint32_t bat_charger(void);		/* GPIO20 now */

/* ---- anabus.c: serial bus to the analog die ----------------------------------- */

struct ana_stats {
	uint32_t reads, writes;
	uint32_t timeouts;		/* bus not idle within the wait limit */
	uint32_t write_errors;		/* reg 0xD bit 13 after a write */
	uint32_t max_wait_us;		/* longest wait for the bus to go idle */
};

/* How long a bus access waits for the bus to go idle (default 10 ms). The
 * vendor waits forever; the RTC routines raise the limit (rtc.c) because
 * giving up and clearing the request bit in the middle of an RTC sync left
 * the bus busy for good on the unit (notes 3.6.8). Feeds the watchdog
 * while it waits longer than the default. 0 restores the default. Returns
 * the previous limit (0 = the default). */
uint32_t ana_set_wait_limit(uint32_t us);

void ana_enable(void);			/* vendor hw_rtc_init 0x29B6DE: bits 25, 24 */
uint32_t ana_read(uint32_t reg, uint32_t *val);		/* 1 ok, 0 timeout */
uint32_t ana_write(uint32_t reg, uint32_t data);	/* 1 ok */
void ana_get_stats(struct ana_stats *s);

/* ---- rtc.c: RTC registers on the analog die ----------------------------------- */

#define RTC_REG_LATCH_CTL 0xDU

/* Boot: raw dump (reads only), bus enable, dump, vendor hw_rtc_init(0),
 * time read. Logs everything. */
void rtc_boot(void);
/* Vendor hw_rtc_get_time: reg 0xD |= 0x10, regs 0, 1, 2. Returns 1 if the
 * bus worked; raw[3] gets the registers, t the fields (check cal_valid). */
uint32_t rtc_read(struct caltime *t, uint32_t raw[3]);
/* Vendor 0x22E8CE: regs 0, 1, 2, then reg 0xD |= 8 and wait for bit 3 to
 * clear. Returns 1 if the bus worked and bit 3 cleared. */
uint32_t rtc_write(const struct caltime *t);
void rtc_dump(const char *what);	/* log registers 0..15 */

#endif
