#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later
"""Inventory tracked content and git authors; not a rights determination."""
import argparse
import hashlib
import json
import os
import re
import subprocess

SPDX = re.compile(r"SPDX-License-Identifier:\s*([^\r\n*<>]+)")
NOTICE = re.compile(r"(?im)^.*(?:copyright\b|\(c\)\s*\d{4}).*$")

def git(*args):
    return subprocess.check_output(["git", *args])

def audit(ref):
    # A shallow boundary silently truncates per-file --follow attribution.
    if git("rev-parse", "--is-shallow-repository").strip() == b"true":
        raise SystemExit("License inventory requires full Git history; shallow repository refused.")
    # Legacy grafts override commit ancestry even with replacement refs disabled.
    # Ask Git for the effective path (including GIT_GRAFT_FILE and worktrees).
    grafts = git("rev-parse", "--path-format=absolute", "--git-path", "info/grafts")
    if os.path.lexists(os.fsdecode(grafts.rstrip(b"\r\n"))):
        raise SystemExit("License inventory requires original Git history; graft file refused.")
    # ``^0`` peels an annotated tag to a commit just like ``^{commit}``, but
    # Git for Windows' MSYS argument expansion removes brace expressions even
    # when Python passes argv directly.
    commit = git("rev-parse", "--verify", "--end-of-options", ref + "^0").decode().strip()
    raw = git("ls-tree", "-r", "-z", commit)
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
            data = git("cat-file", "blob", oid)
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
            # Prefix the filename with Git's literal pathspec magic.  This is
            # stronger than the global flag on Git for Windows, whose MSYS
            # runtime can expand brackets before Git processes its options.
            authors = git("log", "--follow", "--format=%aN <%aE>",
                          commit, "--", ":(literal)" + path)
            record["git_authors"] = sorted(set(authors.decode(
                "utf-8", "replace").splitlines()))
        result.append(record)
    return {"revision": commit, "files": result,
            "warning": "Git metadata and SPDX strings do not establish copyright ownership."}

def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--ref", default="HEAD")
    args = parser.parse_args()
    print(json.dumps(audit(args.ref), ensure_ascii=True, indent=2))

if __name__ == "__main__":
    main()
