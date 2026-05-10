#define _GNU_SOURCE
#include "coro.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <sys/mman.h>

#define STACK_SIZE 65536
#define GUARD_SIZE 4096

// Called from the coro_trampoline stub with self in rdi. on_done switches
// back to the scheduler and never returns.
_Noreturn void coro_entry_c(coro *self) {
    self->entry(self->arg);
    self->done = 1;

    if (self->on_done != NULL) {
        self->on_done(self);
    }

    fprintf(stderr, "coro: entry returned with no on_done to switch away "
                    "(coro=%p) -- nowhere to go\n", (void*)self);
    abort();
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

    // Fake the frame coro_switch expects to pop, so the first switch in
    // "resumes" into the trampoline. Slot order must match the pop order.
    // See DESIGN.md for the layout diagram.
    uint8_t *top = (uint8_t*)base + total;
    uintptr_t sp = (uintptr_t)top;
    sp &= ~((uintptr_t)15);
    sp -= 8;   // leaves rsp at entry alignment (8 mod 16) after the final ret

    sp -= 8; *(uint64_t*)sp = (uint64_t)(uintptr_t)coro_trampoline;
    sp -= 8; *(uint64_t*)sp = 0;                            // rbx
    sp -= 8; *(uint64_t*)sp = 0;                            // rbp
    sp -= 8; *(uint64_t*)sp = (uint64_t)(uintptr_t)c;       // r12
    sp -= 8; *(uint64_t*)sp = 0;                            // r13
    sp -= 8; *(uint64_t*)sp = 0;                            // r14
    sp -= 8; *(uint64_t*)sp = 0;                            // r15

    c->ctx.rsp = (uint64_t)sp;
    return c;
}

void coro_free(coro *c) {
    if (c == NULL) return;
    if (c->stack_base) {
        munmap(c->stack_base, c->stack_size);
    }
    free(c);
}
