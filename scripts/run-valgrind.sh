#!/usr/bin/env bash
set -u
B="${1:-build-vg}"; LOGS="$B/vg"; rm -rf "$LOGS"; mkdir -p "$LOGS"
export ELMS_TEST_SLOW=3
SUITES="test_proto test_conn test_loop test_server test_link test_json test_config test_auth test_audit
test_tls test_helper test_agent test_roles test_hist test_fault test_recovery test_diag test_cliutil
test_req test_cfg7 test_hcall test_notify test_fleetconf"
bad=0
for n in $SUITES; do
    [ -x "$B/$n" ] || { echo "MISSING $n"; bad=1; continue; }
    valgrind --leak-check=full --errors-for-leak-kinds=definite,indirect --trace-children=yes \
             --trace-children-skip='/bin/*,/usr/bin/*,/usr/sbin/*,/sbin/*' \
             --error-exitcode=99 --log-file="$LOGS/$n-%p.log" "$B/$n" >"$LOGS/$n.out" 2>&1
    rc=$?
    nlogs=$(ls "$LOGS"/$n-*.log 2>/dev/null | wc -l)
    errs=$(cat "$LOGS"/$n-*.log 2>/dev/null | grep -c 'ERROR SUMMARY: [1-9]' || true)
    leaks=$(cat "$LOGS"/$n-*.log 2>/dev/null | grep -Ec '(definitely|indirectly) lost: [1-9]' || true)
    if [ $rc -ne 0 ] || [ "$errs" -ne 0 ] || [ "$leaks" -ne 0 ]; then
        printf '%-16s FAIL rc=%s processes=%s errors=%s leaks=%s\n' "$n" "$rc" "$nlogs" "$errs" "$leaks"
        bad=1
    else
        printf '%-16s ok   processes=%s\n' "$n" "$nlogs"
    fi
done
exit $bad
