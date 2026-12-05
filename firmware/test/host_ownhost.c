/*
 * host_ownhost.c: plan 20 M4.2 and M5.2 on the host (README "BTstack on our
 * controller", "Classic BTstack on our controller"): BTstack v1.8.3 with
 * classic (the objects of test/host_bt.c's build), bt/bt_port.c,
 * bt/bt_host.c, bt/bt_hci.c, bt/bt_upd.c, the A2DP sink pipeline
 * (drivers/a2dp.c, sbcdec.c, the SBC decoder) and our own controller with
 * its HCI layer (the ctrl/ sources with ctrl_hci.c), all as the CTRL=own
 * HOST=1 build compiles them,
 * against the hardware model, the scripted central and the classic master of
 * test/host_ctrl.c (included with HOST_CTRL_LIB) on virtual time; the
 * central gets a small GATT client (the app's first steps: ATT MTU exchange,
 * the discovery of the app service and its characteristics, a command
 * written to it), the master a phone (L2CAP, SDP, AVDTP as an SBC source,
 * AVRCP; section "classic" below).
 *
 *   host_ownhost        the checks below; exit code 0 if all pass
 *   host_ownhost -v     with every log line
 *
 * Checks: BTstack's init sequence on our HCI layer (every command it sends
 * is one we answer, none unknown, the state WORKING); the advertising with
 * the host's parameters (public AdvA = the unit's address, the data and
 * scan response of bt_host.c, the 250 ms interval in the ring); a central
 * connects: LE Connection Complete reaches BTstack (the app link is up);
 * ATT end to end through the link layer: the MTU exchange, the service and
 * characteristic discovery, the device name read, the command write
 * refused for want of encryption (on a link not yet encrypted), a notification
 * pushed by BTstack cut by our link layer to 27 byte PDUs (LLID 2, then 1)
 * and, after LL_LENGTH, to 251 (two PDUs for 407 bytes of L2CAP), a 400
 * byte write from the central in 251 byte pieces put together by BTstack;
 * Number Of Completed Packets: one per ACL packet BTstack sent, its credits
 * all back; LE Data Length Change and LE Connection Update Complete reach
 * BTstack; the missed anchor record (OWN MISSES) after a central silent
 * for six events; OWN STATUS, BT PEEK, BT STATUS and BT LE while the host
 * runs, OWN START refused; a disconnect from the host (LL_TERMINATE_IND
 * 0x13, Disconnection Complete 0x16) and advertising again; part B, the
 * encryption (the model's AES-CCM checked first against the Core spec's
 * sample data, Vol 6, Part C): a link with LL_ENC_REQ (a Rand and EDIV as
 * BTstack makes them, the central holding the key BTstack gives: its stored
 * bond), our LL_ENC_RSP, the LE Long Term Key Request, BTstack's reply, the
 * session key in the crypto context equal to the central's own (computed
 * apart), the IV, the context's writes and the enable bits in the trace's
 * order, LL_START_ENC_REQ plain and LL_START_ENC_RSP encrypted both ways,
 * Encryption Change to BTstack, then the app's command write accepted and
 * its reply notification, LL_LENGTH and 251 byte PDUs both ways (length
 * byte 255 on air), the packet counters, an encrypted LL_PING; a key
 * refresh (pause, a new LL_ENC_REQ, Encryption Key Refresh Complete, a new
 * key, the command again); a PDU with a bad MIC ending the link with 0x3D
 * and nothing sent; a reconnect with the same Rand and EDIV (BTstack gives
 * the same key) and the command again; a central with a wrong key (0x3D at
 * LL_START_ENC_RSP); a link on the spec's sample data (LTK, SKD, IV: the
 * session key in the context and both encrypted LL_START_ENC_RSP PDUs as
 * the spec lists them); Rand and EDIV zero: BTstack's negative reply, the
 * bond safety guard (the link ended with LL_TERMINATE_IND 0x13, never
 * LL_REJECT_EXT_IND or LL_REJECT_IND; with CTRL_KEY_MISSING 1, which
 * check.sh builds too, LL_REJECT_IND or LL_REJECT_EXT_IND 0x06 by the
 * central's features, the link up unencrypted, the app's data both ways
 * after it, nothing more to BTstack; after a pause LL_TERMINATE_IND 0x06);
 * a link ended by the central; BT OFF;
 * in the raw mode (BT INIT): LE Encrypt against the AES zero vector and
 * FIPS-197 (through the engine and through the HCI command), an unknown
 * command answered with status 0x01.
 *
 * Classic (M5.2): the init with BTstack's classic commands (SSP mode, class
 * of device, name, EIR, page timeout, link policy, scan enable), all
 * answered with status 0; BT IRQMASK unknown; a link key stored in BTstack's
 * TLV store; the phone pages us: Connection Request, BTstack's Accept,
 * Connection Complete, the phone's authentication (Link Key Request, the
 * stored key, its SRES right) and its encryption start (E0 on, the context
 * key right, Encryption Change), LMP_max_slot 5; SDP: our A2DP sink record;
 * AVDTP Discover, Get Capabilities, Set Configuration (SBC 44.1 kHz joint
 * stereo, bitpool 2..53), Open, the media channel, Start; 140 media packets
 * of 608 bytes, each in two DH5 pieces, all reaching the sink whole and
 * decoded by the SBC decoder into the player; AVRCP from the phone, its
 * SetAbsoluteVolume (at connect answered with ours, stage 5 D9; later
 * applied); an LE central and the app's GATT steps while the stream runs,
 * 140 more packets with both links up, the heap peaks; the LE link ends,
 * then the phone's detach, the stream and AVRCP closed. The reconnect at
 * radio start (stage 5 D7) on our controller, which pages since M5.4: with
 * nobody answering every Create Connection ends with 0x04 after its page
 * train, the window ends after 30 s; the phone (test/host_ctrl.c's model as
 * slave) answers our first page: we are the master, no Role Change, BT
 * STATUS central, BTstack's stored key in our challenge, our encryption
 * start, A2DP from the phone up to a stream start and 140 media packets
 * from it in DH5; again, and the phone's own page gets through between two
 * of our pages (page scan only between them): paging stopped, the link
 * kept; AVDTP before encryption: BTstack reads the features (pages 0 and 1)
 * and ends the link with 0x05 (Core spec Vol 3 Part C 5.2.2.2), never key
 * missing; the phone again with its own authentication and encryption,
 * A2DP and 70 media packets. The role switch (M5.4, m5-classic-trace.md 43):
 * the reconnect pages, the phone answers our host connection request with
 * the switch (L51; our features offer it, Create Connection allows it):
 * Role Change before Connection Complete, BTstack's connection as slave,
 * its stored key in our challenge (TID 1), its encryption as slave (the
 * phone, now master, runs key size and start), A2DP from the phone up to a
 * stream start and 140 media packets from it as master in DH5.
 *
 * Pairing (M5.3, Secure Simple Pairing with P-192 on our controller): a new
 * phone (another address, no key) pairs outside pairing mode: IO Capability
 * Response and Request, bt_host.c ends the link (our LMP_detach 0x13), no
 * reply, no key, never key missing; BT PAIR, the phone pairs again (it
 * initiates, Just Works on our side): BTstack's IO capabilities as the
 * phone got them (NoInputNoOutput, no OOB, 0x04), its auto accepted
 * confirmation, Simple Pairing Complete 0, Link Key Notification, the
 * phone's checks of our commitment and check value, the mutual
 * authentication both ways, the key in BTstack's TLV store equal to the
 * phone's with type 0x04, E0 on with it; the phone back with that key:
 * Link Key Request answered from the store, its SRES check, E0, A2DP up to
 * a stream start.
 *
 * The helper on our controller (plan 20 M8.1, built with -DMAINT=1 as
 * build/host_ownhost-maint, with the real step engine platform/updstep.c and
 * updproto.c; main runs only these checks, section "the helper" below): the
 * boot with the saved setting bt off, the radio started at 5 s all the same,
 * the generator's first seed before it; no LE advertising; the pairing
 * window: a new phone pairs outside pairing mode while no classic key is
 * stored, another phone is refused once one is; the paired phone back: no
 * Audio Sink SDP record, the update link's Serial Port record on channel 7,
 * AVDTP and AVCTP refused (PSM not supported), no sink, no AVRCP; RFCOMM by
 * hand on its encrypted link (multiplexer, PN, server channel 7, MSC): READY
 * v2 with both slots and the build, a PING answered, the link closed when
 * the phone leaves; BT OFF and BT ON leave the saved setting alone; BT
 * FORGET, then BT_MAINT_PAIR_MS after the boot the window's end, and a new
 * phone refused with no key stored.
 */
#define HOST_CTRL_LIB 1
#define HOST_OWN_ADC 1			/* the ADC stubs below, not host_ctrl.c's */
#include "host_ctrl.c"

#include "audio.h"
#include "a2dp.h"
#include "hci_link.h"
#include "bt_host.h"
#include "btstack_config.h"
#include "hci.h"
#include "gap.h"
#include "ble/att_server.h"
#include "updproto.h"

#define HANDLE          0x0001U		/* ctrl_hci.c's one link */
#define CMD_UUID        "\xeb\x4a\xfc\x21\x2a\xbc\x6d\xba\x8c\x42\xef\x3f\x01\xd1\x64\x94"
#define REPLY_UUID      "\xeb\x4a\xfc\x21\x2a\xbc\x6d\xba\x8c\x42\xef\x3f\x02\xd1\x64\x94"
#define SVC_UUID        "\xeb\x4a\xfc\x21\x2a\xbc\x6d\xba\x8c\x42\xef\x3f\x00\xd1\x64\x94"
#define CMD_HANDLE      0x000CU		/* timebox.gatt's command value (checked by the discovery) */
#define REPLY_HANDLE    0x000EU		/* and its reply value */
#define NAME_HANDLE     0x0003U		/* the GAP device name */
#define CCC_HANDLE      0x000FU		/* the reply's client configuration (checked by the log) */
#define ENC_SCRIPT      "idle:3,feature,idle:2,enc:0f020304050607087856,idle:4000"
				/* Rand 0x080706050403020f (BTstack: key size 16, not
				 * authenticated), EDIV 0x5678 */

/* ---- fakes of the rest of the firmware --------------------------------------------------------- */

static struct heap gheap;
static uint8_t gheap_mem[96 * 1024] __attribute__((aligned(8)));

void *mem_alloc(uint32_t n)
{
	return heap_alloc(&gheap, n);
}

void mem_free(void *p)
{
	heap_free(&gheap, p);
}

void mem_stats(struct heap_stats *s)
{
	heap_get_stats(&gheap, s);
}

/* the flash: BOARD (as host_ctrl.c's) and the key region */
static uint8_t keyflash[FLASH_KEYS_SIZE];
static uint32_t key_writes, key_erases;

static int in_keys(uint32_t a)
{
	return a >= FLASH_KEYS_START && a < FLASH_KEYS_START + FLASH_KEYS_SIZE;
}

uint32_t flash_read(uint32_t addr, void *dst, uint32_t len)
{
	uint8_t *d = dst;
	uint32_t i, a;

	for (i = 0; i < len; i++) {
		a = addr + i;
		if (in_keys(a))
			d[i] = keyflash[a - FLASH_KEYS_START];
		else
			d[i] = a - board_file.off == 0x40U + BOARD_BT_TRIM ? 0x55 : 0;
	}
	return 1;
}

enum flash_err flash_program_bytes(uint32_t addr, const void *src, uint32_t len)
{
	const uint8_t *s = src;
	uint32_t i;

	if (!in_keys(addr) || !in_keys(addr + len - 1U))
		return FLASH_E_BOUNDS;
	for (i = 0; i < len; i++)
		keyflash[addr + i - FLASH_KEYS_START] &= s[i];
	key_writes++;
	return FLASH_OK;
}

enum flash_err flash_keys_erase(uint32_t addr)
{
	if (!in_keys(addr) || addr % FLASH_SECTOR)
		return FLASH_E_BOUNDS;
	memset(keyflash + (addr - FLASH_KEYS_START), 0xFF, FLASH_SECTOR);
	key_erases++;
	return FLASH_OK;
}

uint32_t bt_gatt_db_version = 1;	/* bt_host.h: the host tests set it (BT_HOST) */

static struct settings cur_settings = {
	.auto_connect = 1,		/* plan 23: the firmware's default; D7 and the search page */
};
static uint32_t settings_updates;

const struct settings *settings_get(void)
{
	return &cur_settings;
}

void settings_update(const struct settings *s, const char *why)
{
	(void)why;
	settings_updates++;
	cur_settings = *s;
}

/* M5.2: the player as far as bt_host.c's A2DP sink uses it (as test/host_bt.c's): the ring
 * from the heap, one block of AUDIO_BLOCK_FRAMES pulled from the source every block period
 * of virtual time (pl_pump, from the main loop), the source closed at AUDIO_FILL_END */
static struct {
	struct audio_source *src;
	void *ring;
	uint64_t last_us, acc;
	uint32_t plays, stops, blocks, frames, ends;
} pl;

static void pl_close(void)
{
	struct audio_source *s = pl.src;

	pl.src = 0;
	if (pl.ring)
		mem_free(pl.ring);
	pl.ring = 0;
	if (s && s->close)
		s->close(s);
}

int audio_play_source(struct audio_source *s)
{
	if (pl.src)
		pl_close();
	pl.ring = mem_alloc(AUDIO_RING_BLOCKS * AUDIO_BLOCK_BYTES);
	if (!pl.ring || (s->open && s->open(s))) {
		if (pl.ring)
			mem_free(pl.ring);
		pl.ring = 0;
		return -1;
	}
	pl.src = s;
	pl.plays++;
	pl.last_us = now_us;
	pl.acc = 0;
	return 0;
}

void audio_stop(void)
{
	if (pl.src) {
		pl.stops++;
		pl_close();
	}
}

/* bt_upd.c saves the pending settings before the update link's reboot (main 1e63081; host_bt's case 43
 * checks the order); no settings store here */
void settings_flush(void)
{
}

static void pl_pump(void)
{
	static const uint64_t block = (uint64_t)AUDIO_BLOCK_FRAMES * 1000000U;
	int16_t b[2 * AUDIO_BLOCK_FRAMES];
	int32_t n;

	if (!pl.src)
		return;
	pl.acc += (now_us - pl.last_us) * pl.src->rate;
	pl.last_us = now_us;
	while (pl.src && pl.acc >= block) {
		pl.acc -= block;
		n = pl.src->fill(pl.src, b, AUDIO_BLOCK_FRAMES);
		if (n == AUDIO_FILL_END) {
			pl.ends++;
			pl_close();
			break;
		}
		pl.blocks++;
		pl.frames += n > 0 ? (uint32_t)n : 0;
	}
}

uint32_t audio_busy(void)
{
	return pl.src != 0;
}

void audio_get_status(struct audio_status *s)
{
	memset(s, 0, sizeof(*s));
}

void media_hold(uint32_t on)
{
	(void)on;
}

void vis_update(void)
{
}

void vis_stream(const struct audio_source *s)
{
	(void)s;
}

static uint32_t vol_sets, vol_last;
void volume_set(uint32_t v, uint32_t origin)
{
	(void)origin;
	vol_sets++;
	vol_last = v;
}

uint32_t volume_from_phone(uint32_t v)
{
	volume_set(v, VOL_PHONE);
	return v;
}

uint32_t alarm_ringing(void)
{
	return 0;
}

void alarm_off(const char *why)
{
	(void)why;
}

/* the update link's slot side (app/slot.c, platform/updstep.c, flash.c's slot guard): not
 * exercised here (test/host_bt.c runs the update link on the fake of our HCI layer); no inactive slot.
 * The MAINT build (plan 20 M8.1) links the real step engine (platform/updstep.c, updproto.c)
 * for its READY and PING; its flash writers below refuse everything */
uint32_t upd_running_slot(void)
{
	return MAINT ? SLOT_A : 0;	/* MAINT: READY v2 names both slots */
}

uint32_t flash_slot_inactive(void)
{
	return MAINT ? SLOT_B : 0;
}

enum flash_err flash_slot_erase(uint32_t addr)
{
	(void)addr;
	return FLASH_E_BOUNDS;
}

enum flash_err flash_slot_write(uint32_t addr, const void *page)
{
	(void)addr;
	(void)page;
	return FLASH_E_BOUNDS;
}

uint32_t slot_job(uint32_t type, uint32_t arg, uint32_t first, char *text, uint32_t size)
{
	(void)type;
	(void)arg;
	(void)first;
	(void)size;
	text[0] = 0;
	return 0;
}

uint32_t slot_note_change(uint32_t slot)
{
	(void)slot;
	return 0;
}

uint32_t slot_switch(uint8_t *work)	/* main 172acf7: the update link's frame buffer as work space */
{
	(void)work;
	return 0;
}

#if MAINT
uint32_t flash_slot_range_ok(uint32_t addr, uint32_t len)
{
	(void)addr;
	(void)len;
	return 0;
}

uint32_t flash_voice_range_ok(uint32_t addr, uint32_t len)
{
	(void)addr;
	(void)len;
	return 0;
}

enum flash_err flash_voice_erase(uint32_t addr)
{
	(void)addr;
	return FLASH_E_BOUNDS;
}

enum flash_err flash_voice_write(uint32_t addr, const void *page)
{
	(void)addr;
	(void)page;
	return FLASH_E_BOUNDS;
}

enum flash_err flash_maint_erase(uint32_t addr)
{
	(void)addr;
	return FLASH_E_BOUNDS;
}

enum flash_err flash_maint_write(uint32_t addr, const void *page)
{
	(void)addr;
	(void)page;
	return FLASH_E_BOUNDS;
}

uint32_t upds_hal_voice(const uint8_t *head, uint32_t len, char *text, uint32_t size)
{
	(void)head;
	(void)len;
	(void)size;
	text[0] = 0;
	return UPD_R_BOUNDS;
}

/* the UART updater's hardware (updproto.c is linked for the step engine; update mode never runs
 * here), as test/host_bt.c's */
static void upd_uart_called(const char *fn)
{
	printf("FAIL %s called (UART update mode)\n", fn);
	fflush(stdout);
	_exit(3);
}

uint32_t upd_hal_rx(uint8_t *b, uint32_t m)
{
	(void)b;
	(void)m;
	upd_uart_called("upd_hal_rx");
	return 0;
}

void upd_hal_tx_line(const char *l)
{
	(void)l;
	upd_uart_called("upd_hal_tx_line");
}

uint32_t upd_hal_now_us(void)
{
	return (uint32_t)now_us;
}

void upd_hal_idle(void)
{
}

uint32_t upd_hal_flash_read(uint32_t a, void *b, uint32_t n)
{
	(void)a;
	(void)b;
	(void)n;
	upd_uart_called("upd_hal_flash_read");
	return 0;
}

uint32_t upd_hal_flash_write(uint32_t a, const void *b, uint32_t n)
{
	(void)a;
	(void)b;
	(void)n;
	upd_uart_called("upd_hal_flash_write");
	return 0;
}

uint32_t upd_hal_flash_erase(uint32_t a, uint32_t n)
{
	(void)a;
	(void)n;
	upd_uart_called("upd_hal_flash_erase");
	return 0;
}

void upd_hal_reboot(void)
{
	upd_uart_called("upd_hal_reboot");
	_exit(3);
}
#else
void upds_open(struct upds *s, uint8_t *buf, uint8_t *page, const char *build, uint32_t slot,
	       uint32_t running)
{
	(void)s;
	(void)buf;
	(void)page;
	(void)build;
	(void)slot;
	(void)running;
}

void upds_rx(struct upds *s, const uint8_t *p, uint32_t n, uint32_t now)
{
	(void)s;
	(void)p;
	(void)n;
	(void)now;
}

uint32_t upds_step(struct upds *s, uint32_t now)
{
	(void)s;
	(void)now;
	return 0;
}

uint32_t upds_busy(const struct upds *s)
{
	(void)s;
	return 0;
}
#endif

const char *effect_play(uint32_t fx)
{
	(void)fx;
	return 0;
}

static uint32_t bridged;
void cmd_handle(const char *line)
{
	bridged++;
	log_bare("@@CMD %s", line);
}

static void (*capture)(const char *s, uint32_t n);
void log_set_capture(void (*fn)(const char *s, uint32_t n))
{
	capture = fn;
}

/* raw pieces of reply lines: one log line per newline */
static char raw_line[600];
static uint32_t raw_n;
void log_raw(const char *s, uint32_t n)
{
	uint32_t i;

	for (i = 0; i < n; i++) {
		if (s[i] == '\n' || raw_n + 1U >= sizeof(raw_line)) {
			raw_line[raw_n] = 0;
			log_bare("%s", raw_line);
			raw_n = 0;
			continue;
		}
		raw_line[raw_n++] = s[i];
	}
}

