#include "sched.h"
#include "io.h"

#include <stdio.h>
#include <string.h>
#include <unistd.h>
#include <stdlib.h>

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
    printf("main: all done\n");
    return 0;
}
