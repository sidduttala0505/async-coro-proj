#define _GNU_SOURCE
#include "sched.h"
#include "timer.h"

#include <assert.h>
#include <errno.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>
#include <sys/epoll.h>

// One lock for the whole runtime: the ready queue, the epoll bookkeeping,
// the timers, and (via sched_lock) the channels. That is coarse, but every
// critical section here is a few pointer updates, and one lock means there
// is no lock ordering to get wrong.
static pthread_mutex_t g_lock = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t  g_work = PTHREAD_COND_INITIALIZER;

static task *ready_head, *ready_tail;
static int alive;          // tasks not yet finished
static int parked_fd;      // tasks waiting on epoll
static int epfd = -1;
static int polling;        // a worker is inside epoll_wait right now
static int nworkers = 1;

// Each worker has its own scheduler context to switch back to.
typedef struct {
    coro_ctx ctx;
    task *cur;
} worker;

static worker *workers;
static __thread worker *self;

void sched_lock(void)   { pthread_mutex_lock(&g_lock); }
void sched_unlock(void) { pthread_mutex_unlock(&g_lock); }

// ---------------------------------------------------------------- fd table

// epoll stores one events/data pair per fd, so a reader and a writer on the
// same socket cannot each keep their own registration. Track the two
// directions here and register the union.
typedef struct { task *reader, *writer; int in_set; } fd_reg;
static fd_reg *regs;
static int regs_cap;

static int regs_ensure(int fd) {
    if (fd < 0) return -1;
    if (fd < regs_cap) return 0;
    int cap = regs_cap ? regs_cap : 64;
    while (cap <= fd) cap *= 2;
    fd_reg *n = realloc(regs, (size_t)cap * sizeof(fd_reg));
    if (!n) return -1;
    memset(n + regs_cap, 0, (size_t)(cap - regs_cap) * sizeof(fd_reg));
    regs = n;
    regs_cap = cap;
    return 0;
}

// ONESHOT means every wakeup disarms the fd, so re-arm whenever somebody is
// still waiting on it.
static int fd_arm(int fd) {
    fd_reg *r = &regs[fd];
    struct epoll_event ev;
    memset(&ev, 0, sizeof(ev));
    ev.events = EPOLLONESHOT;
    if (r->reader) ev.events |= EPOLLIN;
    if (r->writer) ev.events |= EPOLLOUT;
    ev.data.fd = fd;

    int rc = epoll_ctl(epfd, EPOLL_CTL_MOD, fd, &ev);
    if (rc < 0 && errno == ENOENT) rc = epoll_ctl(epfd, EPOLL_CTL_ADD, fd, &ev);
    if (rc < 0) { perror("epoll_ctl"); return -1; }
    r->in_set = 1;
    return 0;
}

// ------------------------------------------------------------- ready queue

static void ready_push(task *t) {
    t->next = NULL;
    t->state = TASK_READY;
    if (ready_tail) ready_tail->next = t;
    else            ready_head = t;
    ready_tail = t;
    pthread_cond_signal(&g_work);
}

static task *ready_pop(void) {
    task *t = ready_head;
    if (!t) return NULL;
    ready_head = t->next;
    if (!ready_head) ready_tail = NULL;
    t->next = NULL;
    return t;
}

// A task that has called park but has not finished switching off its stack
// yet is not safe to hand to another worker. Both sides of that check run
// under g_lock, so leaving a note here and picking it up in the worker loop
// is race-free.
void sched_wake_locked(task *t) {
    if (t->state != TASK_PARKED) return;   // already awake
    if (t->parked) {
        t->parked = 0;
        ready_push(t);
    } else {
        t->wake_pending = 1;
    }
}

// ------------------------------------------------------------------ tasks

static void task_finished(coro *co) {
    task *t = self->cur;
    assert(t && t->co == co);
    t->state = TASK_DONE;
    self->cur = NULL;
    coro_switch(&t->co->ctx, &self->ctx);
}

task *sched_spawn(void (*entry)(void*), void *arg) {
    task *t = calloc(1, sizeof(task));
    if (!t) return NULL;
    t->co = coro_new(entry, arg);
    if (!t->co) { free(t); return NULL; }
    t->co->on_done = task_finished;

    sched_lock();
    ready_push(t);
    alive++;
    sched_unlock();
    return t;
}

task *sched_current(void) { return self ? self->cur : NULL; }
int sched_worker_count(void) { return nworkers; }

