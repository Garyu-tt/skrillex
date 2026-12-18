#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Verify complete SHA256SUMS coverage in an immutable Git evidence tree.

This checks recorded bytes only; it does not establish execution or acceptance.
"""
import argparse
import hashlib
import re
import subprocess
import sys

MANIFEST = b"SHA256SUMS"
ENTRY = re.compile(rb"([0-9a-f]{64})  ([A-Za-z0-9_.-]+(?:/[A-Za-z0-9_.-]+)*)")


def verify(repo, revision, directory):
    def git(*args):
        return subprocess.check_output(["git", "--no-replace-objects", "-C", repo, *args])
    if not re.fullmatch(r"[A-Za-z0-9_.-]+(?:/[A-Za-z0-9_.-]+)*", directory) or any(
        p in (".", "..") for p in directory.split("/")
    ):
        raise ValueError("invalid evidence directory")
    commit = git("rev-parse", "--verify", "--end-of-options", revision + "^{commit}").strip().decode("ascii")
    prefix = directory.encode("ascii") + b"/"
    entries = {}
    for row in git("ls-tree", "-r", "-z", commit, "--", directory).split(b"\0"):
        if not row:
            continue
        meta, path = row.split(b"\t", 1)
        mode, kind, oid = meta.split()
        if not path.startswith(prefix) or mode not in (b"100644", b"100755") or kind != b"blob":
            raise ValueError("non-regular evidence entry")
        entries[path[len(prefix):]] = oid.decode("ascii")
    if MANIFEST not in entries:
        raise ValueError("missing SHA256SUMS")
    manifest = git("cat-file", "blob", entries.pop(MANIFEST))
    if not manifest.endswith(b"\n"):
        raise ValueError("manifest must end with LF")
    expected = {}
    for line in manifest[:-1].split(b"\n"):
        match = ENTRY.fullmatch(line)
        if not match:
            raise ValueError("malformed SHA256SUMS entry")
        digest, path = match.groups()
        if path == MANIFEST or path in expected or any(p in (b".", b"..") for p in path.split(b"/")):
            raise ValueError("duplicate or invalid evidence path")
        expected[path] = digest
    if not expected or set(entries) != set(expected):
        raise ValueError("manifest coverage mismatch")
    for path, oid in entries.items():
        actual = hashlib.sha256(git("cat-file", "blob", oid)).hexdigest().encode("ascii")
        if actual != expected[path]:
            raise ValueError("digest mismatch: " + path.decode("ascii"))
    return commit, len(expected)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("directory")
    parser.add_argument("--repo", default=".")
    parser.add_argument("--revision", default="HEAD")
    args = parser.parse_args()
    try:
        commit, count = verify(args.repo, args.revision, args.directory)
    except (ValueError, subprocess.CalledProcessError) as exc:
        print(f"evidence rejected: {exc}", file=sys.stderr)
        return 1
    print(f"{commit}: {count} evidence blobs verified (integrity only)")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
