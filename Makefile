CC       = gcc
AR       = ar
CFLAGS   = -g -Wall -Wextra -Werror -std=gnu11 -Icore/system -Icore/network -Icore/process -Icore/service -Icommunication
SAN      = -fsanitize=address,undefined -fno-omit-frame-pointer

BUILD    = build

LIB_SYS  = $(BUILD)/libelms_system.a
LIB_NET  = $(BUILD)/libelms_network.a
LIB_PROC = $(BUILD)/libelms_process.a
LIB_COMM = $(BUILD)/libelms_comm.a

all: $(LIB_SYS) $(LIB_NET) $(LIB_PROC) $(LIB_COMM) $(BUILD)/sysmon $(BUILD)/netmon $(BUILD)/appmon $(BUILD)/pslist $(BUILD)/svctl $(BUILD)/framedump $(BUILD)/servdemo $(BUILD)/elmsping $(BUILD)/elmsprobe

$(BUILD):
	mkdir -p $(BUILD)

$(BUILD)/elms_system.o: core/system/elms_system.c core/system/elms_system.h | $(BUILD)
	$(CC) $(CFLAGS) -c -o $@ $<

$(BUILD)/elms_network.o: core/network/elms_network.c core/network/elms_network.h | $(BUILD)
	$(CC) $(CFLAGS) -c -o $@ $<

$(BUILD)/elms_process.o: core/process/elms_process.c core/process/elms_process.h | $(BUILD)
	$(CC) $(CFLAGS) -c -o $@ $<

$(BUILD)/elms_service.o: core/service/elms_service.c core/service/elms_service.h | $(BUILD)
	$(CC) $(CFLAGS) -c -o $@ $<

COMM_SRC = communication/elms_proto.c communication/elms_conn.c \
           communication/elms_loop.c communication/elms_server.c communication/elms_link.c
COMM_HDR = communication/elms_proto.h communication/elms_conn.h \
           communication/elms_loop.h communication/elms_server.h \
           communication/elms_time.h communication/elms_link.h

$(BUILD)/elms_proto.o: communication/elms_proto.c communication/elms_proto.h | $(BUILD)
	$(CC) $(CFLAGS) -c -o $@ $<

$(BUILD)/elms_conn.o: communication/elms_conn.c $(COMM_HDR) | $(BUILD)
	$(CC) $(CFLAGS) -c -o $@ $<

$(BUILD)/elms_loop.o: communication/elms_loop.c $(COMM_HDR) | $(BUILD)
	$(CC) $(CFLAGS) -c -o $@ $<

$(BUILD)/elms_server.o: communication/elms_server.c $(COMM_HDR) | $(BUILD)
	$(CC) $(CFLAGS) -c -o $@ $<

$(BUILD)/elms_link.o: communication/elms_link.c $(COMM_HDR) | $(BUILD)
	$(CC) $(CFLAGS) -c -o $@ $<

$(LIB_COMM): $(BUILD)/elms_proto.o $(BUILD)/elms_conn.o \
             $(BUILD)/elms_loop.o $(BUILD)/elms_server.o $(BUILD)/elms_link.o
	$(AR) rcs $@ $^

$(BUILD)/framedump: tools/framedump.c $(LIB_COMM)
	$(CC) $(CFLAGS) -o $@ tools/framedump.c -L$(BUILD) -lelms_comm

$(BUILD)/servdemo: tools/servdemo.c $(LIB_COMM)
	$(CC) $(CFLAGS) -o $@ tools/servdemo.c -L$(BUILD) -lelms_comm

$(BUILD)/elmsping: tools/elmsping.c $(LIB_COMM)
	$(CC) $(CFLAGS) -o $@ tools/elmsping.c -L$(BUILD) -lelms_comm

$(BUILD)/elmsprobe: tools/elmsprobe.c $(LIB_COMM)
	$(CC) $(CFLAGS) -o $@ tools/elmsprobe.c -L$(BUILD) -lelms_comm

$(BUILD)/test_proto: tests/unit/test_proto.c communication/elms_proto.c communication/elms_proto.h | $(BUILD)
	$(CC) $(CFLAGS) $(SAN) -o $@ tests/unit/test_proto.c communication/elms_proto.c

$(BUILD)/fuzz_proto: tests/stress/fuzz_proto.c communication/elms_proto.c communication/elms_proto.h | $(BUILD)
	$(CC) $(CFLAGS) $(SAN) -o $@ tests/stress/fuzz_proto.c communication/elms_proto.c

$(BUILD)/test_conn: tests/unit/test_conn.c communication/elms_conn.c communication/elms_proto.c $(COMM_HDR) | $(BUILD)
	$(CC) $(CFLAGS) $(SAN) -o $@ tests/unit/test_conn.c communication/elms_conn.c communication/elms_proto.c

$(BUILD)/fuzz_conn: tests/stress/fuzz_conn.c communication/elms_conn.c communication/elms_proto.c $(COMM_HDR) | $(BUILD)
	$(CC) $(CFLAGS) $(SAN) -o $@ tests/stress/fuzz_conn.c communication/elms_conn.c communication/elms_proto.c

$(BUILD)/test_loop: tests/unit/test_loop.c communication/elms_loop.c $(COMM_HDR) | $(BUILD)
	$(CC) $(CFLAGS) $(SAN) -o $@ tests/unit/test_loop.c communication/elms_loop.c

$(BUILD)/test_server: tests/unit/test_server.c $(COMM_SRC) $(COMM_HDR) | $(BUILD)
	$(CC) $(CFLAGS) $(SAN) -o $@ tests/unit/test_server.c $(COMM_SRC)

$(BUILD)/test_link: tests/unit/test_link.c $(COMM_SRC) $(COMM_HDR) | $(BUILD)
	$(CC) $(CFLAGS) $(SAN) -o $@ tests/unit/test_link.c $(COMM_SRC)

test: $(BUILD)/test_proto $(BUILD)/fuzz_proto $(BUILD)/test_conn \
      $(BUILD)/fuzz_conn $(BUILD)/test_loop $(BUILD)/test_server $(BUILD)/test_link
	$(BUILD)/test_proto
	$(BUILD)/fuzz_proto 200000 1
	$(BUILD)/test_conn
	$(BUILD)/fuzz_conn 20000
	$(BUILD)/test_loop
	$(BUILD)/test_server
	$(BUILD)/test_link

clean:
	rm -rf $(BUILD)

.PHONY: all clean test
