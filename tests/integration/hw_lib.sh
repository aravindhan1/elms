#!/usr/bin/env bash
set -u
NODE="${1:?ssh alias of node}"; CLI="./build/elms-cli $NODE"
OUT="docs/evidence/step-7.13/matrix-$NODE.txt"; : > "$OUT"; FAILED=0
rsh() { ssh -o BatchMode=yes "$NODE" "$@"; }
fault_state() {
    ./build/elms-cli -j "$NODE" faults --all 2>/dev/null | python3 -c 'import sys,json; d=json.load(sys.stdin); k=sys.argv[1]; st=[f["state"].upper() for f in d.get("faults",[]) if f["key"]==k]; print(st[-1] if st else "")' "$1"
}
wait_state() {
    local end=$((SECONDS + $3))
    while [ $SECONDS -lt $end ]; do [ "$(fault_state "$1")" = "$2" ] && return 0; sleep 1; done; return 1
}
record() { printf '%s %-6s %-4ss %s\n' "$(date -Is)" "$2" "$3" "$1" | tee -a "$OUT"; }
scenario() { local t0=$SECONDS; if "$3"; then record "$1 $2" PASS $((SECONDS - t0)); else record "$1 $2" FAIL $((SECONDS - t0)); FAILED=1; fi; }
