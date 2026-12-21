#!/usr/bin/env python3
"""Check HFS disk images for the CDEF virus, and optionally clean them.

The CDEF virus (see issue #58) lives only in the invisible "Desktop" file
of a volume, as a CDEF resource (ID 1, 510 bytes). Applications are never
infected.

Usage:
    release/cdef_check.py IMAGE...           check images
    release/cdef_check.py --clean IMAGE...   check, then clean infected images

Check reports, for each image:
  - any code resource (CDEF, WDEF, ...) inside a "Desktop" file
    (a Desktop file never legitimately holds code; WDEF is a sibling virus)
  - any copy of the known CDEF virus anywhere in the raw image bytes,
    including free space left by deleted files

Clean deletes the Desktop file (the classic "rebuild the desktop" cure;
the Finder recreates it), zeroes the free space, then verifies that every
other file is byte-identical and that the image is clean.

Exit status: 0 if all images are clean (after cleaning, with --clean),
1 if any image is infected, 2 on usage or tool errors.

Requires hfsutils (hmount, hls, hcopy, hdel, hvol, humount).
Checks always run on a temporary copy, as hfsutils mounts read/write.
"""

import hashlib
import os
import shutil
import struct
import subprocess
import sys
import tempfile

# Fingerprint of the CDEF virus payload found in the MacFlim disks.
VIRUS_SIZE = 510
VIRUS_PREFIX = bytes.fromhex("600e00004344454600010000")  # bra.s, 'CDEF', ID 1
VIRUS_SHA256 = "e3f66527e6514d55b376e79239b3eb6c078ef492940450076c977e82048f1506"

# Resource types that are code and have no business in a Desktop file.
CODE_TYPES = {"CDEF", "WDEF", "MDEF", "LDEF", "CODE", "INIT", "DRVR", "PACK"}


class ToolError(Exception):
    pass


def hfs(*args, check=True):
    r = subprocess.run(args, capture_output=True)
    if check and r.returncode != 0:
        shown = " ".join(a.decode("mac_roman") if isinstance(a, bytes) else a for a in args)
        raise ToolError(f"{shown}: {r.stderr.decode(errors='replace').strip()}")
    return r


def mount(path):
    if hfs("hmount", path, check=False).returncode == 0:
        return
    for partition in range(1, 5):  # hard disk images
        if hfs("hmount", path, str(partition), check=False).returncode == 0:
            return
    raise ToolError(f"cannot mount {path} as an HFS volume")


def list_files(directory=b":"):
    """All files (invisible ones included) under an HFS directory.

    Paths are raw Mac Roman bytes: decoding them would mangle names
    such as "Netscape Navigator™ 2.01 Folder" when passed back to hfsutils.
    """
    out = hfs("hls", "-a", "-1", "-F", directory).stdout
    for name in out.splitlines():
        if name.endswith(b":"):
            yield from list_files(directory + name)
        else:
            yield directory + name.rstrip(b"*")  # -F marks applications with '*'


def display(hfs_path):
    return hfs_path.decode("mac_roman")


def read_forks(hfs_path, tmpdir):
    """(data fork, resource fork) of an HFS file, via MacBinary."""
    out = os.path.join(tmpdir, "file.bin")
    if os.path.exists(out):
        os.remove(out)
    if hfs("hcopy", "-m", hfs_path, out, check=False).returncode != 0:
        return None
    with open(out, "rb") as f:
        mb = f.read()
    data_len, rsrc_len = struct.unpack(">II", mb[83:91])
    rsrc_start = 128 + (data_len + 127) // 128 * 128
    return mb[128:128 + data_len], mb[rsrc_start:rsrc_start + rsrc_len]


def resource_types(fork):
    """Resource types in a resource fork, as a set of strings."""
    if len(fork) < 16:
        return set()
    map_off, map_len = struct.unpack(">II", fork[4:8] + fork[12:16])
    rmap = fork[map_off:map_off + map_len]
    if len(rmap) < 30:
        return set()
    type_list = rmap[struct.unpack(">H", rmap[24:26])[0]:]
    count = struct.unpack(">h", type_list[:2])[0] + 1
    return {type_list[2 + 8 * i:6 + 8 * i].decode("mac_roman") for i in range(count)}


