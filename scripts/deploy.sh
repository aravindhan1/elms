#!/usr/bin/env bash
set -euo pipefail
B=build/aarch64; [ "${1:-}" = "-b" ] && { B="$2"; shift 2; }
[ $# -ge 1 ] || { echo "usage: $0 [-b dir] host..." >&2; exit 2; }
for f in elms-agent elms-helper; do [ -x "$B/$f" ] || { echo "missing $B/$f" >&2; exit 1; }; done
for h in "$@"; do
    d=$(ssh "$h" mktemp -d)
    scp -q "$B/elms-agent" "$B/elms-helper" systemd/elms-agent.service systemd/elms-helper.service scripts/remote-install.sh "$h:$d/"
    ssh -t "$h" "sudo bash $d/remote-install.sh $d"
    ./build/elms-cli "$h" info >/dev/null && echo "health ok: $h"
    ssh "$h" "rm -rf $d"
done
