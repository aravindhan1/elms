#!/usr/bin/env bash
set -euo pipefail

PROJ_DIR="$HOME/Data/projects/elms"
VM_ROOT="$HOME/elms-arm64-vms"
CA_DIR="$HOME/.config/elms/vm-ca"
FLEET_CONF="$HOME/.config/elms/fleet.conf"

# Locate ARM64 binaries (adjust paths if your cross-compiled or native aarch64 binaries live elsewhere)
AGENT_BIN=""
HELPER_BIN=""
for candidate in \
  "$PROJ_DIR/build-arm64/elms-agent:$PROJ_DIR/build-arm64/elms-helper" \
  "$PROJ_DIR/build/arm64/elms-agent:$PROJ_DIR/build/arm64/elms-helper" \
  "$PROJ_DIR/bin/aarch64/elms-agent:$PROJ_DIR/bin/aarch64/elms-helper" \
  "$PROJ_DIR/build/elms-agent:$PROJ_DIR/build/elms-helper"; do
    a="${candidate%%:*}"
    h="${candidate#*:}"
    if [ -x "$a" ] && [ -x "$h" ]; then
        AGENT_BIN="$a"
        HELPER_BIN="$h"
        break
    fi
done

if [ -z "$AGENT_BIN" ] || [ -z "$HELPER_BIN" ]; then
    echo "ERROR: Could not find elms-agent and elms-helper binaries."
    echo "Build ARM64 binaries first (e.g., aarch64-linux-gnu-gcc) or set AGENT_BIN and HELPER_BIN."
    exit 1
fi

if [ ! -f "$CA_DIR/ca.crt" ] || [ ! -f "$CA_DIR/ca.key" ]; then
    echo "ERROR: CA files not found in $CA_DIR (expected ca.crt and ca.key)."
    exit 1
fi

mkdir -p "$(dirname "$FLEET_CONF")"

for i in 2 3 4 5; do
    NODE="node$i"
    DEV_ID=$(printf "RPI-%03d" "$i")
    IP="10.200.0.$i"
    CERT_TMP="$VM_ROOT/$NODE/elms-certs"
    mkdir -p "$CERT_TMP"

    # Generate and sign per-node mTLS cert with SAN for IP and hostname
    openssl genrsa -out "$CERT_TMP/agent.key" 2048 2>/dev/null
    openssl req -new -key "$CERT_TMP/agent.key" -subj "/CN=$DEV_ID" -out "$CERT_TMP/agent.csr" 2>/dev/null
    printf "subjectAltName=IP:%s,DNS:%s\n" "$IP" "$NODE" > "$CERT_TMP/ext.cnf"
    openssl x509 -req -in "$CERT_TMP/agent.csr" \
      -CA "$CA_DIR/ca.crt" -CAkey "$CA_DIR/ca.key" \
      -CAserial "$CERT_TMP/ca.srl" -CAcreateserial \
      -out "$CERT_TMP/agent.crt" -days 365 -sha256 \
      -extfile "$CERT_TMP/ext.cnf"

    # Stage payload to VM over SSH
    ssh "$NODE" "mkdir -p /tmp/elms-stage/certs"
    scp -q "$AGENT_BIN" "$HELPER_BIN" "$NODE:/tmp/elms-stage/"
    scp -q "$HOME/.config/elms/certs/ca.crt" "$CERT_TMP/agent.crt" "$CERT_TMP/agent.key" "$NODE:/tmp/elms-stage/certs/"
    [ -f "$HOME/.config/elms/tokens" ] && scp -q "$HOME/.config/elms/tokens" "$NODE:/tmp/elms-stage/tokens"

    # Install binaries, config, systemd units, and start services inside VM
    ssh "$NODE" "DEV_ID='$DEV_ID' bash -s" << 'REMOTE'
set -euo pipefail
sudo useradd -r -s /usr/sbin/nologin elms 2>/dev/null || true
sudo mkdir -p /usr/local/bin /etc/elms/certs /var/lib/elms /var/log/elms /run/elms

sudo install -m 0755 /tmp/elms-stage/elms-agent /usr/local/bin/elms-agent
sudo install -m 0755 /tmp/elms-stage/elms-helper /usr/local/bin/elms-helper

sudo cp /tmp/elms-stage/certs/ca.crt /etc/elms/certs/ca.crt
sudo cp /tmp/elms-stage/certs/agent.crt /etc/elms/certs/agent.crt
sudo cp /tmp/elms-stage/certs/agent.key /etc/elms/certs/agent.key
[ -f /tmp/elms-stage/tokens ] && sudo cp /tmp/elms-stage/tokens /etc/elms/tokens && sudo chmod 0640 /etc/elms/tokens

cat << CONF | sudo tee /etc/elms/agent.conf >/dev/null
[agent]
device_id = $DEV_ID
bind = 0.0.0.0
listen_port = 5555
sample_interval_ms = 1000
idle_timeout_ms = 60000
max_clients = 8

[thresholds]
cpu_warn = 80
mem_warn = 80
disk_crit = 90
alert_samples = 5

[disks]
mounts = /

[services]
ssh.service = status
cron.service = status, restart

[tls]
enabled = yes
ca_cert = /etc/elms/certs/ca.crt
cert_file = /etc/elms/certs/agent.crt
key_file = /etc/elms/certs/agent.key
require_client_cert = yes

[security]
allow_service_actions = yes
token_file = /etc/elms/tokens
auth_timeout_ms = 5000
audit_log = /var/log/elms/audit.log
helper_sock = /run/elms/helper.sock

[faults]
state_file = /var/lib/elms/faults.json

[recovery]
auto_restart = cron.service

[diag]
enabled = df, uptime, free, ip-addr, ip-route, systemd-failed, dmesg-tail, journal-agent, journal-helper
CONF

cat << 'UNIT' | sudo tee /etc/systemd/system/elms-helper.service >/dev/null
[Unit]
Description=ELMS Privileged Helper Daemon
After=network.target

[Service]
Type=simple
ExecStart=/usr/local/bin/elms-helper --config /etc/elms/agent.conf --sock /run/elms/helper.sock --audit /var/log/elms/audit.log
Restart=always
RestartSec=2

[Install]
WantedBy=multi-user.target
UNIT

cat << 'UNIT' | sudo tee /etc/systemd/system/elms-agent.service >/dev/null
[Unit]
Description=ELMS Monitoring and Fault Agent
After=network.target elms-helper.service
Requires=elms-helper.service

[Service]
Type=simple
User=elms
Group=elms
ExecStart=/usr/local/bin/elms-agent --config /etc/elms/agent.conf
Restart=always
RestartSec=2

[Install]
WantedBy=multi-user.target
UNIT

sudo modprobe dummy 2>/dev/null || true
sudo ip link add dummy0 type dummy 2>/dev/null || true
sudo ip link set dummy0 up 2>/dev/null || true

sudo chown -R root:elms /etc/elms
sudo chmod 0750 /etc/elms /etc/elms/certs
sudo chmod 0640 /etc/elms/agent.conf /etc/elms/certs/agent.key
sudo chown -R elms:elms /var/lib/elms /var/log/elms

sudo systemctl daemon-reload
sudo systemctl enable --now elms-helper elms-agent
rm -rf /tmp/elms-stage
REMOTE

    # Register node in fleet.conf if not already present
    if ! grep -q "^\[$NODE\]" "$FLEET_CONF" 2>/dev/null; then
        printf "\n[%s]\nhost = %s\nport = 5555\n" "$NODE" "$IP" >> "$FLEET_CONF"
    fi

    echo "Deployed ELMS to $NODE ($DEV_ID @ $IP:5555)"
done
