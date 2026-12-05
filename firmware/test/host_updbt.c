/*
 * host_updbt.c: the unit's update link on the host, for the end to end test
 * of tools/update.py --bt (firmware/test/check_updbt.py).
 *
 *   host_updbt <flash-in> <flash-out> <socket> [--running A|B|S] [--refuse N]
 *              [--drop-after-pages K] [--note-nak REASON] [--noslot]
 *              [--run-build ID] [--revert] [--maint]
 *
 * Runs platform/updstep.c and platform/updproto.c, the protocol code the
 * firmware runs over RFCOMM (bt/bt_upd.c), against a simulated 16 MiB NOR
 * flash loaded from flash-in (erase sets 0xFF, programming can only clear
 * bits). The transport is a unix stream socket instead of an RFCOMM channel
 * (update.py --bt-test-socket): one client at a time, the bytes handed to
 * the receiver in chunks of at most 667 bytes (one RFCOMM frame), one step
 * of the frame being worked on per pass, the reply lines sent as they are
 * queued. Nothing here opens a Bluetooth socket.
 *
 * The slot logic of app/slot.c is a fake: slot_note_change counts and may
 * refuse (--note-nak trial), slot_switch checks the image header of the
 * inactive slot, then the unit "reboots" once the ACK has been sent: the
 * client is closed, the slot that was inactive runs (--revert: the old one
 * keeps running, as after an automatic revert), the next N connections are
 * closed at once (--refuse N: the unit pages the phone after a boot), and
 * READY names the new slots and the build id found in the running slot's
 * header (--run-build ID: that id instead). --drop-after-pages K closes the
 * link abruptly, once, after K page programs (a lost link mid transfer).
 * --noslot: no inactive slot (READY slot=00000000).
 *
 * Plan 14 (update.py --layout, --setup, --relocate, --write-stock,
 * --back-to-stock): the jobs of app/slot.c are a fake too, on the same
 * flash, with the real table operations of platform/slottab.c: LAYOUT
 * (the summary, the entries, what each program slot holds), SETUP;
 * with --maint (the unit runs the helper) TARGET 1 (writes go to the
 * stock slot), STOCK, RELOCATE (--running S: the helper runs from the
 * stock slot; after the reboot slot A runs) and BACK (after the reboot
 * the stock firmware runs: every connection is closed at once); without
 * --maint those four answer maint.
 *
 * Plan 15 (update.py --write-voice): with --maint TARGET 2 checks the
 * header it carries with the real app/voicefmt.c (the golden table's
 * VOICE entry: used 0x586700), keeps it and then lets ERASE and WRITE at
 * the VOICE region (updstep.c refuses WRITEs below 0x400); VOICE arg 0
 * reads the region's header back, checks it the same way and sums its
 * data; VOICE arg 1, the commit, sums the data against the kept header
 * and writes the header into blank header pages (or finds it there), as
 * app/slot.c does; without --maint they answer maint. Any refused TARGET
 * leaves the inactive slot as the target (as updstep.c). --drop-after-pages
 * counts the VOICE region's pages too; --drop-after-erases K closes the
 * link once after K sector erases; --drop-at-commit closes it once when
 * the commit arrives, before it runs.
 *
 * The simulator runs until SIGTERM, then writes the flash to flash-out and
 * prints its counters on stderr. A flash call outside the inactive slot
 * (or, after TARGET 1, the stock slot; after TARGET 2, the VOICE region)
 * is refused and counted (exit code 4); outside the slots (and with
 * --maint the VOICE region) only the table sector may change.
 */
#define _GNU_SOURCE
#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <signal.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <time.h>
#include <unistd.h>

#include "app.h"
#include "updproto.h"

#define CHUNK 667U
#define VOICE_USED 0x00586700U		/* the golden table's VOICE entry: used bytes */

