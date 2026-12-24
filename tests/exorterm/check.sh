#!/bin/sh
# EXORterm cases that run against a linked EXORciser, including
# mimic --EXORciser --EXORterm --EXORdisk automatic MDOS boot.
set -e
ROOT="$(cd "$(dirname "$0")/../.." && pwd)"
MV="${1:-$ROOT/mimic/bin/mimicVM}"
MIMIC="${2:-$ROOT/mimic/bin/mimic}"
exec python3 "$ROOT/tests/exorterm/check.py" --mimicvm "$MV" --mimic "$MIMIC"
