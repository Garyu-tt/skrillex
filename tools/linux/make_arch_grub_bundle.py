#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Build a guest x86-64 GRUB EFI boot tree from Arch Linux boot files."""
import argparse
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
    with kernel.open("rb") as stream:
        header = stream.read(0x238)
    if (len(header) != 0x238 or header[0x1fe:0x200] != b"\x55\xaa"
            or header[0x202:0x206] != b"HdrS"
            or int.from_bytes(header[0x206:0x208], "little") < 0x20c
            or not header[0x211] & 1 or not header[0x236] & 1):
        raise ValueError(f"{kernel} is not a supported x86-64 Linux bzImage")


def require_x64_efi_application(image):
    """Check the generated file's format, not its signature or bootability."""
    error = f"{image}: expected AMD64 PE32+ EFI application"
    if image.is_symlink() or not image.is_file():
        raise ValueError(error)
    with image.open("rb") as stream:
        dos = stream.read(64)
        if len(dos) != 64 or dos[:2] != b"MZ":
            raise ValueError(error)
        offset = int.from_bytes(dos[60:64], "little")
        if offset < len(dos):
            raise ValueError(error)
        stream.seek(offset)
        coff = stream.read(24)
        if (len(coff) != 24 or coff[:4] != b"PE\x00\x00"
                or coff[4:6] != b"\x64\x86"
                or int.from_bytes(coff[6:8], "little") == 0):
            raise ValueError(error)
        optional_size = int.from_bytes(coff[20:22], "little")
        optional = stream.read(optional_size)
        if (optional_size < 70 or len(optional) != optional_size
                or optional[:2] != b"\x0b\x02"
                or int.from_bytes(optional[68:70], "little") != 10):
            raise ValueError(error)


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
        shutil.copyfile(args.kernel, root / "vmlinuz-linux")
        shutil.copyfile(args.initramfs, root / "initramfs-linux.img")
        subprocess.run([args.grub_script_check, str(config)], check=True)
        boot = efi / "BOOTX64.EFI"
        command = [args.grub_mkstandalone, "--format=x86_64-efi", "--output=" + str(boot),
                   "--modules=part_gpt fat normal linux search search_fs_file",
                   "--locales=", "--fonts="]
        if args.grub_directory:
            command.append("--directory=" + str(args.grub_directory))
        command.append("boot/grub/grub.cfg=" + str(config))
        subprocess.run(command, check=True)
        require_x64_efi_application(boot)
        files = sorted(path for path in root.rglob("*") if path.is_file())
        (root / "SHA256SUMS").write_text("".join(
            f"{digest(path)}  {path.relative_to(root).as_posix()}\n" for path in files),
            encoding="ascii")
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