uint32_t rtc_read(struct caltime *t, uint32_t raw[3])
{
	memset(t, 0, sizeof(*t));
	raw[0] = 0x1234;
	raw[1] = 0x5678;
	raw[2] = 0x9ABC;
	return 1;
}

uint32_t adc_ain_read(uint32_t *raw)
{
	*raw = 1000U + (uint32_t)(now_us % 37U);
	return 1;
}

uint32_t adc_vbat_read(uint32_t *raw)
{
	*raw = 700U + (uint32_t)(now_us % 29U);
	return 1;
}

uint32_t adc_aux_read(uint32_t *raw)
{
	*raw = 0;
	return 0;
}

void power_soft_reset(void)
{
	printf("FAIL power_soft_reset called (BTstack abort?)\n");
	exit(1);
}

static void (*loop_hook)(void);
void platform_set_loop_hook(void (*fn)(void))
{
	loop_hook = fn;
}

/* ---- what crosses the HCI (ld --wrap of the HCI layer's three entries) -------------------------- */

#define REC_N 8192U

static struct {
	uint32_t n;
	uint16_t op[REC_N];
} cmds;

static struct up_rec {
	uint8_t type, code, sub, status;
	uint16_t op;
	uint8_t b[24];			/* the first bytes */
	uint32_t len;
} ups[REC_N];
static uint32_t ups_n;
static uint32_t acl_down, acl_down_bytes, acl_refused, acl_up, nocp_n;

int __real_ctrl_hci_cmd(const uint8_t *p, uint32_t n);
int __real_ctrl_hci_acl(const uint8_t *p, uint32_t n);
uint32_t __real_bt_ring_get(uint32_t *type, uint8_t *buf, uint32_t max);
int __wrap_ctrl_hci_cmd(const uint8_t *p, uint32_t n);
int __wrap_ctrl_hci_acl(const uint8_t *p, uint32_t n);
uint32_t __wrap_bt_ring_get(uint32_t *type, uint8_t *buf, uint32_t max);

int __wrap_ctrl_hci_cmd(const uint8_t *p, uint32_t n)
{
	if (n >= 2 && cmds.n < REC_N)
		cmds.op[cmds.n++] = (uint16_t)(p[0] | p[1] << 8);
	return __real_ctrl_hci_cmd(p, n);
}

int __wrap_ctrl_hci_acl(const uint8_t *p, uint32_t n)
{
	int r = __real_ctrl_hci_acl(p, n);

	if (r)
		acl_refused++;
	else {
		acl_down++;
		acl_down_bytes += n - 4U;
	}
	return r;
}

/* the encryption (ld --wrap of two link layer entries the HCI layer calls):
 * the key BTstack gives goes to the central too (it holds the same bond);
 * with kat set, the spec's sample data instead (Vol 6, Part C, 1: LTK,
 * SKDs, IVs; the central sends its SKDm, IVm, Rand and EDIV) */
static struct {
	int kat;
	uint8_t ltk[16];		/* BTstack's last key, least significant byte first */
	uint8_t skds[8], ivs[4];	/* the last ones the link layer got */
	uint32_t replies;
} wr;

static const uint8_t kat_ltk[16] = { 0xBF, 0x01, 0xFB, 0x9D, 0x4E, 0xF3, 0xBC, 0x36,
				     0xD8, 0x74, 0xF5, 0x39, 0x41, 0x38, 0x68, 0x4C };
static const uint8_t kat_skds[8] = { 0x79, 0x68, 0x57, 0x46, 0x35, 0x24, 0x13, 0x02 };
static const uint8_t kat_ivs[4] = { 0xBE, 0xBA, 0xAF, 0xDE };
/* SK 0x99AD1B5226A37E3E058E3B8E27C2C666, least significant byte first */
static const uint8_t kat_sk[16] = { 0x66, 0xC6, 0xC2, 0x27, 0x8E, 0x3B, 0x8E, 0x05,
				    0x3E, 0x7E, 0xA3, 0x26, 0x52, 0x1B, 0xAD, 0x99 };

void __real_ctrl_link_enc_rand(const uint8_t skds[8], const uint8_t ivs[4]);
void __wrap_ctrl_link_enc_rand(const uint8_t skds[8], const uint8_t ivs[4]);
uint32_t __real_ctrl_link_ltk_reply(const uint8_t ltk[16]);
uint32_t __wrap_ctrl_link_ltk_reply(const uint8_t ltk[16]);

void __wrap_ctrl_link_enc_rand(const uint8_t skds[8], const uint8_t ivs[4])
{
	if (wr.kat) {
		skds = kat_skds;
		ivs = kat_ivs;
	}
	memcpy(wr.skds, skds, 8);
	memcpy(wr.ivs, ivs, 4);
	__real_ctrl_link_enc_rand(skds, ivs);
}

uint32_t __wrap_ctrl_link_ltk_reply(const uint8_t ltk[16])
{
	memcpy(wr.ltk, ltk, 16);
	wr.replies++;
	if (wr.kat)
		ltk = kat_ltk;
	memcpy(cen.cr.ltk, ltk, 16);
	return __real_ctrl_link_ltk_reply(ltk);
}

uint32_t __wrap_bt_ring_get(uint32_t *type, uint8_t *buf, uint32_t max)
{
	uint32_t n = __real_bt_ring_get(type, buf, max);
	struct up_rec *u;

	if (!n || ups_n >= REC_N)
		return n;
	u = &ups[ups_n++];
	memset(u, 0, sizeof(*u));
	u->type = (uint8_t)*type;
	u->len = n;
	memcpy(u->b, buf, n < sizeof(u->b) ? n : sizeof(u->b));
	if (*type == HCI_LINK_UP_EVENT) {
		u->code = buf[0];
		if (buf[0] == 0x0E && n >= 6) {
			u->op = (uint16_t)(buf[3] | buf[4] << 8);
			u->status = buf[5];
		} else if (buf[0] == 0x0F && n >= 6) {
			u->op = (uint16_t)(buf[4] | buf[5] << 8);
			u->status = buf[2];
		} else if (buf[0] == 0x3E && n >= 3) {
			u->sub = buf[2];
		} else if (buf[0] == 0x13) {
			nocp_n += n >= 7 ? (uint32_t)(buf[5] | buf[6] << 8) : 0;
		}
	} else {
		acl_up++;
	}
	return n;
}

static uint32_t sent(uint16_t op)
{
	uint32_t i, k = 0;

	for (i = 0; i < cmds.n; i++)
		k += cmds.op[i] == op;
	return k;
}

/* the answers BTstack got for op: count, and *bad those with a non-zero status */
static uint32_t answered_ok(uint16_t op, uint32_t *bad)
{
	uint32_t i, k = 0;

	*bad = 0;
	for (i = 0; i < ups_n; i++)
		if ((ups[i].code == 0x0E || ups[i].code == 0x0F) && ups[i].op == op) {
			k++;
			*bad += ups[i].status != 0;
		}
	return k;
}

static uint32_t up_events(uint8_t code, uint8_t sub, uint32_t from)
{
	uint32_t i, k = 0;

	for (i = from; i < ups_n; i++)
		k += ups[i].type == HCI_LINK_UP_EVENT && ups[i].code == code && (!sub || ups[i].sub == sub);
	return k;
}

static const struct up_rec *last_up(uint8_t code, uint8_t sub)
{
	uint32_t i;

	for (i = ups_n; i > 0; i--)
		if (ups[i - 1].type == HCI_LINK_UP_EVENT && ups[i - 1].code == code &&
		    (!sub || ups[i - 1].sub == sub))
			return &ups[i - 1];
	return 0;
}

/* ---- the main loop ------------------------------------------------------------------------------- */

static void ph_poll(void);

static void pump(uint64_t us)
{
	uint64_t end = now_us + us;

	while (now_us < end) {
		advance_to(now_us + STEP_US < end ? now_us + STEP_US : end);
		swt_run(&timers, now_us);
		if (loop_hook)
			loop_hook();
		ph_poll();		/* the classic phone (M5.2) */
		pl_pump();
	}
}

/* pump until cond() or at most us; 1 if cond() came true */
static int pump_until(int (*cond)(void), uint64_t us)
{
	uint64_t end = now_us + us;

	while (now_us < end) {
		if (cond())
			return 1;
		pump(1000);
	}
	return cond();
}

static void bt(const char *args)
{
	reply[0] = 0;
	bt_cmd(args);
}

static void own(const char *args)
{
	reply[0] = 0;
	own_cmd(args);
}

static int has_line(const char *text)
{
	return strstr(logbuf, text) != 0;
}

/* ---- the GATT client of the central ---------------------------------------------------------------- */

enum { GC_IDLE, GC_MTU, GC_SVC, GC_CHR, GC_NAME, GC_WRITE, GC_DONE };

static struct {
	int state;
	uint32_t frag;			/* the central's largest PDU payload (27, 251 after LL_LENGTH) */
	uint8_t sdu[1024];
	uint32_t n, want, active;
	uint32_t mtu;
	uint16_t svc_start, svc_end, next;
	uint16_t cmd_h, reply_h;
	uint32_t write_err, write_err_handle, write_req, name_ok;
	char name[32];
	uint32_t sdus, pdus_in, starts_in, bad_llid;
	uint32_t notes;
	uint8_t note[1024];
	uint32_t note_n, note_pdus, note_starts;
	uint32_t pdu_max;		/* the largest data PDU received */
	uint32_t err_long, err_long_handle;	/* the 400 byte write's answer */
	uint32_t write_ok, write_rsp;	/* Write Responses: to the command write, to others */
} gc;

static uint16_t r16(const uint8_t *p)
{
	return (uint16_t)(p[0] | p[1] << 8);
}

/* an ATT PDU from the central as one L2CAP SDU on CID 4, cut to gc.frag */
static void gc_send(const uint8_t *att, uint32_t n, const char *tag)
{
	uint8_t sdu[1024];
	uint32_t at = 0, k;

	sdu[0] = (uint8_t)n;
	sdu[1] = (uint8_t)(n >> 8);
	sdu[2] = 4;
	sdu[3] = 0;
	memcpy(sdu + 4, att, n);
	n += 4;
	while (at < n) {
		k = n - at < gc.frag ? n - at : gc.frag;
		cen_queue(at ? 1 : 2, sdu + at, (int)k, tag);
		at += k;
	}
}

static void gc_group(uint16_t start)
{
	uint8_t q[7] = { 0x10, (uint8_t)start, (uint8_t)(start >> 8), 0xFF, 0xFF, 0x00, 0x28 };

	gc.state = GC_SVC;
	gc_send(q, 7, "groups");
}

static void gc_chars(uint16_t start)
{
	uint8_t q[7] = { 0x08, (uint8_t)start, (uint8_t)(start >> 8), (uint8_t)gc.svc_end,
			 (uint8_t)(gc.svc_end >> 8), 0x03, 0x28 };

	gc.state = GC_CHR;
	gc_send(q, 7, "chars");
}

static void gc_att(const uint8_t *a, uint32_t n)
{
	uint32_t i, len;
	uint16_t h, end;
	uint8_t q[8];

	switch (a[0]) {
	case 0x03:			/* Exchange MTU Response */
		gc.mtu = r16(a + 1);
		gc_group(1);
		break;
	case 0x11:			/* Read By Group Type Response */
		len = a[1];
		end = 0;
		for (i = 2; len >= 4 && i + len <= n; i += len) {
			end = r16(a + i + 2);
			if (len == 20 && !memcmp(a + i + 4, SVC_UUID, 16)) {
				gc.svc_start = r16(a + i);
				gc.svc_end = end;
			}
		}
		if (end && end != 0xFFFF)
			gc_group((uint16_t)(end + 1U));
		else if (gc.svc_start)
			gc_chars(gc.svc_start);
		break;
	case 0x09:			/* Read By Type Response: characteristics */
		len = a[1];
		h = 0;
		for (i = 2; len >= 7 && i + len <= n; i += len) {
			h = r16(a + i);
			if (len == 21 && !memcmp(a + i + 5, CMD_UUID, 16))
				gc.cmd_h = r16(a + i + 3);
			if (len == 21 && !memcmp(a + i + 5, REPLY_UUID, 16))
				gc.reply_h = r16(a + i + 3);
		}
		if (h && h < gc.svc_end)
			gc_chars((uint16_t)(h + 1U));
		else
			goto name;
		break;
	case 0x0B:			/* Read Response: the device name */
		len = n - 1U < sizeof(gc.name) - 1U ? n - 1U : sizeof(gc.name) - 1U;
		memcpy(gc.name, a + 1, len);
		gc.name[len] = 0;
		gc.name_ok = 1;
		gc.state = GC_WRITE;
		q[0] = 0x12;		/* Write Request: "PING" to the command */
		q[1] = (uint8_t)gc.cmd_h;
		q[2] = (uint8_t)(gc.cmd_h >> 8);
		memcpy(q + 3, "PING", 4);
		gc.write_req++;
		gc_send(q, 7, "write");
		break;
	case 0x01:			/* Error Response: request, handle, code */
		if (a[1] == 0x10 && a[4] == 0x0A) {	/* the end of the services */
			if (gc.svc_start)
				gc_chars(gc.svc_start);
		} else if (a[1] == 0x08 && a[4] == 0x0A) {
			goto name;
		} else if (a[1] == 0x12 && gc.state == GC_WRITE) {
			gc.write_err = a[4];
			gc.write_err_handle = r16(a + 2);
			gc.state = GC_DONE;
		} else if (a[1] == 0x12 && gc.state == GC_DONE) {
			gc.err_long = a[4];
			gc.err_long_handle = r16(a + 2);
		}
		break;
	case 0x13:			/* Write Response */
		if (gc.state == GC_WRITE) {
			gc.write_ok++;
			gc.state = GC_DONE;
		} else {
			gc.write_rsp++;
		}
		break;
	case 0x1B:			/* Handle Value Notification */
		gc.notes++;
		gc.note_n = n;
		memcpy(gc.note, a, n < sizeof(gc.note) ? n : sizeof(gc.note));
		break;
	default:
		break;
	}
	return;
name:
	gc.state = GC_NAME;
	q[0] = 0x0A;			/* Read Request */
	q[1] = NAME_HANDLE & 0xFF;
	q[2] = NAME_HANDLE >> 8;
	gc_send(q, 3, "name");
}

/* the peripheral's data PDUs (host_ctrl.c's cen_data_hook) */
static uint32_t pdus_this_sdu, starts_this_sdu;

static void gc_pdu(const struct crx *r)
{
	gc.pdus_in++;
	if ((uint32_t)r->len > gc.pdu_max)
		gc.pdu_max = (uint32_t)r->len;
	if (r->llid == 2) {
		gc.starts_in++;
		if (gc.active)
			gc.bad_llid++;	/* a start before the last SDU was whole */
		gc.n = 0;
		gc.active = 1;
		pdus_this_sdu = 0;
		starts_this_sdu = 1;
	} else if (!gc.active) {
		gc.bad_llid++;
		return;
	}
	pdus_this_sdu++;
	if (gc.n + (uint32_t)r->len > sizeof(gc.sdu)) {
		gc.bad_llid++;
		gc.active = 0;
		return;
	}
	memcpy(gc.sdu + gc.n, r->b, (size_t)r->len);
	gc.n += (uint32_t)r->len;
	if (gc.n < 4 || gc.n < 4U + r16(gc.sdu))
		return;
	gc.active = 0;
	gc.sdus++;
	if (r16(gc.sdu + 2) != 4)
		return;			/* not ATT (L2CAP signalling) */
	if (gc.sdu[4] == 0x1B) {
		gc.note_pdus = pdus_this_sdu;
		gc.note_starts = starts_this_sdu;
	}
	gc_att(gc.sdu + 4, r16(gc.sdu));
}

/* ---- helpers of the checks ------------------------------------------------------------------------ */

static int host_on(void)
{
	return bt_host_state() == BT_ST_ON;
}

static int link_up(void)
{
	return bt_port_links() == 1;
}

static int link_down(void)
{
	return bt_port_links() == 0;
}

static int gc_done(void)
{
	return gc.state == GC_DONE;
}

static int ll_251(void)
{
	struct ctrl_link_stats l;

	ctrl_link_get(&l);
	return l.max_tx == 251 && l.max_rx == 251;
}

static int all_credits(void)
{
	return hci_number_free_acl_slots_for_handle(HANDLE) == (int)CTRL_ACL_N;
}

static uint32_t cen_rx_count(int op)
{
	uint32_t i, k = 0;

	for (i = 0; i < cen.nrx; i++)
		k += cen.rx[i].llid == 3 && cen.rx[i].len && cen.rx[i].b[0] == op;
	return k;
}

static const struct crx *cen_rx_last(int op)
{
	uint32_t i;

	for (i = cen.nrx; i > 0; i--)
		if (cen.rx[i - 1].llid == 3 && cen.rx[i - 1].len && cen.rx[i - 1].b[0] == op)
			return &cen.rx[i - 1];
	return 0;
}

static uint32_t adv_events(void)
{
	struct ctrl_stats s;

	ctrl_get_stats(&s);
	return s.events;
}

static int adv_is_on(void)
{
	struct bt_port_stats ps;

	bt_port_get_stats(&ps);
	return ps.adv != 0;
}

static uint32_t cen_connected_now;

static int cen_up(void)
{
	return cen.connected && link_up();
}

/* a new central, armed for the next advertising events */
static void central(const char *script)
{
	cen_default(script);
	cen.adv_event = 1;
	cen_data_hook = gc_pdu;
	memset(&gc, 0, sizeof(gc));
	gc.frag = 27;
	cen_connected_now = 0;
}

static uint32_t mem_byte(uint32_t a)
{
	return mem[a - BB_LO];
}

/* ---- the checks ------------------------------------------------------------------------------------ */

static void t_init(void)
{
	static const uint16_t need[] = { 0x0C03, 0x1001, 0x1002, 0x1009, 0x1005, 0x1003, 0x0C01, 0x2002,
					 0x0C6D, 0x2001, 0x2006, 0x2008, 0x2009, 0x200A,
					 /* classic (M5.2): SSP, class, name, EIR, page timeout,
					  * link policy, the scans */
					 0x0C56, 0x0C24, 0x0C13, 0x0C52, 0x0C18, 0x080F, 0x0C1A };
	uint32_t i, bad, k, all_bad = 0, unknown = 0;
	struct heap_stats hs;

	log_clear();
	cmds.n = ups_n = 0;		/* what the raw mode sent is not BTstack's */
	acl_down = acl_down_bytes = acl_refused = acl_up = nocp_n = 0;
	bt("ON");
	check(pump_until(host_on, 3000000) && has_line("@@BT on rc=1"),
	      "BT ON: BTstack reaches HCI_STATE_WORKING on our controller (reply \"%s\")", reply);
	pump(300000);			/* its GAP work after WORKING: advertising data, enable */
	for (i = 0; i < sizeof(need) / sizeof(need[0]); i++) {
		k = answered_ok(need[i], &bad);
		check(sent(need[i]) >= 1 && k == sent(need[i]) && !bad,
		      "init: command %04x sent %u time(s), answered %u, with a non-zero status %u", need[i],
		      sent(need[i]), k, bad);
	}
	for (i = 0; i < cmds.n; i++) {
		answered_ok(cmds.op[i], &bad);
		all_bad += bad != 0;
	}
	for (i = 0; i < ups_n; i++)
		unknown += (ups[i].code == 0x0E || ups[i].code == 0x0F) && ups[i].status == 0x01;
	check(!all_bad && !unknown, "init: every command BTstack sent answered with status 0 (%u commands, "
	      "%u unknown)", cmds.n, unknown);
	k = answered_ok(0x2018, &bad);
	check(sent(0x2018) >= 1 && k == sent(0x2018) && !bad, "LE Rand: %u sent, all answered ok",
	      sent(0x2018));
	k = answered_ok(0x2017, &bad);
	/* plan 20 M8.2 S3: answered from the software AES (aes128.c), the hardware engine never started
	 * (device 1's engine hung when a run met an A2DP stream) */
	check(sent(0x2017) >= 1 && k == sent(0x2017) && !bad && mdl.aes == 0,
	      "LE Encrypt (the Security Manager's keys): %u sent, answered ok, from the software AES (%u "
	      "hardware engine runs)", sent(0x2017), mdl.aes);
	printf("INFO commands of the init:");
	for (i = 0; i < cmds.n && i < 40; i++)
		printf(" %04x", cmds.op[i]);
	printf("\n");
	mem_stats(&hs);
	printf("NUM heap_used_after_start %u\n", (unsigned)hs.used);
}

