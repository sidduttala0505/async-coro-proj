#ifndef IO_H
#define IO_H

#include <stddef.h>
#include <sys/socket.h>

int async_make_nonblocking(int fd);

ssize_t async_read(int fd, void *buf, size_t n);
ssize_t async_write(int fd, const void *buf, size_t n);

int async_accept(int listen_fd, struct sockaddr *addr, socklen_t *addrlen);

#endif
