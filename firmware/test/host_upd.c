/*
 * host_upd.c: the updater on the host, for the end to end test of
 * tools/update.py (firmware/test/check_updater.py).
 *
 *   host_upd <flash-in> <flash-out> [--corrupt N]... [--drop N]... [--slot A]
 *
 * Runs platform/updproto.c, the same protocol code the firmware runs from
 * RAM, against a simulated 16 MiB NOR flash loaded from flash-in (erase
 * sets 0xFF, programming can only clear bits) and a pseudo terminal in
 * place of UART0 (its path is printed as "PTY <path>" on stdout). Before
 * the magic line it behaves like the firmware's main loop: it logs a
 * heartbeat line now and then and ignores other bytes. The REBOOT or ABORT
 * reset writes the flash to flash-out and prints a boot log as the unit
 * would (stage 1 INIT, the banner with the build id found in the slot, the
 * self test summary), then exits 0.
 *
 * Faults on the link, counted over the bytes received in update mode
 * (1 = first byte after READY): --corrupt N flips bits of byte N, --drop N
 * loses byte N. --slot: the running slot the updater writes (default
 * 0x7A0000, slot A; plan 11: 0x9E0000 when slot B runs). Exit codes: 0 after a reset, 2 usage or I/O error, 3 no
 * magic line within 60 s, 4 a flash change outside the slot (also reported
 * by the protocol code's own checks, so this is a second line of defence).
 */
#define _GNU_SOURCE
#include <fcntl.h>
#include <poll.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <termios.h>
#include <time.h>
#include <unistd.h>

#include "updproto.h"

#define FLASH_SIZE (16U << 20)
#define MAX_FAULTS 16

static uint8_t *flash, *initial;
static const char *out_path;
static int pty;
static uint32_t rx_count;
static uint32_t corrupt_at[MAX_FAULTS], drop_at[MAX_FAULTS];
static int n_corrupt, n_drop;
static uint32_t n_erase64, n_erase4, n_write, n_read, bad_ops;
static char build[64];
static uint32_t slot = UPD_SLOT_A;	/* the running slot (updater.c's upd_slot) */

static uint32_t mono_us(void)
{
	struct timespec ts;

	clock_gettime(CLOCK_MONOTONIC, &ts);
	return (uint32_t)((uint64_t)ts.tv_sec * 1000000U + (uint64_t)ts.tv_nsec / 1000U);
}

/* The master is non blocking: heartbeat lines written before a client
 * opens the terminal must not fill the buffer and stop the simulator. A
 * line that cannot go out within 200 ms is dropped. */
static void put(const char *s)
{
	size_t n = strlen(s);
	int tries = 0;

	while (n && tries < 20) {
		struct pollfd p = { .fd = pty, .events = POLLOUT };
		ssize_t w = write(pty, s, n);

		if (w <= 0) {
			tries++;
			poll(&p, 1, 10);
			continue;
		}
		s += w;
		n -= (size_t)w;
	}
}

static int is_fault(const uint32_t *list, int n, uint32_t at)
{
	int i;

	for (i = 0; i < n; i++)
		if (list[i] == at)
			return 1;
	return 0;
}

/* ---- the updater's hardware functions ---------------------------------------- */

uint32_t upd_hal_rx(uint8_t *buf, uint32_t max)
{
	struct pollfd p = { .fd = pty, .events = POLLIN };
	uint8_t tmp[64];
	ssize_t r;
	uint32_t i, n = 0;

	if (max > sizeof(tmp))
		max = sizeof(tmp);
	if (poll(&p, 1, 1) <= 0 || !(p.revents & POLLIN))
		return 0;
	r = read(pty, tmp, max);
	if (r <= 0)
		return 0;
	for (i = 0; i < (uint32_t)r; i++) {
		rx_count++;
		if (is_fault(drop_at, n_drop, rx_count)) {
			fprintf(stderr, "sim: dropped byte %u\n", rx_count);
			continue;
		}
		if (is_fault(corrupt_at, n_corrupt, rx_count)) {
			fprintf(stderr, "sim: corrupted byte %u\n", rx_count);
			tmp[i] ^= 0x5A;
		}
		buf[n++] = tmp[i];
	}
	return n;
}

