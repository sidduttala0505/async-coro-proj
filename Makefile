CC = gcc
# -iquote rather than -I: src/sched.h would otherwise shadow the system
# <sched.h> that pthread.h pulls in.
CFLAGS = -Wall -Wextra -O2 -g -std=c11 -iquote src -iquote tests
LDLIBS = -lpthread
BUILD = build

ifdef ASAN
CFLAGS  += -fsanitize=address -fno-omit-frame-pointer
LDFLAGS += -fsanitize=address
endif

RUNTIME = $(BUILD)/coro.o $(BUILD)/coro_switch.o $(BUILD)/sched.o \
          $(BUILD)/io.o $(BUILD)/channel.o $(BUILD)/timer.o

TESTS = $(BUILD)/test_sched $(BUILD)/test_channel $(BUILD)/test_io \
        $(BUILD)/test_timer $(BUILD)/test_mt
DEMOS = $(BUILD)/echo_server $(BUILD)/chat_server
BENCH = $(BUILD)/bench_switch $(BUILD)/loadgen $(BUILD)/echo_coro \
        $(BUILD)/baseline_threads

.PHONY: all test bench benchnet demo chat clean
all: $(TESTS) $(DEMOS)

$(BUILD):
	mkdir -p $(BUILD)

$(BUILD)/%.o: src/%.c | $(BUILD)
	$(CC) $(CFLAGS) -c -o $@ $<

$(BUILD)/coro_switch.o: src/coro_switch.S | $(BUILD)
	$(CC) -g -c -o $@ $<

$(BUILD)/test_%: tests/test_%.c $(RUNTIME) | $(BUILD)
	$(CC) $(CFLAGS) $(LDFLAGS) -o $@ $< $(RUNTIME) $(LDLIBS)

$(BUILD)/%: demo/%.c $(RUNTIME) | $(BUILD)
	$(CC) $(CFLAGS) $(LDFLAGS) -o $@ $< $(RUNTIME) $(LDLIBS)

$(BUILD)/%: bench/%.c $(RUNTIME) | $(BUILD)
	$(CC) $(CFLAGS) $(LDFLAGS) -iquote bench -o $@ $< $(RUNTIME) $(LDLIBS)

test: $(TESTS)
	@fail=0; \
	for t in $(TESTS); do \
	    echo "---- $$t"; ./$$t || { fail=1; echo "*** $$t FAILED"; }; echo ""; \
	done; \
	for w in 2 4; do \
	    echo "---- test_mt with $$w workers"; \
	    CORO_WORKERS=$$w ./$(BUILD)/test_mt || { fail=1; echo "*** FAILED"; }; echo ""; \
	done; \
	if [ $$fail -ne 0 ]; then echo "TESTS FAILED"; exit 1; fi; echo "ALL TESTS PASSED"

bench: $(BUILD)/bench_switch
	@./$(BUILD)/bench_switch

benchnet: $(BENCH)
	@BUILD=$(BUILD) bench/run_bench.sh

demo: $(BUILD)/echo_server
	@./$(BUILD)/echo_server 9000

chat: $(BUILD)/chat_server
	@./$(BUILD)/chat_server 9001

clean:
	rm -rf $(BUILD)
