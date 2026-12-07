CC       = gcc
AR       = ar
CFLAGS   = -g -Wall -Wextra -Werror -std=gnu11 -Icore/system -Icore/network -Icore/process -Icore/service -Icommunication
SAN      = -fsanitize=address,undefined -fno-omit-frame-pointer

BUILD    = build

LIB_SYS  = $(BUILD)/libelms_system.a
LIB_NET  = $(BUILD)/libelms_network.a
LIB_PROC = $(BUILD)/libelms_process.a
LIB_COMM = $(BUILD)/libelms_comm.a

all: $(LIB_SYS) $(LIB_NET) $(LIB_PROC) $(LIB_COMM) $(BUILD)/sysmon $(BUILD)/netmon $(BUILD)/appmon $(BUILD)/pslist $(BUILD)/svctl $(BUILD)/framedump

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

$(BUILD)/elms_proto.o: communication/elms_proto.c communication/elms_proto.h | $(BUILD)
	$(CC) $(CFLAGS) -c -o $@ $<

$(BUILD)/elms_conn.o: communication/elms_conn.c communication/elms_conn.h communication/elms_proto.h | $(BUILD)
	$(CC) $(CFLAGS) -c -o $@ $<

$(LIB_SYS): $(BUILD)/elms_system.o
	$(AR) rcs $@ $^

$(LIB_NET): $(BUILD)/elms_network.o
	$(AR) rcs $@ $^

$(LIB_PROC): $(BUILD)/elms_process.o $(BUILD)/elms_service.o
	$(AR) rcs $@ $^

$(LIB_COMM): $(BUILD)/elms_proto.o $(BUILD)/elms_conn.o
	$(AR) rcs $@ $^

$(BUILD)/sysmon: tools/sysmon.c $(LIB_SYS)
	$(CC) $(CFLAGS) -o $@ tools/sysmon.c -L$(BUILD) -lelms_system

$(BUILD)/netmon: tools/netmon.c $(LIB_NET)
	$(CC) $(CFLAGS) -o $@ tools/netmon.c -L$(BUILD) -lelms_network

$(BUILD)/appmon: tools/appmon.c $(LIB_PROC)
	$(CC) $(CFLAGS) -o $@ tools/appmon.c -L$(BUILD) -lelms_process

$(BUILD)/pslist: tools/pslist.c $(LIB_PROC)
	$(CC) $(CFLAGS) -o $@ tools/pslist.c -L$(BUILD) -lelms_process

$(BUILD)/svctl: tools/svctl.c $(LIB_PROC)
	$(CC) $(CFLAGS) -o $@ tools/svctl.c -L$(BUILD) -lelms_process

$(BUILD)/framedump: tools/framedump.c $(LIB_COMM)
	$(CC) $(CFLAGS) -o $@ tools/framedump.c -L$(BUILD) -lelms_comm

$(BUILD)/test_proto: tests/unit/test_proto.c communication/elms_proto.c
	$(CC) $(CFLAGS) $(SAN) -o $@ tests/unit/test_proto.c communication/elms_proto.c

$(BUILD)/fuzz_proto: tests/stress/fuzz_proto.c communication/elms_proto.c
	$(CC) $(CFLAGS) $(SAN) -o $@ tests/stress/fuzz_proto.c communication/elms_proto.c

$(BUILD)/test_conn: tests/unit/test_conn.c communication/elms_conn.c communication/elms_proto.c
	$(CC) $(CFLAGS) $(SAN) -o $@ tests/unit/test_conn.c communication/elms_conn.c communication/elms_proto.c

$(BUILD)/fuzz_conn: tests/stress/fuzz_conn.c communication/elms_conn.c communication/elms_proto.c | $(BUILD)
	$(CC) $(CFLAGS) $(SAN) -o $@ tests/stress/fuzz_conn.c communication/elms_conn.c communication/elms_proto.c

test: $(BUILD)/test_proto $(BUILD)/fuzz_proto $(BUILD)/test_conn
	$(BUILD)/fuzz_conn 20000
	./$(BUILD)/test_proto
	./$(BUILD)/fuzz_proto
	./$(BUILD)/test_conn
	$(BUILD)/fuzz_conn 20000

clean:
	rm -rf $(BUILD)

.PHONY: all clean test