static void t_adv(void)
{
	const uint8_t *bd = bt_hw_addr();
	uint32_t e0, e1, i, ok;
	static const uint8_t scan[18] = { 17, 0x07, 0xeb, 0x4a, 0xfc, 0x21, 0x2a, 0xbc, 0x6d, 0xba,
					  0x8c, 0x42, 0xef, 0x3f, 0x00, 0xd1, 0x64, 0x94 };
	char name[24];

	check(adv_is_on(), "advertising on as BTstack asked (the port saw the enable complete)");
	e0 = adv_events();
	pump(2000000);
	e1 = adv_events();
	check(e1 - e0 >= 7 && e1 - e0 <= 9, "advertising events in 2 s: %u (interval 0x190 = 250 ms "
	      "plus up to 10 ms)", e1 - e0);
	for (i = 0, ok = 1; i < 6; i++)
		ok &= mem_byte(EB_ADVA + i) == bd[i];
	check(ok, "AdvA is the unit's public address (own address type 0, as the normal firmware)");
	snprintf(name, sizeof(name), "%s", bt_host_name());
	check(mem_byte(BB_LE_HDR0) == 6U + 5U + strlen(name),
	      "TxAdd 0 (public) and length 6 + %u in 0x4F0A00 (%02x)", (unsigned)(5U + strlen(name)),
	      mem_byte(BB_LE_HDR0));
	ok = mem_byte(EB_ADV_DATA) == 2 && mem_byte(EB_ADV_DATA + 1) == 1 &&
	     mem_byte(EB_ADV_DATA + 2) == 0x1A && mem_byte(EB_ADV_DATA + 4) == 9 &&
	     !memcmp(mem + (EB_ADV_DATA + 5U - BB_LO), name, strlen(name));
	check(ok, "advertising data: flags 1A and the name %s (bt_host.c's)", name);
	for (i = 0, ok = 1; i < sizeof(scan); i++)
		ok &= mem_byte(EB_SCAN_DATA + i) == scan[i];
	check(ok && mem_byte(BB_LE_SCANLEN) == 6U + sizeof(scan),
	      "scan response data (the app service UUID) at 0x4F1070, 0x4F0A02 = %u",
	      mem_byte(BB_LE_SCANLEN));
	check(mem_byte(BB_LE_TYPE) == 0 && ctrl_link_state() == CTRL_LINK_ARMED,
	      "ADV_IND (type value 0), the CONNECT_IND path armed");
}

static void t_link(void)
{
	const struct up_rec *u;
	struct ctrl_link_stats l;
	uint32_t u0 = ups_n, d0, n0, i, ok, credits;
	uint8_t big[400], q[410];

	log_clear();

	central("idle:3,version,idle:2,feature,idle:2000");
	check(pump_until(cen_up, 2000000), "a central connects: the link is up in BTstack (port links %u)",
	      bt_port_links());
	u = last_up(0x3E, 0x01);
	check(u && u->b[3] == 0 && r16(u->b + 4) == HANDLE && u->b[6] == 1 &&
	      !memcmp(u->b + 8, cen.inita, 6) && up_events(0x3E, 0x01, u0) == 1,
	      "LE Connection Complete: status 0, handle 0001, role peripheral, the central's address");
	check(has_line("bt: le: connected, handle 0001"), "bt_host.c logs the app link up");
	check(!adv_is_on(), "advertising off with the link up");

	/* the app's first steps, with 27 byte PDUs */
	q[0] = 0x02;
	q[1] = 0x05;
	q[2] = 0x02;			/* MTU 517 */
	gc.state = GC_MTU;
	gc_send(q, 3, "mtu");
	check(pump_until(gc_done, 8000000), "GATT client: MTU exchange, discovery, name read and the "
	      "command write done (state %d)", gc.state);
	check(gc.mtu == 517, "ATT MTU %u (BTstack takes 517, HCI_ACL_PAYLOAD_SIZE)", gc.mtu);
	check(gc.svc_start && gc.cmd_h == CMD_HANDLE &&
	      gc.reply_h == REPLY_HANDLE, "the app service %04x..%04x found, command %04x, reply %04x",
	      gc.svc_start, gc.svc_end, gc.cmd_h, gc.reply_h);
	check(gc.name_ok && !strcmp(gc.name, bt_host_name()), "device name read: \"%s\"", gc.name);
	check(gc.write_err_handle == gc.cmd_h && (gc.write_err == 0x05 || gc.write_err == 0x0F),
	      "the command write refused (ATT error %02x): it needs an encrypted link", gc.write_err);
	check(!bridged, "nothing bridged to the command line without encryption");
	check(gc.pdu_max > 0 && gc.pdu_max <= 27 && !gc.bad_llid,
	      "every PDU from us at most 27 bytes before LL_LENGTH (largest %u), the boundaries right",
	      gc.pdu_max);
	check(gc.starts_in < gc.pdus_in, "some L2CAP PDUs were cut by our link layer: %u PDUs, %u starts",
	      gc.pdus_in, gc.starts_in);

	/* a 60 byte notification from BTstack: 67 bytes of L2CAP in 27 byte pieces */
	for (i = 0; i < sizeof(big); i++)
		big[i] = (uint8_t)(i * 7U + 3U);
	n0 = gc.notes;
	check(!att_server_notify(HANDLE, REPLY_HANDLE, big, 60), "a 60 byte notification queued in BTstack");
	pump(600000);
	check(gc.notes == n0 + 1 && gc.note_n == 63 && !memcmp(gc.note + 3, big, 60) &&
	      gc.note_pdus == 3 && gc.note_starts == 1,
	      "it arrives whole in 3 PDUs (LLID 2, 1, 1): %u bytes, %u PDUs", gc.note_n, gc.note_pdus);

	/* LL_LENGTH from the central: 251 both ways */
	d0 = up_events(0x3E, 0x07, 0);
	q[0] = 0x14;
	q[1] = 251;
	q[2] = 0;
	q[3] = 0x48;
	q[4] = 0x08;
	q[5] = 251;
	q[6] = 0;
	q[7] = 0x48;
	q[8] = 0x08;
	cen_queue(3, q, 9, "length");
	check(pump_until(ll_251, 1000000), "LL_LENGTH: 251 bytes each way in force");
	pump(100000);
	u = last_up(0x3E, 0x07);
	check(up_events(0x3E, 0x07, 0) == d0 + 1 && u && r16(u->b + 5) == 251 && r16(u->b + 7) == 2120 &&
	      r16(u->b + 9) == 251 && has_line("bt: le: data length 251 octets out, 251 in"),
	      "LE Data Length Change reaches BTstack: 251 / 2120 us both ways");
	gc.frag = 251;

	/* a 400 byte notification: 407 bytes of L2CAP, two HCI packets, two PDUs */
	n0 = gc.notes;
	d0 = acl_down;
	check(!att_server_notify(HANDLE, REPLY_HANDLE, big, 400), "a 400 byte notification queued");
	pump(600000);
	check(gc.notes == n0 + 1 && gc.note_n == 403 && !memcmp(gc.note + 3, big, 400) &&
	      gc.note_pdus == 2 && gc.pdu_max == 251,
	      "it arrives whole in 2 PDUs of at most 251 (%u bytes, %u PDUs)", gc.note_n, gc.note_pdus);
	check(acl_down - d0 == 2, "BTstack cut it into %u HCI packets (LE buffer 251)", acl_down - d0);

	/* a 400 byte write from the central: two PDUs put together by BTstack */
	q[0] = 0x12;
	q[1] = (uint8_t)gc.cmd_h;
	q[2] = (uint8_t)(gc.cmd_h >> 8);
	memcpy(q + 3, big, 400);
	gc_send(q, 403, "longwrite");
	pump(600000);
	check(gc.err_long_handle == gc.cmd_h && gc.err_long == gc.write_err,
	      "a 400 byte write in 251 byte pieces reaches the GATT server whole (error %02x for "
	      "handle %04x)", gc.err_long, gc.err_long_handle);

	/* flow control */
	pump(200000);
	credits = (uint32_t)hci_number_free_acl_slots_for_handle(HANDLE);
	check(nocp_n == acl_down && credits == CTRL_ACL_N && !acl_refused,
	      "Number Of Completed Packets: %u for %u ACL packets sent, %u of %u credits free, %u refused",
	      nocp_n, acl_down, credits, CTRL_ACL_N, acl_refused);
	ctrl_link_get(&l);
	check(l.acl_done == acl_down && l.acl_in == acl_up, "link layer: %u host packets sent, %u data "
	      "PDUs up (%u ACL packets to BTstack)", l.acl_done, l.acl_in, acl_up);
	for (i = 0, ok = 1; i < ups_n; i++)
		if (ups[i].type == HCI_LINK_UP_ACL)
			ok &= (r16(ups[i].b) & 0x0FFFU) == HANDLE &&
			      ((r16(ups[i].b) >> 12) == 2 || (r16(ups[i].b) >> 12) == 1);
	check(ok, "every ACL packet up: handle 0001, boundary 10 (start) or 01 (continuing)");
}

static void t_update_misses(void)
{
	struct ctrl_link_stats l;
	const struct up_rec *u;
	uint32_t c0 = up_events(0x3E, 0x03, 0), n;
	const char *p;

	log_clear();

	/* the central's script went on idling; now an update and six silent events */
	snprintf(cen.script, sizeof(cen.script), "update:40,idle:40,skip:6,idle:4000");
	cen.sp = 0;
	cen.idle_left = 0;
	pump(2500000);
	ctrl_link_get(&l);
	u = last_up(0x3E, 0x03);
	check(up_events(0x3E, 0x03, 0) == c0 + 1 && u && u->b[3] == 0 && r16(u->b + 6) == 40 &&
	      l.interval == 40 && hci_connection_for_handle(HANDLE) &&
	      hci_connection_for_handle(HANDLE)->le_connection_interval == 40,
	      "LL_CONNECTION_UPDATE_IND: LE Connection Update Complete reaches BTstack at the instant "
	      "(its connection interval now 40)");
	check(has_line("bt: le: connection update:"), "bt_host.c logs the update");
	check(link_up(), "the link stays up through the six silent events");
	own("MISSES");
	n = (uint32_t)ufield(reply, "n");
	check(n >= 6 && ufield(reply, "kept") == (n < CTRL_MISS_N ? n : CTRL_MISS_N) &&
	      ufield(reply, "chans") >= 2, "OWN MISSES: %s", reply);
	p = strstr(logbuf, "@@OWNMISS ");
	check(p != 0, "OWN MISSES lists them (event:channel:ms)");
}

static void t_commands(void)
{
	char line[1100];

	log_clear();

	own("STATUS");
	snprintf(line, sizeof(line), "%s", reply);
	check(!strncmp(line, "@@OWNSTATUS on=0", 16) && strstr(line, " lec=") != 0,
	      "OWN STATUS answers while BTstack runs the radio");
	check(strstr(logbuf, "@@OWNLINK conn=0 up=1") != 0, "OWNLINK shows the link up");
	own("START");
	check(!strcmp(reply, "@@ERR own host"), "OWN START refused while BTstack has the radio (%s)", reply);
	own("ADV 200 conn");
	check(!strcmp(reply, "@@ERR own host"), "OWN ADV refused too");
	bt("PEEK 4F0A80 16");
	check(!strncmp(reply, "@@BTPEEK", 8) || strstr(logbuf, "@@BTPEEK") != 0, "BT PEEK reads the link "
	      "record while the host runs");
	bt("STATUS");
	check(strstr(logbuf, "@@BTSTATUS state=on") != 0 && strstr(logbuf, "@@BTLINK handle=0001 type=le") != 0,
	      "BT STATUS: state on, the LE link listed");
	bt("LE");
	check(strstr(logbuf, "@@BTLE link=up handle=0001") != 0, "BT LE: the app link up");
	bt("IRQMASK 100");
	check(!strcmp(reply, "@@ERR args BT"), "BT IRQMASK (a BBLib2 probe) is not a word on our "
	      "controller (%s)", reply);
	bt("CMD 030c00");
	check(!strcmp(reply, "@@ERR bt host"), "the raw BT CMD refused while the host runs (%s)", reply);
}

static void t_host_disconnect(void)
{
	const struct up_rec *u;
	const struct crx *t;
	uint32_t e0;

	log_clear();

	bt("DISCONNECT");
	check(!strcmp(reply, "@@BT disconnect n=1"), "BT DISCONNECT: %s", reply);
	check(pump_until(link_down, 3000000), "the link goes down");
	t = cen_rx_last(0x02);
	check(t && t->len == 2 && t->b[1] == 0x13, "the central got LL_TERMINATE_IND 0x13");
	u = last_up(0x05, 0);
	check(u && u->b[2] == 0 && r16(u->b + 3) == HANDLE && u->b[5] == 0x16,
	      "Disconnection Complete: reason 0x16 (terminated by the local host)");
	e0 = adv_events();
	pump(1500000);
	check(adv_is_on() && adv_events() - e0 >= 4, "BTstack advertises again (%u events in 1.5 s)",
	      adv_events() - e0);
}

#if CTRL_KEY_MISSING
/* CTRL_KEY_MISSING 1 (Core spec Vol 6 Part B 5.1.3.1): Rand and EDIV zero,
 * BTstack's negative reply: after our LL_ENC_RSP the reject with 0x06 (op
 * 0x0D LL_REJECT_IND, or 0x11 LL_REJECT_EXT_IND for a central with Extended
 * Reject Indication), the link up and unencrypted, the app's data both ways
 * after it, BTstack told nothing but the Command Complete */
static void ltk_reject(const char *feature, int op)
{
	const struct up_rec *u;
	const struct crx *t;
	struct ctrl_link_stats l;
	uint32_t r0 = up_events(0x3E, 0x05, 0), neg0 = sent(0x201B), rep0 = sent(0x201A), ups0, bad;
	int other = op == 0x0D ? 0x11 : 0x0D;
	uint8_t q[3];
	char script[80];

	log_clear();
	pump(500000);
	ups0 = ups_n;
	snprintf(script, sizeof(script), "idle:3,%s,idle:2,enc,idle:4000", feature);
	central(script);
	check(pump_until(cen_up, 2000000), "Rand and EDIV zero (%s): the link is up", feature);
	pump(500000);
	u = last_up(0x3E, 0x05);
	check(up_events(0x3E, 0x05, 0) == r0 + 1 && u && r16(u->b + 13) == 0 && sent(0x201B) == neg0 + 1 &&
	      sent(0x201A) == rep0 && answered_ok(0x201B, &bad) == neg0 + 1 && !bad,
	      "LE Long Term Key Request, BTstack's negative reply (Command Complete, status 0)");
	t = cen_rx_last(op);
	ctrl_link_get(&l);
	check(t && cen_rx_count(op) == 1 && !cen_rx_count(other) &&
	      (op == 0x0D ? t->len == 2 && t->b[1] == 0x06 : t->len == 3 && t->b[1] == 0x03 && t->b[2] == 0x06) &&
	      !t->enc && cen.cr.enc_rsp == 1 && !cen_rx_count(0x05) && !cen_rx_count(0x02) && link_up() &&
	      l.enc == CTRL_ENC_OFF && l.ltk_req == 1 && !l.ltk_guard && !(m16(BB_EN_LEC) & 0x0010U),
	      "LL_ENC_RSP, then %s with 0x06 (plain), no LL_START_ENC_REQ, no LL_TERMINATE_IND; the link "
	      "up, encryption off", op == 0x0D ? "LL_REJECT_IND" : "LL_REJECT_EXT_IND (LL_ENC_REQ)");
	check(has_line("own: LTK negative reply from the host: LL_REJECT(_EXT)_IND 0x06, the link stays"),
	      "the log line");
	q[0] = 0x02;
	q[1] = 0x05;
	q[2] = 0x02;
	gc.state = GC_MTU;
	gc_send(q, 3, "mtu");
	check(pump_until(gc_done, 8000000) && gc.mtu == 517 && gc.write_err_handle == gc.cmd_h &&
	      !cen.cr.tx && !cen.cr.rx, "the app's data both ways after it, plain: MTU, discovery, the "
	      "command write refused (it needs encryption)");
	check(!up_events(0x08, 0, ups0) && !up_events(0x30, 0, ups0) && !up_events(0x05, 0, ups0),
	      "BTstack got no Encryption Change, no Key Refresh Complete, no Disconnection Complete");
	bt("DISCONNECT");
	check(pump_until(link_down, 3000000), "BT DISCONNECT ends it");
	pump(1500000);
}

static int enc_on(void);

/* CTRL_KEY_MISSING 1, after a pause (a key refresh) BTstack has no key: the
 * link ends with LL_TERMINATE_IND 0x06 (5.1.3.1) */
static void ltk_refresh_end(void)
{
	const struct up_rec *u;
	const struct crx *t;
	struct ctrl_link_stats l;
	uint32_t neg0;

	log_clear();
	pump(500000);
	central(ENC_SCRIPT);
	check(pump_until(cen_up, 2000000) && pump_until(enc_on, 3000000), "encrypted link: up");
	neg0 = sent(0x201B);
	snprintf(cen.script, sizeof(cen.script), "pause,idle:4,enc,idle:4000");
	cen.sp = 0;
	cen.idle_left = 0;
	check(pump_until(link_down, 3000000), "a pause, then LL_ENC_REQ with Rand and EDIV zero: the link ends");
	t = cen_rx_last(0x02);
	u = last_up(0x05, 0);
	ctrl_link_get(&l);
	check(sent(0x201B) == neg0 + 1 && cen.cr.pauses == 1 && cen.cr.enc_rsp == 2 && t && t->len == 2 &&
	      t->b[1] == 0x06 && !t->enc && !cen_rx_count(0x0D) && !cen_rx_count(0x11) && l.ltk_guard == 1 &&
	      u && u->b[5] == 0x16,
	      "BTstack's negative reply: LL_TERMINATE_IND 0x06 (plain), no reject; Disconnection Complete 0x16");
	check(has_line("own: LTK negative reply from the host: after a pause, LL_TERMINATE_IND 0x06"),
	      "the log line");
}

static void t_ltk_negative(void)
{
	ltk_reject("feature", 0x0D);
	ltk_reject("feature:25", 0x11);	/* Extended Reject Indication (bit 2) */
	ltk_refresh_end();
}
#else
static void t_ltk_negative(void)
{
	const struct up_rec *u;
	const struct crx *t;
	uint32_t r0 = up_events(0x3E, 0x05, 0), rep0 = sent(0x201A), neg0 = sent(0x201B);
	uint32_t rj0, ri0;
	struct ctrl_link_stats l;

	log_clear();
	pump(500000);
	central("idle:3,feature,idle:2,enc,idle:400");
	rj0 = cen_rx_count(0x11);
	ri0 = cen_rx_count(0x0D);
	check(pump_until(cen_up, 2000000), "Rand and EDIV zero: the link is up");
	check(pump_until(link_down, 3000000), "it ends after LL_ENC_REQ");
	u = last_up(0x3E, 0x05);
	check(up_events(0x3E, 0x05, 0) == r0 + 1 && u && r16(u->b + 3) == HANDLE && u->b[5] == 0 &&
	      r16(u->b + 13) == 0, "LE Long Term Key Request reaches BTstack with the Rand and EDIV of LL_ENC_REQ");
	check(sent(0x201B) == neg0 + 1 && sent(0x201A) == rep0,
	      "BTstack answers with the negative reply (no key for Rand and EDIV zero)");
	t = cen_rx_last(0x02);
	ctrl_link_get(&l);
	check(t && t->b[1] == 0x13 && cen_rx_count(0x11) == rj0 && cen_rx_count(0x0D) == ri0 &&
	      l.ltk_guard == 1 && l.ltk_req == 1 && cen.cr.enc_rsp == 1 && !cen_rx_count(0x05),
	      "the bond safety guard: LL_ENC_RSP, then LL_TERMINATE_IND 0x13 to the central, never "
	      "LL_START_ENC_REQ, LL_REJECT_EXT_IND or LL_REJECT_IND");
	check(has_line("own: LTK negative reply from the host: link ended with LL_TERMINATE_IND 0x13 "
		       "(bond safety guard"), "the log line says why");
	u = last_up(0x05, 0);
	check(u && u->b[5] == 0x16, "Disconnection Complete 0x16");
}
#endif

/* ---- the encryption (part B) ---------------------------------------------------------------------- */

static int enc_on(void)
{
	struct ctrl_link_stats l;

	ctrl_link_get(&l);
	return l.state == CTRL_LINK_UP && l.enc == CTRL_ENC_ON;
}

