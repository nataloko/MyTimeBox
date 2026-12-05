/*
 * ctrl_reg.h: the one access layer of the own controller (plan 20 M2). Every
 * baseband register (0x4F0000..0x4F0FFF), shared RAM (0x4F1000..0x4F1BFF),
 * RF register (0x4F2000..0x4F23FF) and system register access of the ctrl/ sources
 * goes through ctrl_rd and ctrl_wr, so test/host_ctrl.c (built with
 * CTRL_HOST) can record every access and answer from its hardware model.
 * Addresses and values: analysis/bt/ctrl/m2-recipe.md and registers.md.
 */
#ifndef CTRL_REG_H
#define CTRL_REG_H

#include <stdint.h>

#ifdef CTRL_HOST
uint32_t ctrl_rd(uint32_t a, uint32_t width);
void ctrl_wr(uint32_t a, uint32_t width, uint32_t v);
#else
static inline uint32_t ctrl_rd(uint32_t a, uint32_t width)
{
	if (width == 4)
		return *(volatile uint32_t *)a;
	if (width == 2)
		return *(volatile uint16_t *)a;
	return *(volatile uint8_t *)a;
}

static inline void ctrl_wr(uint32_t a, uint32_t width, uint32_t v)
{
	if (width == 4)
		*(volatile uint32_t *)a = v;
	else if (width == 2)
		*(volatile uint16_t *)a = (uint16_t)v;
	else
		*(volatile uint8_t *)a = (uint8_t)v;
}
#endif

/* D cache clean and invalidate all, before the CPU reads a buffer the radio
 * wrote and before the radio is given a buffer the CPU wrote (the vendor's
 * receive handler calls its cache hook first, m0-control.md section 2) */
#ifdef CTRL_HOST
void ctrl_dcache(void);
#else
#include "stage1.h"
static inline void ctrl_dcache(void)
{
	s1_dcache_clean_inv();
}
#endif

#define RD8(a)          ctrl_rd((a), 1)
#define RD16(a)         ctrl_rd((a), 2)
#define RD32(a)         ctrl_rd((a), 4)
#define WR8(a, v)       ctrl_wr((a), 1, (v))
#define WR16(a, v)      ctrl_wr((a), 2, (v))
#define WR32(a, v)      ctrl_wr((a), 4, (v))

/* ---- baseband registers ---------------------------------------------------------- */

#define BB_RING_LEAD    0x004F0002U	/* u8 lead count (E5) */
#define BB_RING_SIZE    0x004F0003U	/* u8 entries walked, 0x28 */
#define BB_RING_WR      0x004F0004U	/* u8 software write index (u16 read: read index above) */
#define BB_RING_RD      0x004F0005U	/* u8 hardware read index */
#define BB_RING_LOCK    0x004F0006U	/* u8 ring lock (only around E1) */
#define BB_RAMBASE      0x004F0010U	/* u32 RamBase (B20, M6) */
#define BB_LINK_MASK    0x004F0014U	/* active data slots (C32, D4) */
#define BB_EN_FIRST     0x004F0100U	/* interrupt enables 0x4F0100..0x4F013A (C5, M7) */
#define BB_EN_LAST      0x004F013AU
#define BB_EN_RING      0x004F011CU	/* bit 0: ring refill */
#define BB_EN_TIMER     0x004F0120U	/* bit k: timer k */
#define BB_EN_LE        0x004F0124U	/* bit 8: LE advertising (D11); bit 1: advertising packet
					 * received, the scanner's (m3-scan-trace.md section 2) */
