#!/usr/bin/env bash
set -u
B="${1:-build}"
SUITES="test_proto fuzz_proto:50000,1 test_conn fuzz_conn:5000,1 test_loop test_server test_link
test_json fuzz_json:50000,1 test_config test_auth test_audit test_tls test_helper test_agent
test_roles test_hist test_fault test_recovery test_diag test_cliutil test_req test_cfg7
test_hcall test_notify test_fleetconf fuzz_s7:50000,1"
fail=0; total=0
printf '%-16s %-8s %s\n' SUITE RESULT DETAIL
for s in $SUITES; do
    name="${s%%:*}"; args=""; [ "$s" != "$name" ] && args="${s#*:}" && args="${args//,/ }"
    total=$((total + 1))
    if [ ! -x "$B/$name" ]; then
        printf '%-16s %-8s %s\n' "$name" MISSING "not built"
        fail=$((fail + 1))
        continue
    fi
    out="$(timeout 600 "$B/$name" $args 2>&1)"; rc=$?
    last="$(printf '%s\n' "$out" | tail -1)"
    if [ $rc -eq 0 ]; then
        printf '%-16s %-8s %s\n' "$name" ok "$last"
    else
        printf '%-16s %-8s %s\n' "$name" FAIL "rc=$rc: $last"
        fail=$((fail + 1))
    fi
done
[ -x "$B/fuzz_s7" ] && ! "$B/fuzz_s7" --regress tests/regress >/dev/null 2>&1 && { echo "regression corpus FAILED"; fail=$((fail + 1)); }
echo "$((total - fail))/$total suites passed"
[ $fail -eq 0 ]
