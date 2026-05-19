#include "sched.h"
#include "io.h"
#include "timer.h"
#include "test_util.h"

#include <errno.h>
#include <stdio.h>
#include <string.h>
#include <sys/socket.h>
#include <unistd.h>

// ------------------------------------------------------------- the heap

static int fired[16];
static int fired_n;

static void note(void *arg) {
    if (fired_n < 16) fired[fired_n++] = (int)(long)arg;
}

static void test_heap_order(void) {
    timer_clear();
    fired_n = 0;

    // added out of order on purpose
    static timer t[5];
    int delays[5] = { 300, 5, 200, 50, 1 };
    for (int i = 0; i < 5; i++) {
        memset(&t[i], 0, sizeof(t[i]));
        timer_add(&t[i], (uint64_t)delays[i], note, (void*)(long)delays[i]);
    }
    CHECK_EQ(timer_pending(), 5, "armed count");

    timer_run_due(timer_now_ms() + 1000);
    CHECK_EQ(fired_n, 5, "timers fired");
    CHECK_EQ(timer_pending(), 0, "still armed after firing");

    int want[5] = { 1, 5, 50, 200, 300 };
    for (int i = 0; i < fired_n && i < 5; i++)
        CHECK(fired[i] == want[i], "fired %d at slot %d, wanted %d",
              fired[i], i, want[i]);
}

static void test_cancel(void) {
    timer_clear();
    fired_n = 0;

    static timer t[3];
    int delays[3] = { 10, 20, 30 };
    for (int i = 0; i < 3; i++) {
        memset(&t[i], 0, sizeof(t[i]));
        timer_add(&t[i], (uint64_t)delays[i], note, (void*)(long)delays[i]);
    }
    timer_cancel(&t[1]);
    CHECK_EQ(timer_pending(), 2, "count after cancel");

    timer_run_due(timer_now_ms() + 100);
    CHECK_EQ(fired_n, 2, "fired after cancelling the middle one");
    CHECK(fired_n == 2 && fired[0] == 10 && fired[1] == 30,
          "a cancelled timer still fired");
    timer_clear();
}

// ------------------------------------------------------------ async_sleep

static uint64_t slept;

static void sleeper(void *arg) {
    uint64_t want = (uint64_t)(long)arg;
    uint64_t t0 = timer_now_ms();
    async_sleep(want);
    slept = timer_now_ms() - t0;
}

static int order[8];
static int order_n;

static void sleep_then_note(void *arg) {
    int id = (int)(long)arg;
    async_sleep((uint64_t)(id * 30));
    if (order_n < 8) order[order_n++] = id;
}

// ------------------------------------------------------- timeout vs data

static int sv[2];
static int got_timeout, got_data;

static void reader_times_out(void *arg) {
    (void)arg;
    char b[16];
    ssize_t r = async_read_timeout(sv[0], b, sizeof(b), 60);
    got_timeout = (r < 0 && errno == ETIMEDOUT);
}

static void reader_gets_data(void *arg) {
    (void)arg;
    char b[16];
    ssize_t r = async_read_timeout(sv[0], b, sizeof(b), 2000);
    got_data = (r == 4);
}

static void late_writer(void *arg) {
    (void)arg;
    async_sleep(30);
    if (write(sv[1], "ping", 4) != 4) perror("write");
}

int main(void) {
    test_begin("test_timer");
    test_watchdog(30);

    printf("--- heap fires in deadline order ---\n");
    test_heap_order();

    printf("--- cancel ---\n");
    test_cancel();

    printf("--- async_sleep waits about the right amount ---\n");
    sched_spawn(sleeper, (void*)100L);
    sched_run();
    printf("  asked for 100ms, slept %llums\n", (unsigned long long)slept);
    CHECK(slept >= 100, "woke up early: %llums", (unsigned long long)slept);
    CHECK(slept < 400, "woke up very late: %llums", (unsigned long long)slept);

    printf("--- concurrent sleeps wake in order ---\n");
    order_n = 0;
    for (long i = 3; i >= 1; i--) sched_spawn(sleep_then_note, (void*)i);
    sched_run();
    CHECK_EQ(order_n, 3, "sleepers finished");
    for (int i = 0; i < order_n; i++)
        CHECK(order[i] == i + 1, "woke %d at slot %d", order[i], i);

    printf("--- read timeout fires when nothing arrives ---\n");
    if (socketpair(AF_UNIX, SOCK_STREAM, 0, sv) < 0) { perror("socketpair"); return 1; }
    async_make_nonblocking(sv[0]);
    async_make_nonblocking(sv[1]);
    sched_spawn(reader_times_out, NULL);
    sched_run();
    CHECK(got_timeout, "expected ETIMEDOUT");
    async_close(sv[0]); async_close(sv[1]);

    printf("--- data beats the timeout, timer gets cancelled ---\n");
    if (socketpair(AF_UNIX, SOCK_STREAM, 0, sv) < 0) { perror("socketpair"); return 1; }
    async_make_nonblocking(sv[0]);
    async_make_nonblocking(sv[1]);
    sched_spawn(reader_gets_data, NULL);
    sched_spawn(late_writer, NULL);
    sched_run();
    CHECK(got_data, "read should have returned 4 bytes");
    CHECK_EQ(timer_pending(), 0, "timer left armed after the task moved on");
    async_close(sv[0]); async_close(sv[1]);

    return test_end();
}