void upd_hal_tx_line(const char *line)
{
	put(line);
	put("\n");
}

uint32_t upd_hal_now_us(void)
{
	return mono_us();
}

void upd_hal_idle(void)
{
}

static int in_slot(uint32_t addr, uint32_t len)
{
	return addr >= slot && len <= UPD_SLOT_SIZE && addr - slot <= UPD_SLOT_SIZE - len;
}

uint32_t upd_hal_flash_read(uint32_t addr, void *buf, uint32_t len)
{
	n_read++;
	if ((addr | len) & (UPD_PAGE - 1) || addr > FLASH_SIZE || len > FLASH_SIZE - addr) {
		bad_ops++;
		return 0;
	}
	memcpy(buf, flash + addr, len);
	return 1;
}

uint32_t upd_hal_flash_write(uint32_t addr, const void *buf, uint32_t len)
{
	const uint8_t *p = buf;
	uint32_t i;

	n_write++;
	if (!in_slot(addr, len) || (addr | len) & (UPD_PAGE - 1)) {
		fprintf(stderr, "sim: FAIL write %#x+%#x outside the slot\n", addr, len);
		bad_ops++;
		return 0;
	}
	for (i = 0; i < len; i++)
		flash[addr + i] &= p[i];
	return 1;
}

uint32_t upd_hal_flash_erase(uint32_t addr, uint32_t size)
{
	if (!in_slot(addr, size) || (size != UPD_SECTOR && size != UPD_BLOCK) ||
	    addr & (size - 1)) {
		fprintf(stderr, "sim: FAIL erase %#x+%#x\n", addr, size);
		bad_ops++;
		return 0;
	}
	if (size == UPD_BLOCK)
		n_erase64++;
	else
		n_erase4++;
	memset(flash + addr, 0xFF, size);
	return 1;
}

/* build id from the image header at slot offset 0 */
static void slot_build(char *out, size_t n)
{
	static const char hdr[] = "TIMEBOX custom PROG ";
	const char *s = (const char *)flash + slot;
	size_t k = strlen(hdr), i;

	if (memcmp(s, hdr, k)) {
		snprintf(out, n, "?");
		return;
	}
	for (i = 0; i + 1 < n && s[k + i] && s[k + i] != ' ' && (unsigned char)s[k + i] < 127; i++)
		out[i] = s[k + i];
	out[i] = 0;
}

void upd_hal_reboot(void)
{
	FILE *f;
	char id[64], line[160];
	int outside_ok;

	usleep(20000);
	outside_ok = !memcmp(flash, initial, slot) &&
		     !memcmp(flash + slot + UPD_SLOT_SIZE, initial + slot + UPD_SLOT_SIZE,
			     FLASH_SIZE - slot - UPD_SLOT_SIZE);
	f = fopen(out_path, "wb");
	if (!f || fwrite(flash, 1, FLASH_SIZE, f) != FLASH_SIZE || fclose(f)) {
		fprintf(stderr, "sim: cannot write %s\n", out_path);
		exit(2);
	}
	fprintf(stderr, "sim: reset; erase 64 KiB %u, 4 KiB %u, page writes %u, reads %u, "
		"refused flash calls %u, outside the slot unchanged: %s\n", n_erase64, n_erase4,
		n_write, n_read, bad_ops, outside_ok ? "yes" : "NO");
	slot_build(id, sizeof(id));
	put("INIT000000a0\n");
	snprintf(line, sizeof(line), "[    0.000] TIMEBOX platform demo %s\n", id);
	put(line);
	put("[    0.150] selftest: start\n");
	put("[    3.400] selftest: 8 of 8 passed\n");
	usleep(500000);
	exit(outside_ok && !bad_ops ? 0 : 4);
}

