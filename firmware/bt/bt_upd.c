/*
 * bt_upd.c: our firmware update over Bluetooth (plan 11,
 * analysis/bt/11-bt-update-plan.md sections 3.2 and 4, README "Bluetooth
 * update"): the RFCOMM transport of the updater protocol.
 *
 * Service: RFCOMM channel BT_UPD_CHANNEL with an SPP record named
 * BT_UPD_NAME, registered at every radio start after the GAP settings
 * (RFCOMM takes the security level set there: level 2, an encrypted link)
 * and gone with BTstack's deinit at every stop. A connection is accepted
 * only on an encrypted link of a bonded device (a stored link key), and
 * only one at a time. Its peer is the update host (bt_host_update_host,
 * plan 11 R8): never the last phone, no A2DP or AVRCP from it.
 *
 * Plan 25 (not in MAINT builds): the phone app's channel BT_UPD_APP_CHANNEL,
 * the same service with an SPP record of its own UUID (on the heap while
 * the radio runs: BTstack keeps a pointer to it). One session at a time
 * across both channels. Its peer is not the update host (the phone keeps
 * its music and stays the last phone); at the session's first ERASE or
 * WRITE its stream is paused (bt_host_update_pause), until the session
 * closes without a SWITCH (after one the reboot ends it). After its SWITCH
 * the phone becomes the last phone (bt_host_update_sender, finding 7), so
 * the restart pages it and not another phone.
 *
 * Flow control (plan F12: the 4 KiB receive ring of the controller drops packets
 * for good when full): manual credits, BT_UPD_CREDITS to start, one more
 * after each RFCOMM frame has been copied into the frame receiver; while
 * a frame is worked on (platform/updstep.c) the credits are held and
 * granted after its reply is queued, so at most BT_UPD_CREDITS frames of
 * at most BT_UPD_FRAME bytes are ever in flight.
 *
 * Session (on the heap only while the link is open: the frame buffer of
 * 4,120 bytes, the page buffer and the receiver): READY v2 on open, then
 * updstep.c's frames against the inactive slot (flash.c's guard), one
 * piece per main loop pass from bt_upd_poll (the main loop hook, never
 * from BTstack's handlers or the controller's process hook), the reply lines
 * sent as soon as RFCOMM can send. A tone or voice prompt playing when
 * the link opens is stopped (a stream cannot run: one link at a time),
 * and so is a ringing alarm (plan 12: the user is at the PC).
 * SWITCH: once its ACK has been handed to RFCOMM, BT_UPD_REBOOT_MS later
 * the sound stopped and the pending settings saved as at the power key's
 * reset (settings_flush, whose bt_stop closes the link cleanly: an alarm
 * change waits for the sound to end, so a once alarm that rang during the
 * link would come back on; 2026-11-20), then power_soft_reset; the same
 * after the helper's RELOCATE and BACK (plan 14).
 *
 * Plan 14: LAYOUT, SETUP, TARGET, STOCK, RELOCATE, BACK go to app/slot.c
 * (slot_job); after TARGET 1 (the helper's WRITE STOCK) ERASE and WRITE
 * go to flash.c's helper region (flash_maint_erase, flash_maint_write),
 * which only a MAINT build has. Plan 15: VOICE goes to slot_job too, and
 * TARGET 2 to slot.c's upds_hal_voice; after it ERASE and WRITE go to
 * the VOICE region (flash_voice_erase, flash_voice_write, MAINT only).
 * The last frame and its result are kept for the helper's screen
 * (bt_upd_last).
 *
 * Without ENABLE_CLASSIC (no RFCOMM; the CTRL=own HOST=1 build of plan 20
 * M4.2, which has classic since M5.2): no update link; the functions below
 * the classic part answer "off" (the UART updater stays).
 */
#include "platform.h"
#include "drivers.h"
#include "app.h"
#include "audio.h"
#include "updproto.h"
#include "bt_host.h"

#if BT
#include "btstack_config.h"
#endif

#if BT && defined(ENABLE_CLASSIC)
#include "btstack_event.h"
#include "hci.h"
#include "gap.h"
#include "classic/rfcomm.h"
#include "classic/spp_server.h"
#include "classic/sdp_server.h"
#include "classic/sdp_util.h"

