CC = gcc
CFLAGS = -Wall -Wextra -O2 -g -std=c11 -Isrc
ASFLAGS = -g

BUILD = build

RUNTIME_OBJS = $(BUILD)/coro.o $(BUILD)/coro_switch.o $(BUILD)/sched.o $(BUILD)/io.o $(BUILD)/channel.o

BINS = $(BUILD)/test_sched $(BUILD)/test_io $(BUILD)/test_channel $(BUILD)/echo_server $(BUILD)/chat_server

.PHONY: all test demo chat clean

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

$(BUILD)/test_sched.o: tests/test_sched.c src/sched.h | $(BUILD)
	$(CC) $(CFLAGS) -c -o $@ $<

$(BUILD)/test_sched: $(BUILD)/test_sched.o $(RUNTIME_OBJS)
	$(CC) $(CFLAGS) -o $@ $^

$(BUILD)/test_io.o: tests/test_io.c src/sched.h src/io.h | $(BUILD)
	$(CC) $(CFLAGS) -c -o $@ $<

$(BUILD)/test_io: $(BUILD)/test_io.o $(RUNTIME_OBJS)
	$(CC) $(CFLAGS) -o $@ $^

$(BUILD)/test_channel.o: tests/test_channel.c src/sched.h src/channel.h | $(BUILD)
	$(CC) $(CFLAGS) -c -o $@ $<

$(BUILD)/test_channel: $(BUILD)/test_channel.o $(RUNTIME_OBJS)
	$(CC) $(CFLAGS) -o $@ $^

$(BUILD)/echo_server.o: demo/echo_server.c src/sched.h src/io.h | $(BUILD)
	$(CC) $(CFLAGS) -c -o $@ $<

$(BUILD)/echo_server: $(BUILD)/echo_server.o $(RUNTIME_OBJS)
	$(CC) $(CFLAGS) -o $@ $^

$(BUILD)/chat_server.o: demo/chat_server.c src/sched.h src/io.h src/channel.h | $(BUILD)
	$(CC) $(CFLAGS) -c -o $@ $<

$(BUILD)/chat_server: $(BUILD)/chat_server.o $(RUNTIME_OBJS)
	$(CC) $(CFLAGS) -o $@ $^

$(BUILD):
	mkdir -p $(BUILD)

test: $(BUILD)/test_sched $(BUILD)/test_io $(BUILD)/test_channel
	@echo "=== Phase 2: scheduler ==="
	@./$(BUILD)/test_sched
	@echo ""
	@echo "=== Phase 3: async I/O ==="
	@./$(BUILD)/test_io
	@echo ""
	@echo "=== Phase 5: channels ==="
	@./$(BUILD)/test_channel

demo: $(BUILD)/echo_server
	@echo "Starting echo server on port 9000."
	@./$(BUILD)/echo_server 9000

chat: $(BUILD)/chat_server
	@echo "Starting chat server on port 9001."
	@./$(BUILD)/chat_server 9001

clean:
	rm -rf $(BUILD)