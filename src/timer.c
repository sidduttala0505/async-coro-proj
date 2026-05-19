#define _POSIX_C_SOURCE 200809L
#include "timer.h"

#include <stdlib.h>
#include <time.h>

// Binary min-heap ordered by deadline. Each timer remembers its own index so
// cancelling is O(log n) instead of a scan -- which matters, because every
// read with a timeout arms a timer that usually gets cancelled when the data
// shows up first.
static timer **heap;
static int heap_n, heap_cap;

uint64_t timer_now_ms(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (uint64_t)ts.tv_sec * 1000 + (uint64_t)ts.tv_nsec / 1000000;
}

static void place(timer *t, int i) {
    heap[i] = t;
    t->pos = i;
}

static void sift_up(int i) {
    timer *t = heap[i];
    while (i > 0) {
        int parent = (i - 1) / 2;
        if (heap[parent]->deadline <= t->deadline) break;
        place(heap[parent], i);
        i = parent;
    }
    place(t, i);
}

static void sift_down(int i) {
    timer *t = heap[i];
    for (;;) {
        int l = 2 * i + 1, r = l + 1, small = i;
        uint64_t best = t->deadline;
        if (l < heap_n && heap[l]->deadline < best) { small = l; best = heap[l]->deadline; }
        if (r < heap_n && heap[r]->deadline < best) { small = r; }
        if (small == i) break;
        place(heap[small], i);
        i = small;
    }
    place(t, i);
}

void timer_add(timer *t, uint64_t delay_ms, void (*fire)(void*), void *arg) {
    if (heap_n == heap_cap) {
        heap_cap = heap_cap ? heap_cap * 2 : 32;
        heap = realloc(heap, (size_t)heap_cap * sizeof(timer*));
    }
    t->deadline = timer_now_ms() + delay_ms;
    t->fire = fire;
    t->arg = arg;
    place(t, heap_n++);
    sift_up(t->pos);
}

void timer_cancel(timer *t) {
    if (t->pos < 0 || t->pos >= heap_n || heap[t->pos] != t) return;
    int i = t->pos;
    t->pos = -1;
    heap_n--;
    if (i != heap_n) {
        place(heap[heap_n], i);
        sift_down(i);
        sift_up(i);
    }
}

int timer_run_due(uint64_t now_ms) {
    int fired = 0;
    while (heap_n > 0 && heap[0]->deadline <= now_ms) {
        timer *t = heap[0];
        timer_cancel(t);
        if (t->fire) t->fire(t->arg);
        fired++;
    }
    return fired;
}

int timer_next_timeout_ms(uint64_t now_ms) {
    if (heap_n == 0) return -1;
    uint64_t d = heap[0]->deadline;
    return (d <= now_ms) ? 0 : (int)(d - now_ms);
}

int timer_pending(void) { return heap_n; }

void timer_clear(void) {
    free(heap);
    heap = NULL;
    heap_n = heap_cap = 0;
}
