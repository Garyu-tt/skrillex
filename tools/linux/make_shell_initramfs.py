#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Package a supplied static x86-64 BusyBox as a deterministic RAM-only shell.

This tool inspects bytes; it never executes BusyBox or a guest. ELF validation
does not establish BusyBox applet availability or Skrillex CPU compatibility.
The separate make_smoke_initramfs.py witness and its inputs remain unchanged.
"""

import argparse
import gzip
import hashlib
import io
import json
import os
from pathlib import Path
import platform
import stat
import struct
import zlib


MAX_BUSYBOX_BYTES = 8 * 1024 * 1024
MAX_LOAD_BYTES = 64 * 1024 * 1024
MAX_PROGRAM_HEADERS = 128
MAX_DYNAMIC_BYTES = 64 * 1024
USER_ADDRESS_END = 1 << 47
IMAGE_NAME = "initramfs-shell.cpio.gz"
APPLET_LINKS = tuple(sorted((
    "cat", "cttyhack", "echo", "ls", "mkdir", "mount", "printf", "pwd",
    "setsid", "sh", "sleep", "uname",
)))
INIT = b"""#!/bin/sh
export PATH=/bin HOME=/root TERM=vt100 LC_ALL=C
export PS1='skrillex-p0# '
exec </dev/console >/dev/console 2>&1
/bin/busybox mount -t proc proc /proc || echo 'P0 init: proc mount failed'
/bin/busybox mount -t sysfs sysfs /sys || echo 'P0 init: sysfs mount failed'
cd /root || cd /
printf 'Skrillex P0 RAM shell; type commands after the prompt.\\n'
# PID 1 waits for and reaps its foreground session, then respawns on EOF/exit.
while :; do
    /bin/busybox setsid /bin/busybox cttyhack /bin/sh -i
    printf 'P0 init: shell exited; restarting.\\n'
    /bin/busybox sleep 1
