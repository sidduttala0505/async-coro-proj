#ifndef CORO_H
#define CORO_H

#include <stddef.h>
#include <stdint.h>

typedef struct coro_ctx {
    uint64_t rsp;
    uint64_t rbx;
    uint64_t rbp;
    uint64_t r12;
    uint64_t r13;
    uint64_t r14;
    uint64_t r15;
} coro_ctx;

extern void coro_switch(coro_ctx *from, coro_ctx *to);

typedef struct coro {
    coro_ctx ctx;
    void *stack_base;
    size_t stack_size;
    void (*entry)(void*);
    void *arg;
    void (*on_done)(struct coro *);
    int done;
} coro;

coro *coro_new(void (*entry)(void*), void *arg);
void coro_free(coro *c);

#endif
