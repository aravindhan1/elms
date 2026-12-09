CROSS_COMPILE ?=
CC     = $(CROSS_COMPILE)gcc
AR     = $(CROSS_COMPILE)ar
BUILD ?= build
OPT   ?=
SAN   ?= -fsanitize=address,undefined -fno-omit-frame-pointer

# ---- Layer-isolated include paths ----
SHARED_INCS = -Ishared/proto -Ishared/transport -Ishared/json -Ishared/diag -Ishared/util
DEVICE_INCS = $(SHARED_INCS) -Idevice/agent -Idevice/server \
              $(addprefix -Idevice/core/,auth fault history mgmt network notify process recovery roles service system)
HOST_INCS   = $(SHARED_INCS) -Ihost/cli -Ihost/client -Ihost/ssh
ALL_INCS    = $(DEVICE_INCS) $(HOST_INCS)

BASE_CFLAGS = -g $(OPT) -Wall -Wextra -Werror -std=gnu11
CFLAGS      = $(BASE_CFLAGS) $(ALL_INCS)

# ---- Headers ----
SHARED_HDRS = $(wildcard shared/*/*.h)
DEVICE_HDRS = $(wildcard device/*/*.h device/core/*/*.h)
HOST_HDRS   = $(wildcard host/*/*.h)
HDRS        = $(SHARED_HDRS) $(DEVICE_HDRS) $(HOST_HDRS)

# ---- Shared sources ----
PROTO_SRC     = shared/proto/elms_proto.c
TRANSPORT_SRC = shared/transport/elms_conn.c shared/transport/elms_tls.c
JSON_SRC      = shared/json/elms_json.c
DIAG_SRC      = shared/diag/elms_diag.c
DURATION_SRC  = shared/util/elms_duration.c
SHARED_SRC    = $(PROTO_SRC) $(TRANSPORT_SRC) $(JSON_SRC) $(DIAG_SRC) $(DURATION_SRC)

# ---- Device sources ----
SERVER_SRC    = device/server/elms_loop.c device/server/elms_server.c
SYS_SRC       = device/core/system/elms_system.c
NET_SRC       = device/core/network/elms_network.c
PROC_SRC      = device/core/process/elms_process.c device/core/service/elms_service.c
MGMT_SRC      = device/core/notify/elms_notify.c device/core/history/elms_hist.c \
                device/core/roles/elms_roles.c device/core/fault/elms_fault.c \
                device/core/recovery/elms_recovery.c device/core/mgmt/elms_req.c
AUTH_SRC      = device/core/auth/elms_auth.c
AGENT_LIB_SRC = device/agent/elms_agent.c device/agent/elms_config.c \
                device/agent/elms_audit.c device/agent/elms_hcall.c $(AUTH_SRC)

# ---- Host sources ----
CLIENT_SRC    = host/client/elms_link.c
CLI_SRC       = host/cli/elms-cli.c host/cli/fleetconf.c host/ssh/elms_ssh.c

# ---- Object files ----
obj = $(patsubst %.c,$(BUILD)/obj/%.o,$(1))

SHARED_OBJS = $(call obj,$(SHARED_SRC))
SERVER_OBJS = $(call obj,$(SERVER_SRC))
SYS_OBJS    = $(call obj,$(SYS_SRC))
NET_OBJS    = $(call obj,$(NET_SRC))
PROC_OBJS   = $(call obj,$(PROC_SRC))
MGMT_OBJS   = $(call obj,$(MGMT_SRC))
AGENT_OBJS  = $(call obj,device/agent/agent_main.c $(AGENT_LIB_SRC))
HELPER_OBJS = $(call obj,device/helper/elms_helper.c device/agent/elms_config.c device/agent/elms_audit.c)
CLIENT_OBJS = $(call obj,$(CLIENT_SRC))
CLI_OBJS    = $(call obj,$(CLI_SRC))

