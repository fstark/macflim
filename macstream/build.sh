#!/bin/bash
#
# Build TeleFlim, or NetSpeed, with THINK C in the maxivmac emulator.
#   macstream/build.sh [TeleFlim|NetSpeed]
# Output: release/build/TeleFlim.bin or NetSpeed.bin (MacBinary)
#
# Each one is a single file to compile: TeleFlim.c includes MacFlim's Codec.c. The
# project is the one of macsrc/Shutdown.c, with the name of the file replaced:
# this is why the names have 8 letters.
#
# See release/build-maxivmac.sh for the settings (MAXIVMAC_DIR...).

set -euo pipefail
cd "$(dirname "$0")/.."

NAME="${1:-TeleFlim}"
[ "$NAME" = TeleFlim ] || [ "$NAME" = NetSpeed ] || { echo "Unknown program: $NAME" >&2; exit 1; }

SRC="$(mktemp -d)"
trap 'rm -rf "$SRC"' EXIT
cp macstream/*.c tests/netspeed/*.[ch] macsrc/Codec.[ch] macsrc/Util.h macsrc/Shutdown.c "macsrc/4 - Shutdown.π.bin" "$SRC"
python3 - "$SRC" "$NAME" <<'EOF'
import pathlib, sys
src = pathlib.Path(sys.argv[1])
program = sys.argv[2]
project = (src / "4 - Shutdown.π.bin").read_bytes()
name = b"Shutdown.c"
if project.count(name) != 1:
    sys.exit("the project doesn't have one Shutdown.c")
(src / f"1 - {program}.π.bin").write_bytes(project.replace(name, program.encode() + b".c"))
EOF

MACSRC="$SRC" APP="$NAME" MIN_SIZE_K="${MIN_SIZE_K:-300}" BUILD_TIMEOUT="${BUILD_TIMEOUT:-60}" release/build-maxivmac.sh
