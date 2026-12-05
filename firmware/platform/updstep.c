/*
 * updstep.c: the updater protocol over the Bluetooth link (plan 11,
 * analysis/bt/11-bt-update-plan.md section 3.2, README "Bluetooth update"),
 * in normal running: the frame receiver, the rules and the reply lines of
 * updproto.c (its RAM functions, in defer mode: a complete frame is left
 * in the buffer, a reply line in u->out), the frames run here in pieces,
 * one per main loop pass, so BTstack and the controller run between them (every
 * stage 1 flash call masks all IRQs, plan F1):
 *
 *   ERASE   one 4 KiB sector per pass (a 64 KiB range takes 16 passes)
 *   WRITE   up to 4 KiB in one pass: blank check, the pages that are not
 *           blank programmed, each read back (flash.c)
 *   CRC     4 KiB read per pass
 *   SWITCH  the whole slot's CRC (taken after the last change) equals arg;
 *           then the trial record and the table swap (slot.c) in one pass;
 *           the caller reboots once the ACK has left
 *   ABORT   ACK if the slot was not changed on this link (no reboot: the
 *           host closes the link)
 *   REBOOT  refused (type): SWITCH takes its place
 *   LAYOUT, SETUP, TARGET, STOCK, RELOCATE, BACK, VOICE (plan 14, 15,
 *           updproto.h): upds_hal_job (app/slot.c) once per pass until it
 *           is done; its fields follow the reason in the reply; RELOCATE
 *           and BACK set switched as SWITCH does (the caller reboots);
 *           TARGET 2 goes to upds_hal_voice with its payload instead
 *
 * The target is the inactive slot (u.slot), or after TARGET 1 the stock
 * slot (plan 14, the helper's WRITE STOCK): there a WRITE whose first page
 * does not start with UPD_STOCK_ID, or with anything but 0xFF from
 * UPD_STOCK_LEN on, is refused before any change, and a whole slot CRC
 * there never counts for SWITCH. After TARGET 2 (plan 15, the helper's
 * WRITE VOICE; set only once upds_hal_voice accepted the header it
 * carries) the VOICE region, bounded by UPD_VOICE_SIZE instead of the
 * slot size: every WRITE below UPD_VOICE_HEAD is refused (the unit writes
 * the header itself in the commit, VOICE arg 1, which is refused on a
 * link without TARGET 2); a refused TARGET leaves the inactive slot as
 * the target. Every change also goes through flash.c's
 * guard (flash_slot_erase, flash_slot_write; the helper's flash_maint_*
 * and flash_voice_*).
 * Before the first change of the inactive slot on a link the slot is noted
 * in the trial sector (slot.c: refused while the running build is on
 * trial, its way back). Main context only; upds_rx may run inside
 * BTstack's packet handler (no flash work there).
 */
#include "updproto.h"

#pragma GCC optimize("no-jump-tables")

static uint32_t le32(const uint8_t *p)
{
	return (uint32_t)p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24;
}

/* [off, off + len) inside the target: the VOICE region's size after
 * TARGET 2, else the slot size */
static uint32_t in_slot(const struct upds *s, uint32_t off, uint32_t len)
{
	uint32_t n = s->target == UPD_VOICE_START ? UPD_VOICE_SIZE : UPD_SLOT_SIZE;

	return len != 0 && off <= n && len <= n - off;
}

static uint32_t all_ff(const uint8_t *p, uint32_t n)
{
	uint32_t i;

	for (i = 0; i < n; i++)
		if (p[i] != 0xFF)
			return 0;
	return 1;
}

/* the reply line of updproto.c into the output, "\n" after it */
static void take_out(struct upds *s)
{
	const char *l = s->u.out;
	uint32_t n = 0;

	if (!l)
		return;
	s->u.out = 0;
	while (l[n])
		n++;
	if (s->nout + n + 1 > UPDS_OUT) {
		s->out_drops += n + 1;
		return;
	}
	while (*l)
		s->out[s->nout++] = *l++;
	s->out[s->nout++] = '\n';
}

/* the reply line (u.reply or u.tmp, 128 bytes) gets " " and the job's fields */
static void add_text(struct upds *s)
{
	char *p = (char *)s->u.out;
	uint32_t n = 0, k;

	if (!p || !s->text[0])
		return;
	while (p[n])
		n++;
	p[n++] = ' ';
	for (k = 0; s->text[k] && n + 1 < sizeof(s->u.reply); k++)
		p[n++] = s->text[k];
	p[n] = 0;
}

