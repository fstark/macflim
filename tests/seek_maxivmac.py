#!/usr/bin/env python3
"""Checks seeking in the Mac player, in the maxivmac emulator (#80).

Encodes tests/test_01.mp4 as a silent plus flim with seek points, plays it
with the MacFlim built by release/build-maxivmac.sh (release/build/MacFlim.bin)
on a headless Mac II, pauses it, then presses seek keys. After each key, the
flim area of the screen must be exactly the screen flimmaker computes before
the frame the player should land on.

Usage: tests/seek_maxivmac.py [--keep]
    MAXIVMAC_DIR=/path/to/maxivmac (default: ../maxivmac next to this repo)
    PROFILE=se30                   (default: plus; se30 groups frames of several ticks)
    INITIAL_FRAME=false            (default: true; false starts from a black screen)
    APP=MacFlim.bin                (default: release/build/MacFlim.bin)
    LAST_FRAME=1                   (default: 0; seeks from the last frame of the flim, #86)
    SHUFFLE=1                      (default: 0; puts the components in another order, with unknown
                                   ones: the player must find them by type)

Needs hfsutils, ffmpeg and a built flimmaker.
"""

import os
import shutil
import struct
import subprocess
import sys
import tempfile

REPO = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
MAXIVMAC_DIR = os.path.abspath(os.environ.get("MAXIVMAC_DIR", os.path.join(REPO, "..", "maxivmac")))
FLIMMAKER = os.path.join(REPO, "flimmaker")
APP = os.environ.get("APP", os.path.join(REPO, "release", "build", "MacFlim.bin"))
BOOT = os.path.join(REPO, "release", "MacFlim CICD.dsk")
PROFILE = os.environ.get("PROFILE", "plus")
INITIAL_FRAME = os.environ.get("INITIAL_FRAME", "true")
LAST_FRAME = os.environ.get("LAST_FRAME", "0") == "1"
SHUFFLE = os.environ.get("SHUFFLE", "0") == "1"

SECOND = 2000000000  # Scaled cycles in a second of the build script's waits

# Mac II screen, 640x480: a 512x342 flim is centered
FLIM_X, FLIM_Y, FLIM_W, FLIM_H = 64, 69, 512, 342

# Keys pressed once the flim is paused: (script key, what the player does)
#   ('back', ticks) / ('forward', ticks): relative seek, ('percent', p): go to p%
STEPS = [
    ('guest type "0"', ("percent", 0)),
    ('guest type "5"', ("percent", 50)),
    ("guest key right", ("forward", 600)),
    ("guest key left", ("back", 600)),
    ('guest type "9"', ("percent", 90)),
    ("guest key right", ("forward", 600)),  # Past the last seek point: stays
    ("guest key shift-left", ("back", 3600)),
    ('guest type "."', ("forward", 600)),
    ('guest type ","', ("back", 600)),
]

# Same, once the flim is paused on its last frame
LAST_FRAME_STEPS = [
    ("guest key right", ("forward", 600)),  # Already at the end: stays
    ("guest key left", ("back", 600)),
    ("guest key right", ("forward", 600)),  # Past the last seek point: stays
]
LAST_FRAME_TICKS = 400
TICK = 270000000  # Scaled cycles in a tick while a flim plays, measured: much slower than SECOND / 60


def run(args, **kwargs):
    return subprocess.run(args, check=True, capture_output=True, **kwargs)


def shuffle_components(path):
    """Reverses the components of a flim, removes the empty ones, and adds 8 of unknown types"""
    data = open(path, "rb").read()
    count = struct.unpack(">H", data[1026:1028])[0]
    start = 1028 + 10 * count
    components = [(1000 + i, b"unknown") for i in range(8)]
    for i in reversed(range(count)):
        kind, offset, size = struct.unpack(">HII", data[1028 + 10 * i : 1038 + 10 * i])
        if size:
            components.append((kind, data[start + offset : start + offset + size]))
    table, blobs = b"", b""
    for kind, blob in components:
        table += struct.pack(">HII", kind, len(blobs), len(blob))
        blobs += blob + b"\0" * (len(blob) & 1)
    # The checksum is left wrong: neither the player nor flimmaker needs it here
    open(path, "wb").write(data[:1026] + struct.pack(">H", len(components)) + table + blobs)