static int pong_in(void)
{
	return gc.notes && gc.note_n > 9 && gc.note[0] == 0x1B && r16(gc.note + 1) == REPLY_HANDLE &&
	       !memcmp(gc.note + 3, "@@PONG ", 7);
}

/* the crypto context's writes since crlog_n was 0, as tokens: C<control
 * word value>, K key, I IV, T TX counter, R RX counter (a run of writes to
 * one field counted once), E1, E0: 0x4F0114 bit 4 set, cleared */
static void cr_tokens(char *b, size_t n)
{
	uint32_t i, o;
	char t[8], last = 0;
	size_t k = 0;

	b[0] = 0;
	for (i = 0; i < crlog_n; i++) {
		o = crlog[i].a - M_CRYPTO;
		if (crlog[i].a == BB_EN_LEC)
			snprintf(t, sizeof(t), "E%u", (crlog[i].v & 0x10U) ? 1U : 0U);
		else if (o == 0)
			snprintf(t, sizeof(t), "C%x", crlog[i].v);
		else
			snprintf(t, sizeof(t), "%c", o < 0x14U ? 'K' : o < 0x1CU ? 'I' : o < 0x22U ? 'T' : 'R');
		if (t[1] == 0 && t[0] == last)
			continue;
		last = t[1] == 0 ? t[0] : 0;
		k += (size_t)snprintf(b + k, n - k, "%s%s", k ? " " : "", t);
		if (k >= n)
			break;
	}
}

/* the command write "PING" on an encrypted link: accepted, its reply notified */
static void ping_cmd(const char *what)
{
	uint8_t q[7];
	uint32_t ok0 = gc.write_ok;

	gc.notes = 0;
	gc.state = GC_WRITE;
	q[0] = 0x12;
	q[1] = (uint8_t)CMD_HANDLE;
	q[2] = (uint8_t)(CMD_HANDLE >> 8);
	memcpy(q + 3, "PING", 4);
	gc_send(q, 7, "ping");
	pump_until(pong_in, 1000000);
	check(gc.write_ok == ok0 + 1 && pong_in(), "%s: the app's command write accepted (Write Response) "
	      "and its reply notified (\"%.*s\")", what, gc.note_n > 4 ? (int)(gc.note_n - 4) : 0,
	      (const char *)gc.note + 3);
}

/* the session key and IV in the context: the central's own, computed apart */
static int ctx_matches(void)
{
	uint8_t k[16], iv[8];

	ctx_keys(k, iv);
	return !memcmp(k, cen.cr.key, 16) && !memcmp(iv, cen.cr.iv, 8);
}

static void t_ccm_kat(void)
{
	/* Core spec Vol 6, Part C, 1 (LE encryption sample data), most
	 * significant byte first */
	static const uint8_t ltk[16] = { 0x4C, 0x68, 0x38, 0x41, 0x39, 0xF5, 0x74, 0xD8,
					 0x36, 0xBC, 0xF3, 0x4E, 0x9D, 0xFB, 0x01, 0xBF };
	static const uint8_t skd[16] = { 0x02, 0x13, 0x24, 0x35, 0x46, 0x57, 0x68, 0x79,
					 0xAC, 0xBD, 0xCE, 0xDF, 0xE0, 0xF1, 0x02, 0x13 };
	static const uint8_t sk_want[16] = { 0x99, 0xAD, 0x1B, 0x52, 0x26, 0xA3, 0x7E, 0x3E,
					     0x05, 0x8E, 0x3B, 0x8E, 0x27, 0xC2, 0xC6, 0x66 };
	static const uint8_t iv[8] = { 0x24, 0xAB, 0xDC, 0xBA, 0xBE, 0xBA, 0xAF, 0xDE };
	static const uint8_t c_want[5] = { 0x9F, 0xCD, 0xA7, 0xF4, 0x48 };
	static const uint8_t p_want[5] = { 0xA3, 0x4C, 0x13, 0xA4, 0x15 };
	uint8_t sk[16], n[13], b[5];

	aes128(ltk, skd, sk);
	check(!memcmp(sk, sk_want, 16), "sample data: SK = e(LTK, SKD) = 99ad1b52...c2c666");
	le_nonce(n, 0, 1, iv);
	b[0] = 0x06;
	le_ccm(sk, n, 0x0F, b, 1, 0, b + 1);
	check(!memcmp(b, c_want, 5), "sample data: LL_START_ENC_RSP central to peripheral, counter 0: "
	      "06 -> 9f, MIC cda7f448 (the model's AES-CCM)");
	le_nonce(n, 0, 0, iv);
	b[0] = 0x06;
	le_ccm(sk, n, 0x07, b, 1, 0, b + 1);
	check(!memcmp(b, p_want, 5), "sample data: peripheral to central: 06 -> a3, MIC 4c13a415");
	le_ccm(sk, n, 0x07, b, 1, 1, n);
	check(b[0] == 0x06 && !memcmp(n, p_want + 1, 4), "and back: decrypted 06, the same MIC");
}

static void t_enc(void)
{
	const struct up_rec *u;
	const struct crx *t;
	struct ctrl_link_stats l;
	uint32_t e0 = up_events(0x08, 0, 0), r0 = up_events(0x30, 0, 0), rep0 = sent(0x201A), i, n0, d0;
	uint8_t q[410], big[400], k[16], d[16], sk[16], key0[16], iv0[8];
	char tok[600];

	log_clear();
	pump(500000);
	crlog_n = 0;
	central(ENC_SCRIPT);
	check(pump_until(cen_up, 2000000), "encrypted link: up");
	check(pump_until(enc_on, 3000000), "the encryption start is done (link layer state on)");
	pump(100000);
	t = cen_rx_last(0x09);
	check(t && t->len == 9 && (t->b[1] & 0x01) && !(t->b[1] & 0x10),
	      "LL_FEATURE_RSP offers LE Encryption (bit 0), not LE Ping (byte 0 %02x)", t ? t->b[1] : 0);
	u = last_up(0x3E, 0x05);
	check(u && u->b[5] == 0x0F && u->b[12] == 0x08 && r16(u->b + 13) == 0x5678 && sent(0x201A) == rep0 + 1,
	      "LE Long Term Key Request with the Rand and EDIV, BTstack's key reply");
	t = cen_rx_last(0x04);
	check(t && t->len == 13 && !t->enc && !memcmp(t->b + 1, wr.skds, 8) && !memcmp(t->b + 9, wr.ivs, 4) &&
	      cen.cr.enc_rsp == 1, "LL_ENC_RSP (plain): our SKDs and IVs from LE Rand's source");
	/* SK from BTstack's key and SKD, computed here apart from both sides */
	for (i = 0; i < 16; i++)
		k[i] = wr.ltk[15U - i];
	for (i = 0; i < 8; i++) {
		d[15U - i] = cen.cr.skdm[i];
		d[7U - i] = wr.skds[i];
	}
	aes128(k, d, sk);
	ctx_keys(k, iv0);
	check(!memcmp(k, sk, 16) && ctx_matches() && !memcmp(iv0, cen.cr.ivm, 4) && !memcmp(iv0 + 4, wr.ivs, 4),
	      "the crypto context (0x4F13E0): SK = e(LTK, SKDm || SKDs) at +4, IV = IVm || IVs at +0x14, "
	      "as the central's");
	t = cen_rx_last(0x05);
	check(t && t->len == 1 && !t->enc && cen_rx_count(0x05) == 1, "LL_START_ENC_REQ went out plain");
	t = cen_rx_last(0x06);
	check(t && t->enc && cen.cr.starts == 1 && cen.cr.hw_dec >= 1 && !cen.cr.mic_bad && !cen.cr.hw_mic &&
	      cen.cr.have_c && cen.cr.have_p, "LL_START_ENC_RSP both ways encrypted, every MIC good "
	      "(hardware %u decrypted, central %u)", cen.cr.hw_dec, cen.cr.dec_ok);
	u = last_up(0x08, 0);
	check(up_events(0x08, 0, 0) == e0 + 1 && u && u->len == 6 && u->b[2] == 0 && r16(u->b + 3) == HANDLE &&
	      u->b[5] == 1 && up_events(0x30, 0, 0) == r0, "Encryption Change to BTstack: status 0, handle 0001, "
	      "enabled 1");
	check(gap_encryption_key_size(HANDLE) == 16, "BTstack: the link encrypted, key size %u",
	      gap_encryption_key_size(HANDLE));
	cr_tokens(tok, sizeof(tok));
	check(!strcmp(tok, "C4 C0 K I R C5 E1 C5 C0 K I T C7"),
	      "context writes in the trace's order (m4-conn-trace.md 5.4): %s", tok);
	check(has_line("own: link encrypted (encryption start)"), "the log line");

	/* the app link: notifications on, MTU, discovery, the command write */
	q[0] = 0x12;
	q[1] = CCC_HANDLE;
	q[2] = 0;
	q[3] = 0x01;
	q[4] = 0x00;
	gc_send(q, 5, "ccc");
	pump(200000);
	check(gc.write_rsp == 1 && has_line("bt: le: reply notifications on"),
	      "the reply's notifications switched on (CCCD 000f)");
	gc.notes = 0;
	q[0] = 0x02;
	q[1] = 0x05;
	q[2] = 0x02;
	gc.state = GC_MTU;
	gc_send(q, 3, "mtu");
	check(pump_until(gc_done, 8000000) && gc.write_ok == 1 && !gc.write_err,
	      "GATT client: MTU, discovery, name, then the command write accepted (Write Response)");
	pump_until(pong_in, 1000000);
	check(pong_in(), "and its reply notification arrives: \"%.*s\"", gc.note_n > 4 ? (int)(gc.note_n - 4) : 0,
	      (const char *)gc.note + 3);

	/* 251 byte payloads: the length byte counts the MIC (255) */
	q[0] = 0x14;
	q[1] = 251;
	q[2] = 0;
	q[3] = 0x48;
	q[4] = 0x08;
	q[5] = 251;
	q[6] = 0;
	q[7] = 0x48;
	q[8] = 0x08;
	cen_queue(3, q, 9, "length");
	check(pump_until(ll_251, 1000000), "encrypted: LL_LENGTH, 251 bytes each way");
	gc.frag = 251;
	for (i = 0; i < sizeof(big); i++)
		big[i] = (uint8_t)(i * 11U + 5U);
	n0 = gc.notes;
	d0 = gc.pdu_max = 0;
	check(!att_server_notify(HANDLE, REPLY_HANDLE, big, 400), "a 400 byte notification queued");
	pump(600000);
	check(gc.notes == n0 + 1 && gc.note_n == 403 && !memcmp(gc.note + 3, big, 400) && gc.note_pdus == 2 &&
	      gc.pdu_max == 251, "it arrives whole in 2 encrypted PDUs of at most 251 (%u bytes)", gc.note_n);
	d0 = gc.write_rsp;
	q[0] = 0x12;			/* a 400 byte line to the command: too long for it */
	q[1] = (uint8_t)CMD_HANDLE;
	q[2] = 0;
	memset(q + 3, 'x', 400);
	gc_send(q, 403, "longcmd");
	pump(600000);
	ctrl_link_get(&l);
	check(gc.write_rsp == d0 + 1 && cen.cr.air_max == 255 && !cen.cr.hw_mic && !cen.cr.mic_bad &&
	      l.rx_bad == 0 && has_line("bt: le: command of 400 bytes refused"),
	      "the central's 403 byte ATT write in a 251 byte PDU (length byte 255: the MIC) and the rest "
	      "reaches the GATT server whole (largest length byte %u, rxbad %u)", cen.cr.air_max, l.rx_bad);
	pump(300000);
	check(ctx_ctr(M_RXCNT) == cen.cr.txc && ctx_ctr(M_TXCNT) == cen.cr.rxc && cen.cr.txc >= 8 &&
	      cen.cr.rxc >= 8, "packet counters: RX %u = the central's TX %u, TX %u = the central's RX %u",
	      (unsigned)ctx_ctr(M_RXCNT), (unsigned)cen.cr.txc, (unsigned)ctx_ctr(M_TXCNT),
	      (unsigned)cen.cr.rxc);

	/* LL_PING encrypted */
	n0 = cen_rx_count(0x13);
	snprintf(cen.script, sizeof(cen.script), "ping,idle:4000");
	cen.sp = 0;
	cen.idle_left = 0;
	pump(300000);
	t = cen_rx_last(0x13);
	check(cen_rx_count(0x13) == n0 + 1 && t && t->enc && !cen.cr.mic_bad, "LL_PING_REQ answered, encrypted");

	/* key refresh: pause, a new LL_ENC_REQ (a new SKDm), Key Refresh Complete */
	memcpy(key0, cen.cr.key, 16);
	crlog_n = 0;
	e0 = up_events(0x08, 0, 0);
	snprintf(cen.script, sizeof(cen.script), "pause,idle:4,enc:0f020304050607087856,idle:4000");
	cen.sp = 0;
	cen.idle_left = 0;
	pump(1500000);
	u = last_up(0x30, 0);
	ctrl_link_get(&l);
	check(up_events(0x30, 0, 0) == r0 + 1 && u && u->len == 5 && u->b[2] == 0 && r16(u->b + 3) == HANDLE &&
	      up_events(0x08, 0, 0) == e0, "key refresh: Encryption Key Refresh Complete to BTstack (status 0), "
	      "no Encryption Change");
	check(cen.cr.pauses == 1 && cen.cr.starts == 2 && l.enc == CTRL_ENC_ON && l.enc_starts == 2 &&
	      l.enc_refresh == 1 && memcmp(key0, cen.cr.key, 16) && ctx_matches() && !cen.cr.mic_bad &&
	      !cen.cr.hw_mic, "pause (LL_PAUSE_ENC_RSP both ways), the start again, a new session key in the "
	      "context, every MIC good");
	cr_tokens(tok, sizeof(tok));
	check(!strcmp(tok, "C7 C6 C6 C4 E0 C4 C0 K I R C5 E1 C5 C0 K I T C7"),
	      "context writes: RX off at our LL_PAUSE_ENC_RSP, TX off at the central's, then the start: %s",
	      tok);
	check(has_line("own: link encrypted (key refresh)"), "the log line");
	ping_cmd("after the refresh");

	/* a bad MIC: the link ends at once with 0x3D */
	n0 = cen_rx_count(0x02);
	crlog_n = 0;
	snprintf(cen.script, sizeof(cen.script), "badmic,idle:4000");
	cen.sp = 0;
	cen.idle_left = 0;
	check(pump_until(link_down, 1000000), "a PDU with a bad MIC: the link ends");
	u = last_up(0x05, 0);
	ctrl_link_get(&l);
	check(u && r16(u->b + 3) == HANDLE && u->b[5] == 0x3D && cen.cr.hw_mic == 1 && l.reason == 0x3D &&
	      l.why == CTRL_WHY_MIC && l.enc_irq == 1, "Disconnection Complete 0x3D (MIC failure, 0x4F0154 bit 4)");
	pump(200000);
	cr_tokens(tok, sizeof(tok));
	check(cen_rx_count(0x02) == n0 && !strncmp(tok, "E0 C7 C6 C4 ", 12), "nothing sent (no "
	      "LL_TERMINATE_IND), bit 4 masked, both directions off in the vendor's order (then advertising "
	      "clears the context): %s", tok);
	check(has_line("own: link down, reason 0x3d (mic)"), "the log line");
	{	/* plan 20 M8.2 S3: the central's bad PDU acknowledged ours, so data slot 1's
		 * TX status comes in the handler run that ends the link */
		struct ctrl_stats cs;

		ctrl_get_stats(&cs);
		check(!cs.stop_req && !has_line("own controller stop request"),
		      "after the MIC failure: no controller stop (stop request %u, runs with no status %u, "
		      "data slot 1 bits seen %04x)", cs.stop_req, cs.none, cs.st142);
	}
}

static void t_enc_again(void)
{
	const struct up_rec *u;
	uint8_t ltk0[16], q[5];

	/* a reconnect: the same Rand and EDIV, the same key (the stored bond) */
	log_clear();
	memcpy(ltk0, wr.ltk, 16);
	pump(500000);
	central(ENC_SCRIPT);
	check(pump_until(cen_up, 2000000) && pump_until(enc_on, 3000000) && !memcmp(ltk0, wr.ltk, 16) &&
	      !cen.cr.mic_bad && !cen.cr.hw_mic, "reconnect: encrypted again with the same key from BTstack");
	gc.state = GC_IDLE;
	q[0] = 0x12;			/* notifications on again (a new link) */
	q[1] = CCC_HANDLE;
	q[2] = 0;
	q[3] = 0x01;
	q[4] = 0x00;
	gc_send(q, 5, "ccc");
	pump(200000);
	ping_cmd("after the reconnect");
	snprintf(cen.script, sizeof(cen.script), "terminate");
	cen.sp = 0;
	cen.idle_left = 0;
	check(pump_until(link_down, 2000000), "the central ends it");
	u = last_up(0x05, 0);
	check(u && u->b[5] == 0x13, "Disconnection Complete 0x13");

	/* a central with another key: its LL_START_ENC_RSP fails the MIC */
	pump(500000);
	central(ENC_SCRIPT);
	cen.cr.wrong = 1;
	check(pump_until(cen_up, 2000000) && pump_until(link_down, 3000000), "a central with a wrong key: "
	      "the link ends");
	u = last_up(0x05, 0);
	check(u && u->b[5] == 0x3D && cen.cr.hw_mic == 1 && !cen.cr.starts, "at its LL_START_ENC_RSP: MIC "
	      "failure, 0x3D, no LL_START_ENC_RSP from us");

	/* the spec's sample data through the whole start */
	pump(500000);
	wr.kat = 1;
	crlog_n = 0;
	central("idle:3,feature,idle:2,enc:9078563412efcdab7424:1302f1e0dfcebdac24abdcba,idle:20,terminate");
	check(pump_until(cen_up, 2000000) && pump_until(enc_on, 3000000), "sample data link: encrypted");
	check(!memcmp(mem + (M_CRYPTO - BB_LO + 4U), kat_sk, 16) &&
	      !memcmp(mem + (M_CRYPTO - BB_LO + 0x14U), "\x24\xAB\xDC\xBA\xBE\xBA\xAF\xDE", 8),
	      "the context: SK 99ad1b5226a37e3e058e3b8e27c2c666 and IV deafbabebadcab24 (least significant "
	      "byte first), from our AES engine run");
	pump(200000);
	check(cen.cr.have_c && !memcmp(cen.cr.first_c, "\x9F\xCD\xA7\xF4\x48", 5) && cen.cr.have_p &&
	      !memcmp(cen.cr.first_p, "\xA3\x4C\x13\xA4\x15", 5) && !cen.cr.mic_bad && !cen.cr.hw_mic,
	      "LL_START_ENC_RSP on air as the spec lists it: 9f cda7f448 in, a3 4c13a415 out");
	check(pump_until(link_down, 2000000), "and the central ends it");
	wr.kat = 0;
}

static void t_central_terminates(void)
{
	const struct up_rec *u;

	log_clear();

	pump(500000);
	central("idle:5,terminate");
	check(pump_until(cen_up, 2000000), "fourth link: up");
	check(pump_until(link_down, 2000000), "the central ends it");
	u = last_up(0x05, 0);
	check(u && u->b[5] == 0x13, "Disconnection Complete with the central's reason 0x13");
	pump(1000000);
	check(adv_is_on(), "advertising again");
	check(cen.bad_dma == 0 && cen.q_full == 0 && mdl.isr_logs == 0 && mdl.gated == 0,
	      "model: no bad buffer access, central queue never full, no log from the handler, no "
	      "access with the clock gated");
}

/* plan 20 M8.2 S3 (m8-plan.md 10.6, 10.7): with 251 byte PDUs allowed, every event that carries our
 * long PDU must leave room after the expected anchor for the central's empty PDU, T_IFS and ours
 * (80 + 150 + (251 + 10) x 8 us unencrypted); device 1 lost the app's idle links whose anchor sat
 * where the planned entries ended first. 25 anchor positions across a count, a 400 byte
 * notification (two PDUs of 251) on each */