// Switching away is not the same as being ready to run again: the task's
// registers are not saved until coro_switch finishes. So mark it and let the
// worker put it back on the queue afterwards, otherwise another worker can
// pull it off and resume a half-saved stack.
void sched_task_yield(void) {
    task *t = self->cur;
    if (!t) return;
    t->requeue = 1;
    self->cur = NULL;
    coro_switch(&t->co->ctx, &self->ctx);
}

// Called holding g_lock; releases it before switching away. The lock is
// never held across a context switch -- the worker would just deadlock
// trying to take it again on the other side.
void sched_park_locked(void) {
    task *t = self->cur;
    if (!t) { sched_unlock(); return; }
    t->state = TASK_PARKED;
    t->parked = 0;
    self->cur = NULL;
    sched_unlock();
    coro_switch(&t->co->ctx, &self->ctx);
}

int sched_park_fd(int fd, int events) {
    task *t = self->cur;
    if (!t) return -1;

    sched_lock();
    if (regs_ensure(fd) < 0) { sched_unlock(); return -1; }
    fd_reg *r = &regs[fd];
    if (((events & SCHED_POLL_READ)  && r->reader && r->reader != t) ||
        ((events & SCHED_POLL_WRITE) && r->writer && r->writer != t)) {
        fprintf(stderr, "sched: two tasks waiting the same way on fd %d\n", fd);
        sched_unlock();
        errno = EBUSY;
        return -1;
    }
    if (events & SCHED_POLL_READ)  r->reader = t;
    if (events & SCHED_POLL_WRITE) r->writer = t;

    if (fd_arm(fd) < 0) {
        if (events & SCHED_POLL_READ)  r->reader = NULL;
        if (events & SCHED_POLL_WRITE) r->writer = NULL;
        sched_unlock();
        return -1;
    }
    parked_fd++;
    sched_park_locked();   // releases the lock
    return 0;
}

// Drop a task's pending interest so a timed-out task is not also woken by I/O.
static void fd_drop_task(task *t) {
    for (int fd = 0; fd < regs_cap; fd++) {
        fd_reg *r = &regs[fd];
        if (r->reader != t && r->writer != t) continue;
        if (r->reader == t) r->reader = NULL;
        if (r->writer == t) r->writer = NULL;
        parked_fd--;
        if (!r->reader && !r->writer && r->in_set) {
            struct epoll_event ev;
            memset(&ev, 0, sizeof(ev));
            ev.events = EPOLLONESHOT;
            ev.data.fd = fd;
            epoll_ctl(epfd, EPOLL_CTL_MOD, fd, &ev);
        }
    }
}

void sched_unregister_fd(int fd) {
    sched_lock();
    if (fd >= 0 && fd < regs_cap) {
        fd_reg *r = &regs[fd];
        if (r->in_set && epfd >= 0) epoll_ctl(epfd, EPOLL_CTL_DEL, fd, NULL);
        r->in_set = 0;
        r->reader = NULL;
        r->writer = NULL;
    }
    sched_unlock();
}

// --------------------------------------------------------------- timeouts

static void on_timeout(void *arg) {
    task *t = arg;
    if (t->state != TASK_PARKED) return;
    t->timed_out = 1;
    fd_drop_task(t);
    sched_wake_locked(t);
}

int sched_park_fd_timeout(int fd, int events, int timeout_ms) {
    task *t = self->cur;
    if (!t) return -1;
    if (timeout_ms < 0) return sched_park_fd(fd, events) < 0 ? -1 : 1;

    t->timed_out = 0;
    timer tm;
    memset(&tm, 0, sizeof(tm));

    sched_lock();
    timer_add(&tm, (uint64_t)timeout_ms, on_timeout, t);
    sched_unlock();

    int rc = sched_park_fd(fd, events);

    // Woken by I/O: cancel the timer so it cannot fire at a task that has
    // already moved on.
    sched_lock();
    timer_cancel(&tm);
    sched_unlock();

    if (rc < 0) return -1;
    return t->timed_out ? 0 : 1;
}

static void on_sleep_done(void *arg) {
    sched_wake_locked((task*)arg);
}

void sched_sleep_ms(uint64_t ms) {
    task *t = self->cur;
    if (!t) return;
    timer tm;
    memset(&tm, 0, sizeof(tm));

    sched_lock();
    timer_add(&tm, ms, on_sleep_done, t);
    sched_park_locked();   // releases the lock

    sched_lock();
    timer_cancel(&tm);
    sched_unlock();
}

