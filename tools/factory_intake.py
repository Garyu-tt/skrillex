#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later
"""Read-only intake of immutable factory evidence; never imports or runs factory code."""
import argparse
import copy
import hashlib
import json
import math
import os
import subprocess
import tempfile
from collections import defaultdict
from pathlib import Path

MAX_BATCH_REQUESTS = 10_000

def sha(path):
    with path.open("rb") as f:
        return hashlib.file_digest(f, "sha256").hexdigest()

def read(path):
    return strict_json(path.read_text(encoding="utf-8"))

def require(condition, message):
    if not condition:
        raise ValueError(message)

def strict_json(text):
    def unique_fields(pairs):
        result = {}
        for key, value in pairs:
            require(key not in result, "duplicate JSON field: " + repr(key))
            result[key] = value
        return result
    def reject_constant(value):
        raise ValueError("invalid JSON constant: " + value)
    def finite_float(value):
        number = float(value)
        require(math.isfinite(number), "nonfinite JSON number")
        return number
    return json.loads(text, object_pairs_hook=unique_fields,
                      parse_constant=reject_constant, parse_float=finite_float)


MAX_BATCH_BYTES = 16 * 1024 * 1024


def read_batch(path):
    def unique_fields(pairs):
        result = {}
        for key, value in pairs:
            require(key not in result, "duplicate batch field: " + key)
            result[key] = value
        return result
    def reject_number(token):
        raise ValueError("batch JSON numbers are not permitted")
    with path.open("rb") as stream:
        raw = stream.read(MAX_BATCH_BYTES + 1)
    require(len(raw) <= MAX_BATCH_BYTES, "batch file exceeds byte limit")
    try:
        requests = json.loads(raw.decode("utf-8"), object_pairs_hook=unique_fields,
                              parse_int=reject_number, parse_float=reject_number,
                              parse_constant=reject_number)
    except RecursionError as exc:
        raise ValueError("batch JSON nesting exceeds decoder limit") from exc
    require(isinstance(requests, list), "batch requests must be an array")
    validate_requests(requests)
    return requests


def read_pinned(path, expected):
    # Validate the very bytes that will be parsed, rather than a separate read.
    data = path.read_bytes()
    require(hashlib.sha256(data).hexdigest() == expected, path.name + " hash")
    return strict_json(data.decode("utf-8"))

def snapshot_bundle(source, destination, expected):
    """Hash the private copy that Git will actually read."""
    digest = hashlib.sha256()
    with source.open("rb") as src, destination.open("xb") as dst:
        while chunk := src.read(1024 * 1024):
            digest.update(chunk)
            dst.write(chunk)
    require(digest.hexdigest() == expected, "bundle hash")
    return destination


def git_env():
    # Do not let caller repository/config variables redirect disposable Git operations.
    env = {key: value for key, value in os.environ.items()
           if not key.upper().startswith("GIT_")}
    return {**env, "GIT_CONFIG_NOSYSTEM": "1", "GIT_CONFIG_GLOBAL": os.devnull}


def git(path, *args):
    return subprocess.check_output(["git", "-C", str(path), *args], text=True,
                                   env=git_env()).strip()


def git_paths(path, commit):
    raw = subprocess.check_output(["git", "-C", str(path), "ls-tree", "-r",
                                   "--name-only", "-z", commit], env=git_env())
    return [name for name in raw.decode("utf-8", errors="surrogateescape").split(chr(0)) if name]