static void t_room(void)
{
	static uint8_t big[400];
	struct ctrl_link_stats l;
	uint32_t k, bad = 0, worst = 0xFFFFFFFFU, short_n = 0, n0, done = 0;
	char first_bad[96] = "";

	log_clear();
	for (k = 0; k < sizeof(big); k++)
		big[k] = (uint8_t)(k * 7U + 3U);
	for (k = 0; k < 25; k++) {
		pump(300000);
		central("idle:3,version,idle:2,feature,idle:2,length,idle:2,mtu,idle:4000");
		cen.anchor_off = 40U + k * 50U;
		if (!pump_until(cen_up, 2000000) || !pump_until(ll_251, 2000000)) {
			bad++;
			continue;
		}
		pump(200000);
		gc.frag = 251;
		n0 = gc.notes;
		if (att_server_notify(HANDLE, REPLY_HANDLE, big, sizeof(big)) == 0)
			pump(600000);
		ctrl_link_get(&l);
		if (gc.notes == n0 + 1)
			done++;
		if (l.tx_room_min < worst)
			worst = l.tx_room_min;
		short_n += l.tx_short;
		if ((l.tx_short || gc.notes != n0 + 1) && !first_bad[0])
			snprintf(first_bad, sizeof(first_bad), "anchor %u: %u short, least room %u us",
				 (unsigned)cen.anchor_off, (unsigned)l.tx_short, (unsigned)l.tx_room_min);
		cen.idle_left = 0;
		snprintf(cen.script + strlen(cen.script), sizeof(cen.script) - strlen(cen.script), "terminate");
		pump_until(link_down, 2000000);
	}
	check(!bad && done == 25, "M8.2 S3 room: 25 links with 251 byte PDUs, the 400 byte notification whole "
	      "on %u (%u not set up)", done, bad);
	check(!short_n && worst >= 80U + 150U + 261U * 8U, "M8.2 S3 room: every event with our PDU in "
	      "flight left room for the exchange (%u short; least room with a long PDU %u us, need %u)%s%s",
	      short_n, worst, 80U + 150U + 261U * 8U, first_bad[0] ? "; first: " : "", first_bad);
}

/* ---- classic (plan 20 M5.2): the phone on test/host_ctrl.c's classic master ---------------------------
 *
 * The master model (cp) pages us, runs its LMP script (features, setup, its authentication with the
 * stored key and the encryption start), answers our own LMP requests and cuts what it sends into the
 * largest packets we allow (DH5 after our LMP_max_slot 5). It hands every whole L2CAP frame it gets
 * from us to cp.fr[] and answers our Configuration Requests itself (with cp.scid); the phone below
 * takes the frames from there each main loop pass (ph_poll) and plays L2CAP, SDP, AVDTP (an SBC
 * source: Discover, Get Capabilities, Set Configuration 44.1 kHz joint stereo bitpool 2..53, Open,
 * the media channel, Start, media packets of 608 bytes: RTP, the payload header and five frames of
 * the canned clip a441j53) and AVRCP (AVCTP, SetAbsoluteVolume) in the Core spec's and the profiles'
 * formats, written apart from BTstack. */
#define PSM_SDP         0x0001U
#define PSM_AVCTP       0x0017U
#define PSM_AVDTP       0x0019U
#define PH_MTU          672U
#define CL_HANDLE       0x0002U		/* ctrl_hci.c's classic link */
#define MEDIA_LEN       608U		/* RTP 12, payload header 1, 5 SBC frames of 119 */
#define MEDIA_US        14512U		/* 5 x 128 samples at 44.1 kHz */
#define CL_BASE         "features,featext:1,version,name,hostconn,setup,idle:2"

extern const uint8_t sbc_clip_a441j53[], sbc_clip_a441j53_end[];
#define CLIP_FLEN       119U

enum { PC_SDP, PC_SIG, PC_MEDIA, PC_AVCTP, PC_RFCOMM, PC_N };	/* PC_RFCOMM: the MAINT checks */

/* the phone's address (the master model's, least significant byte first) */
static const uint8_t ph_bd[6] = { 0xBC, 0x9A, 0x78, 0x56, 0x34, 0x12 };
/* the phone's link key, as BTstack stores and replies it (HCI order) */
static const uint8_t ph_key[16] = { 0x6F, 0x31, 0x0A, 0xC2, 0x55, 0x90, 0x17, 0xE4,
				    0x3B, 0x88, 0xD1, 0x2C, 0x46, 0x7A, 0xB9, 0x05 };

struct ph_ch {
	uint16_t mine, theirs;
	uint32_t asked, result, pend, got_req, got_rsp, closed;
};

static struct {
	struct ph_ch ch[PC_N];
	uint8_t id, label;
	uint8_t av[64];			/* the last AVDTP response to our command */
	uint32_t av_n, av_got, av_sig, av_cmds;	/* av_cmds: AVDTP commands from the unit (accepted) */
	uint8_t sdp[700];
	uint32_t sdp_n, sdp_got;
	uint8_t rc[64];
	uint32_t rc_n, rc_got, rc_cmds;	/* rc_cmds: AVRCP commands from the unit (not implemented) */
	uint32_t unit_conn, info, rejects;
	uint32_t m_on, m_sent, m_max, m_seq, m_ts, m_full;
	uint64_t m_next;
} ph;

static uint16_t be16v(const uint8_t *p)
{
	return (uint16_t)(p[0] << 8 | p[1]);
}

static void ph_reset(void)
{
	uint32_t i;

	memset(&ph, 0, sizeof(ph));
	for (i = 0; i < PC_N; i++)
		ph.ch[i].mine = (uint16_t)(0x0240U + i);
	ph.id = 0x80;			/* apart from the master model's own identifiers */
}

static void ph_sig(uint8_t code, const uint8_t *d, uint32_t n)
{
	cp_sig(code, ph.id++, d, n);
}

static void ph_config(const struct ph_ch *c)
{
	uint8_t r[8] = { (uint8_t)c->theirs, (uint8_t)(c->theirs >> 8), 0, 0, 1, 2,
			 (uint8_t)PH_MTU, (uint8_t)(PH_MTU >> 8) };

	ph_sig(0x04, r, 8);
}

static void ph_open(uint32_t i, uint32_t psm)
{
	struct ph_ch *c = &ph.ch[i];
	uint8_t d[4] = { (uint8_t)psm, (uint8_t)(psm >> 8), (uint8_t)c->mine, (uint8_t)(c->mine >> 8) };

	memset(c, 0, sizeof(*c));
	c->mine = (uint16_t)(0x0240U + i);
	c->asked = 1;
	c->result = 0xFFFF;
	ph_sig(0x02, d, 4);
}

static int ph_is_open(uint32_t i)
{
	const struct ph_ch *c = &ph.ch[i];

	return c->result == 0 && c->theirs && c->got_req && c->got_rsp && !c->closed;
}

static struct ph_ch *ph_by_mine(uint32_t cid)
{
	uint32_t i;

	for (i = 0; i < PC_N; i++)
		if (ph.ch[i].mine == cid)
			return &ph.ch[i];
	return 0;
}

static void ph_send(uint32_t i, const uint8_t *d, uint32_t n)
{
	cp_frame(ph.ch[i].theirs, d, n);
}

/* signalling from the unit (L2CAP CID 1) */
static void ph_on_sig(const uint8_t *f, uint32_t n)
{
	uint32_t at, len, code, id;
	const uint8_t *d;
	struct ph_ch *c;
	uint8_t r[12];

	for (at = 4; at + 4U <= n; at += 4U + len) {
		code = f[at];
		id = f[at + 1];
		len = r16(f + at + 2);
		d = f + at + 4;
		if (at + 4U + len > n)
			break;
		switch (code) {
		case 0x01:		/* command reject */
			ph.rejects++;
			break;
		case 0x02:		/* the unit opens a channel: AVCTP accepted, the rest not supported */
			ph.unit_conn++;
			c = r16(d) == PSM_AVCTP && !ph.ch[PC_AVCTP].theirs ? &ph.ch[PC_AVCTP] : 0;
			r[0] = c ? (uint8_t)c->mine : 0;
			r[1] = c ? (uint8_t)(c->mine >> 8) : 0;
			r[2] = d[2];
			r[3] = d[3];
			r[4] = c ? 0 : 2;
			r[5] = r[6] = r[7] = 0;
			if (c) {
				c->theirs = r16(d + 2);
				c->result = 0;
				cp.scid = c->theirs;	/* the model answers its Configuration Request */
			}
			cp_sig(0x03, id, r, 8);
			if (c)
				ph_config(c);
			break;
		case 0x03:		/* Connection Response: dcid (the unit's), scid (ours), result */
			c = ph_by_mine(r16(d + 2));
			if (!c)
				break;
			c->result = r16(d + 4);
			if (c->result == 1) {
				c->pend++;
			} else if (c->result == 0) {
				c->theirs = r16(d);
				ph_config(c);
			}
			break;
		case 0x04:		/* the unit's Configuration Request: answered by the model */
			c = ph_by_mine(r16(d));
			if (c)
				c->got_req = 1;
			break;
		case 0x05:		/* Configuration Response to ours */
			c = ph_by_mine(r16(d));
			if (c && !r16(d + 4))
				c->got_rsp = 1;
			break;
		case 0x06:		/* the unit closes a channel */
			c = ph_by_mine(r16(d));
			if (c)
				c->closed = 1;
			memcpy(r, d, 4);
			cp_sig(0x07, id, r, 4);
			break;
		case 0x07:		/* Disconnection Response to ours */
			c = ph_by_mine(r16(d + 2));
			if (c)
				c->closed = 1;
			break;
		case 0x0A:		/* Information Request: no extended features, the rest not supported */
			ph.info++;
			r[0] = d[0];
			r[1] = d[1];
			memset(r + 2, 0, 6);
			if (r16(d) == 2) {
				cp_sig(0x0B, id, r, 8);
			} else {
				r[2] = 1;
				cp_sig(0x0B, id, r, 4);
			}
			break;
		default:
			break;
		}
	}
}

static void rf_on_data(const uint8_t *p, uint32_t n);

/* one whole L2CAP frame from the unit */
static void ph_frame(const uint8_t *f, uint32_t n)
{
	uint32_t cid = r16(f + 2), len = n - 4U;
	const uint8_t *p = f + 4;
	uint8_t r[64];

	if (cid == 1) {
		ph_on_sig(f, n);
	} else if (cid == ph.ch[PC_SDP].mine && len <= sizeof(ph.sdp)) {
		memcpy(ph.sdp, p, len);
		ph.sdp_n = len;
		ph.sdp_got = 1;
	} else if (cid == ph.ch[PC_SIG].mine && len >= 2) {
		if ((p[0] & 3U) == 0) {		/* a command of the unit (the delay report): accepted */
			ph.av_cmds++;
			r[0] = (uint8_t)((p[0] & 0xF0U) | 2U);
			r[1] = p[1];
			ph_send(PC_SIG, r, 2);
		} else if ((p[0] >> 4) == ph.label && (p[1] & 0x3FU) == ph.av_sig &&
			   len <= sizeof(ph.av)) {
			memcpy(ph.av, p, len);
			ph.av_n = len;
			ph.av_got = 1;
		}
	} else if (cid == ph.ch[PC_RFCOMM].mine) {
		rf_on_data(p, len);
	} else if (cid == ph.ch[PC_AVCTP].mine && len >= 6) {
		if (!(p[0] & 2U)) {		/* a command of the unit: NOT IMPLEMENTED */
			ph.rc_cmds++;
			if (len <= sizeof(r)) {
				memcpy(r, p, len);
				r[0] |= 2U;
				r[3] = 0x08;
				ph_send(PC_AVCTP, r, len);
			}
		} else if (len <= sizeof(ph.rc)) {
			memcpy(ph.rc, p, len);
			ph.rc_n = len;
			ph.rc_got = 1;
		}
	}
}

/* the media source: one packet every MEDIA_US while m_on, as long as the master's queue has room */
static void ph_media(void)
{
	uint8_t b[MEDIA_LEN];
	uint32_t k, f, clip = (uint32_t)(sbc_clip_a441j53_end - sbc_clip_a441j53) / CLIP_FLEN;

	if (!ph.m_on || ph.m_sent >= ph.m_max || now_us < ph.m_next)
		return;
	if (cp.qw - cp.qr > CP_Q - 4U) {
		ph.m_full++;
		return;
	}
	ph.m_next += MEDIA_US;
	b[0] = 0x80;
	b[1] = 0x60;
	b[2] = (uint8_t)(ph.m_seq >> 8);
	b[3] = (uint8_t)ph.m_seq;
	b[4] = (uint8_t)(ph.m_ts >> 24);
	b[5] = (uint8_t)(ph.m_ts >> 16);
	b[6] = (uint8_t)(ph.m_ts >> 8);
	b[7] = (uint8_t)ph.m_ts;
	b[8] = b[9] = b[10] = 0;
	b[11] = 1;
	b[12] = 5;			/* five frames, not fragmented */
	for (k = 0; k < 5; k++) {
		f = (ph.m_sent * 5U + k) % clip;
		memcpy(b + 13 + k * CLIP_FLEN, sbc_clip_a441j53 + f * CLIP_FLEN, CLIP_FLEN);
	}
	ph_send(PC_MEDIA, b, MEDIA_LEN);
	ph.m_seq++;
	ph.m_ts += 640;
	ph.m_sent++;
}

static void ph_poll(void)
{
	uint32_t i;

	for (i = 0; i < cp.fr_n; i++)
		ph_frame(cp.fr[i].b, (uint32_t)cp.fr[i].len);
	cp.fr_n = 0;
	ph_media();
}

static int ph_av_got(void)
{
	return ph.av_got;
}

/* an AVDTP command (single packet) and its response; NULL without one in 2 s */
static const uint8_t *ph_av(uint8_t sig, const uint8_t *prm, uint32_t n)
{
	uint8_t b[64];

	ph.label = (uint8_t)((ph.label + 1U) & 15U);
	b[0] = (uint8_t)(ph.label << 4);
	b[1] = sig;
	memcpy(b + 2, prm, n);
	ph.av_got = 0;
	ph.av_sig = sig;
	ph_send(PC_SIG, b, n + 2U);
	return pump_until(ph_av_got, 2000000) ? ph.av : 0;
}

static uint32_t ph_open_wait;
static int ph_open_cond(void)
{
	return ph_is_open(ph_open_wait) || (ph.ch[ph_open_wait].result != 0xFFFF &&
					    ph.ch[ph_open_wait].result > 1);
}

static int ph_open_now(uint32_t i, uint32_t psm)
{
	ph_open(i, psm);
	ph_open_wait = i;
	pump_until(ph_open_cond, 6000000);
	return ph_is_open(i);
}

static int ph_sdp_got(void)
{
	return ph.sdp_got;
}

static int ph_rc_got(void)
{
	return ph.rc_got;
}

static int cl_link_up(void)
{
	uint32_t i;
	const struct bt_link *l;

	for (i = 0; i < BT_PORT_LINKS; i++)
		if ((l = bt_port_link(i)) != 0 && !l->le)
			return 1;
	return 0;
}

static int cl_link_down(void)
{
	return !cl_link_up();
}

static int cl_enc(void)
{
	uint32_t i;
	const struct bt_link *l;

	for (i = 0; i < BT_PORT_LINKS; i++)
		if ((l = bt_port_link(i)) != 0 && !l->le && l->enc)
			return 1;
	return 0;
}

static int two_links(void)
{
	return bt_port_links() == 2;
}

/* our PDU went out and the central has not acknowledged it yet (the model's view) */
static int p_in_flight(void)
{
	return cen.p_tx != 0;
}

static int streaming(void)
{
	return bt_host_streaming() != 0;
}

static int media_done(void)
{
	return ph.m_sent >= ph.m_max && cp.qr == cp.qw;
}

static int rc_up(void)
{
	return bt_host_avrcp_up() != 0;
}

/* AVRCP SetAbsoluteVolume (AVCTP single packet, AV/C vendor dependent, PDU 0x50) and its response */
static void ph_set_volume(uint32_t v)
{
	uint8_t q[14] = { 0, 0x11, 0x0E, 0x00, 0x48, 0x00, 0x00, 0x19, 0x58, 0x50, 0x00, 0x00, 0x01 };

	ph.label = (uint8_t)((ph.label + 1U) & 15U);
	q[0] = (uint8_t)(ph.label << 4);
	q[13] = (uint8_t)v;
	ph.rc_got = 0;
	ph_send(PC_AVCTP, q, sizeof(q));
	pump_until(ph_rc_got, 1000000);
}

/* the phone pages us (the master model) with script; its link key ph_key */
static void phone(const char *script)
{
	uint32_t ps = cp.pscmd;

	cp_default(script);
	cp.pscmd = ps;
	memcpy(cp.target, bt_hw_addr(), 6);
	memcpy(cp.key, ph_key, 16);
	cp.has_key = 1;
	cp.page_at = now_us + 1000U;
	ph_reset();
}

static uint32_t up_count(uint8_t code, uint32_t from, int status)
{
	uint32_t i, k = 0;

	for (i = from; i < ups_n; i++)
		k += ups[i].type == HCI_LINK_UP_EVENT && ups[i].code == code &&
		     (status < 0 || ups[i].b[2] == (uint8_t)status);
	return k;
}

static uint32_t sent_from(uint16_t op, uint32_t from)
{
	uint32_t i, k = 0;

	for (i = from; i < cmds.n; i++)
		k += cmds.op[i] == op;
	return k;
}

/* LMP_not_accepted (or _ext) with key missing (0x06) from us since index from: the bond safety
 * guard says never */
static uint32_t key_missing_sent(uint32_t from)
{
	uint32_t i, n = 0;

	for (i = from; i < cp.lmp_n; i++) {
		if (cp.lmp[i].b[0] >> 1 == 4 && cp.lmp[i].len >= 3 && cp.lmp[i].b[2] == 0x06)
			n++;
		if (cp.lmp[i].b[0] >> 1 == 127 && cp.lmp[i].len >= 5 && cp.lmp[i].b[1] == 2 &&
		    cp.lmp[i].b[4] == 0x06)
			n++;
	}
	return n;
}

static const struct a2dp_stats *sink_stats(void)
{
	/* bt_host.c's sink: the source the player got is the first member of struct a2dp_sink */
	static struct a2dp_stats none;

	return pl.src ? &((const struct a2dp_sink *)(const void *)pl.src)->st : &none;
}

static const uint8_t *find_bytes(const uint8_t *h, uint32_t hn, const uint8_t *n, uint32_t nn)
{
	uint32_t i;

	for (i = 0; i + nn <= hn; i++)
		if (!memcmp(h + i, n, nn))
			return h + i;
	return 0;
}

/* the phone's A2DP: signalling, the stream set up and started; the sink's seid in *seid */
static int a2dp_up(uint32_t *seid)
{
	static const uint8_t sbc_cap[] = { 0x07, 0x06, 0x00, 0x00, 0x3F, 0xFF, 0x02, 0x35 };
	const uint8_t *r;
	uint8_t p[16];
	int ok;

	ok = ph_open_now(PC_SIG, PSM_AVDTP);
	check(ok, "AVDTP: the signalling channel (PSM 0x19) open (result %u, pending %u)",
	      ph.ch[PC_SIG].result, ph.ch[PC_SIG].pend);
	r = ph_av(0x01, p, 0);
	check(r && (r[0] & 3U) == 2 && ph.av_n >= 4 && (r[3] & 0x08U) && !(r[3] >> 4) && !(r[2] & 2U),
	      "AVDTP Discover: accepted, one audio sink endpoint, not in use (%02x %02x)", r ? r[2] : 0,
	      r ? r[3] : 0);
	*seid = r ? r[2] >> 2 : 1;
	p[0] = (uint8_t)(*seid << 2);
	r = ph_av(0x02, p, 1);
	check(r && (r[0] & 3U) == 2 && find_bytes(r + 2, ph.av_n - 2, sbc_cap, sizeof(sbc_cap)),
	      "AVDTP Get Capabilities: SBC, 44.1 and 48 kHz, every mode, bitpool 2..53");
	p[0] = (uint8_t)(*seid << 2);
	p[1] = 1 << 2;			/* our source endpoint 1 */
	p[2] = 0x01;			/* media transport */
	p[3] = 0;
	memcpy(p + 4, "\x07\x06\x00\x00\x21\x15\x02\x35", 8);	/* SBC 44.1 joint, 16 blocks, 8 bands */
	r = ph_av(0x03, p, 12);
	check(r && (r[0] & 3U) == 2, "AVDTP Set Configuration: SBC 44.1 kHz joint stereo bitpool 2..53 accepted");
	p[0] = (uint8_t)(*seid << 2);
	r = ph_av(0x06, p, 1);
	check(r && (r[0] & 3U) == 2, "AVDTP Open accepted");
	ok = ph_open_now(PC_MEDIA, PSM_AVDTP);
	check(ok, "AVDTP: the media channel open");
	p[0] = (uint8_t)(*seid << 2);
	r = ph_av(0x07, p, 1);
	check(r && (r[0] & 3U) == 2, "AVDTP Start accepted");
	return pump_until(streaming, 1000000);
}

