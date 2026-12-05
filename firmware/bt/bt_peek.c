/*
 * bt_peek.c: "@@TBX BT PEEK", the read only look at the baseband (plan 20),
 * from bt_cmd (bt_hci.c, BT=1 builds) or from cmd_handle in a CTRL=own build
 * (README "Own controller (plan 20 M2)"), where "the radio is on" means our
 * own controller has the baseband clock on (own_radio_on). Moved out of
 * bt_hci.c unchanged:
 *
 *   PEEK <addr> <nbytes> [W] [FORCE]  read only look at the baseband (hex addr,
 *           nbytes decimal or 0x hex, 2..512, W = 32 bit reads, default 16
 *           bit), inside 0x4F0000..0x4F0FFF (BB registers), 0x4F1000..0x4F1BFF
 *           (shared RAM) or 0x4F2000..0x4F23FF (RF registers), the whole
 *           range in one of them, aligned to the read width. One line per 16
 *           bytes, "@@BTPEEK <addr 6 hex> <value>..." with "----" or
 *           "--------" for a skipped unit and "abrt" or "abrtabrt" for a read
 *           that took a data abort; then "@@BTPEEKEND addr= n= w= clk=<0x4F0808,
 *           32 bit, hex or abort> us=<uptime low 32 bits, decimal> aborts=
 *           skips=". Skipped: 0x4F0140..0x4F017F (interrupt status, reads
 *           may clear events the controller needs) and 0x4F08A0..0x4F08A3
 *           (command register), and unless FORCE the RF registers
 *           0x4F2060..0x4F23FF (reading 0x4F2060 hangs the bus while no link
 *           is up; FORCE only with a link up, refused in CTRL=own builds). "@@ERR args BT", "@@ERR bt off"
 *           (the blocks hang the bus with the radio clock gated). Answered
 *           before the host's words, also while the host runs. Each line's
 *           reads sit in one critical section, so the controller's ISR
 *           cannot run between them.
 *
 * Arguments of %lu are cast to unsigned long: the same source runs on the
 * host (test/host_cmd.c, test/host_ctrl.c).
 */
#include "platform.h"
#include "bt.h"
#if CTRL_OWN
#include "ctrl.h"
#endif

#if BT || CTRL_OWN
#define RADIO_ON()      own_radio_on()	/* our controller: an OWN session or BTstack's (M4.2) */

#define UL(x) ((unsigned long)(x))

static int word(const char **s, const char *w)
{
	const char *p = *s;

	while (*w && *p == *w) {
		p++;
		w++;
	}
	if (*w || (*p && *p != ' '))
		return 0;
	while (*p == ' ')
		p++;
	*s = p;
	return 1;
}

static int hexdigit(char c)
{
	if (c >= '0' && c <= '9')
		return c - '0';
	if (c >= 'a' && c <= 'f')
		return c - 'a' + 10;
	if (c >= 'A' && c <= 'F')
		return c - 'A' + 10;
	return -1;
}

/* ---- PEEK ---------------------------------------------------------------------------------- */

#define PEEK_MAX        512U
#define PEEK_CLOCK      0x004F0808U

static const struct {
	uint32_t lo, hi;		/* [lo, hi) */
} peek_area[] = {
	{ 0x004F0000U, 0x004F1000U },
	{ 0x004F1000U, 0x004F1C00U },
	{ 0x004F2000U, 0x004F2400U },
};

/* a unit that overlaps the interrupt status block or the command register, or (unless forced)
 * the RF registers from 0x4F2060 up: on unit 1 a read of 0x4F2060 hangs the bus while no link is
 * up (after Reset with nothing running, and with inquiry and page scan on; 2026-11-15,
 * analysis/bt/ctrl/m1-emulator.md section 10) and the watchdog resets the unit */
static int peek_skip(uint32_t a, uint32_t w, int force)
{
	return (a < 0x004F0180U && a + w > 0x004F0140U) || (a < 0x004F08A4U && a + w > 0x004F08A0U) ||
	       (!force && a < 0x004F2400U && a + w > 0x004F2060U);
}

