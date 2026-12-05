/*
 * pinmux.c: ports of the vendor PROG routines that stage 1 calls through
 * its helper thunks on the firmware's code path (see stage1.h), reduced to
 * the pins the firmware uses. Any other pin or id is reported on the log
 * and left alone instead of guessing.
 *
 *   PROG 0x23E6CC hw_pinmux_release(pin)      <- thunk 0x801150 (hw_gpio_set_dir)
 *   PROG 0x23E7D2 is_claimed(id)              <- thunk 0x801168 (hw_uart_open)
 *   PROG 0x23E788 hw_pinmux_claim(id)         <- thunk 0x801174 (hw_uart_open)
 *   PROG 0x22E4B8 hw_l2_free_buf(id)          <- thunk 0x801180 (hw_uart_open)
 *
 * Vendor model (03-hwdrv.md 3.5, disassembly 0x23E4F8..0x23E8AE): a table
 * of 87 rows at 0x2C4554 {u32 function mask, u8 register index, u8 shift,
 * u8 field mask, u8 value, u8 pin, 3 pad} selects a 3 bit field in one of
 * the registers {0x400070, 0x400074, 0x400078, 0x401058, 0x4000C8}
 * (pointer table 0x2C4540). BOARD "pinlist" (file offset 0x2D0, 28 u32)
 * gives per id the function masks to apply on claim.
 */
#include "platform.h"
#include "drivers.h"
#include "stage1.h"

struct vendor_pin_row {
	uint32_t mask;
	uint8_t reg;
	uint8_t shift;
	uint8_t fmask;
	uint8_t value;
	uint8_t pin;
	uint8_t pad[3];
};

/* Verbatim copies of rows of the vendor table 0x2C4554 (12 bytes each,
 * same layout; firmware/check.py compares them byte for byte with
 * analysis/files/04_PROG.bin). Vendor row index in the comment. Rows are in
 * vendor order, and for each mask the first row of that mask in the vendor
 * table is included, so "first row with this mask" (release) finds the
 * same row as the vendor code. */
const struct vendor_pin_row vendor_pin_rows[] __attribute__((used)) = {
	{ 0x00000010, 1,  6, 7, 1, 0x10, { 0, 0, 0 } },	/* 19: first 0x10 row */
	{ 0x00000010, 1,  6, 7, 5, 0x08, { 0, 0, 0 } },	/* 23: 0x10 on id 8 (UART2 claim) */
	{ 0x00002000, 1,  9, 7, 1, 0x10, { 0, 0, 0 } },	/* 24: first 0x2000 row (GPIO24 release, amplifier variant) */
	{ 0x00000040, 1, 12, 7, 1, 0x10, { 0, 0, 0 } },	/* 30: first 0x40 row (GPIO13 release) */
	{ 0x00000080, 1, 15, 7, 1, 0x0A, { 0, 0, 0 } },	/* 35: first 0x80 row (GPIO14 release) */
	{ 0x00000100, 1, 18, 7, 1, 0x09, { 0, 0, 0 } },	/* 40: first 0x100 row (GPIO15 release) */
	{ 0x00000200, 1, 21, 7, 1, 0x0A, { 0, 0, 0 } },	/* 45: first 0x200 row (GPIO17 release, amplifier) */
	{ 0x00001000, 1, 27, 7, 1, 0x0A, { 0, 0, 0 } },	/* 55: first 0x1000 row (GPIO20 release, charger detect) */
};
#define N_ROWS (sizeof(vendor_pin_rows) / sizeof(vendor_pin_rows[0]))

/* Register pointer table, copy of vendor 0x2C4540 (checked by check.py). */
const uint32_t vendor_pin_regs[5] __attribute__((used)) = {
	R_PINMUX0, R_PINMUX1, R_PINMUX2, R_PINMUX3, R_ANA_C8,
};

/* BOARD pinlist, copy of BOARD file offset 0x2D0 (checked by check.py). */
const uint32_t board_pinlist[28] __attribute__((used)) = {
	0, 0, 0, 0, 0, 0, 0x1, 0x4400, 0x10, 0x2150, 0x1A80, 0, 0, 0,
	0x1880, 0, 0, 0, 0x8, 0x2000, 0x8080, 0, 0, 0, 0, 0, 0x8000, 0,
};

/* Claimed function masks, vendor word 0x803AAC. */
static uint32_t claimed;

/* The vendor hw_pinmux_set_pinlist 0x23E6B2 (called first in app_hw_init
 * 0x20DED2) stores the pinlist and marks mask 0x1 (UART0) as claimed. */
void pinmux_init(void)
{
	claimed = 0x1;
}

static void pinmux_error(uint32_t code)
{
	log_printf("pinmux: error %08lx", code);
}

/* 0x23E80A hw_pinmux_logical_to_mask, full switch. */
static uint32_t logical_to_mask(uint32_t pin)
{
	switch (pin) {
	case 6: return 0x1;
	case 7: return 0x2;
	case 10: return 0x8;
	case 11: return 0x10;
	case 12: return 0x20;
	case 13: return 0x40;
	case 14: return 0x80;
	case 15: return 0x100;
	case 17: return 0x200;
	case 18: return 0x400;
	case 19: return 0x800;
	case 20: return 0x1000;
	case 22: return 0x800000;
	case 24: return 0x2000;
	case 27: return 0x4000;
	case 30: return 0x8000;
	default: return 0xFF;
	}
}

