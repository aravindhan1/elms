#!/usr/bin/env bash
set -euo pipefail
ROOT="$(cd "$(dirname "$0")/../.." && pwd)"
C="$ROOT/tests/fuzz/corpus"; D="$ROOT/tests/fuzz/dict"
for t in tokens duration req_hist req_faults req_diag faults_load fleetconf proto json; do mkdir -p "$C/$t"; done
printf "admin:0123456789abcdef0123456789abcdef0123456789abcdef0123456789abcdef:laptop\n" > "$C/tokens/s1"
printf "15m" > "$C/duration/s1"
printf '{"metric":"cpu","last_s":3600,"max_points":60}' > "$C/req_hist/s1"
printf '{"active":true,"since_id":0,"limit":50}' > "$C/req_faults/s1"
printf '{"name":"uptime"}' > "$C/req_diag/s1"
printf '{"ev":"raise","id":1,"sev":2,"ts":1700000000,"key":"cpu:","detail":"95%%"}\n' > "$C/faults_load/s1"
printf "[defaults]\nport=5555\n[node1]\nhost=127.0.0.1\n" > "$C/fleetconf/s1"
printf '\x45\x4c\x01\x01\x00\x00\x00\x01\x00\x00\x00\x02\x00\x00\x00\x00{}' > "$C/proto/s1"
printf '{"device_id":"RPI-001","caps":["roles","history","faults","diag"]}' > "$C/json/s1"
for k in tokens duration req_hist req_faults req_diag faults_load fleetconf proto json; do printf '"{"\n"}"\n":"\n' > "$D/$k.dict"; done
