#include "channel.h"
#include "sched.h"

#include <assert.h>
#include <stdlib.h>
#include <string.h>

// Channels are protected by the runtime lock (sched_lock), the same one the
// scheduler uses. Sharing it means a task can queue itself as a waiter and
// park without another thread getting in between, and there is no second
// lock to order against.
typedef struct waiter {
    task *t;
    void *value;        // what a sender is handing over
    void **recv_out;    // where a receiver wants it
    int matched;
    struct waiter *next;
} waiter;

struct channel {
    void **buf;
    size_t cap, count, head, tail;
    waiter *send_head, *send_tail;
    waiter *recv_head, *recv_tail;
    int closed;
};

channel *channel_new(size_t capacity) {
    channel *ch = calloc(1, sizeof(channel));
    if (!ch) return NULL;
    ch->cap = capacity;
    if (capacity > 0) {
        ch->buf = malloc(sizeof(void*) * capacity);
        if (!ch->buf) { free(ch); return NULL; }
    }
    return ch;
}

void channel_free(channel *ch) {
    if (!ch) return;
    assert(ch->send_head == NULL && ch->recv_head == NULL);
    free(ch->buf);
    free(ch);
}

static void push_waiter(waiter **head, waiter **tail, waiter *w) {
    w->next = NULL;
    if (*tail) (*tail)->next = w;
    else       *head = w;
    *tail = w;
}

static waiter *pop_waiter(waiter **head, waiter **tail) {
    waiter *w = *head;
    if (!w) return NULL;
    *head = w->next;
    if (!*head) *tail = NULL;
    w->next = NULL;
    return w;
}

int channel_is_closed(const channel *ch) {
    sched_lock();
    int c = ch->closed;
    sched_unlock();
    return c;
}

int channel_send(channel *ch, void *value) {
    sched_lock();
    if (ch->closed) { sched_unlock(); return -1; }

    // a receiver is already waiting: hand it over directly
    waiter *r = pop_waiter(&ch->recv_head, &ch->recv_tail);
    if (r) {
        *(r->recv_out) = value;
        r->matched = 1;
        sched_wake_locked(r->t);
        sched_unlock();
        return 0;
    }

    if (ch->count < ch->cap) {
        ch->buf[ch->tail] = value;
        ch->tail = (ch->tail + 1) % ch->cap;
        ch->count++;
        sched_unlock();
        return 0;
    }

    // full (or unbuffered with nobody waiting): queue up and block
    waiter w = { .t = sched_current(), .value = value };
    push_waiter(&ch->send_head, &ch->send_tail, &w);
    sched_park_locked();

    // The waker set matched before making us runnable, so reading it here
    // without the lock is fine.
    return w.matched ? 0 : -1;
}

int channel_try_send(channel *ch, void *value) {
    sched_lock();
    if (ch->closed) { sched_unlock(); return -1; }

    waiter *r = pop_waiter(&ch->recv_head, &ch->recv_tail);
    if (r) {
        *(r->recv_out) = value;
        r->matched = 1;
        sched_wake_locked(r->t);
        sched_unlock();
        return 0;
    }
    if (ch->count < ch->cap) {
        ch->buf[ch->tail] = value;
        ch->tail = (ch->tail + 1) % ch->cap;
        ch->count++;
        sched_unlock();
        return 0;
    }
    sched_unlock();
    return 1;   // would block
}

int channel_recv(channel *ch, void **out) {
    sched_lock();

    if (ch->count > 0) {
        *out = ch->buf[ch->head];
        ch->head = (ch->head + 1) % ch->cap;
        ch->count--;

        // a slot just opened up, so let a blocked sender fill it
        waiter *s = pop_waiter(&ch->send_head, &ch->send_tail);
        if (s) {
            ch->buf[ch->tail] = s->value;
            ch->tail = (ch->tail + 1) % ch->cap;
            ch->count++;
            s->matched = 1;
            sched_wake_locked(s->t);
        }
        sched_unlock();
        return 0;
    }

    // unbuffered: take straight from a blocked sender
    waiter *s = pop_waiter(&ch->send_head, &ch->send_tail);
    if (s) {
        *out = s->value;
        s->matched = 1;
        sched_wake_locked(s->t);
        sched_unlock();
        return 0;
    }

    if (ch->closed) { sched_unlock(); return -1; }

    waiter w = { .t = sched_current(), .recv_out = out };
    push_waiter(&ch->recv_head, &ch->recv_tail, &w);
    sched_park_locked();
    return w.matched ? 0 : -1;
}

void channel_close(channel *ch) {
    sched_lock();
    if (ch->closed) { sched_unlock(); return; }
    ch->closed = 1;

    // everyone still blocked wakes up with matched == 0, which is how a
    // blocked send or recv reports -1
    waiter *w;
    while ((w = pop_waiter(&ch->send_head, &ch->send_tail))) sched_wake_locked(w->t);
    while ((w = pop_waiter(&ch->recv_head, &ch->recv_tail))) sched_wake_locked(w->t);
    sched_unlock();
}
