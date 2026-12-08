CROSS_COMPILE ?=
CC     = $(CROSS_COMPILE)gcc
AR     = $(CROSS_COMPILE)ar
BUILD ?= build
OPT   ?=
SAN   ?= -fsanitize=address,undefined -fno-omit-frame-pointer
INCS   = -Icore/system -Icore/network -Icore/process -Icore/service -Icore/json -Icore/auth \
         -Icore/util -Icore/history -Icore/roles -Icore/fault -Icore/recovery -Icore/diag -Icore/mgmt \
         -Icommunication -Iagent -Icontroller
CFLAGS = -g $(OPT) -Wall -Wextra -Werror -std=gnu11 $(INCS)

vpath %.c core/system core/network core/process core/service core/json core/auth \
          core/util core/history core/roles core/fault core/recovery core/diag core/mgmt \
          communication agent helper controller tools
HDRS = $(wildcard core/*/*.h communication/*.h agent/*.h)

COMM_SRC  = communication/elms_proto.c communication/elms_conn.c communication/elms_loop.c \
            communication/elms_server.c communication/elms_link.c communication/elms_tls.c
JSON_SRC  = core/json/elms_json.c
AUTH_SRC  = core/auth/elms_auth.c
DIAG_SRC  = core/diag/elms_diag.c
MGMT_SRC  = core/util/elms_duration.c core/util/elms_notify.c core/history/elms_hist.c core/roles/elms_roles.c \
            core/fault/elms_fault.c core/recovery/elms_recovery.c core/diag/elms_diag.c \
            core/mgmt/elms_req.c
AGENT_SRC = agent/elms_agent.c agent/elms_config.c agent/elms_audit.c $(AUTH_SRC)
BACK_SRC  = core/system/elms_system.c core/network/elms_network.c \
            core/process/elms_process.c core/service/elms_service.c

LIBS_A = $(BUILD)/libelms_comm.a $(BUILD)/libelms_mgmt.a $(BUILD)/libelms_json.a \
         $(BUILD)/libelms_process.a $(BUILD)/libelms_network.a $(BUILD)/libelms_system.a
LDLIBS = -L$(BUILD) -lelms_comm -lelms_mgmt -lelms_json -lelms_process -lelms_network -lelms_system \
         -lssl -lcrypto -lm

TOOLS     = sysmon netmon appmon svctl framedump servdemo elmsping elmsprobe
TOOL_BINS = $(addprefix $(BUILD)/,$(TOOLS))
S7_TESTS  = test_roles test_hist test_fault test_recovery test_diag test_cliutil test_req
TESTS     = test_proto fuzz_proto test_conn fuzz_conn test_loop test_server test_link \
            test_json fuzz_json test_config test_auth test_audit test_tls test_helper test_agent \
            $(S7_TESTS) test_cfg7 test_hcall test_notify test_fleetconf fuzz_s7
TEST_BINS = $(addprefix $(BUILD)/,$(TESTS))

.PHONY: all agent cli helper tools test clean
all: agent cli helper tools
agent: $(BUILD)/elms-agent
cli: $(BUILD)/elms-cli
helper: $(BUILD)/elms-helper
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
$(BUILD)/libelms_mgmt.a: $(BUILD)/elms_duration.o $(BUILD)/elms_notify.o $(BUILD)/elms_hist.o $(BUILD)/elms_roles.o \
                         $(BUILD)/elms_fault.o $(BUILD)/elms_recovery.o $(BUILD)/elms_diag.o \
                         $(BUILD)/elms_req.o
	rm -f $@; $(AR) rcs $@ $^
$(BUILD)/libelms_comm.a: $(BUILD)/elms_proto.o $(BUILD)/elms_conn.o $(BUILD)/elms_loop.o \
                         $(BUILD)/elms_server.o $(BUILD)/elms_link.o $(BUILD)/elms_tls.o
	rm -f $@; $(AR) rcs $@ $^

$(BUILD)/elms-agent: $(BUILD)/agent_main.o $(BUILD)/elms_agent.o $(BUILD)/elms_hcall.o $(BUILD)/elms_config.o $(BUILD)/elms_audit.o $(BUILD)/elms_auth.o $(LIBS_A)
	$(CC) $(CFLAGS) -o $@ $(filter %.o,$^) $(LDLIBS)
$(BUILD)/elms-cli: $(BUILD)/elms-cli.o $(BUILD)/fleetconf.o $(LIBS_A)
	$(CC) $(CFLAGS) -o $@ $(filter %.o,$^) $(LDLIBS)
$(BUILD)/elms-helper: $(BUILD)/elms_helper.o $(BUILD)/elms_config.o $(BUILD)/elms_audit.o $(LIBS_A)
	$(CC) $(CFLAGS) -o $@ $(filter %.o,$^) $(LDLIBS)
$(TOOL_BINS): $(BUILD)/%: $(BUILD)/%.o $(LIBS_A)
	$(CC) $(CFLAGS) -o $@ $< $(LDLIBS)

T = $(CC) $(CFLAGS) $(SAN) -o $@
$(BUILD)/test_proto: tests/unit/test_proto.c communication/elms_proto.c $(HDRS) | $(BUILD)
	$(T) tests/unit/test_proto.c communication/elms_proto.c
$(BUILD)/fuzz_proto: tests/stress/fuzz_proto.c communication/elms_proto.c $(HDRS) | $(BUILD)
	$(T) tests/stress/fuzz_proto.c communication/elms_proto.c
$(BUILD)/test_conn: tests/unit/test_conn.c communication/elms_conn.c communication/elms_proto.c communication/elms_tls.c $(HDRS) | $(BUILD)
	$(T) tests/unit/test_conn.c communication/elms_conn.c communication/elms_proto.c communication/elms_tls.c -lssl -lcrypto
$(BUILD)/fuzz_conn: tests/stress/fuzz_conn.c communication/elms_conn.c communication/elms_proto.c communication/elms_tls.c $(HDRS) | $(BUILD)
	$(T) tests/stress/fuzz_conn.c communication/elms_conn.c communication/elms_proto.c communication/elms_tls.c -lssl -lcrypto
$(BUILD)/test_loop: tests/unit/test_loop.c communication/elms_loop.c $(HDRS) | $(BUILD)
	$(T) tests/unit/test_loop.c communication/elms_loop.c
$(BUILD)/test_server: tests/unit/test_server.c $(COMM_SRC) $(HDRS) | $(BUILD)
	$(T) tests/unit/test_server.c $(COMM_SRC) $(JSON_SRC) -lssl -lcrypto -lm
$(BUILD)/test_link: tests/unit/test_link.c $(COMM_SRC) $(JSON_SRC) $(HDRS) | $(BUILD)
	$(T) tests/unit/test_link.c $(COMM_SRC) $(JSON_SRC) -lssl -lcrypto -lm
$(BUILD)/test_json: tests/unit/test_json.c $(JSON_SRC) $(HDRS) | $(BUILD)
	$(T) tests/unit/test_json.c $(JSON_SRC) -lm
$(BUILD)/fuzz_json: tests/stress/fuzz_json.c $(JSON_SRC) $(HDRS) | $(BUILD)
	$(T) tests/stress/fuzz_json.c $(JSON_SRC) -lm
$(BUILD)/test_config: tests/unit/test_config.c agent/elms_config.c $(DIAG_SRC) $(HDRS) | $(BUILD)
	$(T) tests/unit/test_config.c agent/elms_config.c $(DIAG_SRC) -lm
$(BUILD)/test_auth: tests/unit/test_auth.c $(AUTH_SRC) $(HDRS) | $(BUILD)
	$(T) tests/unit/test_auth.c $(AUTH_SRC) agent/elms_config.c $(DIAG_SRC) -lssl -lcrypto -lm
$(BUILD)/test_audit: tests/unit/test_audit.c agent/elms_audit.c $(JSON_SRC) $(HDRS) | $(BUILD)
	$(T) tests/unit/test_audit.c agent/elms_audit.c $(JSON_SRC) -lm
$(BUILD)/test_tls: tests/unit/test_tls.c communication/elms_tls.c $(HDRS) | $(BUILD)
	$(T) tests/unit/test_tls.c communication/elms_tls.c -lssl -lcrypto
$(BUILD)/test_helper: tests/unit/test_helper.c agent/elms_config.c agent/elms_audit.c $(JSON_SRC) core/service/elms_service.c $(DIAG_SRC) $(BUILD)/elms-helper $(HDRS) | $(BUILD)
	$(T) tests/unit/test_helper.c agent/elms_config.c agent/elms_audit.c $(JSON_SRC) core/service/elms_service.c $(DIAG_SRC) -lssl -lcrypto -lm
$(BUILD)/test_agent: tests/unit/test_agent.c $(AGENT_SRC) agent/elms_hcall.c $(COMM_SRC) $(JSON_SRC) $(BACK_SRC) $(MGMT_SRC) $(HDRS) | $(BUILD)
	$(T) tests/unit/test_agent.c $(AGENT_SRC) agent/elms_hcall.c $(COMM_SRC) $(JSON_SRC) $(BACK_SRC) $(MGMT_SRC) -lssl -lcrypto -lm

# Section 7 suites
$(addprefix $(BUILD)/,$(S7_TESTS)): $(BUILD)/%: tests/unit/%.c $(MGMT_SRC) $(JSON_SRC) $(HDRS) | $(BUILD)
	$(T) $< $(MGMT_SRC) $(JSON_SRC) -lm
$(BUILD)/test_cfg7: tests/unit/test_cfg7.c agent/elms_config.c $(DIAG_SRC) $(HDRS) | $(BUILD)
	$(T) tests/unit/test_cfg7.c agent/elms_config.c $(DIAG_SRC) -lm

$(BUILD)/elms-helper-test: helper/elms_helper.c agent/elms_config.c agent/elms_audit.c $(JSON_SRC) core/service/elms_service.c $(DIAG_SRC) $(HDRS) | $(BUILD)
	$(T) -DELMS_DIAG_TEST helper/elms_helper.c agent/elms_config.c agent/elms_audit.c $(JSON_SRC) core/service/elms_service.c $(DIAG_SRC) -lssl -lcrypto -lm

$(BUILD)/test_hcall: tests/unit/test_hcall.c agent/elms_hcall.c communication/elms_loop.c $(BUILD)/elms-helper-test $(HDRS) | $(BUILD)
	$(T) tests/unit/test_hcall.c agent/elms_hcall.c communication/elms_loop.c

$(BUILD)/test_notify: tests/unit/test_notify.c core/util/elms_notify.c communication/elms_tls.c $(HDRS) | $(BUILD)
	$(T) tests/unit/test_notify.c core/util/elms_notify.c communication/elms_tls.c -lssl -lcrypto

$(BUILD)/test_fleetconf: tests/unit/test_fleetconf.c controller/fleetconf.c $(HDRS) | $(BUILD)
	$(T) tests/unit/test_fleetconf.c controller/fleetconf.c

$(BUILD)/fuzz_s7: tests/stress/fuzz_s7.c controller/fleetconf.c $(MGMT_SRC) $(JSON_SRC) $(HDRS) | $(BUILD)
	$(T) tests/stress/fuzz_s7.c controller/fleetconf.c $(MGMT_SRC) $(JSON_SRC) -lm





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
LF_FLAGS := -g -O1 -std=gnu11 -fsanitize=fuzzer,address,undefined -fno-sanitize-recover=undefined $(INC)
S7_NAMES := tokens duration req_hist req_faults req_diag faults_load fleetconf
LF_S7_C  := tests/fuzz/lf_s7.c tests/fuzz/s7_targets.c controller/fleetconf.c $(MGMT_SRC) $(JSON_SRC)
fuzz-libfuzzer:
	@mkdir -p build/lf; i=0; for n in $(S7_NAMES); do \
	  $(CLANG) $(LF_FLAGS) -DTARGET=$$i $(LF_S7_C) -lm -o build/lf/lf_$$n || exit 1; \
	  i=$$((i+1)); done
	$(CLANG) $(LF_FLAGS) tests/fuzz/lf_proto.c communication/elms_proto.c -o build/lf/lf_proto
	$(CLANG) $(LF_FLAGS) tests/fuzz/lf_json.c core/json/elms_json.c -o build/lf/lf_json
