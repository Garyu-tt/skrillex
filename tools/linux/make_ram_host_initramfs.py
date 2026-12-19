#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Package supplied inputs for one RAM-only physical ARM64 Linux host sample.

No input is executed, downloaded or installed. This is separate from the x86
guest shell builder and does not establish a successful boot or CPU compatibility.
"""

import argparse
import gzip
import io
import json
import os
from pathlib import Path, PurePosixPath
import platform
import stat
import struct
import zlib

from make_shell_initramfs import newc_entry, pad, sha256


HERE = Path(__file__).resolve().parent
RAW_NAME = "initramfs-host.cpio.gz"
FIRMWARE = {
    "tegra21x_xusb_firmware": (124416, "81aa87872bbe7245b173d6de9e7585ae7110aad5fd2fd0a4c6e6939705875d40"),
    "tegra210b01_xusb_firmware": (122368, "de36635ad5680fdcd483dde9fe10b9bdf54633325bdc17bc7ce011e0742be6d3"),
}
SCRIPTS = ("init", "usb-setup.sh", "host-shell.sh", "run-sample.sh")
INTERACTIVE_SCRIPTS = ("host-shell.sh", "run-sample.sh", "guest-state.sh",
                       "guest-send.sh", "guest-follow.sh", "guest-console.sh")
APPLETS = tuple(sorted((
    "cat", "dmesg", "echo", "getty", "grep", "head", "hexdump", "ip", "kill",
    "ln", "ls", "mkdir", "mount", "printf", "ps", "pwd", "sh", "sha256sum",
    "sleep", "stty", "tail", "timeout", "tr", "uname",
)))
MAX_ELF = 32 * 1024 * 1024
INTERACTIVE_APPLETS = tuple(sorted(set(APPLETS) | {"dd", "mkfifo", "mv", "rmdir", "wc"}))
MAX_KERNEL = 64 * 1024 * 1024
MAX_INITRD = 16 * 1024 * 1024
MAX_ARCHIVE = 128 * 1024 * 1024


def read_regular(path, limit):
    if not stat.S_ISREG(path.stat().st_mode):
        raise ValueError(f"input must be a regular file: {path}")
    with path.open("rb") as stream:
        info = os.fstat(stream.fileno())
        if not stat.S_ISREG(info.st_mode) or not 0 < info.st_size <= limit:
            raise ValueError(f"input is empty, nonregular or exceeds {limit} bytes: {path}")
        data = stream.read(limit + 1)
    if not 0 < len(data) <= limit:
        raise ValueError(f"input exceeds the bounded snapshot limit: {path}")
    return data


def validate_aarch64(data):
    if not 64 <= len(data) <= MAX_ELF:
        raise ValueError("ARM host executable must be 64 bytes through 32 MiB")
    (ident, kind, machine, version, entry, phoff, _shoff, _flags, ehsize,
     phentsize, phnum, _shentsize, _shnum, _shstrndx) = struct.unpack_from("<16sHHIQQQIHHHHHH", data)
    if ident[:7] != b"\x7fELF\x02\x01\x01" or machine != 183 or version != 1:
        raise ValueError("host executable must be ELF64 little-endian AArch64")
    # AAELF64 defines no processor-specific e_flags.
    if _flags != 0:
        raise ValueError("invalid AArch64 ELF flags: expected zero")
    if kind not in (2, 3) or ehsize != 64:
        raise ValueError("host executable must be ET_EXEC or static PIE")
    if (phentsize != 56 or not 1 <= phnum <= 128 or phoff < 64 or
            phoff > len(data) or phnum * phentsize > len(data) - phoff):
        raise ValueError("invalid ELF program header table")
    loads = []
    dynamic = None
    for index in range(phnum):
        ptype, flags, offset, address, _physical, filesz, memsz, align = struct.unpack_from(
            "<IIQQQQQQ", data, phoff + index * phentsize)
        if ptype == 3:
            raise ValueError("PT_INTERP requires a loader; supply a static executable")
        if ptype not in (1, 2):
            continue
        if offset > len(data) or filesz > len(data) - offset or filesz > memsz:
            raise ValueError("invalid ELF segment file bounds")
        if ptype == 2:
            if dynamic is not None or not filesz or filesz > 65536 or filesz % 16:
                raise ValueError("invalid ELF dynamic table")
            dynamic = (offset, address, filesz)
            continue
        if not memsz or memsz > MAX_ARCHIVE or address >= 1 << 39 or memsz > (1 << 39) - address:
            raise ValueError("invalid or excessive ELF load range")
        if align > MAX_ARCHIVE or (align > 1 and (align & (align - 1) or address % align != offset % align)):
            raise ValueError("invalid ELF load alignment")
        loads.append((address, memsz, filesz, flags, offset))
    if not loads or not any(flags & 1 and address <= entry < address + filesz
                            for address, _memsz, filesz, flags, _offset in loads):
        raise ValueError("ELF entry is not in an executable file-backed segment")
    low, high = min(x[0] for x in loads), max(x[0] + x[1] for x in loads)
    if high - low > MAX_ARCHIVE or sum(x[1] for x in loads) > MAX_ARCHIVE:
        raise ValueError("excessive ELF mapped extent")
    if dynamic is not None:
        offset, address, size = dynamic
        if not any(offset >= loff and offset - loff + size <= filesz and address == addr + offset - loff
                   for addr, _memsz, filesz, _flags, loff in loads):
            raise ValueError("dynamic table is not backed by its declared load mapping")
        for at in range(offset, offset + size, 16):
            tag, _value = struct.unpack_from("<qQ", data, at)
            if tag == 0:
                break
            if tag == 1:
                raise ValueError("DT_NEEDED requires shared libraries")
        else:
            raise ValueError("dynamic table has no DT_NULL terminator")
    return {"class": "ELF64", "byte_order": "little", "machine": "AArch64", "machine_number": 183,
            "type": "ET_EXEC" if kind == 2 else "ET_DYN", "entry": f"0x{entry:x}",
            "load_segments": len(loads), "mapped_extent_bytes": high - low,
            "pt_interp": False, "dt_needed": False}


def validate_kernel(data):
    if not 4096 <= len(data) <= MAX_KERNEL or data[0x1fe:0x200] != b"\x55\xaa" or data[0x202:0x206] != b"HdrS":
        raise ValueError("guest kernel must contain a bounded x86 bzImage setup header")
    version, flags = struct.unpack_from("<H", data, 0x206)[0], struct.unpack_from("<H", data, 0x236)[0]
    if version < 0x20c or not flags & 1:
        raise ValueError("guest bzImage must advertise the 64-bit kernel boot protocol")
    setup_bytes = ((data[0x1f1] or 4) + 1) * 512
    if setup_bytes >= len(data):
        raise ValueError("guest bzImage has no protected-mode payload")
    return {"boot_protocol": f"0x{version:04x}", "xloadflags": flags, "setup_bytes": setup_bytes}


def validate_guest_initramfs(data):
    try:
        with gzip.GzipFile(fileobj=io.BytesIO(data), mode="rb") as stream:
            archive = stream.read(MAX_ARCHIVE + 1)
    except (OSError, EOFError, zlib.error) as error:
        raise ValueError(f"guest initramfs is not a valid gzip stream: {error}") from error
    if len(archive) > MAX_ARCHIVE:
        raise ValueError("guest initramfs exceeds the decompression limit")
    offset, paths, has_init = 0, set(), False
    while True:
        if archive[offset:offset + 6] != b"070701" or offset + 110 > len(archive):
            raise ValueError("guest initramfs is not a complete newc archive")
        try:
            fields = [int(archive[offset + 6 + 8 * n:offset + 14 + 8 * n], 16) for n in range(13)]
        except ValueError as error:
            raise ValueError("invalid guest newc header") from error
        mode, size, namesize = fields[1], fields[6], fields[11]
        name_at, name_end = offset + 110, offset + 110 + namesize
        data_at = (name_end + 3) & ~3
        next_entry = (data_at + size + 3) & ~3
        if not 1 <= namesize <= 4096 or name_end > len(archive) or next_entry > len(archive):
            raise ValueError("guest newc entry is truncated or excessive")
        raw_name = archive[name_at:name_end]
        if raw_name[-1] != 0 or b"\0" in raw_name[:-1]:
            raise ValueError("invalid guest newc name")
        try:
            name = raw_name[:-1].decode("ascii")
        except UnicodeError as error:
            raise ValueError("guest newc paths must be ASCII") from error
        if name == "TRAILER!!!":
            if size or any(archive[next_entry:]) or not has_init:
                raise ValueError("guest archive requires executable /init and a clean trailer")
            return {"archive_bytes": len(archive), "archive_sha256": sha256(archive), "entries": len(paths)}
        path = PurePosixPath(name)
        if not name or path.is_absolute() or ".." in path.parts or str(path) != name or name in paths:
            raise ValueError("unsafe, duplicate or noncanonical guest newc path")
        paths.add(name)
        has_init |= name == "init" and stat.S_ISREG(mode) and bool(mode & 0o111)
        offset = next_entry


def legacy_ramdisk(image):
    # U-Boot legacy header: 7 big-endian uint32, four uint8, 32-byte name.
    header = struct.pack(">7I4B32s", 0x27051956, 0, 0, len(image), 0, 0,
                         zlib.crc32(image), 5, 22, 3, 1, b"Exoboot P0 RAM host")
    header = header[:4] + struct.pack(">I", zlib.crc32(header)) + header[8:]
    return header + image


def build(busybox_path, replay_path, kernel_path, initrd_path, firmware_dir, output,
          *, interactive_guest=False, guest_layout=None):
    if type(interactive_guest) is not bool:
        raise ValueError("interactive_guest must be a boolean")
    if guest_layout is not None and not interactive_guest:
        raise ValueError("guest layout requires --interactive-guest")
    if guest_layout not in (None, "legacy128", "profile16"):
        raise ValueError("guest layout must be legacy128 or profile16")
    if interactive_guest:
        guest_layout = guest_layout or "legacy128"
    supplied = {
        "p0/busybox": read_regular(busybox_path, 8 * 1024 * 1024),
        "p0/ld16-fixed-replay": read_regular(replay_path, MAX_ELF),
        "guest/bzImage": read_regular(kernel_path, MAX_KERNEL),
        "guest/initramfs.gz": read_regular(initrd_path, MAX_INITRD),
    }
    checks = {name: validate_aarch64(supplied[name]) for name in ("p0/busybox", "p0/ld16-fixed-replay")}
    checks["guest/bzImage"] = validate_kernel(supplied["guest/bzImage"])
    checks["guest/initramfs.gz"] = validate_guest_initramfs(supplied["guest/initramfs.gz"])
    for name, (size, digest) in FIRMWARE.items():
        data = read_regular(firmware_dir / name, size)
        if len(data) != size or sha256(data) != digest:
            raise ValueError(f"firmware does not match the recovered stock kernel input: {name}")
        supplied["lib/firmware/" + name] = data
    scripts = {name: read_regular(HERE / "ram_host" / name, 65536) for name in SCRIPTS}
    applets = APPLETS
    if interactive_guest:
        scripts.update({name: read_regular(HERE / "ram_host" / "v2" / name, 65536)
                        for name in INTERACTIVE_SCRIPTS})
        if scripts["run-sample.sh"].count(b"@GUEST_LAYOUT@") != 1:
            raise ValueError("interactive sample requires exactly one layout marker")
        scripts["run-sample.sh"] = scripts["run-sample.sh"].replace(
            b"@GUEST_LAYOUT@", guest_layout.encode("ascii"))
        applets = INTERACTIVE_APPLETS
    if any(not data.startswith(b"#!/p0/busybox sh\n") for data in scripts.values()):
        raise ValueError("host scripts require the packaged static ARM64 interpreter")
    input_hashes = "".join(f"{sha256(data)}  /{name}\n" for name, data in sorted(supplied.items())).encode("ascii")
    directories = ("dev", "etc", "guest", "lib", "lib/firmware", "p0", "p0/bin", "proc", "run", "run/p0", "sys")
    tree = [(name, 0o40755, b"", 0, 0) for name in directories]
    tree += [("root", 0o40700, b"", 0, 0), ("tmp", 0o41777, b"", 0, 0),
             ("dev/console", 0o20600, b"", 5, 1), ("dev/null", 0o20666, b"", 1, 3),
             ("dev/tty", 0o20666, b"", 5, 0), ("dev/tty0", 0o20600, b"", 4, 0),
             ("p0/inputs.sha256", 0o100444, input_hashes, 0, 0)]
    tree += [(name, 0o100755 if name.startswith("p0/") else 0o100444, data, 0, 0)
             for name, data in supplied.items()]
    tree += [("init" if name == "init" else "p0/" + name, 0o100755, data, 0, 0)
             for name, data in scripts.items()]
    tree += [("p0/bin/" + name, 0o120777, b"../busybox", 0, 0) for name in applets]
    tree.sort(key=lambda item: item[0])
    archive = b"".join(newc_entry(name, index, mode, data, major, minor)
                       for index, (name, mode, data, major, minor) in enumerate(tree, 1))
    archive = pad(archive + newc_entry("TRAILER!!!", 0, 0), 512)
    if len(archive) > MAX_ARCHIVE:
        raise ValueError("host archive exceeds the 128 MiB packaging limit")
    compressed = io.BytesIO()
    with gzip.GzipFile(filename="", fileobj=compressed, mode="wb", mtime=0, compresslevel=9) as stream:
        stream.write(archive)
    image = compressed.getvalue()
    wrapped = legacy_ramdisk(image)
    outputs = {RAW_NAME: image, "initramfs": wrapped}
    manifest = {
        "format_version": 1, "purpose": "RAM-only ARM64 Linux host for one physical Skrillex sample",
        "generator": {"path": "tools/linux/make_ram_host_initramfs.py", "sha256": sha256(Path(__file__).read_bytes()),
                      "packing_helper_sha256": sha256((HERE / "make_shell_initramfs.py").read_bytes()),
                      "python": platform.python_version(), "zlib": zlib.ZLIB_RUNTIME_VERSION},
        "inputs": [{"archive_path": name, "bytes": len(data), "sha256": sha256(data),
                    "format_validation": checks.get(name, {"matches_recovered_stock_firmware": True})}
                   for name, data in sorted(supplied.items())],
        "required_busybox_applets": list(applets), "applets_verified_by_generator": False,
        "scripts": {name: sha256(data) for name, data in sorted(scripts.items())},
        "archive": {"format": "newc", "bytes": len(archive), "sha256": sha256(archive), "mtime": 0, "uid": 0, "gid": 0},
        "outputs": {name: {"bytes": len(data), "sha256": sha256(data)} for name, data in outputs.items()},
        "legacy_ramdisk": {"name": "Exoboot P0 RAM host", "timestamp": 0, "load": 0, "entry": 0,
                           "os": 5, "arch": 22, "type": 3, "compression": 1,
                           "header_crc32": f"{struct.unpack_from('>I', wrapped, 4)[0]:08x}",
                           "payload_crc32": f"{zlib.crc32(image):08x}", "payload": RAW_NAME},
        "sample": {"guest_mib": 1536, "retired_limit": 32768, "max_calls": 64, "progress": 8192,
                   "engine": "native", "profile16": True, "timeout_seconds": 30, "kill_after_seconds": 5,
                   "automatic_runs": 1, "guest_stdin": "/dev/null", "disks": []},
        "scope": {"input_execution_performed": False, "physical_execution_verified": False,
                  "guest_shell_verified": False, "baremetal_receiver_verified": False,
                  "note": "ELF/header validation is not CPU or boot compatibility evidence. USB shell is HOST ARM64. "
                          "Only RAM paths are used; no SD mount, rootfs transition, reboot or repeated automatic sample."},
        "entries": [{"name": name, "mode": f"{mode:06o}", "bytes": len(data), "sha256": sha256(data),
                     "device_major": major, "device_minor": minor} for name, mode, data, major, minor in tree],
    }
    if interactive_guest:
        manifest["format_version"] = 2
        manifest["purpose"] = "RAM-only ARM64 Linux host for one bounded interactive Skrillex sample"
        manifest["sample"] = {
            "guest_layout": guest_layout, "guest_mib": 128 if guest_layout == "legacy128" else 1536,
            "retired_limit": 3200000000, "max_calls": 440000, "progress": 4000000,
            "engine": "native", "profile16": guest_layout == "profile16",
            "timeout_seconds": 600, "kill_after_seconds": 5, "automatic_runs": 1,
            "guest_stdin": "/run/p0/guest-v2/input FIFO, parent keeper until child exit",
            "serial_stdin": True, "disks": [],
            "cmdline": "console=ttyS0,115200 earlyprintk=serial,ttyS0,115200 nokaslr "
                       "maxcpus=1 rdinit=/init nolapic noapic acpi=off hpet=disable",
        }
        manifest["interactive_console"] = {
            "command": "/p0/guest-console.sh", "escape_line": "~.",
            "host_terminal_echo": False, "guest_stdout": "/run/p0/guest-v2/serial.log",
            "runner_stderr": "/run/p0/guest-v2/runner.log",
            "send_line_max_bytes": 512, "send_timeout_seconds": 2, "send_kill_after_seconds": 1,
            "live_identity": "PID plus Linux proc starttime; reject exit or final raw-status",
            "console_exit": "Restore host terminal; no guest kill, restart or cap extension",
            "queued_input_on_exit": "Bounded discard of queued guest input before restoring host terminal; no input is evaluated by the console",
            "qualification": "Transport only; host input echo and send success are not guest responses.",
        }
    metadata = (json.dumps(manifest, sort_keys=True, indent=2) + "\n").encode("utf-8")
    # Complete validation before exclusive creation. Interrupted writes leave a
    # fresh partial directory for inspection, never a silently replaced result.
    output.mkdir()
    for name, data in {**outputs, "manifest.json": metadata}.items():
        with (output / name).open("xb") as stream:
            stream.write(data)
    return manifest


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--busybox", required=True, type=Path)
    parser.add_argument("--replay", required=True, type=Path)
    parser.add_argument("--guest-kernel", required=True, type=Path)
    parser.add_argument("--guest-initramfs", required=True, type=Path)
    parser.add_argument("--firmware-dir", required=True, type=Path)
    parser.add_argument("--interactive-guest", action="store_true",
                        help="opt in to one bounded v2 sample and a separate guest console")
    parser.add_argument("--guest-layout", choices=("legacy128", "profile16"),
                        help="requires --interactive-guest; v2 defaults to legacy128")
    parser.add_argument("output", type=Path, help="fresh directory beneath an existing parent")
    args = parser.parse_args()
    try:
        manifest = build(args.busybox, args.replay, args.guest_kernel, args.guest_initramfs,
                         args.firmware_dir, args.output, interactive_guest=args.interactive_guest,
                         guest_layout=args.guest_layout)
    except (OSError, ValueError) as error:
        parser.exit(1, f"{error}\n")
    for name, item in manifest["outputs"].items():
        print(f"{name}: {item['bytes']} bytes, SHA256 {item['sha256']}")
    print("Image only: physical execution, CPU compatibility and guest shell remain unverified.")


if __name__ == "__main__":
    main()
