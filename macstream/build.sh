#!/bin/bash
#
# Build TeleFlim with THINK C, in the maxivmac emulator.
# Output: release/build/TeleFlim.bin (MacBinary)
#
# TeleFlim.c includes MacFlim's Codec.c, so it is the only file to compile. Its
# project is the one of macsrc/Shutdown.c, with the name of the file replaced:
# this is why the name has 8 letters.
#
# See release/build-maxivmac.sh for the settings (MAXIVMAC_DIR...).

set -euo pipefail
cd "$(dirname "$0")/.."

SRC="$(mktemp -d)"
trap 'rm -rf "$SRC"' EXIT
cp macstream/*.c tests/netspeed/MacUDP.h macsrc/Codec.[ch] macsrc/Util.h macsrc/Shutdown.c "macsrc/4 - Shutdown.π.bin" "$SRC"
python3 - "$SRC" <<'EOF'
import pathlib, sys
src = pathlib.Path(sys.argv[1])
project = (src / "4 - Shutdown.π.bin").read_bytes()
name = b"Shutdown.c"
if project.count(name) != 1:
    sys.exit("the project doesn't have one Shutdown.c")
(src / "1 - TeleFlim.π.bin").write_bytes(project.replace(name, b"TeleFlim.c"))
EOF

MACSRC="$SRC" APP=TeleFlim MIN_SIZE_K="${MIN_SIZE_K:-300}" BUILD_TIMEOUT="${BUILD_TIMEOUT:-60}" release/build-maxivmac.sh
