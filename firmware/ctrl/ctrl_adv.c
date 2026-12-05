/*
 * ctrl_adv.c: the advertiser of our own controller (plan 20 M2).
 *
 * The packet is ADV_NONCONN_IND of the Bluetooth Core Specification (Vol 6,
 * Part B, 2.3.1.3): AdvA, our random static address (Vol 6, Part B, 1.3.2.1:
 * the two most significant bits 11, the random part neither all zeros nor
 * all ones), made new at every OWN START; AdvData the Flags AD (0x06: LE
 * General Discoverable, BR/EDR not supported) and the Complete Local Name
 * "TimeBox-Own". The hardware builds the PDU from the header registers
 * 0x4F0A00..0x4F0A02, AdvA at 0x4F1018 and the data at 0x4F1050, all set
 * once here (recipe 1d, D1..D12 = step M24); per event nothing is written
 * but the ring entries (E7).
 *
 * The type value at 0x4F0A01 is 3 as the vendor writes it for a non
 * connectable advertiser (recipe section 6), or 2 (the Core spec PDU type)
 * when OWN ADV asks for it (recipe risk 8).
 *
 * Plan 20 M4.2 (ctrl_hci.c): the host sets AdvA (its public address or
 * its random one), the advertising data and the scan response data
 * (ctrl_adv_set); the setup then writes those instead of the M2 ones: the
 * data words, TxAdd 0x40 only for a random AdvA, the scan response data at
 * 0x4F1070 with its length plus 6 at 0x4F0A02 (m0-ebram.md 5, m0-timing.md
 * 1.4; that the hardware answers a SCAN_REQ with it is inferred).
 */
#include "platform.h"
#include "ctrl.h"

#if CTRL_OWN
#include "ctrl_reg.h"
#include "bt_addr.h"

const uint8_t ctrl_adv_data[CTRL_ADV_DATA_LEN] = {
	0x02, 0x01, 0x06,					/* Flags */
	0x0C, 0x09, 'T', 'i', 'm', 'e', 'B', 'o', 'x', '-', 'O', 'w', 'n',	/* name */
};

static uint8_t adva[6];			/* least significant byte first */
static struct {				/* set by the HCI layer (M4.2); host 0: M2's */
	uint8_t host, pub;		/* set; AdvA is a public address */
	uint8_t adv_n, scan_n;
	uint8_t adv[31], scan[31];
} hs;

/* the unit's own addresses (bt_addr.h): never used as AdvA */
static const uint8_t own_bd[6] = { BT_BD_ADDR_LSB_FIRST };
static const uint8_t own_le[6] = { BT_LE_ADDR_LSB_FIRST };

void ctrl_adv_new_addr(uint32_t seed)
{
	uint32_t s = seed ? seed : 0x6D2B79F5U, i, ones, zeros;

	for (;;) {
		for (i = 0; i < 6; i++)
			adva[i] = (uint8_t)(ctrl_rand(&s) >> 24);
		adva[5] |= 0xC0;	/* static device address */
		for (i = ones = zeros = 0; i < 5; i++) {
			ones += adva[i] == 0xFF;
			zeros += adva[i] == 0x00;
		}
		if ((ones == 5 && (adva[5] & 0x3F) == 0x3F) || (zeros == 5 && !(adva[5] & 0x3F)))
			continue;
		if (!memcmp(adva, own_bd, sizeof(adva)) || !memcmp(adva, own_le, sizeof(adva)))
			continue;
		return;
	}
}

const uint8_t *ctrl_adv_addr(void)
{
	return adva;
}

void ctrl_adv_set(const uint8_t addr[6], uint32_t is_public, const uint8_t *adv, uint32_t adv_n,
		  const uint8_t *scan, uint32_t scan_n)
{
	memcpy(adva, addr, sizeof(adva));
	hs.host = 1;
	hs.pub = (uint8_t)(is_public != 0);
	hs.adv_n = (uint8_t)(adv_n < sizeof(hs.adv) ? adv_n : sizeof(hs.adv));
	hs.scan_n = (uint8_t)(scan_n < sizeof(hs.scan) ? scan_n : sizeof(hs.scan));
	memset(hs.adv, 0, sizeof(hs.adv));
	memset(hs.scan, 0, sizeof(hs.scan));
	memcpy(hs.adv, adv, hs.adv_n);
	memcpy(hs.scan, scan, hs.scan_n);
}

void ctrl_adv_reset(void)
{
	memset(&hs, 0, sizeof(hs));
}

