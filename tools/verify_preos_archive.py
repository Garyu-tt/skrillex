#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later
"""Verify AMD64-only A57 CI evidence without extracting or running it."""

import argparse
import hashlib
import io
from pathlib import Path
import re
import struct
import zipfile

MAX_ZIP = 1024 * 1024
MAX_CONTENTS = 512 * 1024
OBJECT = "skrillex-preos-amd64-core.o"
CLOSED_OBJECT = "skrillex-preos-amd64-closed.o"
PAYLOADS = {
    OBJECT, "BUILD_INFO.txt", "ELF_HEADER.txt", "EXPORTS.txt", "UNDEFINED.txt",
    "SECTION_LAYOUT.txt", "RELOCATIONS.txt", "SOURCE_SCOPE.tsv",
}


def sha256(contents):
    return hashlib.sha256(contents).hexdigest()


def verify(archive, expected_sha, source_head, *, built_commit=None, closed=False):
    object_name = CLOSED_OBJECT if closed else OBJECT
    payloads = (PAYLOADS - {OBJECT}) | {object_name}
    if not re.fullmatch(r"[0-9a-f]{64}", expected_sha):
        raise ValueError("expected ZIP SHA-256 must be 64 lowercase hex digits")
    if not re.fullmatch(r"[0-9a-f]{40}", source_head):
        raise ValueError("expected source head must be a full Git SHA")
    if built_commit is not None and not re.fullmatch(r"[0-9a-f]{40}", built_commit):
        raise ValueError("expected built commit must be a full Git SHA")
    if len(archive) > MAX_ZIP or sha256(archive) != expected_sha:
        raise ValueError("archive size or SHA-256 does not match")
    with zipfile.ZipFile(io.BytesIO(archive)) as bundle:
        infos = bundle.infolist()
        members = payloads | {"SHA256SUMS"}
        if len(infos) != len(members) or {i.filename for i in infos} != members:
            raise ValueError("unexpected or duplicate archive members")
        if sum(i.file_size for i in infos) > MAX_CONTENTS:
            raise ValueError("archive contents exceed the diagnostic size limit")
        for item in infos:
            if item.is_dir() or item.flag_bits & 1:
                raise ValueError("expected unencrypted diagnostic members")
        hashes = {}
        for line in bundle.read("SHA256SUMS").decode("ascii").splitlines():
            match = re.fullmatch(r"([0-9a-f]{64})  ([A-Za-z0-9_.-]+)", line)
            if not match or match[2] in hashes:
                raise ValueError("invalid or duplicate checksum record")
            hashes[match[2]] = match[1]
        if hashes.keys() != payloads:
            raise ValueError("checksums must cover every diagnostic member")
        data = {}
        for name, digest in hashes.items():
            data[name] = bundle.read(name)
            if sha256(data[name]) != digest:
                raise ValueError(f"member SHA-256 mismatch: {name}")
    info = {}
    for line in data["BUILD_INFO.txt"].decode("utf-8").splitlines():
        key, sep, value = line.partition("=")
        if not sep or not re.fullmatch(r"[A-Z0-9_]+", key) or key in info:
            raise ValueError("invalid or duplicate build metadata")
        info[key] = value
    expected = {
        "SOURCE_HEAD": source_head, "TARGET": "cortex-a57",
        "CORE": "amd64-only-plain-ram" if closed else "amd64-only",
        "FORMAT": "ET_REL", "ENTRY": "NONE", "LINUX_HOST_WITNESS": "PASS",
        "HARDWARE": "NOT_RUN",
    }
    for key, value in expected.items():
        if info.get(key) != value:
            raise ValueError(f"unexpected build metadata: {key}")
    actual_built = info.get("BUILT_COMMIT", "")
    if not re.fullmatch(r"[0-9a-f]{40}", actual_built):
        raise ValueError("invalid build metadata: BUILT_COMMIT")
    if built_commit is not None and actual_built != built_commit:
        raise ValueError("unexpected build metadata: BUILT_COMMIT")
    if closed and data['UNDEFINED.txt'] != b'':
        raise ValueError("closed archive must have an empty UNDEFINED.txt report")
    obj = data[object_name]
    if (len(obj) < 64 or obj[:7] != b"\x7fELF\x02\x01\x01" or
            struct.unpack_from("<HHIQ", obj, 16) != (1, 183, 1, 0)):
        raise ValueError("expected an AArch64 ELF64 relocatable object with no entry")
    return hashes[object_name]


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("zip", type=Path, metavar="ZIP")
    parser.add_argument("--sha256", required=True, help="expected ZIP hash from the CI run")
    parser.add_argument("--source-head", required=True, help="expected source head from the CI run")
    parser.add_argument("--built-commit", help="expected checked-out full Git SHA (optional)")
    parser.add_argument("--closed", action="store_true",
                        help="select the separate closed AMD64-only plain-RAM A57 archive")
    args = parser.parse_args()
    try:
        with args.zip.open("rb") as source:
            digest = verify(source.read(MAX_ZIP + 1), args.sha256, args.source_head,
                            built_commit=args.built_commit, closed=args.closed)
    except (OSError, ValueError, RuntimeError, NotImplementedError, zipfile.BadZipFile) as error:
        parser.exit(2, f"Diagnostic archive not verified: {error}\n")
    print(f"Verified A57 diagnostic object SHA-256: {digest}")
    print("CI archive only; no hardware, firmware authentication or boot claim.")


if __name__ == "__main__":
    main()
