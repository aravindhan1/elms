CC	= gcc
CFLAGS	= -g -Wall -Wextra -Werror

all: uptime meminfo cpu

uptime: uptime.c
	$(CC) $(CFLAGS) -o $@ $<

meminfo: meminfo.c
	$(CC) $(CFLAGS) -o $@ $<

cpu: cpu.c
	$(CC) $(CFLAGS) -o $@ $<

clean:
	rm -f uptime
	rm -f meminfo
	rm -f cpu

.PHONY: all clean
