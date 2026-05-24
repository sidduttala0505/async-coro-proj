#include "sched.h"
#include "io.h"
#include "test_util.h"

#include <stdio.h>
#include <string.h>
#include <unistd.h>
#include <stdlib.h>
#include <sys/socket.h>
#include <signal.h>


typedef struct {
    int read_fd;
    int write_fd;
} pipe_args;

static void writer(void *arg) {
    pipe_args *p = (pipe_args*)arg;
    for (int i = 0; i < 5; i++) {
        char buf[64];
        int len = snprintf(buf, sizeof(buf), "message %d\n", i);
        printf("writer: sending %d\n", i);
        ssize_t w = async_write(p->write_fd, buf, len);
        if (w < 0) {
            perror("async_write");
            return;
        }
        sched_task_yield();
    }
    close(p->write_fd);
    printf("writer: done, closed write end\n");
}

static void reader(void *arg) {
    pipe_args *p = (pipe_args*)arg;
    char buf[256];
    while (1) {
        ssize_t r = async_read(p->read_fd, buf, sizeof(buf) - 1);
        if (r < 0) {
            perror("async_read");
            return;
        }
        if (r == 0) {
            printf("reader: EOF, done\n");
            return;
        }
        buf[r] = '\0';
        if (r > 0 && buf[r-1] == '\n') buf[r-1] = '\0';
        printf("reader: got \"%s\"\n", buf);
    }
}

// Regression: async_write used to return a single write(2)'s short count and
// drop the rest. Fails against the pre-fix code.
#define BULK_BYTES (4 * 1024 * 1024)

typedef struct {
    int fd;
    size_t moved;
    ssize_t ret;
} bulk_args;

static void bulk_writer(void *arg) {
    bulk_args *b = (bulk_args*)arg;
    unsigned char *buf = malloc(BULK_BYTES);
    CHECK(buf != NULL, "malloc of %d bytes failed", BULK_BYTES);
    if (!buf) return;
    for (size_t i = 0; i < BULK_BYTES; i++) buf[i] = (unsigned char)(i & 0xff);

    b->ret = async_write(b->fd, buf, BULK_BYTES);
    free(buf);
    shutdown(b->fd, SHUT_WR);
}

static void bulk_reader(void *arg) {
    bulk_args *b = (bulk_args*)arg;
    unsigned char buf[16384];
    size_t total = 0;
    int corrupt = 0;

    while (1) {
        ssize_t r = async_read(b->fd, buf, sizeof(buf));
        if (r < 0) { perror("async_read"); break; }
        if (r == 0) break;
        for (ssize_t i = 0; i < r; i++) {
            if (buf[i] != (unsigned char)((total + (size_t)i) & 0xff)) corrupt = 1;
        }
        total += (size_t)r;
    }
    CHECK(!corrupt, "byte pattern corrupted in bulk transfer");
    b->moved = total;
}

// Regression: a reader and a writer parked on the same fd. epoll keeps one
// events/data pair per fd, so the writer's EPOLL_CTL_MOD used to overwrite
// the reader's registration and the reader was never woken again.
static int shared_sv[2];
static int shared_reader_woke = 0;

static void shared_reader(void *arg) {
    (void)arg;
    char b[64];
    ssize_t n = async_read(shared_sv[0], b, sizeof(b));
    CHECK(n == 4, "shared-fd reader got %zd, expected 4", n);
    shared_reader_woke = 1;
}

static void shared_writer(void *arg) {
    (void)arg;
    static char big[2 * 1024 * 1024];
    ssize_t n = async_write(shared_sv[0], big, sizeof(big));
    CHECK(n == (ssize_t)sizeof(big), "shared-fd writer sent %zd", n);
}

static void shared_drainer(void *arg) {
    (void)arg;
    static char b[16384];
    size_t tot = 0;
    sched_task_yield();
    sched_task_yield();
    if (write(shared_sv[1], "ping", 4) != 4) perror("write ping");
    while (tot < 2 * 1024 * 1024) {
        ssize_t n = async_read(shared_sv[1], b, sizeof(b));
        if (n <= 0) break;
        tot += (size_t)n;
    }
}

int main(void) {
    test_begin("test_io");
    test_watchdog(60);

    int fds[2];
    if (pipe(fds) < 0) {
        perror("pipe");
        return 1;
    }

    if (async_make_nonblocking(fds[0]) < 0) {
        perror("nonblock 0");
        return 1;
    }
    if (async_make_nonblocking(fds[1]) < 0) {
        perror("nonblock 1");
        return 1;
    }

    static pipe_args args;
    args.read_fd = fds[0];
    args.write_fd = fds[1];

    sched_spawn(reader, &args);
    sched_spawn(writer, &args);
    sched_run();

    async_close(fds[0]);

    printf("\n--- Scenario 2: 4 MB through a backpressured socket ---\n");
    int sv[2];
    if (socketpair(AF_UNIX, SOCK_STREAM, 0, sv) < 0) {
        perror("socketpair");
        return 1;
    }
    // small buffers so a single write() is guaranteed to come up short
    int bufsz = 8192;
    setsockopt(sv[0], SOL_SOCKET, SO_SNDBUF, &bufsz, sizeof(bufsz));
    setsockopt(sv[1], SOL_SOCKET, SO_RCVBUF, &bufsz, sizeof(bufsz));
    async_make_nonblocking(sv[0]);
    async_make_nonblocking(sv[1]);

    static bulk_args wa, ra;
    wa.fd = sv[0]; wa.ret = -1;
    ra.fd = sv[1]; ra.moved = 0;

    sched_spawn(bulk_writer, &wa);
    sched_spawn(bulk_reader, &ra);
    sched_run();

    printf("  async_write returned %zd (want %d)\n", wa.ret, BULK_BYTES);
    printf("  reader received  %zu bytes (want %d)\n", ra.moved, BULK_BYTES);
    CHECK(wa.ret == BULK_BYTES, "async_write reported %zd, expected %d -- "
          "short write leaked", wa.ret, BULK_BYTES);
    CHECK(ra.moved == (size_t)BULK_BYTES, "reader saw %zu bytes, expected %d",
          ra.moved, BULK_BYTES);

    async_close(sv[0]);
    async_close(sv[1]);

    printf("\n--- Scenario 3: reader and writer parked on the same fd ---\n");
    if (socketpair(AF_UNIX, SOCK_STREAM, 0, shared_sv) < 0) {
        perror("socketpair");
        return 1;
    }
    setsockopt(shared_sv[0], SOL_SOCKET, SO_SNDBUF, &bufsz, sizeof(bufsz));
    setsockopt(shared_sv[1], SOL_SOCKET, SO_RCVBUF, &bufsz, sizeof(bufsz));
    async_make_nonblocking(shared_sv[0]);
    async_make_nonblocking(shared_sv[1]);

    sched_spawn(shared_reader, NULL);
    sched_spawn(shared_writer, NULL);
    sched_spawn(shared_drainer, NULL);
    sched_run();

    CHECK(shared_reader_woke, "reader parked on a shared fd was never woken");
    printf("  reader woke: %s\n", shared_reader_woke ? "yes" : "NO");
    async_close(shared_sv[0]);
    async_close(shared_sv[1]);

    return test_end();
}
