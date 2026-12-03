#!/bin/bash
set -euo pipefail
umask 077
tmp=$(mktemp -d /dev/shm/efi-embedded.XXXXXXXX)
trap 'rm -rf -- "$tmp"' EXIT
for signer in trusted foreign; do
    openssl req -new -x509 -nodes -newkey rsa:2048 -sha256 -days 1 -subj "/CN=probe-$signer" \
        -keyout "$tmp/$signer.key" -out "$tmp/$signer.pem" 2>"$tmp/generation.log"
    sbsign --key "$tmp/$signer.key" --cert "$tmp/$signer.pem" --output "$tmp/$signer.efi" "$1"
done
check() {
    local expected=$1 image=$2 rc=0
    timeout 15s build/efi-host-signed "$tmp/trusted.pem" 40 "$image" >"$tmp/output" 2>&1 || rc=$?
    cat "$tmp/output"
    [[ $rc == "$expected" ]]
    if [[ $expected == 0 ]]; then
        grep -Fq 'EFI return 0x0' "$tmp/output"
    else
        grep -Fq 'Signature verification failed' "$tmp/output"
        if grep -Fq 'EFI return' "$tmp/output"; then return 1; fi
    fi
}
check 0 "$tmp/trusted.efi"
# Independently signed guest tries to read ImageBase + certificate file offset.
python3 - "$1" "$tmp/read-cert.efi" <<'PYTHON'
import struct
import sys
from pathlib import Path
data = bytearray(Path(sys.argv[1]).read_bytes())
opt = struct.unpack_from("<I", data, 60)[0] + 24
base = struct.unpack_from("<Q", data, opt + 24)[0]
# mov eax,[rip+disp32]; ret. Entry is base+0x1000.
struct.pack_into("<2siB", data, 512, b"\x8b\x05", (base+1024)-(base+0x1006), 0xc3)
Path(sys.argv[2]).write_bytes(data)
PYTHON
sbsign --key "$tmp/trusted.key" --cert "$tmp/trusted.pem" --output "$tmp/read-cert.signed" "$tmp/read-cert.efi"
rc=0
timeout 15s build/efi-host-signed "$tmp/trusted.pem" 40 "$tmp/read-cert.signed" >"$tmp/output" 2>&1 || rc=$?
cat "$tmp/output"
[[ $rc == 2 ]]
grep -Fq 'Signature verification OK' "$tmp/output"
grep -Eq 'after 0 instructions: .*fault' "$tmp/output"
check 2 "$tmp/foreign.efi"
python3 - "$tmp/trusted.efi" <<'PY'
from pathlib import Path
import sys
p = Path(sys.argv[1])
data = bytearray(p.read_bytes())
data[1023] ^= 1
p.write_bytes(data)
PY
check 2 "$tmp/trusted.efi"
