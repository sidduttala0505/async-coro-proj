#include "sched.h"
#include "test_util.h"

#include <stdio.h>
#include <string.h>
#include <stdlib.h>
#include <unistd.h>


static void worker(void *arg) {
    int id = (int)(long)arg;
    for (int i = 1; i <= 3; i++) {
        printf("worker %d: %d\n", id, i);
        sched_task_yield();
    }
    printf("worker %d: done\n", id);
}

static void parent(void *arg) {
    (void)arg;
    printf("parent: spawning 2 children\n");
    sched_spawn(worker, (void*)100L);
    sched_spawn(worker, (void*)101L);
    printf("parent: yielding to let children run\n");
    sched_task_yield();
    printf("parent: back, yielding once more\n");
    sched_task_yield();
    printf("parent: exiting\n");
}

int main(void) {
    test_begin("test_sched");
    test_watchdog(30);

    printf("=== round 1: four peers ===\n");
    for (long i = 0; i < 4; i++) {
        sched_spawn(worker, (void*)i);
    }
    sched_run();

    printf("\n=== round 2: parent + children ===\n");
    sched_spawn(parent, NULL);
    sched_run();

    return test_end();
}