#define UL(x) ((unsigned long)(x))

struct ses {
	struct upds s;
	uint16_t cid, max;
	uint16_t handle;		/* the ACL link */
	uint8_t chan, paused;		/* server channel; plan 25: its phone's stream paused */
	uint8_t sender;			/* plan 25 finding 7: its phone made the last phone at the SWITCH */
	uint32_t owed;			/* credits held while a frame is worked on */
	uint32_t asked;			/* a CAN_SEND_NOW request is out */
	uint32_t t0_ms, packets, bytes;
	uint32_t buf[(UPD_FRAME_MAX + 3) / 4];
	uint32_t page[UPD_PAGE / 4];
};

static uint8_t sdp_spp[128];		/* the SDP record (about 80 bytes) */
static struct ses *ses;			/* the open link, NULL: none */
/* after a SWITCH: 1 + the uptime ms of the reset, 0 none. Outside the
 * session: the table already boots the new slot, so the reset must also
 * happen when the link closes before the timer (the host closing right
 * after the ACK, a link loss, BT OFF) */
static uint32_t reboot_ms;
static struct {
	uint32_t links, refused, nomem;
	uint32_t last_type, last_r, last_n;	/* the last frame finished (bt_upd_last) */
} us;

/* ---- the flash of updstep.c: flash.c's inactive slot, slot.c ------------------------------ */

static uint32_t reason(enum flash_err e)
{
	if (e == FLASH_OK)
		return UPD_R_OK;
	if (e == FLASH_E_PATCH)
		return UPD_R_PATCH;
	if (e == FLASH_E_VERIFY)
		return UPD_R_VERIFY;
	if (e == FLASH_E_BOUNDS || e == FLASH_E_ALIGN)
		return UPD_R_BOUNDS;
	return UPD_R_FLASH;
}

uint32_t upds_hal_read(uint32_t addr, void *buf, uint32_t len)
{
	return flash_read(addr, buf, len) ? UPD_R_OK : UPD_R_FLASH;
}

/* the inactive slot, or (plan 14, TARGET 1 of the helper) its region, or
 * (plan 15, TARGET 2) the VOICE region */
uint32_t upds_hal_erase(uint32_t addr)
{
#if MAINT
	if (flash_voice_range_ok(addr, FLASH_SECTOR))
		return reason(flash_voice_erase(addr));
	if (!flash_slot_range_ok(addr, FLASH_SECTOR))
		return reason(flash_maint_erase(addr));
#endif
	return reason(flash_slot_erase(addr));
}

uint32_t upds_hal_write(uint32_t addr, const void *page)
{
#if MAINT
	if (flash_voice_range_ok(addr, FLASH_PAGE))
		return reason(flash_voice_write(addr, page));
	if (!flash_slot_range_ok(addr, FLASH_PAGE))
		return reason(flash_maint_write(addr, page));
#endif
	return reason(flash_slot_write(addr, page));
}

uint32_t upds_hal_job(uint32_t type, uint32_t arg, uint32_t first, char *text, uint32_t size)
{
	return slot_job(type, arg, first, text, size);
}

uint32_t upds_hal_note(uint32_t slot)
{
	return slot_note_change(slot);
}

/* Plan 25 finding 11: the table check's 1 KiB from the frame buffer's data part, idle while the
 * switch runs (the frame was parsed, the reply has its own buffers, frames arriving meanwhile are
 * dropped; the CRC job reads flash into the same place), so the switch needs no heap */
_Static_assert(UPD_MAX_DATA >= 2U * FLASH_TABLE_BYTES, "the frame buffer holds the table check's work");

uint32_t upds_hal_switch(void)
{
	return slot_switch((uint8_t *)ses->buf + UPD_HDR);
}

/* ---- the link ------------------------------------------------------------------------------ */

#if !MAINT
/* plan 25: the app's SPP record. Its UUID as the record carries it (big endian, the Bluetooth
 * byte order; de_add_uuid128 copies it as it is), b3e56df9-61f8-4b34-87b9-88932955813f */
