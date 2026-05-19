#ifndef IO_H
#define IO_H

#include <stddef.h>
#include <stdint.h>
#include <sys/socket.h>

int async_make_nonblocking(int fd);

// Short reads, like read(2): may return less than n. 0 means EOF.
ssize_t async_read(int fd, void *buf, size_t n);

// Writes all n bytes. Not a thin write(2) wrapper -- a single write to a
// backed-up socket comes back short and the rest gets silently dropped.
ssize_t async_write(int fd, const void *buf, size_t n);

int async_accept(int listen_fd, struct sockaddr *addr, socklen_t *addrlen);

// Deregisters from epoll, then closes. Use instead of close(2).
int async_close(int fd);

// -1 with errno == ETIMEDOUT if the deadline passes first.
ssize_t async_read_timeout(int fd, void *buf, size_t n, int timeout_ms);

// Parks this task; other tasks keep running.
void async_sleep(uint64_t ms);

#endif
