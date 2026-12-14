#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Build a guest x86-64 GRUB EFI boot tree from Arch Linux boot files."""
import argparse
import hashlib
import os
import stat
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


def open_regular(path):
    if not path.is_file():
        raise ValueError(f"{path} must be a regular file")
    # On POSIX a concurrent replacement with a FIFO must not block open().
    fd = os.open(path, os.O_RDONLY | getattr(os, "O_NONBLOCK", 0) | getattr(os, "O_BINARY", 0))
    try:
        if not stat.S_ISREG(os.fstat(fd).st_mode):
            raise ValueError(f"{path} must be a regular file")
        return os.fdopen(fd, "rb")
    except BaseException:
        os.close(fd)
        raise


def copy_regular(source, destination):
    with open_regular(source) as src, destination.open("xb") as dst:
        shutil.copyfileobj(src, dst)


def require_x64_bzimage(kernel):
    with open_regular(kernel) as stream:
        header = stream.read(0x238)
    if (len(header) != 0x238 or header[0x1fe:0x200] != b"\x55\xaa"
            or header[0x202:0x206] != b"HdrS"
            or int.from_bytes(header[0x206:0x208], "little") < 0x20c
            or not header[0x211] & 1 or not header[0x236] & 1):
        raise ValueError(f"{kernel} is not a supported x86-64 Linux bzImage")


def digest(path):
    with path.open("rb") as stream:
        return hashlib.file_digest(stream, "sha256").hexdigest()


def build(args):
    require_x64_bzimage(args.kernel)
    if not args.initramfs.is_file() or not args.initramfs.stat().st_size:
        raise ValueError("the initramfs must be a nonempty regular file")
    output = args.output.resolve()
    if args.output.is_symlink() or output.exists():
        raise FileExistsError(f"refusing to overwrite {args.output}")
    with tempfile.TemporaryDirectory(prefix=".skrillex-grub-", dir=output.parent) as tmp:
        root = Path(tmp) / "esp"
        efi = root / "EFI/BOOT"
        efi.mkdir(parents=True)
        config = root / "skrillex-grub.cfg"
        config.write_text(grub_config(args.root_partuuid, args.archiso_search_uuid), encoding="ascii")
        (root / "skrillex-arch.tag").write_text("Skrillex Arch guest ESP\n", encoding="ascii")
        copy_regular(args.kernel, root / "vmlinuz-linux")
        copy_regular(args.initramfs, root / "initramfs-linux.img")
        # Validate the staged bytes as the source may change during copying.
        require_x64_bzimage(root / "vmlinuz-linux")
        if not (root / "initramfs-linux.img").stat().st_size:
            raise ValueError("the staged initramfs must be nonempty")
        # GRUB tools may create the EFI output, but must preserve staged inputs.
        input_hashes = {root / name: digest(root / name) for name in (
            "vmlinuz-linux", "initramfs-linux.img", "skrillex-grub.cfg", "skrillex-arch.tag")}
        subprocess.run([args.grub_script_check, str(config)], check=True)
        boot = efi / "BOOTX64.EFI"
        command = [args.grub_mkstandalone, "--format=x86_64-efi", "--output=" + str(boot),
                   "--modules=part_gpt fat normal linux search search_fs_file",
                   "--locales=", "--fonts="]
        if args.grub_directory:
            command.append("--directory=" + str(args.grub_directory))
        command.append("boot/grub/grub.cfg=" + str(config))
        subprocess.run(command, check=True)
        if boot.is_symlink() or not boot.is_file() or not boot.stat().st_size:
            raise ValueError("grub-mkstandalone did not produce a nonempty regular BOOTX64.EFI")
        for path in input_hashes:
            if path.is_symlink() or not path.is_file():
                raise ValueError(f"staged GRUB input changed: {path.name}")
        # The external tools have exactly one output. Refuse extra entries and
        # linked directories before hashing or creating our own manifest.
        expected = {root: {"EFI", *(path.name for path in input_hashes)},
                    root / "EFI": {"BOOT"}, efi: {"BOOTX64.EFI"}}
        for directory, names in expected.items():
            if directory.is_symlink() or not directory.is_dir() or {p.name for p in directory.iterdir()} != names:
                raise ValueError(f"unexpected staged GRUB layout: {directory.name}")
        files = sorted([*input_hashes, boot])
        hashes = {path: digest(path) for path in files}
        for path, expected in input_hashes.items():
            if hashes.get(path) != expected:
                raise ValueError(f"staged GRUB input changed: {path.name}")
        with (root / "SHA256SUMS").open("x", encoding="ascii") as manifest:
            manifest.write("".join(
                f"{hashes[path]}  {path.relative_to(root).as_posix()}\n" for path in files))
        # Recheck after invoking external tools: POSIX rename can replace an
        # empty directory. This is not an atomic no-replace operation.
        if args.output.is_symlink() or args.output.resolve() != output or output.exists() or output.is_symlink():
            raise FileExistsError(f"refusing to overwrite {args.output}")
        root.rename(output)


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
