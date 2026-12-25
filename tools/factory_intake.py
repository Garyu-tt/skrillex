#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later
"""Read-only intake of immutable factory evidence; never imports or runs factory code."""
import argparse
import hashlib
import json
import subprocess
import tempfile
from pathlib import Path, PurePosixPath

def sha(path):
    with path.open("rb") as f:
        return hashlib.file_digest(f, "sha256").hexdigest()

def _unique_object(pairs):
    result = {}
    for key, value in pairs:
        if key in result:
            raise ValueError("duplicate JSON key: " + key)
        result[key] = value
    return result

def _reject_constant(token):
    raise ValueError("non-standard JSON constant: " + token)


def archive_file(archive, relative):
    """Resolve one regular archive member without allowing path/symlink escape."""
    require(isinstance(relative, str) and relative and "\0" not in relative and
            "\\" not in relative and ":" not in relative,
            "invalid archive member path")
    parts = relative.split("/")
    require(all(part not in ("", ".", "..") for part in parts) and
            not PurePosixPath(relative).is_absolute() and ":" not in parts[0],
            "invalid archive member path")
    root = archive.resolve()
    try:
        resolved = root.joinpath(*parts).resolve(strict=True)
    except (OSError, RuntimeError) as exc:
        raise ValueError("invalid archive member path: " + relative) from exc
    try:
        resolved.relative_to(root)
    except ValueError as exc:
        raise ValueError("archive member escapes archive: " + relative) from exc
    require(resolved.is_file(), "archive member is not a regular file: " + relative)
    return resolved


def read(path):
    """Read strict UTF-8 JSON, rejecting duplicate keys at every object depth."""
    try:
        return json.loads(path.read_text(encoding="utf-8"),
                          object_pairs_hook=_unique_object,
                          parse_constant=_reject_constant)
    except (json.JSONDecodeError, UnicodeDecodeError, ValueError) as exc:
        raise ValueError(f"invalid JSON in {path}: {exc}") from exc

def require(condition, message):
    if not condition:
        raise ValueError(message)

def git(path, *args):
    return subprocess.check_output(["git", "-C", str(path), *args], text=True).strip()

def helper_index(cov):
    """Validate and index every named RV64 helper without importing factory code."""
    require(isinstance(cov, dict), "coverage object")
    require(type(cov.get("schema")) is int and cov["schema"] == 1, "coverage schema")
    require(cov.get("scope") == "bounded_helper_evidence_not_guest_isa_or_runtime_coverage", "coverage scope")
    qualified, remaining = cov.get("qualified"), cov.get("remaining")
    require(isinstance(qualified, dict) and isinstance(remaining, list), "helper index types")
    for key in ("catalog_helpers", "qualified_names", "remaining_count"):
        require(type(cov.get(key)) is int and cov[key] >= 0, "coverage " + key)
    require(isinstance(cov.get("evidence"), list), "evidence list")
    require(all(isinstance(n, str) and n and n.isascii() and
                all(c.isalnum() or c == "_" for c in n)
                for n in list(qualified) + remaining), "helper name")
    require(len(qualified) == cov["qualified_names"], "qualified count")
    require(len(set(remaining)) == len(remaining) == cov["remaining_count"], "remaining count")
    require(not set(qualified).intersection(remaining), "overlapping helpers")
    require(len(qualified) + len(remaining) == cov["catalog_helpers"], "catalog count")
    evidence = {}
    for entry in cov["evidence"]:
        require(isinstance(entry, dict), "evidence entry")
        revision = entry.get("revision")
        require(isinstance(revision, str) and revision and revision.isascii(), "evidence revision")
        require(revision not in evidence, "duplicate evidence revision")
        for key in ("manifest_sha256", "receipt_sha256"):
            digest = entry.get(key)
            require(isinstance(digest, str) and len(digest) == 64 and
                    all(c in "0123456789abcdef" for c in digest), "evidence digest")
        helpers = entry.get("helpers")
        require(type(helpers) is int and helpers >= 0, "evidence helper count")
        cases_per_host = entry.get("cases_per_host")
        require(type(cases_per_host) is int and cases_per_host > 0, "case count")
        evidence[revision] = entry
    counts = {}
    for revision in qualified.values():
        require(isinstance(revision, str) and revision in evidence, "missing helper evidence")
        counts[revision] = counts.get(revision, 0) + 1
    require(counts == {r: e["helpers"] for r, e in evidence.items()}, "revision helper counts")
    return {n: {"isa": "rv64", "helper": n, "status": "factory_qualified",
                "revision": r, "evidence": evidence[r], "runtime_admitted": False}
            for n, r in qualified.items()} | {
            n: {"isa": "rv64", "helper": n, "status": "not_qualified",
                "runtime_admitted": False} for n in remaining}

