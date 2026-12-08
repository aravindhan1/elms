#!/usr/bin/env bash
source "$(dirname "$0")/lib.sh"
TMP="$(mktemp -d /tmp/elms_it_loop_XXXXXX)"
HPID=""; APID=""
cleanup() { [ -n "$APID" ] && kill "$APID" 2>/dev/null || true; [ -n "$HPID" ] && kill "$HPID" 2>/dev/null || true; wait 2>/dev/null || true; rm -rf "$TMP" /tmp/elms_it_out /tmp/elms_it_err; }
trap cleanup EXIT

"$ROOT/scripts/gen-certs.sh" "$TMP/certs" 127.0.0.1 >/dev/null
chmod 0600 "$TMP/certs/cli.key" "$TMP/certs/agent.key"
TA=$(openssl rand -hex 32); TO=$(openssl rand -hex 32); TV=$(openssl rand -hex 32)
printf "admin:%s:it-admin\noperator:%s:it-oper\nviewer:%s:it-view\n" "$TA" "$TO" "$TV" > "$TMP/tokens" && chmod 0640 "$TMP/tokens"
printf "%s\n" "$TA" > "$TMP/ta" && chmod 0600 "$TMP/ta"
printf "%s\n" "$TO" > "$TMP/to" && chmod 0600 "$TMP/to"
printf "%s\n" "$TV" > "$TMP/tv" && chmod 0600 "$TMP/tv"

PORT=15555
printf "[agent]\ndevice_id = IT-NODE1\nbind = 127.0.0.1\nlisten_port = %d\nsample_interval_ms = 500\n" "$PORT" > "$TMP/agent.conf"
printf "[services]\nssh.service = status\n[tls]\nenabled = yes\nca_cert = %s/certs/ca.crt\ncert_file = %s/certs/agent.crt\nkey_file = %s/certs/agent.key\nrequire_client_cert = yes\n" "$TMP" "$TMP" "$TMP" >> "$TMP/agent.conf"
printf "[security]\nallow_service_actions = yes\ntoken_file = %s/tokens\nauth_timeout_ms = 1500\naudit_log = %s/audit.log\nhelper_sock = %s/helper.sock\n[faults]\nstate_file = %s/faults.jsonl\n[diag]\nenabled = uptime, journal-agent\n" "$TMP" "$TMP" "$TMP" "$TMP" >> "$TMP/agent.conf"

"$ROOT/build/elms-helper" --config "$TMP/agent.conf" --sock "$TMP/helper.sock" --audit "$TMP/audit.log" --allow-insecure-config --allow-uid "$(id -u)" &
HPID=$!; for _ in $(seq 1 40); do [ -S "$TMP/helper.sock" ] && break; sleep 0.05; done
"$ROOT/build/elms-agent" --config "$TMP/agent.conf" --allow-insecure-config >"$TMP/agent.log" 2>&1 &
APID=$!; sleep 0.4

CLI=("$ROOT/build/elms-cli" -a "$TMP/certs/ca.crt" -c "$TMP/certs/cli.crt" -K "$TMP/certs/cli.key" -p "$PORT")
echo "== Loopback mTLS + RBAC + SIGHUP + Fleet =="
expect_rc 0 "viewer info" "${CLI[@]}" -f "$TMP/tv" 127.0.0.1 info
expect_rc 0 "viewer faults" "${CLI[@]}" -f "$TMP/tv" 127.0.0.1 faults --all
expect_rc 0 "viewer logs --since" "${CLI[@]}" -f "$TMP/tv" 127.0.0.1 logs --since 1h
sleep 1.1
expect_rc 0 "viewer history" "${CLI[@]}" -f "$TMP/tv" 127.0.0.1 history cpu --last 10s
expect_rc "$RC_FORBIDDEN" "viewer denied SERVICE_ACTION" "${CLI[@]}" -f "$TMP/tv" 127.0.0.1 service restart ssh.service
expect_rc "$RC_FORBIDDEN" "viewer denied RUN_DIAG" "${CLI[@]}" -f "$TMP/tv" 127.0.0.1 run uptime
expect_rc 0 "operator allowed tier-1 uptime" "${CLI[@]}" -f "$TMP/to" 127.0.0.1 run uptime
expect_rc "$RC_FORBIDDEN" "operator denied journal-agent" "${CLI[@]}" -f "$TMP/to" 127.0.0.1 run journal-agent

printf "admin:%s:it-admin\noperator:%s:it-oper\n" "$TA" "$TO" > "$TMP/tokens"
kill -HUP "$APID"; sleep 0.3
expect_rc "$RC_AUTH" "revoked viewer rejected after SIGHUP" "${CLI[@]}" -f "$TMP/tv" 127.0.0.1 info
expect_rc 0 "surviving admin works after SIGHUP" "${CLI[@]}" -f "$TMP/ta" 127.0.0.1 info

printf "[defaults]\nca = %s/certs/ca.crt\ncert = %s/certs/cli.crt\nkey = %s/certs/cli.key\ntoken_file = %s/ta\ntimeout_ms = 1000\n[node1]\nhost = 127.0.0.1\nport = %d\n[node2]\nhost = 127.0.0.1\nport = 15999\n" "$TMP" "$TMP" "$TMP" "$TMP" "$PORT" > "$TMP/fleet.conf"
chmod 0600 "$TMP/fleet.conf"
expect_rc "$RC_PARTIAL" "fleet partial exit code" "$ROOT/build/elms-cli" -F "$TMP/fleet.conf" fleet
grep -qE "$TA|$TO|$TV" "$TMP/audit.log" "$TMP/agent.log" && fail "secret leaked in logs" || ok "zero secrets in logs"
summary