#define LE_RX           0x0002U		/* 0x4F0124 / 0x4F0164 bit 1 */
#define LE_CONNECT      0x0100U		/* 0x4F0124 / 0x4F0164 bit 8: CONNECT_IND received (M4) */
#define BB_EN_LEC       0x004F0114U	/* + 2 i: enables of the LE connection statuses (M4) */
#define BB_EN_SEQ       0x004F0138U	/* bit 0: sequencer end */
#define BB_ST_SLOT      0x004F0140U	/* + 2 k: data slot status (M4: read only, clears itself) */
#define BB_ST_LEC       0x004F0154U	/* + 2 i, i = 0..3: LE connection status */
#define BB_ST_RING      0x004F015CU
#define BB_ST_TIMER     0x004F0160U
#define BB_ST_LE        0x004F0164U
#define BB_ST_SEQ       0x004F0178U
#define BB_CLOCK        0x004F0808U	/* u32, 26 bits, 1.25 ms per count */
#define BB_TXPOWER      0x004F0886U	/* TX power code (C35, M22) */
#define BB_CMD          0x004F08A0U	/* command register (W2) */
#define BB_SLEEP        0x004F08B8U	/* sleep control (B19, M10) */
#define BB_LINK_MASK2   0x004F08CCU	/* cleared with the link mask (C32, M20) */
#define BB_CRYPTO_BASE  0x004F0D00U	/* crypto contexts offset and two enable bits (B9) */
#define BB_LE_HDR0      0x004F0A00U	/* u8 length with TxAdd 0x40 (D8) */
#define BB_LE_TYPE      0x004F0A01U	/* u8 the advertising type value (D8) */
#define BB_LE_SCANLEN   0x004F0A02U	/* u8 scan response length plus 6 (D8) */
#define BB_LE_SCANCFG   0x004F0A04U	/* u8 scan configuration, 0 for passive (M3) */
#define BB_LE_BACKOFF   0x004F0A05U	/* u8 scan backoff counter start, 1 (M3) */
#define BB_LE_RXHDR     0x004F0A08U	/* u8 header byte 0 of the last received PDU (M3) */
#define BB_LE_RXLEN     0x004F0A09U	/* u8 its length byte: 6 + data */
#define BB_LE_CIHDR     0x004F0A0CU	/* u8 header byte 0 of the received CONNECT_IND (M4) */
#define BB_LE_DONE      0x004F0A0EU	/* u8 event done bits (D6); bits 0..1 cleared at re arm */
#define BB_LE_CAP_US    0x004F0A40U	/* u16 capture: quarter us into the count (M4) */
#define BB_LE_LEAD      0x004F0A44U	/* u16 radio lead 0x78 (read at the link setup) */
#define BB_LE_CAP_CLK   0x004F0A48U	/* u32 capture: 4 x clock count + quarter (M4) */
#define BB_LE_ACCEPT_N  0x004F0A2CU	/* accept list count (C38, M23) */
#define BB_LE_RSSI      0x004F0A2AU	/* low byte: RSSI of the last received PDU (M3) */
#define BB_LE_ADDRTYPE  0x004F0A2EU	/* address type bits (D9) */
#define BB_LE_SELECT    0x004F0A60U	/* LE link of the next event (D6) */
#define BB_LE_LINK0     0x004F0A80U	/* LE link record 0: +0 enable, +2 TX power, +4 receive
					 * window start, +6, +8 window field, +0xC counter, +0xE
					 * supervision count (m4-conn-trace.md 4.2, 6.2) */
#define BB_TX_FLAGS     0x004F0200U	/* + 8 k: buffer 0 and 1 flags, command, next buffer */
#define BB_RX_FLAGS     0x004F0400U	/* + 4 k: RX flags */

/* classic (plan 20 M5.1, m5-classic-trace.md, m0-timing.md 1.1, 1.3) */
#define BB_EN_CL        0x004F0122U	/* bits 0, 1 inquiry response, 2 the new master's FHS in a
					 * role switch, 6 page response (M5.4), 7 page scan hit
					 * (FHS), 8 switch done, 9 switch failed, 13 enabled with
					 * inquiry scan */
#define BB_ST_CL        0x004F0162U
#define BB_EN_PICO      0x004F0128U	/* + 2 P: piconet clock event (bit 0) */
#define BB_ST_PICO      0x004F0168U
#define BB_CLK_ENT      0x004F0800U	/* + 0x20 P: clock entry: +0 mode, +2 flags, +4, +8 clock
					 * (u32), +0xE fine counter, +0x1C LT_ADDR */
#define BB_DEVSTATE     0x004F0888U	/* u8 device state slot 0; + 8 its timeout, + 0xA armed,
					 * + 0xC TX power code */
#define BB_SCAN_F4      0x004F08F4U	/* 8, 0x10 with inquiry scan */
#define BB_SCAN_F6      0x004F08F6U
#define BB_PAGE_CLKOFS  0x004F0904U	/* page: clock offset estimate, 15 bits (M5.4) */
#define BB_PAGE_090A    0x004F090AU
#define BB_SHIFT_RELOAD 0x004F090EU	/* fine counter reload of the half count shift */
#define BB_SCANMODE     0x004F0910U	/* bit 0 inquiry scan (EIR), bits 2..3 page scan R (while
					 * paging: the paged device's), bit 5 */
#define BB_PAGE_SR      0x004F0912U	/* page: bits 0..4 5 for R1, 6 for R2, 0 for R0 (M5.4,
					 * m5-classic-trace.md 42) */