// ------------------------------------------------------------- run loop

// Called holding g_lock. Returns with it held.
static void poll_io(void) {
    uint64_t now = timer_now_ms();
    int wait_ms = timer_next_timeout_ms(now);
    if (parked_fd == 0 && wait_ms < 0) return;
    if (nworkers > 1 && (wait_ms < 0 || wait_ms > 20)) wait_ms = 20;

    struct epoll_event evs[64];
    polling = 1;
    sched_unlock();
    int n = epoll_wait(epfd, evs, 64, wait_ms);
    sched_lock();
    polling = 0;

    if (n < 0 && errno != EINTR) { perror("epoll_wait"); exit(1); }

    for (int i = 0; i < n; i++) {
        int fd = evs[i].data.fd;
        uint32_t re = evs[i].events;
        if (fd < 0 || fd >= regs_cap) continue;
        fd_reg *r = &regs[fd];

        // ERR and HUP arrive whether we asked for them or not. Wake both
        // sides and let the retried read or write report the real error.
        int err = (re & (EPOLLERR | EPOLLHUP)) != 0;
        task *rd = NULL, *wr = NULL;
        if (r->reader && ((re & EPOLLIN)  || err)) { rd = r->reader; r->reader = NULL; }
        if (r->writer && ((re & EPOLLOUT) || err)) { wr = r->writer; r->writer = NULL; }
        if (rd) { parked_fd--; sched_wake_locked(rd); }
        if (wr) { parked_fd--; sched_wake_locked(wr); }
        if (r->reader || r->writer) fd_arm(fd);
    }
    timer_run_due(timer_now_ms());
}

static void worker_loop(void) {
    sched_lock();
    while (alive > 0) {
        task *t = ready_pop();

        if (!t) {
            timer_run_due(timer_now_ms());
            if (ready_head) continue;

            if (!polling && (parked_fd > 0 || timer_pending())) {
                poll_io();
                continue;
            }
            if (parked_fd == 0 && !timer_pending() && !polling && nworkers == 1) {
                fprintf(stderr, "deadlock: %d task(s) alive, none runnable, "
                                "no I/O or timers outstanding\n", alive);
                exit(1);
            }
            // Someone else is polling, or another worker still has work in
            // flight that will wake us. Wait to be signalled.
            struct timespec ts;
            clock_gettime(CLOCK_REALTIME, &ts);
            ts.tv_nsec += 5 * 1000000L;
            if (ts.tv_nsec >= 1000000000L) { ts.tv_sec++; ts.tv_nsec -= 1000000000L; }
            pthread_cond_timedwait(&g_work, &g_lock, &ts);
            continue;
        }

        t->state = TASK_RUNNING;
        self->cur = t;
        sched_unlock();
        coro_switch(&self->ctx, &t->co->ctx);
        sched_lock();

        // The switch is done, so the task's context is saved and it is now
        // safe to hand it to another worker.
        if (t->state == TASK_DONE) {
            coro_free(t->co);
            free(t);
            if (--alive == 0) pthread_cond_broadcast(&g_work);
        } else if (t->requeue) {
            t->requeue = 0;
            ready_push(t);
        } else if (t->wake_pending) {
            // somebody tried to wake it while it was mid-switch
            t->wake_pending = 0;
            ready_push(t);
        } else {
            t->parked = 1;
        }
    }
    pthread_cond_broadcast(&g_work);
    sched_unlock();
}

static void *worker_main(void *arg) {
    self = arg;
    worker_loop();
    return NULL;
}

void sched_run(void) {
    if (epfd < 0) {
        epfd = epoll_create1(EPOLL_CLOEXEC);
        if (epfd < 0) { perror("epoll_create1"); exit(1); }
    }

    const char *w = getenv("CORO_WORKERS");
    nworkers = (w && *w) ? atoi(w) : 1;
    if (nworkers < 1) nworkers = 1;

    workers = calloc((size_t)nworkers, sizeof(worker));
    pthread_t *th = calloc((size_t)nworkers, sizeof(pthread_t));

    for (int i = 1; i < nworkers; i++) pthread_create(&th[i], NULL, worker_main, &workers[i]);
    self = &workers[0];
    worker_loop();
    for (int i = 1; i < nworkers; i++) pthread_join(th[i], NULL);

    free(th);
    free(workers);
    workers = NULL;
    self = NULL;

    close(epfd);
    epfd = -1;
    free(regs);
    regs = NULL;
    regs_cap = 0;
    timer_clear();
}
