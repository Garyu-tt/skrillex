#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Build a guest x86-64 GRUB EFI boot tree from Arch Linux boot files."""
import argparse
import ctypes
import errno
import os
import sys
import hashlib
import re
from pathlib import Path
import shutil
import subprocess
import tempfile
import uuid


def partuuid(text):
    try:
        return str(uuid.UUID(text))
    except ValueError as exc:
        raise argparse.ArgumentTypeError("expected a GPT partition UUID") from exc


def archiso_search_uuid(text):
    # archiso's ISO9660 filesystem UUID has a timestamp rather than GPT syntax.
    if not re.fullmatch(r"[0-9]{4}(?:-[0-9]{2}){6}", text):
        raise argparse.ArgumentTypeError("expected an Arch ISO ID like 2026-12-01-16-10-24-00")
    return text


def grub_config(root, iso_id=None):
    if (root is None) == (iso_id is None):
        raise ValueError("specify either a GPT root partition or an Arch ISO ID")
    if iso_id is not None:
        iso_id = archiso_search_uuid(iso_id)
        args = f"archisobasedir=arch archisosearchuuid={iso_id}"
    else:
        args = f"root=PARTUUID={partuuid(root)} ro"
    return (
        "set timeout=3\n"
        "set default=0\n"
        "search --no-floppy --file --set=root /skrillex-arch.tag\n"
        "menuentry 'Arch Linux x86_64 (Skrillex guest)' {\n"
        f"    linux /vmlinuz-linux {args} console=ttyS0,115200n8\n"
        "    initrd /initramfs-linux.img\n"
        "}\n"
    )


def require_x64_bzimage(kernel):
    if not kernel.is_file():
        raise ValueError(f"{kernel} must be a regular file")
    with kernel.open("rb") as stream:
        header = stream.read(0x238)
    if (len(header) != 0x238 or header[0x1fe:0x200] != b"\x55\xaa"
            or header[0x202:0x206] != b"HdrS"
            or int.from_bytes(header[0x206:0x208], "little") < 0x20c
            or not header[0x211] & 1 or not header[0x236] & 1):
        raise ValueError(f"{kernel} is not a supported x86-64 Linux bzImage")


def digest(path):
    with path.open("rb") as stream:
        return hashlib.file_digest(stream, "sha256").hexdigest()


def require_initramfs(path):
    if not path.is_file() or not path.stat().st_size:
        raise ValueError("the initramfs must be a nonempty regular file")


