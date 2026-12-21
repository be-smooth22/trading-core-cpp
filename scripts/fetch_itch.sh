#!/usr/bin/env bash
# Fetches a prefix of a real NASDAQ TotalView-ITCH 5.0 sample day and
# decompresses it (a gzip prefix decompresses cleanly up to the cut).
# Full file is 4.76 GB; emi.nasdaq.com served ~150 KB/s from here, so we take
# the first 160 MB (~13.4 M messages). Re-runnable; resumes.
set -euo pipefail
DIR=${DATA_DIR:-$HOME/.cache/spo26/datasets/n2}
BYTES=${PREFIX_BYTES:-167772160}
URL="https://emi.nasdaq.com/ITCH/Nasdaq%20ITCH/01302019.NASDAQ_ITCH50.gz"
mkdir -p "$DIR"; cd "$DIR"
GZ=01302019.NASDAQ_ITCH50.prefix160M.gz
curl -s -r 0-$((BYTES-1)) -C - -o "$GZ" "$URL" || true
gzip -dc "$GZ" > 01302019.NASDAQ_ITCH50.prefix.itch 2>/dev/null || true   # "unexpected end of file" is expected
ls -la "$DIR"
