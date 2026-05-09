#include "sched.h"
#include "io.h"

#include <stdio.h>
#include <string.h>
#include <unistd.h>
#include <stdlib.h>
#include <sys/socket.h>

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
        sched_yield();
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

// async_write used to return whatever one write(2) returned, so a big write
// to a socket with a small send buffer reported success after moving only a
// few KB.
#define BULK (4 * 1024 * 1024)

static int bulk_fd;
static ssize_t bulk_sent;
static size_t bulk_got;

static void bulk_writer(void *arg) {
    (void)arg;
    char *buf = malloc(BULK);
    memset(buf, 'z', BULK);
    bulk_sent = async_write(bulk_fd, buf, BULK);
    free(buf);
    shutdown(bulk_fd, SHUT_WR);
}

static void bulk_reader(void *arg) {
    int fd = (int)(long)arg;
    static char buf[16384];
    for (;;) {
        ssize_t r = async_read(fd, buf, sizeof(buf));
        if (r <= 0) break;
        bulk_got += (size_t)r;
    }
}

int main(void) {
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

    close(fds[0]);

    printf("\n--- 4 MB through a socket with a small send buffer ---\n");
    int sv[2];
    if (socketpair(AF_UNIX, SOCK_STREAM, 0, sv) < 0) { perror("socketpair"); return 1; }
    int bufsz = 8192;
    setsockopt(sv[0], SOL_SOCKET, SO_SNDBUF, &bufsz, sizeof(bufsz));
    setsockopt(sv[1], SOL_SOCKET, SO_RCVBUF, &bufsz, sizeof(bufsz));
    async_make_nonblocking(sv[0]);
    async_make_nonblocking(sv[1]);

    bulk_fd = sv[0];
    sched_spawn(bulk_writer, NULL);
    sched_spawn(bulk_reader, (void*)(long)sv[1]);
    sched_run();

    printf("  async_write returned %zd, reader saw %zu (want %d)\n",
           bulk_sent, bulk_got, BULK);
    if (bulk_sent != BULK || bulk_got != (size_t)BULK) {
        fprintf(stderr, "FAIL: bytes went missing\n");
        return 1;
    }

    close(sv[0]);
    close(sv[1]);
    printf("main: all done\n");
    return 0;
}
