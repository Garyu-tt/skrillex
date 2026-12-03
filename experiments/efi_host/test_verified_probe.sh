#!/bin/bash
# Run from the repository root after exporting the fixed page-lifecycle probe.
set -euo pipefail
umask 077
tmp=$(mktemp -d /dev/shm/efi-signature.XXXXXXXX)
trap 'rm -rf -- "$tmp"' EXIT
cp "$1" "$tmp/probe.efi"
for signer in trusted foreign; do
    openssl req -new -x509 -nodes -newkey rsa:2048 -sha256 -days 1 -subj "/CN=probe-$signer" \
        -keyout "$tmp/$signer.key" -out "$tmp/$signer.pem" 2>"$tmp/generation.log"
    sbsign --key "$tmp/$signer.key" --cert "$tmp/$signer.pem" --detached \
        --output "$tmp/$signer.sig" "$tmp/probe.efi"
done
check() {
    local expected=$1 signature=$2 image=$3 rc=0
    python3 experiments/efi_host/verified_probe.py "$tmp/trusted.pem" "$signature" "$image" >"$tmp/output" 2>&1 || rc=$?
    cat "$tmp/output"
    [[ $rc == "$expected" ]]
    if [[ $expected == 0 ]]; then
        grep -Fq 'EFI return 0x0' "$tmp/output"
    else
        ! grep -Fq 'EFI return' "$tmp/output" || return 1
    fi
}
check 0 "$tmp/trusted.sig" "$tmp/probe.efi"
check 1 "$tmp/foreign.sig" "$tmp/probe.efi"
python3 - "$tmp/probe.efi" <<'PY'
from pathlib import Path
import sys
p = Path(sys.argv[1])
data = bytearray(p.read_bytes())
data[-1] ^= 1
p.write_bytes(data)
PY
check 1 "$tmp/trusted.sig" "$tmp/probe.efi"
