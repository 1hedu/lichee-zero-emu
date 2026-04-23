#!/bin/bash
# run.sh — boot a Jupiter bare-metal bin on the emulated Lichee Pi Zero.
#
# Usage (from WSL):
#   ./scripts/run.sh [/path/to/jupiter.bin]      # serial-only, no display yet
#   ./scripts/run.sh -g [/path/to/jupiter.bin]   # with SDL display window
#
# Default binary: ../jupiter/combined/build/jupiter.bin relative to the
# project root, i.e. /mnt/c/Users/darek/jupiter/combined/build/jupiter.bin.
set -euo pipefail

QEMU="$HOME/licheeEmu-build/qemu/build/qemu-system-arm"
DEFAULT_BIN="/mnt/c/Users/darek/jupiter/combined/build/jupiter.bin"

WITH_DISPLAY=0
if [ "${1:-}" = "-g" ]; then
    WITH_DISPLAY=1
    shift
fi

BIN="${1:-$DEFAULT_BIN}"

[ -x "$QEMU" ] || { echo "Build QEMU first: scripts/patch-and-build.sh"; exit 1; }
[ -f "$BIN" ] || { echo "Not found: $BIN"; exit 1; }

#
# icount locks QEMU's virtual clock to instruction count, giving the
# sub-microsecond timer granularity the N64 controller's 1µs/3µs
# pulse-width protocol needs. Without it, virtual timer expiries bunch
# up at ~20µs resolution and every protocol-decoded bit times out.
#
ICOUNT_OPTS="-icount shift=auto,align=off,sleep=on"

echo "==> Running $BIN on lichee-zero"
if [ "$WITH_DISPLAY" = 1 ]; then
    exec "$QEMU" -M lichee-zero -m 64 -kernel "$BIN" \
                 $ICOUNT_OPTS -serial stdio -display sdl
else
    exec "$QEMU" -M lichee-zero -m 64 -kernel "$BIN" \
                 $ICOUNT_OPTS -serial stdio -display none
fi
