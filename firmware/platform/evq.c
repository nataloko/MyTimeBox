/*
 * evq.c: event ring of EVQ_SIZE entries (pure code, host tested).
 *
 * One producer side open to ISRs and main context, one consumer (the main
 * loop). Every access to head and tail runs inside crit_enter/crit_exit,
 * so a post from an ISR cannot interleave with a post or get in main
 * context. A full ring drops the new event and counts it.
 */
#include "platform.h"

void evq_init(struct evq *q)
{
	q->head = q->tail = 0;
	q->posted = q->dropped = q->max_depth = 0;
}

int evq_post(struct evq *q, uint16_t type, uint16_t aux, uint32_t arg)
{
	uint32_t s = crit_enter();
	uint32_t depth = q->head - q->tail;
	struct event *e;

	if (depth >= EVQ_SIZE) {
		q->dropped++;
		crit_exit(s);
		return -1;
	}
	e = &q->buf[q->head & (EVQ_SIZE - 1)];
	e->type = type;
	e->aux = aux;
	e->arg = arg;
	q->head++;
	q->posted++;
	if (depth + 1 > q->max_depth)
		q->max_depth = depth + 1;
	crit_exit(s);
	return 0;
}

int evq_get(struct evq *q, struct event *e)
{
	uint32_t s = crit_enter();

	if (q->head == q->tail) {
		crit_exit(s);
		return 0;
	}
	*e = q->buf[q->tail & (EVQ_SIZE - 1)];
	q->tail++;
	crit_exit(s);
	return 1;
}

uint32_t evq_depth(struct evq *q)
{
	uint32_t s = crit_enter();
	uint32_t d = q->head - q->tail;

	crit_exit(s);
	return d;
}