def raw_virus_offsets(image_bytes):
    offsets = []
    pos = image_bytes.find(VIRUS_PREFIX)
    while pos != -1:
        candidate = image_bytes[pos:pos + VIRUS_SIZE]
        if hashlib.sha256(candidate).hexdigest() == VIRUS_SHA256:
            offsets.append(pos)
        pos = image_bytes.find(VIRUS_PREFIX, pos + 1)
    return offsets


def scan_mounted(tmpdir):
    """(suspicious Desktop findings, manifest {path: sha1 of both forks})."""
    findings = []
    manifest = {}
    for path in list_files():
        forks = read_forks(path, tmpdir)
        if forks is None:
            continue
        manifest[display(path)] = hashlib.sha1(forks[0] + b"\0" + forks[1]).hexdigest()
        if path.split(b":")[-1] == b"Desktop":
            code = sorted(resource_types(forks[1]) & CODE_TYPES)
            if code:
                findings.append(f"{display(path)} contains code resources: {', '.join(code)}")
    return findings, manifest


def check(image):
    """(findings, manifest) for an image, working on a temporary copy.

    manifest is None when the image is not HFS (e.g. 400K MFS floppies):
    then only the raw byte check is done.
    """
    with tempfile.TemporaryDirectory() as tmpdir:
        copy = os.path.join(tmpdir, "image.dsk")
        shutil.copyfile(image, copy)
        with open(copy, "rb") as f:
            raw = raw_virus_offsets(f.read())
        try:
            mount(copy)
        except ToolError:
            findings, manifest = [], None
        else:
            try:
                findings, manifest = scan_mounted(tmpdir)
            finally:
                hfs("humount", check=False)
    findings += [f"CDEF virus bytes at raw offset {off:#x}" for off in raw]
    return findings, manifest


def zero_free_space(tmpdir):
    vol = hfs("hvol").stdout.decode("mac_roman")
    free = next(int(w) for line in vol.splitlines() if "bytes free" in line
                for w in line.split() if w.isdigit())
    filler = os.path.join(tmpdir, "zero.bin")
    with open(filler, "wb") as f:
        f.write(bytes(free))
    hfs("hcopy", "-r", filler, ":cdef_check zero fill")
    hfs("hdel", ":cdef_check zero fill")


def clean(image, before):
    with tempfile.TemporaryDirectory() as tmpdir:
        mount(image)
        try:
            if "Desktop" in hfs("hls", "-a", "-1", ":").stdout.decode("mac_roman").splitlines():
                hfs("hdel", ":Desktop")
            zero_free_space(tmpdir)
        finally:
            hfs("humount", check=False)
    findings, after = check(image)
    expected = {p: h for p, h in before.items() if p != ":Desktop"}
    if after != expected:
        changed = sorted(set(after.items()) ^ set(expected.items()))
        findings.append(f"unexpected file changes: {changed}")
    return findings


def main(argv):
    do_clean = "--clean" in argv
    images = [a for a in argv if a != "--clean"]
    if not images or any(a.startswith("-") for a in images):
        print(__doc__, file=sys.stderr)
        return 2
    status = 0
    for image in images:
        try:
            findings, manifest = check(image)
            if manifest is None:
                print(f"{image}: not an HFS volume, raw byte check only")
                if findings and do_clean:
                    findings.append("cannot clean a non-HFS image")
            if findings and do_clean and manifest is not None:
                print(f"{image}: INFECTED, cleaning")
                for f in findings:
                    print(f"    {f}")
                findings = clean(image, manifest)
                print(f"{image}: {'cleaning FAILED' if findings else 'cleaned, all other files unchanged'}")
            else:
                print(f"{image}: {'INFECTED' if findings else 'clean'}")
            for f in findings:
                print(f"    {f}")
            if findings:
                status = max(status, 1)
        except (ToolError, OSError) as e:
            print(f"{image}: ERROR {e}", file=sys.stderr)
            status = 2
    return status


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
