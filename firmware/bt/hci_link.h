/*
 * hci_link.h: the HCI link between our side of Bluetooth (bt/bt_port.c,
 * BTstack's transport; bt/bt_hci.c, the raw BT CMD and PRESET) and our own
 * controller's HCI layer (ctrl/ctrl_hci.c, plan 20 M4.2). Commands and ACL
 * go down through the two calls below; events and ACL come up through the
 * RX ring (bt.h's bt_ring_get), each packet with its kind.
 *
 * Host builds (BT_HOST) link a fake of the HCI layer instead
 * (test/host_hcictl.c) or the real one (test/host_ownhost.c,
 * test/host_clhci.c).
 */
#ifndef HCI_LINK_H
#define HCI_LINK_H

#include <stdint.h>

/* send results of ctrl_hci_cmd and ctrl_hci_acl: 0 taken (a command is
 * answered into the ring, ACL is copied before the call returns), else an
 * HCI error code: 0x07 no buffer, 0x0C unknown handle or link not up, or
 * the two below */
#define HCI_LINK_QUEUED   0x00U
#define HCI_LINK_LENGTH   0x12U		/* the length byte does not match */
#define HCI_LINK_NOINIT   0xF1U		/* the radio is off */

/* packet kinds in the RX ring: the H4 packet types, which are BTstack's
 * packet types too */
#define HCI_LINK_UP_ACL   2U
#define HCI_LINK_UP_EVENT 4U

/* p at the opcode, n = 3 + parameter length */
int ctrl_hci_cmd(const uint8_t *p, uint32_t n);
/* p at the ACL header, n = 4 + data length */
int ctrl_hci_acl(const uint8_t *p, uint32_t n);

#endif