static const uint8_t app_uuid[16] = { 0xb3, 0xe5, 0x6d, 0xf9, 0x61, 0xf8, 0x4b, 0x34,
				      0x87, 0xb9, 0x88, 0x93, 0x29, 0x55, 0x81, 0x3f };
static uint8_t *sdp_app;		/* the record on the heap, exactly its size; NULL: none */

static void on_rfcomm(uint8_t type, uint16_t channel, uint8_t *p, uint16_t n);

static void app_start(void)
{
	uint8_t rec[128];		/* the record is built here, then kept on the heap (116 bytes, host_bt case 69) */
	uint32_t n;
	uint8_t r;

	r = rfcomm_register_service_with_initial_credits(on_rfcomm, BT_UPD_APP_CHANNEL, BT_UPD_FRAME,
							 BT_UPD_CREDITS);
	if (r)
		log_printf("bt: update service on RFCOMM channel %u not registered (%02x)",
			   BT_UPD_APP_CHANNEL, r);
	memset(rec, 0, sizeof(rec));
	spp_create_custom_sdp_record(rec, sdp_create_service_record_handle(), app_uuid,
				     BT_UPD_APP_CHANNEL, BT_UPD_APP_NAME);
	n = de_get_len(rec);
	if (!sdp_app)			/* else kept from a start whose stop did not run */
		sdp_app = mem_alloc(n);
	if (!sdp_app) {
		log_printf("bt: app update SDP record not registered: no %lu bytes of heap", UL(n));
		return;
	}
	memcpy(sdp_app, rec, n);
	r = sdp_register_service(sdp_app);
	if (r)
		log_printf("bt: app update SDP record not registered (%02x)", r);
}

static void app_stop(void)
{
	if (!sdp_app)
		return;
	sdp_unregister_service(sdp_get_service_record_handle(sdp_app));
	mem_free(sdp_app);
	sdp_app = 0;
}

/* before the step engine works on it: the first ERASE or WRITE of an app session
 * (PING, CRC and ABORT of a dry run leave the music alone) */
static void app_pause(void)
{
	if (ses->chan == BT_UPD_APP_CHANNEL && !ses->paused &&
	    (ses->s.job == UPD_ERASE || ses->s.job == UPD_WRITE)) {
		ses->paused = 1;
		bt_host_update_pause(ses->handle, 1);
	}
}

/* the session closes: without a SWITCH the phone may play again */
static void app_resume(void)
{
	if (ses->paused && !ses->s.switched)
		bt_host_update_pause(ses->handle, 0);
}

/* finding 7: once the SWITCH succeeded, before its ACK goes out: the restart pages the phone that sent it */
static void app_switched(void)
{
	if (ses->chan == BT_UPD_APP_CHANNEL && ses->s.switched && !ses->sender) {
		ses->sender = 1;
		bt_host_update_sender(ses->handle);
	}
}
#else
#define app_start()    ((void)0)
#define app_stop()     ((void)0)
#define app_pause()    ((void)0)
#define app_resume()   ((void)0)
#define app_switched() ((void)0)
#endif

static void flush(void)
{
	struct upds *s = &ses->s;
	uint32_t n, i;

	if (!s->nout)
		return;
	if (!rfcomm_can_send_packet_now(ses->cid)) {
		if (!ses->asked) {
			ses->asked = 1;
			rfcomm_request_can_send_now_event(ses->cid);
		}
		return;
	}
	n = s->nout < ses->max ? s->nout : ses->max;
	if (rfcomm_send(ses->cid, (uint8_t *)s->out, (uint16_t)n))
		return;
	for (i = n; i < s->nout; i++)
		s->out[i - n] = s->out[i];
	s->nout -= n;
}

static void close_session(const char *why)
{
	struct upd_stats *st = &ses->s.u.st;

	log_printf("bt: update link closed (%s) after %lu ms: %lu packets, %lu bytes, frames %lu, "
		   "crc errors %lu, timeouts %lu, naks %lu, dropped while busy %lu, slot %s",
		   why, UL(uptime_ms() - ses->t0_ms), UL(ses->packets), UL(ses->bytes), UL(st->frames),
		   UL(st->crc_errors), UL(st->timeouts), UL(st->naks), UL(ses->s.busy_drops),
		   ses->s.u.dirty ? "changed" : "unchanged");
	if (ses->s.switched && !reboot_ms)
		reboot_ms = 1 + uptime_ms();	/* the next main loop pass */
	app_resume();
	mem_free(ses);
	ses = 0;
}