/* one word of the arguments: hex (optional 0x) when hex, else decimal or 0x hex */
static const char *peek_token(const char *s, int hex, uint32_t *v)
{
	uint32_t n = 0, k = 0;
	int d;

	if (s[0] == '0' && (s[1] == 'x' || s[1] == 'X') && hexdigit(s[2]) >= 0) {
		s += 2;
		hex = 1;
	}
	while ((d = hexdigit(*s)) >= 0 && d < (hex ? 16 : 10)) {
		if (++k > 8)
			return 0;
		n = n * (hex ? 16U : 10U) + (uint32_t)d;
		s++;
	}
	if (!k || (*s && *s != ' '))
		return 0;
	*v = n;
	while (*s == ' ')
		s++;
	return s;
}

static void do_peek(const char *s)
{
	uint32_t addr = 0, n = 0, w = 2, u, i, k, a, cnt, aborts = 0, skips = 0, saved, clk = 0;
	uint32_t val[8];
	uint8_t st[8];		/* 0 read, 1 skipped, 2 abort */
	char line[8 * 9 + 1];
	int ok = 0, clk_ok, force = 0;

	if ((s = peek_token(s, 1, &addr)) && (s = peek_token(s, 0, &n))) {
		if (word(&s, "W"))
			w = 4;
		if (word(&s, "FORCE"))
			force = 1;
#if CTRL_OWN
		/* our own controller (M2) never has a link up, so a forced read of the
		 * upper RF registers would always hang the bus: refused */
		if (force)
			n = 0;
#endif
		if (!*s && n >= w && n <= PEEK_MAX && !(addr & (w - 1)) && !(n & (w - 1))) {
			for (i = 0; i < sizeof(peek_area) / sizeof(peek_area[0]); i++)
				ok |= addr >= peek_area[i].lo && addr + n <= peek_area[i].hi;
		}
	}
	if (!ok) {
		log_bare("@@ERR args BT");
		return;
	}
	if (!RADIO_ON()) {
		log_bare("@@ERR bt off");
		return;
	}
	saved = crit_enter();
	clk_ok = (int)probe_read32(PEEK_CLOCK, &clk);
	crit_exit(saved);
	for (a = addr; a < addr + n; a += 16) {
		cnt = (addr + n - a < 16U ? addr + n - a : 16U) / w;
		saved = crit_enter();
		for (u = 0; u < cnt; u++) {
			uint32_t ua = a + u * w;

			val[u] = 0;
			if (peek_skip(ua, w, force))
				st[u] = 1;
			else
				st[u] = (w == 4 ? probe_read32(ua, &val[u]) : probe_read16(ua, &val[u])) ? 0 : 2;
		}
		crit_exit(saved);
		for (u = k = 0; u < cnt; u++) {
			if (st[u] == 1) {
				skips++;
				k += (uint32_t)fmt_snprintf(line + k, sizeof(line) - k, w == 4 ? " --------" : " ----");
			} else if (st[u] == 2) {
				aborts++;
				k += (uint32_t)fmt_snprintf(line + k, sizeof(line) - k, w == 4 ? " abrtabrt" : " abrt");
			} else {
				k += (uint32_t)fmt_snprintf(line + k, sizeof(line) - k, w == 4 ? " %08lx" : " %04lx",
							    UL(val[u]));
			}
		}
		log_bare("@@BTPEEK %06lx%s", UL(a), line);
		log_flush();
	}
	if (clk_ok)
		fmt_snprintf(line, sizeof(line), "%lx", UL(clk));
	else
		fmt_snprintf(line, sizeof(line), "abort");
	log_bare("@@BTPEEKEND addr=%lx n=%lu w=%lu clk=%s us=%lu aborts=%lu skips=%lu", UL(addr), UL(n),
		 UL(w), line, UL((uint32_t)uptime_us()), UL(aborts), UL(skips));
}

int bt_peek_cmd(const char *args)
{
	const char *s = args;

	if (!word(&s, "PEEK"))
		return 0;
	do_peek(s);
	return 1;
}
#endif
