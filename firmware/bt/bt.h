/*
 * bt.h: Bluetooth (analysis/bt/00-plan.md). Our own controller
 * (ctrl/ctrl_hci.c, plan 20) brings the radio up on request and talks raw
 * HCI over the command link (bt_hci.c, stage 1); BTstack runs on top of it
 * (bt_port.c, bt_host.c, bt_host.h; stage 2). Until plan 20 M8.4 the
 * controller was the vendor's BBLib2 at its vendor addresses (bt_hw.c).
 */
#ifndef BT_H
#define BT_H

#include <stdint.h>

#ifndef BT
#define BT 0
#endif
#ifndef CTRL_HCI
#define CTRL_HCI 0		/* plan 20 M4.2: BTstack on our own controller (ctrl/ctrl_hci.c) */
#endif

/* bt_peek.c (BT=1 and CTRL=own builds): the words after "@@TBX BT "; 1 if
 * they were a PEEK (answered), 0 otherwise. */
int bt_peek_cmd(const char *args);

#if BT
/* ---- the controller's bring up, process timer, stop (ctrl/ctrl_hci.c) ---- */

#define BT_RING_BYTES    4096U	/* RX ring of what the controller passes up, power of two
				 * (stage 4: 11 media packets, about 87 ms of A2DP) */

enum bt_step {
	BT_STEP_OK, BT_STEP_BOARD, BT_STEP_PULSE, BT_STEP_PARAMS, BT_STEP_ANA,
	BT_STEP_HEAP, BT_STEP_INIT,
};

struct bt_init_info {
	uint32_t step;			/* enum bt_step that failed */
	uint32_t ms;			/* whole bring up */
	uint32_t trim;			/* 0x7600 | BOARD trim */
	uint32_t c8;			/* 0x4000C8 after the pulse */
	uint32_t anaf_before, anaf_after;	/* analog reg 0xF */
	uint32_t heap;			/* private heap bytes */
	const char *version;		/* the controller's name */
};

struct bt_stats {			/* of the running or the last session */
	uint32_t irq, irq_max_us;	/* IRQ 9 handler runs, longest */
	uint32_t proc, proc_max_us;	/* process timer passes, longest */
	uint32_t heap_used, heap_peak;	/* the vendor controller's private heap: 0 on ours */
	uint32_t ring_used, ring_peak, ring_drops;	/* bytes, with 3 per packet */
	uint32_t cb0, cb2, cb7, cb8, cb9, cb11;	/* the vendor controller's callbacks: 0 on ours */
	uint32_t crit_errors;		/* the same: unbalanced critical sections */
};

/* Steps 1..8 of the plan; 1 ok (radio on), 0 failed (r->step; radio off,
 * heap returned). Logs each step. */
uint32_t bt_hw_init(struct bt_init_info *r);
void bt_hw_stop(void);			/* radio off and heap returned, if on */
uint32_t bt_radio_on(void);
const char *bt_host_name(void);		/* the unit's name (bt_host.c), MyTimeBox-XXXX once the radio ran */
void bt_get_stats(struct bt_stats *s);
/* The oldest packet the controller passed up: its length (0: none), type
 * (hci_link.h's HCI_LINK_UP_*) and up to max of its bytes in buf. */
uint32_t bt_ring_get(uint32_t *type, uint8_t *buf, uint32_t max);
/* Stage 2: a packet into the ring as the controller puts it (the port's
 * own answers); 1 stored, 0 dropped (counted). ISR safe. */
uint32_t bt_ring_put(uint32_t type, const uint8_t *p, uint32_t n);
/* Stage 2: the BD_ADDR of the next bt_hw_init (key region; until set, the
 * bt_addr.h value), least significant byte first */
void bt_hw_set_addr(const uint8_t bd[6]);
const uint8_t *bt_hw_addr(void);
/* Stage 2: called after every process timer pass instead of bt_hci_poll
 * (NULL: bt_hci_poll, the raw mode); set it before bt_hw_init */
void bt_hw_set_hook(void (*hook)(void));
uint32_t bt_hw_hosted(void);		/* radio on with a hook: the host runs it */
void bt_hw_process_now(void);		/* one process pass now (shutdown loop) */

/* ---- bt_hci.c: the "@@TBX BT ..." commands (README "Bluetooth stage 1") -- */

void bt_cmd(const char *args);		/* the words after "@@TBX BT " */
void bt_hci_poll(void);			/* process timer, after the controller's pass */
/* Radio off if on (update mode, power off, soft reset, charger unplugged):
 * a running BT CMD or PRESET ends with its reply (status none), then a
 * log line; while the host runs, its shutdown (bt_host.c) instead. */
void bt_stop(const char *why);
/* Stage 2: the host's command words (1: handled) and its shutdown, both
 * called by bt_cmd and bt_stop when set (bt_host_boot). */
void bt_hci_set_host(int (*cmd)(const char *args), void (*stop)(const char *why));
/* Stage 2: the LE static address of the ADV preset (key region; until
 * set, bt_addr.h), least significant byte first */
void bt_hci_set_le_addr(const uint8_t le[6]);
#endif

#endif