def lengthen_last_frame(path):
    """Makes the last frame last LAST_FRAME_TICKS, so the script has the time to pause on it.
    Returns the position after it: (frame, tick)"""
    data = bytearray(open(path, "rb").read())
    count = struct.unpack(">H", data[1026:1028])[0]
    start = 1028 + 10 * count
    entries = {}
    for i in range(count):
        kind, offset, size = struct.unpack(">HII", data[1028 + 10 * i : 1038 + 10 * i])
        entries[kind] = (start + offset, size)
    info, movie, toc = entries[0], entries[1], entries[2]
    frames, ticks = struct.unpack(">II", data[info[0] + 6 : info[0] + 14])
    last_size = struct.unpack(">H", data[toc[0] + toc[1] - 2 : toc[0] + toc[1]])[0]
    last = movie[0] + movie[1] - last_size
    last_ticks = struct.unpack(">H", data[last : last + 2])[0]
    data[last : last + 2] = struct.pack(">H", LAST_FRAME_TICKS)
    # The info keeps the old length, so the player still takes a plus flim as single-tick
    open(path, "wb").write(data)
    return frames, ticks - last_ticks + LAST_FRAME_TICKS


def seek_points(path):
    """(frame, tick) of the seek points, and the total ticks, read from the flim"""
    data = open(path, "rb").read()
    count = struct.unpack(">H", data[1026:1028])[0]
    start = 1028 + 10 * count
    components = {}
    for i in range(count):
        kind, offset, size = struct.unpack(">HII", data[1028 + 10 * i : 1038 + 10 * i])
        components[kind] = data[start + offset : start + offset + size]
    total_ticks = struct.unpack(">I", components[0][10:14])[0]
    seek = components[5]
    n = struct.unpack(">I", seek[4:8])[0]
    points = [struct.unpack(">II", seek[8 + 16 * i : 16 + 16 * i]) for i in range(n)]
    return points, total_ticks


def landing(points, total_ticks, current, action):
    """(frame, tick) the player lands on, as FlimSeekFind() and PlaybackReadControls() do"""
    kind, value = action
    if kind == "percent":
        target, forward = total_ticks // 10 * (value // 10), False
    elif kind == "forward":
        target, forward = current[1] + value, True
    else:
        target, forward = max(0, current[1] - value), False
    if forward:
        after = [p for p in points if p[1] >= target]
        return after[0] if after else current
    before = [p for p in points if p[1] <= target]
    return before[-1] if before else (0, 0)


def load_pgm(path):
    data = open(path, "rb").read()
    tokens, i = [], 0
    while len(tokens) < 4:
        while data[i : i + 1].isspace():
            i += 1
        if data[i : i + 1] == b"#":
            while data[i : i + 1] != b"\n":
                i += 1
            continue
        j = i
        while not data[j : j + 1].isspace():
            j += 1
        tokens.append(data[i:j])
        i = j
    i += 1
    w, h = int(tokens[1]), int(tokens[2])
    return bytes(1 if b >= 128 else 0 for b in data[i : i + w * h])


