#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later
"""Inventory actual AMD64 test build sources and local header closure.
This does not certify authorship or license compatibility."""
import hashlib
import json
import os
from pathlib import Path
import re
import shlex
import subprocess

ROOT = Path(__file__).resolve().parents[1]
os.chdir(ROOT)
def run(*args, input=None):
    return subprocess.check_output(args, input=input, text=True)

def closure():
    # Use the same source list as the existing AMD64 regression build.
    sources = run("make", "-s", "-f", "Makefile", "-f", "-",
                  "exo-license-sources",
                  input=".PHONY: exo-license-sources\nexo-license-sources:\n\t@echo $(X64_TEST)\n").split()
    if not sources or "source/x64_run.c" not in sources:
        raise ValueError("AMD64 build source list absent")
    paths = set(sources)
    for source in sources:
        deps = run("cc", "-std=c11", "-Iinclude", "-MM", source)
        deps = deps.replace("\\\n", " ").split(":", 1)[1]
        paths.update(shlex.split(deps))
    return sorted(paths)

def inventory():
    records = []
    for name in closure():
        path = Path(name)
        if path.is_absolute() or ".." in path.parts:
            raise ValueError("unexpected dependency " + name)
        run("git", "ls-files", "--error-unmatch", name)
        data = path.read_bytes()
        lines = data.decode("utf-8", "replace").splitlines()
        # Match actual comment headers rather than source string literals.
        grants = [m.group(1).strip() for line in lines[:30]
                  if (m := re.match(r"^\s*(?:/\*+|//|\*|#|<!--)\s*SPDX-License-Identifier:\s*(.*?)\s*(?:\*/|-->)?\s*$", line))]
        notices = [line.strip() for line in lines
                   if re.search(r"(?i)copyright|SPDX-FileCopyrightText|derived from|adapted from|copied from", line)][:30]
        history = run("git", "log", "--follow", "--format=%H%x09%aN", "--", name).splitlines()
        records.append({"path":name, "sha256":hashlib.sha256(data).hexdigest(),
                        "spdx":grants, "notices":notices,
                        "authors":sorted({x.split("\t",1)[1] for x in history}),
                        "oldest_visible_commit":history[-1].split("\t")[0] if history else None,
                        "review":"unverified"})
    return {"revision":run("git","rev-parse","HEAD").strip(),"files":records,
            "scope":"X64_TEST local source/header closure; excludes system libraries, generated inputs and release-specific link dependencies",
            "warning":"Git authors and SPDX headers do not prove rights."}

if __name__ == "__main__":
    print(json.dumps(inventory(),indent=2))
