#define _GNU_SOURCE
#include "sched.h"
#include "io.h"
#include "channel.h"

#include <arpa/inet.h>
#include <errno.h>
#include <netinet/in.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <unistd.h>

#define BCAST_CAP 64
#define OUTBOX_CAP 32

typedef struct client_s {
    int fd;
    char label[64];
    channel *outbox;
    struct client_s *prev;
    struct client_s *next;
} client_s;

static client_s *clients_head = NULL;
static client_s *clients_tail = NULL;
static channel *bcast_ch = NULL;
static int total_clients = 0;

static void broadcaster(void *arg) {
    (void)arg;
    printf("broadcaster started\n");

    while (1) {
        void *msg_v;
        if (channel_recv(bcast_ch, &msg_v) < 0) {
            printf("broadcaster: channel closed\n");
            return;
        }
        char *msg = (char*)msg_v;

        client_s *c = clients_head;
        while (c != NULL) {
            char *copy = strdup(msg);
            if (copy == NULL) {
                c = c->next;
                continue;
            }
            int rc = channel_try_send(c->outbox, copy);
            if (rc != 0) {
                free(copy);
            }
            c = c->next;
        }

        free(msg);
    }
}

static void client_writer(void *arg) {
    client_s *c = (client_s*)arg;

    while (1) {
        void *msg_v;
        if (channel_recv(c->outbox, &msg_v) < 0) {
            break;
        }
        char *msg = (char*)msg_v;

        ssize_t w = async_write(c->fd, msg, strlen(msg));
        free(msg);
        if (w < 0) {
            fprintf(stderr, "writer fd=%d failed\n", c->fd);
            break;
        }
    }

    void *junk;
    while (channel_recv(c->outbox, &junk) == 0) {
        free(junk);
    }

    async_close(c->fd);
    channel_free(c->outbox);
    printf("writer done for %s\n", c->label);
    free(c);
}

static void client_reader(void *arg) {
    client_s *c = (client_s*)arg;
    char buf[1024];

    char *hello = malloc(128);
    if (hello) {
        snprintf(hello, 128, "*** %s joined ***\n", c->label);
        if (channel_send(bcast_ch, hello) < 0) {
            free(hello);
        }
    }

    while (1) {
        ssize_t r = async_read(c->fd, buf, sizeof(buf) - 1);
        if (r <= 0) {
            if (r < 0) fprintf(stderr, "read err on %s\n", c->label);
            break;
        }
        buf[r] = '\0';

        int need = strlen(c->label) + r + 16;
        char *msg = malloc(need);
        if (!msg) continue;
        snprintf(msg, need, "[%s] %s", c->label, buf);

        int n = strlen(msg);
        if (n > 0 && msg[n-1] != '\n') {
            msg[n] = '\n';
            msg[n+1] = '\0';
        }

        if (channel_send(bcast_ch, msg) < 0) {
            free(msg);
            break;
        }
    }

    printf("[reader %s] disconnecting\n", c->label);

    if (c->prev) c->prev->next = c->next;
    else clients_head = c->next;
    if (c->next) c->next->prev = c->prev;
    else clients_tail = c->prev;
    c->prev = NULL;
    c->next = NULL;

    char *bye = malloc(128);
    if (bye) {
        snprintf(bye, 128, "*** %s left ***\n", c->label);
        if (channel_send(bcast_ch, bye) < 0) {
            free(bye);
        }
    }

    channel_close(c->outbox);
}

static void listener(void *arg) {
    int lfd = (int)(long)arg;
    printf("listener on fd=%d\n", lfd);

    while (1) {
        struct sockaddr_in peer;
        socklen_t plen = sizeof(peer);
        int cfd = async_accept(lfd, (struct sockaddr*)&peer, &plen);
        if (cfd < 0) {
            fprintf(stderr, "accept fail: %s\n", strerror(errno));
            break;
        }

        char ip[INET_ADDRSTRLEN];
        inet_ntop(AF_INET, &peer.sin_addr, ip, sizeof(ip));

        client_s *c = malloc(sizeof(client_s));
        if (!c) {
            async_close(cfd);
            continue;
        }
        memset(c, 0, sizeof(client_s));
        c->fd = cfd;
        snprintf(c->label, sizeof(c->label), "%s:%d", ip, ntohs(peer.sin_port));

        c->outbox = channel_new(OUTBOX_CAP);
        if (!c->outbox) {
            async_close(cfd);
            free(c);
            continue;
        }

        c->prev = clients_tail;
        c->next = NULL;
        if (clients_tail) clients_tail->next = c;
        else clients_head = c;
        clients_tail = c;

        total_clients++;
        printf("client #%d connected: %s\n", total_clients, c->label);

        sched_spawn(client_reader, c);
        sched_spawn(client_writer, c);
    }
}

int main(int argc, char **argv) {
    int port = 9001;
    if (argc > 1) port = atoi(argv[1]);

    signal(SIGPIPE, SIG_IGN);

    int lfd = socket(AF_INET, SOCK_STREAM, 0);
    if (lfd < 0) {
        perror("socket");
        return 1;
    }

    int one = 1;
    setsockopt(lfd, SOL_SOCKET, SO_REUSEADDR, &one, sizeof(one));
    async_make_nonblocking(lfd);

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

    bcast_ch = channel_new(BCAST_CAP);
    if (!bcast_ch) {
        return 1;
    }

    printf("chat server on port %d\n", port);
    printf("connect: nc localhost %d (in multiple terminals)\n", port);

    sched_spawn(broadcaster, NULL);
    sched_spawn(listener, (void*)(long)lfd);
    sched_run();

    channel_free(bcast_ch);
    async_close(lfd);
    return 0;
}
