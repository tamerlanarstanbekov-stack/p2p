#!/bin/sh
set -eu

ROOT=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)
cd "$ROOT"
make
PORT_TRACKER=19000
PORT_SEED1=19101
PORT_SEED2=19102
TMPDIR=$(mktemp -d)
mkdir -p "$TMPDIR/share1" "$TMPDIR/share2"
head -c 100000 /dev/urandom > "$TMPDIR/share1/demo.bin"
cp "$TMPDIR/share1/demo.bin" "$TMPDIR/share2/demo.bin"

./tracker "$PORT_TRACKER" > "$TMPDIR/tracker.log" 2>&1 &
TRACKER_PID=$!
SEED1_PID=
SEED2_PID=
trap 'kill $TRACKER_PID ${SEED1_PID:-} ${SEED2_PID:-} 2>/dev/null || true; rm -rf "$TMPDIR"' EXIT
sleep 0.2

(cd "$TMPDIR/share1" && "$ROOT/peer" -t 127.0.0.1 -r "$PORT_TRACKER" -l "$PORT_SEED1" -d . -s demo.bin > "$TMPDIR/seed1.log" 2>&1) &
SEED1_PID=$!
sleep 0.2

(cd "$TMPDIR" && "$ROOT/peer" -t 127.0.0.1 -r "$PORT_TRACKER" -g demo.bin -o downloaded.bin)
cmp "$TMPDIR/downloaded.bin" "$TMPDIR/share1/demo.bin"

(cd "$TMPDIR/share2" && "$ROOT/peer" -t 127.0.0.1 -r "$PORT_TRACKER" -l "$PORT_SEED2" -d . -s demo.bin > "$TMPDIR/seed2.log" 2>&1) &
SEED2_PID=$!
sleep 0.2
(cd "$TMPDIR" && ! "$ROOT/peer" -t 127.0.0.1 -r "$PORT_TRACKER" -g missing.bin >/dev/null 2>&1)

printf 'demo OK\n'
