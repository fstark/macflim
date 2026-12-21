#!/bin/bash
#
# Build the MacFlim application from macsrc/ with THINK C, inside the
# maxivmac emulator, without any user interaction.
#
# It copies "MacFlim CICD.dsk" (System 7.1 + THINK C 5 with the added
# command keys), puts macsrc/ in a :Sources: folder, boots it headless on
# a Mac II and drives the Finder and THINK C with keystrokes:
#   open Sources, open "1 - MacFlim.π", Remove Objects (Cmd-1),
#   Build Application (Cmd-2), quit, run "4 - Shutdown.π", wait power off.
#
# Output (in release/build/):
#   MacFlim.bin         the application, MacBinary (named after APP)
#   build.dsk           the build disk, to inspect or copy from
#   *.png, build.log    screenshots and emulator log, for debugging
#
# Usage: release/build-maxivmac.sh
#   MAXIVMAC_DIR=/path/to/maxivmac   (default: ../maxivmac next to this repo)
#   BUILD_TIMEOUT=seconds            (default: 120, a build takes ~25)
#   MIN_SIZE_K=K                     minimum memory in SIZE -1 (default: 1200)
#   MACSRC=dir                       sources to build (default: macsrc/)
#   PROJECT=N                        project to build, by its number (default: 1)
#   APP=name                         application it saves (default: MacFlim)
#
# Notes on maxivmac scripting:
#   - "wait for N" counts scaled cycles: about 2,000,000,000 per emulated
#     second on the Mac II. "wait for 3s" does not work (parsed as 3).
#   - The script uses no wait timeouts: the watchdog below kills the
#     emulator if the build does not finish.
#

set -euo pipefail

REPO="$(cd "$(dirname "$0")/.." && pwd)"
MAXIVMAC_DIR="${MAXIVMAC_DIR:-$REPO/../maxivmac}"
MAXIVMAC_DIR="$(cd "$MAXIVMAC_DIR" && pwd)"
MAXIVMAC="$MAXIVMAC_DIR/bld/macos/maxivmac"
BUILD_TIMEOUT="${BUILD_TIMEOUT:-120}"
MIN_SIZE_K="${MIN_SIZE_K:-1200}"
MACSRC="${MACSRC:-$REPO/macsrc}"
PROJECT="${PROJECT:-1}"
APP="${APP:-MacFlim}"
OUT="$REPO/release/build"
DSK="$OUT/build.dsk"

[ -x "$MAXIVMAC" ] || { echo "maxivmac not found: $MAXIVMAC" >&2; exit 1; }
command -v hmount >/dev/null || { echo "hfsutils not found (brew install hfsutils)" >&2; exit 1; }

rm -rf "$OUT"
mkdir -p "$OUT"

# The emulator loads data/debug/traps.def relative to the current
# directory (needed by "wait text") and saves screenshots there
ln -s "$MAXIVMAC_DIR/data" "$OUT/data"

# Build disk: CICD disk + macsrc/ in :Sources:
cp "$REPO/release/MacFlim CICD.dsk" "$DSK"
hmount "$DSK" >/dev/null
trap 'humount >/dev/null 2>&1 || true' EXIT
hmkdir ":Sources"
cd "$MACSRC"
for f in *.bin; do
    # MacBinary files: the Mac name is the host name without .bin, with
    # the Mac Roman π (0xB9) that macOS refuses in file names
    name=$(printf '%s' "${f%.bin}" | LC_ALL=C sed $'s/π/\xb9/g')
    hcopy -m "$f" ":Sources:$name"
done
for f in *.c *.h; do
    hcopy -t "$f" ":Sources:$f"
    hattrib -t TEXT -c KAHL ":Sources:$f"
done
cat > "$OUT/Version.h" <<EOF
// MacFlim Version
// This file is generated during CI builds with the git tag version
#define VERSION "$(git -C "$REPO" describe --tags --always --dirty 2>/dev/null || echo dev)"
EOF
hcopy -t "$OUT/Version.h" ":Sources:Version.h"
hattrib -t TEXT -c KAHL ":Sources:Version.h"
humount >/dev/null
trap - EXIT

cat > "$OUT/build.dbg" <<EOF
# Prints the text the Mac draws to build.log (buffered: complete only at the end)
guest showtext on

# Finder: open the Sources folder, then the MacFlim project
wait text "Special"
wait for 6000000000
guest type "s"
wait for 1000000000
guest key Cmd-O
wait for 6000000000
guest type "$PROJECT"
wait for 1000000000
guest key Cmd-O
wait for 20000000000
guest screenshot "1-project"

# THINK C: Remove Objects, confirm
guest key Cmd-1
wait for 2000000000
guest key Return
wait for 4000000000

# Build Application, "Bring the project up to date?" Yes
guest key Cmd-2
wait for 2000000000
guest key Return

# Save dialog appears once compiled
wait text "Save application as"
wait for 2000000000
guest type "$APP"
wait for 1000000000
guest screenshot "2-save"
guest key Return

# Quit THINK C once linked and resources copied ("Copying" is not
# shown by projects without resources). A Cmd-Q typed while copying is lost.
wait text "Linking"
wait for 16000000000
guest key Cmd-Q
wait text "Special"
wait for 4000000000
guest screenshot "3-built"

# Run the Shutdown project and wait for power off
guest type "4"
wait for 1000000000
guest key Cmd-O
wait for 20000000000
guest key Cmd-R
wait for 2000000000
guest key Return
wait off
quit
EOF

echo "Building in maxivmac (headless, up to ${BUILD_TIMEOUT}s)..."
cd "$OUT"
"$MAXIVMAC" --model=MacII --romdir="$MAXIVMAC_DIR/data/roms" --screen=640x480x1 \
    --headless --silent --dbg-script="$OUT/build.dbg" "$DSK" > "$OUT/build.log" 2>&1 &
PID=$!
for ((i = 0; i < BUILD_TIMEOUT; i++)); do
    kill -0 $PID 2>/dev/null || break
    sleep 1
done
if kill -0 $PID 2>/dev/null; then
    kill $PID
    wait $PID 2>/dev/null || true
    echo "ERROR: build did not finish in ${BUILD_TIMEOUT}s (a compile or link error?), see $OUT (screenshots, build.log)" >&2
    exit 1
fi
if ! wait $PID; then
    echo "ERROR: emulator failed, see $OUT/build.log" >&2
    exit 1
fi
echo "Emulator done in ${i}s"

hmount "$DSK" >/dev/null
trap 'humount >/dev/null 2>&1 || true' EXIT
if ! hcopy -m ":Sources:$APP" "$OUT/$APP.bin" 2>/dev/null; then
    LC_ALL=C hls -l ":Sources:" | LC_ALL=C grep APPL >&2 || true
    echo "ERROR: no $APP application on the build disk, see $OUT (screenshots, build.log)" >&2
    exit 1
fi
humount >/dev/null
trap - EXIT

# THINK C writes SIZE -1 with the project partition as both preferred and
# minimum size: lower the minimum (see set_size.py)
python3 "$REPO/release/set_size.py" "$OUT/$APP.bin" "$MIN_SIZE_K"

# Put the patched application back on the build disk
hmount "$DSK" >/dev/null
trap 'humount >/dev/null 2>&1 || true' EXIT
hdel ":Sources:$APP"
hcopy -m "$OUT/$APP.bin" ":Sources:$APP"
hls -l ":Sources:$APP"
echo "Built: $OUT/$APP.bin"
