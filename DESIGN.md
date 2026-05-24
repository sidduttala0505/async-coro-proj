# Design notes

How the pieces work, and the parts that took me a while to get right.
x86-64 Linux only.

## Context switching

`coro_switch(from, to)` is called like a normal C function, so the compiler
has already saved anything it cared about that a call can clobber. That
leaves the six callee-saved registers and the stack pointer:

```
coro_switch:
    push rbx, rbp, r12, r13, r14, r15    ; onto the old stack
    mov  [rdi], rsp                      ; save old rsp
    mov  rsp, [rsi]                      ; load new rsp
    pop  r15, r14, r13, r12, rbp, rbx    ; off the new stack
    ret                                  ; return into the other coroutine
```

The pushes and pops are on opposite sides of the `rsp` swap, so each
coroutine's registers end up saved on its own stack. That means the context
struct is just one field:

```c
typedef struct coro_ctx { uint64_t rsp; } coro_ctx;
```

I originally stored all seven registers in the struct, then noticed the
restore path only ever read `rsp` back — the other six were being written and
never used.

### Starting a coroutine

A brand new coroutine has never run, so there's nothing to switch back into.
`coro_new` fakes the stack frame that `coro_switch` expects to pop:

```
high  +--------------------+  top of the mapping, aligned to 16
      |   8 bytes padding  |
      +--------------------+
      |  coro_trampoline   |  <- the `ret` jumps here
      +--------------------+
      |      rbx = 0       |
      |      rbp = 0       |
      |    r12 = coro*     |  <- trampoline moves this into rdi
      |      r13 = 0       |
      |      r14 = 0       |
      |      r15 = 0       |
low   +--------------------+  <- ctx.rsp starts here
```

The order has to match the pop order exactly.

The padding word is there for alignment. The ABI says `rsp` must be a
multiple of 16 right before a `call`, which means a function sees `rsp % 16
== 8` when it starts, because the call pushed a return address. After the six
pops and the `ret`, the padding puts `rsp` exactly there. Without it every
coroutine starts misaligned and the first SSE instruction in user code
segfaults.

The trampoline is in assembly. It used to be a C function that grabbed its
argument out of `r12` with inline asm, which happened to work but isn't
guaranteed — nothing stops the compiler's prologue from using `r12` first.
Doing the move in assembly means the pointer arrives in `rdi` like a normal
argument.

## Scheduler

One run queue, one mutex, one condition variable. Worker threads pop a task,
switch into it, and switch back when it yields or blocks. When the queue is
empty, one worker goes into `epoll_wait` and the rest wait on the condvar.

The same lock protects the run queue, the epoll bookkeeping, the timers, and
the channels. One lock means there's no lock ordering to get wrong, which
matters more here than the contention does.

### Parking and waking is the tricky part

A task isn't safe to hand to another worker the moment it decides to block.
Its registers aren't saved until `coro_switch` actually finishes. If another
worker pulls it off the queue before that, it resumes a half-saved stack and
everything falls apart.

That shows up in two places:

**Yielding.** `sched_task_yield` used to push the task back on the queue and
then switch away. Now it sets a flag and the worker does the enqueue *after*
the switch completes.

**Getting woken while parking.** A task can be woken between deciding to park
and finishing the switch. Both the waker and the worker run under the same
mutex, so this is handled with a flag rather than anything clever:

- the waker checks `t->parked`. If the switch is done, enqueue it. If not,
  set `t->wake_pending` and move on.
- the worker, after the switch finishes, checks `wake_pending`. If it's set,
  enqueue immediately. If not, set `parked = 1` so future wakers know it's
  safe.

I also tried holding the mutex across the context switch so nobody could
observe a half-parked task. That deadlocks instantly: the worker comes out
the other side of the switch and tries to lock a mutex the task is still
holding, on the same thread. The lock is never held across a switch now.

### Multiple workers

`CORO_WORKERS=n` starts n worker threads. Correctness holds — the tests run
at 1, 2, and 4 workers — but throughput doesn't improve on CPU-bound work,
because every task switch takes the global lock. Per-worker queues with work
stealing would fix that; it's the obvious next thing.

## epoll

Registrations use `EPOLLONESHOT`, so an fd disarms itself every time it
fires and gets re-armed if somebody is still waiting on it.

The bug worth mentioning: epoll only stores one events/data pair per fd, and
I was putting the waiting task in `data.ptr`. When a reader and a writer both
waited on the same socket, the second registration overwrote the first and
that task was never woken again. The chat server does exactly this — a reader
task and a writer task per client. The process would just hang.

The fix is a small table indexed by fd holding the reader and the writer
separately, and registering the union of what they want.

`EPOLLERR` and `EPOLLHUP` show up whether you ask for them or not, so both
sides get woken and the retried read or write reports the real error.

`close()` only removes an fd from epoll once the last reference to it goes
away, so `async_close` removes it explicitly first.

## Timers

A binary min-heap keyed on deadline. Each timer stores its own index, so
cancelling is O(log n) instead of searching the heap — which matters, because
every read with a timeout arms a timer that usually gets cancelled when the
data shows up first.

Timers live on the parking task's coroutine stack, so arming one doesn't
allocate.

The event loop asks the heap how long until the next deadline and passes that
as the `epoll_wait` timeout, so it wakes up exactly when it needs to and
otherwise blocks indefinitely.

Cancellation has to work in both directions: a task woken by I/O cancels its
timer, and a task woken by its timer removes itself from epoll. Miss either
one and the task gets woken twice. The test checks the heap is empty after a
read that beat its timeout.

## Channels

Buffered or unbuffered. The waiter struct lives on the blocking task's
coroutine stack, so sending and receiving don't allocate.

- **send**: hand off to a waiting receiver if there is one, otherwise buffer
  it if there's room, otherwise block.
- **recv**: take from the buffer if it's non-empty (and if a sender is
  blocked, move it into the slot that just opened), otherwise take directly
  from a blocked sender, otherwise block.
- **close**: wakes everyone still blocked, and they return -1.

## Things I'd do differently

- **One global lock.** Fine for correctness, but it's why more workers don't
  make things faster. Per-worker run queues would be the real fix.
- **Stacks are a separate mmap each.** A pool of reusable stacks would cut
  both the syscall cost and the address space.
- **No way to cancel a task**, only a timer.
