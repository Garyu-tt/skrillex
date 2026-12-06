#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later
"""Read-only intake of immutable factory evidence; never imports or runs factory code."""
import argparse
import hashlib
import json
import subprocess
import tempfile
from pathlib import Path

def sha(path):
    with path.open("rb") as f:
        return hashlib.file_digest(f, "sha256").hexdigest()

def read(path):
    return json.loads(path.read_text(encoding="utf-8"))

def require(condition, message):
    if not condition:
        raise ValueError(message)

def read_pinned(path, expected):
    # Validate the very bytes that will be parsed, rather than a separate read.
    data = path.read_bytes()
    require(hashlib.sha256(data).hexdigest() == expected, path.name + " hash")
    return json.loads(data.decode("utf-8"))

def git(path, *args):
    return subprocess.check_output(["git", "-C", str(path), *args], text=True).strip()

def audit(root, archive, registry):
    require(registry["schema"] == 1, "unknown registry schema")
    receipt = read_pinned(archive / "manifest.json", registry["manifest_sha256"])
    for key in ("source_commit", "source_tree", "bundle_sha256", "source_license"):
        require(receipt[key] == registry[key], "archive " + key)
    require(receipt["kind"] == "immutable_factory_archive_not_runtime", "archive boundary")
    bundle = archive / "factory-r112.bundle"
    require(sha(bundle) == registry["bundle_sha256"], "bundle hash")
    cov = read_pinned(archive / "coverage.json", registry["coverage_sha256"])
    require(cov["scope"] == "bounded_helper_evidence_not_guest_isa_or_runtime_coverage", "coverage scope")
    require(cov["catalog_helpers"] == cov["qualified_names"] + cov["remaining_count"], "coverage count")
    # Unbundle into a disposable bare repository. Do not check out or run any source.
    with tempfile.TemporaryDirectory(prefix="skr-factory-intake-") as tmp:
        subprocess.run(["git", "init", "--bare", "-q", tmp], check=True)
        git(tmp, "bundle", "verify", str(bundle.resolve()))
        git(tmp, "bundle", "unbundle", str(bundle.resolve()))
        commit = registry["source_commit"]
        require(git(tmp, "rev-parse", commit + "^{tree}") == registry["source_tree"], "source tree")
        require(int(git(tmp, "rev-list", "--count", commit)) == receipt["source_history_commits"], "source history")
    families = []
    for rule in registry["families"]:
        backend = {}
        if "receipt" in rule:
            proof = read_pinned(archive / rule["receipt"], rule["receipt_sha256"])
            meta = proof["metadata"]
            require(meta["counts"] == {"model_proven": rule["templates"]} and not proof["blocked"], "shift receipt scope")
            require(meta["logical_sha256"] == rule["logical_sha256"], "shift proof identity")
            for path, key in (("source/usir.c", "usir_semantics_sha256"),
                              ("source/aarch64_emit.c", "native_emitter_sha256")):
                backend[path] = {"factory": meta[key], "runtime": sha(root / path)}
                backend[path]["exact"] = backend[path]["factory"] == backend[path]["runtime"]
        families.append({"id": rule["id"], "candidate_prs": rule["candidate_prs"],
                         "backend_hashes": backend, "status": "not_admitted",
                         "reason": rule["admission"]})
    return {"source_commit": registry["source_commit"], "archive_commit": registry["archive_commit"],
            "coverage": {k: cov[k] for k in ("scope","catalog_helpers","qualified_names","remaining_count")},
            "families": families, "admitted": 0}

def lookup(raw, registry):
    code = bytes.fromhex(raw)
    if not code or len(code) > 15:
        return []
    i = 0
    word = code[i] == 0x66
    if word:
        i += 1
    rex = 0
    if i < len(code) and 0x40 <= code[i] <= 0x4f:
        rex = code[i]
        i += 1
    if i + 2 > len(code):
        return []
    op, modrm = code[i:i+2]
    if modrm >> 6 != 3:
        return []
    group = (modrm >> 3) & 7
    if op in (0xc0,0xc1):
        if i + 3 != len(code) or (op == 0xc0 and word):
            return []
    elif op in (0xd0,0xd1,0xd2,0xd3):
        if i + 2 != len(code) or (op in (0xd0,0xd2) and word):
            return []
        if op in (0xd1,0xd3) and (not word or rex & 8):
            return []
    else:
        return []
    return [f["id"] for f in registry["families"]
            if f"{op:02x}" in f["opcode"] and group in f["groups"]]

def main():
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument("--root", type=Path, default=Path("."))
    p.add_argument("--archive", type=Path, required=True)
    p.add_argument("--opcode")
    a = p.parse_args()
    registry = read(a.root / "tools/factory-intake-r112.json")
    report = audit(a.root, a.archive, registry)
    if a.opcode is not None:
        report["matches"] = lookup(a.opcode, registry)
    print(json.dumps(report, sort_keys=True, indent=2))

if __name__ == "__main__":
    main()
