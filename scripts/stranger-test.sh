#!/usr/bin/env bash
set -euo pipefail
ROOT="$(cd "$(dirname "$0")/.." && pwd)"
docker run --rm -v "$ROOT:/src:ro" ubuntu:24.04 bash -euo pipefail -c '
  apt-get update -qq && apt-get install -y -qq git ca-certificates >/dev/null
  git clone --quiet /src /work && cd /work
  awk "/stranger:begin/{f=1;next} /stranger:end/{f=0} f" README.md | awk "/^\`\`\`/{b=!b;next} b" > /tmp/cmds.sh
  test -s /tmp/cmds.sh
  bash -euo pipefail -x /tmp/cmds.sh
'
