#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later
"""Inventory actual AMD64 test build sources and local header closure.
This does not certify authorship or license compatibility."""
import hashlib
import json
import os
from pathlib import Path
import re
import subprocess

ROOT = Path(__file__).resolve().parents[1]
os.chdir(ROOT)
# Bind Git metadata to the checkout whose working-tree bytes are inventoried.
GIT_SELECTORS = {"GIT_DIR", "GIT_WORK_TREE", "GIT_COMMON_DIR", "GIT_INDEX_FILE",
                 "GIT_OBJECT_DIRECTORY", "GIT_ALTERNATE_OBJECT_DIRECTORIES",
                 "GIT_SHALLOW_FILE", "GIT_IMPLICIT_WORK_TREE", "GIT_PREFIX"}

def git_environment():
    return {key: value for key, value in os.environ.items() if key not in GIT_SELECTORS}

def run(*args, input=None):
    return subprocess.check_output(args, input=input, text=True,
                                   env=git_environment() if args[0] == "git" else None)

def regular_dependency(name):
    path = Path(name)
    if path.is_absolute() or ".." in path.parts:
        raise ValueError("unexpected dependency " + name)
    # Refuse symlink components, including substituted parent directories.
    # This is a checkout inventory, not a concurrent filesystem sandbox.
    if any(part.is_symlink() for part in (path, *path.parents)) or not path.is_file():
        raise ValueError("non-regular or symlink dependency " + name)
    return path

def dependency_paths(output):
    # GCC -MM writes make syntax, not shell syntax. A fixed target avoids
    # interpreting a colon in the compiler's default target as the separator.
    prefix = "closure:"
    if not output.startswith(prefix) or not output.endswith("\n"):
        raise ValueError("unexpected compiler dependency output")
    text = output[len(prefix):-1].replace(" \\\n", " ")
    if "\n" in text or "\r" in text:
        raise ValueError("unexpected compiler dependency line")
    paths, token = [], []
    i = 0
    while i < len(text):
        char = text[i]
        if char in " \t":
            if token:
                paths.append("".join(token))
                token = []
            i += 1
        elif char == "$":
            if text[i:i+2] != "$" * 2:
                raise ValueError("unexpected compiler dollar escape")
            token.append("$")
            i += 2
        elif char == "\\":
            end = i + 1
            while end < len(text) and text[end] == "\\":
                end += 1
            count = end - i
            following = text[end:end+1]
            if following and following in " \t" and count % 2:
                token.append("\\" * (count // 2) + following)
                i = end + 1
            elif following == "#":
                token.append("\\" * (count - 1) + "#")
                i = end + 1
            else:
                token.append("\\" * count)
                i = end
        else:
            token.append(char)
            i += 1
    if token:
        paths.append("".join(token))
    return paths


def closure():
    # Use the same source list as the existing AMD64 regression build.
    sources = run("make", "-s", "-f", "Makefile", "-f", "-",
                  "exo-license-sources",
                  input=".PHONY: exo-license-sources\nexo-license-sources:\n\t@echo $(X64_TEST)\n").split()
    if not sources or "source/x64_run.c" not in sources:
        raise ValueError("AMD64 build source list absent")
    paths = set(sources)
    for source in sources:
        regular_dependency(source)
        deps = run("cc", "-std=c11", "-Iinclude", "-MM", "-MT", "closure", source)
        paths.update(dependency_paths(deps))
    return sorted(paths)

def matches_revision_bytes(revision, name, data):
    # Use the exact bytes already inventoried, not index status or clean filters.
    entry = subprocess.check_output(["git", "--literal-pathspecs", "--no-replace-objects",
                                     "ls-tree", "-z", revision, "--", name], env=git_environment())
    if not entry:
        return False  # A staged addition has no entry in the recorded revision.
    meta, _, pathname = entry.partition(b"\t")
    if pathname != os.fsencode(name) + b"\0":
        raise ValueError("unexpected Git tree entry for " + name)
    mode, kind, oid = meta.split()
    if kind != b"blob" or mode not in {b"100644", b"100755"}:
        return False
    actual = subprocess.check_output(["git", "hash-object", "--no-filters", "--stdin"],
                                     input=data, env=git_environment()).strip()
    return actual == oid

def inventory():
    if Path(run("git", "rev-parse", "--show-toplevel").strip()).resolve() != ROOT:
        raise ValueError("Git checkout root does not match inventory root")
    shallow = run("git", "rev-parse", "--is-shallow-repository").strip()
    if shallow not in {"true", "false"}:
        raise ValueError("unexpected Git shallow-history status")
    history_shallow = shallow == "true"
    revision = run("git", "rev-parse", "HEAD").strip()
    records = []
    for name in closure():
        path = regular_dependency(name)
        tracked = subprocess.check_output(["git", "--literal-pathspecs", "ls-files", "--stage", "-z", "--", name],
                                          env=git_environment())
        stages = [meta.split()[2] for entry in tracked.split(b"\0")[:-1]
                  for meta, _, pathname in [entry.partition(b"\t")] if pathname == os.fsencode(name)]
        if not stages:
            raise ValueError("dependency not tracked as an exact path " + name)
        if stages != [b"0"]:
            raise ValueError("unmerged dependency in Git index: " + name)
        data = path.read_bytes()
        lines = data.decode("utf-8", "replace").splitlines()
        # Match actual comment headers rather than source string literals.
        grants = [m.group(1).strip() for line in lines[:30]
                  if (m := re.match(r"^\s*(?:/\*+|//|\*|#|<!--)\s*SPDX-License-Identifier:\s*(.*?)\s*(?:\*/|-->)?\s*$", line))]
        notices = [line.strip() for line in lines
                   if re.search(r"(?i)copyright|SPDX-FileCopyrightText|derived from|adapted from|copied from", line)][:30]
        # Preserve the raw author from each historical commit, not a mutable
        # mailmap alias. Pin output encoding and frame fields with NUL: Unicode
        # line separators are valid in author names and are not record breaks.
        raw_history = subprocess.check_output(["git", "--literal-pathspecs", "--no-replace-objects", "-c", "log.showRoot=true", "log", "--no-show-signature", "--follow", "-z",
                                               "--encoding=UTF-8", "--format=%H%x00%an", revision, "--", name],
                                              env={**git_environment(), "GIT_GRAFT_FILE": os.devnull})
        fields = raw_history.decode("utf-8").split("\0")
        if fields[-1] != "" or len(fields) % 2 != 1:
            raise ValueError("invalid Git author history framing")
        history = list(zip(fields[:-1:2], fields[1:-1:2], strict=True))
        records.append({"path":name, "sha256":hashlib.sha256(data).hexdigest(),
                        "matches_revision_bytes":matches_revision_bytes(revision, name, data),
                        "spdx":grants, "notices":notices,
                        "authors":sorted({author for _, author in history}),
                        "oldest_visible_commit":history[-1][0] if history else None,
                        "review":"unverified"})
    return {"revision":revision,"files":records,
            "history_shallow":history_shallow,
            "scope":"X64_TEST local source/header closure; excludes system libraries, generated inputs and release-specific link dependencies",
            "warning":"Git authors and SPDX headers do not prove rights."
                      + (" Shallow repository: author history is incomplete." if history_shallow else "")
                      + (" Some inventoried bytes do not match the recorded revision."
                         if any(not record["matches_revision_bytes"] for record in records) else "")}

if __name__ == "__main__":
    print(json.dumps(inventory(),indent=2))
