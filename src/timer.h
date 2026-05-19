#ifndef TIMER_H
#define TIMER_H

#include <stdint.h>

// Timers are caller-allocated and live on the parking task's coroutine
// stack, so arming one costs no malloc.
typedef struct timer {
    uint64_t deadline;
    void (*fire)(void *arg);
    void *arg;
    int pos;        // index in the heap, -1 when not armed
} timer;

uint64_t timer_now_ms(void);

void timer_add(timer *t, uint64_t delay_ms, void (*fire)(void*), void *arg);
void timer_cancel(timer *t);

// Fires everything due at or before now. Returns how many fired.
int timer_run_due(uint64_t now_ms);

// ms until the next deadline, -1 if nothing is armed. Feeds epoll_wait.
int timer_next_timeout_ms(uint64_t now_ms);

int timer_pending(void);
void timer_clear(void);

#endif
