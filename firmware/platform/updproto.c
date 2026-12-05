/*
 * updproto.c: the updater protocol (frame receiver, CRC32, commands and
 * replies), see updproto.h for the frame layout and firmware/README.md
 * "Updater" for the design.
 *
 * Runs from RAM on the target while the flash window is paused, so
 * everything here keeps to what check.py can prove for the .ramcode
 * section: no call or branch outside it (no memcpy, memset, division
 * helpers or switch tables from libgcc, hence if chains, shifts and
 * explicit loops), no literal pointing into the flash window (strings and
 * tables live in .ramdata, the CRC table and the buffers in .bss). Only
 * the upd_hal_* functions touch hardware.
 *
 * Safety rules enforced here, before any upd_hal_flash_* call:
 *   - a slot is set (u->slot, the running slot from updater.c); every
 *     range lies inside it [0, UPD_SLOT_SIZE), checked without overflow,
 *     and is aligned to the unit of its command;
 *   - WRITE only programs a range that reads back blank, then verifies it;
 *     ERASE verifies the range reads back as 0xFF;
 *   - REBOOT only if the last CRC covered the whole slot, was taken after
 *     the last ERASE / WRITE and equals the value the host sends; ABORT
 *     only if the slot was not changed in this session.
 */
#include "updproto.h"

#pragma GCC optimize("no-tree-loop-distribute-patterns", "no-jump-tables")

/* NAK reasons in UPD_R_* order, NUL separated (no pointer table: it would
 * need relocated pointers to strings, which ld would happily place in
 * flash). */
UPD_RAMDATA static char reasons[] =
	"ok\0crc\0len\0type\0bounds\0align\0flash\0verify\0notblank\0nocrc\0"
	"badcrc\0dirty\0patch\0flags\0noslot\0table\0trial\0image\0maint\0stock\0running\0"
	"content\0done\0voice";
UPD_RAMDATA static char magic_line[] = UPD_MAGIC_LINE;
UPD_RAMDATA static char frame_magic[] = "TBXF";
UPD_RAMDATA static char s_ack[] = "@@ACK ";
UPD_RAMDATA static char s_nak[] = "@@NAK ";
UPD_RAMDATA static char s_crc[] = "@@CRC ";
UPD_RAMDATA static char s_us[] = " us=";
UPD_RAMDATA static char s_ready[] = "@@READY v1 slot=";
UPD_RAMDATA static char s_ready2[] = "@@READY v2 slot=";
UPD_RAMDATA static char s_running[] = " running=";
UPD_RAMDATA static char s_size[] = " size=";
UPD_RAMDATA static char s_page[] = " page=4096 build=";
UPD_RAMDATA static char s_stats[] = " rx= junk= frames= crcerr= timeouts= dups= naks= eraseretries=";
UPD_RAMDATA static char hexdig[] = "0123456789abcdef";
UPD_RAMDATA static uint32_t pow10[] = {
	1000000000U, 100000000U, 10000000U, 1000000U, 100000U, 10000U,
	1000U, 100U, 10U, 1U
};

static uint32_t crc_tab[256];

/* ---- CRC32 ---------------------------------------------------------------- */

UPD_RAM void upd_crc_init(void)
{
	uint32_t i, k, c;

	for (i = 0; i < 256; i++) {
		c = i;
		for (k = 0; k < 8; k++)
			c = c & 1 ? 0xEDB88320U ^ (c >> 1) : c >> 1;
		crc_tab[i] = c;
	}
}

UPD_RAM uint32_t upd_crc32(uint32_t crc, const uint8_t *p, uint32_t n)
{
	crc = ~crc;
	while (n--)
		crc = crc_tab[(crc ^ *p++) & 0xFF] ^ (crc >> 8);
	return ~crc;
}

/* ---- magic line ------------------------------------------------------------ */

UPD_RAM uint32_t upd_line_feed(struct upd_line *l, uint8_t c)
{
	uint32_t n = l->n, k, j;

	if (c == (uint8_t)magic_line[n]) {
		if (++n == UPD_MAGIC_LEN) {
			l->n = 0;
			return 1;
		}
		l->n = n;
		return 0;
	}
	/* Mismatch: keep the longest prefix of the magic that ends with c
	 * (e.g. "@@@TBX..." still matches). The n bytes seen are magic[0..n). */
	for (k = n; k > 0; k--) {
		if ((uint8_t)magic_line[k - 1] != c)
			continue;
		for (j = 0; j + 1 < k; j++)
			if (magic_line[j] != magic_line[n - k + 1 + j])
				break;
		if (j + 1 >= k)
			break;
	}
	l->n = k;
	return 0;
}

/* ---- reply lines -------------------------------------------------------------- */

UPD_RAM static char *put_str(char *p, const char *s)
{
	while (*s)
		*p++ = *s++;
	*p = 0;
	return p;
}

