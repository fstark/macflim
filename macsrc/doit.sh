#!/bin/bash

# Clean out existing source files
echo -n "Cleaning out existing source files..."
rm -f *.c *.h *.bin
echo " done."

# Extract source files from Mac disk
echo "Extracting source files from Mac disk..."
hmount "../MacFlim Source Code.dsk"
# On macOS, the file system refuses the Mac Roman π (0xB9) of the project
# names, so hcopy fails on them here: they are copied one by one below
hcopy ":MacFlim Sources:Sources:*" . 2> >(LC_ALL=C grep -v 'Illegal byte sequence' >&2)
hls -1 ":MacFlim Sources:Sources:" | LC_ALL=C grep $'\xb9' | while IFS= read -r name; do
    utf8name=$(printf '%s' "$name" | LC_ALL=C sed $'s/\xb9/π/g')
    if [ ! -e "$utf8name.bin" ]; then
        hcopy -m ":MacFlim Sources:Sources:$name" "$utf8name.bin"
    fi
done
humount

# hfsutils replaces spaces with underscores when copying from Mac to Unix
# Rename them back to preserve original Mac filenames
echo -n "Restoring spaces in filenames..."
for file in *_*; do
    if [ -f "$file" ]; then
        newname=$(echo "$file" | tr '_' ' ')
        if [ "$file" != "$newname" ]; then
            mv "$file" "$newname"
            # echo "  Renamed: $file -> $newname"
        fi
    fi
done
echo " done."

# Fix π character corruption in project filenames
# hfsutils mangles special Mac characters - fix known issues
echo -n "Fixing special characters in filenames..."
for file in *; do
    if [ -f "$file" ]; then
        # Replace corrupted π character sequences with proper π
        newname=$(echo "$file" | LC_ALL=C sed 's/\xB9/π/g')
        if [ "$file" != "$newname" ]; then
            mv "$file" "$newname"
        fi
    fi
done
echo " done."