static void finish(struct upds *s, uint32_t r, uint32_t crc, uint32_t now_us)
{
	if (r != UPD_R_OK && s->job == UPD_TARGET)
		s->target = 0;		/* fail closed (review 2026-11-15) */
	if (r != UPD_R_OK)
		upd_send_nak(&s->u, s->seq, r);
	else
		upd_send_ok(&s->u, s->seq, s->job, crc, now_us - s->t0);
	add_text(s);
	take_out(s);
	s->last_type = s->job;
	s->last_r = r;
	s->job = 0;
}

/* the flash address ERASE, WRITE and CRC work on */
static uint32_t base(const struct upds *s)
{
	return s->target ? s->target : s->u.slot;
}

/* A new frame with a good CRC in u.buf: checked here (no flash access,
 * this may run in BTstack's packet handler), run by upds_step */
static void start(struct upds *s, uint32_t now_us)
{
	const uint8_t *h = s->u.buf;
	uint32_t type = h[4], r = UPD_R_OK;

	s->u.pending = 0;
	s->seq = (uint32_t)h[6] | (uint32_t)h[7] << 8;
	s->off = le32(h + 8);
	s->len = le32(h + 12);
	s->arg = le32(h + 16);
	s->pos = s->off;
	s->crc = 0;
	s->t0 = now_us;
	s->job = type;
	s->text[0] = 0;
	s->first = 1;
	if (h[5])
		r = UPD_R_FLAGS;
	else if (type == UPD_PING || type == UPD_ABORT)
		r = type == UPD_ABORT && s->u.dirty ? UPD_R_DIRTY : UPD_R_OK;
	else if (type == UPD_TARGET && s->arg == UPD_TGT_VOICE && s->len != UPD_VOICE_HEAD)
		r = UPD_R_LEN;		/* the VOICE header is its payload */
	else if (type == UPD_VOICE && s->arg == UPD_VOICE_COMMIT && s->target != UPD_VOICE_START)
		r = UPD_R_VOICE;	/* a commit only after TARGET 2 on this link */
	else if (type >= UPD_LAYOUT && type <= UPD_VOICE)
		return;			/* upds_hal_job decides, from upds_step */
	else if (type != UPD_ERASE && type != UPD_WRITE && type != UPD_CRC && type != UPD_SWITCH)
		r = UPD_R_TYPE;
	else if (!base(s) || (type == UPD_SWITCH && !s->u.slot))
		r = UPD_R_NOSLOT;
	else if (type == UPD_SWITCH)
		r = !s->u.crc_valid ? UPD_R_NOCRC : s->u.crc != s->arg ? UPD_R_BADCRC : UPD_R_OK;
	else if (type == UPD_WRITE && (!s->len || s->len > UPD_MAX_DATA))
		r = UPD_R_LEN;
	else if (!in_slot(s, s->off, s->len))
		r = UPD_R_BOUNDS;
	else if ((s->off | s->len) & (type == UPD_ERASE ? UPD_SECTOR - 1 : UPD_PAGE - 1))
		r = UPD_R_ALIGN;
	if (r != UPD_R_OK || type == UPD_PING || type == UPD_ABORT)
		finish(s, r, 0, now_us);
}

void upds_open(struct upds *s, uint8_t *buf, uint8_t *page, const char *build,
	       uint32_t slot, uint32_t running)
{
	s->u.buf = buf;
	s->u.page = page;
	s->u.build = build;
	s->u.erase_ok = 1;		/* flash.c checks the erase path patch itself */
	s->u.slot = slot;
	s->u.running = running;
	s->u.defer = 1;
	upd_crc_init();
	upd_reset(&s->u);
	upd_send_ready(&s->u);
	take_out(s);
}

void upds_rx(struct upds *s, const uint8_t *p, uint32_t n, uint32_t now_us)
{
	uint32_t i;

	for (i = 0; i < n; i++) {
		if (s->job) {
			s->busy_drops += n - i;
			return;
		}
		upd_feed(&s->u, p[i], now_us);
		take_out(s);
		if (s->u.pending)
			start(s, now_us);
	}
}

uint32_t upds_busy(const struct upds *s)
{
	return s->job != 0;
}

/* TARGET 1: the bytes of a WRITE to the stock slot (offsets off..off+len-1)
 * can be the golden stock program's: its id at offset 0, 0xFF from
 * UPD_STOCK_LEN on */
