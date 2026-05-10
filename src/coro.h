#ifndef CORO_H
#define CORO_H

#include <stddef.h>
#include <stdint.h>

// rsp is the whole context. The callee-saved registers are pushed onto the
// coroutine's own stack by coro_switch and popped back off it, so they never
// need to live here.
typedef struct coro_ctx {
    uint64_t rsp;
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


// Called only from the coro_trampoline stub, which passes self in rdi.
_Noreturn void coro_entry_c(coro *self);
extern void coro_trampoline(void);

#endif
