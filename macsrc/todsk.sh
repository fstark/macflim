#!/bin/bash
#
# Copy the C sources (.c, .h) of macsrc/ into "MacFlim Source Code.dsk".
# This is the opposite of doit.sh, which extracts the disk into macsrc/.
#
# Only files that differ from the disk are copied. Files that are not on
# the disk yet are copied too, but must be added to the THINK C projects
# by hand. Project files (.π) and binaries are never copied.
#
# Usage: ./todsk.sh [-n]      -n: only list what would be copied
#        DSK=other.dsk ./todsk.sh   to work on another disk image
#

set -euo pipefail
cd "$(dirname "$0")"

DSK="${DSK:-../MacFlim Source Code.dsk}"
DIR=":MacFlim Sources:Sources:"
DRY=0
[ "${1:-}" = "-n" ] && DRY=1

TMP=$(mktemp -d)
trap 'humount >/dev/null 2>&1 || true; rm -rf "$TMP"' EXIT

hmount "$DSK" >/dev/null

count=0
for f in *.c *.h; do
    if hcopy -t "$DIR$f" "$TMP/current" 2>/dev/null; then
        if cmp -s "$f" "$TMP/current"; then
            continue
        fi
        status="changed"
    else
        status="new (add it to the THINK C project)"
    fi
    count=$((count + 1))
    echo "$f: $status"
    if [ $DRY -eq 0 ]; then
        hcopy -t "$f" "$DIR$f"
        hattrib -t TEXT -c KAHL "$DIR$f"
        # Check the copy reads back identical
        hcopy -t "$DIR$f" "$TMP/check"
        if ! cmp -s "$f" "$TMP/check"; then
            echo "ERROR: $f does not read back identical from the disk" >&2
            exit 1
        fi
    fi
done

if [ $count -eq 0 ]; then
    echo "Disk is up to date with macsrc/"
elif [ $DRY -eq 1 ]; then
    echo "$count file(s) would be copied (dry run, disk unchanged)"
else
    echo "$count file(s) copied to $DSK"
    echo "Do a clean build in THINK C (Remove Objects, then build): it may not recompile copied files"
fi
