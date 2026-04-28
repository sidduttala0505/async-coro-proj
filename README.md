# Async Coroutine Project

This project implements a small asynchronous coroutine runtime in C. The runtime uses stackful coroutines, a cooperative scheduler, an x86-64 context switch, nonblocking socket I/O with epoll, and channels for communication between coroutines.

The project also includes demo servers built on top of the coroutine library:
- an echo server
- a multi-client chat server

## Project Structure

src/     coroutine runtime, scheduler, async I/O, and channels
demo/    echo server and chat server components
tests/   basic tests for the runtime components

## Build

make

## Run Tests

make test

## Run Echo Server

make demo

Then connect with:

nc localhost 9000

## Run Chat Server

make chat

Then connect from multiple terminals with:

nc localhost 9001

## Notes

The main goal of this project was to understand how asynchronous runtimes work underneath the abstraction. Instead of relying on an existing coroutine library, this project builds the coroutine system directly in C and uses it to support asynchronous networking on a single OS thread.