/* 0x23E620 hw_pinmux_validate_func: pin or mask to mask, 0xFF invalid,
 * 0xEE already claimed. Error code 0x19B as the vendor (0xFF + 0x9C). */
static uint32_t validate(uint32_t x)
{
	if (x == 0 || x > 0x8000) {
		pinmux_error(0x19B);
		return 0xFF;
	}
	if ((x & (x - 1)) != 0 && x - 6 < 25) {
		x = logical_to_mask(x);
		if (x == 0xFF)
			return 0xFF;
	}
	if (claimed & x)
		return 0xEE;
	return x;
}

static volatile uint32_t *row_reg(const struct vendor_pin_row *r)
{
	return (volatile uint32_t *)vendor_pin_regs[r->reg];
}

/* 0x23E6CC hw_pinmux_release(pin): writes 0 into the field of the first
 * table row with the pin's mask; for mask 0x2000 (GPIO24) the field and
 * bit 31 of the register (0x23E71A..0x23E726: 0x2000 << 18). The other
 * vendor special cases (masks 0x400, 0x4000, 8, 0x8000: a nonzero value
 * or the quad flash check) have no row here; pin 0x24 is kept because it
 * needs no row. */
void pinmux_release(uint32_t pin)
{
	uint32_t m, i;
	volatile uint32_t *reg;

	if (pin == 0x24) {
		REG32(R_ANA_C8) |= 1;
		return;
	}
	m = validate(pin);
	if (m == 0xFF || m == 0xEE)
		return;
	for (i = 0; i < N_ROWS; i++) {
		const struct vendor_pin_row *r = &vendor_pin_rows[i];

		if (r->mask != m)
			continue;
		if (m == 0x400 || m == 0x4000 || m == 8 || m == 0x8000)
			break;
		reg = row_reg(r);
		*reg = *reg & ~((uint32_t)r->fmask << r->shift |
				(m == 0x2000 ? 0x80000000U : 0U));
		return;
	}
	log_printf("pinmux: release not supported, pin %08lx", pin);
}

/* 0x23E4F8 hw_pinmux_select(id, mask). */
static int select_row(uint32_t id, uint32_t mask)
{
	uint32_t i;
	volatile uint32_t *reg;

	for (i = 0; i < N_ROWS; i++) {
		const struct vendor_pin_row *r = &vendor_pin_rows[i];

		if (r->mask != mask || r->pin != id)
			continue;
		if (mask == 0x2000)
			break;	/* bit 31 special case not ported */
		reg = row_reg(r);
		*reg = ((uint32_t)r->value << r->shift) |
		       (*reg & ~((uint32_t)r->fmask << r->shift));
		return 0;
	}
	log_printf("pinmux: select not supported, mask %08lx", mask);
	return -1;
}

/* 0x23E562 hw_pinmux_apply_pinlist(id). The quad flash refusal for masks
 * with bit 10 or 14 (error 0x163) is not ported: such ids are refused. */
static int apply_pinlist(uint32_t id)
{
	uint32_t m, bit;

	if (id >= 28 || id == 11) {
		pinmux_error(0x144);
		return -1;
	}
	m = board_pinlist[id];
	if ((claimed & m) || m == 0) {
		pinmux_error(0x151);
		return -1;
	}
	if (m & (0x400 | 0x4000)) {
		log_printf("pinmux: quad check not ported, id %08lx", id);
		return -1;
	}
	claimed |= m;
	for (bit = 0; bit < 32; bit++) {
		uint32_t b = 1U << bit;

		if (!(m & b))
			continue;
		if (select_row(id, b) < 0) {
			pinmux_error(0x170);
			claimed &= ~m;	/* vendor frees the bits not yet applied */
			return -1;
		}
		m &= ~b;
		if (!m)
			return 0;
	}
	return 0;
}

/* 0x23E788 hw_pinmux_claim(id). */
void pinmux_claim(uint32_t id)
{
	if (id > 27) {
		pinmux_error(0x265);
		return;
	}
	if (apply_pinlist(id) < 0)
		pinmux_error(0x26B);
}

/* 0x23E7D2: 1 if any function of pinlist[id] is claimed. */
uint32_t pinmux_is_claimed(uint32_t id)
{
	if (id > 27) {
		pinmux_error(0x297);
		return 0;
	}
	return (claimed & board_pinlist[id]) != 0;
}

/* 0x22E4B8 hw_l2_free_buf(id), exact port of 0x22E4B8..0x22E4F8. Only
 * reached when hw_uart_open cannot get its second L2 buffer. */
uint32_t l2_free_buf(uint32_t id)
{
	uint32_t slot = REG8(S1_L2_SLOT_TABLE + id);

	if (slot == 0x1F)
		return 0;
	REG32(R_L2_BUF_EN) &= ~(1U << slot);
	s1_hw_l2_assign(id, 0x1F);
	if (slot <= 5)
		REG32(S1_L2_OWNER_BITS) &= ~(0xFU << (slot * 4 + 6));
	else
		REG32(S1_L2_OWNER_BITS) &= ~(1U << slot);
	return 1;
}
