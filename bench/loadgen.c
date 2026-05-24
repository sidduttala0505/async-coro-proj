// Simple closed-loop echo client: N connections, each with one request
// outstanding, for a fixed number of seconds. Reports throughput and
// percentiles by sorting the samples.
#define _GNU_SOURCE
#include <arpa/inet.h>
#include <errno.h>
#include <fcntl.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/epoll.h>
#include <sys/socket.h>
#include <time.h>
#include <unistd.h>

#define MAX_SAMPLES 4000000

static uint64_t *samples;
static size_t nsamples;

static uint64_t now_ns(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (uint64_t)ts.tv_sec * 1000000000ull + (uint64_t)ts.tv_nsec;
}

static int cmp_u64(const void *a, const void *b) {
    uint64_t x = *(const uint64_t*)a, y = *(const uint64_t*)b;
    return (x > y) - (x < y);
}

static double pct(double p) {
    if (nsamples == 0) return 0;
    size_t i = (size_t)(p / 100.0 * nsamples);
    if (i >= nsamples) i = nsamples - 1;
    return samples[i] / 1000.0;   // us
}

typedef struct { int fd; size_t got; uint64_t start; } conn;

static int dial(const char *host, int port) {
    struct sockaddr_in a;
    memset(&a, 0, sizeof(a));
    a.sin_family = AF_INET;
    a.sin_port = htons((uint16_t)port);
    inet_pton(AF_INET, host, &a.sin_addr);

    int fd = socket(AF_INET, SOCK_STREAM, 0);
    if (fd < 0) return -1;
    if (connect(fd, (struct sockaddr*)&a, sizeof(a)) < 0) { close(fd); return -1; }
    int one = 1;
    setsockopt(fd, IPPROTO_TCP, TCP_NODELAY, &one, sizeof(one));
    fcntl(fd, F_SETFL, fcntl(fd, F_GETFL, 0) | O_NONBLOCK);
    return fd;
}

int main(int argc, char **argv) {
    const char *host = "127.0.0.1";
    int port = 9000, nconns = 16, secs = 10, payload = 64;
    for (int i = 1; i < argc; i++) {
        if (!strcmp(argv[i], "-p") && i + 1 < argc) port = atoi(argv[++i]);
        else if (!strcmp(argv[i], "-c") && i + 1 < argc) nconns = atoi(argv[++i]);
        else if (!strcmp(argv[i], "-d") && i + 1 < argc) secs = atoi(argv[++i]);
        else if (!strcmp(argv[i], "-s") && i + 1 < argc) payload = atoi(argv[++i]);
    }
    signal(SIGPIPE, SIG_IGN);

    printf("load: %s:%d  conns=%d duration=%ds payload=%dB\n",
           host, port, nconns, secs, payload);

    char *req = malloc((size_t)payload);
    memset(req, 'x', (size_t)payload);
    char *rsp = malloc((size_t)payload);
    samples = malloc(sizeof(uint64_t) * MAX_SAMPLES);

    conn *cs = calloc((size_t)nconns, sizeof(conn));
    int epfd = epoll_create1(0);

    for (int i = 0; i < nconns; i++) {
        cs[i].fd = dial(host, port);
        if (cs[i].fd < 0) { perror("connect"); return 1; }
        struct epoll_event ev = { .events = EPOLLIN, .data.ptr = &cs[i] };
        epoll_ctl(epfd, EPOLL_CTL_ADD, cs[i].fd, &ev);
        cs[i].start = now_ns();
        cs[i].got = 0;
        if (write(cs[i].fd, req, (size_t)payload) < 0) perror("write");
    }

    uint64_t t0 = now_ns();
    uint64_t deadline = t0 + (uint64_t)secs * 1000000000ull;
    long done = 0;

    struct epoll_event evs[64];
    while (now_ns() < deadline) {
        int n = epoll_wait(epfd, evs, 64, 100);
        for (int i = 0; i < n; i++) {
            conn *c = evs[i].data.ptr;
            ssize_t r = read(c->fd, rsp + c->got, (size_t)payload - c->got);
            if (r <= 0) continue;
            c->got += (size_t)r;
            if (c->got < (size_t)payload) continue;

            if (nsamples < MAX_SAMPLES) samples[nsamples++] = now_ns() - c->start;
            done++;
            c->start = now_ns();
            c->got = 0;
            if (write(c->fd, req, (size_t)payload) < 0) break;
        }
    }
    double elapsed = (double)(now_ns() - t0) / 1e9;

    qsort(samples, nsamples, sizeof(uint64_t), cmp_u64);
    printf("\n  %ld requests in %.1fs  =>  %.0f req/s\n", done, elapsed, done / elapsed);
    printf("  latency (us):  p50 %.1f   p99 %.1f   p99.9 %.1f   max %.1f\n",
           pct(50), pct(99), pct(99.9), nsamples ? samples[nsamples-1]/1000.0 : 0);

    for (int i = 0; i < nconns; i++) close(cs[i].fd);
    return 0;
}