def require_x64_efi_application(boot):
    message = "GRUB output must be an x86-64 PE32+ EFI application"
    if boot.is_symlink() or not boot.is_file():
        raise ValueError(message)
    size = boot.stat().st_size
    with boot.open("rb") as stream:
        dos = stream.read(64)
        if len(dos) != 64 or dos[:2] != b"MZ":
            raise ValueError(message)
        offset = int.from_bytes(dos[60:64], "little")
        if offset < 64 or offset + 24 + 112 > size:
            raise ValueError(message)
        stream.seek(offset)
        coff = stream.read(24)
        if (len(coff) != 24 or coff[:4] != b"PE\0\0"
                or int.from_bytes(coff[4:6], "little") != 0x8664
                or not int.from_bytes(coff[22:24], "little") & 0x0002):
            raise ValueError(message)
        sections = int.from_bytes(coff[6:8], "little")
        optional_size = int.from_bytes(coff[20:22], "little")
        if optional_size < 112 or offset + 24 + optional_size > size:
            raise ValueError(message)
        optional = stream.read(112)
        if (len(optional) != 112 or optional[:2] != b"\x0b\x02"
                or int.from_bytes(optional[68:70], "little") != 10):
            raise ValueError(message)
        directory_count = int.from_bytes(optional[108:112], "little")
        # Each data directory occupies eight bytes inside the optional header.
        # Do not let a declared array run into the section table.
        if directory_count > (optional_size - 112) // 8:
            raise ValueError(message)
        entry = int.from_bytes(optional[16:20], "little")
        image_size = int.from_bytes(optional[56:60], "little")
        headers_size = int.from_bytes(optional[60:64], "little")
        table = offset + 24 + optional_size
        table_end = table + sections * 40
        if not sections or not table_end <= headers_size <= min(size, image_size):
            raise ValueError(message)
        # The certificate directory uses a file offset; all other data
        # directories use RVAs. Check the declared extent in its own space.
        for index in range(directory_count):
            directory = stream.read(8)
            if len(directory) != 8:
                raise ValueError(message)
            address = int.from_bytes(directory[:4], "little")
            length = int.from_bytes(directory[4:], "little")
            limit = size if index == 4 else image_size
            # A nonempty directory cannot start at the absent-directory
            # sentinel (zero), in either RVA or file-offset space.
            if (length and not address) or address + length > limit:
                raise ValueError(message)
        stream.seek(table)
        raw_ranges = []
        virtual_ranges = []
        entry_backed = False
        for _ in range(sections):
            section = stream.read(40)
            if len(section) != 40:
                raise ValueError(message)
            virtual_size = int.from_bytes(section[8:12], "little")
            virtual_address = int.from_bytes(section[12:16], "little")
            characteristics = int.from_bytes(section[36:40], "little")
            raw_size = int.from_bytes(section[16:20], "little")
            raw_offset = int.from_bytes(section[20:24], "little")
            # Both initialized bytes and zero-filled virtual tails occupy
            # image space. Refuse ambiguous or out-of-image mappings.
            mapped_size = max(virtual_size, raw_size)
            if mapped_size:
                virtual_end = virtual_address + mapped_size
                if virtual_address < headers_size or virtual_end > image_size:
                    raise ValueError(message)
                virtual_ranges.append((virtual_address, virtual_end))
            if raw_size and (raw_offset < headers_size or raw_offset + raw_size > size):
                raise ValueError(message)
            if raw_size:
                raw_ranges.append((raw_offset, raw_offset + raw_size))
                # The entry point must address actual executable bytes, not
                # a zero-filled virtual tail or raw alignment padding.
                backed = min(raw_size, virtual_size or raw_size)
                if (entry and characteristics & 0x20000000 and
                        virtual_address <= entry < virtual_address + backed):
                    entry_backed = True
        if not entry_backed:
            raise ValueError(message)
        for ranges in (raw_ranges, virtual_ranges):
            ranges.sort()
            if any(end > next_start for (_, end), (next_start, _) in zip(ranges, ranges[1:])):
                raise ValueError(message)


def verify_payload(payload):
    for path, checksum in payload.items():
        if path.is_symlink() or not path.is_file() or digest(path) != checksum:
            raise ValueError(f"staged payload changed: {path.name}")


def verify_layout(root, files):
    directories = {root / "EFI", root / "EFI/BOOT"}
    if (any(path.is_symlink() or not path.is_dir() for path in directories | {root})
            or set(root.rglob("*")) != set(files) | directories):
        raise ValueError("unexpected staged bundle entries")


def publish_no_replace(root, output):
    """Publish atomically without replacing even an empty existing directory."""
    if os.name == "nt":
        # Windows rename refuses an existing destination.
        try:
            root.rename(output)
        except FileExistsError as exc:
            raise FileExistsError(f"refusing to overwrite {output}") from exc
        return
    if sys.platform != "linux":
        raise OSError(errno.ENOTSUP, "atomic no-replace publication unavailable")
    # POSIX rename can replace an empty directory; a separate existence
    # check cannot close that race. Linux provides an atomic no-replace flag.
    try:
        renameat2 = ctypes.CDLL(None, use_errno=True).renameat2
    except AttributeError as exc:
        raise OSError(errno.ENOTSUP, "renameat2 unavailable") from exc
    renameat2.argtypes = (ctypes.c_int, ctypes.c_char_p, ctypes.c_int,
                          ctypes.c_char_p, ctypes.c_uint)
    renameat2.restype = ctypes.c_int
    at_fdcwd, rename_noreplace = -100, 1
    if renameat2(at_fdcwd, os.fsencode(root), at_fdcwd,
                 os.fsencode(output), rename_noreplace) != 0:
        error = ctypes.get_errno()
        if error == errno.EEXIST:
            raise FileExistsError(f"refusing to overwrite {output}")
        raise OSError(error, os.strerror(error), str(output))