static void open_session(const uint8_t *p)
{
	bd_addr_t a;
	uint16_t cid = rfcomm_event_channel_opened_get_rfcomm_cid(p);

	rfcomm_event_channel_opened_get_bd_addr(p, a);
	if (ses) {			/* accepted only without a session: not reached */
		rfcomm_disconnect(cid);
		return;
	}
	ses = mem_alloc(sizeof(*ses));
	if (!ses) {
		us.nomem++;
		log_printf("bt: update link from %s refused: no %lu bytes of heap", bd_addr_to_str(a),
			   UL(sizeof(*ses)));
		rfcomm_disconnect(cid);
		return;
	}
	memset(ses, 0, sizeof(*ses));
	ses->cid = cid;
	ses->handle = rfcomm_event_channel_opened_get_con_handle(p);
	ses->chan = rfcomm_event_channel_opened_get_server_channel(p);
	ses->max = rfcomm_event_channel_opened_get_max_frame_size(p);
	ses->t0_ms = uptime_ms();
	us.links++;
	alarm_off("update link");	/* plan 12: the user is at the PC */
	if (audio_busy() && !bt_host_streaming()) {
		audio_stop();
		log_printf("bt: update link: the sound playing was stopped");
	}
	upds_open(&ses->s, (uint8_t *)ses->buf, (uint8_t *)ses->page, BUILD_ID,
		  flash_slot_inactive(), upd_running_slot());
	log_printf("bt: update link open from %s (channel %u, cid %u, frames of %u bytes, %u credits): "
		   "slot %08lx, running %08lx", bd_addr_to_str(a), ses->chan, cid, ses->max, BT_UPD_CREDITS,
		   UL(ses->s.u.slot), UL(upd_running_slot()));
	if (ses->chan == BT_UPD_CHANNEL)	/* plan 25: not the app's phone */
		bt_host_update_host(a, ses->handle);
	bt_host_update_link(ses->handle);	/* plan 25 finding 10: D7 pages again after it */
}

static void on_data(uint16_t cid, const uint8_t *p, uint16_t n)
{
	if (!ses || cid != ses->cid)
		return;
	ses->packets++;
	ses->bytes += n;
	upds_rx(&ses->s, p, n, (uint32_t)uptime_us());
	/* the frame is in the receiver: one more credit, unless a frame is
	 * worked on (then after its reply, bt_upd_poll) */
	if (upds_busy(&ses->s) || ses->s.switched)
		ses->owed++;
	else
		rfcomm_grant_credits(cid, 1);
}

static void on_rfcomm(uint8_t type, uint16_t channel, uint8_t *p, uint16_t n)
{
	bd_addr_t a;
	link_key_t key;
	link_key_type_t kt;
	uint16_t cid;

	if (type == RFCOMM_DATA_PACKET) {
		on_data(channel, p, n);
		return;
	}
	if (type != HCI_EVENT_PACKET || n < 2)
		return;
	switch (hci_event_packet_get_type(p)) {
	case RFCOMM_EVENT_INCOMING_CONNECTION:
		rfcomm_event_incoming_connection_get_bd_addr(p, a);
		cid = rfcomm_event_incoming_connection_get_rfcomm_cid(p);
		if (ses || !gap_encryption_key_size(rfcomm_event_incoming_connection_get_con_handle(p)) ||
		    !gap_get_link_key_for_bd_addr(a, key, &kt)) {
			us.refused++;
			log_printf("bt: update link from %s refused (%s)", bd_addr_to_str(a),
				   ses ? "one is open" : "not an encrypted link of a bonded device");
			rfcomm_decline_connection(cid);
		} else {
			rfcomm_accept_connection(cid);
		}
		break;
	case RFCOMM_EVENT_CHANNEL_OPENED:
		if (rfcomm_event_channel_opened_get_status(p))
			log_printf("bt: update link not opened (%02x)",
				   rfcomm_event_channel_opened_get_status(p));
		else
			open_session(p);
		break;
	case RFCOMM_EVENT_CHANNEL_CLOSED:
		if (ses && rfcomm_event_channel_closed_get_rfcomm_cid(p) == ses->cid)
			close_session("by the host or link loss");
		break;
	case RFCOMM_EVENT_CAN_SEND_NOW:
		if (ses && rfcomm_event_can_send_now_get_rfcomm_cid(p) == ses->cid) {
			ses->asked = 0;
			flush();
		}
		break;
	default:
		break;
	}
}

