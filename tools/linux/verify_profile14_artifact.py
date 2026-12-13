#!/usr/bin/env python3
"""Verify a downloaded profile-14 Actions artifact without extracting it."""
import argparse
import hashlib
import re
import stat
import struct
import sys
import zipfile
import zlib
from pathlib import Path

try:
    from lzma import LZMAError
except ImportError:
    LZMA_ERRORS = ()
else:
    LZMA_ERRORS = (LZMAError,)

MEMBERS = (
    "linux-direct-elf4.bin",
    "linux-direct-elf4.elf",
    "linux-direct-elf4.map",
    "SHA256SUMS.linux-direct.txt",
    "BUILD_INFO.txt",
)
MANIFEST = "SHA256SUMS.artifact"
IMAGE_BYTES = 2 * 1024 * 1024


def require(condition, message):
    if not condition:
        raise ValueError(message)


def verify(path, archive_sha, source, run, attempt):
    require(re.fullmatch(r"[0-9a-f]{64}", archive_sha), "invalid expected archive SHA-256")
    require(re.fullmatch(r"[0-9a-f]{40}", source), "invalid expected checkout SHA")
    require(all(re.fullmatch(r"[1-9][0-9]*", value) for value in (run, attempt)),
            "invalid expected run or attempt")
    # The digest must come from the trusted Actions artifact record, not the ZIP.
    with path.open("rb") as stream:
        require(hashlib.file_digest(stream, "sha256").hexdigest() == archive_sha,
                "archive SHA-256 mismatch")
        stream.seek(0)
        with zipfile.ZipFile(stream) as archive:
            # ZipInfo normalizes names (including truncation at NUL). Reject aliases.
            require(all(item.orig_filename == item.filename for item in archive.infolist()),
                    "noncanonical ZIP member name")
            names = archive.namelist()
            require(len(names) == len(MEMBERS) + 1 and set(names) == set((*MEMBERS, MANIFEST)),
                    "unexpected or duplicate ZIP members")
            # Named payloads must be regular files, not explicit special entries.
            # Permit omitted Unix type bits and ordinary DOS file attributes.
            for item in archive.infolist():
                require(not (item.external_attr & 0x10), "nonregular ZIP member")
                if item.create_system == 3:
                    require(stat.S_IFMT(item.external_attr >> 16) in (0, stat.S_IFREG),
                            "nonregular ZIP member")
            # zipfile uses the central method even when the local header disagrees.
            for item in archive.infolist():
                stream.seek(item.header_offset)
                header = stream.read(30)
                require(len(header) == 30 and header[:4] == b"PK\x03\x04",
                        "invalid local ZIP header")
                require(struct.unpack_from("<H", header, 8)[0] == item.compress_type,
                        "ZIP compression method mismatch")
                require(struct.unpack_from("<H", header, 6)[0] == item.flag_bits,
                        "ZIP flags mismatch")
                # Local extra fields are independently length-framed. Unknown IDs are
                # permitted, but a field must fit completely in the local extra area.
                name_length, extra_length = struct.unpack_from("<HH", header, 26)
                stream.seek(name_length, 1)
                extra = stream.read(extra_length)
                require(len(extra) == extra_length, "invalid local ZIP extra field")
                position = 0
                while position < len(extra):
                    require(len(extra) - position >= 4, "invalid local ZIP extra field")
                    _, length = struct.unpack_from("<HH", extra, position)
                    position += 4 + length
                    require(position <= len(extra), "invalid local ZIP extra field")
            require(archive.getinfo(MEMBERS[0]).file_size == IMAGE_BYTES, "wrong image size")
            for name in (MANIFEST, MEMBERS[3], MEMBERS[4]):
                require(archive.getinfo(name).file_size <= 4096, "oversized receipt or manifest")
            hashes = {}
            for name in MEMBERS:
                with archive.open(name) as member:
                    hashes[name] = hashlib.file_digest(member, "sha256").hexdigest()
            manifest = "".join(f"{hashes[name]}  {name}\n" for name in MEMBERS).encode("ascii")
            require(archive.read(MANIFEST) == manifest, "artifact manifest mismatch")
            image_manifest = f"image-bytes {IMAGE_BYTES}\nimage-sha256 {hashes[MEMBERS[0]]}\n"
            require(archive.read(MEMBERS[3]) == image_manifest.encode("ascii"), "image manifest mismatch")
            receipt = archive.read(MEMBERS[4]).decode("utf-8")
            lines = receipt.split("\n")
            expected = [f"source_commit={source}", f"workflow_run={run}", f"run_attempt={attempt}"]
            require(len(lines) == 7 and lines[-1] == "" and lines[:3] == expected,
                    "receipt provenance mismatch")
            require(lines[3].startswith("compiler=") and len(lines[3]) > len("compiler=")
                    and lines[4] == "qualification=host-and-aarch64-diagnostics-only",
                    "invalid compiler or qualification")
            require(lines[5] in ("pinned_kernel_replay=passed",
                                 "pinned_kernel_replay=not-run-kernel-unavailable"),
                    "invalid replay outcome")
            return lines[5]


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("archive", type=Path)
    parser.add_argument("--archive-sha", required=True)
    parser.add_argument("--source", required=True, help="checkout SHA from Actions, not necessarily PR head")
    parser.add_argument("--run", required=True)
    parser.add_argument("--attempt", required=True)
    args = parser.parse_args()
    try:
        outcome = verify(args.archive, args.archive_sha, args.source, args.run, args.attempt)
    except (OSError, ValueError, RuntimeError, zipfile.BadZipFile, EOFError, NotImplementedError, zlib.error) + LZMA_ERRORS as error:
        print(f"Profile 14 artifact refused: {error}", file=sys.stderr)
        return 2
    print("Artifact integrity and recorded provenance verified; " + outcome)
    return 0


if __name__ == "__main__":
    sys.exit(main())
