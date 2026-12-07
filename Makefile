CROSS_COMPILE ?=
CC     = $(CROSS_COMPILE)gcc
AR     = $(CROSS_COMPILE)ar
BUILD ?= build
OPT   ?=
SAN   ?= -fsanitize=address,undefined -fno-omit-frame-pointer
INCS   = -Icore/system -Icore/network -Icore/process -Icore/service -Icore/json -Icommunication -Iagent
CFLAGS = -g $(OPT) -Wall -Wextra -Werror -std=gnu11 $(INCS)

vpath %.c core/system core/network core/process core/service core/json communication agent controller tools
HDRS = $(wildcard core/*/*.h communication/*.h agent/*.h)

COMM_SRC  = communication/elms_proto.c communication/elms_conn.c communication/elms_loop.c \
            communication/elms_server.c communication/elms_link.c
JSON_SRC  = core/json/elms_json.c
AGENT_SRC = agent/elms_agent.c agent/elms_config.c
BACK_SRC  = core/system/elms_system.c core/network/elms_network.c \
            core/process/elms_process.c core/service/elms_service.c

LIBS_A = $(BUILD)/libelms_comm.a $(BUILD)/libelms_json.a $(BUILD)/libelms_process.a \
         $(BUILD)/libelms_network.a $(BUILD)/libelms_system.a
LDLIBS = -L$(BUILD) -lelms_comm -lelms_json -lelms_process -lelms_network -lelms_system -lm

TOOLS     = sysmon netmon appmon svctl framedump servdemo elmsping elmsprobe
TOOL_BINS = $(addprefix $(BUILD)/,$(TOOLS))
TESTS     = test_proto fuzz_proto test_conn fuzz_conn test_loop test_server test_link \
            test_json fuzz_json test_config test_agent
TEST_BINS = $(addprefix $(BUILD)/,$(TESTS))

.PHONY: all agent cli tools test clean
all: agent cli tools
agent: $(BUILD)/elms-agent
cli: $(BUILD)/elms-cli
tools: $(TOOL_BINS)

$(BUILD):
	mkdir -p $@

$(BUILD)/%.o: %.c $(HDRS) | $(BUILD)
	$(CC) $(CFLAGS) -c -o $@ $<

$(BUILD)/libelms_system.a: $(BUILD)/elms_system.o
	rm -f $@; $(AR) rcs $@ $^
$(BUILD)/libelms_network.a: $(BUILD)/elms_network.o
	rm -f $@; $(AR) rcs $@ $^
$(BUILD)/libelms_process.a: $(BUILD)/elms_process.o $(BUILD)/elms_service.o
	rm -f $@; $(AR) rcs $@ $^
$(BUILD)/libelms_json.a: $(BUILD)/elms_json.o
	rm -f $@; $(AR) rcs $@ $^
$(BUILD)/libelms_comm.a: $(BUILD)/elms_proto.o $(BUILD)/elms_conn.o $(BUILD)/elms_loop.o \
                         $(BUILD)/elms_server.o $(BUILD)/elms_link.o
	rm -f $@; $(AR) rcs $@ $^

$(BUILD)/elms-agent: $(BUILD)/agent_main.o $(BUILD)/elms_agent.o $(BUILD)/elms_config.o $(LIBS_A)
	$(CC) $(CFLAGS) -o $@ $(filter %.o,$^) $(LDLIBS)
$(BUILD)/elms-cli: $(BUILD)/elms-cli.o $(LIBS_A)
	$(CC) $(CFLAGS) -o $@ $< $(LDLIBS)
$(TOOL_BINS): $(BUILD)/%: $(BUILD)/%.o $(LIBS_A)
	$(CC) $(CFLAGS) -o $@ $< $(LDLIBS)

T = $(CC) $(CFLAGS) $(SAN) -o $@
$(BUILD)/test_proto: tests/unit/test_proto.c communication/elms_proto.c $(HDRS) | $(BUILD)
	$(T) tests/unit/test_proto.c communication/elms_proto.c
$(BUILD)/fuzz_proto: tests/stress/fuzz_proto.c communication/elms_proto.c $(HDRS) | $(BUILD)
	$(T) tests/stress/fuzz_proto.c communication/elms_proto.c
$(BUILD)/test_conn: tests/unit/test_conn.c communication/elms_conn.c communication/elms_proto.c $(HDRS) | $(BUILD)
	$(T) tests/unit/test_conn.c communication/elms_conn.c communication/elms_proto.c
$(BUILD)/fuzz_conn: tests/stress/fuzz_conn.c communication/elms_conn.c communication/elms_proto.c $(HDRS) | $(BUILD)
	$(T) tests/stress/fuzz_conn.c communication/elms_conn.c communication/elms_proto.c
$(BUILD)/test_loop: tests/unit/test_loop.c communication/elms_loop.c $(HDRS) | $(BUILD)
	$(T) tests/unit/test_loop.c communication/elms_loop.c
$(BUILD)/test_server: tests/unit/test_server.c $(COMM_SRC) $(HDRS) | $(BUILD)
	$(T) tests/unit/test_server.c $(COMM_SRC)
$(BUILD)/test_link: tests/unit/test_link.c $(COMM_SRC) $(HDRS) | $(BUILD)
	$(T) tests/unit/test_link.c $(COMM_SRC)
$(BUILD)/test_json: tests/unit/test_json.c $(JSON_SRC) $(HDRS) | $(BUILD)
	$(T) tests/unit/test_json.c $(JSON_SRC) -lm
$(BUILD)/fuzz_json: tests/stress/fuzz_json.c $(JSON_SRC) $(HDRS) | $(BUILD)
	$(T) tests/stress/fuzz_json.c $(JSON_SRC) -lm
$(BUILD)/test_config: tests/unit/test_config.c agent/elms_config.c $(HDRS) | $(BUILD)
	$(T) tests/unit/test_config.c agent/elms_config.c -lm
$(BUILD)/test_agent: tests/unit/test_agent.c $(AGENT_SRC) $(COMM_SRC) $(JSON_SRC) $(BACK_SRC) $(HDRS) | $(BUILD)
	$(T) tests/unit/test_agent.c $(AGENT_SRC) $(COMM_SRC) $(JSON_SRC) $(BACK_SRC) -lm

test: $(TEST_BINS)
	$(BUILD)/test_proto
	$(BUILD)/fuzz_proto 200000 1
	$(BUILD)/test_conn
	$(BUILD)/fuzz_conn 20000 1
	$(BUILD)/test_loop
	$(BUILD)/test_server
	$(BUILD)/test_link
	$(BUILD)/test_json
	$(BUILD)/fuzz_json 100000 1
	$(BUILD)/test_config
	$(BUILD)/test_agent

clean:
	rm -rf $(BUILD)
