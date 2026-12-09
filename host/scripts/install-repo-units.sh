#!/usr/bin/env bash
# install-repo-units.sh - put the repo's tested systemd units on the VMs and restart the services.
# Run it AFTER host/scripts/deploy-elms-vms.sh (that script writes simplified units that make the agent
# lose its helper socket and restart). Usage: host/scripts/install-repo-units.sh [node2 node3 ...]
set -uo pipefail
cd "$(dirname "$0")/../.." || exit 1
NODES=("$@"); [ ${#NODES[@]} -eq 0 ] && NODES=(node2 node3 node4 node5)
for f in device/deploy/systemd/elms-helper.service device/deploy/systemd/elms-agent.service; do
    [ -f "$f" ] || { echo "missing $f (run from the repo)"; exit 1; }
done
rc=0
for n in "${NODES[@]}"; do
    echo "=== $n ==="
    scp -q device/deploy/systemd/elms-helper.service device/deploy/systemd/elms-agent.service "$n:/tmp/" || { rc=1; continue; }
    ssh "$n" 'sudo install -m 0644 /tmp/elms-helper.service /tmp/elms-agent.service /etc/systemd/system/ &&
              sudo systemctl daemon-reload &&
              sudo systemctl restart elms-helper elms-agent &&
              sleep 3 && systemctl is-active elms-helper elms-agent &&
              sudo test -S /run/elms/helper.sock && echo "helper.sock present"' || rc=1
done
exit $rc
