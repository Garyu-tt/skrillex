#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later
"""Inventory tracked content and git authors; not a rights determination."""
import argparse
import hashlib
import json
import os
import re
import subprocess
import sys

SPDX = re.compile(r"SPDX-License-Identifier:\s*([^\r\n*<>]+)")
NOTICE = re.compile(r"(?im)^.*(?:copyright\b|\(c\)\s*\d{4}).*$")

def git(*args):
    # Explicit literal pathspecs must not inherit ambient pathspec defaults.
    pathspec_defaults = {"GIT_LITERAL_PATHSPECS", "GIT_GLOB_PATHSPECS",
                         "GIT_NOGLOB_PATHSPECS", "GIT_ICASE_PATHSPECS"}
    env = {key: value for key, value in os.environ.items()
           if key.upper() not in pathspec_defaults}
    return subprocess.check_output(["git", "--no-replace-objects", *args], env=env)

def audit(ref):
    # ls-tree and log pathspecs are relative to Git's working directory.
    # --show-cdup is empty at the root and in bare repositories.
    root = git("rev-parse", "--show-cdup").decode("ascii").strip() or "."

    def repo_git(*args):
        return git("-C", root, *args)

    if repo_git("rev-parse", "--is-shallow-repository").strip() != b"false":
        raise ValueError("shallow repository: fetch complete history before auditing")

    # Preserve the main branch's MSYS-compatible commit peel.
    commit = repo_git("rev-parse", "--verify", "--end-of-options", ref + "^0").decode().strip()
    raw = repo_git("ls-tree", "-r", "-z", commit)
    result = []
    for entry in raw.split(b"\0"):
        if not entry:
            continue
        meta, path_bytes = entry.split(b"\t", 1)
        mode, kind, oid = meta.decode("ascii").split()
        path = path_bytes.decode("utf-8", "surrogateescape")
        record = {"path": path, "mode": mode, "object": oid,
                  "kind": kind, "review": "unverified"}
        if kind == "blob":
            data = repo_git("cat-file", "blob", oid)
            record["sha256"] = hashlib.sha256(data).hexdigest()
            record["bytes"] = len(data)
            if b"\0" not in data:
                source = data.decode("utf-8", "replace")
                record["spdx"] = sorted(set(
                    value.strip().rstrip("-").strip()
                    for value in SPDX.findall(source)
                    if value.strip()))
                record["notices"] = NOTICE.findall(source)[:20]
            else:
                record["binary"] = True
            # --follow is intentionally per file, not a substitute for
            # auditing copied code or historical license grants.
            # Use raw commit author fields: mailmap files/config may belong to
            # a different revision or an uncommitted working tree.
            # Pin Git output to the encoding used by the decoder below.
            authors = repo_git("log", "--follow", "--root", "--encoding=UTF-8", "--no-show-signature",
                          "--format=%an <%ae>",
                          commit, "--", ":(literal)" + path)
            record["git_authors"] = sorted(set(authors.decode(
                "utf-8", "replace").split("\n")[:-1]))
        result.append(record)
    return {"revision": commit, "files": result,
            "warning": "Git metadata and SPDX strings do not establish copyright ownership."}

def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--ref", default="HEAD")
    args = parser.parse_args()
    try:
        report = audit(args.ref)
    except ValueError as error:
        print(f"License audit failed: {error}", file=sys.stderr)
        return 2
    print(json.dumps(report, ensure_ascii=True, indent=2))
    return 0

if __name__ == "__main__":
    sys.exit(main())