UPD_RAM static char *put_hex(char *p, uint32_t v, uint32_t digits)
{
	uint32_t i;

	for (i = digits; i > 0; i--)
		*p++ = hexdig[v >> (4 * (i - 1)) & 0xF];
	*p = 0;
	return p;
}

/* Decimal by subtracting powers of ten (no division helper in RAM). */
UPD_RAM static char *put_dec(char *p, uint32_t v)
{
	uint32_t i, d, started = 0;

	for (i = 0; i < 10; i++) {
		d = 0;
		while (v >= pow10[i]) {
			v -= pow10[i];
			d++;
		}
		if (d || started || i == 9) {
			*p++ = (char)('0' + d);
			started = 1;
		}
	}
	*p = 0;
	return p;
}

UPD_RAM static const char *reason_name(uint32_t r)
{
	const char *s = reasons;

	while (r--) {
		while (*s)
			s++;
		s++;
	}
	return s;
}

/* " key=value" for each of the counters, keys taken from s_stats */
UPD_RAM static char *put_stats(char *p, const struct upd_stats *st)
{
	const char *k = s_stats;
	uint32_t v[8], i;

	v[0] = st->rx;
	v[1] = st->junk;
	v[2] = st->frames;
	v[3] = st->crc_errors;
	v[4] = st->timeouts;
	v[5] = st->dups;
	v[6] = st->naks;
	v[7] = st->erase_retries;

	for (i = 0; i < 8; i++) {
		while (*k != '=')
			*p++ = *k++;
		*p++ = *k++;
		p = put_dec(p, v[i]);
	}
	return p;
}

/* A reply line: sent at once, or in defer mode left for the caller */
UPD_RAM static void tx(struct upd *u, const char *line)
{
	if (u->defer)
		u->out = line;
	else
		upd_hal_tx_line(line);
}

UPD_RAM void upd_send_ready(struct upd *u)
{
	const char *b;
	char *p = u->tmp;

	p = put_str(p, u->running ? s_ready2 : s_ready);
	p = put_hex(p, u->slot, 8);
	if (u->running) {
		p = put_str(p, s_running);
		p = put_hex(p, u->running, 8);
	}
	p = put_str(p, s_size);
	p = put_hex(p, UPD_SLOT_SIZE, 8);
	p = put_str(p, s_page);
	/* the build id, cut at the buffer (build.sh refuses an id longer than
	 * 48 characters; the line before it is 72) */
	for (b = u->build; *b && p < u->tmp + sizeof(u->tmp) - 1; b++)
		*p++ = *b;
	*p = 0;
	tx(u, u->tmp);
}

/* ---- frame commands --------------------------------------------------------- */

UPD_RAM static uint32_t le32(const uint8_t *p)
{
	return (uint32_t)p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 |
	       (uint32_t)p[3] << 24;
}

/* [off, off + len) inside the slot, len > 0, without overflow */
UPD_RAM static uint32_t in_slot(uint32_t off, uint32_t len)
{
	return len != 0 && off <= UPD_SLOT_SIZE && len <= UPD_SLOT_SIZE - off;
}

UPD_RAM static uint32_t all_ff(const uint8_t *p, uint32_t n)
{
	const uint32_t *w = (const uint32_t *)(const void *)p;
	uint32_t i;

	for (i = 0; i < n / 4; i++)
		if (w[i] != 0xFFFFFFFFU)
			return 0;
	return 1;
}

UPD_RAM static uint32_t same(const uint8_t *a, const uint8_t *b, uint32_t n)
{
	uint32_t i;

	for (i = 0; i < n; i++)
		if (a[i] != b[i])
			return 0;
	return 1;
}

UPD_RAM static uint32_t cmd_erase(struct upd *u, uint32_t off, uint32_t len)
{
	uint8_t *data = u->buf + UPD_HDR;
	uint32_t a, end, size, i, k, flash;

	if (!u->slot)
		return UPD_R_NOSLOT;
	if (!in_slot(off, len))
		return UPD_R_BOUNDS;
	if ((off | len) & (UPD_SECTOR - 1))
		return UPD_R_ALIGN;
	if (!u->erase_ok)
		return UPD_R_PATCH;
	u->dirty = 1;
	u->crc_valid = 0;
	end = off + len;
	for (a = off; a < end; a += size) {
		flash = u->slot + a;
		size = !(flash & (UPD_BLOCK - 1)) && end - a >= UPD_BLOCK ?
			UPD_BLOCK : UPD_SECTOR;
		/* A failed erase is retried: if the flash was still busy (the
		 * stage 1 status poll gives up after 100,000 reads) the retry's
		 * commands are ignored by the chip and its poll waits for the
		 * first erase to finish. The read back decides. */
		for (k = 0; k < 3 && !upd_hal_flash_erase(flash, size); k++)
			upd_hal_idle();
		if (k == 3)
			return UPD_R_FLASH;
		u->st.erase_retries += k;
		for (i = 0; i < size; i += UPD_MAX_DATA) {
			upd_hal_idle();
			if (!upd_hal_flash_read(flash + i, data, UPD_MAX_DATA))
				return UPD_R_FLASH;
			if (!all_ff(data, UPD_MAX_DATA))
				return UPD_R_VERIFY;
		}
	}
	return UPD_R_OK;
}