def lookup_helper(name, index):
    """Exact helper symbol only; never infer equivalence to another guest ISA."""
    return index.get(name, {"isa": "rv64", "helper": name, "status": "unknown",
                            "runtime_admitted": False})


def lookup_artifact(name, paths):
    """Discover exact paths or basenames in the pinned tree; not a proof of support."""
    require(isinstance(name, str) and name and not name.startswith("/") and
            all(part not in ("", ".", "..") for part in name.split("/")),
            "invalid artifact query")
    matches = [path for path in paths
               if path == name or ("/" not in name and path.rsplit("/", 1)[-1] == name)]
    return [{"path": path, "status": "source_candidate_only",
             "runtime_admitted": False} for path in sorted(matches)]

def audit(root, archive, registry, helper=None, artifact=None):
    require(registry["schema"] == 1, "unknown registry schema")
    receipt = read(archive_file(archive, "manifest.json"))
    for key in ("source_commit", "source_tree", "bundle_sha256", "source_license"):
        require(receipt[key] == registry[key], "archive " + key)
    require(receipt["kind"] == "immutable_factory_archive_not_runtime", "archive boundary")
    bundle = archive_file(archive, "factory-r112.bundle")
    coverage_path = archive_file(archive, "coverage.json")
    require(sha(bundle) == registry["bundle_sha256"], "bundle hash")
    require(sha(coverage_path) == registry["coverage_sha256"], "coverage hash")
    cov = read(coverage_path)
    require(cov["scope"] == "bounded_helper_evidence_not_guest_isa_or_runtime_coverage", "coverage scope")
    require(cov["catalog_helpers"] == cov["qualified_names"] + cov["remaining_count"], "coverage count")
    index = helper_index(cov)
    require(receipt["coverage"]["qualified"] == cov["qualified_names"] and
            receipt["coverage"]["catalog"] == cov["catalog_helpers"] and
            receipt["coverage"]["remaining"] == cov["remaining_count"], "manifest coverage counts")
    # Unbundle into a disposable bare repository. Do not check out or run any source.
    with tempfile.TemporaryDirectory(prefix="skr-factory-intake-") as tmp:
        subprocess.run(["git", "init", "--bare", "-q", tmp], check=True)
        git(tmp, "bundle", "verify", str(bundle.resolve()))
        git(tmp, "bundle", "unbundle", str(bundle.resolve()))
        commit = registry["source_commit"]
        require(git(tmp, "rev-parse", commit + "^{tree}") == registry["source_tree"], "source tree")
        require(int(git(tmp, "rev-list", "--count", commit)) == receipt["source_history_commits"], "source history")
        paths = subprocess.check_output(["git", "-C", tmp, "ls-tree", "-r", "--name-only", "-z", commit]).decode("utf-8", errors="surrogateescape").split(chr(0))
        paths = [path for path in paths if path]
        artifact_matches = lookup_artifact(artifact, paths) if artifact is not None else None
    families = []
    for rule in registry["families"]:
        backend = {}
        if "receipt" in rule:
            proof = read(archive_file(archive, rule["receipt"]))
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
    report = {"source_commit": registry["source_commit"], "archive_commit": registry["archive_commit"],
            "coverage": {k: cov[k] for k in ("scope","catalog_helpers","qualified_names","remaining_count")},
            "families": families, "admitted": 0,
            "helper_index": {"isa": "rv64", "indexed": len(index), "runtime_admitted": 0}}
    if helper is not None:
        report["helper_match"] = lookup_helper(helper, index)
    report["source_inventory"] = {"paths": len(paths), "runtime_admitted": 0}
    if artifact_matches is not None:
        report["artifact_matches"] = artifact_matches
    return report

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
    p.add_argument("--helper", help="Exact RV64 helper symbol, not an opcode")
    p.add_argument("--artifact", help="Exact factory path or basename (discovery only)")
    a = p.parse_args()
    registry = read(a.root / "tools/factory-intake-r112.json")
    report = audit(a.root, a.archive, registry, a.helper, a.artifact)
    if a.opcode is not None:
        report["matches"] = lookup(a.opcode, registry)
    print(json.dumps(report, sort_keys=True, indent=2))

if __name__ == "__main__":
    main()
