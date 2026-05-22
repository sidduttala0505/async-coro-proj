CC = gcc
# -iquote, not -I: src/sched.h would otherwise shadow the system <sched.h>
CFLAGS = -Wall -Wextra -O2 -g -std=c11 -iquote src -iquote tests
ASFLAGS = -g
LDLIBS = -lpthread

BUILD = build

RUNTIME_OBJS = $(BUILD)/coro.o $(BUILD)/coro_switch.o $(BUILD)/sched.o $(BUILD)/io.o $(BUILD)/timer.o $(BUILD)/channel.o

BINS = $(BUILD)/test_mt $(BUILD)/test_sched $(BUILD)/test_io $(BUILD)/test_channel $(BUILD)/echo_server $(BUILD)/chat_server

.PHONY: all test bench demo chat clean

all: $(BINS)

$(BUILD)/coro.o: src/coro.c src/coro.h | $(BUILD)
	$(CC) $(CFLAGS) -c -o $@ $<

$(BUILD)/coro_switch.o: src/coro_switch.S | $(BUILD)
	$(CC) $(ASFLAGS) -c -o $@ $<

$(BUILD)/sched.o: src/sched.c src/sched.h src/coro.h | $(BUILD)
	$(CC) $(CFLAGS) -c -o $@ $<

$(BUILD)/io.o: src/io.c src/io.h src/sched.h | $(BUILD)
	$(CC) $(CFLAGS) -c -o $@ $<

$(BUILD)/channel.o: src/channel.c src/channel.h src/sched.h | $(BUILD)
	$(CC) $(CFLAGS) -c -o $@ $<

$(BUILD)/timer.o: src/timer.c src/timer.h | $(BUILD)
	$(CC) $(CFLAGS) -c -o $@ $<

$(BUILD)/test_timer.o: tests/test_timer.c tests/test_util.h src/sched.h src/timer.h src/io.h | $(BUILD)
	$(CC) $(CFLAGS) -c -o $@ $<

$(BUILD)/test_timer: $(BUILD)/test_timer.o $(RUNTIME_OBJS)
	$(CC) $(CFLAGS) -o $@ $^ $(LDLIBS)

$(BUILD)/test_mt.o: tests/test_mt.c tests/test_util.h src/sched.h src/channel.h | $(BUILD)
	$(CC) $(CFLAGS) -c -o $@ $<

$(BUILD)/test_mt: $(BUILD)/test_mt.o $(RUNTIME_OBJS)
	$(CC) $(CFLAGS) -o $@ $^ $(LDLIBS)

$(BUILD)/test_sched.o: tests/test_sched.c tests/test_util.h src/sched.h | $(BUILD)
	$(CC) $(CFLAGS) -c -o $@ $<

$(BUILD)/test_sched: $(BUILD)/test_sched.o $(RUNTIME_OBJS)
	$(CC) $(CFLAGS) -o $@ $^ $(LDLIBS)

$(BUILD)/test_io.o: tests/test_io.c tests/test_util.h src/sched.h src/io.h | $(BUILD)
	$(CC) $(CFLAGS) -c -o $@ $<

$(BUILD)/test_io: $(BUILD)/test_io.o $(RUNTIME_OBJS)
	$(CC) $(CFLAGS) -o $@ $^ $(LDLIBS)

$(BUILD)/test_channel.o: tests/test_channel.c tests/test_util.h src/sched.h src/channel.h | $(BUILD)
	$(CC) $(CFLAGS) -c -o $@ $<

$(BUILD)/test_channel: $(BUILD)/test_channel.o $(RUNTIME_OBJS)
	$(CC) $(CFLAGS) -o $@ $^ $(LDLIBS)

$(BUILD)/echo_server.o: demo/echo_server.c src/sched.h src/io.h | $(BUILD)
	$(CC) $(CFLAGS) -c -o $@ $<

$(BUILD)/echo_server: $(BUILD)/echo_server.o $(RUNTIME_OBJS)
	$(CC) $(CFLAGS) -o $@ $^ $(LDLIBS)

$(BUILD)/chat_server.o: demo/chat_server.c src/sched.h src/io.h src/channel.h | $(BUILD)
	$(CC) $(CFLAGS) -c -o $@ $<

$(BUILD)/chat_server: $(BUILD)/chat_server.o $(RUNTIME_OBJS)
	$(CC) $(CFLAGS) -o $@ $^ $(LDLIBS)

$(BUILD)/bench_switch.o: bench/bench_switch.c src/coro.h src/sched.h | $(BUILD)
	$(CC) $(CFLAGS) -c -o $@ $<

$(BUILD)/bench_switch: $(BUILD)/bench_switch.o $(RUNTIME_OBJS)
	$(CC) $(CFLAGS) -o $@ $^ $(LDLIBS)

bench: $(BUILD)/bench_switch
	@./$(BUILD)/bench_switch

$(BUILD):
	mkdir -p $(BUILD)

TESTS = $(BUILD)/test_sched $(BUILD)/test_io $(BUILD)/test_channel $(BUILD)/test_timer

# The loop keeps going after a failure so you see all of them, but the
# target still has to exit non-zero or CI would stay green with a broken suite.
test: $(TESTS) $(BUILD)/test_mt
	@fail=0; \
	for t in $(TESTS); do \
	    echo "---- $$t"; ./$$t || { fail=1; echo "*** $$t FAILED"; }; echo ""; \
	done; \
	for w in 2 4; do \
	    echo "---- test_mt with $$w workers"; \
	    CORO_WORKERS=$$w ./$(BUILD)/test_mt || { fail=1; echo "*** FAILED"; }; echo ""; \
	done; \
	if [ $$fail -ne 0 ]; then echo "TESTS FAILED"; exit 1; fi; echo "ALL TESTS PASSED"

demo: $(BUILD)/echo_server
	@echo "Starting echo server on port 9000."
	@./$(BUILD)/echo_server 9000

chat: $(BUILD)/chat_server
	@echo "Starting chat server on port 9001."
	@./$(BUILD)/chat_server 9001

clean:
	rm -rf $(BUILD)