# ---- Static libraries ----
SHARED_LIB    = $(BUILD)/libelms_shared.a
DEVICE_LIBS_A = $(BUILD)/libelms_server.a $(BUILD)/libelms_mgmt.a \
                $(BUILD)/libelms_process.a $(BUILD)/libelms_network.a $(BUILD)/libelms_system.a
HOST_LIBS_A   = $(BUILD)/libelms_client.a

LDLIBS_SYS    = -lssl -lcrypto -lm

# ---- Executables & test suites ----
TOOLS     = sysmon netmon appmon svctl framedump servdemo elmsping elmsprobe
TOOL_BINS = $(addprefix $(BUILD)/,$(TOOLS))
S7_TESTS  = test_roles test_hist test_fault test_recovery test_diag test_cliutil test_req
TESTS     = test_proto fuzz_proto test_conn fuzz_conn test_loop test_server test_link \
            test_json fuzz_json test_config test_auth test_audit test_tls test_helper test_agent \
            $(S7_TESTS) test_cfg7 test_hcall test_notify test_fleetconf fuzz_s7
TEST_BINS = $(addprefix $(BUILD)/,$(TESTS))

.PHONY: all device host agent cli helper tools test clean
all: device host tools
device: agent helper
host: cli
agent: $(BUILD)/elms-agent
helper: $(BUILD)/elms-helper
cli: $(BUILD)/elms-cli
tools: $(TOOL_BINS)

$(BUILD):
	mkdir -p $@

# ---- Layer-isolated compilation rules ----
$(BUILD)/obj/shared/%.o: shared/%.c $(SHARED_HDRS)
	@mkdir -p $(dir $@)
	$(CC) $(BASE_CFLAGS) $(SHARED_INCS) -c -o $@ $<

$(BUILD)/obj/device/%.o: device/%.c $(SHARED_HDRS) $(DEVICE_HDRS)
	@mkdir -p $(dir $@)
	$(CC) $(BASE_CFLAGS) $(DEVICE_INCS) -c -o $@ $<

$(BUILD)/obj/host/%.o: host/%.c $(SHARED_HDRS) $(HOST_HDRS)
	@mkdir -p $(dir $@)
	$(CC) $(BASE_CFLAGS) $(HOST_INCS) -c -o $@ $<

$(BUILD)/obj/tools/%.o: tools/%.c $(HDRS)
	@mkdir -p $(dir $@)
	$(CC) $(BASE_CFLAGS) $(ALL_INCS) -c -o $@ $<

# ---- Archive rules ----
$(SHARED_LIB): $(SHARED_OBJS) | $(BUILD)
	rm -f $@; $(AR) rcs $@ $^

$(BUILD)/libelms_system.a: $(SYS_OBJS) | $(BUILD)
	rm -f $@; $(AR) rcs $@ $^
$(BUILD)/libelms_network.a: $(NET_OBJS) | $(BUILD)
	rm -f $@; $(AR) rcs $@ $^
$(BUILD)/libelms_process.a: $(PROC_OBJS) | $(BUILD)
	rm -f $@; $(AR) rcs $@ $^
$(BUILD)/libelms_mgmt.a: $(MGMT_OBJS) | $(BUILD)
	rm -f $@; $(AR) rcs $@ $^
$(BUILD)/libelms_server.a: $(SERVER_OBJS) | $(BUILD)
	rm -f $@; $(AR) rcs $@ $^
$(BUILD)/libelms_client.a: $(CLIENT_OBJS) | $(BUILD)
	rm -f $@; $(AR) rcs $@ $^

# ---- Binaries ----
$(BUILD)/elms-agent: $(AGENT_OBJS) $(DEVICE_LIBS_A) $(SHARED_LIB)
	$(CC) $(BASE_CFLAGS) -o $@ $(AGENT_OBJS) \
	  -L$(BUILD) -lelms_server -lelms_mgmt -lelms_process -lelms_network -lelms_system -lelms_shared \
	  $(LDLIBS_SYS)

