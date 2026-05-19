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
    struct task *next;
    int id;
} task;

task *sched_spawn(void (*entry)(void*), void *arg);
void sched_yield(void);
void sched_run(void);
task *sched_current(void);

#define SCHED_POLL_READ  1
#define SCHED_POLL_WRITE 2

int sched_park_fd(int fd, int events);
void sched_unregister_fd(int fd);

// Same as sched_park_fd but gives up after timeout_ms. 1 if the fd became
// ready, 0 on timeout, -1 on error.
int sched_park_fd_timeout(int fd, int events, int timeout_ms);

void sched_sleep_ms(uint64_t ms);
void sched_park_general(void);
void sched_wake_task(task *t);

#endif
