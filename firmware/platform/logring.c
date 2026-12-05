/*
 * logring.c: the storage of the log ring (log.c). Its own file, linked
 * after the updater (build.sh): its .bss comes after the updater's, whose
 * RAM code refers to its variables by address, so the updater's RAM code
 * stays byte for byte as it was (check: firmware README "Updater").
 */
#include "platform.h"

char log_ring[LOG_RING];
uint32_t log_ring_head, log_ring_tail;	/* free running byte counts */
uint32_t log_ring_waits;		/* lines that had to wait for room */
