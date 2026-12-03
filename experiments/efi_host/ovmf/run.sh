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
for key in PK KEK parent trusted foreign; do
    openssl req -new -newkey rsa:2048 -nodes -x509 -sha256 -days 2 -subj "/CN=VM test $key/" -keyout "$keydir/$key.key" -out "$key.pem"
done
guid=301bed93-6bf7-49a8-98ab-ad584fd5a5c8
virt-fw-vars -i "$template" -o enrolled.fd --set-pk "$guid" PK.pem --add-kek "$guid" KEK.pem --add-db "$guid" parent.pem --add-db "$guid" trusted.pem --sb
sbsign --key "$keydir/parent.key" --cert parent.pem --output BOOTX64.EFI parent.efi
for label in trusted foreign; do
    sbsign --key "$keydir/$label.key" --cert "$label.pem" --output "$label.efi" child.efi
done
openssl x509 -in trusted.pem -outform DER -out trusted.der
sbsiglist --type x509 --owner "$guid" --output revoked.esl trusted.der
openssl x509 -in KEK.pem -outform DER -out kek.der
sbvarsign --guid d719b2cb-3d3a-4596-a3bc-dad00e67656f --key "$keydir/KEK.key" --cert KEK.pem --attr NON_VOLATILE,BOOTSERVICE_ACCESS,RUNTIME_ACCESS,TIME_BASED_AUTHENTICATED_WRITE_ACCESS,APPEND_WRITE --output dbx.auth dbx revoked.esl
python3 - <<'AUTH'
from pathlib import Path
from uuid import UUID
from struct import unpack_from
from datetime import datetime
a = Path("dbx.auth").read_bytes()
year, month, day, hour, minute, second = unpack_from("<H5B", a)
length, revision, kind = unpack_from("<IHH", a, 16)
assert revision == 0x200 and kind == 0xef1
assert a[24:40] == UUID("4aafd29d-68df-49ee-8aa9-347d375665a7").bytes_le
assert a[7:16] == bytes(9)
stamp = datetime(year, month, day, hour, minute, second)
payload = a[16+length:]
assert payload == Path("revoked.esl").read_bytes()
guid = UUID("d719b2cb-3d3a-4596-a3bc-dad00e67656f")
Path("signed-input").write_bytes("dbx".encode("utf-16le") + guid.bytes_le +
                                 (0x67).to_bytes(4, "little") + a[:16] + payload)
