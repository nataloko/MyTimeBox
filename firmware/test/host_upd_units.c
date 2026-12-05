/*
 * host_upd_units.c: unit tests of the updater protocol (platform/updproto.c)
 * on the build host: CRC32 against known values, the magic line matcher,
 * the frame receiver (split input, garbage, bad CRC, oversize length, gap
 * timeout, repeated sequence numbers, the magic line again), and every
 * command with its bounds, alignment and state rules, on a simulated 16 MiB
 * NOR flash (erase sets 0xFF, programming can only clear bits). The fake
 * hardware functions fail the test on any erase or write outside the slot.
 * All of it twice: with slot A running and with slot B running (plan 11:
 * the UART updater writes the running slot), and without a slot (every
 * change refused).
 *
 * The Bluetooth step engine (platform/updstep.c, plan 11): READY v2, the
 * frames run in pieces (one 4 KiB erase per step, a WRITE in one step, a
 * CRC 4 KiB per step), the change note before the first change on a link
 * and its refusal, SWITCH only after a whole slot CRC taken after the
 * last change that equals the host's, a failing switch, REBOOT refused,
 * ABORT without a reboot, bytes while a frame is worked on dropped, the
 * gap timeout, repeated sequence numbers; nothing outside the inactive
 * slot changes.
 *
 * Plan 14 (the same engine): LAYOUT, SETUP, TARGET, STOCK, RELOCATE and
 * BACK go to upds_hal_job once per step until it is done, its fields
 * after the reason (ACK and NAK), a dup answered from the cache with them;
 * RELOCATE and BACK set switched; TARGET 1 moves ERASE, WRITE and CRC to
 * the stock slot (no change note there; a WRITE without the stock id at
 * offset 0 or with data from UPD_STOCK_LEN on refused before any change;
 * a whole slot CRC there never allows SWITCH), TARGET 0 back; a refused
 * TARGET changes nothing.
 *
 * Plan 15 (the same engine): TARGET 2 carries the VOICE header as its
 * payload (any other length refused before the check), goes to
 * upds_hal_voice with exactly those bytes; refused (maint, voice) it
 * changes nothing; accepted, ERASE, WRITE and CRC go to the VOICE region,
 * bounded by its size at both ends (beyond the slot size inside it); every
 * WRITE below 0x400 (even exactly the checked header) refused before any
 * change, sector 0's data pages (0x400, 0xC00) taken; no change note; a
 * whole region CRC never allows SWITCH; the VOICE check and commit (arg
 * 0, 1) with their fields; a commit without TARGET 2 on the link refused
 * before the job; any refused TARGET (2 after a good one, 1, a short
 * header) fails closed to the inactive slot; nothing outside the VOICE
 * region changes.
 *
 * Exit code 0 when everything passes.
 */
#include <setjmp.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "updproto.h"

#define FLASH_SIZE (16U << 20)

static int failures, checks;

#define CHECK(cond, ...) do {						\
	checks++;							\
	if (!(cond)) {							\
		failures++;						\
		printf("FAIL %s:%d: ", __FILE__, __LINE__);		\
		printf(__VA_ARGS__);					\
		printf("\n");						\
	}								\
} while (0)

/* ---- fake hardware ---------------------------------------------------------- */

static uint8_t *flash, *golden;
static char lines[64][128];
static int nlines;
static uint32_t now;
static uint32_t n_erase64, n_erase4, n_write, n_read;
static int erase_fail_next;		/* fail this many erase calls */
static int write_flip;			/* corrupt the next programmed page */
static jmp_buf reboot_jmp;
static int reboots;
static uint32_t slot = UPD_SLOT_A;	/* the running slot the UART session writes */

uint32_t upd_hal_rx(uint8_t *buf, uint32_t max)
{
	(void)buf;
	(void)max;
	return 0;
}

void upd_hal_tx_line(const char *line)
{
	if (nlines < 64)
		snprintf(lines[nlines++], sizeof(lines[0]), "%s", line);
}

uint32_t upd_hal_now_us(void)
{
	return now;
}

void upd_hal_idle(void)
{
}

static int in_slot(uint32_t addr, uint32_t len)
{
	return addr >= slot && addr + len <= slot + UPD_SLOT_SIZE;
}

uint32_t upd_hal_flash_read(uint32_t addr, void *buf, uint32_t len)
{
	n_read++;
	CHECK(!((addr | len) & 255) && addr + len <= FLASH_SIZE, "read %#x+%#x", addr, len);
	memcpy(buf, flash + addr, len);
	return 1;
}

uint32_t upd_hal_flash_write(uint32_t addr, const void *buf, uint32_t len)
{
	const uint8_t *p = buf;
	uint32_t i;

	n_write++;
	CHECK(in_slot(addr, len) && !((addr | len) & 255), "write %#x+%#x outside the slot",
	      addr, len);
	if (!in_slot(addr, len))
		return 0;
	for (i = 0; i < len; i++)
		flash[addr + i] &= p[i];
	if (write_flip) {
		write_flip = 0;
		flash[addr] &= 0x7F;
		flash[addr] ^= 0x01;
	}
	return 1;
}

uint32_t upd_hal_flash_erase(uint32_t addr, uint32_t size)
{
	CHECK((size == 4096 || size == 65536) && !(addr & (size - 1)) && in_slot(addr, size),
	      "erase %#x+%#x", addr, size);
	if (!in_slot(addr, size))
		return 0;
	if (size == 65536)
		n_erase64++;
	else
		n_erase4++;
	if (erase_fail_next) {
		erase_fail_next--;
		return 0;
	}
	memset(flash + addr, 0xFF, size);
	return 1;
}

void upd_hal_reboot(void)
{
	reboots++;
	longjmp(reboot_jmp, 1);
}

/* ---- helpers ------------------------------------------------------------------ */

static uint32_t ref_crc32(const uint8_t *p, size_t n)
{
	uint32_t c = 0xFFFFFFFFU;
	int k;

	while (n--) {
		c ^= *p++;
		for (k = 0; k < 8; k++)
			c = c & 1 ? (c >> 1) ^ 0xEDB88320U : c >> 1;
	}
	return ~c;
}

static size_t frame(uint8_t *out, uint32_t type, uint32_t seq, uint32_t off, uint32_t len,
		    uint32_t arg, const uint8_t *payload, uint32_t plen)
{
	uint32_t c;
	size_t n = 0;

	memcpy(out, "TBXF", 4);
	out[4] = (uint8_t)type;
	out[5] = 0;
	out[6] = (uint8_t)seq;
	out[7] = (uint8_t)(seq >> 8);
	memcpy(out + 8, &off, 4);	/* little endian host */
	memcpy(out + 12, &len, 4);
	memcpy(out + 16, &arg, 4);
	n = 20;
	if (plen)
		memcpy(out + n, payload, plen);
	n += plen;
	c = ref_crc32(out, n);
	memcpy(out + n, &c, 4);
	return n + 4;
}

static struct upd u;
static uint32_t ubuf[(UPD_FRAME_MAX + 3) / 4], upage[UPD_PAGE / 4];
static uint8_t fb[UPD_FRAME_MAX + 64];

static void session_start(void)
{
	u.buf = (uint8_t *)ubuf;
	u.page = (uint8_t *)upage;
	u.build = "unit-test";
	u.erase_ok = 1;
	u.slot = slot;
	u.running = 0;
	u.defer = 0;
	upd_crc_init();
	upd_reset(&u);
	nlines = 0;
}

static void feed(const uint8_t *p, size_t n)
{
	size_t i;

	for (i = 0; i < n; i++)
		upd_feed(&u, p[i], now);
}

/* send one frame, return the reply line (or "" if none); catches reboots */
static const char *xfer(uint32_t type, uint32_t seq, uint32_t off, uint32_t len,
			uint32_t arg, const uint8_t *payload, uint32_t plen)
{
	size_t n = frame(fb, type, seq, off, len, arg, payload, plen);

	nlines = 0;
	if (setjmp(reboot_jmp) == 0)
		feed(fb, n);
	return nlines ? lines[nlines - 1] : "";
}

static int starts(const char *s, const char *prefix)
{
	return !strncmp(s, prefix, strlen(prefix));
}

static int outside_slot_unchanged(void)
{
	return !memcmp(flash, golden, slot) &&
	       !memcmp(flash + slot + UPD_SLOT_SIZE, golden + slot + UPD_SLOT_SIZE,
		       FLASH_SIZE - slot - UPD_SLOT_SIZE);
}

/* ---- tests --------------------------------------------------------------------- */

static void test_crc(void)
{
	static const uint8_t v[] = "123456789";
	static uint8_t big[10000];
	uint32_t i;

	upd_crc_init();
	CHECK(upd_crc32(0, v, 9) == 0xCBF43926U, "crc32(123456789) = %08x", upd_crc32(0, v, 9));
	CHECK(upd_crc32(0, v, 0) == 0, "crc32 of nothing");
	CHECK(upd_crc32(upd_crc32(0, v, 4), v + 4, 5) == 0xCBF43926U, "crc32 chaining");
	for (i = 0; i < sizeof(big); i++)
		big[i] = (uint8_t)(i * 7 + (i >> 5));
	CHECK(upd_crc32(0, big, sizeof(big)) == ref_crc32(big, sizeof(big)), "crc32 10000 bytes");
}