UPD_RAM static uint32_t cmd_write(struct upd *u, uint32_t off, uint32_t len)
{
	const uint8_t *data = u->buf + UPD_HDR;
	uint32_t i, flash = u->slot + off;

	if (!u->slot)
		return UPD_R_NOSLOT;
	if (!len || len > UPD_MAX_DATA)
		return UPD_R_LEN;
	if (!in_slot(off, len))
		return UPD_R_BOUNDS;
	if ((off | len) & (UPD_PAGE - 1))
		return UPD_R_ALIGN;
	for (i = 0; i < len; i += UPD_PAGE) {
		if (!upd_hal_flash_read(flash + i, u->page, UPD_PAGE))
			return UPD_R_FLASH;
		if (!all_ff(u->page, UPD_PAGE))
			return UPD_R_NOTBLANK;
	}
	u->dirty = 1;
	u->crc_valid = 0;
	for (i = 0; i < len; i += UPD_PAGE) {
		if (all_ff(data + i, UPD_PAGE))
			continue;		/* erased already */
		upd_hal_idle();
		if (!upd_hal_flash_write(flash + i, data + i, UPD_PAGE))
			return UPD_R_FLASH;
	}
	for (i = 0; i < len; i += UPD_PAGE) {
		if (!upd_hal_flash_read(flash + i, u->page, UPD_PAGE))
			return UPD_R_FLASH;
		if (!same(u->page, data + i, UPD_PAGE))
			return UPD_R_VERIFY;
	}
	return UPD_R_OK;
}

UPD_RAM static uint32_t cmd_crc(struct upd *u, uint32_t off, uint32_t len,
				uint32_t *crc)
{
	uint8_t *data = u->buf + UPD_HDR;
	uint32_t i, n, c = 0;

	if (!u->slot)
		return UPD_R_NOSLOT;
	if (!in_slot(off, len))
		return UPD_R_BOUNDS;
	if ((off | len) & (UPD_PAGE - 1))
		return UPD_R_ALIGN;
	for (i = 0; i < len; i += n) {
		n = len - i < UPD_MAX_DATA ? len - i : UPD_MAX_DATA;
		upd_hal_idle();
		if (!upd_hal_flash_read(u->slot + off + i, data, n))
			return UPD_R_FLASH;
		c = upd_crc32(c, data, n);
	}
	*crc = c;
	if (off == 0 && len == UPD_SLOT_SIZE) {
		u->crc = c;
		u->crc_valid = 1;
	}
	return UPD_R_OK;
}

UPD_RAM void upd_send_nak(struct upd *u, uint32_t seq, uint32_t r)
{
	char *p = u->tmp;

	p = put_str(p, s_nak);
	p = put_hex(p, seq, 4);
	*p++ = ' ';
	put_str(p, reason_name(r));
	u->st.naks++;
	tx(u, u->tmp);
}

UPD_RAM void upd_send_ok(struct upd *u, uint32_t seq, uint32_t type, uint32_t crc, uint32_t us)
{
	char *p;

	p = put_str(u->reply, type == UPD_CRC ? s_crc : s_ack);
	p = put_hex(p, seq, 4);
	if (type == UPD_CRC) {
		*p++ = ' ';
		p = put_hex(p, crc, 8);
	}
	if (type == UPD_ERASE || type == UPD_WRITE || type == UPD_CRC) {
		p = put_str(p, s_us);
		put_dec(p, us);
	}
	if (type == UPD_PING)
		put_stats(p, &u->st);
	u->last_seq = seq;
	tx(u, u->reply);
}

