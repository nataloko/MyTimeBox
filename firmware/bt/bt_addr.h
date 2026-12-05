/*
 * bt_addr.h: the development addresses of Bluetooth stage 1 (decision D1,
 * analysis/bt/06-stage1-plan.md section 6): a new BD_ADDR, not the stock
 * one the phone holds a pairing for, and an LE static random address (top
 * two bits 11). Both least significant byte first, as in the init block
 * (+0x32) and on HCI. Stage 2 moves them to the settings store.
 *
 *   BD_ADDR   02:00:00:0a:f3:77 (LAP 0x0AF377, outside 0x9E8B00..0x9E8B3F)
 *   LE static c2:00:00:0c:c9:9c
 */
#ifndef BT_ADDR_H
#define BT_ADDR_H

#define BT_BD_ADDR_LSB_FIRST 0x77, 0xF3, 0x0A, 0x00, 0x00, 0x02
#define BT_LE_ADDR_LSB_FIRST 0x9C, 0xC9, 0x0C, 0x00, 0x00, 0xC2

#endif