static uint32_t line_hits(const char *s)
{
	struct upd_line l = { 0 };
	uint32_t hits = 0;

	while (*s)
		hits += upd_line_feed(&l, (uint8_t)*s++);
	return hits;
}

static void test_line(void)
{
	CHECK(line_hits("@@TBX UPDATE\n") == 1, "plain magic line");
	CHECK(line_hits("@@@TBX UPDATE\n") == 1, "magic after an extra @");
	CHECK(line_hits("xx@@TBX UPDAT@@TBX UPDATE\n") == 1, "magic after a broken one");
	CHECK(line_hits("@@TBX UPDATE\n@@TBX UPDATE\n") == 2, "twice");
	CHECK(line_hits("@@TBX UPDATE\r\n") == 0, "CR before LF is not the magic");
	CHECK(line_hits("@@tbx update\n") == 0, "case matters");
	CHECK(line_hits("@@TBX UPDATE") == 0, "no newline");
	CHECK(line_hits("@TBX UPDATE\n") == 0, "one @");
}

static void test_frames(void)
{
	static uint8_t data[4096], junk[100];
	const char *r;
	char want[96];
	uint32_t i, crc, w0;

	printf("UART session, slot %08x running\n", slot);
	for (i = 0; i < sizeof(data); i++)
		data[i] = (uint8_t)(i * 13 + 1);
	session_start();
	upd_send_ready(&u);
	snprintf(want, sizeof(want), "@@READY v1 slot=%08x size=000df000 page=4096 build=unit-test",
		 slot);
	CHECK(!strcmp(lines[0], want), "READY line: %s", lines[0]);

	r = xfer(UPD_PING, 1, 0, 0, 0, NULL, 0);
	CHECK(starts(r, "@@ACK 0001 rx=24 junk=0 frames=1 "), "PING: %s", r);

	/* erase: 64 KiB units where aligned, verify; bounds and alignment */
	n_erase64 = n_erase4 = 0;
	r = xfer(UPD_ERASE, 2, 0, 0x20000, 0, NULL, 0);
	CHECK(starts(r, "@@ACK 0002 us="), "ERASE 128 KiB: %s", r);
	CHECK(n_erase64 == 2 && n_erase4 == 0, "2 x 64 KiB, got %u / %u", n_erase64, n_erase4);
	n_erase64 = n_erase4 = 0;
	r = xfer(UPD_ERASE, 3, 0xD0000, 0xF000, 0, NULL, 0);
	CHECK(starts(r, "@@ACK 0003"), "ERASE slot tail: %s", r);
	CHECK(n_erase64 == 0 && n_erase4 == 15, "15 x 4 KiB, got %u / %u", n_erase64, n_erase4);
	n_erase64 = n_erase4 = 0;
	r = xfer(UPD_ERASE, 4, 0x1000, 0x20000, 0, NULL, 0);
	CHECK(starts(r, "@@ACK 0004"), "ERASE unaligned start: %s", r);
	CHECK(n_erase64 == 1 && n_erase4 == 16, "15 x 4 KiB, 1 x 64 KiB, 1 x 4 KiB, got %u / %u",
	      n_erase64, n_erase4);
	CHECK(!strcmp(xfer(UPD_ERASE, 5, 0xDE000, 0x2000, 0, NULL, 0), "@@NAK 0005 bounds"),
	      "ERASE past the end");
	CHECK(!strcmp(xfer(UPD_ERASE, 6, 0xFFFFF000U, 0x2000, 0, NULL, 0), "@@NAK 0006 bounds"),
	      "ERASE offset wraps");
	CHECK(!strcmp(xfer(UPD_ERASE, 7, 0, 0, 0, NULL, 0), "@@NAK 0007 bounds"), "ERASE len 0");
	CHECK(!strcmp(xfer(UPD_ERASE, 8, 0x800, 0x1000, 0, NULL, 0), "@@NAK 0008 align"),
	      "ERASE unaligned");
	CHECK(!strcmp(xfer(UPD_ERASE, 9, 0, 0xE0000, 0, NULL, 0), "@@NAK 0009 bounds"),
	      "ERASE larger than the slot");
	CHECK(!strcmp(xfer(UPD_ERASE, 10, 0xDF000, 0x1000, 0, NULL, 0), "@@NAK 000a bounds"),
	      "ERASE just past the end");

	/* erase retries */
	erase_fail_next = 2;
	r = xfer(UPD_ERASE, 11, 0x30000, 0x1000, 0, NULL, 0);
	CHECK(starts(r, "@@ACK 000b"), "ERASE after 2 failures: %s", r);
	CHECK(u.st.erase_retries == 2, "erase retries %u", u.st.erase_retries);
	erase_fail_next = 3;
	CHECK(!strcmp(xfer(UPD_ERASE, 12, 0x30000, 0x1000, 0, NULL, 0), "@@NAK 000c flash"),
	      "ERASE fails 3 times");
	erase_fail_next = 0;

	/* write, verify, blank check, repeated seq */
	n_write = 0;
	r = xfer(UPD_WRITE, 13, 0x1000, 4096, 0, data, 4096);
	CHECK(starts(r, "@@ACK 000d us="), "WRITE: %s", r);
	CHECK(!memcmp(flash + slot + 0x1000, data, 4096), "WRITE content");
	CHECK(n_write == 16, "16 pages programmed, %u", n_write);
	r = xfer(UPD_WRITE, 13, 0x1000, 4096, 0, data, 4096);
	CHECK(starts(r, "@@ACK 000d"), "repeated seq answered from the cache: %s", r);
	CHECK(n_write == 16 && u.st.dups == 1, "repeated seq not executed again");
	CHECK(!strcmp(xfer(UPD_WRITE, 14, 0x1000, 4096, 0, data, 4096), "@@NAK 000e notblank"),
	      "WRITE over data");
	CHECK(!strcmp(xfer(UPD_WRITE, 15, 0xDF000, 256, 0, data, 256), "@@NAK 000f bounds"),
	      "WRITE past the end");
	CHECK(!strcmp(xfer(UPD_WRITE, 16, 0xDEF00, 512, 0, data, 512), "@@NAK 0010 bounds"),
	      "WRITE across the end");
	CHECK(!strcmp(xfer(UPD_WRITE, 17, 0x2080, 256, 0, data, 256), "@@NAK 0011 align"),
	      "WRITE unaligned offset");
	CHECK(!strcmp(xfer(UPD_WRITE, 18, 0x2000, 100, 0, data, 100), "@@NAK 0012 align"),
	      "WRITE odd length");
	CHECK(!strcmp(xfer(UPD_WRITE, 19, 0x2000, 0, 0, data, 0), "@@NAK 0013 len"),
	      "WRITE length 0");
	write_flip = 1;
	CHECK(!strcmp(xfer(UPD_WRITE, 20, 0x2000, 256, 0, data, 256), "@@NAK 0014 verify"),
	      "WRITE that does not read back");
	/* blank pages of the payload are skipped */
	n_write = 0;
	memset(data + 256, 0xFF, 256);
	r = xfer(UPD_WRITE, 21, 0x3000, 1024, 0, data, 1024);
	CHECK(starts(r, "@@ACK 0015") && n_write == 3, "blank page skipped: %s, %u writes", r,
	      n_write);

	/* oversize WRITE length: refused at the header */
	nlines = 0;
	{
		uint8_t h[20];
		uint32_t big = 4097;

		frame(fb, UPD_WRITE, 22, 0, big, 0, NULL, 0);
		memcpy(h, fb, 20);
		feed(h, 20);
		CHECK(nlines == 1 && !strcmp(lines[0], "@@NAK 0016 len"), "len > 4096: %s",
		      nlines ? lines[0] : "");
	}

	/* bad CRC, garbage, split frames, flags, type */
	frame(fb, UPD_PING, 23, 0, 0, 0, NULL, 0);
	fb[10] ^= 0x40;
	nlines = 0;
	feed(fb, 24);
	CHECK(nlines == 1 && !strcmp(lines[0], "@@NAK 0017 crc"), "bad CRC");
	for (i = 0; i < sizeof(junk); i++)
		junk[i] = (uint8_t)(i * 37 + 'T');
	w0 = u.st.junk;
	nlines = 0;
	feed(junk, sizeof(junk));
	r = xfer(UPD_PING, 24, 0, 0, 0, NULL, 0);
	CHECK(starts(r, "@@ACK 0018"), "PING after garbage: %s", r);
	CHECK(u.st.junk > w0, "garbage counted");
	{
		size_t n = frame(fb, UPD_PING, 25, 0, 0, 0, NULL, 0);

		nlines = 0;
		feed(fb, 7);
		feed(fb + 7, n - 7);
		CHECK(nlines == 1 && starts(lines[0], "@@ACK 0019"), "split frame");
	}
	frame(fb, UPD_PING, 26, 0, 0, 0, NULL, 0);
	fb[5] = 1;
	{
		uint32_t c = ref_crc32(fb, 20);

		memcpy(fb + 20, &c, 4);
	}
	nlines = 0;
	feed(fb, 24);
	CHECK(nlines == 1 && !strcmp(lines[0], "@@NAK 001a flags"), "flags != 0");
	CHECK(!strcmp(xfer(9, 27, 0, 0, 0, NULL, 0), "@@NAK 001b type"), "unknown type");

	/* gap timeout drops a partial frame */
	{
		size_t n = frame(fb, UPD_PING, 28, 0, 0, 0, NULL, 0);

		nlines = 0;
		feed(fb, 10);
		now += UPD_BYTE_TIMEOUT_US + 1;
		upd_check_timeout(&u, now);
		CHECK(u.st.timeouts == 1 && u.n == 0, "partial frame dropped");
		feed(fb, n);
		CHECK(nlines == 1 && starts(lines[0], "@@ACK 001c"), "frame after a timeout");
	}

	/* CRC, REBOOT rules */
	CHECK(!strcmp(xfer(UPD_REBOOT, 29, 0, 0, 0, NULL, 0), "@@NAK 001d nocrc"),
	      "REBOOT without CRC");
	CHECK(!strcmp(xfer(UPD_ABORT, 30, 0, 0, 0, NULL, 0), "@@NAK 001e dirty"),
	      "ABORT after changes");
	CHECK(!strcmp(xfer(UPD_CRC, 31, 0, 0xE0000, 0, NULL, 0), "@@NAK 001f bounds"),
	      "CRC past the end");
	CHECK(!strcmp(xfer(UPD_CRC, 32, 0x10, 0x100, 0, NULL, 0), "@@NAK 0020 align"),
	      "CRC unaligned");
	r = xfer(UPD_CRC, 33, 0x1000, 0x1000, 0, NULL, 0);
	crc = ref_crc32(flash + slot + 0x1000, 0x1000);
	{
		char want[32];

		snprintf(want, sizeof(want), "@@CRC 0021 %08x us=", crc);
		CHECK(starts(r, want), "CRC of part: %s, want %s", r, want);
	}
	CHECK(!strcmp(xfer(UPD_REBOOT, 34, 0, 0, crc, NULL, 0), "@@NAK 0022 nocrc"),
	      "REBOOT after a partial CRC");
	crc = ref_crc32(flash + slot, UPD_SLOT_SIZE);
	r = xfer(UPD_CRC, 35, 0, UPD_SLOT_SIZE, 0, NULL, 0);
	CHECK(u.crc_valid && u.crc == crc, "whole slot CRC %08x, want %08x", u.crc, crc);
	CHECK(!strcmp(xfer(UPD_REBOOT, 36, 0, 0, crc ^ 1, NULL, 0), "@@NAK 0024 badcrc"),
	      "REBOOT with the wrong CRC");
	r = xfer(UPD_WRITE, 37, 0x5000, 256, 0, data, 256);
	CHECK(starts(r, "@@ACK 0025"), "WRITE after CRC: %s", r);
	CHECK(!strcmp(xfer(UPD_REBOOT, 38, 0, 0, crc, NULL, 0), "@@NAK 0026 nocrc"),
	      "REBOOT after a change since the CRC");
	crc = ref_crc32(flash + slot, UPD_SLOT_SIZE);
	xfer(UPD_CRC, 39, 0, UPD_SLOT_SIZE, 0, NULL, 0);
	reboots = 0;
	r = xfer(UPD_REBOOT, 40, 0, 0, crc, NULL, 0);
	CHECK(!strcmp(r, "@@ACK 0028") && reboots == 1, "REBOOT accepted: %s, reboots %d", r,
	      reboots);
	CHECK(outside_slot_unchanged(), "no byte outside the slot changed");

	/* the magic line in update mode: READY again, seq numbers start over */
	session_start();
	r = xfer(UPD_PING, 1, 0, 0, 0, NULL, 0);
	CHECK(starts(r, "@@ACK 0001"), "fresh session PING");
	nlines = 0;
	feed((const uint8_t *)"@@TBX UPDATE\n", 13);
	CHECK(nlines == 1 && starts(lines[0], "@@READY v1 "), "READY again");
	r = xfer(UPD_PING, 1, 0, 0, 0, NULL, 0);
	CHECK(starts(r, "@@ACK 0001") && u.st.dups == 0, "seq 1 runs again after READY");
	/* the magic line inside a WRITE payload is data */
	{
		static uint8_t d2[256];

		memset(d2, 0xFF, sizeof(d2));
		memcpy(d2 + 3, "@@TBX UPDATE\n", 13);
		xfer(UPD_ERASE, 2, 0x40000, 0x1000, 0, NULL, 0);
		r = xfer(UPD_WRITE, 3, 0x40000, 256, 0, d2, 256);
		CHECK(nlines == 1 && starts(r, "@@ACK 0003"), "magic line in a payload: %s", r);
	}
	/* ABORT with an unchanged slot */
	session_start();
	reboots = 0;
	r = xfer(UPD_ABORT, 1, 0, 0, 0, NULL, 0);
	CHECK(!strcmp(r, "@@ACK 0001") && reboots == 1, "ABORT, slot unchanged: %s", r);
	/* erase refused without the thunk patch */
	session_start();
	u.erase_ok = 0;
	CHECK(!strcmp(xfer(UPD_ERASE, 1, 0, 0x1000, 0, NULL, 0), "@@NAK 0001 patch"),
	      "ERASE without the thunk patch");
	CHECK(outside_slot_unchanged(), "no byte outside the slot changed");
}