static void media(uint32_t n)
{
	ph.m_on = 1;
	ph.m_max += n;
	if (ph.m_next < now_us)
		ph.m_next = now_us;
}

static void t_classic(void)
{
	bd_addr_t a;
	uint32_t u0, c0, seid = 1, i, sent0;
	const struct a2dp_stats *st;
	struct bt_port_stats ps;
	struct heap_stats hs;
	struct ctrl_stats cs;
	const struct up_rec *u;
	uint8_t q[16];
	link_key_t k;

	log_clear();
	for (i = 0; i < 6; i++)
		a[i] = ph_bd[5 - i];
	memcpy(k, ph_key, 16);
	gap_store_link_key_for_bd_addr(a, k, UNAUTHENTICATED_COMBINATION_KEY_GENERATED_FROM_P192);
	u0 = ups_n;
	c0 = cmds.n;

	/* the connection: the phone pages, BTstack accepts (staying slave), its features, then the
	 * phone's authentication with the stored key and its encryption start */
	phone(CL_BASE ",auth,encrypt:16");
	check(pump_until(cl_link_up, 4000000), "classic: the phone connects, BTstack takes the link "
	      "(Connection Request, Accept, Connection Complete)");
	check(up_count(0x04, u0, -1) == 1 && sent_from(0x0409, c0) == 1 &&
	      up_count(0x03, u0, 0) == 1, "Connection Request %u, Accept Connection Request %u, "
	      "Connection Complete status 0 %u", up_count(0x04, u0, -1), sent_from(0x0409, c0),
	      up_count(0x03, u0, 0));
	check(has_line("bt: classic link 0002 up, peer 12:34:56:78:9a:bc, we are peripheral"),
	      "the port logs the classic link 0002, we are peripheral");
	check(pump_until(cl_enc, 4000000), "the phone's authentication and encryption start: the link "
	      "encrypted in BTstack");
	pump(100000);			/* our LMP_accepted reaches the phone */
	check(up_count(0x17, u0, -1) >= 1 && sent_from(0x040B, c0) >= 1 && !sent_from(0x040C, c0),
	      "Link Key Request (%u) answered with BTstack's stored key (Link Key Request Reply %u, no "
	      "negative reply)", up_count(0x17, u0, -1), sent_from(0x040B, c0));
	check(cp.auth_ok == 1 && !cp.auth_bad, "the phone's challenge: our SRES from BTstack's key is "
	      "right (ok %u, bad %u)", cp.auth_ok, cp.auth_bad);
	check(cp.enc && cp.ks_used == 16 && cp.ctx_ok && !cp.ctx_bad && up_count(0x08, u0, 0) == 1,
	      "E0 on (%d) with a key of %u bytes, the context key right (ok %u, bad %u), Encryption "
	      "Change to BTstack (%u)", cp.enc, cp.ks_used, cp.ctx_ok, cp.ctx_bad, up_count(0x08, u0, 0));
	check(cp.s_max == 5, "LMP_max_slot 5 from us: the phone may send DH5 (%u)", cp.s_max);

	/* SDP: our A2DP sink record */
	check(ph_open_now(PC_SDP, PSM_SDP), "SDP: the phone's channel (PSM 1) open");
	{
		/* Service Search Attribute Request, transaction 1: Audio Sink; 672 bytes at most;
		 * attributes 0x0000..0xFFFF; no continuation */
		static const uint8_t sq[20] = { 0x06, 0x00, 0x01, 0x00, 15, 0x35, 0x03, 0x19, 0x11, 0x0B,
						0x02, 0xA0, 0x35, 0x05, 0x0A, 0x00, 0x00, 0xFF, 0xFF, 0x00 };

		ph_send(PC_SDP, sq, sizeof(sq));
	}
	pump_until(ph_sdp_got, 2000000);
	check(ph.sdp_got && ph.sdp[0] == 0x07 && ph.sdp_n > 7 &&
	      be16v(ph.sdp + 5) > 20 && find_bytes(ph.sdp, ph.sdp_n, (const uint8_t *)"\x19\x11\x0B", 3) &&
	      find_bytes(ph.sdp, ph.sdp_n, (const uint8_t *)"\x19\x00\x19", 3),
	      "SDP Service Search Attribute: our A2DP sink record (Audio Sink 0x110B, AVDTP 0x0019), %u "
	      "bytes", ph.sdp_n > 7 ? be16v(ph.sdp + 5) : 0);

	/* AVDTP up to the stream start, the media through the SBC decoder */
	check(a2dp_up(&seid), "A2DP: the stream started (bt_host.c streaming)");
	check(pl.plays == 1 && pl.src && pl.src->rate == 44100, "the sink opened the player at 44.1 kHz");
	media(140);			/* about 2 s */
	pump_until(media_done, 6000000);
	check(media_done(), "140 media packets of 608 bytes sent (the master's queue full %u times)",
	      ph.m_full);
	pump(300000);
	st = sink_stats();
	check(st->packets == 140 && st->bytes == 140U * MEDIA_LEN && !st->lost && !st->bad_packets &&
	      !st->fragmented && !st->bad_frames_in,
	      "the sink got every media packet whole: %u packets, %u bytes, lost %u, bad %u, fragmented %u, "
	      "bad frames %u", st->packets, st->bytes, st->lost, st->bad_packets, st->fragmented,
	      st->bad_frames_in);
	check(st->decoded > 400 && !st->bad_frames && pl.frames > 44100U,
	      "the SBC decoder: %u frames decoded, %u bad; the player took %u samples", st->decoded,
	      st->bad_frames, pl.frames);
	/* a DH5 whose slots meet an LE advertising entry is not heard and is sent again (LE takes
	 * its counts, as in test/host_clhci.c): counted, not a failure */
	check(cp.multi_tx >= 280 && !cp.too_big && !cp.plain_bad,
	      "each media packet in two DH5 pieces (339 + 273 bytes): %u heard, %u sent again after "
	      "meeting an LE entry, too big %u, data outside E0 %u", cp.multi_tx, cp.multi_lost,
	      cp.too_big, cp.plain_bad);

	/* AVRCP: the phone's AVCTP channel, its absolute volume */
	i = (uint32_t)ph_open_now(PC_AVCTP, PSM_AVCTP);
	check(i && pump_until(rc_up, 1000000), "AVRCP: the phone's AVCTP channel open, bt_host.c's "
	      "AVRCP up");
	/* stage 5 D9: the phone's volume right after the connect is answered with ours (0 here),
	 * later ones are applied */
	ph_set_volume(0x40);
	check(ph.rc_got && ph.rc[3] == 0x09 && ph.rc[9] == 0x50 && ph.rc_n >= 14 && ph.rc[13] == 0,
	      "AVRCP SetAbsoluteVolume 0x40 at connect: ACCEPTED with ours (%02x; D9), not applied (%u)",
	      ph.rc[13], vol_sets);
	pump(2100000);
	ph_set_volume(0x40);
	check(ph.rc_got && ph.rc[3] == 0x09 && ph.rc[9] == 0x50 && ph.rc_n >= 14 && ph.rc[13] == 0x40,
	      "AVRCP SetAbsoluteVolume 0x40 later: ACCEPTED with 0x40 (%02x)", ph.rc[13]);
	check(vol_sets == 1 && vol_last == 50, "the music volume set from the phone: %u (0x40 of 127)",
	      vol_last);

	/* the LE app link beside the classic link and the stream */
	sent0 = ph.m_sent;
	media(140);
	central("idle:3,version,idle:2,feature,idle:4000");
	check(pump_until(two_links, 3000000), "an LE central connects while the stream runs: two links");
	check(streaming(), "the stream runs on");
	q[0] = 0x02;
	q[1] = 0x05;
	q[2] = 0x02;
	gc.state = GC_MTU;
	gc_send(q, 3, "mtu");
	pump_until(gc_done, 8000000);
	check(gc_done() && gc.mtu == 517 && gc.cmd_h == CMD_HANDLE,
	      "the app's GATT steps over LE with the classic stream running (MTU %u, command %04x)", gc.mtu,
	      gc.cmd_h);
	pump_until(media_done, 6000000);
	check(media_done(), "140 more media packets sent (from %u)", sent0);
	pump(300000);
	st = sink_stats();
	check(st->packets == 280 && !st->lost && !st->bad_packets && !st->fragmented,
	      "the stream with the LE link up: %u packets in all, lost %u, bad %u", st->packets, st->lost,
	      st->bad_packets);
	check(cen.bad_dma == 0 && cen.q_full == 0 && mdl.isr_logs == 0 && mdl.gated == 0,
	      "model: no bad buffer access, central queue never full, no log from the handler, no access "
	      "with the clock gated");
	mem_stats(&hs);
	bt_port_get_stats(&ps);
	printf("NUM heap streaming with LE: global used %u peak %u; BTstack private heap peak %u of %u, "
	       "fails %u\n", (unsigned)hs.used, (unsigned)hs.peak, (unsigned)ps.heap_peak,
	       (unsigned)ps.heap_size, (unsigned)ps.heap_fails);
	check(!ps.heap_fails && ps.heap_peak + 1000U <= ps.heap_size,
	      "BTstack's heap: peak %u of %u, no failed allocation", ps.heap_peak, ps.heap_size);

	/* the end: LE first, then the phone's detach */
	cen.idle_left = 0;
	/* (the parser stands after the last item: no comma) */
	snprintf(cen.script + strlen(cen.script), sizeof(cen.script) - strlen(cen.script), "terminate");
	check(pump_until(link_up, 3000000) && cl_link_up(), "the LE link ends (the central's "
	      "LL_TERMINATE_IND), the classic one stays");
	pump(100000);
	{
		struct ctrl_link_stats ls;

		ctrl_link_get(&ls);
		check(has_line("own: link TX: ") && ls.tx_ev > 0 && ls.tx_short <= ls.tx_ev &&
		      ls.tx_need_max >= 80U + 150U + 10U * 8U && ls.tx_hold_max > 0,
		      "M8.2 S3: the link's TX room line (events with a PDU in flight %u, short %u, least "
		      "room %u us with a long PDU, most needed %u us, held %u events at most)",
		      (unsigned)ls.tx_ev, (unsigned)ls.tx_short, (unsigned)ls.tx_room_min,
		      (unsigned)ls.tx_need_max, (unsigned)ls.tx_hold_max);
	}

	/* plan 20 M8.2 S3 (device 1, 2026-11-19 20:58): the app's re-encryption with the stored key
	 * failed the MIC with the classic link up, and 21 ms later the controller stopped as an
	 * interrupt storm (radio off, the classic link lost). The same here: a central with another
	 * key beside the classic link, its LL_START_ENC_RSP fails the MIC */
	pump(500000);
	central(ENC_SCRIPT);
	cen.cr.wrong = 1;
	check(pump_until(two_links, 3000000), "S3: an LE central with a wrong key beside the classic link");
	check(pump_until(link_up, 3000000) && cl_link_up(), "S3: the LE link ends, the classic one stays");
	u = last_up(0x05, 0);
	check(u && u->b[5] == 0x3D && cen.cr.hw_mic == 1, "S3: the end was the MIC failure (0x%02x, MIC %u)",
	      u ? u->b[5] : 0, cen.cr.hw_mic);
	pump(1000000);
	ctrl_get_stats(&cs);
	check(!cs.stop_req && !has_line("own controller stop request") && cl_link_up(), "S3: no controller stop after it "
	      "(stop request %u, runs with no status %u, in a row %u), the classic link up",
	      cs.stop_req, cs.none, cs.none_run);

	/* the unit's case (m8-plan.md 10.7): the central's PDU that fails the MIC also
	 * acknowledges our PDU in flight, so data slot 1's TX status (0x4F0142 bit 6)
	 * comes in the handler run that ends the link, and stays pending with its
	 * enable cleared */
	pump(500000);
	log_clear();
	central(ENC_SCRIPT);
	check(pump_until(two_links, 3000000) && pump_until(enc_on, 3000000),
	      "S3: an LE central with the bond beside the classic link: encrypted");
	gc.state = GC_WRITE;
	q[0] = 0x12;
	q[1] = (uint8_t)CMD_HANDLE;
	q[2] = (uint8_t)(CMD_HANDLE >> 8);
	memcpy(q + 3, "PING", 4);
	gc_send(q, 7, "ping");
	check(pump_until(p_in_flight, 2000000), "S3: our PDU in flight (the Write Response)");
	snprintf(cen.script, sizeof(cen.script), "badmic,idle:4000");
	cen.sp = 0;
	cen.idle_left = 0;
	check(pump_until(link_up, 2000000) && cl_link_up(), "S3: the central's next PDU acknowledges ours and fails "
	      "the MIC: the LE link ends, the classic one stays");
	u = last_up(0x05, 0);
	check(u && u->b[5] == 0x3D, "S3: the end was the MIC failure (0x%02x)", u ? u->b[5] : 0);
	pump(1000000);
	ctrl_get_stats(&cs);
	check(!cs.stop_req && !has_line("own controller stop request") && cl_link_up(),
	      "S3: data slot 1's TX status after the link's end: no controller stop (stop request %u, runs "
	      "with no status %u, data slot 1 runs %u, its bits %04x), the classic link up",
	      cs.stop_req, cs.none, cs.slot, cs.st142);

	/* plan 20 M8.2: device 1 failed about 1 in 16 LE connects while the 8a streamed A2DP (0x3E, no
	 * packet heard in the first events); BBLib2 none in 29. LE connects during media, transmit
	 * window offsets 0 to 3, anchors across the window */
	{
		uint32_t k, fails = 0, early = 0, setups = 0;
		char first[96] = "";

		for (k = 0; k < 24; k++) {
			struct ctrl_link_stats ls;

			pump(300000);
			media(60);
			central("idle:3,version,idle:4000");
			cen.win_off = k % 4U;
			cen.anchor_off = 50U + (k / 4U) * 200U;
			setups++;
			if (!pump_until(two_links, 2000000)) {
				fails++;
				ctrl_link_get(&ls);
				if (!first[0])
					snprintf(first, sizeof(first), "offset %u anchor %u: events %u heard %u skipped %u "
						 "reason %02x", (unsigned)cen.win_off, (unsigned)cen.anchor_off,
						 (unsigned)ls.events, (unsigned)ls.anchors, (unsigned)ls.skipped,
						 (unsigned)ls.reason);
				pump_until(link_up, 2000000);
				continue;
			}
			pump(300000);
			ctrl_link_get(&ls);
			if (bt_port_links() != 2 || !ls.anchors) {
				early++;
				if (!first[0])
					snprintf(first, sizeof(first), "offset %u anchor %u: dropped early, heard %u "
						 "reason %02x", (unsigned)cen.win_off, (unsigned)cen.anchor_off,
						 (unsigned)ls.anchors, (unsigned)ls.reason);
			}
			cen.idle_left = 0;
			snprintf(cen.script + strlen(cen.script), sizeof(cen.script) - strlen(cen.script), "terminate");
			pump_until(link_up, 2000000);
		}
		check(!fails && !early && cl_link_up(), "M8.2: %u LE connects during the stream, transmit window "
		      "offsets 0 to 3: %u never established, %u lost at once%s%s", setups, fails, early,
		      first[0] ? "; first: " : "", first);
	}
	u0 = ups_n;
	snprintf(cp.script + strlen(cp.script), sizeof(cp.script) - strlen(cp.script), ",detach:19");
	check(pump_until(cl_link_down, 3000000) && up_count(0x05, u0, 0) == 1,
	      "the phone detaches (0x13): Disconnection Complete, the classic link down");
	pump(500000);
	check(!streaming() && !rc_up() && !pl.src, "the stream, AVRCP and the player closed");
	check(has_line("bt: a2dp: stream over"), "bt_host.c's stream summary line");
	{	/* plan 20 M8.2: the guard before an LE event's lead also as the classic slave */
		const char *p = strstr(logbuf, "@@OWNCL down ");
		const char *g = p ? strstr(p, " guard=") : 0;
		unsigned long n = g ? strtoul(g + 7, 0, 10) : 0;

		check(g && n > 0, "the classic link as slave beside the LE links: classic entries padded before "
		      "LE events (guard=%lu)", n);
	}
}

/* M5.4: the phone page scans and answers our page from ms on (0: never), then runs the link as
 * slave (test/host_ctrl.c's cp with cp.slave) with script once the setup is through; its link key
 * ph_key */
#define CL_SLAVE        "idle:1"
static void phone_scan(const char *script, uint32_t ms)
{
	uint32_t ps = cp.pscmd;

	cp_default(script);
	cp.pscmd = ps;
	memcpy(cp.target, bt_hw_addr(), 6);
	memcpy(cp.key, ph_key, 16);
	cp.has_key = 1;
	cp.ans_at = ms ? now_us + (uint64_t)ms * 1000U : 0;
	ph_reset();
}

/* plan 20 M5.4: the reconnect at radio start (stage 5 D7) on our controller, which pages: with
 * nobody answering every Create Connection ends with page timeout 0x04 and the window after 30 s;
 * the phone page scanning answers our page: we are the master, BTstack's stored key (our
 * challenge), our encryption start, A2DP from the phone up to a stream start, its media to us in
 * DH5; the phone's own page gets through between two of ours (page scan only between the pages,
 * as BBLib2), with BTstack's own authentication and encryption when the phone opens AVDTP */
