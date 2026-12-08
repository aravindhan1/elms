#!/usr/bin/env bash
set -euo pipefail

PASS=0
FAIL=0

ok() {
    PASS=$((PASS + 1))
    printf "  [PASS] %s\n" "$1"
}

fail() {
    FAIL=$((FAIL + 1))
    printf "  [FAIL] %s\n" "$1" >&2
}

expect_rc() {
    local want="$1"; shift
    local desc="$1"; shift
    set +e
    "$@" >/tmp/elms_it_out 2>/tmp/elms_it_err
    local got=$?
    set -e
    if [ "$got" -eq "$want" ]; then
        ok "$desc (rc=$got)"
    else
        fail "$desc (expected rc=$want, got rc=$got; stderr=$(tr '\n' ' ' </tmp/elms_it_err))"
    fi
}

summary_exit() {
    printf "\nIntegration summary: %d passed, %d failed\n" "$PASS" "$FAIL"
    [ "$FAIL" -eq 0 ]
}