/* no slot (the running one unknown): every change refused before any flash call */
static void test_noslot(void)
{
	static uint8_t data[256];
	uint32_t w = n_write, e = n_erase4 + n_erase64;

	slot = 0;
	session_start();
	upd_send_ready(&u);
	CHECK(!strcmp(lines[0], "@@READY v1 slot=00000000 size=000df000 page=4096 build=unit-test"),
	      "READY without a slot: %s", lines[0]);
	CHECK(!strcmp(xfer(UPD_ERASE, 1, 0, 0x1000, 0, NULL, 0), "@@NAK 0001 noslot"),
	      "ERASE without a slot");
	memset(data, 0x5A, sizeof(data));
	CHECK(!strcmp(xfer(UPD_WRITE, 2, 0, 256, 0, data, 256), "@@NAK 0002 noslot"),
	      "WRITE without a slot");
	CHECK(!strcmp(xfer(UPD_CRC, 3, 0, 0x1000, 0, NULL, 0), "@@NAK 0003 noslot"),
	      "CRC without a slot");
	CHECK(!strcmp(xfer(UPD_REBOOT, 4, 0, 0, 0, NULL, 0), "@@NAK 0004 nocrc"),
	      "REBOOT without a slot");
	CHECK(!strcmp(xfer(UPD_SWITCH, 5, 0, 0, 0, NULL, 0), "@@NAK 0005 type"),
	      "SWITCH over the UART");
	CHECK(n_write == w && n_erase4 + n_erase64 == e && !memcmp(flash, golden, FLASH_SIZE),
	      "no flash call, nothing changed");
}

/* ---- the Bluetooth step engine (updstep.c) ------------------------------------------ */

#define INACTIVE UPD_SLOT_B
#define RUNNING  UPD_SLOT_A

static uint32_t hs_reads, hs_erases, hs_writes, hs_notes, hs_switches, hs_bad;
static uint32_t hs_note_reply, hs_switch_reply, hs_erase_reply;
static uint32_t hs_stock_ok;		/* the fake job accepted TARGET 1: writes there allowed */
static uint32_t hs_voice_ok;		/* the fake check accepted TARGET 2: the VOICE region allowed */
static uint32_t hv_calls, hv_len, hv_reply;	/* the fake VOICE header check */
static uint8_t hv_head[UPD_VOICE_HEAD];
static uint32_t hj_calls, hj_first, hj_type, hj_arg, hj_steps, hj_reply;	/* the fake job */
static const char *hj_text;

static int in_inactive(uint32_t addr, uint32_t len)
{
	if (hs_stock_ok && addr >= UPD_SLOT_STOCK && len <= UPD_SLOT_SIZE &&
	    addr - UPD_SLOT_STOCK <= UPD_SLOT_SIZE - len)
		return 1;
	if (hs_voice_ok && addr >= UPD_VOICE_START && len <= UPD_VOICE_SIZE &&
	    addr - UPD_VOICE_START <= UPD_VOICE_SIZE - len)
		return 1;
	return addr >= INACTIVE && len <= UPD_SLOT_SIZE && addr - INACTIVE <= UPD_SLOT_SIZE - len;
}

