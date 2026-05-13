#include "sched.h"

#include <stdio.h>
#include <stdlib.h>
#include <assert.h>
#include <errno.h>
#include <string.h>
#include <unistd.h>
#include <stdint.h>
#include <sys/epoll.h>

static coro_ctx sched_ctx;
static task *ready_head = NULL;
static task *ready_tail = NULL;
static task *cur = NULL;
static int alive = 0;
static int parked_fd = 0;    // waiting on epoll
static int parked_gen = 0;   // waiting on a channel
static int epfd = -1;

// epoll only keeps one events/data pair per fd, so a reader and a writer on
// the same socket cannot each have their own registration. Keep the two
// directions here and register the union of what they want.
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

// ONESHOT disarms the fd on every wakeup, so re-arm if somebody is still
// waiting on it.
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

static void ready_push(task *t) {
    t->next = NULL;
    t->state = TASK_READY;
    if (ready_tail) ready_tail->next = t;
    else            ready_head = t;
    ready_tail = t;
}

static void task_finished(coro *co) {
    task *t = cur;
    assert(t != NULL);
    assert(t->co == co);
    t->state = TASK_DONE;
    cur = NULL;
    coro_switch(&t->co->ctx, &sched_ctx);
}

task *sched_spawn(void (*entry)(void*), void *arg) {
    task *t = malloc(sizeof(task));
    if (!t) return NULL;
    t->co = coro_new(entry, arg);
    if (!t->co) {
        free(t);
        return NULL;
    }
    t->co->on_done = task_finished;
    t->state = TASK_READY;
    t->id = 0;
    t->next = NULL;

    // append to ready queue (FIFO)
    if (ready_tail == NULL) {
        ready_head = t;
        ready_tail = t;
    } else {
        ready_tail->next = t;
        ready_tail = t;
    }

    alive++;
    return t;
}

task *sched_current(void) {
    return cur;
}

void sched_yield(void) {
    task *t = cur;
    if (!t) return;
    cur = NULL;

    t->next = NULL;
    t->state = TASK_READY;
    if (ready_tail == NULL) {
        ready_head = t;
        ready_tail = t;
    } else {
        ready_tail->next = t;
        ready_tail = t;
    }

    coro_switch(&t->co->ctx, &sched_ctx);
}

int sched_park_fd(int fd, int events) {
    task *t = cur;
    if (!t) return -1;
    if (epfd < 0) {
        epfd = epoll_create1(EPOLL_CLOEXEC);
        if (epfd < 0) { perror("epoll_create1"); return -1; }
    }
    if (regs_ensure(fd) < 0) return -1;

    fd_reg *r = &regs[fd];
    if (((events & SCHED_POLL_READ)  && r->reader && r->reader != t) ||
        ((events & SCHED_POLL_WRITE) && r->writer && r->writer != t)) {
        fprintf(stderr, "sched: two tasks waiting the same way on fd %d\n", fd);
        return -1;
    }
    if (events & SCHED_POLL_READ)  r->reader = t;
    if (events & SCHED_POLL_WRITE) r->writer = t;
    if (fd_arm(fd) < 0) {
        if (events & SCHED_POLL_READ)  r->reader = NULL;
        if (events & SCHED_POLL_WRITE) r->writer = NULL;
        return -1;
    }

    t->state = TASK_PARKED;
    t->next = NULL;
    cur = NULL;
    parked_fd++;

    coro_switch(&t->co->ctx, &sched_ctx);
    return 0;
}

// close(2) only drops an fd from the set once the last reference goes, so a
// dup'd fd would linger with stale waiters. async_close calls this first.
void sched_unregister_fd(int fd) {
    if (fd < 0 || fd >= regs_cap) return;
    fd_reg *r = &regs[fd];
    if (r->in_set && epfd >= 0) epoll_ctl(epfd, EPOLL_CTL_DEL, fd, NULL);
    r->in_set = 0;
    r->reader = NULL;
    r->writer = NULL;
}

void sched_park_general(void) {
    task *t = cur;
    if (!t) return;
    t->state = TASK_PARKED;
    t->next = NULL;
    cur = NULL;
    parked_gen++;
    coro_switch(&t->co->ctx, &sched_ctx);
}

void sched_wake_task(task *t) {
    assert(t != NULL);
    assert(t->state == TASK_PARKED);
    parked_gen--;

    t->next = NULL;
    t->state = TASK_READY;
    if (ready_tail == NULL) {
        ready_head = t;
        ready_tail = t;
    } else {
        ready_tail->next = t;
        ready_tail = t;
    }
}

void sched_run(void) {
    while (alive > 0) {
        task *t = ready_head;
        if (t == NULL) {
            // Only wait in epoll if something is actually registered
            // there. A task blocked on a channel never touches epfd, and
            // waiting on an empty set hangs instead of reporting the real
            // problem.
            if (parked_fd > 0) {
                struct epoll_event events[64];
                int n = epoll_wait(epfd, events, 64, -1);
                if (n < 0) {
                    if (errno == EINTR) continue;
                    perror("epoll_wait");
                    exit(1);
                }
                for (int i = 0; i < n; i++) {
                    int fd = events[i].data.fd;
                    uint32_t re = events[i].events;
                    if (fd < 0 || fd >= regs_cap) continue;
                    fd_reg *r = &regs[fd];

                    // ERR and HUP turn up whether we asked for them or not.
                    // Wake both sides and let the retried read or write
                    // report the real error.
                    int err = (re & (EPOLLERR | EPOLLHUP)) != 0;
                    task *rd = NULL, *wr = NULL;
                    if (r->reader && ((re & EPOLLIN)  || err)) { rd = r->reader; r->reader = NULL; }
                    if (r->writer && ((re & EPOLLOUT) || err)) { wr = r->writer; r->writer = NULL; }
                    if (rd) { parked_fd--; ready_push(rd); }
                    if (wr) { parked_fd--; ready_push(wr); }
                    if (r->reader || r->writer) fd_arm(fd);
                }
                continue;
            }
            fprintf(stderr, "deadlock: %d task(s) alive, %d blocked on "
                            "channels, no I/O outstanding\n", alive, parked_gen);
            exit(1);
        }

        // pop t off ready queue
        ready_head = t->next;
        if (ready_head == NULL) ready_tail = NULL;
        t->next = NULL;

        t->state = TASK_RUNNING;
        cur = t;
        coro_switch(&sched_ctx, &t->co->ctx);

        if (t->state == TASK_DONE) {
            coro_free(t->co);
            free(t);
            alive--;
        }
    }

    if (epfd >= 0) {
        close(epfd);
        epfd = -1;
    }
    free(regs);
    regs = NULL;
    regs_cap = 0;
}
