#define _GNU_SOURCE
#include "coro.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <sys/mman.h>

#define STACK_SIZE 65536
#define GUARD_SIZE 4096

static void coro_trampoline(void) {
    coro *self;
    __asm__ volatile ("movq %%r12, %0" : "=r"(self));

    self->entry(self->arg);
    self->done = 1;

    if (self->on_done != NULL) {
        self->on_done(self);
    }

    while (1) {
        __asm__ volatile ("pause");
    }
}

coro *coro_new(void (*entry)(void*), void *arg) {
    coro *c = malloc(sizeof(coro));
    if (!c) return NULL;
    memset(c, 0, sizeof(coro));

    size_t total = STACK_SIZE + GUARD_SIZE;

    void *base = mmap(NULL, total, PROT_READ|PROT_WRITE,
                      MAP_PRIVATE|MAP_ANONYMOUS, -1, 0);
    if (base == MAP_FAILED) {
        free(c);
        return NULL;
    }

    if (mprotect(base, GUARD_SIZE, PROT_NONE) != 0) {
        munmap(base, total);
        free(c);
        return NULL;
    }

    c->stack_base = base;
    c->stack_size = total;
    c->entry = entry;
    c->arg = arg;
    c->on_done = NULL;
    c->done = 0;

    uint8_t *top = (uint8_t*)base + total;
    uintptr_t sp = (uintptr_t)top;
    sp = sp & ~((uintptr_t)15);
    sp = sp - 8;

    sp -= 8;
    *(uint64_t*)sp = (uint64_t)(uintptr_t)coro_trampoline;
    sp -= 8;
    *(uint64_t*)sp = 0;
    sp -= 8;
    *(uint64_t*)sp = 0;
    sp -= 8;
    *(uint64_t*)sp = (uint64_t)(uintptr_t)c;
    sp -= 8;
    *(uint64_t*)sp = 0;
    sp -= 8;
    *(uint64_t*)sp = 0;
    sp -= 8;
    *(uint64_t*)sp = 0;

    c->ctx.rsp = (uint64_t)sp;
    c->ctx.rbx = 0;
    c->ctx.rbp = 0;
    c->ctx.r12 = (uint64_t)(uintptr_t)c;
    c->ctx.r13 = 0;
    c->ctx.r14 = 0;
    c->ctx.r15 = 0;

    return c;
}

void coro_free(coro *c) {
    if (c == NULL) return;
    if (c->stack_base) {
        munmap(c->stack_base, c->stack_size);
    }
    free(c);
}
