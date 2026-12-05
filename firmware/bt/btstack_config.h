/*
 * btstack_config.h: the configuration of BTstack v1.8.3
 * (firmware/third_party/btstack, Bluetooth stage 2, README "Bluetooth
 * stage 2", analysis/bt/07-stage2-plan.md section 3.1). BTstack includes
 * this file from every one of its sources.
 *
 * Classic and LE peripheral, no LE central, no SCO, no Secure Connections
 * (the controller has none, 06-stage1-plan.md F6). Memory: HAVE_MALLOC on
 * a private heap carved from the global heap while the radio is on
 * (bt/bt_port.c, decision D4); no MAX_NR_* pool sizes, because BTstack
 * would then take static pools in .bss instead of the heap
 * (btstack_memory.c). The link limits of the plan (one classic and one LE
 * link) are kept by bt/bt_host.c's connection filter.
 */
#ifndef BTSTACK_CONFIG_H
#define BTSTACK_CONFIG_H

/* features; the same in the CTRL=own HOST=1 build (BTstack on our own
 * controller, README "BTstack on our controller"; LE only in plan 20 M4.2,
 * classic too since M5.2) */
#define ENABLE_CLASSIC
#define ENABLE_BLE
#define ENABLE_LE_PERIPHERAL

/* errors only, to the log ring (bt_port.c hci_dump); one line costs about
 * 9 ms at 115200 baud */
#define ENABLE_LOG_ERROR

/* platform: embedded run loop with a millisecond clock (hal_time_ms =
 * uptime_ms), malloc and free on the BTstack heap */
#define HAVE_EMBEDDED_TIME_MS
#define HAVE_MALLOC

/* HCI: BBLib2 takes ACL packets of up to 0x180 payload bytes (init block
 * +0x3C, Read_Buffer_Size 384 x 8; BTstack splits what it sends to that);
 * synchronous transport (send_packet copies or uses the packet before it
 * returns), no room needed in front of outgoing packets.
 * The payload size here sets what we receive: L2CAP offers MTU = this - 4
 * (l2cap.c l2cap_max_mtu). 676 gives 672 as the stock firmware offers on
 * every channel (phone snoop 2026-11-12): the Pixel 8a's A2DP offload
 * encoder always puts 5 SBC frames of bitpool 53 in a media packet (608
 * bytes) and cuts it at the peer's MTU, so with 380 two frames of five
 * were lost (stage 4 step 4.3, 2026-11-13) */
#define HCI_ACL_PAYLOAD_SIZE        676
#define HCI_OUTGOING_PRE_BUFFER_SIZE 0
/* HCI Reset takes about 325 ms on this controller (one bblib_process
 * pass of 321 ms, 06-stage1-plan.md section 9); BTstack's default 200 ms
 * would send it again */
#define HCI_RESET_RESEND_TIMEOUT_MS 2000

/* key storage in the TLV of the key region (decision D7) */
#define NVM_NUM_LINK_KEYS          4
#define NVM_NUM_DEVICE_DB_ENTRIES  4

#endif
