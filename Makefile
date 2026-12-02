CC      = gcc
AR      = ar
CFLAGS  = -g -Wall -Wextra -Werror -std=gnu11 -Icore/system -Icore/network
BUILD   = build

LIB_SYS = $(BUILD)/libelms_system.a
LIB_NET = $(BUILD)/libelms_network.a

all: $(LIB_SYS) $(LIB_NET) $(BUILD)/sysmon $(BUILD)/netmon

$(BUILD):
	mkdir -p $(BUILD)

$(BUILD)/elms_system.o: core/system/elms_system.c core/system/elms_system.h | $(BUILD)
	$(CC) $(CFLAGS) -c -o $@ $<

$(BUILD)/elms_network.o: core/network/elms_network.c core/network/elms_network.h | $(BUILD)
	$(CC) $(CFLAGS) -c -o $@ $<

$(LIB_SYS): $(BUILD)/elms_system.o
	$(AR) rcs $@ $^

$(LIB_NET): $(BUILD)/elms_network.o
	$(AR) rcs $@ $^

$(BUILD)/sysmon: tools/sysmon.c $(LIB_SYS)
	$(CC) $(CFLAGS) -o $@ tools/sysmon.c -L$(BUILD) -lelms_system

$(BUILD)/netmon: tools/netmon.c $(LIB_NET)
	$(CC) $(CFLAGS) -o $@ tools/netmon.c -L$(BUILD) -lelms_network

clean:
	rm -rf $(BUILD)

.PHONY: all clean