def helper_index(cov):
    """Validate and index every named RV64 helper without importing factory code."""
    require(isinstance(cov, dict), "coverage document type")
    require(all(key in cov for key in ("schema", "scope", "qualified_names",
                "remaining_count", "catalog_helpers", "qualified", "remaining", "evidence")),
            "coverage document fields")
    require(type(cov["schema"]) is int, "coverage schema type")
    for key in ("qualified_names", "remaining_count", "catalog_helpers"):
        require(type(cov[key]) is int and cov[key] >= 0, "coverage count type")
    require(cov["schema"] == 1, "coverage schema")
    require(cov["scope"] == "bounded_helper_evidence_not_guest_isa_or_runtime_coverage", "coverage scope")
    qualified, remaining = cov["qualified"], cov["remaining"]
    require(isinstance(qualified, dict) and isinstance(remaining, list), "helper index types")
    require(all(isinstance(n, str) and n and n.isascii() and
                all(c.isalnum() or c == "_" for c in n)
                for n in list(qualified) + remaining), "helper name")
    require(all(isinstance(r, str) and r for r in qualified.values()), "helper revision identity")
    require(len(qualified) == cov["qualified_names"], "qualified count")
    require(len(set(remaining)) == len(remaining) == cov["remaining_count"], "remaining count")
    require(not set(qualified).intersection(remaining), "overlapping helpers")
    require(len(qualified) + len(remaining) == cov["catalog_helpers"], "catalog count")
    evidence = {}
    require(isinstance(cov.get("evidence"), list), "evidence list")
    for entry in cov["evidence"]:
        require(isinstance(entry, dict) and
                all(key in entry for key in ("revision", "manifest_sha256", "receipt_sha256",
                                             "cases_per_host", "helpers")), "evidence entry")
        revision = entry["revision"]
        require(isinstance(revision, str) and revision, "evidence revision identity")
        require(revision not in evidence, "duplicate evidence revision")
        for key in ("manifest_sha256", "receipt_sha256"):
            digest = entry[key]
            require(isinstance(digest, str) and len(digest) == 64 and
                    all(c in "0123456789abcdef" for c in digest), "evidence digest")
        require(type(entry["cases_per_host"]) is int and entry["cases_per_host"] > 0, "case count")
        require(type(entry["helpers"]) is int and entry["helpers"] > 0, "revision helper count type")
        evidence[revision] = entry
    counts = {}
    for revision in qualified.values():
        require(revision in evidence, "missing helper evidence")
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


def validate_artifact_query(name):
    require(isinstance(name, str) and name and "\x00" not in name and not name.startswith("/") and
            all(part not in ("", ".", "..") for part in name.split("/")),
            "invalid artifact query")


def lookup_artifact(name, paths):
    """Discover exact paths or basenames in the pinned tree; not a proof of support."""
    validate_artifact_query(name)
    matches = [path for path in paths
               if path == name or ("/" not in name and path.rsplit("/", 1)[-1] == name)]
    return [{"path": path, "status": "source_candidate_only",
             "runtime_admitted": False} for path in sorted(matches)]


def artifact_query_index(paths):
    """Index a pinned tree once for repeated exact path and basename queries."""
    exact, basenames = defaultdict(list), defaultdict(list)
    for path in paths:
        exact[path].append(path)
        basenames[path.rsplit("/", 1)[-1]].append(path)
    return exact, basenames


def lookup_indexed_artifact(name, index):
    validate_artifact_query(name)
    exact, basenames = index
    matches = (exact if "/" in name else basenames).get(name, ())
    return [{"path": path, "status": "source_candidate_only",
             "runtime_admitted": False} for path in sorted(matches)]


def validate_requests(requests):
    require(isinstance(requests, list), "batch requests")
    require(len(requests) <= MAX_BATCH_REQUESTS, "batch size")
    for req in requests:
        require(isinstance(req, dict) and set(req) == {"isa", "kind", "value"}, "request fields")
        isa, kind, value = req["isa"], req["kind"], req["value"]
        require(all(isinstance(x, str) and x and len(x) <= 4096 for x in (isa, kind, value)), "request value")
        require((isa, kind) in {("rv64", "helper"), ("amd64", "opcode"), ("any", "artifact")}, "unsupported ISA/selector pair")
        if (isa, kind) == ("amd64", "opcode"):
            try:
                raw = bytes.fromhex(value)
            except ValueError as exc:
                raise ValueError("invalid opcode hex") from exc
            require(0 < len(raw) <= 15, "opcode length")
        elif (isa, kind) == ("any", "artifact"):
            validate_artifact_query(value)


