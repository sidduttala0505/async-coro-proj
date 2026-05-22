#ifndef SCHED_H
#define SCHED_H

#include "coro.h"
#include <stdint.h>

#define TASK_READY   0
#define TASK_RUNNING 1
#define TASK_PARKED  2
#define TASK_DONE    3

typedef struct task {
    coro *co;
    int state;
    int timed_out;
    int requeue;
    int parked;         // switch finished, safe for another worker to take
    int wake_pending;   // woken while it was still switching away
    struct task *next;
} task;

task *sched_spawn(void (*entry)(void*), void *arg);
void  sched_run(void);          // runs until every task is done
void  sched_task_yield(void);   // not sched_yield, that name is taken by POSIX
task *sched_current(void);

// Worker threads, from CORO_WORKERS (default 1).
int sched_worker_count(void);

#define SCHED_POLL_READ  1
#define SCHED_POLL_WRITE 2

int  sched_park_fd(int fd, int events);
int  sched_park_fd_timeout(int fd, int events, int timeout_ms);
void sched_unregister_fd(int fd);
void sched_sleep_ms(uint64_t ms);

// The runtime lock also protects channels, so channel code can build a
// waiter and park without another thread slipping in between.
void sched_lock(void);
void sched_unlock(void);

// Call with the lock held. Releases it, then switches away. The task does
// not hold the lock when it wakes up again.
void sched_park_locked(void);

// Call with the lock held.
void sched_wake_locked(task *t);

#endif
