/*
 * swtimer.c: one shot and periodic software timers (pure code, host
 * tested).
 *
 * Deadlines are absolute uptimes in microseconds, so the tick rate only
 * sets how soon after its deadline a timer is noticed, not how long it
 * waits. The tick ISR compares the uptime with next_due and posts one
 * EV_TIMERS event (time.c); the main loop then calls swt_run, so callbacks
 * always run in main context. A periodic timer keeps its phase
 * (due += period); if it fell a whole period behind (main loop blocked) it
 * restarts one period from now instead of firing a burst, and
 * resynced counts that.
 *
 * next_due is a 64 bit value read by the tick ISR, so every update of the
 * table runs inside crit_enter/crit_exit; callbacks run outside, and may
 * start or stop timers, their own included.
 */
#include "platform.h"

#define NEVER 0xFFFFFFFFFFFFFFFFULL

/* caller holds the critical section */
static void update_next(struct swt_set *s)
{
	uint64_t next = NEVER;
	int i;

	for (i = 0; i < SWT_MAX; i++)
		if (s->t[i].active && s->t[i].due < next)
			next = s->t[i].due;
	s->next_due = next;
}

void swt_init(struct swt_set *s)
{
	uint32_t c = crit_enter();
	int i;

	for (i = 0; i < SWT_MAX; i++)
		s->t[i].active = 0;
	s->next_due = NEVER;
	s->fired = s->resynced = 0;
	crit_exit(c);
}

int swt_start(struct swt_set *s, uint64_t now, uint32_t delay_us,
	      uint32_t period_us, swt_cb cb, void *arg)
{
	uint32_t c = crit_enter();
	int i;

	for (i = 0; i < SWT_MAX; i++) {
		struct swt *t = &s->t[i];

		if (t->active)
			continue;
		t->due = now + delay_us;
		t->period = period_us;
		t->cb = cb;
		t->arg = arg;
		t->active = 1;
		update_next(s);
		crit_exit(c);
		return i;
	}
	crit_exit(c);
	return -1;
}

void swt_stop(struct swt_set *s, int id)
{
	uint32_t c;

	if (id < 0 || id >= SWT_MAX)
		return;
	c = crit_enter();
	s->t[id].active = 0;
	update_next(s);
	crit_exit(c);
}

uint32_t swt_run(struct swt_set *s, uint64_t now)
{
	uint32_t ran = 0, c;
	swt_cb cb;
	void *arg;
	int i;

	for (i = 0; i < SWT_MAX; i++) {
		struct swt *t = &s->t[i];

		c = crit_enter();
		if (!t->active || t->due > now) {
			crit_exit(c);
			continue;
		}
		cb = t->cb;
		arg = t->arg;
		if (t->period) {
			t->due += t->period;
			if (t->due <= now) {
				t->due = now + t->period;
				s->resynced++;
			}
		} else {
			t->active = 0;
		}
		update_next(s);
		s->fired++;
		crit_exit(c);
		ran++;
		cb(i, arg);
	}
	return ran;
}

uint64_t swt_next_due(const struct swt_set *s)
{
	uint32_t c = crit_enter();
	uint64_t next = s->next_due;

	crit_exit(c);
	return next;
}