$(BUILD)/elms-helper: $(HELPER_OBJS) $(BUILD)/libelms_process.a $(SHARED_LIB)
	$(CC) $(BASE_CFLAGS) -o $@ $(HELPER_OBJS) \
	  -L$(BUILD) -lelms_process -lelms_shared $(LDLIBS_SYS)

$(BUILD)/elms-cli: $(CLI_OBJS) $(HOST_LIBS_A) $(SHARED_LIB)
	$(CC) $(BASE_CFLAGS) -o $@ $(CLI_OBJS) \
	  -L$(BUILD) -lelms_client -lelms_shared $(LDLIBS_SYS)

$(TOOL_BINS): $(BUILD)/%: $(BUILD)/obj/tools/%.o $(HOST_LIBS_A) $(DEVICE_LIBS_A) $(SHARED_LIB)
	$(CC) $(BASE_CFLAGS) -o $@ $< \
	  -L$(BUILD) -lelms_client -lelms_server -lelms_mgmt -lelms_process -lelms_network -lelms_system -lelms_shared \
	  $(LDLIBS_SYS)

# ---- Unit & stress test binaries ----
T = $(CC) $(CFLAGS) $(SAN) -o $@

$(BUILD)/test_proto: tests/unit/test_proto.c $(PROTO_SRC) $(HDRS) | $(BUILD)
	$(T) tests/unit/test_proto.c $(PROTO_SRC)
$(BUILD)/fuzz_proto: tests/stress/fuzz_proto.c $(PROTO_SRC) $(HDRS) | $(BUILD)
	$(T) tests/stress/fuzz_proto.c $(PROTO_SRC)
$(BUILD)/test_conn: tests/unit/test_conn.c $(TRANSPORT_SRC) $(PROTO_SRC) $(HDRS) | $(BUILD)
	$(T) tests/unit/test_conn.c $(TRANSPORT_SRC) $(PROTO_SRC) -lssl -lcrypto
$(BUILD)/fuzz_conn: tests/stress/fuzz_conn.c $(TRANSPORT_SRC) $(PROTO_SRC) $(HDRS) | $(BUILD)
	$(T) tests/stress/fuzz_conn.c $(TRANSPORT_SRC) $(PROTO_SRC) -lssl -lcrypto
$(BUILD)/test_loop: tests/unit/test_loop.c device/server/elms_loop.c $(HDRS) | $(BUILD)
	$(T) tests/unit/test_loop.c device/server/elms_loop.c
$(BUILD)/test_server: tests/unit/test_server.c $(SERVER_SRC) $(TRANSPORT_SRC) $(PROTO_SRC) $(JSON_SRC) $(HDRS) | $(BUILD)
	$(T) tests/unit/test_server.c $(SERVER_SRC) $(TRANSPORT_SRC) $(PROTO_SRC) $(JSON_SRC) -lssl -lcrypto -lm
$(BUILD)/test_link: tests/unit/test_link.c $(CLIENT_SRC) $(SERVER_SRC) $(TRANSPORT_SRC) $(PROTO_SRC) $(JSON_SRC) $(HDRS) | $(BUILD)
	$(T) tests/unit/test_link.c $(CLIENT_SRC) $(SERVER_SRC) $(TRANSPORT_SRC) $(PROTO_SRC) $(JSON_SRC) -lssl -lcrypto -lm
$(BUILD)/test_json: tests/unit/test_json.c $(JSON_SRC) $(HDRS) | $(BUILD)
	$(T) tests/unit/test_json.c $(JSON_SRC) -lm
$(BUILD)/fuzz_json: tests/stress/fuzz_json.c $(JSON_SRC) $(HDRS) | $(BUILD)
	$(T) tests/stress/fuzz_json.c $(JSON_SRC) -lm
$(BUILD)/test_config: tests/unit/test_config.c device/agent/elms_config.c $(DIAG_SRC) $(HDRS) | $(BUILD)
	$(T) tests/unit/test_config.c device/agent/elms_config.c $(DIAG_SRC) -lm
