#!/bin/sh
set -eu
[ "$(id -u)" -eq 0 ] || { echo "run with sudo"; exit 1; }
BIN="${1:-build/elms-agent}"

id elms >/dev/null 2>&1 || useradd --system --no-create-home --shell /usr/sbin/nologin elms
install -m 0755 "$BIN" /usr/local/bin/elms-agent
install -d -m 0755 /etc/elms
[ -e /etc/elms/agent.conf ] || install -m 0644 device/deploy/config/agent.conf.example /etc/elms/agent.conf
/usr/local/bin/elms-agent --check --config /etc/elms/agent.conf
install -m 0644 device/deploy/systemd/elms-agent.service /etc/systemd/system/elms-agent.service
systemctl daemon-reload
systemctl enable --now elms-agent.service
systemctl --no-pager status elms-agent.service
