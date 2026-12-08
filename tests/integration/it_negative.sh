#!/usr/bin/env bash
source "$(dirname "$0")/lib.sh"
TMP="$(mktemp -d /tmp/elms_it_neg_XXXXXX)"
APID=""
cleanup() { [ -n "$APID" ] && kill "$APID" 2>/dev/null || true; wait 2>/dev/null || true; rm -rf "$TMP" /tmp/elms_it_out /tmp/elms_it_err; }
trap cleanup EXIT

"$ROOT/scripts/gen-certs.sh" "$TMP/certs" 127.0.0.1 >/dev/null
"$ROOT/scripts/gen-certs.sh" "$TMP/rogue" 127.0.0.1 >/dev/null
chmod 0600 "$TMP/certs/cli.key" "$TMP/certs/agent.key" "$TMP/rogue/cli.key"
TA=$(openssl rand -hex 32); TB=$(openssl rand -hex 32)
printf "admin:%s:neg-admin\n" "$TA" > "$TMP/tokens" && chmod 0640 "$TMP/tokens"
printf "%s\n" "$TB" > "$TMP/tbad" && chmod 0600 "$TMP/tbad"
printf "%s\n" "$TA" > "$TMP/tinsec" && chmod 0644 "$TMP/tinsec"

PORT=15556
printf "[agent]\ndevice_id = NEG\nbind = 127.0.0.1\nlisten_port = %d\n[tls]\nenabled = yes\nca_cert = %s/certs/ca.crt\ncert_file = %s/certs/agent.crt\nkey_file = %s/certs/agent.key\nrequire_client_cert = yes\n[security]\ntoken_file = %s/tokens\nauth_timeout_ms = 1500\naudit_log = %s/audit.log\n[faults]\nstate_file = %s/faults.jsonl\n" "$PORT" "$TMP" "$TMP" "$TMP" "$TMP" "$TMP" "$TMP" > "$TMP/agent.conf"
"$ROOT/build/elms-agent" --config "$TMP/agent.conf" --allow-insecure-config >"$TMP/agent.log" 2>&1 &
APID=$!; sleep 0.3

echo "== Negative & Exit-Code Checks =="
expect_rc "$RC_USAGE" "missing args -> RC_USAGE" "$ROOT/build/elms-cli"
expect_rc "$RC_CONNECT" "closed port -> RC_CONNECT" "$ROOT/build/elms-cli" -t 500 127.0.0.1:15998 info
expect_rc "$RC_CONFIG" "0644 token file -> RC_CONFIG" "$ROOT/build/elms-cli" -a "$TMP/certs/ca.crt" -c "$TMP/certs/cli.crt" -K "$TMP/certs/cli.key" -f "$TMP/tinsec" -p "$PORT" 127.0.0.1 info
expect_rc "$RC_TLS" "wrong CA / rogue cert -> RC_TLS" "$ROOT/build/elms-cli" -a "$TMP/certs/ca.crt" -c "$TMP/rogue/cli.crt" -K "$TMP/rogue/cli.key" -f "$TMP/tbad" -p "$PORT" 127.0.0.1 info
expect_rc "$RC_AUTH" "wrong token -> RC_AUTH" "$ROOT/build/elms-cli" -a "$TMP/certs/ca.crt" -c "$TMP/certs/cli.crt" -K "$TMP/certs/cli.key" -f "$TMP/tbad" -p "$PORT" 127.0.0.1 info
expect_log "authentication failed" "agent logged auth failure" "$TMP/agent.log"
summary