static uint8_t *flash, *initial;
static uint32_t running = UPD_SLOT_A;
static uint32_t n_erase4, n_page_writes, n_reads, bad_ops, n_notes, n_switches, n_conns;
static uint32_t n_refused, n_drops, rebooted, refuse_after, drop_pages, drop_done, no_slot, revert;
static uint32_t maint, stock_target, stock_runs, n_jobs, n_tables, next_running;
static uint32_t voice_target, n_voice_heads, voice_held, n_commits;
static uint32_t drop_erases, drop_commit, drop_now;
static uint8_t voice_head_kept[UPD_VOICE_HEAD];
static const char *note_nak, *run_build;
static volatile sig_atomic_t term;

static uint32_t mono_us(void)
{
	struct timespec ts;

	clock_gettime(CLOCK_MONOTONIC, &ts);
	return (uint32_t)((uint64_t)ts.tv_sec * 1000000U + (uint64_t)ts.tv_nsec / 1000U);
}

static uint32_t inactive(void)
{
	return no_slot || running == UPD_SLOT_STOCK ? 0 : running == UPD_SLOT_A ? UPD_SLOT_B : UPD_SLOT_A;
}

/* platform/slottab.c (platform.h's values; it is not included here) */
#define TABLE      0x6000U
#define TABLE_BYTES 512U
enum { TAB_OK, TAB_SETUP = 1, TAB_RELOCATE = 3, TAB_BACK = 4 };
uint32_t slot_table_build(uint32_t op, uint32_t run, const uint8_t *old, uint8_t *out);
const char *slot_tab_err_name(uint32_t e);
uint32_t slot_table_find(const uint8_t *raw, const char *name);
uint32_t slot_crc32(uint32_t crc, const uint8_t *p, uint32_t n);

/* the unit's own build id: the header of the running slot (or --run-build after a reboot) */
static void build_of(char *out, size_t n)
{
	static const char hdr[] = "TIMEBOX custom PROG ";
	const char *s = (const char *)flash + running;
	size_t k = strlen(hdr), i;

	if (rebooted && run_build) {
		snprintf(out, n, "%s", run_build);
		return;
	}
	if (memcmp(s, hdr, k)) {
		snprintf(out, n, "?");
		return;
	}
	for (i = 0; i + 1 < n && s[k + i] && s[k + i] != ' ' && (unsigned char)s[k + i] < 127; i++)
		out[i] = s[k + i];
	out[i] = 0;
}

/* ---- the UART updater's hardware: never used over Bluetooth ------------------------------ */

static void uart_called(const char *fn)
{
	fprintf(stderr, "sim: FAIL %s called (UART update mode)\n", fn);
	_exit(3);
}
uint32_t upd_hal_rx(uint8_t *b, uint32_t m) { (void)b; (void)m; uart_called("upd_hal_rx"); return 0; }
void upd_hal_tx_line(const char *l) { (void)l; uart_called("upd_hal_tx_line"); }
uint32_t upd_hal_now_us(void) { return mono_us(); }
void upd_hal_idle(void) { }
uint32_t upd_hal_flash_read(uint32_t a, void *b, uint32_t n) { (void)a; (void)b; (void)n; uart_called("upd_hal_flash_read"); return 0; }
uint32_t upd_hal_flash_write(uint32_t a, const void *b, uint32_t n) { (void)a; (void)b; (void)n; uart_called("upd_hal_flash_write"); return 0; }
uint32_t upd_hal_flash_erase(uint32_t a, uint32_t n) { (void)a; (void)n; uart_called("upd_hal_flash_erase"); return 0; }
void upd_hal_reboot(void) { uart_called("upd_hal_reboot"); _exit(3); }

/* ---- the hardware of updstep.c: flash.c's guard for the inactive slot, slot.c ------------- */

