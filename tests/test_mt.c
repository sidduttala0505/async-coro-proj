// Multi-worker scheduler. Run with CORO_WORKERS=N.
#include "sched.h"
#include "channel.h"
#include "test_util.h"

#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>

#define NTASKS  256
#define NYIELDS 200

static atomic_int ran;
static atomic_long sum;

static void yielder(void *arg) {
    long id = (long)arg;
    long acc = 0;
    for (int i = 0; i < NYIELDS; i++) {
        acc += id;
        sched_task_yield();
    }
    atomic_fetch_add(&sum, acc);
    atomic_fetch_add(&ran, 1);
}

// Tasks migrate between workers as they are stolen, so this also checks that
// a task resumed on a different thread than it parked on still works.
static channel *pipe_ch;
static atomic_int produced, consumed;

#define NMSG 4000

static void producer(void *arg) {
    (void)arg;
    for (long i = 1; i <= NMSG; i++) {
        if (channel_send(pipe_ch, (void*)i) < 0) break;
        atomic_fetch_add(&produced, 1);
    }
    channel_close(pipe_ch);
}

static void consumer(void *arg) {
    (void)arg;
    for (;;) {
        void *v;
        if (channel_recv(pipe_ch, &v) < 0) break;
        atomic_fetch_add(&consumed, 1);
    }
}

int main(void) {
    test_begin("test_mt");
    test_watchdog(25);

    printf("--- %d tasks x %d yields ---\n", NTASKS, NYIELDS);
    atomic_init(&ran, 0);
    atomic_init(&sum, 0);
    long want = 0;
    for (long i = 0; i < NTASKS; i++) {
        sched_spawn(yielder, (void*)i);
        want += i * NYIELDS;
    }
    sched_run();
    CHECK_EQ(atomic_load(&ran), NTASKS, "tasks completed");
    CHECK_EQ(atomic_load(&sum), want, "accumulated total (lost or double-run task)");

    printf("--- channel across workers, %d messages ---\n", NMSG);
    atomic_init(&produced, 0);
    atomic_init(&consumed, 0);
    pipe_ch = channel_new(16);
    sched_spawn(producer, NULL);
    for (int i = 0; i < 3; i++) sched_spawn(consumer, NULL);
    sched_run();
    printf("  produced %d, consumed %d\n",
           atomic_load(&produced), atomic_load(&consumed));
    CHECK_EQ(atomic_load(&produced), NMSG, "messages sent");
    CHECK_EQ(atomic_load(&consumed), NMSG, "messages received");
    channel_free(pipe_ch);

    return test_end();
}
