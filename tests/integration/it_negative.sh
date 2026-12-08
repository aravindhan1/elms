#!/usr/bin/env bash
set -euo pipefail
ROOT="$(cd "$(dirname "$0")/../.." && pwd)"
source "$ROOT/tests/integration/lib.sh"

TMP="$(mktemp -d /tmp/elms_it_neg_XXXXXX)"
APID=""
cleanup() {
    [ -n "$APID" ] && kill "$APID" 2>/dev/null || true
    wait 2>/dev/null || true
    rm -rf "$TMP" /tmp/elms_it_out /tmp/elms_it_err
}
trap cleanup EXIT

"$ROOT/scripts/gen-certs.sh" "$TMP/certs" 127.0.0.1 >/dev/null
"$ROOT/scripts/gen-certs.sh" "$TMP/rogue" 127.0.0.1 >/dev/null
chmod 0600 "$TMP/certs/cli.key" "$TMP/certs/agent.key" "$TMP/rogue/cli.key"

TOK_ADMIN="$(openssl rand -hex 32)"
TOK_BAD="$(openssl rand -hex 32)"
printf "admin:%s:neg-admin\n" "$TOK_ADMIN" > "$TMP/tokens" && chmod 0640 "$TMP/tokens"
printf "%s\n" "$TOK_BAD" > "$TMP/tok_bad" && chmod 0600 "$TMP/tok_bad"
printf "%s\n" "$TOK_ADMIN" > "$TMP/tok_insecure" && chmod 0644 "$TMP/tok_insecure"

PORT=15556
cat > "$TMP/agent.conf" <<EOF
[agent]
device_id = NEG-NODE
bind = 127.0.0.1
listen_port = $PORT

[tls]
enabled = yes
ca_cert = $TMP/certs/ca.crt
cert_file = $TMP/certs/agent.crt
key_file = $TMP/certs/agent.key
require_client_cert = yes

[security]
token_file = $TMP/tokens
audit_log = $TMP/audit.log