done
"""


def sha256(data):
    return hashlib.sha256(data).hexdigest()


def validate_busybox(data):
    """Check a bounded ELF load image, including static PIE without DT_NEEDED."""
    if not 64 <= len(data) <= MAX_BUSYBOX_BYTES:
        raise ValueError("BusyBox must be an ELF file of 64 bytes through 8 MiB")
    header = struct.unpack_from("<16sHHIQQQIHHHHHH", data)
    (ident, kind, machine, version, entry, phoff, _shoff, _flags, ehsize,
     phentsize, phnum, _shentsize, _shnum, _shstrndx) = header
    if ident[:7] != b"\x7fELF\x02\x01\x01" or machine != 62 or version != 1:
        raise ValueError("BusyBox must be ELF64 little-endian x86-64, version 1")
    if kind not in (2, 3) or ehsize != 64:
        raise ValueError("BusyBox must be an ELF executable or static PIE")
    if (phentsize != 56 or not 1 <= phnum <= MAX_PROGRAM_HEADERS or
            phoff < ehsize or phoff > len(data) or
            phnum * phentsize > len(data) - phoff):
        raise ValueError("invalid or out-of-bounds ELF program header table")

    loads = []
    dynamic = None
    dynamic_location = None
    for index in range(phnum):
        (ptype, flags, offset, address, _physical, filesz, memsz,
         alignment) = struct.unpack_from("<IIQQQQQQ", data, phoff + index * phentsize)
        if ptype == 3:  # PT_INTERP
            raise ValueError("PT_INTERP requires a dynamic loader; supply static BusyBox")
        if ptype not in (1, 2):
            continue
        if offset > len(data) or filesz > len(data) - offset or filesz > memsz:
            raise ValueError("ELF segment extends beyond the supplied file")
        if ptype == 2:  # PT_DYNAMIC: static PIE may have its own relocations.
            if dynamic is not None or not filesz or filesz > MAX_DYNAMIC_BYTES or filesz % 16:
                raise ValueError("invalid or excessive ELF dynamic table")
            dynamic = data[offset:offset + filesz]
            dynamic_location = (offset, address, filesz)
            continue
        if (not memsz or memsz > MAX_LOAD_BYTES or
                address >= USER_ADDRESS_END or memsz > USER_ADDRESS_END - address):
            raise ValueError("invalid or excessive ELF load segment")
        if alignment > MAX_LOAD_BYTES or (alignment > 1 and (
                alignment & (alignment - 1) or address % alignment != offset % alignment)):
            raise ValueError("invalid ELF load alignment")
        loads.append((address, memsz, filesz, flags, offset))

    if not loads or not any(flags & 1 and address <= entry < address + filesz
                            for address, _memsz, filesz, flags, _offset in loads):
        raise ValueError("ELF entry is not in a file-backed executable load segment")
    low = min(segment[0] for segment in loads)
    high = max(segment[0] + segment[1] for segment in loads)
    if high - low > MAX_LOAD_BYTES or sum(segment[1] for segment in loads) > MAX_LOAD_BYTES:
        raise ValueError("ELF mapped extent exceeds the 64 MiB shell limit")
    if dynamic is not None:
        dyn_offset, dyn_address, dyn_size = dynamic_location
        if not any(dyn_offset >= offset and dyn_offset - offset + dyn_size <= filesz and
                   dyn_address == address + dyn_offset - offset
                   for address, _memsz, filesz, _flags, offset in loads):
            raise ValueError("ELF dynamic table is not backed by its declared load mapping")
        for offset in range(0, len(dynamic), 16):
            tag, _value = struct.unpack_from("<qQ", dynamic, offset)
            if tag == 0:  # DT_NULL
                break
            if tag == 1:  # DT_NEEDED
                raise ValueError("DT_NEEDED requires shared libraries; supply static BusyBox")
        else:
            raise ValueError("ELF dynamic table has no DT_NULL terminator")
    return {"class": "ELF64", "byte_order": "little", "machine": "x86-64",
            "type": "ET_EXEC" if kind == 2 else "ET_DYN",
            "entry": f"0x{entry:x}", "load_segments": len(loads),
            "mapped_extent_bytes": high - low,
            "pt_interp": False, "dt_needed": False}


def read_busybox(path):
    # Refuse nonregular inputs before opening a FIFO or device. Recheck the
    # opened file and read a bounded snapshot; hashes bind exactly these bytes.
    if not stat.S_ISREG(path.stat().st_mode):
        raise ValueError("BusyBox input must be a regular file")
    # The pathname may change after stat. Nonblocking open prevents a swapped
    # FIFO from hanging before fstat can reject it. O_BINARY preserves bytes
    # on Windows, where POSIX FIFOs and O_NONBLOCK are unavailable.
    flags = os.O_RDONLY | getattr(os, "O_NONBLOCK", 0) | getattr(os, "O_BINARY", 0)
    with os.fdopen(os.open(path, flags), "rb") as stream:
        info = os.fstat(stream.fileno())
        if not stat.S_ISREG(info.st_mode) or info.st_size > MAX_BUSYBOX_BYTES:
            raise ValueError("BusyBox input must be a regular file no larger than 8 MiB")
        data = stream.read(MAX_BUSYBOX_BYTES + 1)
    return data, validate_busybox(data)


def entries(busybox):
    # (name, mode, payload, device major, device minor). No host ownership,
    # permission, timestamp, basename or directory enumeration enters the image.
    result = [(name, 0o40755, b"", 0, 0) for name in ("bin", "dev", "proc", "sys")]
    result += [("root", 0o40700, b"", 0, 0), ("tmp", 0o41777, b"", 0, 0),
               ("bin/busybox", 0o100755, busybox, 0, 0),
               ("init", 0o100755, INIT, 0, 0),
               ("dev/console", 0o20600, b"", 5, 1),
               ("dev/null", 0o20666, b"", 1, 3),
               ("dev/tty", 0o20666, b"", 5, 0),
               ("dev/ttyS0", 0o20600, b"", 4, 64)]
    result += [("bin/" + name, 0o120777, b"busybox", 0, 0) for name in APPLET_LINKS]
    return sorted(result, key=lambda item: item[0])


def pad(data, alignment):
    return data + bytes(-len(data) % alignment)


def newc_entry(name, inode, mode, payload=b"", major=0, minor=0):
    encoded_name = name.encode("ascii") + b"\0"
    links = 2 if stat.S_ISDIR(mode) else 1
    fields = (inode, mode, 0, 0, links, 0, len(payload), 0, 0,
              major, minor, len(encoded_name), 0)
    header = b"070701" + "".join(f"{field:08x}" for field in fields).encode("ascii")
    return pad(header + encoded_name, 4) + pad(payload, 4)


def build(busybox_path, output):
    busybox, elf = read_busybox(busybox_path)
    tree = entries(busybox)
    archive = b"".join(newc_entry(name, index, mode, data, major, minor)
                       for index, (name, mode, data, major, minor) in enumerate(tree, 1))
    archive = pad(archive + newc_entry("TRAILER!!!", 0, 0), 512)
    compressed = io.BytesIO()
    with gzip.GzipFile(filename="", fileobj=compressed, mode="wb", mtime=0,
                       compresslevel=9) as stream:
        stream.write(archive)
    image = compressed.getvalue()
    manifest = {
        "format_version": 1,
        "purpose": "Skrillex P0 RAM-only interactive shell input",
        "generator": {"path": "tools/linux/make_shell_initramfs.py",
                      "sha256": sha256(Path(__file__).read_bytes()),
                      "python": platform.python_version(),
                      "zlib": zlib.ZLIB_RUNTIME_VERSION},
        "busybox": {"bytes": len(busybox), "sha256": sha256(busybox), "elf": elf,
                    "required_applets": list(APPLET_LINKS), "applets_verified": False},
        "compatibility": {
            "elf_load_format_validated": True,
            "cpu_compatibility_verified": False,
            "guest_execution_performed": False,
            "physical_execution_verified": False,
            "note": "ELF validation does not prove BusyBox applets or Skrillex CPU compatibility; "
                    "SSE/SSE2 and full x87 support are not established by this image.",
        },
        "archive": {"format": "newc", "bytes": len(archive), "sha256": sha256(archive),
                    "uid": 0, "gid": 0, "mtime": 0},
        "output": {"name": IMAGE_NAME, "bytes": len(image), "sha256": sha256(image),
                   "compression": "gzip", "level": 9, "mtime": 0, "filename": ""},
        "entries": [{"name": name, "mode": f"{mode:06o}", "bytes": len(data),
                     "sha256": sha256(data), "device_major": major, "device_minor": minor}
                    for name, mode, data, major, minor in tree],
    }
    metadata = (json.dumps(manifest, sort_keys=True, indent=2) + "\n").encode("utf-8")

    # Exclusive directory creation also refuses files and dangling symlinks.
    # Validate/assemble everything first. A failed write leaves a fresh partial
    # directory for inspection; never replace or clean up someone else's path.
    output.mkdir()
    with (output / IMAGE_NAME).open("xb") as stream:
        stream.write(image)
    with (output / "manifest.json").open("xb") as stream:
        stream.write(metadata)
    return manifest


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--busybox", required=True, type=Path,
                        help="supplied static x86-64 BusyBox; never executed by this tool")
    parser.add_argument("output", type=Path, help="new output directory; its parent must exist")
    args = parser.parse_args()
    try:
        manifest = build(args.busybox, args.output)
    except (OSError, ValueError) as error:
        parser.exit(1, f"{error}\n")
    print(f"{IMAGE_NAME}: {manifest['output']['bytes']} bytes, SHA256 {manifest['output']['sha256']}")
    print("Image only: CPU/applet compatibility and physical execution remain unverified.")


if __name__ == "__main__":
    main()
