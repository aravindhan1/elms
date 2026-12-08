#!/usr/bin/env bash
set -euo pipefail
ROOT="$(cd "$(dirname "$0")/.." && pwd)"
awk '
/enum \{/,/\};/ {
    if ($0 ~ /RC_[A-Z_]+ *= *[0-9]+/) {
        gsub(/[,;]/, "")
        for (i = 1; i <= NF; i++) {
            if ($i ~ /^RC_/ && $(i+1) == "=") {
                printf "%s=%s\n", $i, $(i+2)
            }
        }
    }
}' "$ROOT/controller/elms-cli.c" > "$ROOT/tests/integration/rc.sh"