static uint32_t stock_data_ok(const struct upds *s, const uint8_t *data)
{
	static const char id[] = UPD_STOCK_ID;
	uint32_t i;

	if (s->off == 0)
		for (i = 0; i < UPD_STOCK_ID_LEN; i++)
			if (data[i] != (uint8_t)id[i])
				return 0;
	for (i = s->off < UPD_STOCK_LEN ? UPD_STOCK_LEN - s->off : 0; i < s->len; i++)
		if (data[i] != 0xFF)
			return 0;
	return 1;
}

static uint32_t write_piece(struct upds *s)
{
	const uint8_t *data = s->u.buf + UPD_HDR;
	uint32_t i, r, a = base(s) + s->off;

	if (s->target == UPD_SLOT_STOCK && !stock_data_ok(s, data))
		return UPD_R_STOCK;
	if (s->target == UPD_VOICE_START && s->off < UPD_VOICE_HEAD)
		return UPD_R_VOICE;	/* the header: only the commit writes it */
	for (i = 0; i < s->len; i += UPD_PAGE) {
		r = upds_hal_read(a + i, s->u.page, UPD_PAGE);
		if (r != UPD_R_OK)
			return r;
		if (!all_ff(s->u.page, UPD_PAGE))
			return UPD_R_NOTBLANK;
	}
	s->u.dirty = 1;
	s->u.crc_valid = 0;
	for (i = 0; i < s->len; i += UPD_PAGE) {
		if (all_ff(data + i, UPD_PAGE))
			continue;		/* erased already */
		r = upds_hal_write(a + i, data + i);
		if (r != UPD_R_OK)
			return r;
	}
	return UPD_R_OK;
}

uint32_t upds_step(struct upds *s, uint32_t now_us)
{
	uint8_t *data = s->u.buf + UPD_HDR;
	uint32_t r, n;

	if (!s->job) {
		if (s->u.n && now_us - s->u.last_byte_us > UPDS_GAP_US) {
			s->u.n = 0;
			s->u.st.timeouts++;
		}
		return 0;
	}
	if (s->job >= UPD_LAYOUT && s->job <= UPD_VOICE) {
		if (s->job == UPD_TARGET && s->arg == UPD_TGT_VOICE)
			r = upds_hal_voice(data, s->len, s->text, sizeof(s->text));
		else
			r = upds_hal_job(s->job, s->job == UPD_LAYOUT ? s->off : s->arg, s->first,
					 s->text, sizeof(s->text));
		s->first = 0;
		if (r == UPD_R_MORE)
			return 1;
		if (r == UPD_R_OK && s->job == UPD_TARGET) {
			s->target = s->arg == UPD_TGT_STOCK ? UPD_SLOT_STOCK :
				    s->arg == UPD_TGT_VOICE ? UPD_VOICE_START : 0;
			s->u.crc_valid = 0;	/* SWITCH needs a CRC of the inactive slot again */
		}
		if (r == UPD_R_OK && (s->job == UPD_RELOCATE || s->job == UPD_BACK))
			s->switched = 1;
		finish(s, r, 0, now_us);
		return 1;
	}
	if ((s->job == UPD_ERASE || s->job == UPD_WRITE) && !s->noted && !s->target) {
		r = upds_hal_note(s->u.slot);	/* a page program (or an erase): this pass */
		if (r != UPD_R_OK)
			finish(s, r, 0, now_us);
		s->noted = r == UPD_R_OK;
		return 1;
	}
	if (s->job == UPD_ERASE) {
		s->u.dirty = 1;
		s->u.crc_valid = 0;
		r = upds_hal_erase(base(s) + s->pos);
		s->pos += UPD_SECTOR;
		if (r != UPD_R_OK || s->pos - s->off >= s->len)
			finish(s, r, 0, now_us);
	} else if (s->job == UPD_WRITE) {
		finish(s, write_piece(s), 0, now_us);
	} else if (s->job == UPD_CRC) {
		n = s->off + s->len - s->pos;
		if (n > UPD_MAX_DATA)
			n = UPD_MAX_DATA;
		r = upds_hal_read(base(s) + s->pos, data, n);
		if (r != UPD_R_OK) {
			finish(s, r, 0, now_us);
			return 1;
		}
		s->crc = upd_crc32(s->crc, data, n);
		s->pos += n;
		if (s->pos - s->off < s->len)
			return 1;
		if (s->off == 0 && s->len == UPD_SLOT_SIZE && !s->target) {
			s->u.crc = s->crc;
			s->u.crc_valid = 1;
		}
		finish(s, UPD_R_OK, s->crc, now_us);
	} else {
		r = upds_hal_switch();
		s->switched = r == UPD_R_OK;
		s->noted = 0;	/* the switch erased the change notes: note again first */
		finish(s, r, 0, now_us);
	}
	return 1;
}
