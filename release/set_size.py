#!/usr/bin/env python3
"""Lower the minimum memory size of a classic Mac application.

THINK C writes the SIZE -1 resource from the project partition (4000K for
MacFlim, needed for multi-hour flims) as both the preferred and the
minimum size, so a Mac with less free memory refuses to launch it. This
sets the minimum, keeping the preferred size.

Usage: set_size.py APP.bin MIN_K
    APP.bin   the application, as a MacBinary file (hcopy -m)
    MIN_K     minimum size in K (never above the preferred size)
"""

import struct
import sys


def main():
    if len(sys.argv) != 3:
        sys.exit(__doc__)
    path, min_k = sys.argv[1], int(sys.argv[2])

    d = bytearray(open(path, "rb").read())
    data_len = struct.unpack(">I", d[83:87])[0]
    fork = 128 + (data_len + 127) // 128 * 128  # resource fork in MacBinary
    data_off, map_off = struct.unpack(">II", d[fork:fork + 8])
    m = fork + map_off
    types = m + struct.unpack(">H", d[m + 24:m + 26])[0]

    for i in range(struct.unpack(">H", d[types:types + 2])[0] + 1):
        t, count, refs = struct.unpack(">4sHH", d[types + 2 + 8 * i:types + 10 + 8 * i])
        if t != b"SIZE":
            continue
        for j in range(count + 1):
            r = types + refs + 12 * j
            rid, _, attr = struct.unpack(">hHI", d[r:r + 8])
            if rid != -1:
                continue
            res = fork + data_off + (attr & 0xFFFFFF) + 4
            pref = struct.unpack(">I", d[res + 2:res + 6])[0]
            minimum = min(min_k * 1024, pref)
            d[res + 6:res + 10] = struct.pack(">I", minimum)
            open(path, "wb").write(d)
            print(f"{path}: SIZE -1 preferred {pref // 1024}K, minimum {minimum // 1024}K")
            return

    print(f"{path}: no SIZE -1 resource, left as is")


if __name__ == "__main__":
    main()