/* the fake job: hj_steps calls with UPD_R_MORE, then hj_reply with hj_text */
uint32_t upds_hal_job(uint32_t type, uint32_t arg, uint32_t first, char *text, uint32_t size)
{
	hj_calls++;
	hj_first += first;
	hj_type = type;
	hj_arg = arg;
	CHECK(size >= 64 && text[0] == 0, "job text buffer %u, empty", size);
	if (hj_steps) {
		hj_steps--;
		return UPD_R_MORE;
	}
	if (hj_text)
		snprintf(text, size, "%s", hj_text);
	if (type == UPD_TARGET) {	/* as updstep.c: a refusal fails closed */
		hs_stock_ok = hj_reply == UPD_R_OK && arg == UPD_TGT_STOCK;
		hs_voice_ok = 0;
	}
	return hj_reply;
}

/* the fake VOICE header check: keeps what it was given, answers hv_reply with hj_text */
uint32_t upds_hal_voice(const uint8_t *head, uint32_t len, char *text, uint32_t size)
{
	hv_calls++;
	hv_len = len;
	CHECK(size >= 64 && text[0] == 0, "voice text buffer %u, empty", size);
	if (len <= sizeof(hv_head))
		memcpy(hv_head, head, len);
	if (hj_text)
		snprintf(text, size, "%s", hj_text);
	hs_voice_ok = hv_reply == UPD_R_OK;
	hs_stock_ok = 0;
	return hv_reply;
}

uint32_t upds_hal_read(uint32_t addr, void *buf, uint32_t len)
{
	hs_reads++;
	CHECK(addr + len <= FLASH_SIZE && len <= 4096, "step read %#x+%#x", addr, len);
	memcpy(buf, flash + addr, len);
	return UPD_R_OK;
}

uint32_t upds_hal_erase(uint32_t addr)
{
	hs_erases++;
	if (!in_inactive(addr, 4096) || addr & 4095) {
		hs_bad++;
		return UPD_R_BOUNDS;
	}
	if (hs_erase_reply)
		return hs_erase_reply;
	memset(flash + addr, 0xFF, 4096);
	return UPD_R_OK;
}

uint32_t upds_hal_write(uint32_t addr, const void *page)
{
	const uint8_t *p = page;
	uint32_t i;

	hs_writes++;
	if (!in_inactive(addr, 256) || addr & 255) {
		hs_bad++;
		return UPD_R_BOUNDS;
	}
	for (i = 0; i < 256; i++)
		flash[addr + i] &= p[i];
	return memcmp(flash + addr, p, 256) ? UPD_R_VERIFY : UPD_R_OK;
}

uint32_t upds_hal_note(uint32_t s)
{
	hs_notes++;
	CHECK(s == INACTIVE, "note of %#x", s);
	return hs_note_reply;
}

uint32_t upds_hal_switch(void)
{
	hs_switches++;
	return hs_switch_reply;
}

static struct upds ss;
static uint32_t sbuf[(UPD_FRAME_MAX + 3) / 4], spage[UPD_PAGE / 4];
static char sline[UPDS_OUT + 1];

static void step_open(uint32_t inactive)
{
	memset(&ss, 0, sizeof(ss));
	upds_open(&ss, (uint8_t *)sbuf, (uint8_t *)spage, "unit-test", inactive, RUNNING);
}

/* the queued output as text, then cleared */
static const char *take(void)
{
	memcpy(sline, ss.out, ss.nout);
	sline[ss.nout] = 0;
	ss.nout = 0;
	return sline;
}

/* a frame in pieces of at most 667 bytes (RFCOMM frames); the steps until
 * the reply (counted in *steps), the reply text */
static const char *sxfer(uint32_t type, uint32_t seq, uint32_t off, uint32_t len, uint32_t arg,
			 const uint8_t *payload, uint32_t plen, uint32_t *steps)
{
	size_t n = frame(fb, type, seq, off, len, arg, payload, plen), k, c;
	uint32_t st = 0;

	for (k = 0; k < n; k += c) {
		c = n - k < 667 ? n - k : 667;
		upds_rx(&ss, fb + k, (uint32_t)c, now);
	}
	while (upds_busy(&ss) && st < 2000) {
		now += 1000;
		upds_step(&ss, now);
		st++;
	}
	if (steps)
		*steps = st;
	return take();
}

static uint32_t outside_inactive_unchanged(void)
{
	return !memcmp(flash, golden, INACTIVE) &&
	       !memcmp(flash + INACTIVE + UPD_SLOT_SIZE, golden + INACTIVE + UPD_SLOT_SIZE,
		       FLASH_SIZE - INACTIVE - UPD_SLOT_SIZE);
}

