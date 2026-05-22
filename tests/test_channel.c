#include "sched.h"
#include "channel.h"
#include "test_util.h"

#include <stdio.h>
#include <stdlib.h>

#define VAL(i) ((void*)(long)(i))
#define INT(p) ((int)(long)(p))

// what each consumer actually saw, so scenarios can assert order and count
static int got[64];
static int got_n = 0;
static int sender_rc = 0;

static void record(int v) {
    if (got_n < (int)(sizeof(got)/sizeof(got[0]))) got[got_n++] = v;
}

static void expect_seq(const char *label, int n) {
    CHECK(got_n == n, "%s: received %d values, want %d", label, got_n, n);
    for (int i = 0; i < got_n && i < n; i++) {
        CHECK(got[i] == i, "%s: value %d was %d, want %d", label, i, got[i], i);
    }
}

static void unbuf_producer(void *arg) {
    channel *ch = (channel*)arg;
    for (int i = 0; i < 3; i++) {
        printf("  [unbuf producer] sending %d\n", i);
        if (channel_send(ch, VAL(i)) < 0) {
            printf("  [unbuf producer] send failed\n");
            return;
        }
    }
    printf("  [unbuf producer] closing channel\n");
    channel_close(ch);
}

static void unbuf_consumer(void *arg) {
    channel *ch = (channel*)arg;
    while (1) {
        void *v;
        if (channel_recv(ch, &v) < 0) {
            printf("  [unbuf consumer] channel closed, done\n");
            return;
        }
        printf("  [unbuf consumer] received %d\n", INT(v));
        record(INT(v));
    }
}

static void buf_producer(void *arg) {
    channel *ch = (channel*)arg;
    for (int i = 0; i < 5; i++) {
        printf("  [buf producer] sending %d\n", i);
        if (channel_send(ch, VAL(i)) < 0) {
            printf("  [buf producer] send %d failed\n", i);
            return;
        }
    }
    printf("  [buf producer] closing channel\n");
    channel_close(ch);
}

static void buf_consumer(void *arg) {
    channel *ch = (channel*)arg;
    sched_task_yield();
    while (1) {
        void *v;
        if (channel_recv(ch, &v) < 0) {
            printf("  [buf consumer] channel closed, done\n");
            return;
        }
        printf("  [buf consumer] received %d\n", INT(v));
        record(INT(v));
        sched_task_yield();
    }
}

static void blocked_sender(void *arg) {
    channel *ch = (channel*)arg;
    printf("  [blocked sender] attempting to send (will park)\n");
    int rc = channel_send(ch, VAL(42));
    sender_rc = rc;
    if (rc < 0) {
        printf("  [blocked sender] correctly got -1 (channel was closed)\n");
    } else {
        printf("  [blocked sender] BUG: send unexpectedly succeeded\n");
    }
}

static void closer(void *arg) {
    channel *ch = (channel*)arg;
    sched_task_yield();
    printf("  [closer] closing channel\n");
    channel_close(ch);
}

int main(void) {
    test_begin("test_channel");
    test_watchdog(30);

    printf("\n--- Scenario 1: unbuffered rendezvous ---\n");
    got_n = 0;
    channel *ch1 = channel_new(0);
    sched_spawn(unbuf_producer, ch1);
    sched_spawn(unbuf_consumer, ch1);
    sched_run();
    expect_seq("unbuffered", 3);
    channel_free(ch1);

    printf("\n--- Scenario 2: buffered (capacity 3) ---\n");
    got_n = 0;
    channel *ch2 = channel_new(3);
    sched_spawn(buf_producer, ch2);
    sched_spawn(buf_consumer, ch2);
    sched_run();
    expect_seq("buffered", 5);
    channel_free(ch2);

    printf("\n--- Scenario 3: close wakes a parked sender ---\n");
    sender_rc = 0;
    channel *ch3 = channel_new(0);
    sched_spawn(blocked_sender, ch3);
    sched_spawn(closer, ch3);
    sched_run();
    CHECK(sender_rc < 0, "send on a closed channel returned %d, want < 0",
          sender_rc);
    channel_free(ch3);

    return test_end();
}