static void t_reconnect(void)
{
	uint32_t u0, c0, seid, pages, a0;
	char want[96];
	struct ctrl_stats s;

	log_clear();
	bt("OFF");
	u0 = ups_n;
	c0 = cmds.n;
	phone_scan(CL_SLAVE, 0);		/* its Bluetooth is off: it never answers */
	bt("ON");
	check(pump_until(host_on, 3000000), "BT ON again");
	check(has_line("bt: reconnect: paging 12:34:56:78:9a:bc for 30 s"),
	      "the last phone (it opened A2DP) is paged at the start");
	ctrl_get_stats(&s);
	a0 = s.events;
	pump(34000000);
	ctrl_get_stats(&s);
	check(adv_is_on() && s.events - a0 > 34000U / 300U, "the app's LE advertising goes on beside the page "
	      "trains (%u events in 34 s)", s.events - a0);
	pages = sent_from(0x0405, c0);
	check(pages >= 3 && up_count(0x03, u0, 0x04) == pages, "Create Connection %u times, each ended by "
	      "Connection Complete 0x04 (page timeout) %u", pages, up_count(0x03, u0, 0x04));
	check(cp.pg_entries > 3000U * pages && !cp.pg_scan, "our page trains ran (%u page entries), no scan "
	      "entry in them", cp.pg_entries);
	check(has_line("bt: reconnect: no answer in 30 s"), "the window ends: \"no answer in 30 s\"");
	check(!cl_link_up() && host_on(), "no link, the host runs on");

	/* the phone page scans: it answers our first page */
	bt("OFF");
	u0 = ups_n;
	c0 = cmds.n;
	phone_scan(CL_SLAVE, 2000);
	bt("ON");
	check(pump_until(host_on, 3000000), "BT ON again");
	check(pump_until(cl_link_up, 4000000), "M5.4: the phone answers our first page: the link is up");
	check(has_line("bt: reconnect: page 1 answered, link up after") && cp.slave &&
	      sent_from(0x0405, c0) == 1 && up_count(0x03, u0, 0) == 1 && !up_count(0x04, u0, -1) &&
	      !up_count(0x12, u0, -1), "bt_host.c: page 1 answered; Connection Complete 0, no Connection Request, no Role Change (we "
	      "are master)");
	check(pump_until(cl_enc, 4000000), "BTstack's authentication with the stored key and its encryption "
	      "on our link as master");
	pump(100000);
	check(up_count(0x17, u0, -1) == 1 && sent_from(0x040B, c0) == 1 && !sent_from(0x040C, c0) &&
	      cp.sl_auth == 1 && up_count(0x06, u0, 0) == 1, "Link Key Request answered from the TLV store, "
	      "our challenge (TID 0) answered right by the phone, Authentication Complete 0");
	check(cp.enc && cp.ks_used == 16 && cp.ctx_rx_ok == 1 && cp.ctx_ok == 1 && !cp.ctx_bad &&
	      up_count(0x08, u0, 0) == 1, "our encryption start as master: E0 on with 16 bytes, the context "
	      "right before and after the phone's LMP_accepted, Encryption Change");
	check(has_line("bt: reconnect: link encrypted after"), "bt_host.c: the link encrypted");
	bt("STATUS");
	snprintf(want, sizeof(want), "@@BTLINK handle=0002 type=classic peer=12:34:56:78:9a:bc role=central");
	check(strstr(logbuf, want) != 0, "BT STATUS: BTstack has the classic link as central");
	check(a2dp_up(&seid), "A2DP from the phone (slave) up to a stream start");
	media(140);
	pump_until(media_done, 6000000);
	pump(300000);
	check(media_done() && sink_stats()->packets == 140 && !sink_stats()->lost && !sink_stats()->bad_packets,
	      "140 media packets of 608 bytes from the slave: the sink got %u, lost %u", sink_stats()->packets,
	      sink_stats()->lost);
	check(cp.multi_tx >= 280 && !cp.too_big && !cp.plain_bad && !cp.tid_bad, "each in two DH5 pieces "
	      "from the slave (%u heard, %u sent again), every TID right", cp.multi_tx, cp.multi_lost);
	check(!key_missing_sent(0) && !mdl.isr_logs, "never 0x06; nothing from the handler");
	snprintf(cp.script + strlen(cp.script), sizeof(cp.script) - strlen(cp.script), ",detach:19");
	check(pump_until(cl_link_down, 3000000), "the phone detaches");
	pump(500000);

	/* the phone pages us while our reconnect pages it: it gets through between two pages */
	bt("OFF");
	u0 = ups_n;
	c0 = cmds.n;
	phone_scan(CL_SLAVE, 0);
	bt("ON");
	check(pump_until(host_on, 3000000), "BT ON a third time");
	pump(9500000);			/* the first page (at 1 s) has timed out, the second (8.6 s) runs */
	check(sent_from(0x0405, c0) == 2, "the second page is under way (%u)", sent_from(0x0405, c0));
	phone(CL_BASE);
	check(pump_until(cl_link_up, 6000000), "the phone pages us: its page gets through once our page "
	      "train is over (page scan only between our pages, as BBLib2)");
	pump(1000000);
	check(has_line("bt: reconnect: the phone connected first, paging stopped"),
	      "bt_host.c: the phone connected first, paging stopped");
	check(!cp.slave && sent_from(0x0405, c0) == 2 && !sent_from(0x0408, c0) && up_count(0x03, u0, 0x04) == 2,
	      "no page under way to cancel (both ended with 0x04), no third page; we are slave");
	check(cl_link_up() && up_count(0x05, u0, -1) == 0, "the link stays up (no Disconnection Complete)");
	/* the phone opens AVDTP without encrypting first: BTstack reads its features (pages 0 and
	 * 1: SSP on both sides) and ends the link with 0x05 (Core spec Vol 3 Part C 5.2.2.2) */
	u0 = ups_n;
	c0 = cmds.n;
	ph_open(PC_SIG, PSM_AVDTP);
	pump_until(cl_link_down, 3000000);
	check(cl_link_down() && sent_from(0x041B, c0) == 1 && up_count(0x0B, u0, 0) == 1 &&
	      sent_from(0x041C, c0) == 1 && up_count(0x23, u0, 0) == 1,
	      "AVDTP before encryption: BTstack's Read Remote Supported Features (%u, Complete %u) and "
	      "Extended Features page 1 (%u, Complete %u), then the link ended", sent_from(0x041B, c0),
	      up_count(0x0B, u0, 0), sent_from(0x041C, c0), up_count(0x23, u0, 0));
	check(sent_from(0x0406, c0) == 1 && cp.detach_rx == 1 && cp.detach_reason == 0x05 &&
	      !key_missing_sent(0), "BTstack's Disconnect 0x05 (authentication failure): LMP_detach "
	      "0x%02x to the phone, never key missing", cp.detach_reason);
	pump(500000);

	/* the phone again, as a phone does it: its authentication and encryption, then A2DP */
	u0 = ups_n;
	c0 = cmds.n;
	phone(CL_BASE ",auth,encrypt:16");
	check(pump_until(cl_enc, 4000000), "the phone connects again and encrypts the link");
	check(!sent_from(0x0405, c0) && host_on(), "no page from us any more (the window ended)");
	check(a2dp_up(&seid), "A2DP up again on the new link");
	media(70);
	pump_until(media_done, 4000000);
	pump(300000);
	check(media_done() && sink_stats()->packets == 70 && !sink_stats()->lost,
	      "70 media packets: the sink got %u, lost %u", sink_stats()->packets, sink_stats()->lost);
	snprintf(cp.script + strlen(cp.script), sizeof(cp.script) - strlen(cp.script), ",detach:19");
	check(pump_until(cl_link_down, 3000000), "the phone detaches");
	pump(500000);
}

/* plan 20 M5.4: the reconnect pages the phone, which makes us its slave in the setup (the
 * user's decision, m5-plan.md 13: the master role lost media packets on device 1) */
static void t_reconnect_switch(void)
{
	uint32_t u0, c0, seid, i, rc = 0, cc = 0, au = 0, tid1 = 0;
	char want[96];

	log_clear();
	bt("OFF");
	u0 = ups_n;
	c0 = cmds.n;
	phone_scan(CL_SLAVE, 2000);
	cp.sw_hc = 1;			/* it asks for the switch at our host connection request (L51) */
	bt("ON");
	check(pump_until(host_on, 3000000), "BT ON again");
	check(pump_until(cl_link_up, 4000000), "M5.4 role switch: the phone answers our page and asks for the "
	      "switch in the setup; the link is up");
	for (i = u0; i < ups_n; i++) {
		if (ups[i].type == HCI_LINK_UP_EVENT && ups[i].code == 0x12 && !rc)
			rc = i;
		if (ups[i].type == HCI_LINK_UP_EVENT && ups[i].code == 0x03 && !cc)
			cc = i;
	}
	check(rc && cc > rc && !ups[rc].b[2] && ups[rc].b[9] == 1 && !ups[cc].b[2] && cp.sw_done == 1 &&
	      !cp.slave && sent_from(0x0405, c0) == 1 && up_count(0x12, u0, -1) == 1,
	      "Role Change (status 0, role slave) before Connection Complete 0; the phone is the master");
	check(gap_get_role(0x0002) == HCI_ROLE_SLAVE, "BTstack has the link as slave (the Role Change came "
	      "for its connection before Connection Complete)");
	check(pump_until(cl_enc, 4000000), "BTstack's authentication with the stored key and its encryption "
	      "on our link as slave");
	pump(100000);
	for (i = 0; i < cp.lmp_n; i++)
		if (cp.lmp[i].b[0] >> 1 == 11) {	/* our LMP_au_rand */
			au++;
			tid1 += cp.lmp[i].b[0] & 1U;
		}
	check(up_count(0x17, u0, -1) == 1 && sent_from(0x040B, c0) == 1 && !sent_from(0x040C, c0) &&
	      cp.sl_auth == 1 && au == 1 && tid1 == 1 && up_count(0x06, u0, 0) == 1, "Link Key Request answered "
	      "from the TLV store, our challenge (TID 1: we are slave) answered right by the phone, "
	      "Authentication Complete 0");
	check(cp.enc && cp.ks_used == 16 && cp.ctx_ok >= 1 && !cp.ctx_bad && up_count(0x08, u0, 0) == 1,
	      "our encryption mode request as slave, the phone's key size and start: E0 on with 16 bytes, the "
	      "context right, Encryption Change");
	check(a2dp_up(&seid), "A2DP from the phone (master) up to a stream start");
	media(140);
	pump_until(media_done, 6000000);
	pump(300000);
	check(media_done() && sink_stats()->packets == 140 && !sink_stats()->lost && !sink_stats()->bad_packets,
	      "140 media packets of 608 bytes from the phone as master: the sink got %u, lost %u",
	      sink_stats()->packets, sink_stats()->lost);
	check(cp.multi_tx >= 280 && !cp.too_big && !cp.plain_bad && !cp.sw_acl_bad, "each in two DH5 pieces "
	      "from the master (%u heard, %u sent again)", cp.multi_tx, cp.multi_lost);
	check(!key_missing_sent(0) && !mdl.isr_logs, "never 0x06; nothing from the handler");
	bt("STATUS");
	snprintf(want, sizeof(want), "@@BTLINK handle=0002 type=classic peer=12:34:56:78:9a:bc role=peripheral");
	check(strstr(logbuf, want) != 0, "BT STATUS: the classic link as peripheral (BTstack's role)");
	/* bt_port.c's own guess (its log line at Connection Complete) takes a
	 * Role Change only for a link it knows: this one came before */
	printf("     | (bt_port.c's log: %s)\n", has_line("bt: classic link 0002 up, peer 12:34:56:78:9a:bc, "
	       "we are central") ? "\"we are central\", the Role Change before it not taken" : "as BTstack");
	snprintf(cp.script + strlen(cp.script), sizeof(cp.script) - strlen(cp.script), ",detach:19");
	check(pump_until(cl_link_down, 3000000), "the phone detaches");
	pump(500000);
}

/* plan 20 M5.3: a new phone (another address, no key) pairs with BTstack
 * on our controller by Secure Simple Pairing, as Just Works */
static const uint8_t ph2_bd[6] = { 0x21, 0x43, 0x65, 0x87, 0xA9, 0x5C };

static void phone_new(const char *script)
{
	uint32_t ps = cp.pscmd;

	cp_default(script);
	cp.pscmd = ps;
	memcpy(cp.bd, ph2_bd, 6);
	memcpy(cp.target, bt_hw_addr(), 6);
	cp.page_at = now_us + 1000U;
	ph_reset();
}

static void t_pair(void)
{
	bd_addr_t a;
	link_key_t k;
	link_key_type_t type = INVALID_LINK_KEY;
	uint8_t lk[16];
	uint32_t u0, c0, i, seid = 1;

	log_clear();
	for (i = 0; i < 6; i++)
		a[i] = ph2_bd[5 - i];

	/* outside pairing mode: bt_host.c ends the link at the IO Capability Request (D5) */
	u0 = ups_n;
	c0 = cmds.n;
	phone_new(CL_BASE ",pair,wait:3000");
	check(pump_until(cl_link_up, 4000000), "M5.3: a new phone connects outside pairing mode");
	pump_until(cl_link_down, 4000000);
	check(cl_link_down() && up_count(0x32, u0, -1) == 1 && up_count(0x31, u0, -1) == 1 &&
	      sent_from(0x0406, c0) == 1 && !sent_from(0x042B, c0) && !sent_from(0x042C, c0) &&
	      cp.detach_rx == 1 && cp.detach_reason == 0x13,
	      "its pairing: IO Capability Response and Request, bt_host.c ends the link (Disconnect: our "
	      "LMP_detach 0x13), no reply, no confirmation");
	check(!gap_get_link_key_for_bd_addr(a, k, &type) && !cp.sp_ok && !key_missing_sent(0) &&
	      has_line("classic pairing from 5c:a9:87:65:43:21 refused"),
	      "no key stored, never key missing (0x06), bt_host.c logs the refusal");
	pump(500000);

	/* in pairing mode: the phone pairs (it initiates), then encrypts */
	bt("PAIR");
	check(!strncmp(reply, "@@BT pair", 9), "BT PAIR: pairing mode (%s)", reply);
	u0 = ups_n;
	c0 = cmds.n;
	phone_new(CL_BASE ",pair,idle:2,encrypt:16,idle:2,wait:2000");
	check(pump_until(cl_link_up, 4000000), "the new phone connects in pairing mode");
	check(pump_until(cl_enc, 6000000), "it pairs, then encrypts the link");
	pump(200000);
	check(cp.sp_ok == 1 && cp.sp_cb_ok == 1 && cp.sp_e_ok == 1 && cp.sp_dh_ok && !cp.sp_tid_bad &&
	      cp.auth_ok == 1 && cp.sl_auth == 1, "the phone's side: our public key, commitment and check "
	      "value right, the mutual authentication under the new key both ways");
	check(cp.sp_sio[0] == 3 && !cp.sp_sio[1] && cp.sp_sio[2] == 4, "BTstack's IO capabilities as the "
	      "phone got them: NoInputNoOutput, no OOB, general bonding without MITM (%u %u %u)",
	      cp.sp_sio[0], cp.sp_sio[1], cp.sp_sio[2]);
	check(sent_from(0x042B, c0) == 1 && sent_from(0x042C, c0) == 1 && up_count(0x33, u0, -1) == 1 &&
	      up_count(0x36, u0, 0) == 1 && up_count(0x18, u0, -1) == 1 && !up_count(0x17, u0, -1),
	      "BTstack: IO Capability Request Reply, User Confirmation Request Reply (its auto accept), "
	      "Simple Pairing Complete 0, Link Key Notification; no Link Key Request");
	i = gap_get_link_key_for_bd_addr(a, k, &type);
	check(i && !memcmp(k, cp.lk, 16) && type == UNAUTHENTICATED_COMBINATION_KEY_GENERATED_FROM_P192,
	      "the key in BTstack's TLV store: the phone's own, type 0x04 (%u: unauthenticated P-192, security "
	      "level 2 as BTstack asks)", (unsigned)type);
	check(has_line("bt: link key (type 4) stored for 5c:a9:87:65:43:21") &&
	      has_line("pairing with 5c:a9:87:65:43:21: status 00"), "bt_host.c logs the pairing and the key");
	check(cp.ctx_ok && !cp.ctx_bad && cp.ks_used == 16 && up_count(0x08, u0, 0) == 1,
	      "E0 on with the new key (the context right), Encryption Change to BTstack");
	memcpy(lk, cp.lk, 16);
	snprintf(cp.script + strlen(cp.script), sizeof(cp.script) - strlen(cp.script), ",detach:19");
	check(pump_until(cl_link_down, 4000000), "the phone leaves");
	pump(500000);

	/* the phone back with its new key: BTstack's stored key, A2DP */
	u0 = ups_n;
	c0 = cmds.n;
	phone_new(CL_BASE ",auth,encrypt:16");
	memcpy(cp.key, lk, 16);
	cp.has_key = 1;
	check(pump_until(cl_enc, 4000000), "the phone again: its authentication and encryption with the new key");
	pump(100000);
	check(sent_from(0x040B, c0) == 1 && !sent_from(0x040C, c0) && cp.auth_ok == 1 && !cp.auth_bad &&
	      cp.ctx_ok && !cp.ctx_bad && !up_count(0x31, u0, -1),
	      "Link Key Request answered from the TLV store, the phone's SRES check passes, E0 on; no pairing");
	check(a2dp_up(&seid), "A2DP signalling up to a stream start on the new phone");
	snprintf(cp.script + strlen(cp.script), sizeof(cp.script) - strlen(cp.script), ",detach:19");
	check(pump_until(cl_link_down, 3000000), "the phone detaches");
	pump(500000);
	check(!key_missing_sent(0) && mdl.isr_logs == 0, "never 0x06; no log from the handler");
}

static void t_off(void)
{
	bt("OFF");
	check(!strncmp(reply, "@@BT off", 8) && !bt_radio_on() && !ctrl_hw_on() && radio_off(),
	      "BT OFF: radio off (%s)", reply);
}

/* M8.0: the random generator's saved seed (tag RSED) and the reseed at the
 * radio start, on the simulated key region */
static void t_rng_seed(void)
{
	uint8_t s1[32], s2[32];
	uint32_t had;

	printf("== the random generator's saved seed (M8.0)\n");
	check(ctrl_rng_ready(), "the generator ready (started by bt_host_boot)");
	had = bt_port_get_seed(s1);
	check(had, "a seed stored in the key region (tag RSED) since the first start");
	log_clear();
	bt("ON");
	check(pump_until(host_on, 3000000), "BT ON again");
	check(bt_port_get_seed(s2) && memcmp(s1, s2, 32) &&
	      has_line("bt: random seed mixed in and replaced in the key region"),
	      "the stored seed mixed in and replaced by a new one");
	pump(400000);
	check(has_line("rng: reseed (radio start): mic"), "a reseed from the microphone after the bring up");
	own("RNG");
	check(!strncmp(reply, "@@OWNRNG state=ready ", 21) && strstr(reply, "src=mic"), "OWN RNG: %s", reply);
	own("RNG RESEED VBAT");
	check(!strcmp(reply, "@@OWNRNG reseed start src=vbat"), "OWN RNG RESEED VBAT: %s", reply);
	pump(1200000);
	check(has_line("@@OWNRNG reseed rc=1 src=vbat credit=424 "), "its end: an @@OWNRNG reseed rc=1 line");
	own("RNG RESEED FOO");
	check(!strcmp(reply, "@@ERR args OWN"), "OWN RNG RESEED FOO: %s", reply);
	bt("OFF");
	check(!strncmp(reply, "@@BT off", 8), "BT OFF (%s)", reply);
}

static void t_raw_aes(void)
{
	static const uint8_t zero[16];
	/* FIPS-197 C.1: key 000102..0f, plaintext 00112233..ff; HCI order is
	 * least significant byte first */
	uint8_t key[16], pt[16], out[16], want0[16], want1[16];
	static const uint8_t z_be[16] = { 0x66, 0xe9, 0x4b, 0xd4, 0xef, 0x8a, 0x2c, 0x3b,
					  0x88, 0x4c, 0xfa, 0x59, 0xca, 0x34, 0x2b, 0x2e };
	static const uint8_t f_be[16] = { 0x69, 0xc4, 0xe0, 0xd8, 0x6a, 0x7b, 0x04, 0x30,
					  0xd8, 0xcd, 0xb7, 0x80, 0x70, 0xb4, 0xc5, 0x5a };
	uint32_t i;
	const char *p;

	for (i = 0; i < 16; i++) {
		key[i] = (uint8_t)(15U - i);
		pt[i] = (uint8_t)((15U - i) * 0x11U);
		want0[i] = z_be[15 - i];
		want1[i] = f_be[15 - i];
	}
	bt("INIT");
	check(!strncmp(reply, "@@BT init rc=1", 14), "raw mode: BT INIT brings our controller up (%s)",
	      reply);
	check(ctrl_hci_aes(zero, zero, out) && !memcmp(out, want0, 16),
	      "AES (software, aes128.c): the zero vector (66e94bd4...2b2e, least significant byte first)");
	check(ctrl_hci_aes(key, pt, out) && !memcmp(out, want1, 16),
	      "AES (software, aes128.c): FIPS-197 C.1 (69c4e0d8...c55a)");
	bt("CMD 1720200f0e0d0c0b0a09080706050403020100ffeeddccbbaa99887766554433221100");
	pump(50000);
	p = strstr(logbuf, "@@BTEV 0e1401172000");
	check(p && !strncmp(p + 19, "5ac5b47080b7cdd830047b6ad8e0c469", 32),
	      "HCI LE Encrypt (raw BT CMD): FIPS-197 through the command, 5ac5b470...c469");
	bt("CMD 150c00");
	pump(50000);
	check(strstr(logbuf, "@@BTEV 0e0401150c01") != 0 && strstr(logbuf, "@@BTCMD op=0c15 rc=00 status=01"),
	      "an unknown command (Read Connection Accept Timeout) answered with Command Complete status 01");
	bt("OFF");
	check(!bt_radio_on() && radio_off(), "raw mode off");
}

/* ---- the helper on our controller (MAINT, plan 20 M8.1) ------------------------------------------------
 *
 * check.sh builds this file once more with -DMAINT=1 (build/host_ownhost-maint): bt_host.c, bt_port.c and
 * bt_upd.c as the CTRL=own HOST=1 MAINT=1 build compiles them, with the real step engine of the update link
 * (platform/updstep.c, updproto.c), slot A running and slot B inactive; main below runs only the MAINT
 * checks. The phone of the classic part speaks RFCOMM by hand for the update link, as test/host_bt.c's
 * the PC: L2CAP PSM 3, SABM and UA on DLCI 0, a PN with credit based flow control (the credits the phone
 * gives the unit), SABM on DLCI 14 (server channel 7), MSC both ways, UIH frames with the FCS of GSM 07.10
 * (over address and control, plus the length for SABM, UA, DISC), a credit back for every data packet of
 * the unit. The RFCOMM part is compiled in both builds (ph_frame hands it the frames of PC_RFCOMM). */

#define RF_PSM          0x0003U
#define RF_DLCI         (2U * BT_UPD_CHANNEL)

static struct {
	uint32_t mux_up, dlc_up, dm, pn_seen, pn_flow, pn_mtu, pn_credits, msc_cmd, msc_rsp, bad_fcs;
	int32_t credits;		/* the credits the phone holds for sending to the unit */
	char rx[2048];
	uint32_t nrx;
} rf;

static uint8_t rf_fcs(const uint8_t *p, uint32_t n)
{
	uint8_t c = 0xFF;
	uint32_t i, k;

	for (i = 0; i < n; i++) {
		c ^= p[i];
		for (k = 0; k < 8; k++)
			c = (uint8_t)(c & 1 ? (c >> 1) ^ 0xE0 : c >> 1);
	}
	return (uint8_t)(0xFF - c);
}

