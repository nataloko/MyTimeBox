/*
 * board.c: vendor data the block 4 drivers use, copied byte for byte
 * (firmware/check.py compares each with analysis/files/05_BOARD.bin or
 * 04_PROG.bin). The vendor reads them at run time from the BOARD file in
 * flash (03-hwdrv.md 4.6, 4.7; 07-storage-app.md 9.4); the firmware keeps
 * its own copies so it does not depend on that file's mapping.
 */
#include "drivers.h"

/* BOARD "key" section, file offset 0xD0..0x14B (the "led" section starts
 * at 0x14C): pin 0x36, 6 ladder keys, valid 0..1090 mV, windows
 * {468..538 code 0, 205..275 code 1, 0..70 code 2, 727..797 code 3,
 * 1020..1090 code 4, 135..205 code 5}; one GPIO key {pin 0x38, level 1,
 * code 6}; boot combos at +0x43; event map at +0x4C {code, short, long,
 * double}: 0 69 69 FF, 1 0C 5F FF, 2 15 15 15, 3 16 60 FF, 4 67 FF FF,
 * 6 47 47 47, 5 66 66 FF (the stock log prints these events: [KEY:47,n]
 * is the power key, [KEY:60,n] the long press of ladder key 3; keys.c
 * map_entry). */
const uint8_t board_key[BOARD_KEY_LEN] __attribute__((used)) = {
	0x36, 0x06, 0x00, 0x00, 0x42, 0x04, 0xD4, 0x01, 0x1A, 0x02, 0x00, 0x00,
	0xCD, 0x00, 0x13, 0x01, 0x01, 0x00, 0x00, 0x00, 0x46, 0x00, 0x02, 0x00,
	0xD7, 0x02, 0x1D, 0x03, 0x03, 0x00, 0xFC, 0x03, 0x42, 0x04, 0x04, 0x00,
	0x87, 0x00, 0xCD, 0x00, 0x05, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
	0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x01, 0x38, 0x01, 0x06, 0x00, 0x00,
	0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x01, 0x00, 0x05, 0x01, 0x02,
	0x05, 0x01, 0x01, 0x05, 0x00, 0x69, 0x69, 0xFF, 0x01, 0x0C, 0x5F, 0xFF,
	0x02, 0x15, 0x15, 0x15, 0x03, 0x16, 0x60, 0xFF, 0x04, 0x67, 0xFF, 0xFF,
	0x06, 0x47, 0x47, 0x47, 0x05, 0x66, 0x66, 0xFF, 0x00, 0x00, 0x00, 0x00,
	0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
	0x00, 0x00, 0x00, 0x00,
};

/* BOARD "sys" section, file offset 0xB4, u16: [1] 500 ms power key hold at
 * power on (app_power_on_check 0x20DD02), [2] 2000 ms power off hold
 * (event [2] - 1000 ms after the long press event, app_power_key_event
 * 0x203914), [4] 3350 mV lowest VBAT to start (app_battery_start_check
 * 0x20DF58), [5] 3300 mV battery level 0 (app_battery_level 0x2009D8);
 * [3], [6], [7], [8] not used by any function read so far. */
const uint16_t board_sys[9] __attribute__((used)) = {
	0, 500, 2000, 2000, 3350, 3300, 3450, 4150, 0x400,
};

/* BOARD "gpio" record, file offset 0xC6..0xCF (05-audio.md 4.3): byte
 * [2] the pin of logical function 0x10 (0xFF: none, so the vendor drives
 * the amplifier, aud_pcm_api_start 0x20E06A), byte [3] = 0x11 the
 * amplifier enable pin of hw_pa_enable 0x204074 (0x2040AA: ldrb r0,
 * [r0, #3]). */
const uint8_t board_gpio[BOARD_GPIO_LEN] __attribute__((used)) = {
	0xFF, 0x24, 0xFF, 0x11, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF,
};

/* LDO33 output in mV per 0x4000CC [8:6] value, the reference of the key
 * ladder reading (hw_adc_read_ain_mv 0x28A58C copies it from 0x2BCA70). */
const uint32_t adc_ref_mv[8] __attribute__((used)) = {
	2700, 2800, 2900, 3000, 3100, 3200, 3300, 3500,
};

#if BT || CTRL_OWN
/* cfg_board_find_section 0x22F4BC: entry by entry, characters compared
 * while equal; a match ends at the name's NUL or after 8 characters. */
int board_find_section(const uint8_t *dir, const char *name, uint32_t *off)
{
	const uint8_t *e;
	uint32_t i, k, o;

	for (i = 0; i < BOARD_DIR_BYTES / BOARD_DIR_ENTRY; i++) {
		e = dir + i * BOARD_DIR_ENTRY;
		for (k = 0; k < 8 && e[k] == (uint8_t)name[k]; k++) {
			if (!name[k] || k == 7) {
				o = (uint32_t)e[8] | (uint32_t)e[9] << 8 | (uint32_t)e[10] << 16 |
				    (uint32_t)e[11] << 24;
				if (o < BOARD_RELOC)
					return -1;
				*off = o - BOARD_RELOC;
				return 0;
			}
		}
	}
	return -1;
}
#endif
