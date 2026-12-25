#!/bin/bash
#
# Make a disk with TeleFlim and NetSpeed, to try them on a real Mac (see REAL-MACS.md).
#   macstream/disk.sh
# Output: release/build/MacFlim Streaming.dsk (800K)
#
# Needs hfsutils, and maxivmac: see release/build-maxivmac.sh for its settings.

set -euo pipefail
cd "$(dirname "$0")/.."

BUILD=release/build
DISK="$BUILD/MacFlim Streaming.dsk"

# Both builds use the same directory, and the first program must survive the second
macstream/build.sh NetSpeed
NETSPEED="$(mktemp)"
trap 'humount 2>/dev/null || true; rm -f "$NETSPEED"' EXIT
cp "$BUILD/NetSpeed.bin" "$NETSPEED"
macstream/build.sh TeleFlim

dd if=/dev/zero of="$DISK" bs=1024 count=800 2>/dev/null
hformat -l "MacFlim Streaming" "$DISK" >/dev/null
hcopy -m "$BUILD/TeleFlim.bin" :TeleFlim
hcopy -m "$NETSPEED" :NetSpeed
hls -l
humount
release/cdef_check.py "$DISK"
echo "Disk: $DISK"