static int in_slot(uint32_t addr, uint32_t len)
{
	uint32_t s = inactive();

	if (stock_target && addr >= UPD_SLOT_STOCK && len <= UPD_SLOT_SIZE &&
	    addr - UPD_SLOT_STOCK <= UPD_SLOT_SIZE - len)
		return 1;
	if (voice_target && addr >= UPD_VOICE_START && len <= UPD_VOICE_SIZE &&
	    addr - UPD_VOICE_START <= UPD_VOICE_SIZE - len)
		return 1;
	return s && addr >= s && len <= UPD_SLOT_SIZE && addr - s <= UPD_SLOT_SIZE - len;
}

uint32_t upds_hal_read(uint32_t addr, void *buf, uint32_t len)
{
	n_reads++;
	if (addr > FLASH_SIZE || len > FLASH_SIZE - addr) {
		bad_ops++;
		return UPD_R_FLASH;
	}
	memcpy(buf, flash + addr, len);
	return UPD_R_OK;
}

uint32_t upds_hal_erase(uint32_t addr)
{
	if (!in_slot(addr, UPD_SECTOR) || addr & (UPD_SECTOR - 1)) {
		fprintf(stderr, "sim: FAIL erase %#x outside the inactive slot\n", addr);
		bad_ops++;
		return UPD_R_BOUNDS;
	}
	n_erase4++;
	memset(flash + addr, 0xFF, UPD_SECTOR);
	return UPD_R_OK;
}

uint32_t upds_hal_write(uint32_t addr, const void *page)
{
	const uint8_t *p = page;
	uint32_t i;

	if (!in_slot(addr, UPD_PAGE) || addr & (UPD_PAGE - 1)) {
		fprintf(stderr, "sim: FAIL write %#x outside the inactive slot\n", addr);
		bad_ops++;
		return UPD_R_BOUNDS;
	}
	n_page_writes++;
	for (i = 0; i < UPD_PAGE; i++)
		flash[addr + i] &= p[i];
	return memcmp(flash + addr, p, UPD_PAGE) ? UPD_R_VERIFY : UPD_R_OK;
}

static const struct { const char *name; uint32_t code; } reasons[] = {
	{ "trial", UPD_R_TRIAL }, { "noslot", UPD_R_NOSLOT }, { "flash", UPD_R_FLASH },
	{ "table", UPD_R_TABLE }, { "image", UPD_R_IMAGE },
};

uint32_t upds_hal_note(uint32_t slot)
{
	uint32_t i;

	(void)slot;
	for (i = 0; note_nak && i < sizeof(reasons) / sizeof(reasons[0]); i++)
		if (!strcmp(note_nak, reasons[i].name))
			return reasons[i].code;
	n_notes++;
	return UPD_R_OK;
}

uint32_t upds_hal_switch(void)
{
	static const char hdr[] = "TIMEBOX custom PROG ";

	if (!inactive())
		return UPD_R_NOSLOT;
	if (memcmp(flash + inactive(), hdr, strlen(hdr)))
		return UPD_R_IMAGE;
	n_switches++;
	return UPD_R_OK;
}

/* ---- plan 14: the jobs (a fake of app/slot.c's slot_job) --------------------------------- */

static uint32_t rd32(const uint8_t *p)
{
	return (uint32_t)p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24;
}

/* a table op of slottab.c on the simulated table: UPD_R_OK or table + why */
static uint32_t table_op(uint32_t op, char *text, uint32_t size)
{
	uint8_t out[TABLE_BYTES];
	uint32_t r = slot_table_build(op, running, flash + TABLE, out);

	if (r != TAB_OK) {
		snprintf(text, size, "why=%s", slot_tab_err_name(r));
		return UPD_R_TABLE;
	}
	memcpy(flash + TABLE, out, TABLE_BYTES);
	n_tables++;
	fprintf(stderr, "sim: table op %u written\n", op);
	return UPD_R_OK;
}