def build_queue(requests, index, paths, registry, runtime_hashes, runtime_commit):
    """Plan candidates only, using exact ISA-specific selectors and a stable identity."""
    validate_requests(requests)
    families = {f["id"]: f for f in registry["families"]}
    require(len(families) == len(registry["families"]), "duplicate family ID")
    tasks = {}
    artifact_index = None
    for req in requests:
        require(isinstance(req, dict) and set(req) == {"isa", "kind", "value"}, "request fields")
        isa, kind, value = req["isa"], req["kind"], req["value"]
        require(all(isinstance(x, str) and x and len(x) <= 4096 for x in (isa, kind, value)), "request value")
        targets = []
        if (isa, kind) == ("rv64", "helper"):
            result = lookup_helper(value, index)
            status = result["status"]
            targets = [("helper", value, status,
                        ["license_review", "runtime_abi_mapping", "runtime_requalification"] if status == "factory_qualified"
                        else ["factory_qualification"] if status == "not_qualified" else ["discover_contract"])]
        elif (isa, kind) == ("amd64", "opcode"):
            try:
                raw = bytes.fromhex(value)
            except ValueError as exc:
                raise ValueError("invalid opcode hex") from exc
            require(0 < len(raw) <= 15, "opcode length")
            value = raw.hex()
            matches = lookup(value, registry)
            targets = [("family", f, "candidate", ["license_review", "runtime_abi_mapping",
                       "runtime_requalification"]) for f in matches]
            if not targets:
                targets = [("opcode", value, "unmapped", ["discover_contract"])]
        elif (isa, kind) == ("any", "artifact"):
            validate_artifact_query(value)
            if artifact_index is None:
                artifact_index = artifact_query_index(paths)
            matches = lookup_indexed_artifact(value, artifact_index)
            targets = [("artifact", a["path"], "source_candidate_only",
                        ["identify_contract", "license_review"]) for a in matches]
            if not targets:
                targets = [("artifact", value, "unknown", ["discover_contract"])]
        else:
            raise ValueError("unsupported ISA/selector pair")
        for target_kind, target, status, gates in targets:
            identity = {"isa": isa, "kind": target_kind, "target": target,
                        "source_commit": registry["source_commit"],
                        "archive_commit": registry["archive_commit"],
                        "runtime_hashes": runtime_hashes, "runtime_commit": runtime_commit}
            key = hashlib.sha256(json.dumps(identity, sort_keys=True, separators=(",", ":")).encode()).hexdigest()
            item = tasks.setdefault(key, {**identity, "id": key, "status": status,
                                        "required_gates": gates, "runtime_admitted": False,
                                        "selectors": set(), "evidence": index.get(target) if target_kind == "helper" else families.get(target) if target_kind == "family" else None,
                                        "candidate_prs": families.get(target, {}).get("candidate_prs", []) if target_kind == "family" else []})
            item["selectors"].add(value)
    ordered = []
    for key in sorted(tasks):
        item = tasks[key]
        item["selectors"] = sorted(item["selectors"])
        ordered.append(copy.deepcopy(item))
    return {"schema": 1, "scope": "planning_only", "requests": len(requests),
            "tasks": ordered, "task_count": len(ordered), "runtime_admitted": 0}

def validate_shift_counts(counts, templates):
    require(type(templates) is int and templates > 0, "shift template count type")
    require(isinstance(counts, dict) and set(counts) == {"model_proven"}, "shift receipt counts")
    require(type(counts["model_proven"]) is int and counts["model_proven"] == templates, "shift receipt count")


def validate_manifest_identity(receipt, registry):
    require(isinstance(receipt, dict), "manifest document type")
    for key in ("source_commit", "source_tree", "bundle_sha256", "source_license"):
        value = receipt.get(key)
        require(isinstance(value, str) and value and value == registry[key], "archive " + key)
    require(receipt.get("kind") == "immutable_factory_archive_not_runtime", "archive boundary")


def validate_manifest_counts(receipt, cov):
    """Require exact JSON integer counts in the untrusted archive manifest."""
    counts = receipt.get("coverage")
    require(isinstance(counts, dict), "manifest coverage type")
    for manifest_key, coverage_key in (("qualified", "qualified_names"),
                                       ("catalog", "catalog_helpers"),
                                       ("remaining", "remaining_count")):
        value = counts.get(manifest_key)
        require(type(value) is int and value >= 0, "manifest coverage count type")
        require(value == cov[coverage_key], "manifest coverage counts")
    history = receipt.get("source_history_commits")
    require(type(history) is int and history > 0, "manifest source history count type")