/* A complete frame with a good CRC in u->buf. */
UPD_RAM static void frame(struct upd *u)
{
	const uint8_t *h = u->buf;
	uint32_t type = h[4], seq = (uint32_t)h[6] | (uint32_t)h[7] << 8;
	uint32_t off = le32(h + 8), len = le32(h + 12), arg = le32(h + 16);
	uint32_t r, crc = 0, t0, done = 0;

	u->st.frames++;
	if (seq == u->last_seq) {
		/* the host did not get our answer: repeat it, do not redo */
		u->st.dups++;
		tx(u, u->reply);
		return;
	}
	if (u->defer) {
		u->pending = 1;		/* updstep.c runs it in pieces */
		return;
	}
	t0 = upd_hal_now_us();
	if (h[5])
		r = UPD_R_FLAGS;
	else if (type == UPD_PING)
		r = UPD_R_OK;
	else if (type == UPD_ERASE)
		r = cmd_erase(u, off, len);
	else if (type == UPD_WRITE)
		r = cmd_write(u, off, len);
	else if (type == UPD_CRC)
		r = cmd_crc(u, off, len, &crc);
	else if (type == UPD_REBOOT)
		r = !u->crc_valid ? UPD_R_NOCRC : u->crc != arg ? UPD_R_BADCRC : UPD_R_OK;
	else if (type == UPD_ABORT)
		r = u->dirty ? UPD_R_DIRTY : UPD_R_OK;
	else
		r = UPD_R_TYPE;
	if (r != UPD_R_OK) {
		upd_send_nak(u, seq, r);	/* not cached: a retry runs again */
		return;
	}
	if (type == UPD_REBOOT || type == UPD_ABORT)
		done = 1;
	upd_send_ok(u, seq, type, crc, upd_hal_now_us() - t0);
	if (done)
		upd_hal_reboot();
}

/* ---- receiver ------------------------------------------------------------------ */

UPD_RAM void upd_reset(struct upd *u)
{
	u->line.n = 0;
	u->n = 0;
	u->need = 0;
	u->last_byte_us = 0;
	u->idle_us = 0;
	u->last_seq = UPD_NO_SEQ;
	u->dirty = 0;
	u->crc_valid = 0;
	u->crc = 0;
	u->reply[0] = 0;
	u->tmp[0] = 0;
	u->st.rx = 0;
	u->st.junk = 0;
	u->st.frames = 0;
	u->st.crc_errors = 0;
	u->st.timeouts = 0;
	u->st.dups = 0;
	u->st.naks = 0;
	u->st.erase_retries = 0;
	u->pending = 0;
	u->out = 0;
}

UPD_RAM void upd_feed(struct upd *u, uint8_t c, uint32_t now_us)
{
	uint32_t payload, seq;

	u->st.rx++;
	u->last_byte_us = now_us;
	if (u->n < 4) {
		/* between frames: look for the frame magic and, in parallel,
		 * the magic line (a host that restarts gets READY again; its
		 * next frames may reuse sequence numbers) */
		if (upd_line_feed(&u->line, c)) {
			u->n = 0;
			u->last_seq = UPD_NO_SEQ;
			upd_send_ready(u);
			return;
		}
		if (c == (uint8_t)frame_magic[u->n]) {
			u->buf[u->n++] = c;
			if (u->n == 4) {
				u->line.n = 0;
				u->need = 0;
			}
		} else if (c == (uint8_t)frame_magic[0]) {
			u->buf[0] = c;
			u->n = 1;
		} else {
			u->n = 0;
			u->st.junk++;
		}
		return;
	}
	u->buf[u->n++] = c;
	if (u->n == UPD_HDR) {
		payload = u->buf[4] == UPD_WRITE || u->buf[4] == UPD_TARGET ? le32(u->buf + 12) : 0;
		if (payload > UPD_MAX_DATA) {
			seq = (uint32_t)u->buf[6] | (uint32_t)u->buf[7] << 8;
			u->n = 0;
			upd_send_nak(u, seq, UPD_R_LEN);
			return;
		}
		u->need = UPD_HDR + payload + 4;
	}
	if (u->n != u->need)
		return;
	u->n = 0;
	if (upd_crc32(0, u->buf, u->need - 4) != le32(u->buf + u->need - 4)) {
		u->st.crc_errors++;
		upd_send_nak(u, (uint32_t)u->buf[6] | (uint32_t)u->buf[7] << 8, UPD_R_CRC);
		return;
	}
	frame(u);
}

UPD_RAM void upd_check_timeout(struct upd *u, uint32_t now_us)
{
	if (u->n && now_us - u->last_byte_us > UPD_BYTE_TIMEOUT_US) {
		u->n = 0;
		u->st.timeouts++;
	}
}

UPD_RAM void upd_session(struct upd *u)
{
	uint8_t b[32];
	uint32_t n, i, now, last;

	upd_crc_init();
	upd_reset(u);
	upd_send_ready(u);
	last = upd_hal_now_us();
	for (;;) {
		upd_hal_idle();
		n = upd_hal_rx(b, sizeof(b));
		now = upd_hal_now_us();
		if (n)
			u->idle_us = 0;
		else if (u->idle_us < UPD_IDLE_REBOOT_US)
			u->idle_us += now - last;
		last = now;
		for (i = 0; i < n; i++)
			upd_feed(u, b[i], now);
		upd_check_timeout(u, now);
		if (!u->dirty && u->idle_us >= UPD_IDLE_REBOOT_US)
			upd_hal_reboot();
	}
}