/* what a program slot holds, as slot.c's LAYOUT line */
static void slot_line(uint32_t base, char *text, uint32_t size)
{
	static const char hdr[] = "TIMEBOX custom PROG ";
	const uint8_t *p = flash + base;
	uint32_t crc = slot_crc32(0, p, UPD_STOCK_LEN), ff = 1, tail = 1, i;
	char id[44];

	for (i = 0; i < UPD_SLOT_SIZE; i++)
		if (p[i] != 0xFF) {
			ff = 0;
			if (i >= UPD_STOCK_LEN)
				tail = 0;
		}
	if (ff)
		snprintf(text, size, "slot=%08x holds=blank crc=%08x ff=1 id=-", base, crc);
	else if (!memcmp(p, UPD_STOCK_ID, UPD_STOCK_ID_LEN) && crc == UPD_STOCK_CRC)
		snprintf(text, size, "slot=%08x holds=stock crc=%08x ff=%u id=%s", base, crc, tail,
			 UPD_STOCK_ID);
	else if (!memcmp(p, hdr, 20)) {
		for (i = 0; i < 40 && p[20 + i] > ' ' && p[20 + i] < 0x7F; i++)
			id[i] = (char)p[20 + i];
		id[i] = 0;
		snprintf(text, size, "slot=%08x holds=ours crc=%08x ff=%u id=%s", base, crc, tail, id);
	} else
		snprintf(text, size, "slot=%08x holds=other crc=%08x ff=%u id=-", base, crc, tail);
}

static uint32_t stock_golden(uint32_t strict)
{
	const uint8_t *p = flash + UPD_SLOT_STOCK;
	uint32_t i;

	if (memcmp(p, UPD_STOCK_ID, UPD_STOCK_ID_LEN) || slot_crc32(0, p, UPD_STOCK_LEN) != UPD_STOCK_CRC)
		return 0;
	for (i = UPD_STOCK_LEN; strict && i < UPD_SLOT_SIZE; i++)
		if (p[i] != 0xFF)
			return 0;
	return 1;
}

/* plan 15: a VOICE header by voicefmt.c's rules, its fields as slot.c's */
static uint32_t voice_fields(const uint8_t *head, struct voice_index *v, char *text, uint32_t size)
{
	struct voice_sounds l;
	int r = voicefmt_check(head, VOICE_USED, v, &l);

	if (r < 0) {
		snprintf(text, size, "why=%s code=%d", r < -10 ? "list" : "index", r < -10 ? r + 10 : r);
		return UPD_R_VOICE;
	}
	snprintf(text, size, "sounds=%u default=%u list=%s length=%u sum=%08x", l.n, l.def,
		 r ? "stock" : "tbxs", v->length, v->sum);
	return UPD_R_OK;
}

uint32_t upds_hal_voice(const uint8_t *head, uint32_t len, char *text, uint32_t size)
{
	struct voice_index v;
	uint32_t r;

	n_voice_heads++;
	stock_target = voice_target = voice_held = 0;
	if (!maint)
		return UPD_R_MAINT;
	if (len != UPD_VOICE_HEAD)
		return UPD_R_LEN;
	r = voice_fields(head, &v, text, size);
	voice_target = voice_held = r == UPD_R_OK;
	if (voice_held)
		memcpy(voice_head_kept, head, UPD_VOICE_HEAD);
	fprintf(stderr, "sim: TARGET 2: the VOICE header %s (%s)\n", r == UPD_R_OK ? "checked" : "refused",
		text);
	return r;
}