/* ---- the firmware's main loop before the magic line ---------------------------- */

static uint32_t ubuf[(UPD_FRAME_MAX + 3) / 4], upage[UPD_PAGE / 4];

int main(int argc, char **argv)
{
	struct upd u;
	struct upd_line line = { 0 };
	struct termios t;
	FILE *f;
	char *name, msg[128];
	uint32_t start, last_hb, ignored = 0, before;
	uint8_t c;
	int i, slave;

	if (argc < 3) {
		fprintf(stderr, "usage: host_upd <flash-in> <flash-out> [--corrupt N] [--drop N] "
			"[--slot A]\n");
		return 2;
	}
	out_path = argv[2];
	for (i = 3; i + 1 < argc; i += 2) {
		if (!strcmp(argv[i], "--corrupt") && n_corrupt < MAX_FAULTS)
			corrupt_at[n_corrupt++] = (uint32_t)strtoul(argv[i + 1], NULL, 0);
		else if (!strcmp(argv[i], "--drop") && n_drop < MAX_FAULTS)
			drop_at[n_drop++] = (uint32_t)strtoul(argv[i + 1], NULL, 0);
		else if (!strcmp(argv[i], "--slot"))
			slot = (uint32_t)strtoul(argv[i + 1], NULL, 0);
		else {
			fprintf(stderr, "host_upd: bad option %s\n", argv[i]);
			return 2;
		}
	}
	flash = malloc(FLASH_SIZE);
	initial = malloc(FLASH_SIZE);
	f = fopen(argv[1], "rb");
	if (!flash || !initial || !f || fread(flash, 1, FLASH_SIZE, f) != FLASH_SIZE) {
		fprintf(stderr, "host_upd: cannot read 16 MiB from %s\n", argv[1]);
		return 2;
	}
	fclose(f);
	memcpy(initial, flash, FLASH_SIZE);
	slot_build(build, sizeof(build));

	pty = posix_openpt(O_RDWR | O_NOCTTY | O_NONBLOCK);
	if (pty < 0 || grantpt(pty) || unlockpt(pty) || !(name = ptsname(pty))) {
		perror("host_upd: pty");
		return 2;
	}
	/* raw slave side (no echo, no line editing); kept open so the master
	 * never sees a hang up between clients */
	slave = open(name, O_RDWR | O_NOCTTY);
	if (slave < 0 || tcgetattr(slave, &t)) {
		perror("host_upd: pty slave");
		return 2;
	}
	cfmakeraw(&t);
	tcsetattr(slave, TCSANOW, &t);
	printf("PTY %s\n", name);
	fflush(stdout);

	start = last_hb = mono_us();
	for (;;) {
		struct pollfd p = { .fd = pty, .events = POLLIN };
		uint32_t now = mono_us();

		if (now - start > 60000000U) {
			fprintf(stderr, "host_upd: no magic line in 60 s\n");
			return 3;
		}
		if (now - last_hb > 300000U) {
			last_hb = now;
			snprintf(msg, sizeof(msg), "[%5u.%03u] hb: up, upd rx ignored %u\n",
				 (now - start) / 1000000U, (now - start) / 1000U % 1000U, ignored);
			put(msg);
		}
		if (poll(&p, 1, 10) <= 0 || !(p.revents & POLLIN) || read(pty, &c, 1) != 1)
			continue;
		before = line.n;
		if (upd_line_feed(&line, c))
			break;
		if (line.n <= before)
			ignored += before + 1 - line.n;
	}
	put("[    9.999] upd: update request, entering update mode (simulated)\n");
	fprintf(stderr, "sim: magic line after %u ignored bytes, slot build %s\n", ignored, build);
	u.buf = (uint8_t *)ubuf;
	u.page = (uint8_t *)upage;
	u.build = build;
	u.erase_ok = 1;
	u.slot = slot;
	u.running = 0;
	u.defer = 0;
	upd_session(&u);
}