$(BUILD)/test_auth: tests/unit/test_auth.c $(AUTH_SRC) device/agent/elms_config.c $(DIAG_SRC) $(HDRS) | $(BUILD)
	$(T) tests/unit/test_auth.c $(AUTH_SRC) device/agent/elms_config.c $(DIAG_SRC) -lssl -lcrypto -lm
$(BUILD)/test_audit: tests/unit/test_audit.c device/agent/elms_audit.c $(JSON_SRC) $(HDRS) | $(BUILD)
	$(T) tests/unit/test_audit.c device/agent/elms_audit.c $(JSON_SRC) -lm
$(BUILD)/test_tls: tests/unit/test_tls.c shared/transport/elms_tls.c $(HDRS) | $(BUILD)
	$(T) tests/unit/test_tls.c shared/transport/elms_tls.c -lssl -lcrypto
$(BUILD)/test_helper: tests/unit/test_helper.c device/agent/elms_config.c device/agent/elms_audit.c $(JSON_SRC) device/core/service/elms_service.c $(DIAG_SRC) $(BUILD)/elms-helper $(HDRS) | $(BUILD)
	$(T) tests/unit/test_helper.c device/agent/elms_config.c device/agent/elms_audit.c $(JSON_SRC) device/core/service/elms_service.c $(DIAG_SRC) -lssl -lcrypto -lm
$(BUILD)/test_agent: tests/unit/test_agent.c $(AGENT_LIB_SRC) $(SERVER_SRC) $(CLIENT_SRC) $(SHARED_SRC) $(SYS_SRC) $(NET_SRC) $(PROC_SRC) $(MGMT_SRC) $(HDRS) | $(BUILD)
	$(T) tests/unit/test_agent.c $(AGENT_LIB_SRC) $(SERVER_SRC) $(CLIENT_SRC) $(SHARED_SRC) $(SYS_SRC) $(NET_SRC) $(PROC_SRC) $(MGMT_SRC) -lssl -lcrypto -lm

# Section 7 suites
$(addprefix $(BUILD)/,$(S7_TESTS)): $(BUILD)/%: tests/unit/%.c $(MGMT_SRC) $(DURATION_SRC) $(DIAG_SRC) $(JSON_SRC) $(HDRS) | $(BUILD)
	$(T) $< $(MGMT_SRC) $(DURATION_SRC) $(DIAG_SRC) $(JSON_SRC) -lm
$(BUILD)/test_cfg7: tests/unit/test_cfg7.c device/agent/elms_config.c $(DIAG_SRC) $(HDRS) | $(BUILD)
	$(T) tests/unit/test_cfg7.c device/agent/elms_config.c $(DIAG_SRC) -lm

$(BUILD)/elms-helper-test: device/helper/elms_helper.c device/agent/elms_config.c device/agent/elms_audit.c $(JSON_SRC) device/core/service/elms_service.c $(DIAG_SRC) $(HDRS) | $(BUILD)
	$(T) -DELMS_DIAG_TEST device/helper/elms_helper.c device/agent/elms_config.c device/agent/elms_audit.c $(JSON_SRC) device/core/service/elms_service.c $(DIAG_SRC) -lssl -lcrypto -lm

$(BUILD)/test_hcall: tests/unit/test_hcall.c device/agent/elms_hcall.c device/server/elms_loop.c $(BUILD)/elms-helper-test $(HDRS) | $(BUILD)
	$(T) tests/unit/test_hcall.c device/agent/elms_hcall.c device/server/elms_loop.c

$(BUILD)/test_notify: tests/unit/test_notify.c device/core/notify/elms_notify.c shared/transport/elms_tls.c $(HDRS) | $(BUILD)
	$(T) tests/unit/test_notify.c device/core/notify/elms_notify.c shared/transport/elms_tls.c -lssl -lcrypto