/* the commit in one call (or the cut before it runs, --drop-at-commit) */
static uint32_t voice_commit(char *text, uint32_t size)
{
	struct voice_index v;
	uint8_t *h = flash + UPD_VOICE_START;
	uint32_t r, sum, i, blank = 1, same;
	char f[UPDS_TEXT];

	if (drop_commit && !drop_done) {
		drop_now = 1;
		return UPD_R_MORE;
	}
	if (!voice_held) {
		snprintf(text, size, "why=nohead");
		return UPD_R_VOICE;
	}
	r = voice_fields(voice_head_kept, &v, f, sizeof(f));
	if (r != UPD_R_OK) {
		snprintf(text, size, "%s", f);
		return r;
	}
	sum = voice_sum32(0, h + UPD_VOICE_HEAD, v.length);
	if (sum != v.sum) {
		snprintf(text, size, "why=sum sum=%08x stored=%08x", sum, v.sum);
		return UPD_R_VOICE;
	}
	same = !memcmp(h, voice_head_kept, UPD_VOICE_HEAD);
	for (i = 0; i < UPD_VOICE_HEAD; i++)
		blank &= h[i] == 0xFF;
	if (!same && !blank) {
		snprintf(text, size, "why=head");
		return UPD_R_VOICE;
	}
	if (!same)
		memcpy(h, voice_head_kept, UPD_VOICE_HEAD);
	n_commits += !same;
	snprintf(text, size, "%s head=%s", f, same ? "kept" : "written");
	fprintf(stderr, "sim: commit: %s\n", text);
	return UPD_R_OK;
}

/* VOICE in one call: the region's header and the sum32 of its data */
static uint32_t voice_done(char *text, uint32_t size)
{
	struct voice_index v;
	uint32_t r = voice_fields(flash + UPD_VOICE_START, &v, text, size), sum;

	if (r != UPD_R_OK)
		return r;
	sum = voice_sum32(0, flash + UPD_VOICE_START + UPD_VOICE_HEAD, v.length);
	if (sum != v.sum) {
		snprintf(text, size, "why=sum sum=%08x stored=%08x", sum, v.sum);
		return UPD_R_VOICE;
	}
	return UPD_R_OK;
}

