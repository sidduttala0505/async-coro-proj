#define _GNU_SOURCE
#include "sched.h"
#include "io.h"

#include <arpa/inet.h>
#include <errno.h>
#include <netinet/in.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <unistd.h>

static int conn_count = 0;

static void handle_conn(void *arg) {
    int fd = (int)(long)arg;
    char buf[4096];

    conn_count++;
    printf("[conn %d fd=%d] opened\n", conn_count, fd);
    fflush(stdout);

    while (1) {
        ssize_t r = async_read(fd, buf, 4096);
        if (r < 0) {
            fprintf(stderr, "read error fd=%d: %s\n", fd, strerror(errno));
            break;
        }
        if (r == 0) {
            printf("[conn fd=%d] peer closed\n", fd);
            break;
        }

        ssize_t w = async_write(fd, buf, r);
        if (w < 0) {
            printf("write error on fd %d\n", fd);
            break;
        }
    }

    async_close(fd);
}

static void listener(void *arg) {
    int listen_fd = (int)(long)arg;
    printf("[listener] running on fd=%d\n", listen_fd);

    while (1) {
        struct sockaddr_in peer;
        socklen_t plen = sizeof(peer);

        int cfd = async_accept(listen_fd, (struct sockaddr*)&peer, &plen);
        if (cfd < 0) {
            fprintf(stderr, "accept failed: %s\n", strerror(errno));
            break;
        }

        char ip[INET_ADDRSTRLEN];
        inet_ntop(AF_INET, &peer.sin_addr, ip, INET_ADDRSTRLEN);
        printf("[listener] got connection fd=%d from %s:%d\n",
               cfd, ip, ntohs(peer.sin_port));

        sched_spawn(handle_conn, (void*)(long)cfd);
    }
}

int main(int argc, char **argv) {
    int port = 9000;
    if (argc > 1) {
        port = atoi(argv[1]);
    }

    signal(SIGPIPE, SIG_IGN);

    int lfd = socket(AF_INET, SOCK_STREAM, 0);
    if (lfd < 0) {
        perror("socket");
        return 1;
    }

    int one = 1;
    setsockopt(lfd, SOL_SOCKET, SO_REUSEADDR, &one, sizeof(one));

    if (async_make_nonblocking(lfd) < 0) {
        perror("nonblock");
        return 1;
    }

    struct sockaddr_in addr;
    memset(&addr, 0, sizeof(addr));
    addr.sin_family = AF_INET;
    addr.sin_addr.s_addr = htonl(INADDR_ANY);
    addr.sin_port = htons(port);

    if (bind(lfd, (struct sockaddr*)&addr, sizeof(addr)) < 0) {
        perror("bind");
        return 1;
    }

    if (listen(lfd, 128) < 0) {
        perror("listen");
        return 1;
    }

    printf("echo server on port %d\n", port);
    printf("connect: nc localhost %d\n", port);
    fflush(stdout);

    sched_spawn(listener, (void*)(long)lfd);
    sched_run();

    async_close(lfd);
    return 0;
}
