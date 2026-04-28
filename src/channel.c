#include "channel.h"
#include "sched.h"

#include <stdlib.h>
#include <string.h>
#include <assert.h>

typedef struct waiter {
    task *t;
    void *send_value;
    void **recv_out;
    int closed;
    int matched;
    struct waiter *next;
} waiter;

struct channel {
    void **buf;
    size_t cap;
    size_t count;
    size_t head;
    size_t tail;

    waiter *send_head;
    waiter *send_tail;
    waiter *recv_head;
    waiter *recv_tail;

    int closed;
};

channel *channel_new(size_t capacity) {
    channel *ch = malloc(sizeof(channel));
    if (!ch) return NULL;
    memset(ch, 0, sizeof(channel));
    ch->cap = capacity;
    if (capacity > 0) {
        ch->buf = malloc(sizeof(void*) * capacity);
        if (!ch->buf) {
            free(ch);
            return NULL;
        }
    }
    return ch;
}

void channel_free(channel *ch) {
    if (!ch) return;
    // shouldn't be freed while anyone is parked on it
    assert(ch->send_head == NULL);
    assert(ch->recv_head == NULL);
    if (ch->buf) free(ch->buf);
    free(ch);
}

int channel_is_closed(const channel *ch) {
    return ch->closed;
}

int channel_send(channel *ch, void *value) {
    if (ch->closed) return -1;

    // fast path 1: hand off directly to a parked receiver
    if (ch->recv_head != NULL) {
        waiter *r = ch->recv_head;
        ch->recv_head = r->next;
        if (ch->recv_head == NULL) ch->recv_tail = NULL;
        r->next = NULL;

        *(r->recv_out) = value;
        r->matched = 1;
        sched_wake_task(r->t);
        return 0;
    }

    // fast path 2: buffer has room
    if (ch->count < ch->cap) {
        ch->buf[ch->tail] = value;
        ch->tail = (ch->tail + 1) % ch->cap;
        ch->count++;
        return 0;
    }

    // slow path: park as sender
    waiter w;
    w.t = sched_current();
    w.send_value = value;
    w.recv_out = NULL;
    w.closed = 0;
    w.matched = 0;
    w.next = NULL;

    if (ch->send_tail == NULL) {
        ch->send_head = &w;
        ch->send_tail = &w;
    } else {
        ch->send_tail->next = &w;
        ch->send_tail = &w;
    }

    sched_park_general();

    if (w.matched) return 0;
    return -1; // closed while we were parked
}

int channel_try_send(channel *ch, void *value) {
    if (ch->closed) return -1;

    if (ch->recv_head != NULL) {
        waiter *r = ch->recv_head;
        ch->recv_head = r->next;
        if (ch->recv_head == NULL) ch->recv_tail = NULL;
        r->next = NULL;

        *(r->recv_out) = value;
        r->matched = 1;
        sched_wake_task(r->t);
        return 0;
    }

    if (ch->count < ch->cap) {
        ch->buf[ch->tail] = value;
        ch->tail = (ch->tail + 1) % ch->cap;
        ch->count++;
        return 0;
    }

    return 1; // would block
}

int channel_recv(channel *ch, void **out) {
    // buffered value waiting
    if (ch->count > 0) {
        *out = ch->buf[ch->head];
        ch->head = (ch->head + 1) % ch->cap;
        ch->count--;

        // promote a parked sender into the freed slot
        if (ch->send_head != NULL) {
            waiter *s = ch->send_head;
            ch->send_head = s->next;
            if (ch->send_head == NULL) ch->send_tail = NULL;
            s->next = NULL;

            ch->buf[ch->tail] = s->send_value;
            ch->tail = (ch->tail + 1) % ch->cap;
            ch->count++;

            s->matched = 1;
            sched_wake_task(s->t);
        }
        return 0;
    }

    // unbuffered case: parked sender hands off directly
    if (ch->send_head != NULL) {
        waiter *s = ch->send_head;
        ch->send_head = s->next;
        if (ch->send_head == NULL) ch->send_tail = NULL;
        s->next = NULL;

        *out = s->send_value;
        s->matched = 1;
        sched_wake_task(s->t);
        return 0;
    }

    if (ch->closed) return -1;

    // park as receiver
    waiter w;
    w.t = sched_current();
    w.send_value = NULL;
    w.recv_out = out;
    w.closed = 0;
    w.matched = 0;
    w.next = NULL;

    if (ch->recv_tail == NULL) {
        ch->recv_head = &w;
        ch->recv_tail = &w;
    } else {
        ch->recv_tail->next = &w;
        ch->recv_tail = &w;
    }

    sched_park_general();

    if (w.matched) return 0;
    return -1;
}

void channel_close(channel *ch) {
    if (ch->closed) return;
    ch->closed = 1;

    // wake any parked senders, mark them as closed
    waiter *s = ch->send_head;
    while (s != NULL) {
        waiter *nx = s->next;
        s->closed = 1;
        s->next = NULL;
        sched_wake_task(s->t);
        s = nx;
    }
    ch->send_head = NULL;
    ch->send_tail = NULL;

    // same for receivers
    waiter *r = ch->recv_head;
    while (r != NULL) {
        waiter *nx = r->next;
        r->closed = 1;
        r->next = NULL;
        sched_wake_task(r->t);
        r = nx;
    }
    ch->recv_head = NULL;
    ch->recv_tail = NULL;
}