/* n bytes of d as words, least significant byte first, zero padded */
static void put_words(uint32_t a, const uint8_t *d, uint32_t n)
{
	uint32_t i, k, w;

	for (i = 0; i < n; i += 4) {
		for (k = w = 0; k < 4; k++)
			w |= (uint32_t)(i + k < n ? d[i + k] : 0) << (8U * k);
		WR32(a + i, w);
	}
}

uint32_t ctrl_slot_setup(void)
{
	const uint32_t k = CTRL_SLOT;
	uint32_t a;

	/* D1: the slot's crypto context, 10 words */
	if (!CTRL_SKIPPED(SK_D1))
		for (a = EB_CRYPTO + 0x28U * k; a < EB_CRYPTO + 0x28U * (k + 1U); a += 4)
			WR32(a, 0);
	/* D2: both TX buffers free, nothing queued */
	if (!CTRL_SKIPPED(SK_D2)) {
		WR16(0x004F0200U + 8U * k, 1);
		WR16(0x004F0202U + 8U * k, 1);
		WR16(EB_TXDESC + 0x10U * k + 6U, 0);
		WR16(EB_TXDESC + 0x10U * k + 0xEU, 0);
	}
	/* D3: both RX buffers armed, status cleared */
	if (!CTRL_SKIPPED(SK_D3)) {
		WR16(0x004F0400U + 4U * k, 1);
		WR16(0x004F0402U + 4U * k, 1);
		WR16(EB_RXDESC + 0xCU * k + 4U, 0);
		WR16(EB_RXDESC + 0xCU * k + 6U, 0);
	}
	/* D4: data slot k active */
	WR16(BB_LINK_MASK, RD16(BB_LINK_MASK) | 1U << k);
	/* D5: the slot's command (W2 spacing) */
	return CTRL_SKIPPED(SK_D5) || ctrl_cmd_write(0x7000U + 0x100U * k);
}

uint32_t ctrl_adv_setup(uint32_t type)
{
	uint32_t i;

	/* data slot 1 set up again would cut a classic link's buffers (M5.1:
	 * CLASSIC has done D1..D5 already) */
	if (!ctrl_cl_slot_busy() && !ctrl_slot_setup())
		return 0;
	/* D6: LE link 0 (air slot 3) with bit 6; event done bits cleared */
	WR16(BB_LE_SELECT, 0x0040);
	(void)RD8(BB_LE_DONE);
	WR8(BB_LE_DONE, 0);
	/* D7: the data, four words, least significant byte first (M4.2: the
	 * host's, and its scan response data) */
	if (hs.host) {
		put_words(EB_ADV_DATA, hs.adv, hs.adv_n);
		put_words(EB_SCAN_DATA, hs.scan, hs.scan_n);
	} else {
		for (i = 0; i < CTRL_ADV_DATA_LEN; i += 4)
			WR32(EB_ADV_DATA + i, (uint32_t)ctrl_adv_data[i] | (uint32_t)ctrl_adv_data[i + 1] << 8 |
			     (uint32_t)ctrl_adv_data[i + 2] << 16 | (uint32_t)ctrl_adv_data[i + 3] << 24);
	}
	/* D8: type, length 6 + data with TxAdd 0x40 (random AdvA), AdvA, scan
	 * response length field 6 (plus the host's scan response data); the
	 * type read and written again as the vendor does (with our value, not
	 * the one read: risk 5) */
	WR8(BB_LE_TYPE, type);
	WR8(BB_LE_HDR0, (hs.host && hs.pub ? 0U : 0x40U) |
	    (6U + (hs.host ? hs.adv_n : CTRL_ADV_DATA_LEN)));
	WR32(EB_ADVA, (uint32_t)adva[0] | (uint32_t)adva[1] << 8 | (uint32_t)adva[2] << 16 |
	     (uint32_t)adva[3] << 24);
	WR8(EB_ADVA + 4U, adva[4]);
	WR8(EB_ADVA + 5U, adva[5]);
	WR8(BB_LE_SCANLEN, 6U + (hs.host ? hs.scan_n : 0U));
	(void)RD8(BB_LE_TYPE);
	WR8(BB_LE_TYPE, type);
	/* D9..D12 */
	if (!CTRL_SKIPPED(SK_D9))
		WR16(BB_LE_ADDRTYPE, 0);
	if (!CTRL_SKIPPED(SK_D10))
		WR16(BB_LE_LINK0 + 4U, 0x0096);
	if (!CTRL_SKIPPED(SK_D11))
		WR16(BB_EN_LE, RD16(BB_EN_LE) | 0x0100U);
	WR16(BB_LE_LINK0 + 2U, 0x0037);
	return 1;
}
#endif
