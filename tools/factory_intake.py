#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later
"""Read-only intake of immutable factory evidence; never imports or runs factory code."""
import argparse
import copy
import hashlib
import json
import math
import subprocess
import tempfile
from pathlib import Path

def sha(path):
    with path.open("rb") as f:
        return hashlib.file_digest(f, "sha256").hexdigest()

def read(path):
    def unique_fields(pairs):
        result = {}
        for key, value in pairs:
            require(key not in result, "duplicate evidence field")
            result[key] = value
        return result
    def reject_constant(token):
        raise ValueError("nonfinite evidence JSON constant: " + token)
    def finite_float(token):
        value = float(token)
        require(math.isfinite(value), "nonfinite evidence JSON number")
        return value
    try:
        document = json.loads(path.read_text(encoding="utf-8"), object_pairs_hook=unique_fields,
                              parse_constant=reject_constant, parse_float=finite_float)
    except RecursionError as exc:
        raise ValueError("evidence JSON nesting exceeds decoder limit") from exc
    # JSON escape sequences can introduce lone surrogates despite strict UTF-8 input.
    exhausted = object()
    pending = [iter((document,))]
    while pending:
        node = next(pending[-1], exhausted)
        if node is exhausted:
            pending.pop()
            continue
        if isinstance(node, str):
            require(not any(0xD800 <= ord(c) <= 0xDFFF for c in node),
                    "evidence JSON strings must contain valid Unicode scalar values")
        elif isinstance(node, dict):
            pending.append(iter(node))
            pending.append(iter(node.values()))
        elif isinstance(node, list):
            pending.append(iter(node))
    return document

def require(condition, message):
    if not condition:
        raise ValueError(message)

def validate_requests(requests):
    require(isinstance(requests, list) and len(requests) <= 10000, "batch size")
    for req in requests:
        require(isinstance(req, dict) and set(req) == {"isa", "kind", "value"}, "request fields")
        require(all(isinstance(req[k], str) and req[k] and len(req[k]) <= 4096
                    for k in ("isa", "kind", "value")), "request value")
        require(not any(0xD800 <= ord(c) <= 0xDFFF for value in req.values() for c in value),
                "batch request strings must contain valid Unicode scalar values")


MAX_BATCH_BYTES = 16 * 1024 * 1024
MAX_QUEUE_TASKS = 10000


def read_batch(path):
    def unique_fields(pairs):
        result = {}
        for key, value in pairs:
            require(key not in result, "duplicate batch field")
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
    except UnicodeDecodeError as exc:
        raise ValueError("batch file must be valid UTF-8") from exc
    except RecursionError as exc:
        raise ValueError("batch JSON nesting exceeds decoder limit") from exc
    require(isinstance(requests, list), "batch requests must be an array")
    validate_requests(requests)
    return requests


def git(path, *args):
    return subprocess.check_output(["git", "-C", str(path), *args], text=True).strip()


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

def validate_helper(name):
    require(isinstance(name, str) and 0 < len(name) <= 4096 and "\0" not in name and
            not any(0xD800 <= ord(c) <= 0xDFFF for c in name),
            "invalid helper query")


def lookup_helper(name, index):
    """Exact helper symbol only; never infer equivalence to another guest ISA."""
    validate_helper(name)
    return index.get(name, {"isa": "rv64", "helper": name, "status": "unknown",
                            "runtime_admitted": False})


def validate_artifact(name):
    require(isinstance(name, str) and 0 < len(name) <= 4096 and "\0" not in name and not name.startswith("/") and
            not any(0xD800 <= ord(c) <= 0xDFFF for c in name) and
            all(part not in ("", ".", "..") for part in name.split("/")),
            "invalid artifact query")


def normalize_selector(isa, kind, value):
    if (isa, kind) == ("rv64", "helper"):
        validate_helper(value)
        return value
    if (isa, kind) == ("amd64", "opcode"):
        require(isinstance(value, str) and 0 < len(value) <= 4096, "opcode query length or type")
        try:
            raw = bytes.fromhex(value)
        except ValueError as exc:
            raise ValueError("invalid opcode hex") from exc
        require(0 < len(raw) <= 15, "opcode length")
        return raw.hex()
    if (isa, kind) == ("any", "artifact"):
        validate_artifact(value)
        return value
    raise ValueError("unsupported ISA/selector pair")


def lookup_artifact(name, paths):
    """Discover exact paths or basenames in the pinned tree; not a proof of support."""
    validate_artifact(name)
    matches = [path for path in paths
               if path == name or ("/" not in name and path.rsplit("/", 1)[-1] == name)]
    return [{"path": path, "status": "source_candidate_only",
             "runtime_admitted": False} for path in sorted(matches)]


def family_metadata(family):
    prs, admission = family.get("candidate_prs"), family.get("admission")
    require(isinstance(prs, list) and all(type(n) is int and n > 0 for n in prs)
            and len(set(prs)) == len(prs), "family candidate PR list")
    require(isinstance(admission, str) and bool(admission.strip())
            and admission == admission.strip(), "family admission reason")


