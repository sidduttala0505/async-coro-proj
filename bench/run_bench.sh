#!/usr/bin/env bash
# Runs the coroutine echo server and the thread-per-connection version under
# the same load. Both are pinned to one core so the comparison is fair.
set -u
BUILD="${BUILD:-build}"
CONNS="${CONNS:-16}"
SECS="${SECS:-10}"
PAYLOAD="${PAYLOAD:-64}"

echo "conns=$CONNS duration=${SECS}s payload=${PAYLOAD}B, server pinned to 1 core"
echo "$(grep -m1 'model name' /proc/cpuinfo | cut -d: -f2- | xargs)"
echo

run() {
    taskset -c 2 "$2" "$3" >/dev/null 2>&1 &
    local pid=$!
    sleep 1
    echo "==== $1"
    taskset -c 4-11 "$BUILD/loadgen" -p "$3" -c "$CONNS" -d "$SECS" -s "$PAYLOAD"
    echo
    kill $pid 2>/dev/null; wait $pid 2>/dev/null; sleep 0.3
}

run "coroutine runtime"      "$BUILD/echo_coro"        19000
run "thread per connection"  "$BUILD/baseline_threads" 19001
