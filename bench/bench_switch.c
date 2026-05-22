// Context switch cost and memory per coroutine.
#define _GNU_SOURCE
#include "coro.h"
#include "sched.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

static double now_ns(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (double)ts.tv_sec * 1e9 + (double)ts.tv_nsec;
}

static long read_kb(const char *field) {
    FILE *f = fopen("/proc/self/status", "r");
    if (!f) return -1;
    char line[256];
    long val = -1;
    while (fgets(line, sizeof(line), f)) {
        if (strncmp(line, field, strlen(field)) == 0) {
            val = strtol(line + strlen(field) + 1, NULL, 10);
            break;
        }
    }
    fclose(f);
    return val;
}

static coro_ctx main_ctx;
static coro *pong_co;
static long iters;

static void pong(void *arg) {
    (void)arg;
    for (;;) coro_switch(&pong_co->ctx, &main_ctx);
}

static void bench_switch(void) {
    pong_co = coro_new(pong, NULL);
    for (long i = 0; i < 10000; i++) coro_switch(&main_ctx, &pong_co->ctx);  // warm up

    double t0 = now_ns();
    for (long i = 0; i < iters; i++) coro_switch(&main_ctx, &pong_co->ctx);
    double t1 = now_ns();

    // each iteration crosses the switch twice: into pong and back
    double per = (t1 - t0) / (double)(iters * 2);
    printf("  coro_switch:      %6.1f ns   (%.1f M switches/sec)\n", per, 1000.0 / per);
    coro_free(pong_co);
}

static long yield_iters;

static void yielder(void *arg) {
    (void)arg;
    for (long i = 0; i < yield_iters; i++) sched_task_yield();
}

static void bench_yield(void) {
    yield_iters = iters / 10;
    for (int i = 0; i < 2; i++) sched_spawn(yielder, NULL);

    double t0 = now_ns();
    sched_run();
    double t1 = now_ns();

    double per = (t1 - t0) / (double)(yield_iters * 2);
    printf("  sched_task_yield: %6.1f ns   (round trip through the scheduler)\n", per);
}

static void noop(void *arg) { (void)arg; }

static void bench_memory(int n) {
    long rss0 = read_kb("VmRSS"), vsz0 = read_kb("VmSize");

    coro **cs = malloc(sizeof(coro*) * (size_t)n);
    for (int i = 0; i < n; i++) cs[i] = coro_new(noop, NULL);

    long rss1 = read_kb("VmRSS"), vsz1 = read_kb("VmSize");
    printf("  %d coroutines:  %.2f kB resident, %.2f kB virtual each\n",
           n, (double)(rss1 - rss0) / n, (double)(vsz1 - vsz0) / n);

    for (int i = 0; i < n; i++) coro_free(cs[i]);
    free(cs);
}

int main(int argc, char **argv) {
    iters = (argc > 1) ? atol(argv[1]) : 3000000;

    printf("switch cost:\n");
    bench_switch();
    bench_yield();
    printf("\nmemory:\n");
    bench_memory(10000);
    return 0;
}
