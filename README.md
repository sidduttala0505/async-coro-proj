# async coroutine runtime

A small async runtime in C. Stackful coroutines with a hand-written x86-64
context switch, an epoll event loop, timers, Go-style channels, and a
scheduler that can run tasks across multiple worker threads. No dependencies
beyond libc and pthreads.

I built this to understand what's actually going on underneath async I/O
instead of just using a library.

## What's in it

- **Coroutines** — each one gets its own 64 kB stack from `mmap` with a guard
  page. Switching between them is 15 lines of assembly.
- **Scheduler** — a shared run queue behind a mutex, with worker threads that
  sleep on a condition variable when there's nothing to do.
- **Async I/O** — `async_read` / `async_write` / `async_accept` look blocking
  but park the task in epoll instead of blocking the thread.
- **Timers** — a min-heap of deadlines, feeding the `epoll_wait` timeout, so
  `async_sleep` and read timeouts work.
- **Channels** — buffered and unbuffered, with blocking send/recv, like Go.

## Numbers

Measured on an Intel Xeon Silver 4214 @ 2.20 GHz, Ubuntu 24.04, gcc 13.

```
switch cost:
  coro_switch:        15.7 ns   (63.6 M switches/sec)
  sched_task_yield:   46.8 ns   (round trip through the scheduler)

memory:
  10000 coroutines:  4.07 kB resident, 68.07 kB virtual each
```

A coroutine costs 68 kB of address space (64 kB stack + 4 kB guard page) but
only one page actually gets touched, so about 4 kB of real memory. A thread's
default stack is 8 MB of address space.

Echo server against the obvious alternative, both pinned to one core,
16 connections, 64-byte payload, 4 runs each:

| | req/s | p50 | p99 |
|---|---|---|---|
| this runtime | 108.8k – 110.1k | ~145 us | 160 – 182 us |
| thread per connection | 66.3k – 99.4k | 160 – 243 us | 214 – 316 us |

About 10% more throughput, lower latency at both percentiles, and noticeably
steadier run to run.

## Build and run

```sh
make            # build everything
make test       # run the tests (exits non-zero if any fail)
make bench      # switch cost and memory
make benchnet   # echo server vs thread-per-connection
make demo       # echo server on :9000   (nc localhost 9000)
make chat       # chat server on :9001   (nc from a couple of terminals)
```

`CORO_WORKERS=n` sets the number of worker threads (default 1).
`make ASAN=1` builds with AddressSanitizer.

## API

```c
sched_spawn(fn, arg);        // start a task
sched_run();                 // run until every task finishes
sched_task_yield();          // give someone else a turn

async_read(fd, buf, n);      // short reads, like read(2)
async_write(fd, buf, n);     // writes all n bytes
async_accept(lfd, a, l);
async_close(fd);
async_sleep(ms);
async_read_timeout(fd, buf, n, ms);

channel *ch = channel_new(16);   // 0 for unbuffered
channel_send(ch, value);
channel_recv(ch, &out);
channel_close(ch);
```

## Layout

```
src/     the runtime
tests/   test suite
bench/   benchmarks and the thread-per-connection comparison
demo/    echo server, chat server
```

See [DESIGN.md](DESIGN.md) for how the context switch works, how tasks park
and get woken, and the bugs that were interesting to track down.
