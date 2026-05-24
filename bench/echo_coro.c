// Echo server on the coroutine runtime, one task per connection.
// Same as demo/echo_server.c minus the per-connection logging.
#define _GNU_SOURCE
#include "sched.h"
#include "io.h"
#include <stdio.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <sys/socket.h>
#include <string.h>
#include <unistd.h>

static int bench_listen(int port) {
    int lfd = socket(AF_INET, SOCK_STREAM, 0);
    if (lfd < 0) { perror("socket"); return -1; }
    int one = 1;
    setsockopt(lfd, SOL_SOCKET, SO_REUSEADDR, &one, sizeof(one));
    struct sockaddr_in a;
    memset(&a, 0, sizeof(a));
    a.sin_family = AF_INET;
    a.sin_addr.s_addr = htonl(INADDR_ANY);
    a.sin_port = htons((unsigned short)port);
    if (bind(lfd, (struct sockaddr*)&a, sizeof(a)) < 0) { perror("bind"); return -1; }
    if (listen(lfd, 512) < 0) { perror("listen"); return -1; }
    return lfd;
}

static void bench_tune_conn(int fd) {
    int one = 1;
    setsockopt(fd, IPPROTO_TCP, TCP_NODELAY, &one, sizeof(one));
}

#include <stdio.h>
#include <stdlib.h>
#include <signal.h>

static void handle_conn(void *arg) {
    int fd = (int)(long)arg;
    char buf[4096];
    for (;;) {
        ssize_t r = async_read(fd, buf, sizeof(buf));
        if (r <= 0) break;
        if (async_write(fd, buf, (size_t)r) < 0) break;
    }
    async_close(fd);
}

static void listener(void *arg) {
    int lfd = (int)(long)arg;
    for (;;) {
        int cfd = async_accept(lfd, NULL, NULL);
        if (cfd < 0) break;
        bench_tune_conn(cfd);
        sched_spawn(handle_conn, (void*)(long)cfd);
    }
}

int main(int argc, char **argv) {
    int port = (argc > 1) ? atoi(argv[1]) : 9000;
    signal(SIGPIPE, SIG_IGN);

    int lfd = bench_listen(port);
    if (lfd < 0) return 1;
    if (async_make_nonblocking(lfd) < 0) { perror("nonblock"); return 1; }

    printf("echo_coro (coroutine runtime) on port %d\n", port);
    fflush(stdout);

    sched_spawn(listener, (void*)(long)lfd);
    sched_run();
    return 0;
}
