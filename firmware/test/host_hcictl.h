/*
 * host_hcictl.h: the controls of the fake of our own controller's HCI layer
 * (test/host_hcictl.c) that the host tests use: test/host_bt.c (BTstack, its
 * scripted peers) and test/host_cmd.c (the raw BT INIT, CMD and PRESET of
 * bt_hci.c behind tools/tbx.py). Both are built as the shipped firmware is
 * (CTRL_HCI, CTRL_OWN), so this fake stands where ctrl/ctrl_hci.c and the
 * link layer below it run on the unit.
 */
#ifndef HOST_HCICTL_H
#define HOST_HCICTL_H

#include <stdint.h>

#define HOST_HCICTL_CMDLOG 1024

struct host_hcictl_cmd {		/* one HCI command given to the fake */
	uint16_t op;
	uint8_t len;			/* parameter length */
	uint8_t rc;			/* what the send call returned */
	uint8_t p[64];			/* the first 64 parameter bytes */
};

/* called after the fake answered a command (inside the send call, after
 * the answer: the events the peer puts up follow it, as a classic
 * command's events follow its Command Status on our controller) / for
 * each ACL packet the host sent (from the next process pass) */
extern void (*host_hcictl_on_cmd)(uint32_t op, const uint8_t *p, uint32_t n);
extern void (*host_hcictl_on_acl)(const uint8_t *p, uint32_t n);
extern int host_hcictl_nocp;		/* 1: Number_Of_Completed_Packets per ACL packet */
extern struct host_hcictl_cmd host_hcictl_cmdlog[HOST_HCICTL_CMDLOG];
extern uint32_t host_hcictl_ncmd;	/* entries in the log */
extern uint32_t host_hcictl_nrefused;	/* sends the fake refused (rc != 0) */
extern uint32_t host_hcictl_unknown;	/* commands answered with status 01 (unknown command) */
extern uint16_t host_hcictl_unknown_op[8];	/* the first of them */
extern uint32_t host_hcictl_acl_sent, host_hcictl_acl_refused;
extern uint32_t host_hcictl_acl_inuse;	/* classic ACL buffers in use (CTRL_CL_ACL_N) */
extern uint32_t host_hcictl_le_inuse;	/* LE ACL buffers in use (CTRL_ACL_N) */
extern uint32_t host_hcictl_nocp_sent;
extern uint32_t host_hcictl_adv_on;	/* advertising (off again at an LE connection) */
extern uint32_t host_hcictl_scan_enable;	/* the Write_Scan_Enable value last accepted (0xFF: none) */
extern uint32_t host_hcictl_resets;	/* HCI Reset commands seen */
extern uint16_t host_hcictl_handles[4];	/* connection handles ACL data may use (0: free) */
extern uint32_t host_hcictl_hold[2];	/* opcodes never answered (0: none): the timeout paths */
extern uint32_t host_hcictl_cs_fail_op, host_hcictl_cs_fail_status;	/* one refused Command Status */
extern int host_hcictl_fail_init;	/* the bring up fails at its last step (step=init) */
extern uint32_t host_hcictl_trim;	/* RF 0x3C after the bring up (0x7600 | BOARD trim) */
extern uint32_t host_hcictl_rf10, host_hcictl_rf14;	/* RF 0x10, 0x14 after it (ctrl_hw.c C18) */
extern uint8_t host_hcictl_remote_feat[8];	/* the phone's LMP features (page 0, page 1) */
extern uint8_t host_hcictl_remote_feat1[8];
extern char host_hcictl_trace[8192];
/* the random generator's seed source at ctrl_rng_boot (the test's battery
 * ADC; NULL: a fixed seed) */
extern uint32_t (*host_hcictl_entropy)(uint32_t *raw);

/* a packet up into the RX ring now (HCI_LINK_UP_EVENT or HCI_LINK_UP_ACL; p at
 * the event code or the ACL header), as the link layer's hooks put it */
void host_hcictl_emit(uint32_t type, const uint8_t *p, uint32_t n);
void host_hcictl_handle_add(uint32_t handle);
void host_hcictl_handle_del(uint32_t handle);	/* frees the ACL buffers of that handle too */
void host_hcictl_reset_log(void);
void host_hcictl_inject(const uint8_t *e, uint32_t n);	/* up at the next process pass (ff: ACL) */
int host_hcictl_initialised(void);

/* the test's register model (0x4000C8, 0x400010): the bring up's writes */
uint32_t host_bt_rd(uint32_t a);
void host_bt_wr(uint32_t a, uint32_t v);

#endif
