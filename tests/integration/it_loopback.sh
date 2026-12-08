#!/usr/bin/env bash
set -euo pipefail
ROOT="$(cd "$(dirname "$0")/../.." && pwd)"
source "$ROOT/tests/integration/lib.sh"

TMP="$(mktemp -d /tmp/elms_it_loop_XXXXXX)"
HPID=""
APID=""
cleanup() {
    [ -n "$APID" ] && kill "$APID" 2>/dev/null || true
    [ -n "$HPID" ] && kill "$HPID" 2>/dev/null || true
    wait 2>/dev/null || true
    rm -rf "$TMP" /tmp/elms_it_out /tmp/elms_it_err
}
trap cleanup EXIT

"$ROOT/scripts/gen-certs.sh" "$TMP/certs" 127.0.0.1 >/dev/null
chmod 0600 "$TMP/certs/cli.key" "$TMP/certs/agent.key"

TOK_ADMIN="$(openssl rand -hex 32)"
TOK_OPER="$(openssl rand -hex 32)"
TOK_VIEW="$(openssl rand -hex 32)"

printf "admin:%s:it-admin\noperator:%s:it-oper\nviewer:%s:it-view\n" \
    "$TOK_ADMIN" "$TOK_OPER" "$TOK_VIEW" > "$TMP/tokens"
chmod 0640 "$TMP/tokens"

printf "%s\n" "$TOK_ADMIN" > "$TMP/tok_admin" && chmod 0600 "$TMP/tok_admin"
printf "%s\n" "$TOK_OPER"  > "$TMP/tok_oper"  && chmod 0600 "$TMP/tok_oper"
printf "%s\n" "$TOK_VIEW"  > "$TMP/tok_view"  && chmod 0600 "$TMP/tok_view"

PORT=15555
cat > "$TMP/agent.conf" <<EOF
[agent]
device_id = IT-NODE1
bind = 127.0.0.1
listen_port = $PORT
sample_interval_ms = 500
idle_timeout_ms = 30000
max_clients = 8

[thresholds]
cpu_warn = 95
mem_warn = 95
disk_crit = 99
alert_samples = 3

[disks]
mounts = /

[services]
ssh.service = status

[tls]
enabled = yes
ca_cert = $TMP/certs/ca.crt
cert_file = $TMP/certs/agent.crt
key_file = $TMP/certs/agent.key
require_client_cert = yes

[security]
allow_service_actions = yes
token_file = $TMP/tokens
auth_timeout_ms = 3000
audit_log = $TMP/audit.log
helper_sock = $TMP/helper.sock

[history]
samples = 600

[faults]
state_file = $TMP/faults.jsonl

[diag]
enabled = uptime, journal-agent
