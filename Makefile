CC      = gcc
AR      = ar
CFLAGS  = -g -Wall -Wextra -Werror -std=gnu11 -Icore/system
BUILD   = build
LIB_SYS = $(BUILD)/libelms_system.a

all: $(LIB_SYS) $(BUILD)/sysmon

$(BUILD):
	mkdir -p $(BUILD)

$(BUILD)/elms_system.o: core/system/elms_system.c core/system/elms_system.h | $(BUILD)
	$(CC) $(CFLAGS) -c -o $@ $<

$(LIB_SYS): $(BUILD)/elms_system.o
	$(AR) rcs $@ $^

$(BUILD)/sysmon: tools/sysmon.c $(LIB_SYS)
	$(CC) $(CFLAGS) -o $@ tools/sysmon.c -L$(BUILD) -lelms_system

clean:
	rm -rf $(BUILD)

.PHONY: all clean