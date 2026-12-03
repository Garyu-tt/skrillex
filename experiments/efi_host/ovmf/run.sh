#!/bin/bash
# Debian amd64: qemu-system-x86 ovmf virt-firmware gnu-efi sbsigntool
# gcc binutils openssl dosfstools mtools. Use official signed package repositories.
set -eu
umask 077
src=$(realpath "$(dirname "$0")/probe.c")
root=${OVMF_PACKAGE_ROOT:-}
if [[ -n $root ]]; then root=$(realpath "$root"); fi
export PATH="$root/usr/bin:$root/usr/sbin:$PATH" LD_LIBRARY_PATH="$root/usr/lib/x86_64-linux-gnu" PYTHONPATH="$root/usr/lib/python3/dist-packages" QEMU_MODULE_DIR="$root/usr/lib/x86_64-linux-gnu/qemu"
dir=$(mktemp -d)
keydir=$(mktemp -d /dev/shm/ovmf-keys.XXXXXXXX)
trap 'rm -rf -- "$dir" "$keydir"' EXIT
cd "$dir"
echo "VM evidence directory $dir"
code=$root/usr/share/OVMF/OVMF_CODE_4M.secboot.fd
template=$root/usr/share/OVMF/OVMF_VARS_4M.fd
crt=$root/usr/lib/crt0-efi-x86_64.o
lib=$(dirname "$crt")
for app in parent child; do
    flags=()
    if [[ $app == child ]]; then flags=(-DCHILD); fi
    gcc -I"$root"/usr/include/efi -I"$root"/usr/include/efi/x86_64 -DEFI_FUNCTION_WRAPPER -fpic -ffreestanding -fshort-wchar -fno-stack-protector -mno-red-zone "${flags[@]}" -c "$src" -o "$app.o"
    ld -nostdlib -znocombreloc -T "$lib/elf_x86_64_efi.lds" -shared -Bsymbolic "$crt" "$app.o" -L"$lib" -lefi -lgnuefi -o "$app.so"
    objcopy -j .rodata -j .text -j .sdata -j .data -j .dynamic -j .dynsym -j .rel -j .rela -j .reloc --target=efi-app-x86_64 "$app.so" "$app.efi"
done
for key in PK KEK trusted foreign; do
    openssl req -new -newkey rsa:2048 -nodes -x509 -sha256 -days 2 -subj "/CN=VM test $key/" -keyout "$keydir/$key.key" -out "$key.pem"
done
guid=301bed93-6bf7-49a8-98ab-ad584fd5a5c8
virt-fw-vars -i "$template" -o enrolled.fd --set-pk "$guid" PK.pem --add-kek "$guid" KEK.pem --add-db "$guid" trusted.pem --sb
sbsign --key "$keydir/trusted.key" --cert trusted.pem --output BOOTX64.EFI parent.efi
for label in trusted foreign; do
    sbsign --key "$keydir/$label.key" --cert "$label.pem" --output "$label.efi" child.efi
    cp enrolled.fd "$label.vars"
    cp "$label.vars" "$label.initial-vars"
    truncate -s 32M "$label.img"
    mkfs.vfat "$label.img"
    mmd -i "$label.img" ::EFI ::EFI/BOOT
    mcopy -i "$label.img" BOOTX64.EFI ::EFI/BOOT/BOOTX64.EFI
    mcopy -i "$label.img" "$label.efi" ::CHILD.EFI
    sha256sum "$code" enrolled.fd BOOTX64.EFI child.efi "$label.efi" "$label.vars"
    rc=0
    timeout 18s qemu-system-x86_64 -L "$root/usr/share/qemu" -nodefaults -vga none -machine q35,smm=on,accel=tcg -m 256 -nic none -global driver=cfi.pflash01,property=secure,value=on -drive if=pflash,unit=0,format=raw,readonly=on,file="$code" -drive if=pflash,unit=1,format=raw,file="$label.vars" -drive if=none,id=esp,format=raw,readonly=on,file="$label.img" -device virtio-blk-pci,drive=esp -display none -serial "file:$label.log" -monitor none -no-reboot || rc=$?
    cmp enrolled.fd "$label.initial-vars"
    [[ $rc == 0 || $rc == 124 ]]
done
python3 - <<'CHECK'
from pathlib import Path
import re

for label in ("trusted", "foreign"):
    lines = Path(label + ".log").read_bytes().decode("ascii", "replace").splitlines()
    required = ["SecureBoot read status=0 value=1 size=1", "SetupMode read status=0 value=0 size=1",
                "SecureBoot=1 SetupMode=0"]
    statuses = [int(m[1], 16) for line in lines if (m := re.fullmatch(r"LoadImage=([0-9a-fA-F]+)", line))]
    expected = 0 if label == "trusted" else 0x800000000000000f
    if not all(line in lines for line in required) or not statuses or any(s != expected for s in statuses):
        raise SystemExit(f"{label}: missing or contradictory firmware result")
    entered = "CHILD ENTERED" in lines
    starts = [line for line in lines if line.startswith("StartImage=")]
    if label == "trusted":
        if not entered or not starts or any(int(line.split("=")[1], 16) for line in starts):
            raise SystemExit("trusted child did not return successfully")
    elif entered or starts:
        raise SystemExit("foreign child reached execution")
    print(f"{label}: SecureBoot=1 SetupMode=0 LoadImage={expected:#x} entered={entered}")
CHECK
