#ifndef TEST_UTIL_H
#define TEST_UTIL_H

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <signal.h>

static int test_failures = 0;
static const char *test_name = "test";

#define CHECK(cond, ...) do { \
    if (!(cond)) { \
        test_failures++; \
        fprintf(stderr, "FAIL %s:%d: ", __FILE__, __LINE__); \
        fprintf(stderr, __VA_ARGS__); \
        fprintf(stderr, "\n"); \
    } \
} while (0)

#define CHECK_EQ(got, want, label) do { \
    long long g_ = (long long)(got), w_ = (long long)(want); \
    CHECK(g_ == w_, "%s: got %lld, want %lld", (label), g_, w_); \
} while (0)

static void test_begin(const char *name) {
    test_name = name;
    printf("=== %s ===\n", name);
}

static int test_end(void) {
    if (test_failures) {
        fprintf(stderr, "\n%s: %d check(s) FAILED\n", test_name, test_failures);
        return 1;
    }
    printf("\n%s: all checks passed\n", test_name);
    return 0;
}

// Tests here can hang rather than fail when a wakeup goes missing, so every
// binary arms a watchdog and treats expiry as a failure.
static void test_watchdog_fired(int sig) {
    (void)sig;
    const char *m = "\nFAIL: watchdog expired -- a task was never woken\n";
    ssize_t ignored = write(STDERR_FILENO, m, strlen(m));
    (void)ignored;
    _exit(1);
}

static void test_watchdog(unsigned seconds) {
    signal(SIGALRM, test_watchdog_fired);
    alarm(seconds);
}

#endif
