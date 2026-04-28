#include "sched.h"

#include <stdio.h>
#include <stdlib.h>
#include <assert.h>
#include <errno.h>
#include <string.h>
#include <unistd.h>
#include <sys/epoll.h>

static coro_ctx sched_ctx;
static task *ready_head = NULL;
static task *ready_tail = NULL;
static task *cur = NULL;
static int alive = 0;
static int parked = 0;
static int epfd = -1;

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
        if (epfd < 0) {
            perror("epoll_create1");
            return -1;
        }
    }

    struct epoll_event ev;
    memset(&ev, 0, sizeof(ev));
    ev.events = EPOLLONESHOT | EPOLLET;
    if (events & SCHED_POLL_READ)  ev.events |= EPOLLIN;
    if (events & SCHED_POLL_WRITE) ev.events |= EPOLLOUT;
    ev.data.ptr = t;

    // try MOD first (rearms an already-registered fd), fall back to ADD
    int rc = epoll_ctl(epfd, EPOLL_CTL_MOD, fd, &ev);
    if (rc < 0 && errno == ENOENT) {
        rc = epoll_ctl(epfd, EPOLL_CTL_ADD, fd, &ev);
    }
    if (rc < 0) {
        perror("epoll_ctl");
        return -1;
    }

    t->state = TASK_PARKED;
    t->next = NULL;
    cur = NULL;
    parked++;

    coro_switch(&t->co->ctx, &sched_ctx);
    return 0;
}

void sched_park_general(void) {
    task *t = cur;
    if (!t) return;
    t->state = TASK_PARKED;
    t->next = NULL;
    cur = NULL;
    parked++;
    coro_switch(&t->co->ctx, &sched_ctx);
}

void sched_wake_task(task *t) {
    assert(t != NULL);
    assert(t->state == TASK_PARKED);
    parked--;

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
            // ready queue empty - if anyone is parked, block in epoll
            if (parked > 0) {
                struct epoll_event events[64];
                int n = epoll_wait(epfd, events, 64, -1);
                if (n < 0) {
                    perror("epoll_wait");
                    exit(1);
                }
                for (int i = 0; i < n; i++) {
                    task *pt = (task*)events[i].data.ptr;
                    parked--;
                    pt->next = NULL;
                    pt->state = TASK_READY;
                    if (ready_tail == NULL) {
                        ready_head = pt;
                        ready_tail = pt;
                    } else {
                        ready_tail->next = pt;
                        ready_tail = pt;
                    }
                }
                continue;
            }
            fprintf(stderr, "deadlock! %d alive, none ready or parked\n", alive);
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
}