$(BUILD)/test_fleetconf: tests/unit/test_fleetconf.c host/cli/fleetconf.c $(HDRS) | $(BUILD)
	$(T) tests/unit/test_fleetconf.c host/cli/fleetconf.c

$(BUILD)/fuzz_s7: tests/stress/fuzz_s7.c host/cli/fleetconf.c $(MGMT_SRC) $(DURATION_SRC) $(DIAG_SRC) $(JSON_SRC) $(HDRS) | $(BUILD)
	$(T) tests/stress/fuzz_s7.c host/cli/fleetconf.c $(MGMT_SRC) $(DURATION_SRC) $(DIAG_SRC) $(JSON_SRC) -lm

test-bins: all $(TEST_BINS)

test: test-bins
	scripts/run-tests.sh $(BUILD)
	$(BUILD)/fuzz_proto 200000 1
	$(BUILD)/test_conn
	$(BUILD)/fuzz_conn 20000 1
	$(BUILD)/test_loop
	$(BUILD)/test_server
	$(BUILD)/test_link
	$(BUILD)/test_json
	$(BUILD)/fuzz_json 100000 1
	$(BUILD)/test_config
	$(BUILD)/test_auth
	$(BUILD)/test_audit
	$(BUILD)/test_tls
	$(BUILD)/test_helper
	$(BUILD)/test_agent
	$(BUILD)/test_roles
	$(BUILD)/test_hist
	$(BUILD)/test_fault
	$(BUILD)/test_recovery
	$(BUILD)/test_diag
	$(BUILD)/test_cliutil
	$(BUILD)/test_req
	$(BUILD)/test_cfg7
	$(BUILD)/test_hcall
	$(BUILD)/test_notify
	$(BUILD)/test_fleetconf
	$(BUILD)/fuzz_s7 50000 1
	! strings $(BUILD)/elms-agent $(BUILD)/elms-helper | grep -q 'test-echo'

clean:
	rm -rf $(BUILD)

FUZZ_SEEDS ?= 10
fuzz: test-bins
	@for s in $$(seq 1 $(FUZZ_SEEDS)); do \
	  $(BUILD)/fuzz_proto 100000 $$s && $(BUILD)/fuzz_conn 10000 $$s && \
	  $(BUILD)/fuzz_json 50000 $$s && $(BUILD)/fuzz_s7 100000 $$s || exit 1; done

valgrind:
	$(MAKE) SAN= BUILD=build-vg test-bins
	scripts/run-valgrind.sh build-vg

it: test-bins
	for t in tests/integration/it_*.sh; do case $$t in *root*) ;; *) $$t || exit 1;; esac; done

release-check:
	@for f in build/elms-agent build/elms-helper build/aarch64/elms-agent build/aarch64/elms-helper; do \
	  [ -f $$f ] && strings $$f | grep -q 'test-echo' && { echo "test entries in $$f"; exit 1; }; done; true

check-all: test valgrind fuzz it release-check

CLANG    ?= clang
LF_FLAGS := -g -O1 -std=gnu11 -fsanitize=fuzzer,address,undefined -fno-sanitize-recover=undefined $(ALL_INCS)
S7_NAMES := tokens duration req_hist req_faults req_diag faults_load fleetconf
LF_S7_C  := tests/fuzz/lf_s7.c tests/fuzz/s7_targets.c host/cli/fleetconf.c $(MGMT_SRC) $(DURATION_SRC) $(DIAG_SRC) $(JSON_SRC)
fuzz-libfuzzer:
	@mkdir -p build/lf; i=0; for n in $(S7_NAMES); do \
	  $(CLANG) $(LF_FLAGS) -DTARGET=$$i $(LF_S7_C) -lm -o build/lf/lf_$$n || exit 1; \
	  i=$$((i+1)); done
	$(CLANG) $(LF_FLAGS) tests/fuzz/lf_proto.c $(PROTO_SRC) -o build/lf/lf_proto
	$(CLANG) $(LF_FLAGS) tests/fuzz/lf_json.c $(JSON_SRC) -o build/lf/lf_json
