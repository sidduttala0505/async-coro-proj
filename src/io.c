#define _GNU_SOURCE
#include "io.h"
#include "sched.h"

#include <errno.h>
#include <fcntl.h>
#include <unistd.h>
#include <sys/socket.h>
#include <stdio.h>

int async_make_nonblocking(int fd) {
    int flags = fcntl(fd, F_GETFL, 0);
    if (flags < 0) return -1;
    if (fcntl(fd, F_SETFL, flags | O_NONBLOCK) < 0) return -1;
    return 0;
}

ssize_t async_read(int fd, void *buf, size_t n) {
    while (1) {
        ssize_t r = read(fd, buf, n);
        if (r >= 0) return r;
        if (errno != EAGAIN && errno != EWOULDBLOCK) {
            return -1;
        }
        if (sched_park_fd(fd, SCHED_POLL_READ) < 0) {
            return -1;
        }
    }
}

ssize_t async_write(int fd, const void *buf, size_t n) {
    while (1) {
        ssize_t r = write(fd, buf, n);
        if (r >= 0) return r;
        if (errno != EAGAIN && errno != EWOULDBLOCK) {
            return -1;
        }
        if (sched_park_fd(fd, SCHED_POLL_WRITE) < 0) {
            return -1;
        }
    }
}

int async_accept(int listen_fd, struct sockaddr *addr, socklen_t *addrlen) {
    while (1) {
        int fd = accept(listen_fd, addr, addrlen);
        if (fd >= 0) {
            if (async_make_nonblocking(fd) < 0) {
                close(fd);
                return -1;
            }
            return fd;
        }
        if (errno != EAGAIN && errno != EWOULDBLOCK) {
            return -1;
        }
        if (sched_park_fd(listen_fd, SCHED_POLL_READ) < 0) {
            return -1;
        }
    }
}