void bt_upd_start(void)
{
	uint8_t r;

	rfcomm_init();
	r = rfcomm_register_service_with_initial_credits(on_rfcomm, BT_UPD_CHANNEL, BT_UPD_FRAME,
							 BT_UPD_CREDITS);
	if (r)
		log_printf("bt: update service on RFCOMM channel %u not registered (%02x)",
			   BT_UPD_CHANNEL, r);
	memset(sdp_spp, 0, sizeof(sdp_spp));
	spp_create_sdp_record(sdp_spp, sdp_create_service_record_handle(), BT_UPD_CHANNEL, BT_UPD_NAME);
	r = sdp_register_service(sdp_spp);
	if (r)
		log_printf("bt: update SDP record not registered (%02x)", r);
	app_start();
}

void bt_upd_stop(void)
{
	if (ses)
		close_session("radio off");
	app_stop();
}

void bt_upd_poll(void)
{
	uint32_t t;

	if (reboot_ms && (int32_t)(uptime_ms() + 1 - reboot_ms) >= 0) {
		reboot_ms = 0;
		log_printf("bt: update link: switched, rebooting into the new build");
		audio_stop();
		settings_flush();	/* plan 12: a once alarm that rang during the link stays off */
		power_soft_reset();
	}
	if (!ses)
		return;
	app_pause();
	upds_step(&ses->s, (uint32_t)uptime_us());
	app_switched();
	t = ses->s.last_type;
	if (t && (ses->s.last_r || t == UPD_ERASE || t == UPD_WRITE || t == UPD_SWITCH ||
		  (t > UPD_LAYOUT && t <= UPD_VOICE))) {
		us.last_type = t;
		us.last_r = ses->s.last_r;
		us.last_n++;
	}
	ses->s.last_type = 0;
	if (!upds_busy(&ses->s) && ses->owed && !ses->s.switched) {
		rfcomm_grant_credits(ses->cid, (uint8_t)ses->owed);
		ses->owed = 0;
	}
	flush();
	if (ses->s.switched && !ses->s.nout && !reboot_ms)
		reboot_ms = 1 + uptime_ms() + BT_UPD_REBOOT_MS;
}

uint32_t bt_upd_state(void)
{
	return !ses ? BT_UPD_OFF : ses->s.u.dirty ? BT_UPD_WRITING : BT_UPD_LINK;
}

const char *bt_upd_state_name(void)
{
	static const char *const names[] = { "off", "link", "writing" };

	return names[bt_upd_state()];
}

uint32_t bt_upd_last(uint32_t *type, uint32_t *r)
{
	*type = us.last_type;
	*r = us.last_r;
	return us.last_n;
}

void bt_upd_heartbeat(void)
{
	if (us.links || us.refused || us.nomem)
		log_printf("hb: bt update %s, links %lu, refused %lu, no heap %lu",
			   bt_upd_state_name(), UL(us.links), UL(us.refused), UL(us.nomem));
}
#elif BT
/* LE only (plan 20 M4.2): no update link over Bluetooth */
void bt_upd_start(void)
{
}

void bt_upd_stop(void)
{
}

void bt_upd_poll(void)
{
}

uint32_t bt_upd_state(void)
{
	return BT_UPD_OFF;
}

const char *bt_upd_state_name(void)
{
	return "off";
}

uint32_t bt_upd_last(uint32_t *type, uint32_t *r)
{
	*type = 0;
	*r = 0;
	return 0;
}

void bt_upd_heartbeat(void)
{
}
#endif