def build(args):
    require_x64_bzimage(args.kernel)
    require_initramfs(args.initramfs)
    kernel_sha = digest(args.kernel)
    initramfs_sha = digest(args.initramfs)
    output = args.output.resolve()
    if args.output.is_symlink() or output.exists():
        raise FileExistsError(f"refusing to overwrite {args.output}")
    with tempfile.TemporaryDirectory(prefix=".skrillex-grub-", dir=output.parent) as tmp:
        root = Path(tmp) / "esp"
        efi = root / "EFI/BOOT"
        efi.mkdir(parents=True)
        config = root / "skrillex-grub.cfg"
        generated = {
            config: grub_config(args.root_partuuid, args.archiso_search_uuid).encode("ascii"),
            root / "skrillex-arch.tag": b"Skrillex Arch guest ESP\n",
        }
        for path, content in generated.items():
            path.write_bytes(content)
        generated_digests = {path: hashlib.sha256(content).hexdigest()
                             for path, content in generated.items()}
        shutil.copyfile(args.kernel, root / "vmlinuz-linux")
        shutil.copyfile(args.initramfs, root / "initramfs-linux.img")
        # Check the actual staged bytes, not only the source paths before copy.
        require_x64_bzimage(root / "vmlinuz-linux")
        require_initramfs(root / "initramfs-linux.img")
        payload = {path: digest(path) for path in (
            config, root / "skrillex-arch.tag", root / "vmlinuz-linux", root / "initramfs-linux.img")}
        # Valid headers alone do not establish that the copy retained the
        # bytes hashed at input intake.
        if (payload[root / "vmlinuz-linux"] != kernel_sha or
                payload[root / "initramfs-linux.img"] != initramfs_sha):
            raise ValueError("staged input differs from source digest")
        # Bind generated files to the original bytes, not bytes that may have
        # been changed during the kernel/initramfs copy.
        verify_payload(generated_digests)
        subprocess.run([args.grub_script_check, str(config)], check=True)
        # Do not embed bytes changed by the checker, even if a later command
        # would restore the original staged files before publication.
        verify_payload(payload)
        # The checker must not supply the output or introduce extra entries.
        verify_layout(root, payload)
        boot = efi / "BOOTX64.EFI"
        command = [args.grub_mkstandalone, "--format=x86_64-efi", "--output=" + str(boot),
                   "--modules=part_gpt fat normal linux search search_fs_file",
                   "--locales=", "--fonts="]
        if args.grub_directory:
            command.append("--directory=" + str(args.grub_directory))
        command.append("boot/grub/grub.cfg=" + str(config))
        subprocess.run(command, check=True)
        # Bind the validated PE to a digest sampled before validation, not
        # a replacement hashed afterwards.
        if boot.is_symlink() or not boot.is_file():
            raise ValueError("GRUB output must be an x86-64 PE32+ EFI application")
        boot_sha = digest(boot)
        require_x64_efi_application(boot)
        verify_payload({boot: boot_sha})
        # Bind the original staged payload to the validated EFI result.
        # Reuse the verified digests rather than hashing changed files anew.
        verify_payload(payload)
        files = dict(payload)
        files[boot] = boot_sha
        verify_layout(root, files)
        sums = root / "SHA256SUMS"
        manifest = "".join(
            f"{files[path]}  {path.relative_to(root).as_posix()}\n" for path in sorted(files))
        sums.write_text(manifest, encoding="ascii", newline="\n")
        # Bind the final manifest and every listed file before publishing.
        # This catches observable late changes, not arbitrary concurrent writes.
        files[sums] = hashlib.sha256(manifest.encode("ascii")).hexdigest()
        verify_layout(root, files)
        verify_payload(files)
        publish_no_replace(root, output)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--kernel", required=True, type=Path)
    parser.add_argument("--initramfs", required=True, type=Path)
    target = parser.add_mutually_exclusive_group(required=True)
    target.add_argument("--root-partuuid", type=partuuid, help="GPT PARTUUID of an installed guest root")
    target.add_argument("--archiso-search-uuid", type=archiso_search_uuid,
                        help="archisosearchuuid from the original installer boot entry")
    parser.add_argument("--grub-directory", type=Path, help="override GRUB's x86_64-efi module directory")
    parser.add_argument("--grub-mkstandalone", default="grub-mkstandalone")
    parser.add_argument("--grub-script-check", default="grub-script-check")
    parser.add_argument("output", type=Path, help="new directory in which to create the guest ESP tree")
    args = parser.parse_args()
    try:
        build(args)
    except (OSError, ValueError, subprocess.CalledProcessError) as error:
        parser.exit(1, f"{error}\n")


if __name__ == "__main__":
    main()