static void test_step(void)
{
	static uint8_t data[4096];
	const char *r;
	char want[96];
	uint32_t i, steps, e0, w0, crc;

	printf("Bluetooth step engine, inactive slot %08x, running %08x\n", INACTIVE, RUNNING);
	memcpy(flash, golden, FLASH_SIZE);
	for (i = 0; i < sizeof(data); i++)
		data[i] = (uint8_t)(i * 7 + 3);
	step_open(INACTIVE);
	r = take();
	CHECK(!strcmp(r, "@@READY v2 slot=009e0000 running=007a0000 size=000df000 page=4096 "
		      "build=unit-test\n"), "READY v2: %s", r);
	r = sxfer(UPD_PING, 1, 0, 0, 0, NULL, 0, &steps);
	CHECK(!strncmp(r, "@@ACK 0001 rx=24 junk=0 frames=1 ", 33) && steps == 0,
	      "PING answered at once: %s (%u steps)", r, steps);

	/* ERASE 128 KiB: the note, then one 4 KiB erase per step */
	e0 = hs_erases;
	r = sxfer(UPD_ERASE, 2, 0x10000, 0x20000, 0, NULL, 0, &steps);
	CHECK(!strncmp(r, "@@ACK 0002 us=", 14), "ERASE 128 KiB: %s", r);
	CHECK(hs_notes == 1 && hs_erases - e0 == 32 && steps == 33,
	      "the note, then 32 erases in 32 steps (notes %u, erases %u, steps %u)", hs_notes,
	      hs_erases - e0, steps);
	CHECK(ss.u.dirty && !ss.u.crc_valid, "slot changed");
	for (i = 0; i < 0x20000 && flash[INACTIVE + 0x10000 + i] == 0xFF; i++)
		;
	CHECK(i == 0x20000, "range erased");
	r = sxfer(UPD_ERASE, 3, 0, 0x1000, 0, NULL, 0, &steps);
	CHECK(!strncmp(r, "@@ACK 0003", 10) && hs_notes == 1 && steps == 1,
	      "second ERASE: no second note, one step (%u)", steps);

	/* WRITE: one step for 4 KiB */
	w0 = hs_writes;
	r = sxfer(UPD_WRITE, 4, 0x10000, 4096, 0, data, 4096, &steps);
	CHECK(!strncmp(r, "@@ACK 0004 us=", 14) && steps == 1 && hs_writes - w0 == 16,
	      "WRITE 4 KiB in one step: %s, %u steps, %u pages", r, steps, hs_writes - w0);
	CHECK(!memcmp(flash + INACTIVE + 0x10000, data, 4096), "WRITE content");
	r = sxfer(UPD_WRITE, 4, 0x10000, 4096, 0, data, 4096, &steps);
	CHECK(!strncmp(r, "@@ACK 0004", 10) && steps == 0 && ss.u.st.dups == 1,
	      "repeated seq answered from the cache: %s", r);
	CHECK(!strcmp(sxfer(UPD_WRITE, 5, 0x10000, 256, 0, data, 256, 0), "@@NAK 0005 notblank\n"),
	      "WRITE over data");
	CHECK(!strcmp(sxfer(UPD_WRITE, 6, 0xDF000, 256, 0, data, 256, 0), "@@NAK 0006 bounds\n"),
	      "WRITE past the end");
	CHECK(!strcmp(sxfer(UPD_WRITE, 7, 0x20080, 256, 0, data, 256, 0), "@@NAK 0007 align\n"),
	      "WRITE unaligned");
	CHECK(!strcmp(sxfer(UPD_WRITE, 8, 0x20000, 0, 0, data, 0, 0), "@@NAK 0008 len\n"),
	      "WRITE length 0");
	CHECK(!strcmp(sxfer(UPD_ERASE, 9, 0x800, 0x1000, 0, NULL, 0, 0), "@@NAK 0009 align\n"),
	      "ERASE unaligned");
	CHECK(!strcmp(sxfer(UPD_ERASE, 10, 0xFFFFF000U, 0x2000, 0, NULL, 0, 0),
		      "@@NAK 000a bounds\n"), "ERASE offset wraps");
	CHECK(!strcmp(sxfer(UPD_CRC, 11, 0, 0xE0000, 0, NULL, 0, 0), "@@NAK 000b bounds\n"),
	      "CRC past the end");
	hs_erase_reply = UPD_R_PATCH;
	CHECK(!strcmp(sxfer(UPD_ERASE, 12, 0x30000, 0x2000, 0, NULL, 0, &steps), "@@NAK 000c patch\n")
	      && steps == 1, "ERASE refused by flash.c (patch) after its first sector");
	hs_erase_reply = 0;

	/* REBOOT is SWITCH over Bluetooth; ABORT after a change */
	CHECK(!strcmp(sxfer(UPD_REBOOT, 13, 0, 0, 0, NULL, 0, 0), "@@NAK 000d type\n"),
	      "REBOOT refused");
	CHECK(!strcmp(sxfer(UPD_ABORT, 14, 0, 0, 0, NULL, 0, 0), "@@NAK 000e dirty\n"),
	      "ABORT after a change");

	/* SWITCH: a whole slot CRC after the last change that equals the host's */
	CHECK(!strcmp(sxfer(UPD_SWITCH, 15, 0, 0, 0, NULL, 0, 0), "@@NAK 000f nocrc\n"),
	      "SWITCH without a CRC");
	crc = ref_crc32(flash + INACTIVE, 0x1000);
	r = sxfer(UPD_CRC, 16, 0, 0x1000, 0, NULL, 0, &steps);
	snprintf(want, sizeof(want), "@@CRC 0010 %08x us=", crc);
	CHECK(!strncmp(r, want, strlen(want)) && steps == 1, "CRC of a part: %s", r);
	CHECK(!strcmp(sxfer(UPD_SWITCH, 17, 0, 0, crc, NULL, 0, 0), "@@NAK 0011 nocrc\n"),
	      "SWITCH after a partial CRC");
	crc = ref_crc32(flash + INACTIVE, UPD_SLOT_SIZE);
	r = sxfer(UPD_CRC, 18, 0, UPD_SLOT_SIZE, 0, NULL, 0, &steps);
	snprintf(want, sizeof(want), "@@CRC 0012 %08x us=", crc);
	CHECK(!strncmp(r, want, strlen(want)) && steps == UPD_SLOT_SIZE / 4096U,
	      "whole slot CRC in %u steps of 4 KiB: %s", steps, r);
	CHECK(!strcmp(sxfer(UPD_SWITCH, 19, 0, 0, crc ^ 1, NULL, 0, 0), "@@NAK 0013 badcrc\n"),
	      "SWITCH with the wrong CRC");
	r = sxfer(UPD_WRITE, 20, 0x20000, 256, 0, data, 256, 0);
	CHECK(!strncmp(r, "@@ACK 0014", 10), "WRITE after the CRC: %s", r);
	CHECK(!strcmp(sxfer(UPD_SWITCH, 21, 0, 0, crc, NULL, 0, 0), "@@NAK 0015 nocrc\n"),
	      "SWITCH after a change since the CRC");
	crc = ref_crc32(flash + INACTIVE, UPD_SLOT_SIZE);
	sxfer(UPD_CRC, 22, 0, UPD_SLOT_SIZE, 0, NULL, 0, 0);
	hs_switch_reply = UPD_R_TABLE;
	CHECK(!strcmp(sxfer(UPD_SWITCH, 23, 0, 0, crc, NULL, 0, 0), "@@NAK 0017 table\n") &&
	      hs_switches == 1 && !ss.switched, "SWITCH whose table swap fails");
	hs_switch_reply = 0;
	r = sxfer(UPD_SWITCH, 24, 0, 0, crc, NULL, 0, &steps);
	CHECK(!strcmp(r, "@@ACK 0018\n") && hs_switches == 2 && ss.switched && steps == 1,
	      "SWITCH accepted: %s, switched %u", r, ss.switched);

	/* bytes while a frame is worked on are dropped; the gap timeout */
	step_open(INACTIVE);
	take();
	{
		size_t n = frame(fb, UPD_ERASE, 1, 0x40000, 0x2000, 0, NULL, 0);
		size_t m = frame(fb + n, UPD_PING, 2, 0, 0, 0, NULL, 0);

		upds_rx(&ss, fb, (uint32_t)(n + m), now);
		CHECK(upds_busy(&ss) && ss.busy_drops == m, "the PING behind an ERASE is dropped (%u)",
		      ss.busy_drops);
		while (upds_busy(&ss))
			upds_step(&ss, now += 1000);
		r = take();
		CHECK(!strncmp(r, "@@ACK 0001", 10) && !strstr(r, "0002"), "only the ERASE answered: %s",
		      r);
		n = frame(fb, UPD_PING, 3, 0, 0, 0, NULL, 0);
		upds_rx(&ss, fb, 10, now);
		upds_step(&ss, now + UPDS_GAP_US - 1);
		CHECK(ss.u.n == 10, "partial frame kept within the gap");
		upds_step(&ss, now + UPDS_GAP_US + 1);
		CHECK(ss.u.n == 0 && ss.u.st.timeouts == 1, "partial frame dropped after the gap");
		now += UPDS_GAP_US + 1;
		upds_rx(&ss, fb, (uint32_t)n, now);
		r = take();
		CHECK(!strncmp(r, "@@ACK 0003", 10), "frame after a timeout: %s", r);
	}
	/* flags, unknown type, ABORT on an unchanged link (no reboot) */
	step_open(INACTIVE);
	take();
	frame(fb, UPD_PING, 1, 0, 0, 0, NULL, 0);
	fb[5] = 1;
	{
		uint32_t c = ref_crc32(fb, 20);

		memcpy(fb + 20, &c, 4);
	}
	upds_rx(&ss, fb, 24, now);
	CHECK(!strcmp(take(), "@@NAK 0001 flags\n"), "flags != 0");
	CHECK(!strcmp(sxfer(0x40, 2, 0, 0, 0, NULL, 0, 0), "@@NAK 0002 type\n"), "unknown type");
	reboots = 0;
	CHECK(!strcmp(sxfer(UPD_ABORT, 3, 0, 0, 0, NULL, 0, 0), "@@ACK 0003\n") && !reboots,
	      "ABORT on an unchanged link: ACK, no reboot");
	/* the change note refused (the running build is on trial): nothing changes */
	hs_note_reply = UPD_R_TRIAL;
	e0 = hs_erases;
	r = sxfer(UPD_ERASE, 4, 0, 0x1000, 0, NULL, 0, &steps);
	CHECK(!strcmp(r, "@@NAK 0004 trial\n") && hs_erases == e0 && !ss.u.dirty && steps == 1,
	      "ERASE while on trial: %s, no erase", r);
	r = sxfer(UPD_WRITE, 5, 0x50000, 256, 0, data, 256, 0);
	CHECK(!strcmp(r, "@@NAK 0005 trial\n") && !ss.u.dirty, "WRITE while on trial: %s", r);
	hs_note_reply = 0;
	/* a build id longer than the READY line's buffer: cut, nothing after the buffer touched */
	{
		static const char longid[] = "x0123456789abcdef0123456789abcdef0123456789abcdef0123456789abcdef"
					     "0123456789abcdef";

		memset(&ss, 0, sizeof(ss));
		ss.u.st.rx = 0x5A5A5A5A;
		upds_open(&ss, (uint8_t *)sbuf, (uint8_t *)spage, longid, INACTIVE, RUNNING);
		r = take();
		CHECK(strlen(r) == sizeof(ss.u.tmp) && !strncmp(r, "@@READY v2 slot=009e0000", 24) &&
		      strstr(r, "build=x0123") && ss.u.tmp[sizeof(ss.u.tmp) - 1] == 0 && ss.u.st.rx == 0,
		      "READY with an 81 character build id: cut to %zu characters (line %zu)",
		      sizeof(ss.u.tmp) - 1, strlen(r));
	}
	/* no inactive slot */
	step_open(0);
	r = take();
	CHECK(!strcmp(r, "@@READY v2 slot=00000000 running=007a0000 size=000df000 page=4096 "
		      "build=unit-test\n"), "READY without an inactive slot: %s", r);
	CHECK(!strcmp(sxfer(UPD_ERASE, 1, 0, 0x1000, 0, NULL, 0, 0), "@@NAK 0001 noslot\n"),
	      "ERASE without an inactive slot");
	CHECK(!strcmp(sxfer(UPD_SWITCH, 2, 0, 0, 0, NULL, 0, 0), "@@NAK 0002 noslot\n"),
	      "SWITCH without an inactive slot");
	CHECK(!hs_bad && outside_inactive_unchanged(), "nothing outside the inactive slot changed");
}

