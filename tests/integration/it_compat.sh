#!/usr/bin/env bash
source "$(dirname "$0")/lib.sh"
TMP="$(mktemp -d /tmp/elms_it_cmp_XXXXXX)"
APID=""
cleanup() { [ -n "$APID" ] && kill "$APID" 2>/dev/null || true; wait 2>/dev/null || true; git -C "$ROOT" worktree remove --force "$TMP/s6" 2>/dev/null || true; rm -rf "$TMP" /tmp/elms_it_out /tmp/elms_it_err; }
trap cleanup EXIT

TAG=$(git -C "$ROOT" tag -l 'section-6*' | tail -1)
[ -n "$TAG" ] || { echo "no section-6 tag found"; exit 1; }
git -C "$ROOT" worktree add --detach "$TMP/s6" "$TAG" >/dev/null
make -C "$TMP/s6" -j4 SAN= build/elms-cli build/elms-agent >/dev/null

PORT=15557; TOK=$(openssl rand -hex 32)
printf "admin:%s:legacy-s6\n" "$TOK" > "$TMP/tokens" && chmod 0640 "$TMP/tokens"
printf "[agent]\ndevice_id = CMP\nbind = 127.0.0.1\nlisten_port = %d\n[security]\ntoken_file = %s/tokens\n[faults]\nstate_file = %s/faults.jsonl\n" "$PORT" "$TMP" "$TMP" > "$TMP/agent.conf"
"$ROOT/build/elms-agent" --config "$TMP/agent.conf" --allow-insecure-config >"$TMP/new.log" 2>&1 &
APID=$!; sleep 0.3

echo "== A: Section-6 CLI -> Section-7 Agent =="
for c in info system-info network services logs ping; do
    expect_rc 0 "old CLI: $c" env ELMS_TOKEN="$TOK" "$TMP/s6/build/elms-cli" -p "$PORT" 127.0.0.1 $c
done
kill "$APID"; wait "$APID" 2>/dev/null || true; APID=""

echo "== B: Section-7 CLI -> Section-6 Agent =="
printf "[agent]\ndevice_id = OLD6\nbind = 127.0.0.1\nlisten_port = %d\n[security]\nauth_token = %s\n" "$PORT" "$TOK" > "$TMP/old6.conf"
"$TMP/s6/build/elms-agent" --config "$TMP/old6.conf" --allow-insecure-config >"$TMP/old.log" 2>&1 &
APID=$!; sleep 0.3
expect_rc 0 "new CLI: info on old agent" env ELMS_TOKEN="$TOK" "$ROOT/build/elms-cli" -p "$PORT" 127.0.0.1 info
expect_rc "$RC_UNSUPPORTED" "new CLI: history -> RC_UNSUPPORTED" env ELMS_TOKEN="$TOK" "$ROOT/build/elms-cli" -p "$PORT" 127.0.0.1 history cpu --last 1h
expect_rc "$RC_UNSUPPORTED" "new CLI: faults -> RC_UNSUPPORTED" env ELMS_TOKEN="$TOK" "$ROOT/build/elms-cli" -p "$PORT" 127.0.0.1 faults
expect_rc 0 "new CLI: logs --since local filter" env ELMS_TOKEN="$TOK" "$ROOT/build/elms-cli" -p "$PORT" 127.0.0.1 logs --since 1h
grep -Eq "protocol violation|unknown type" "$TMP/old.log" && fail "old agent saw unknown frame" || ok "old agent never received unsupported frame"
summary