/* one RFCOMM frame to the unit: dlci, control (with P/F as it goes on the air), the payload, the credit
 * byte if with_credit (UIH with P/F set) */
static void rf_tx(uint32_t dlci, uint8_t ctl, const uint8_t *d, uint32_t n, int with_credit, uint8_t credit)
{
	uint8_t f[8 + BT_UPD_FRAME];
	uint32_t k = 0;

	f[k++] = (uint8_t)(dlci << 2 | 3);	/* EA, C/R 1: the phone is the initiator */
	f[k++] = ctl;
	if (n < 128) {
		f[k++] = (uint8_t)(n << 1 | 1);
	} else {
		f[k++] = (uint8_t)((n & 0x7F) << 1);
		f[k++] = (uint8_t)(n >> 7);
	}
	if (with_credit)
		f[k++] = credit;
	if (n)
		memcpy(f + k, d, n);
	k += n;
	f[k] = (ctl & 0xEF) == 0xEF ? rf_fcs(f, 2) : rf_fcs(f, n < 128 ? 3U : 4U);
	k++;
	cp_frame(ph.ch[PC_RFCOMM].theirs, f, k);
}

/* a frame from the unit on the RFCOMM channel */
static void rf_on_data(const uint8_t *p, uint32_t n)
{
	uint32_t dlci, hdr, len, ctl, cb;
	const uint8_t *d;
	uint8_t m[16];

	if (n < 4)
		return;
	dlci = p[0] >> 2;
	ctl = p[1];
	if (p[2] & 1) {
		len = p[2] >> 1;
		hdr = 3;
	} else {
		len = (uint32_t)(p[2] >> 1) | (uint32_t)p[3] << 7;
		hdr = 4;
	}
	cb = (ctl & 0xEF) == 0xEF && dlci != 0 && (ctl & 0x10) ? 1U : 0U;	/* a credit byte first */
	if (hdr + cb + len + 1 > n)
		return;
	if (rf_fcs(p, (ctl & 0xEF) == 0xEF ? 2U : hdr) != p[hdr + cb + len])
		rf.bad_fcs++;
	d = p + hdr;
	switch (ctl & 0xEF) {
	case 0x63:			/* UA */
		if (dlci == 0)
			rf.mux_up = 1;
		else if (dlci == RF_DLCI)
			rf.dlc_up = 1;
		return;
	case 0x0F:			/* DM */
		rf.dm++;
		return;
	case 0x43:			/* DISC: UA */
		rf_tx(dlci, 0x73, 0, 0, 0, 0);
		return;
	case 0xEF:			/* UIH */
		break;
	default:
		return;
	}
	if (dlci == 0) {		/* a multiplexer message: type, length, data */
		uint32_t type = d[0] >> 2, cr = d[0] >> 1 & 1U, ml = d[1] >> 1;

		if (len < 2U + ml || ml > 12)
			return;
		if (type == 0x20) {	/* PN */
			rf.pn_seen++;
			rf.pn_flow = d[3];
			rf.pn_mtu = (uint32_t)(d[6] | d[7] << 8);
			rf.pn_credits = d[9];
		} else if (type == 0x38 && cr) {	/* MSC command: answered with the same signals */
			rf.msc_cmd++;
			m[0] = (uint8_t)(0x38 << 2 | 1);
			m[1] = d[1];
			memcpy(m + 2, d + 2, ml);
			rf_tx(0, 0xEF, m, 2U + ml, 0, 0);
		} else if (type == 0x38) {
			rf.msc_rsp++;
		}
		return;
	}
	if (dlci != RF_DLCI)
		return;
	if (cb) {
		rf.credits += d[0];
		d++;
	}
	if (len) {
		if (rf.nrx + len < sizeof(rf.rx)) {
			memcpy(rf.rx + rf.nrx, d, len);
			rf.nrx += len;
		}
		rf_tx(RF_DLCI, 0xFF, 0, 0, 1, 1);	/* a credit back for every packet */
	}
}

static int rf_mux(void)
{
	return rf.mux_up;
}

static int rf_pn(void)
{
	return rf.pn_seen != 0;
}

static int rf_dlc(void)
{
	return rf.dlc_up || rf.dm;
}

static int rf_msc(void)
{
	return rf.msc_cmd && rf.msc_rsp;
}

static int rf_credit(void)
{
	return rf.credits > 0;
}

/* the next line from the unit that starts with rf_want (the others are dropped) into rf_got */
static char rf_want[24], rf_got[200];

static int rf_line(void)
{
	char *nl;
	uint32_t k;

	while ((nl = memchr(rf.rx, '\n', rf.nrx)) != 0) {
		k = (uint32_t)(nl - rf.rx);
		snprintf(rf_got, sizeof(rf_got), "%.*s", (int)k, rf.rx);
		rf.nrx -= k + 1U;
		memmove(rf.rx, nl + 1, rf.nrx);
		if (!strncmp(rf_got, rf_want, strlen(rf_want)))
			return 1;
	}
	rf_got[0] = 0;
	return 0;
}

/* a TBXF PING of the updater (updproto.h) on the channel, with one of the phone's credits */
static void rf_ping(uint32_t seq)
{
	uint8_t f[24];
	uint32_t crc;

	memset(f, 0, sizeof(f));
	memcpy(f, "TBXF", 4);
	f[4] = (uint8_t)UPD_PING;
	f[6] = (uint8_t)seq;
	f[7] = (uint8_t)(seq >> 8);
	crc = upd_crc32(0, f, 20);
	f[20] = (uint8_t)crc;
	f[21] = (uint8_t)(crc >> 8);
	f[22] = (uint8_t)(crc >> 16);
	f[23] = (uint8_t)(crc >> 24);
	pump_until(rf_credit, 2000000);
	rf.credits--;
	rf_tx(RF_DLCI, 0xEF, f, sizeof(f), 0, 0);
}

static uint8_t mt_key[16];		/* the key the new phone paired with */

/* boot with the saved setting bt off: the radio at 5 s, the generator's first seed before it; no LE
 * advertising */
static void t_maint_boot(void)
{
	const char *rdy, *st;
	uint32_t e0;

	printf("== the helper on our controller (MAINT, plan 20 M8.1): the radio start, no LE advertising\n");
	check(has_line("bt: radio start in 5 s (maintenance helper: whatever the setting)") && !cur_settings.bt,
	      "boot with the saved setting bt off: bt_host_boot plans the helper's radio start in 5 s");
	pump(4500000);
	check(!host_on() && !bt_radio_on(), "nothing started before the 5 s");
	check(pump_until(host_on, 3000000), "the radio started at 5 s: BTstack working on our controller");
	rdy = strstr(logbuf, "rng: ready: ");
	st = strstr(logbuf, "bt: start (boot)");
	check(rdy && st && rdy < st && ctrl_rng_ready() && has_line("bt: random seed stored in the key region"),
	      "the generator's first seed before the radio start (rng: ready, then bt: start), a seed stored");
	check(!cur_settings.bt && !settings_updates, "the saved setting untouched (bt %u, %u updates)",
	      cur_settings.bt, settings_updates);
	pump(300000);
	e0 = adv_events();
	pump(2000000);
	check(!adv_is_on() && adv_events() == e0 && ctrl_link_state() != CTRL_LINK_ARMED,
	      "no LE advertising: none enabled, no advertising event in 2 s (%u), no CONNECT_IND path armed",
	      adv_events() - e0);
}

/* the pairing window (pair_open): a new phone pairs outside pairing mode while no classic key is stored;
 * once one is, another phone's pairing is refused */
static void t_maint_pair(void)
{
	bd_addr_t a;
	link_key_t k;
	link_key_type_t type = INVALID_LINK_KEY;
	uint32_t u0, c0, i;

	printf("== the helper's pairing window: no classic key stored, the first %u min after the boot\n",
	       BT_MAINT_PAIR_MS / 60000U);
	log_clear();
	for (i = 0; i < 6; i++)
		a[i] = ph2_bd[5 - i];
	u0 = ups_n;
	c0 = cmds.n;
	phone_new(CL_BASE ",pair,idle:2,encrypt:16,idle:2,wait:2000");
	check(pump_until(cl_link_up, 4000000), "a new phone connects (no pairing mode, no key stored)");
	check(pump_until(cl_enc, 6000000), "it pairs in the helper's window, then encrypts the link");
	pump(200000);
	check(cp.sp_ok == 1 && cp.sp_cb_ok == 1 && cp.sp_e_ok == 1 && cp.auth_ok == 1 &&
	      sent_from(0x042B, c0) == 1 && sent_from(0x042C, c0) == 1 && up_count(0x36, u0, 0) == 1,
	      "Secure Simple Pairing: IO Capability Request Reply, User Confirmation Request Reply, Simple "
	      "Pairing Complete 0, the phone's checks right");
	check(gap_get_link_key_for_bd_addr(a, k, &type) && !memcmp(k, cp.lk, 16) &&
	      has_line("bt: link key (type 4) stored for 5c:a9:87:65:43:21"),
	      "the key in BTstack's TLV store, the phone's own");
	memcpy(mt_key, cp.lk, 16);
	snprintf(cp.script + strlen(cp.script), sizeof(cp.script) - strlen(cp.script), ",detach:19");
	check(pump_until(cl_link_down, 4000000), "the phone leaves");
	pump(500000);

	u0 = ups_n;
	c0 = cmds.n;
	phone(CL_BASE ",pair,wait:3000");
	cp.has_key = 0;
	check(pump_until(cl_link_up, 4000000), "another phone without a key connects");
	pump_until(cl_link_down, 4000000);
	check(cl_link_down() && up_count(0x31, u0, -1) == 1 && !sent_from(0x042B, c0) && !sent_from(0x042C, c0) &&
	      !cp.sp_ok && has_line("classic pairing from 12:34:56:78:9a:bc refused"),
	      "its pairing refused now that a key is stored: no reply, the link ended, bt_host.c logs it");
	check(!key_missing_sent(0), "never key missing (0x06)");
	pump(500000);
}

static void sdp_ask(uint8_t tid, uint16_t uuid)
{
	/* Service Search Attribute Request: one UUID; 672 bytes at most; attributes 0x0000..0xFFFF */
	uint8_t q[20] = { 0x06, 0x00, 0, 0x00, 15, 0x35, 0x03, 0x19, 0, 0, 0x02, 0xA0, 0x35, 0x05, 0x0A,
			  0x00, 0x00, 0xFF, 0xFF, 0x00 };

	q[2] = tid;
	q[8] = (uint8_t)(uuid >> 8);
	q[9] = (uint8_t)uuid;
	ph.sdp_got = 0;
	ph_send(PC_SDP, q, sizeof(q));
	pump_until(ph_sdp_got, 2000000);
}

/* the paired phone back: no A2DP sink record, the update record on channel 7, AVDTP and AVCTP refused */
static void t_maint_audio(void)
{
	int ok;

	printf("== the helper: no A2DP and no AVRCP; the update link's SDP record\n");
	log_clear();
	phone_new(CL_BASE ",auth,encrypt:16");
	memcpy(cp.key, mt_key, 16);
	cp.has_key = 1;
	check(pump_until(cl_enc, 4000000), "the paired phone back: its authentication and encryption");
	pump(100000);
	check(ph_open_now(PC_SDP, PSM_SDP), "SDP: the phone's channel (PSM 1) open");
	sdp_ask(1, 0x110B);
	check(ph.sdp_got && ph.sdp[0] == 0x07 && ph.sdp_n > 7 &&
	      !find_bytes(ph.sdp, ph.sdp_n, (const uint8_t *)"\x19\x11\x0B", 3),
	      "SDP: no Audio Sink (0x110B) record (%u bytes of attribute lists)",
	      ph.sdp_n > 7 ? be16v(ph.sdp + 5) : 0);
	sdp_ask(2, 0x1101);
	check(ph.sdp_got && ph.sdp[0] == 0x07 && ph.sdp_n > 7 &&
	      find_bytes(ph.sdp, ph.sdp_n, (const uint8_t *)"\x19\x11\x01", 3) &&
	      find_bytes(ph.sdp, ph.sdp_n, (const uint8_t *)"\x19\x00\x03\x08\x07", 5),
	      "SDP: the update link's Serial Port record, RFCOMM server channel 7");
	ok = ph_open_now(PC_SIG, PSM_AVDTP);
	check(!ok && ph.ch[PC_SIG].result == 2 &&
	      has_line("bt: a2dp: refused from (maintenance helper) 5c:a9:87:65:43:21"),
	      "AVDTP (PSM 0x19) refused: PSM not supported (result %u), bt_port.c logs it",
	      ph.ch[PC_SIG].result);
	ok = ph_open_now(PC_AVCTP, PSM_AVCTP);
	check(!ok && ph.ch[PC_AVCTP].result == 2 &&
	      has_line("bt: avrcp: refused from (maintenance helper) 5c:a9:87:65:43:21"),
	      "AVCTP (PSM 0x17) refused: PSM not supported (result %u), bt_port.c logs it",
	      ph.ch[PC_AVCTP].result);
	pump(500000);
	check(cl_link_up() && !streaming() && !rc_up() && !pl.plays && !ph.unit_conn,
	      "no sink, no AVRCP, the player never opened, the unit opened no channel; the link stays");
}

/* the update link from the bonded phone on its encrypted link: RFCOMM channel 7, READY v2, a PING */
static void t_maint_update(void)
{
	static const uint8_t pn[10] = { 0x83, 0x11, RF_DLCI, 0xF0, 0, 0, (uint8_t)BT_UPD_FRAME,
					(uint8_t)(BT_UPD_FRAME >> 8), 0, 7 };
	static const uint8_t msc[4] = { 0xE3, 0x05, RF_DLCI << 2 | 3, 0x8D };
	char want[80];

	printf("== the helper's update link on our controller: RFCOMM channel 7, READY v2\n");
	log_clear();
	memset(&rf, 0, sizeof(rf));
	check(ph_open_now(PC_RFCOMM, RF_PSM), "L2CAP: the phone's RFCOMM channel (PSM 3) open");
	rf_tx(0, 0x3F, 0, 0, 0, 0);
	check(pump_until(rf_mux, 1000000), "RFCOMM: SABM on DLCI 0, the unit's UA");
	rf_tx(0, 0xEF, pn, sizeof(pn), 0, 0);
	pump_until(rf_pn, 1000000);
	check(rf.pn_seen && rf.pn_flow == 0xE0 && rf.pn_mtu == BT_UPD_FRAME,
	      "PN for DLCI %u: credit based flow (%02x), frames of %u bytes", RF_DLCI, rf.pn_flow, rf.pn_mtu);
	rf_tx(RF_DLCI, 0x3F, 0, 0, 0, 0);
	check(pump_until(rf_dlc, 2000000) && rf.dlc_up && !rf.dm,
	      "SABM on DLCI %u (server channel 7): the unit's UA (an encrypted link of a bonded phone)", RF_DLCI);
	rf_tx(0, 0xEF, msc, sizeof(msc), 0, 0);
	check(pump_until(rf_msc, 1000000), "MSC both ways");
	snprintf(want, sizeof(want), "@@READY v2 slot=%08x running=%08x size=", SLOT_B, SLOT_A);
	snprintf(rf_want, sizeof(rf_want), "@@READY");
	pump_until(rf_line, 2000000);
	check(!strncmp(rf_got, want, strlen(want)) && strstr(rf_got, " build=" BUILD_ID) &&
	      has_line("bt: update link open from 5C:A9:87:65:43:21"),
	      "READY v2 from the step engine: the inactive slot, the running one, the build (%s)", rf_got);
	rf_ping(1);
	snprintf(rf_want, sizeof(rf_want), "@@ACK 0001");
	pump_until(rf_line, 2000000);
	check(rf_got[0] != 0, "a PING frame (seq 1) answered with @@ACK 0001 (%s)", rf_got);
	check(!rf.bad_fcs && rf.credits >= 0 && bt_upd_state() == BT_UPD_LINK,
	      "every frame's FCS right, the phone within its credits (%d), the update link open",
	      (int)rf.credits);
	snprintf(cp.script + strlen(cp.script), sizeof(cp.script) - strlen(cp.script), ",detach:19");
	check(pump_until(cl_link_down, 4000000) && bt_upd_state() == BT_UPD_OFF &&
	      has_line("bt: update link closed (by the host or link loss)"),
	      "the phone leaves: the update link closed");
	pump(500000);
}

/* plan 14: the helper's BT OFF and BT ON never change the saved radio setting */
static void t_maint_setting(void)
{
	uint32_t n0 = settings_updates;

	printf("== the helper's BT OFF and BT ON leave the saved setting alone\n");
	cur_settings.bt = 1;		/* as the normal firmware saved it */
	bt("OFF");
	check(!strncmp(reply, "@@BT off", 8) && !bt_radio_on() && radio_off() && cur_settings.bt == 1 &&
	      settings_updates == n0, "BT OFF: the radio off, the saved setting still on (%s)", reply);
	cur_settings.bt = 0;
	bt("ON");
	check(pump_until(host_on, 3000000) && cur_settings.bt == 0 && settings_updates == n0,
	      "BT ON: the radio on, the saved setting still off (%s)", reply);
}

/* BT_MAINT_PAIR_MS after the boot the window ends: with no key stored, a new phone is refused */
static void t_maint_window_over(void)
{
	uint32_t u0, c0;

	printf("== the end of the pairing window, %u min after the boot\n", BT_MAINT_PAIR_MS / 60000U);
	bt("FORGET");
	check(!strcmp(reply, "@@BT forget keys=1/0"), "BT FORGET: the phone's key deleted, none stored (%s)",
	      reply);
	check(uptime_ms() < BT_MAINT_PAIR_MS, "still inside the window (%u ms after the boot)", uptime_ms());
	bt("OFF");
	log_clear();
	pump((uint64_t)(BT_MAINT_PAIR_MS - uptime_ms() + 500U) * 1000U);
	check(has_line("bt: helper: pairing without a stored key is over (10 min after the boot)"),
	      "the window's end logged");
	bt("ON");
	check(pump_until(host_on, 3000000), "BT ON");
	u0 = ups_n;
	c0 = cmds.n;
	phone_new(CL_BASE ",pair,wait:3000");
	check(pump_until(cl_link_up, 4000000), "a new phone connects, no key stored");
	pump_until(cl_link_down, 4000000);
	check(cl_link_down() && up_count(0x31, u0, -1) == 1 && !sent_from(0x042B, c0) && !sent_from(0x042C, c0) &&
	      !cp.sp_ok && has_line("classic pairing from 5c:a9:87:65:43:21 refused"),
	      "its pairing refused after the window (pairing mode only now)");
	bt("OFF");
	check(!bt_radio_on() && radio_off() && !key_missing_sent(0), "BT OFF; never key missing (0x06)");
}

int main(int argc, char **argv)
{
	verbose = argc >= 2 && !strcmp(argv[1], "-v");
#if MAINT
	swt_init(&timers);
	model_reset();
	heap_init(&gheap, gheap_mem, sizeof(gheap_mem));
	memset(keyflash, 0xFF, sizeof(keyflash));
	bt_host_boot();			/* the saved setting bt off (cur_settings zero) */
	t_maint_boot();
	t_maint_pair();
	t_maint_audio();
	t_maint_update();
	t_maint_setting();
	t_maint_window_over();
	printf("\n%s: %d failure(s)\n", failures ? "FAILED" :
	       "all checks of the helper on our controller passed (MAINT)", failures);
	return failures ? 1 : 0;
#endif
	swt_init(&timers);
	model_reset();
	heap_init(&gheap, gheap_mem, sizeof(gheap_mem));
	memset(keyflash, 0xFF, sizeof(keyflash));
	bt_host_boot();
	pump(100000);
	t_raw_aes();
	log_clear();
	t_init();
	t_adv();
	t_link();
	t_update_misses();
	t_commands();
	t_host_disconnect();
	t_ccm_kat();
	t_enc();
	t_enc_again();
	t_ltk_negative();
	t_central_terminates();
	t_room();
	t_classic();
	t_reconnect();
	t_reconnect_switch();
	t_pair();
	t_off();
	t_rng_seed();
	printf("NUM key_region_writes %u erases %u; aes_runs %u; central_events %u heard %u\n",
	       key_writes, key_erases, mdl.aes, cen.nev, cen.heard);
	printf("\n%s: %d failure(s)%s\n", failures ? "FAILED" : "all BTstack on our controller checks passed",
	       failures, CTRL_KEY_MISSING ? " (CTRL_KEY_MISSING 1)" : "");
	return failures ? 1 : 0;
}