def family_index(registry):
    """Validate stable family identity before any matching or archive access."""
    families = registry.get("families") if isinstance(registry, dict) else None
    require(isinstance(families, list), "family list")
    result = {}
    for family in families:
        ident = family.get("id") if isinstance(family, dict) else None
        require(isinstance(ident, str) and ident and ident == ident.strip(), "family ID")
        require(ident not in result, "duplicate family ID")
        opcodes, groups = family.get("opcode"), family.get("groups")
        require(isinstance(opcodes, list) and bool(opcodes) and
                all(isinstance(op, str) and len(op) == 2 and
                    all(c in "0123456789abcdef" for c in op) for op in opcodes) and
                len(set(opcodes)) == len(opcodes), "family opcode list")
        require(isinstance(groups, list) and bool(groups) and
                all(type(g) is int and 0 <= g <= 7 for g in groups) and
                len(set(groups)) == len(groups), "family group list")
        family_metadata(family)
        result[ident] = family
    return result


def build_queue(requests, index, paths, registry, runtime_hashes, runtime_commit):
    """Plan candidates only, using exact ISA-specific selectors and a stable identity."""
    validate_requests(requests)
    families = family_index(registry)
    tasks = {}
    seen_selectors = set()
    artifact_paths = None
    for req in requests:
        isa, kind, value = req["isa"], req["kind"], req["value"]
        value = normalize_selector(isa, kind, value)
        selector = (isa, kind, value)
        if selector in seen_selectors:
            continue
        seen_selectors.add(selector)
        targets = []
        if (isa, kind) == ("rv64", "helper"):
            result = lookup_helper(value, index)
            status = result["status"]
            targets = [("helper", value, status,
                        ["license_review", "runtime_abi_mapping", "runtime_requalification"] if status == "factory_qualified"
                        else ["factory_qualification"] if status == "not_qualified" else ["discover_contract"])]
        elif (isa, kind) == ("amd64", "opcode"):
            matches = _lookup_indexed(value, families)
            targets = [("family", f, "candidate", ["license_review", "runtime_abi_mapping",
                       "runtime_requalification"]) for f in matches]
            if not targets:
                targets = [("opcode", value, "unmapped", ["discover_contract"])]
        elif (isa, kind) == ("any", "artifact"):
            if artifact_paths is None:
                artifact_paths = {}
                for path in paths:
                    artifact_paths.setdefault(path, []).append(path)
                    if "/" in path:
                        artifact_paths.setdefault(path.rsplit("/", 1)[-1], []).append(path)
            matches = lookup_artifact(value, artifact_paths.get(value, []))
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
            if key not in tasks:
                require(len(tasks) < MAX_QUEUE_TASKS, "expanded task limit")
            item = tasks.setdefault(key, {**identity, "id": key, "status": status,
                                        "required_gates": gates, "runtime_admitted": False,
                                        "selectors": set(), "evidence": index.get(target) if target_kind == "helper" else families.get(target) if target_kind == "family" else None,
                                        "candidate_prs": families.get(target, {}).get("candidate_prs", []) if target_kind == "family" else []})
            item["selectors"].add(value)
    ordered = []
    for key in sorted(tasks):
        item = tasks[key]
        item["selectors"] = sorted(item["selectors"])
        # Detach each published task from mutable input metadata and sibling tasks.
        ordered.append(copy.deepcopy(item))
    return {"schema": 1, "scope": "planning_only", "requests": len(requests),
            "tasks": ordered, "task_count": len(ordered), "runtime_admitted": 0}

def validate_manifest_counts(receipt, cov):
    counts = receipt.get("coverage") if isinstance(receipt, dict) else None
    require(isinstance(counts, dict), "manifest coverage counts")
    for key, field in (("qualified", "qualified_names"), ("catalog", "catalog_helpers"),
                       ("remaining", "remaining_count")):
        value = counts.get(key)
        require(type(value) is int and value == cov[field], "manifest coverage counts")


def validate_shift_proof(proof, rule):
    require(isinstance(proof, dict) and isinstance(proof.get("metadata"), dict), "shift receipt shape")
    meta = proof["metadata"]
    counts = meta.get("counts")
    templates = rule.get("templates")
    require(type(templates) is int and templates > 0 and isinstance(counts, dict) and
            set(counts) == {"model_proven"} and type(counts["model_proven"]) is int and
            counts["model_proven"] == templates and isinstance(proof.get("blocked"), list) and
            not proof["blocked"], "shift receipt scope")
    for key in ("logical_sha256", "usir_semantics_sha256", "native_emitter_sha256"):
        digest = meta.get(key)
        require(isinstance(digest, str) and len(digest) == 64 and
                all(c in "0123456789abcdef" for c in digest), "shift receipt digest " + key)
    require(meta["logical_sha256"] == rule.get("logical_sha256"), "shift proof identity")
    return meta


