#!/usr/bin/env bash
set -u; rc=0
for p in $(grep -ohE 'docs/evidence/[A-Za-z0-9_./-]+' README.md docs/*.md 2>/dev/null | sort -u); do
    [ -e "$p" ] || { echo "MISSING $p"; rc=1; }
done
exit $rc