uint32_t upds_hal_job(uint32_t type, uint32_t arg, uint32_t first, char *text, uint32_t size)
{
	static const uint32_t slots[3] = { UPD_SLOT_STOCK, UPD_SLOT_A, UPD_SLOT_B };
	const uint8_t *e;
	uint32_t i;
	char name[7];

	(void)first;
	n_jobs++;
	if (type == UPD_LAYOUT && arg == UPD_ITEM_SUMMARY) {
		snprintf(text, size, "n=%u t6000=%08x t7000=%08x xip=%08x prog=%08x progb=%u trial=none "
			 "maint=%u", flash[TABLE], slot_crc32(0, flash + TABLE, TABLE_BYTES),
			 slot_crc32(0, flash + TABLE + 0x1000, TABLE_BYTES), running,
			 slot_table_find(flash + TABLE, "PROG"),
			 slot_table_find(flash + TABLE, "PROGB") != 0, maint);
		return UPD_R_OK;
	}
	if (type == UPD_LAYOUT && arg >= UPD_ITEM_ENTRY && arg < UPD_ITEM_ENTRY + 15) {
		if (arg - UPD_ITEM_ENTRY >= flash[TABLE])
			return UPD_R_BOUNDS;
		e = flash + TABLE + 4 + 32 * (arg - UPD_ITEM_ENTRY);
		for (i = 0; i < 6; i++)
			name[i] = e[2 + i] > ' ' && e[2 + i] < 0x7F ? (char)e[2 + i] : 0;
		name[6] = 0;
		snprintf(text, size, "e=%u name=%s off=%08x resv=%u used=%08x", arg - UPD_ITEM_ENTRY,
			 name, rd32(e + 12), rd32(e + 8), rd32(e + 16));
		return UPD_R_OK;
	}
	if (type == UPD_LAYOUT && arg >= UPD_ITEM_SLOT && arg < UPD_ITEM_SLOT + 3) {
		slot_line(slots[arg - UPD_ITEM_SLOT], text, size);
		return UPD_R_OK;
	}
	if (type == UPD_LAYOUT)
		return UPD_R_BOUNDS;
	if (type == UPD_SETUP)
		return table_op(TAB_SETUP, text, size);
	if (type == UPD_TARGET && arg == UPD_TGT_INACTIVE) {
		stock_target = voice_target = 0;
		return UPD_R_OK;
	}
	if (!maint)
		return UPD_R_MAINT;
	if (type == UPD_VOICE && arg == UPD_VOICE_COMMIT)
		return voice_commit(text, size);
	if (type == UPD_VOICE)
		return voice_done(text, size);
	if (type == UPD_TARGET) {
		stock_target = voice_target = 0;	/* updstep.c fails closed on a refusal */
		if (running != UPD_SLOT_A && running != UPD_SLOT_B) {
			snprintf(text, size, "xip=%08x", running);
			return UPD_R_RUNNING;
		}
		if (stock_golden(0)) {
			snprintf(text, size, "crc=%08x", UPD_STOCK_CRC);
			return UPD_R_DONE;
		}
		stock_target = 1;
		return UPD_R_OK;
	}
	if (type == UPD_STOCK) {
		snprintf(text, size, "crc=%08x", slot_crc32(0, flash + UPD_SLOT_STOCK, UPD_STOCK_LEN));
		return stock_golden(1) ? UPD_R_OK : UPD_R_STOCK;
	}
	if (type == UPD_RELOCATE) {
		if (running != UPD_SLOT_STOCK) {
			snprintf(text, size, "xip=%08x", running);
			return UPD_R_RUNNING;
		}
		{
			char was[100], *h;

			slot_line(UPD_SLOT_A, was, sizeof(was));	/* any content is taken */
			h = strstr(was, "holds=") + 6;
			h[strcspn(h, " ")] = 0;
			memcpy(flash + UPD_SLOT_A, flash + UPD_SLOT_STOCK, UPD_SLOT_SIZE);
			if (table_op(TAB_RELOCATE, text, size) != UPD_R_OK)
				return UPD_R_TABLE;
			snprintf(text, size, "crc=%08x was=%s", slot_crc32(0, flash + UPD_SLOT_A, UPD_SLOT_SIZE),
				 h);
		}
		next_running = UPD_SLOT_A;
		return UPD_R_OK;
	}
	if (type == UPD_BACK && running == UPD_SLOT_STOCK) {
		/* case B: RELOCATE's table change alone; slot A must hold a stock program */
		if (memcmp(flash + UPD_SLOT_A, UPD_STOCK_ID, UPD_STOCK_ID_LEN)) {
			snprintf(text, size, "slot=%08x holds=nostock", UPD_SLOT_A);
			return UPD_R_CONTENT;
		}
		if (table_op(TAB_RELOCATE, text, size) != UPD_R_OK)
			return UPD_R_TABLE;
		next_running = UPD_SLOT_A;
		stock_runs = 1;
		return UPD_R_OK;
	}
	if (type == UPD_BACK) {
		if (!stock_golden(0))
			return UPD_R_STOCK;
		if (table_op(TAB_BACK, text, size) != UPD_R_OK)
			return UPD_R_TABLE;
		next_running = UPD_SLOT_STOCK;
		stock_runs = 1;
		return UPD_R_OK;
	}
	return UPD_R_TYPE;
}

/* ---- the link ---------------------------------------------------------------------------- */

static struct upds *ses;
static uint32_t sbuf[(UPD_FRAME_MAX + 3) / 4], spage[UPD_PAGE / 4];
static int client = -1;

static const char *out_path;

static void on_term(int sig)
{
	(void)sig;
	term = 1;
}

static void end_session(void)
{
	if (client >= 0)
		close(client);
	client = -1;
	free(ses);
	ses = 0;
}

static void flush_out(void)
{
	uint32_t off = 0;

	while (ses && off < ses->nout) {
		ssize_t w = write(client, ses->out + off, ses->nout - off);

		if (w <= 0) {
			end_session();
			return;
		}
		off += (uint32_t)w;
	}
	if (ses)
		ses->nout = 0;
}