# sbvarsign emits bare PKCS#7 SignedData. Supply ContentInfo only to
# OpenSSL for offline verification; the authenticated file stays intact.
def tlv(tag, content):
    size = len(content)
    enc = size.to_bytes(max(1, (size.bit_length()+7)//8), "big")
    length_field = bytes([size]) if size < 128 else bytes([128+len(enc)])+enc
    return bytes([tag])+length_field+content

oid = bytes.fromhex("06092a864886f70d010702")
Path("signed-cms").write_bytes(tlv(0x30, oid+tlv(0xa0, a[40:16+length])))
print(f"dbx GUID={guid} attributes=0x67 EFI_TIME={stamp.isoformat()}")
AUTH
if openssl cms -verify -binary -inform DER -in signed-cms -content signed-input -noverify -out /dev/null; then
    echo "sbvarsign envelope verified against canonical request"
else
    echo "sbvarsign signature does not verify against canonical request"
fi
# Construct one standard detached CMS over the exact SetVariable input.
# Keep the authenticated ESL and WIN_CERTIFICATE type. Use a fresh UTC EFI_TIME.
python3 - <<'STAMP'
from pathlib import Path
from datetime import datetime, timezone
import struct
t = datetime.now(timezone.utc)
stamp = struct.pack("<H6BIh2B", t.year,t.month,t.day,t.hour,t.minute,t.second,0,0,0,0,0)
p = Path("signed-input")
p.write_bytes(p.read_bytes()[:26]+stamp+Path("revoked.esl").read_bytes())
print("Submitted EFI_TIME (UTC):", t.replace(microsecond=0).isoformat())
STAMP
openssl cms -sign -binary -noattr -md sha256 -signer KEK.pem -inkey "$keydir/KEK.key" -in signed-input -outform DER -out verified.cms
openssl cms -verify -binary -inform DER -in verified.cms -content signed-input -noverify -out /dev/null -signer actual.pem
python3 - <<'ENVELOPE'
from pathlib import Path
import struct
cms = Path("verified.cms").read_bytes()
old = Path("dbx.auth").read_bytes()
Path("dbx.auth").write_bytes(Path("signed-input").read_bytes()[26:42] +
                             struct.pack("<I",24+len(cms))+old[20:40]+cms+
                             Path("revoked.esl").read_bytes())
ENVELOPE
openssl x509 -in actual.pem -outform DER -out actual.der
cmp kek.der actual.der
sha256sum kek.der actual.der
for label in trusted foreign revoked; do
    signed_child=$label.efi
    if [[ $label == revoked ]]; then signed_child=trusted.efi; fi
    cp enrolled.fd "$label.vars"
    cp "$label.vars" "$label.initial-vars"
    truncate -s 32M "$label.img"
    mkfs.vfat "$label.img"
    mmd -i "$label.img" ::EFI ::EFI/BOOT
    mcopy -i "$label.img" BOOTX64.EFI ::EFI/BOOT/BOOTX64.EFI
    mcopy -i "$label.img" "$signed_child" ::CHILD.EFI
    if [[ $label == revoked ]]; then mcopy -i "$label.img" dbx.auth ::DBX.AUTH; mcopy -i "$label.img" kek.der ::KEK.DER; mcopy -i "$label.img" trusted.der ::CHILD.DER; fi
    mcopy -i "$label.img" ::CHILD.EFI "$label.payload"
    if [[ $label == revoked ]]; then cmp trusted.payload revoked.payload; fi
    sha256sum "$code" enrolled.fd BOOTX64.EFI child.efi "$label.payload" "$label.vars"
    rc=0
    timeout 18s qemu-system-x86_64 -L "$root/usr/share/qemu" -nodefaults -vga none -machine q35,smm=on,accel=tcg -m 256 -nic none -global driver=cfi.pflash01,property=secure,value=on -drive if=pflash,unit=0,format=raw,readonly=on,file="$code" -drive if=pflash,unit=1,format=raw,file="$label.vars" -drive if=none,id=esp,format=raw,readonly=on,file="$label.img" -device virtio-blk-pci,drive=esp -display none -serial "file:$label.log" -monitor none -no-reboot || rc=$?
    cmp enrolled.fd "$label.initial-vars"
    [[ $rc == 0 || $rc == 124 ]]
done
python3 - <<'CHECK'
from pathlib import Path
import re

for label in ("trusted", "foreign", "revoked"):
    lines = Path(label + ".log").read_bytes().decode("ascii", "replace").splitlines()
    for line in lines:
        if line.startswith(("SecureBoot query ", "SecureBoot result ", "dbx ", "Authenticated dbx", "After append", "LoadImage=", "StartImage=", "CHILD ENTERED")):
            print(label, line, flush=True)
    required = ["SecureBoot query status=8000000000000005 size=1 attributes=NULL data=NULL",
                "SecureBoot result status=0 size=1 attributes=6 byte=1", "SetupMode read status=0 value=0 size=1",
                "SecureBoot=1 SetupMode=0"]
    if label == "revoked" and not {"Installed KEK matches CMS signer", "Authenticated dbx append=0", "dbx ESL readback matched", "After append SecureBoot=1 SetupMode=0"}.issubset(lines):
        raise SystemExit("OVMF did not confirm the authenticated append: " + repr(lines[-20:]))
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
    if label == "revoked": print("Authenticated dbx append=0")
    print(f"{label}: SecureBoot=1 SetupMode=0 LoadImage={expected:#x} entered={entered}")
CHECK
