// Baseline 1: thread per connection, blocking I/O.
// The obvious way to write this server, and the thing the runtime has to beat.
#define _GNU_SOURCE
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

#include <pthread.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <unistd.h>

static void *conn_thread(void *arg) {
    int fd = (int)(long)arg;
    char buf[4096];
    for (;;) {
        ssize_t r = read(fd, buf, sizeof(buf));
        if (r <= 0) break;
        ssize_t sent = 0;
        while (sent < r) {
            ssize_t w = write(fd, buf + sent, (size_t)(r - sent));
            if (w <= 0) goto done;
            sent += w;
        }
    }
done:
    close(fd);
    return NULL;
}

int main(int argc, char **argv) {
    int port = (argc > 1) ? atoi(argv[1]) : 9001;
    signal(SIGPIPE, SIG_IGN);

    int lfd = bench_listen(port);
    if (lfd < 0) return 1;

    printf("baseline_threads (thread per connection) on port %d\n", port);
    fflush(stdout);

    pthread_attr_t attr;
    pthread_attr_init(&attr);
    pthread_attr_setdetachstate(&attr, PTHREAD_CREATE_DETACHED);

    for (;;) {
        int cfd = accept(lfd, NULL, NULL);
        if (cfd < 0) continue;
        bench_tune_conn(cfd);
        pthread_t th;
        if (pthread_create(&th, &attr, conn_thread, (void*)(long)cfd) != 0) {
            close(cfd);
        }
    }
    return 0;
}