def main():
    keep = "--keep" in sys.argv
    work = tempfile.mkdtemp(prefix="seek_maxivmac.")
    try:
        # The flim: silent, so the player uses the VBL playback (sound is broken in maxivmac)
        flim = os.path.join(work, "test.flim")
        run([FLIMMAKER, os.path.join(REPO, "tests", "test_01.mp4"), "--profile", PROFILE, "--silent", "true",
             "--initial-frame", INITIAL_FRAME, "--seek", "2", "--flim", flim,
             "--tag", "title=A component the player ignores"])
        steps, current = STEPS, (0, 0)
        if LAST_FRAME:
            steps, current = LAST_FRAME_STEPS, lengthen_last_frame(flim)
        if SHUFFLE:
            shuffle_components(flim)
        points, total_ticks = seek_points(flim)
        print(f"{PROFILE}: {len(points)} seek points, {total_ticks} ticks")

        # Disks: a copy of the CICD disk to boot, a disk with MacFlim and the flim
        boot = os.path.join(work, "boot.dsk")
        flims = os.path.join(work, "flims.dsk")
        shutil.copy(BOOT, boot)
        with open(flims, "wb") as f:
            f.truncate(8 * 1024 * 1024)
        run(["hformat", "-l", "Flims", flims])
        run(["hmount", flims])
        try:
            run(["hcopy", "-m", APP, ":MacFlim"])
            run(["hcopy", "-r", flim, ":test"])
            run(["hattrib", "-t", "FLIM", "-c", "FLPL", ":test"])
        finally:
            run(["humount"])

        # The script: open the flim from the Finder, pause it, then seek
        lines = [
            "guest showtext on",
            'wait text "Special"',
            f"wait for {3 * SECOND}",
            "guest mousemove 2 2",
            "guest key Cmd-W",
            f"wait for {2 * SECOND}",
            'guest type "Flims"',
            f"wait for {SECOND}",
            "guest key Cmd-O",
            'wait text "available"',
            f"wait for {2 * SECOND}",
            'guest type "test"',
            f"wait for {2 * SECOND}",
            "guest key Cmd-O",
            f"wait for {30 * SECOND}",
            "guest mousemove 2 2",
            # From 90%, about 250 ticks to the last frame: pause in the middle of it, and let it finish
            *(['guest type "9"', f"wait for {(250 + LAST_FRAME_TICKS // 4) * TICK}"] if LAST_FRAME else []),
            "guest key space",
            f"wait for {LAST_FRAME_TICKS * TICK if LAST_FRAME else SECOND}",
        ]
        for i, (key, _) in enumerate(steps):
            lines += [key, f"wait for {4 * SECOND}", f'guest screenshot "step{i}"']
        lines.append("quit")
        script = os.path.join(work, "test.dbg")
        open(script, "w").write("\n".join(lines) + "\n")

        os.symlink(os.path.join(MAXIVMAC_DIR, "data"), os.path.join(work, "data"))
        print("Running maxivmac (headless)...")
        subprocess.run([os.path.join(MAXIVMAC_DIR, "bld", "macos", "maxivmac"), "--model=MacII",
                        f"--romdir={os.path.join(MAXIVMAC_DIR, 'data', 'roms')}", "--screen=640x480x1", "--headless",
                        "--silent", f"--dbg-script={script}", boot, flims], cwd=work, check=True,
                       capture_output=True, timeout=400)

        # Compare each screenshot with the screen before the frame the player should be at
        failures = 0
        for i, (key, action) in enumerate(steps):
            current = landing(points, total_ticks, current, action)
            shot = os.path.join(work, f"step{i}")
            run(["ffmpeg", "-v", "error", "-y", "-i", shot + ".png", "-vf",
                 f"crop={FLIM_W}:{FLIM_H}:{FLIM_X}:{FLIM_Y},format=gray", shot + ".pgm"])
            expected = os.path.join(work, f"expected{i}.pgm")
            run([FLIMMAKER, flim, "--screen", str(current[0]), expected])
            diff = sum(a != b for a, b in zip(load_pgm(shot + ".pgm"), load_pgm(expected)))
            ok = diff == 0
            failures += not ok
            print(f"{'ok  ' if ok else 'FAIL'} {key:<24} frame {current[0]:>5} (tick {current[1]:>5})"
                  + ("" if ok else f": {diff} pixels differ"))

        print("PASSED" if failures == 0 else f"FAILED ({failures} of {len(steps)})")
        return 0 if failures == 0 else 1
    finally:
        if keep:
            print(f"Files kept in {work}")
        else:
            shutil.rmtree(work, ignore_errors=True)


if __name__ == "__main__":
    sys.exit(main())