/* plan 14: the jobs of upds_hal_job and the stock slot target */
static void test_jobs(void)
{
	static uint8_t data[4096];
	const char *r;
	char want[128];
	uint32_t i, steps, crc, w0, e0, n0;

	printf("Bluetooth step engine, plan 14 jobs and the stock slot target\n");
	memcpy(flash, golden, FLASH_SIZE);
	step_open(INACTIVE);
	take();
	/* LAYOUT: three steps of MORE, then the fields after the ACK */
	hj_calls = hj_first = 0;
	hj_steps = 3;
	hj_reply = UPD_R_OK;
	hj_text = "slot=006c0000 holds=stock crc=705f562a ff=0 id=PROGV1.0.0.8";
	r = sxfer(UPD_LAYOUT, 1, UPD_ITEM_SLOT, 0, 0, NULL, 0, &steps);
	CHECK(!strcmp(r, "@@ACK 0001 slot=006c0000 holds=stock crc=705f562a ff=0 id=PROGV1.0.0.8\n"),
	      "LAYOUT reply with the fields: %s", r);
	CHECK(hj_calls == 4 && hj_first == 1 && steps == 4 && hj_type == UPD_LAYOUT &&
	      hj_arg == UPD_ITEM_SLOT, "the job called once per step, first once, off as the item "
	      "(calls %u, steps %u)", hj_calls, steps);
	CHECK(ss.last_type == UPD_LAYOUT && ss.last_r == UPD_R_OK, "the last frame kept");
	r = sxfer(UPD_LAYOUT, 1, UPD_ITEM_SLOT, 0, 0, NULL, 0, &steps);
	CHECK(!strncmp(r, "@@ACK 0001 slot=006c0000", 24) && hj_calls == 4 && steps == 0,
	      "a repeated LAYOUT is answered from the cache with its fields: %s", r);
	/* a refusal with fields; SETUP; the normal build's answer to a helper op */
	hj_reply = UPD_R_TABLE;
	hj_text = "why=done";
	CHECK(!strcmp(sxfer(UPD_SETUP, 2, 0, 0, 0, NULL, 0, 0), "@@NAK 0002 table why=done\n") &&
	      hj_type == UPD_SETUP, "SETUP refused: NAK with why");
	hj_text = 0;
	for (i = UPD_TARGET; i <= UPD_BACK; i++) {
		hj_reply = UPD_R_MAINT;
		snprintf(want, sizeof(want), "@@NAK %04x maint\n", 3 + i);
		r = sxfer(i, 3 + i, 0, 0, UPD_TGT_STOCK, NULL, 0, 0);
		CHECK(!strcmp(r, want) && !ss.switched && !ss.target, "type %u refused (maint): %s", i, r);
	}
	CHECK(!hs_stock_ok && !ss.u.dirty, "nothing changed by the refusals");
	/* a long text is cut at the reply buffer */
	hj_reply = UPD_R_OK;
	hj_text = "aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa";
	r = sxfer(UPD_LAYOUT, 0x20, 0, 0, 0, NULL, 0, 0);
	CHECK(strlen(r) == 11 + UPDS_TEXT && r[10 + UPDS_TEXT] == '\n',
	      "a text longer than the job's buffer is cut (%zu)", strlen(r));
	hj_text = 0;

	/* TARGET 1: ERASE, WRITE and CRC go to the stock slot, no note */
	n0 = hs_notes;
	r = sxfer(UPD_TARGET, 0x30, 0, 0, UPD_TGT_STOCK, NULL, 0, 0);
	CHECK(!strcmp(r, "@@ACK 0030\n") && ss.target == UPD_SLOT_STOCK && hs_stock_ok &&
	      hj_arg == UPD_TGT_STOCK, "TARGET 1 accepted: %s", r);
	e0 = hs_erases;
	r = sxfer(UPD_ERASE, 0x31, 0, 0x2000, 0, NULL, 0, &steps);
	CHECK(!strncmp(r, "@@ACK 0031", 10) && hs_erases - e0 == 2 && hs_notes == n0 &&
	      flash[UPD_SLOT_STOCK] == 0xFF && flash[UPD_SLOT_STOCK + 0x1FFF] == 0xFF &&
	      flash[INACTIVE] == golden[INACTIVE], "ERASE in the stock slot, no change note (%s)", r);
	for (i = 0; i < sizeof(data); i++)
		data[i] = (uint8_t)(i * 11 + 1);
	memcpy(data, UPD_STOCK_ID, UPD_STOCK_ID_LEN);
	w0 = hs_writes;
	r = sxfer(UPD_WRITE, 0x32, 0, 4096, 0, data, 4096, 0);
	CHECK(!strncmp(r, "@@ACK 0032", 10) && !memcmp(flash + UPD_SLOT_STOCK, data, 4096) &&
	      hs_writes - w0 == 16, "WRITE with the stock id at offset 0: %s", r);
	data[3] ^= 1;
	w0 = hs_writes;
	r = sxfer(UPD_WRITE, 0x33, 0, 256, 0, data, 256, 0);
	CHECK(!strcmp(r, "@@NAK 0033 stock\n") && hs_writes == w0,
	      "WRITE at offset 0 without the stock id refused before any write: %s", r);
	data[3] ^= 1;
	/* the page of UPD_STOCK_LEN: bytes from it must be 0xFF */
	memset(data, 0x5A, sizeof(data));
	sxfer(UPD_ERASE, 0x34, 0xD2000, 0x1000, 0, NULL, 0, 0);
	r = sxfer(UPD_WRITE, 0x35, 0xD2600, 256, 0, data, 256, 0);
	CHECK(!strcmp(r, "@@NAK 0035 stock\n") && hs_writes == w0, "WRITE with data after the stock "
	      "program's length refused: %s", r);
	memset(data + (UPD_STOCK_LEN - 0xD2600), 0xFF, 256 - (UPD_STOCK_LEN - 0xD2600));
	r = sxfer(UPD_WRITE, 0x36, 0xD2600, 256, 0, data, 256, 0);
	CHECK(!strncmp(r, "@@ACK 0036", 10) && flash[UPD_SLOT_STOCK + UPD_STOCK_LEN - 1] == 0x5A &&
	      flash[UPD_SLOT_STOCK + UPD_STOCK_LEN] == 0xFF, "WRITE ending at the stock length: %s", r);
	memset(data, 0x00, 256);
	r = sxfer(UPD_WRITE, 0x37, 0xDE000, 256, 0, data, 256, 0);
	CHECK(!strcmp(r, "@@NAK 0037 stock\n"), "WRITE near the slot end refused: %s", r);
	memset(data, 0xFF, 256);
	sxfer(UPD_ERASE, 0x2f, 0xD3000, 0x1000, 0, NULL, 0, 0);
	r = sxfer(UPD_WRITE, 0x38, 0xD3000, 256, 0, data, 256, 0);
	CHECK(!strncmp(r, "@@ACK 0038", 10), "WRITE of 0xFF after the length: %s", r);
	/* a whole slot CRC of the stock slot never allows SWITCH */
	crc = ref_crc32(flash + UPD_SLOT_STOCK, UPD_SLOT_SIZE);
	r = sxfer(UPD_CRC, 0x39, 0, UPD_SLOT_SIZE, 0, NULL, 0, 0);
	snprintf(want, sizeof(want), "@@CRC 0039 %08x us=", crc);
	CHECK(!strncmp(r, want, strlen(want)) && !ss.u.crc_valid, "CRC of the stock slot: %s", r);
	n0 = hs_switches;
	CHECK(!strcmp(sxfer(UPD_SWITCH, 0x3a, 0, 0, crc, NULL, 0, 0), "@@NAK 003a nocrc\n") &&
	      hs_switches == n0, "SWITCH after a CRC of the stock slot: nocrc");
	n0 = hs_notes;
	CHECK(!strcmp(sxfer(UPD_ABORT, 0x3b, 0, 0, 0, NULL, 0, 0), "@@NAK 003b dirty\n"),
	      "ABORT after a stock slot write: dirty");
	/* TARGET 0: the inactive slot again (and its note before the first change) */
	r = sxfer(UPD_TARGET, 0x3c, 0, 0, UPD_TGT_INACTIVE, NULL, 0, 0);
	CHECK(!strcmp(r, "@@ACK 003c\n") && !ss.target && !hs_stock_ok, "TARGET 0: %s", r);
	e0 = hs_erases;
	r = sxfer(UPD_ERASE, 0x3d, 0, 0x1000, 0, NULL, 0, 0);
	CHECK(!strncmp(r, "@@ACK 003d", 10) && hs_notes == n0 + 1 && hs_erases - e0 == 1 &&
	      flash[INACTIVE] == 0xFF, "ERASE of the inactive slot again, after its note: %s", r);
	/* a CRC of the inactive slot taken while the stock target was set, then TARGET: invalid */
	crc = ref_crc32(flash + INACTIVE, UPD_SLOT_SIZE);
	sxfer(UPD_CRC, 0x3e, 0, UPD_SLOT_SIZE, 0, NULL, 0, 0);
	CHECK(ss.u.crc_valid, "whole inactive slot CRC valid");
	hj_reply = UPD_R_RUNNING;
	r = sxfer(UPD_TARGET, 0x3f, 0, 0, UPD_TGT_STOCK, NULL, 0, 0);
	CHECK(!strcmp(r, "@@NAK 003f running\n") && !ss.target && ss.u.crc_valid,
	      "TARGET refused: nothing changes: %s", r);
	hj_reply = UPD_R_OK;
	sxfer(UPD_TARGET, 0x40, 0, 0, UPD_TGT_INACTIVE, NULL, 0, 0);
	CHECK(!ss.u.crc_valid, "a TARGET that worked drops the whole slot CRC");
	/* RELOCATE and BACK set switched (the caller reboots), a refusal does not */
	hj_reply = UPD_R_CONTENT;
	hj_text = "holds=other crc=12345678";
	r = sxfer(UPD_RELOCATE, 0x41, 0, 0, 0, NULL, 0, 0);
	CHECK(!strcmp(r, "@@NAK 0041 content holds=other crc=12345678\n") && !ss.switched,
	      "RELOCATE refused: %s", r);
	hj_reply = UPD_R_OK;
	hj_text = "crc=0badcafe";
	hj_steps = 5;
	r = sxfer(UPD_RELOCATE, 0x42, 0, 0, 0, NULL, 0, &steps);
	CHECK(!strcmp(r, "@@ACK 0042 crc=0badcafe\n") && ss.switched && steps == 6,
	      "RELOCATE done: %s, switched", r);
	step_open(INACTIVE);
	take();
	hj_text = 0;
	r = sxfer(UPD_BACK, 1, 0, 0, 0, NULL, 0, 0);
	CHECK(!strcmp(r, "@@ACK 0001\n") && ss.switched && ss.last_type == UPD_BACK, "BACK done: %s", r);
	/* bytes arriving while a job runs are dropped as for the other frames */
	step_open(INACTIVE);
	take();
	hj_steps = 2;
	{
		size_t n = frame(fb, UPD_STOCK, 1, 0, 0, 0, NULL, 0);
		size_t m = frame(fb + n, UPD_PING, 2, 0, 0, 0, NULL, 0);

		upds_rx(&ss, fb, (uint32_t)(n + m), now);
		CHECK(upds_busy(&ss) && ss.busy_drops == m, "a PING behind a STOCK job is dropped");
		while (upds_busy(&ss))
			upds_step(&ss, now += 1000);
		r = take();
		CHECK(!strcmp(r, "@@ACK 0001\n"), "only the job answered: %s", r);
	}
	hs_stock_ok = 0;
	CHECK(!hs_bad, "no flash call outside the slots the fake allowed");
}