#define BB_SCAN_16      0x004F0916U	/* 0x1200, 0x2400 with inquiry scan; and + 2 */
#define BB_SCAN_1A      0x004F091AU	/* 0x1000 before each inquiry scan window */
#define BB_AFH          0x004F0B00U	/* + 0x10 P: AFH control (B16; m6-afh.md 4.4): + 0 the
					 * set in use (bits 12..13) and the area, + 2 + 8 s set
					 * s's control word, + 4 + 8 s its instant (u32) */
#define EB_SYNC_OWN     0x004F1280U	/* our sync word entry: sync word, UAP, NAP, 0 */
#define EB_COD          0x004F128CU	/* class of device of our FHS */
#define EB_SYNC_GIAC    0x004F1290U	/* the general inquiry access code's entry */
#define EB_SYNC_PAGED   0x004F12A8U	/* the paged device's entry (M5.4) */
#define EB_FHS          0x004F12B4U	/* hardware: the last FHS sender's entry */
#define EB_FHS_COD      0x004F12C0U	/* hardware: its class of device */
#define EB_FHS_CLK      0x004F12C4U	/* hardware: the master's clock (u32, m5-classic-trace.md 39) */
#define EB_FHS_FLAGS    0x004F12C8U	/* page scan mode 0..2, LT_ADDR 3..5, SR 6..7, EIR 10 */
#define EB_FHS_CLKOFS   0x004F12CAU	/* ours minus the master's clock, 15 bits */
#define EB_SYNC_SLOT    0x004F12CCU	/* + 0xC P: the entry the hardware uses for air slot P */

/* ---- shared RAM (EBRAM) ---------------------------------------------------------- */

#define EB_FIRST        0x004F1000U
#define EB_END          0x004F1C00U
#define EB_ACCESS_ADDR  0x004F1000U	/* LE advertising access address (C34, M21) */
#define EB_CONN_AA      0x004F1008U	/* + 4 j: access address of LE connection j (M4) */
#define EB_ADVA         0x004F1018U	/* AdvA, least significant byte first (D8) */
#define EB_SCANA        0x004F101EU	/* ScanA, our address for SCAN_REQ (M3, unused passive) */
#define EB_RX_INITA     0x004F1036U	/* InitA of the received CONNECT_IND, LSB first (M4) */
#define EB_RX_ADVA      0x004F103CU	/* AdvA of the last received PDU, LSB first (M3) */
#define EB_ADV_DATA     0x004F1050U	/* advertising data (D7) */
#define EB_SCAN_DATA    0x004F1070U	/* scan response data to send, 32 bytes (m0-ebram.md 5;
					 * M4.2, inferred: the hardware answers SCAN_REQ with it) */
#define EB_RX_DATA      0x004F1090U	/* data of the last received PDU (M3) */
#define EB_RX_LLDATA    0x004F10E6U	/* LLData of the received CONNECT_IND, 22 bytes (M4) */
#define EB_RING         0x004F1100U	/* 40 entries of two halfwords */
#define EB_TXDESC       0x004F11A0U	/* + 0x10 k */
#define EB_RXDESC       0x004F1220U	/* + 0xC k */
#define EB_TIMER2       0x004F1300U	/* compare register of timer 2 (D13) */
#define EB_TIMER3       0x004F1302U	/* compare register of timer 3: half counts to go
					 * (m5-classic-trace.md 36.2, 43.4) */
#define TIMER3          0x0008U		/* 0x4F0120 / 0x4F0160 bit 3 */
#define EB_SLOT_CNT     0x004F130CU	/* + 0xC k: silence counter, + 2 its limit (C8); classic:
					 * the no receive counter of data slot k (m5-classic-trace.md
					 * L12), - 4 a word the link setup writes 0x0E00 */
#define EB_CRYPTO       0x004F13B8U	/* + 0x28 k */
#define EB_AFH          0x004F14F8U	/* the first of BBLib2's three AFH areas of 0xB4 bytes
					 * (m6-afh.md 3): + 0x5A s set s, its 10 byte map and the
					 * 79 byte table of used channels (M6.2: our one link's) */
#define EB_CONN_CRC     0x004F1714U	/* + 3 j: CRC init of LE connection j (M4) */

/* ---- RF registers ---------------------------------------------------------------- */

#define RF(r)           (0x004F2000U + (r))
#define RF_END          0x004F2400U
#define RF_TRIM         0x3CU		/* 0x7600 + BOARD trim (recipe section 3) */
#define RF_ADPLL        0x66U		/* 0x3604 starts the calibration; bit 2 busy */
#define RF_ADPLL_BUSY   0x0004U
#define RF_ADPLL_TAB    0x3C0U		/* 11 results, read only before M19 */
#define RF_SHAPE_WIN    0x46U		/* bit 13 opens the shaping table write window */
#define RF_SHAPE        0x100U		/* 64 halfwords */

#endif