def audit(root, archive, registry, helper=None, artifact=None, batch=None, all_helpers=False):
    if batch is not None:
        validate_requests(batch)
    require(isinstance(registry, dict) and type(registry.get("schema")) is int and
            registry["schema"] == 1, "unknown registry schema")
    queue_requested = batch is not None or all_helpers
    runtime_commit = git(root, "rev-parse", "HEAD") if queue_requested else None
    receipt = read_pinned(archive / "manifest.json", registry["manifest_sha256"])
    validate_manifest_identity(receipt, registry)
    bundle = archive / "factory-r112.bundle"
    cov = read_pinned(archive / "coverage.json", registry["coverage_sha256"])
    # Validate the document before accessing any of its fields.
    index = helper_index(cov)
    validate_manifest_counts(receipt, cov)
    if all_helpers:
        require((len(batch) if batch is not None else 0) + len(index) <= MAX_BATCH_REQUESTS, "batch size")
    # Unbundle into a disposable bare repository. Do not check out or run any source.
    with tempfile.TemporaryDirectory(prefix="skr-factory-intake-") as tmp:
        pinned = snapshot_bundle(bundle, Path(tmp) / "verified.bundle", registry["bundle_sha256"])
        bare = Path(tmp) / "repo.git"
        subprocess.run(["git", "init", "--bare", "--template=", "-q", str(bare)], check=True, env=git_env())
        git(bare, "bundle", "verify", str(pinned.resolve()))
        git(bare, "bundle", "unbundle", str(pinned.resolve()))
        commit = registry["source_commit"]
        require(git(bare, "rev-parse", commit + "^{tree}") == registry["source_tree"], "source tree")
        require(int(git(bare, "rev-list", "--count", commit)) == receipt["source_history_commits"], "source history")
        paths = git_paths(bare, commit)
        artifact_matches = lookup_artifact(artifact, paths) if artifact is not None else None
    # Reuse the same observations for the family report and queue identity.
    runtime_hash_cache = {}
    def runtime_hash(path):
        if path not in runtime_hash_cache:
            runtime_hash_cache[path] = sha(root / path)
        return runtime_hash_cache[path]
    families = []
    for rule in registry["families"]:
        backend = {}
        if "receipt" in rule:
            proof = read_pinned(archive / rule["receipt"], rule["receipt_sha256"])
            meta = proof["metadata"]
            validate_shift_counts(meta["counts"], rule["templates"])
            require(not proof["blocked"], "shift receipt scope")
            require(meta["logical_sha256"] == rule["logical_sha256"], "shift proof identity")
            for path, key in (("source/usir.c", "usir_semantics_sha256"),
                              ("source/aarch64_emit.c", "native_emitter_sha256")):
                backend[path] = {"factory": meta[key], "runtime": runtime_hash(path)}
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
    if queue_requested:
        requests = [] if batch is None else batch
        require(isinstance(requests, list), "batch requests")
        if all_helpers:
            requests = requests + [{"isa": "rv64", "kind": "helper", "value": n} for n in sorted(index)]
        runtime_hashes = {p: runtime_hash(p) for p in ("source/usir.c", "source/aarch64_emit.c")}
        report["queue"] = build_queue(requests, index, paths, registry, runtime_hashes,
                                      runtime_commit)
        require(git(root, "rev-parse", "HEAD") == runtime_commit,
                "runtime HEAD changed during queue planning")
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
    p.add_argument("--batch", type=Path, help="JSON array of ISA-specific selectors")
    p.add_argument("--all-helpers", action="store_true", help="Plan the entire RV64 catalog")
    a = p.parse_args()
    registry = read(a.root / "tools/factory-intake-r112.json")
    report = audit(a.root, a.archive, registry, a.helper, a.artifact,
                   read_batch(a.batch) if a.batch is not None else None, a.all_helpers)
    if a.opcode is not None:
        report["matches"] = lookup(a.opcode, registry)
    print(json.dumps(report, sort_keys=True, indent=2))

if __name__ == "__main__":
    main()