/* every byte outside the VOICE region and the inactive slot as in golden */
static uint32_t outside_voice_unchanged(void)
{
	uint32_t ve = UPD_VOICE_START + UPD_VOICE_SIZE;

	return !memcmp(flash, golden, UPD_VOICE_START) &&
	       !memcmp(flash + ve, golden + ve, INACTIVE - ve) &&
	       !memcmp(flash + INACTIVE + UPD_SLOT_SIZE, golden + INACTIVE + UPD_SLOT_SIZE,
		       FLASH_SIZE - INACTIVE - UPD_SLOT_SIZE);
}

/* plan 15: TARGET 2 with the VOICE header, the VOICE region target, the VOICE job */
static void test_voice(void)
{
	static uint8_t head[4096], data[4096];
	const char *r;
	char want[128];
	uint32_t i, steps, e0, w0, n0, c0, crc;

	printf("Bluetooth step engine, plan 15: TARGET 2 and the VOICE region\n");
	memcpy(flash, golden, FLASH_SIZE);
	hs_bad = 0;
	step_open(INACTIVE);
	take();
	for (i = 0; i < sizeof(head); i++)
		head[i] = (uint8_t)(i * 13 + 5);
	for (i = 0; i < sizeof(data); i++)
		data[i] = (uint8_t)(i * 3 + 1);
	/* the length must be the header's: refused before the check */
	c0 = hv_calls;
	e0 = hs_erases;
	w0 = hs_writes;
	r = sxfer(UPD_TARGET, 1, 0, 0, UPD_TGT_VOICE, NULL, 0, 0);
	CHECK(!strcmp(r, "@@NAK 0001 len\n") && hv_calls == c0 && !ss.target,
	      "TARGET 2 without the header: len, not checked: %s", r);
	r = sxfer(UPD_TARGET, 2, 0, 0x200, UPD_TGT_VOICE, head, 0x200, 0);
	CHECK(!strcmp(r, "@@NAK 0002 len\n") && hv_calls == c0 && !ss.target,
	      "TARGET 2 with half a header: len: %s", r);
	r = sxfer(UPD_TARGET, 3, 0, 0x1000, UPD_TGT_VOICE, head, 0x1000, 0);
	CHECK(!strcmp(r, "@@NAK 0003 len\n") && hv_calls == c0 && !ss.target,
	      "TARGET 2 with 4 KiB: len: %s", r);
	/* the normal build (maint) and a bad header (voice): nothing changes */
	hv_reply = UPD_R_MAINT;
	hj_text = 0;
	r = sxfer(UPD_TARGET, 4, 0, UPD_VOICE_HEAD, UPD_TGT_VOICE, head, UPD_VOICE_HEAD, 0);
	CHECK(!strcmp(r, "@@NAK 0004 maint\n") && hv_calls == c0 + 1 && hv_len == UPD_VOICE_HEAD &&
	      !memcmp(hv_head, head, UPD_VOICE_HEAD) && !ss.target, "TARGET 2, normal build: maint, "
	      "the check got the payload: %s", r);
	hv_reply = UPD_R_VOICE;
	hj_text = "why=index code=-2";
	r = sxfer(UPD_TARGET, 5, 0, UPD_VOICE_HEAD, UPD_TGT_VOICE, head, UPD_VOICE_HEAD, 0);
	CHECK(!strcmp(r, "@@NAK 0005 voice why=index code=-2\n") && !ss.target,
	      "TARGET 2 with a bad header: voice and why: %s", r);
	CHECK(!hs_voice_ok && hs_erases + hs_writes == e0 + w0, "the refusals changed nothing");
	n0 = hs_notes;
	/* accepted: the target is the VOICE region */
	hv_reply = UPD_R_OK;
	hj_text = "sounds=6 default=5 list=tbxs length=3000000 sum=12345678";
	r = sxfer(UPD_TARGET, 1, 0, UPD_VOICE_HEAD, UPD_TGT_VOICE, head, UPD_VOICE_HEAD, &steps);
	CHECK(!strcmp(r, "@@ACK 0001 sounds=6 default=5 list=tbxs length=3000000 sum=12345678\n") &&
	      ss.target == UPD_VOICE_START && !memcmp(hv_head, head, UPD_VOICE_HEAD) && steps == 1 &&
	      !ss.u.crc_valid, "TARGET 2 accepted: %s", r);
	hj_text = 0;
	CHECK(hs_erases == e0 && hs_writes == w0, "TARGET 2 changed nothing in the flash");
	/* ERASE: both ends of the region, beyond the slot size, no change note */
	r = sxfer(UPD_ERASE, 2, 0, 0x2000, 0, NULL, 0, &steps);
	CHECK(!strncmp(r, "@@ACK 0002", 10) && hs_erases - e0 == 2 && steps == 2 && hs_notes == n0 &&
	      flash[UPD_VOICE_START] == 0xFF && flash[UPD_VOICE_START + 0x1FFF] == 0xFF &&
	      flash[UPD_VOICE_START - 1] == golden[UPD_VOICE_START - 1],
	      "ERASE at the region's start, no change note: %s", r);
	r = sxfer(UPD_ERASE, 3, UPD_VOICE_SIZE - 0x1000, 0x1000, 0, NULL, 0, 0);
	CHECK(!strncmp(r, "@@ACK 0003", 10) && flash[UPD_VOICE_START + UPD_VOICE_SIZE - 1] == 0xFF &&
	      flash[UPD_VOICE_START + UPD_VOICE_SIZE] == golden[UPD_VOICE_START + UPD_VOICE_SIZE],
	      "ERASE of the region's last sector: %s", r);
	r = sxfer(UPD_ERASE, 4, 0x200000, 0x1000, 0, NULL, 0, 0);
	CHECK(!strncmp(r, "@@ACK 0004", 10) && flash[UPD_VOICE_START + 0x200000] == 0xFF,
	      "ERASE beyond the slot size, inside the region: %s", r);
	e0 = hs_erases;
	CHECK(!strcmp(sxfer(UPD_ERASE, 5, UPD_VOICE_SIZE, 0x1000, 0, NULL, 0, 0), "@@NAK 0005 bounds\n") &&
	      !strcmp(sxfer(UPD_ERASE, 6, UPD_VOICE_SIZE - 0x1000, 0x2000, 0, NULL, 0, 0),
		      "@@NAK 0006 bounds\n") &&
	      !strcmp(sxfer(UPD_ERASE, 7, 0xFFFFF000U, 0x2000, 0, NULL, 0, 0), "@@NAK 0007 bounds\n") &&
	      hs_erases == e0, "ERASE past the region's end or wrapping: bounds, no erase");
	/* no WRITE below the header's end: the unit's commit writes the header (review M1) */
	w0 = hs_writes;
	r = sxfer(UPD_WRITE, 8, 0, 4096, 0, head, 4096, 0);
	CHECK(!strcmp(r, "@@NAK 0008 voice\n") && hs_writes == w0 && flash[UPD_VOICE_START] == 0xFF,
	      "WRITE of exactly the checked header: voice, nothing written: %s", r);
	r = sxfer(UPD_WRITE, 9, 0, 0x300, 0, head, 0x300, 0);
	CHECK(!strcmp(r, "@@NAK 0009 voice\n") && hs_writes == w0, "WRITE of part of the header: voice: %s", r);
	r = sxfer(UPD_WRITE, 10, 0x300, 0x100, 0, head + 0x300, 0x100, 0);
	CHECK(!strcmp(r, "@@NAK 000a voice\n") && hs_writes == w0,
	      "WRITE of the header's last page: voice: %s", r);
	r = sxfer(UPD_WRITE, 11, 0x400, 0xC00, 0, data + 0x400, 0xC00, 0);
	CHECK(!strncmp(r, "@@ACK 000b", 10) && hs_writes - w0 == 12 && flash[UPD_VOICE_START + 0x3FF] == 0xFF &&
	      !memcmp(flash + UPD_VOICE_START + 0x400, data + 0x400, 0xC00),
	      "WRITE of sector 0's data pages (0x400, 0xC00), the header pages left blank: %s", r);
	r = sxfer(UPD_WRITE, 12, 0x1000, 4096, 0, data, 4096, 0);
	CHECK(!strncmp(r, "@@ACK 000c", 10) && !memcmp(flash + UPD_VOICE_START + 0x1000, data, 4096),
	      "WRITE after the header, any data: %s", r);
	r = sxfer(UPD_WRITE, 13, 0x400, 256, 0, data, 256, 0);
	CHECK(!strcmp(r, "@@NAK 000d notblank\n"), "WRITE over data: notblank: %s", r);
	r = sxfer(UPD_WRITE, 14, UPD_VOICE_SIZE - 256, 256, 0, data, 256, 0);
	CHECK(!strncmp(r, "@@ACK 000e", 10) &&
	      !memcmp(flash + UPD_VOICE_START + UPD_VOICE_SIZE - 256, data, 256),
	      "WRITE of the region's last page: %s", r);
	w0 = hs_writes;
	CHECK(!strcmp(sxfer(UPD_WRITE, 15, UPD_VOICE_SIZE, 256, 0, data, 256, 0), "@@NAK 000f bounds\n") &&
	      !strcmp(sxfer(UPD_WRITE, 16, UPD_VOICE_SIZE - 256, 512, 0, data, 512, 0),
		      "@@NAK 0010 bounds\n") && hs_writes == w0, "WRITE past the region's end: bounds");
	CHECK(hs_notes == n0, "no change note for the VOICE region");
	/* a whole region CRC: 4 KiB per step, never a CRC for SWITCH */
	crc = ref_crc32(flash + UPD_VOICE_START, UPD_VOICE_SIZE);
	r = sxfer(UPD_CRC, 17, 0, UPD_VOICE_SIZE, 0, NULL, 0, &steps);
	snprintf(want, sizeof(want), "@@CRC 0011 %08x us=", crc);
	CHECK(!strncmp(r, want, strlen(want)) && steps == UPD_VOICE_SIZE / 4096U && !ss.u.crc_valid,
	      "CRC of the whole region in %u steps: %s", steps, r);
	CHECK(!strcmp(sxfer(UPD_CRC, 18, 0, UPD_VOICE_SIZE + 256, 0, NULL, 0, 0), "@@NAK 0012 bounds\n"),
	      "CRC past the region: bounds");
	c0 = hs_switches;
	CHECK(!strcmp(sxfer(UPD_SWITCH, 19, 0, 0, crc, NULL, 0, 0), "@@NAK 0013 nocrc\n") &&
	      hs_switches == c0, "SWITCH after a CRC of the VOICE region: nocrc");
	/* the VOICE job, check (arg 0) and commit (arg 1): its arg, fields, a refusal */
	hj_reply = UPD_R_OK;
	hj_steps = 4;
	hj_calls = 0;
	hj_text = "sounds=6 default=5 list=tbxs length=3000000 sum=12345678";
	r = sxfer(UPD_VOICE, 20, 0, 0, UPD_VOICE_CHECK, NULL, 0, &steps);
	CHECK(!strcmp(r, "@@ACK 0014 sounds=6 default=5 list=tbxs length=3000000 sum=12345678\n") &&
	      hj_type == UPD_VOICE && hj_arg == UPD_VOICE_CHECK && hj_calls == 5 && steps == 5 &&
	      !ss.switched, "VOICE check: %s", r);
	hj_text = "sounds=6 default=5 list=tbxs length=3000000 sum=12345678 head=written";
	r = sxfer(UPD_VOICE, 0x30, 0, 0, UPD_VOICE_COMMIT, NULL, 0, 0);
	CHECK(!strcmp(r, "@@ACK 0030 sounds=6 default=5 list=tbxs length=3000000 sum=12345678 head=written\n") &&
	      hj_arg == UPD_VOICE_COMMIT, "VOICE commit after TARGET 2: goes to the job with arg 1: %s", r);
	hj_reply = UPD_R_VOICE;
	hj_text = "why=sum sum=12345679 stored=12345678";
	r = sxfer(UPD_VOICE, 21, 0, 0, UPD_VOICE_COMMIT, NULL, 0, 0);
	CHECK(!strcmp(r, "@@NAK 0015 voice why=sum sum=12345679 stored=12345678\n"),
	      "VOICE commit refused: %s", r);
	hj_reply = UPD_R_OK;
	hj_text = 0;
	/* a refused TARGET fails closed: the inactive slot is the target again */
	hv_reply = UPD_R_VOICE;
	r = sxfer(UPD_TARGET, 22, 0, UPD_VOICE_HEAD, UPD_TGT_VOICE, data, UPD_VOICE_HEAD, 0);
	CHECK(!strcmp(r, "@@NAK 0016 voice\n") && !ss.target && !hs_voice_ok,
	      "a refused TARGET 2 after a good one: the target back at the inactive slot: %s", r);
	hv_reply = UPD_R_OK;
	c0 = hj_calls;
	r = sxfer(UPD_VOICE, 0x31, 0, 0, UPD_VOICE_COMMIT, NULL, 0, 0);
	CHECK(!strcmp(r, "@@NAK 0031 voice\n") && hj_calls == c0,
	      "a commit without TARGET 2 on the link: voice, the job not called: %s", r);
	w0 = hs_writes;
	r = sxfer(UPD_WRITE, 0x32, 0x1000, 256, 0, data, 256, 0);
	CHECK(!strcmp(r, "@@NAK 0032 notblank\n") && hs_writes == w0, "a WRITE goes to the inactive "
	      "slot again (its data there: notblank): %s", r);
	CHECK(!memcmp(flash + UPD_VOICE_START + 0x1000, data, 4096), "... not to VOICE");
	r = sxfer(UPD_TARGET, 0x33, 0, UPD_VOICE_HEAD, UPD_TGT_VOICE, head, UPD_VOICE_HEAD, 0);
	CHECK(!strncmp(r, "@@ACK 0033", 10) && ss.target == UPD_VOICE_START, "TARGET 2 again: %s", r);
	hj_reply = UPD_R_RUNNING;
	r = sxfer(UPD_TARGET, 0x34, 0, 0, UPD_TGT_STOCK, NULL, 0, 0);
	CHECK(!strcmp(r, "@@NAK 0034 running\n") && !ss.target, "a refused TARGET 1 after TARGET 2: "
	      "the inactive slot: %s", r);
	hj_reply = UPD_R_OK;
	r = sxfer(UPD_TARGET, 0x35, 0, 0x200, UPD_TGT_VOICE, head, 0x200, 0);
	CHECK(!strcmp(r, "@@NAK 0035 len\n") && !ss.target, "TARGET 2 with half a header: len, the "
	      "inactive slot: %s", r);
	r = sxfer(UPD_TARGET, 23, 0, 0, UPD_TGT_INACTIVE, NULL, 0, 0);
	CHECK(!strcmp(r, "@@ACK 0017\n") && !ss.target && !hs_voice_ok, "TARGET 0: %s", r);
	r = sxfer(UPD_ERASE, 24, UPD_SLOT_SIZE, 0x1000, 0, NULL, 0, 0);
	CHECK(!strcmp(r, "@@NAK 0018 bounds\n"), "back at the inactive slot: its size bounds again: %s", r);
	CHECK(!hs_bad && outside_voice_unchanged(), "nothing outside the VOICE region changed, no flash "
	      "call outside it");
}

int main(void)
{
	uint32_t i, x = 12345;

	flash = malloc(FLASH_SIZE);
	golden = malloc(FLASH_SIZE);
	if (!flash || !golden)
		return 2;
	for (i = 0; i < FLASH_SIZE; i++) {
		x = x * 1103515245U + 12345U;
		flash[i] = (uint8_t)(x >> 16);
	}
	memcpy(golden, flash, FLASH_SIZE);
	test_crc();
	test_line();
	slot = UPD_SLOT_A;
	test_frames();
	memcpy(flash, golden, FLASH_SIZE);
	slot = UPD_SLOT_B;
	test_frames();
	memcpy(flash, golden, FLASH_SIZE);
	test_noslot();
	test_step();
	test_jobs();
	test_voice();
	printf("host_upd_units: %d checks, %d failures\n", checks, failures);
	return failures ? 1 : 0;
}
