#!/usr/bin/env bash
set -euo pipefail
IMG="$1"; M=$(mktemp -d); L=$(sudo losetup --find --show -P "$IMG")
trap 'sudo umount "$M" 2>/dev/null; sudo losetup -d "$L"; rmdir "$M"' EXIT
sudo mount -o ro "${L}p2" "$M"
bad=0
sudo test -e "$M/etc/elms/tokens" && { echo "token file present"; bad=1; }
sudo test -e "$M/etc/elms/certs/agent.key" && { echo "agent key present"; bad=1; }
sudo grep -rIEl '[0-9a-f]{64}' "$M/etc/elms" 2>/dev/null && { echo "64 hex digits under /etc/elms"; bad=1; }
sudo grep -rIl 'BEGIN [A-Z ]*PRIVATE KEY' "$M/etc" "$M/root" "$M/home" 2>/dev/null | grep -v ssh_host && { echo "private key found"; bad=1; }
exit $bad