static void open_session(void)
{
	char id[64];

	ses = calloc(1, sizeof(*ses));
	build_of(id, sizeof(id));
	n_conns++;
	/* as bt_upd.c: upd_running_slot() knows slot A and B only, so the helper
	 * at the stock slot says READY v1 with slot 0 (unit 1, plan 14 step 5) */
	upds_open(ses, (uint8_t *)sbuf, (uint8_t *)spage, strdup(id), inactive(),
		  running == UPD_SLOT_STOCK ? 0 : running);
	fprintf(stderr, "sim: link %u open, build %s, running %08x, slot %08x\n", n_conns, id, running,
		inactive());
	flush_out();
}

static void write_flash(void)
{
	FILE *f = fopen(out_path, "wb");

	if (!f || fwrite(flash, 1, FLASH_SIZE, f) != FLASH_SIZE || fclose(f)) {
		fprintf(stderr, "sim: cannot write %s\n", out_path);
		exit(2);
	}
}

int main(int argc, char **argv)
{
	struct sockaddr_un sa = { .sun_family = AF_UNIX };
	struct pollfd p[2];
	uint8_t chunk[CHUNK];
	FILE *f;
	int lfd, i, outside_ok;

	if (argc < 4) {
		fprintf(stderr, "usage: host_updbt <flash-in> <flash-out> <socket> [options]\n");
		return 2;
	}
	out_path = argv[2];
	for (i = 4; i < argc; i++) {
		if (!strcmp(argv[i], "--running") && i + 1 < argc)
			running = argv[++i][0] == 'B' ? UPD_SLOT_B : argv[i][0] == 'S' ? UPD_SLOT_STOCK :
				  UPD_SLOT_A;
		else if (!strcmp(argv[i], "--maint"))
			maint = 1;
		else if (!strcmp(argv[i], "--refuse") && i + 1 < argc)
			refuse_after = (uint32_t)strtoul(argv[++i], 0, 0);
		else if (!strcmp(argv[i], "--drop-after-pages") && i + 1 < argc)
			drop_pages = (uint32_t)strtoul(argv[++i], 0, 0);
		else if (!strcmp(argv[i], "--drop-after-erases") && i + 1 < argc)
			drop_erases = (uint32_t)strtoul(argv[++i], 0, 0);
		else if (!strcmp(argv[i], "--drop-at-commit"))
			drop_commit = 1;
		else if (!strcmp(argv[i], "--note-nak") && i + 1 < argc)
			note_nak = argv[++i];
		else if (!strcmp(argv[i], "--run-build") && i + 1 < argc)
			run_build = argv[++i];
		else if (!strcmp(argv[i], "--noslot"))
			no_slot = 1;
		else if (!strcmp(argv[i], "--revert"))
			revert = 1;
		else {
			fprintf(stderr, "host_updbt: bad option %s\n", argv[i]);
			return 2;
		}
	}
	flash = malloc(FLASH_SIZE);
	initial = malloc(FLASH_SIZE);
	f = fopen(argv[1], "rb");
	if (!flash || !initial || !f || fread(flash, 1, FLASH_SIZE, f) != FLASH_SIZE) {
		fprintf(stderr, "host_updbt: cannot read 16 MiB from %s\n", argv[1]);
		return 2;
	}
	fclose(f);
	memcpy(initial, flash, FLASH_SIZE);
	if (strlen(argv[3]) >= sizeof(sa.sun_path)) {
		fprintf(stderr, "host_updbt: socket path too long\n");
		return 2;
	}
	strcpy(sa.sun_path, argv[3]);
	unlink(argv[3]);
	lfd = socket(AF_UNIX, SOCK_STREAM, 0);
	if (lfd < 0 || bind(lfd, (struct sockaddr *)&sa, sizeof(sa)) || listen(lfd, 4)) {
		perror("host_updbt: socket");
		return 2;
	}
	signal(SIGTERM, on_term);
	signal(SIGINT, on_term);
	signal(SIGPIPE, SIG_IGN);
	printf("SOCK %s\n", argv[3]);
	fflush(stdout);

	while (!term) {
		int n = 0;

		p[n++] = (struct pollfd){ .fd = lfd, .events = POLLIN };
		if (client >= 0)
			p[n++] = (struct pollfd){ .fd = client, .events = POLLIN };
		if (poll(p, (nfds_t)n, 10) < 0)
			continue;
		if (p[0].revents & POLLIN) {
			int c = accept(lfd, 0, 0);

			if (c >= 0) {
				/* one link at a time; right after a reboot the unit pages the phone;
				 * the stock firmware (after BACK) has no update service */
				if (client >= 0 || (rebooted && n_refused < refuse_after) ||
				    (rebooted && stock_runs)) {
					close(c);
					n_refused++;
				} else {
					client = c;
					open_session();
				}
			}
		}
		if (client >= 0 && n > 1 && (p[1].revents & (POLLIN | POLLHUP | POLLERR))) {
			ssize_t r = read(client, chunk, sizeof(chunk));

			if (r <= 0) {
				fprintf(stderr, "sim: link closed by the host\n");
				end_session();
			} else {
				upds_rx(ses, chunk, (uint32_t)r, mono_us());
			}
		}
		for (i = 0; ses && i < 4096; i++) {
			int more = (int)upds_step(ses, mono_us());

			flush_out();
			if (!ses || !more)
				break;
			if (!drop_done && ((drop_pages && n_page_writes >= drop_pages) ||
					   (drop_erases && n_erase4 >= drop_erases) || drop_now)) {
				drop_done = 1;
				drop_now = 0;
				n_drops++;
				fprintf(stderr, "sim: the link is lost after %u page writes, %u erases%s\n",
					n_page_writes, n_erase4, drop_commit ? ", at the commit" : "");
				end_session();
			}
		}
		if (ses && ses->switched && !ses->nout) {
			char id[64];

			usleep(50000);
			fprintf(stderr, "sim: SWITCH answered, the unit reboots\n");
			end_session();
			stock_target = voice_target = 0;
			if (next_running)
				running = next_running;	/* RELOCATE, BACK */
			else if (!revert)
				running = running == UPD_SLOT_A ? UPD_SLOT_B : UPD_SLOT_A;
			next_running = 0;
			rebooted++;
			n_refused = 0;
			build_of(id, sizeof(id));
			fprintf(stderr, "sim: after the reboot: running %08x, build %s\n", running, id);
		}
	}
	end_session();
	outside_ok = 1;
	/* nothing but the two slots may differ from the initial flash */
	{
		uint32_t o;

		for (o = 0; o < FLASH_SIZE; o++) {
			int in_a = o >= UPD_SLOT_A && o < UPD_SLOT_A + UPD_SLOT_SIZE;
			int in_b = o >= UPD_SLOT_B && o < UPD_SLOT_B + UPD_SLOT_SIZE;
			int in_s = maint && o >= UPD_SLOT_STOCK && o < UPD_SLOT_STOCK + UPD_SLOT_SIZE;
			int in_v = maint && o >= UPD_VOICE_START && o < UPD_VOICE_START + UPD_VOICE_SIZE;
			int in_t = o >= TABLE && o < TABLE + 0x1000;

			if (!in_a && !in_b && !in_s && !in_v && !in_t && flash[o] != initial[o]) {
				outside_ok = 0;
				break;
			}
		}
	}
	write_flash();
	fprintf(stderr, "sim: end; links %u, refused %u, drops %u, switches %u, notes %u, erase 4 KiB %u, "
		"page writes %u, reads %u, refused flash calls %u, jobs %u, tables %u, voice heads %u, "
		"commits %u, outside the slots unchanged: %s, running %08x\n", n_conns, n_refused, n_drops,
		n_switches, n_notes, n_erase4, n_page_writes, n_reads, bad_ops, n_jobs, n_tables,
		n_voice_heads, n_commits, outside_ok ? "yes" : "NO", running);
	return outside_ok && !bad_ops ? 0 : 4;
}
