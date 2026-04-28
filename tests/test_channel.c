#include "sched.h"
#include "channel.h"

#include <stdio.h>
#include <stdlib.h>

#define VAL(i) ((void*)(long)(i))
#define INT(p) ((int)(long)(p))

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
    sched_yield();
    while (1) {
        void *v;
        if (channel_recv(ch, &v) < 0) {
            printf("  [buf consumer] channel closed, done\n");
            return;
        }
        printf("  [buf consumer] received %d\n", INT(v));
        sched_yield();
    }
}

static void blocked_sender(void *arg) {
    channel *ch = (channel*)arg;
    printf("  [blocked sender] attempting to send (will park)\n");
    int rc = channel_send(ch, VAL(42));
    if (rc < 0) {
        printf("  [blocked sender] correctly got -1 (channel was closed)\n");
    } else {
        printf("  [blocked sender] BUG: send unexpectedly succeeded\n");
    }
}

static void closer(void *arg) {
    channel *ch = (channel*)arg;
    sched_yield();
    printf("  [closer] closing channel\n");
    channel_close(ch);
}

int main(void) {
    printf("\n--- Scenario 1: unbuffered rendezvous ---\n");
    channel *ch1 = channel_new(0);
    sched_spawn(unbuf_producer, ch1);
    sched_spawn(unbuf_consumer, ch1);
    sched_run();
    channel_free(ch1);

    printf("\n--- Scenario 2: buffered (capacity 3) ---\n");
    channel *ch2 = channel_new(3);
    sched_spawn(buf_producer, ch2);
    sched_spawn(buf_consumer, ch2);
    sched_run();
    channel_free(ch2);

    printf("\n--- Scenario 3: close wakes a parked sender ---\n");
    channel *ch3 = channel_new(0);
    sched_spawn(blocked_sender, ch3);
    sched_spawn(closer, ch3);
    sched_run();
    channel_free(ch3);

    printf("\n[main] all scenarios complete\n");
    return 0;
}