def audit(root, archive, registry, helper=None, artifact=None, batch=None, all_helpers=False):
    if helper is not None:
        validate_helper(helper)
    if artifact is not None:
        validate_artifact(artifact)
    if batch is not None:
        validate_requests(batch)
        for req in batch:
            normalize_selector(req["isa"], req["kind"], req["value"])
    require(isinstance(registry, dict) and type(registry.get("schema")) is int
            and registry["schema"] == 1, "unknown registry schema")
    family_index(registry)
    receipt = read(archive / "manifest.json")
    for key in ("source_commit", "source_tree", "bundle_sha256", "source_license"):
        require(receipt[key] == registry[key], "archive " + key)
    require(receipt["kind"] == "immutable_factory_archive_not_runtime", "archive boundary")
    bundle = archive / "factory-r112.bundle"
    require(sha(bundle) == registry["bundle_sha256"], "bundle hash")
    require(sha(archive / "coverage.json") == registry["coverage_sha256"], "coverage hash")
    cov = read(archive / "coverage.json")
    # Validate the coverage shape before dereferencing any fields.
    index = helper_index(cov)
    validate_manifest_counts(receipt, cov)
    history_count = receipt.get("source_history_commits")
    require(type(history_count) is int and history_count > 0, "manifest source history count")
    # Bound the final queue before Git, including selectors generated by --all-helpers.
    requests = None
    if batch is not None or all_helpers:
        requests = [] if batch is None else batch
        if all_helpers:
            require(len(requests) + len(index) <= 10000, "batch size")
            requests = requests + [{"isa": "rv64", "kind": "helper", "value": n} for n in sorted(index)]
        validate_requests(requests)
    # Unbundle into a disposable bare repository. Do not check out or run any source.
    with tempfile.TemporaryDirectory(prefix="skr-factory-intake-") as tmp:
        subprocess.run(["git", "init", "--bare", "-q", tmp], check=True)
        git(tmp, "bundle", "verify", str(bundle.resolve()))
        git(tmp, "bundle", "unbundle", str(bundle.resolve()))
        commit = registry["source_commit"]
        require(git(tmp, "rev-parse", commit + "^{tree}") == registry["source_tree"], "source tree")
        require(int(git(tmp, "rev-list", "--count", commit)) == history_count, "source history")
        paths = subprocess.check_output(["git", "-C", tmp, "ls-tree", "-r", "--name-only", "-z", commit]).decode("utf-8", errors="surrogateescape").split(chr(0))
        paths = [path for path in paths if path]
        artifact_matches = lookup_artifact(artifact, paths) if artifact is not None else None
    families = []
    for rule in registry["families"]:
        backend = {}
        if "receipt" in rule:
            proof = read(archive / rule["receipt"])
            meta = validate_shift_proof(proof, rule)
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
    if requests is not None:
        runtime_hashes = {p: sha(root / p) for p in ("source/usir.c", "source/aarch64_emit.c")}
        report["queue"] = build_queue(requests, index, paths, registry, runtime_hashes,
                                      git(root, "rev-parse", "HEAD"))
    return report

def lookup(raw, registry):
    return _lookup_indexed(raw, family_index(registry))


def _lookup_indexed(raw, families):
    """Match against the already validated family index."""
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
    return [f["id"] for f in families.values()
            if f"{op:02x}" in f["opcode"] and group in f["groups"]]

def main():
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument("--root", type=Path, default=Path("."))
    p.add_argument("--archive", type=Path, required=True)
    p.add_argument("--opcode")
    p.add_argument("--helper", help="Exact RV64 helper symbol, not an opcode")
    p.add_argument("--artifact", help="Exact factory path or basename (discovery only)")
    p.add_argument("--batch", type=Path, help="JSON array of ISA-specific selectors (maximum 16 MiB UTF-8 file)")
    p.add_argument("--all-helpers", action="store_true", help="Plan the entire RV64 catalog")
    a = p.parse_args()
    try:
        if a.opcode is not None:
            a.opcode = normalize_selector("amd64", "opcode", a.opcode)
        if a.helper is not None:
            validate_helper(a.helper)
        if a.artifact is not None:
            validate_artifact(a.artifact)
        try:
            batch = read_batch(a.batch) if a.batch is not None else None
        except OSError:
            p.error("unreadable batch file")
        if batch is not None:
            for req in batch:
                normalize_selector(req["isa"], req["kind"], req["value"])
    except ValueError as exc:
        p.error(str(exc))
    registry = read(a.root / "tools/factory-intake-r112.json")
    report = audit(a.root, a.archive, registry, a.helper, a.artifact, batch, a.all_helpers)
    if a.opcode is not None:
        report["matches"] = lookup(a.opcode, registry)
    print(json.dumps(report, sort_keys=True, indent=2))

if __name__ == "__main__":
    main()
