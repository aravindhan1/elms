#!/usr/bin/env bash
set -euo pipefail
D="$1"
for f in elms-agent elms-helper; do [ -f /usr/local/bin/$f ] && cp -p /usr/local/bin/$f /usr/local/bin/$f.prev; done
install -m 0755 "$D/elms-agent" "$D/elms-helper" /usr/local/bin/
install -m 0644 "$D/elms-agent.service" "$D/elms-helper.service" /etc/systemd/system/
systemctl daemon-reload
rollback() { for f in elms-agent elms-helper; do [ -f /usr/local/bin/$f.prev ] && mv /usr/local/bin/$f.prev /usr/local/bin/$f; done; systemctl restart elms-helper elms-agent || true; }
if ! /usr/local/bin/elms-agent --check --config /etc/elms/agent.conf; then echo "config check failed, rolling back"; rollback; exit 1; fi
systemctl restart elms-helper elms-agent; sleep 2
systemctl is-active --quiet elms-helper elms-agent || { echo "services not active, rolling back"; rollback; exit 1; }
