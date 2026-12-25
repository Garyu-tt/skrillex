#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later
"""Read-only intake of immutable factory evidence; never imports or runs factory code."""
import argparse
from contextlib import contextmanager
from concurrent.futures import ThreadPoolExecutor
import hashlib
import json
import math
import os
import stat
import subprocess
import sys
import tempfile
import time
from pathlib import Path

MAX_REGISTRY_FAMILIES = 128
# Bound report amplification from per-family PR references.
MAX_CANDIDATE_PRS = 128
MAX_JSON_BYTES = 16 * 1024 * 1024
# R112 has 1131 helpers. Bound the number of expanded per-helper records,
# independently of the size of the compact input JSON.
MAX_HELPER_ENTRIES = 16384
# The pinned R112 history has 123 commits.
MAX_SOURCE_HISTORY = 4096
# Cap expanded tree inventory separately from compressed bundle size.
MAX_SOURCE_TREE_ENTRIES = 16384
# Bound the raw ls-tree stream before buffering or splitting it.
MAX_SOURCE_TREE_BYTES = 16 * 1024 * 1024
MAX_BACKEND_BYTES = 16 * 1024 * 1024
# R112 is about 1.5 MB; cap the private copy independently of caller input.
MAX_BUNDLE_BYTES = 64 * 1024 * 1024
# Bound hashing of backend source files as well as private bundle snapshots.
MAX_HASH_BYTES = 64 * 1024 * 1024
# Bound each local Git invocation; the archive is evidence, never a running service.
GIT_TIMEOUT_SECONDS = 60

HAS_DIRECTORY_OPEN = os.open in os.supports_dir_fd and hasattr(os, "O_NOFOLLOW") and hasattr(os, "O_DIRECTORY")

@contextmanager
def open_regular(path, *, nofollow=False):
    """Reject special inputs; on POSIX a FIFO must not block before fstat."""
    metadata = path.lstat() if nofollow else path.stat()
    if not stat.S_ISREG(metadata.st_mode):
        raise ValueError("evidence must be a regular file")
    flags = (os.O_RDONLY | getattr(os, "O_BINARY", 0)
             | getattr(os, "O_NONBLOCK", 0)
             | (getattr(os, "O_NOFOLLOW", 0) if nofollow else 0))
    if nofollow and HAS_DIRECTORY_OPEN:
        # Anchor the source directory before opening the backend, so a
        # concurrent replacement of that directory cannot redirect the read.
        parent_fd = os.open(path.parent, os.O_RDONLY | os.O_DIRECTORY | os.O_NOFOLLOW)
        try:
            fd = os.open(path.name, flags, dir_fd=parent_fd)
        finally:
            os.close(parent_fd)
    else:
        fd = os.open(path, flags)
    try:
        opened = os.fstat(fd)
        if not stat.S_ISREG(opened.st_mode):
            raise ValueError("evidence must be a regular file")
        if (metadata.st_dev, metadata.st_ino) != (opened.st_dev, opened.st_ino):
            raise ValueError("backend source changed before open" if nofollow
                             else "evidence changed before open")
        stream = os.fdopen(fd, "rb")
    except BaseException:
        os.close(fd)
        raise
    with stream as reader:
        yield reader
        observed = os.fstat(reader.fileno())
        require((metadata.st_size, metadata.st_mtime_ns, metadata.st_ctime_ns) ==
                (observed.st_size, observed.st_mtime_ns, observed.st_ctime_ns),
                "backend source changed during read" if nofollow else "evidence changed during read")


def sha(path):
    digest = hashlib.sha256()
    count = 0
    with open_regular(path) as f:
        while True:
            chunk = f.read(min(1024 * 1024, MAX_HASH_BYTES - count + 1))
            if not chunk:
                return digest.hexdigest()
            count += len(chunk)
            require(count <= MAX_HASH_BYTES, "invalid hash evidence size")
            digest.update(chunk)

def backend_sha(path):
    """Bound runtime source hashing independently of the pinned bundle."""
    digest = hashlib.sha256()
    size = 0
    require(not path.parent.is_symlink() and not path.is_symlink(),
            "backend must be a regular source file, not a symlink")
    with open_regular(path, nofollow=True) as stream:
        while True:
            chunk = stream.read(min(1024 * 1024, MAX_BACKEND_BYTES - size + 1))
            if not chunk:
                break
            size += len(chunk)
            require(size <= MAX_BACKEND_BYTES, "invalid backend size")
            digest.update(chunk)
    require(size > 0, "invalid backend size")
    return digest.hexdigest()


def snapshot_bundle(source, destination):
    """Copy at most the bounded archive size before Git consumes it."""
    copied = 0
    with open_regular(source) as reader, destination.open("wb") as writer:
        while True:
            chunk = reader.read(min(1024 * 1024, MAX_BUNDLE_BYTES - copied + 1))
            if not chunk:
                break
            require(copied + len(chunk) <= MAX_BUNDLE_BYTES, "invalid bundle size")
            writer.write(chunk)
            copied += len(chunk)
    require(copied > 0, "invalid bundle size")


def unique_object(pairs):
    obj = {}
    for key, value in pairs:
        if key in obj:
            raise ValueError("duplicate JSON key: " + key)
        obj[key] = value
    return obj

def invalid_constant(value):
    raise ValueError("nonstandard JSON constant: " + value)

def finite_float(value):
    number = float(value)
    if not math.isfinite(number):
        raise ValueError("nonfinite JSON number: " + value)
    return number

def parse_json(text):
    try:
        return json.loads(text,
                          object_pairs_hook=unique_object,
                          parse_constant=invalid_constant, parse_float=finite_float)
    except RecursionError as exc:
        raise ValueError("JSON nesting exceeds decoder capacity") from exc

def read_json_bytes(path):
    with open_regular(path) as stream:
        data = stream.read(MAX_JSON_BYTES + 1)
    require(0 < len(data) <= MAX_JSON_BYTES, "invalid JSON evidence size")
    return data

def read(path):
    return parse_json(read_json_bytes(path).decode("utf-8"))

def read_verified(path, expected, label="coverage"):
    data = read_json_bytes(path)
    require(hashlib.sha256(data).hexdigest() == expected, label + " hash")
    return parse_json(data.decode("utf-8"))

def require(condition, message):
    if not condition:
        raise ValueError(message)

def git_env():
    # Evidence must be inspected only in the disposable bare repository.
    # Ignore inherited repository selectors, config injection and templates.
    env = {key: value for key, value in os.environ.items()
           if not key.startswith("GIT_")}
    env.update(GIT_CONFIG_NOSYSTEM="1", GIT_CONFIG_GLOBAL=os.devnull)
    return env


def git(path, *args):
    return subprocess.check_output(["git", "-C", str(path), *args],
                                   text=True, env=git_env(), timeout=GIT_TIMEOUT_SECONDS).strip()


def source_tree_bytes(path, commit):
    command = ["git", "-C", str(path), "ls-tree", "-r", "-z", commit]
    deadline = time.monotonic() + GIT_TIMEOUT_SECONDS
    # Read in a worker so a stalled pipe cannot defeat the Git timeout on
    # either POSIX or Windows. Never buffer more than the cap plus one byte.
    with subprocess.Popen(command, stdout=subprocess.PIPE, env=git_env()) as process:
        with ThreadPoolExecutor(max_workers=1) as reader:
            future = reader.submit(process.stdout.read, MAX_SOURCE_TREE_BYTES + 1)
            try:
                try:
                    data = future.result(timeout=max(0, deadline - time.monotonic()))
                except TimeoutError as exc:
                    raise subprocess.TimeoutExpired(command, GIT_TIMEOUT_SECONDS) from exc
                require(len(data) <= MAX_SOURCE_TREE_BYTES, "source tree byte budget")
                code = process.wait(timeout=max(0, deadline - time.monotonic()))
                if code:
                    raise subprocess.CalledProcessError(code, command)
                return data
            finally:
                if process.poll() is None:
                    process.kill()


def valid_hex_digest(value, length):
    return (isinstance(value, str) and len(value) == length and
            all(c in "0123456789abcdef" for c in value))

def valid_sha256(value):
    return valid_hex_digest(value, 64)


def valid_helper_name(name):
    return (isinstance(name, str) and bool(name) and name.isascii()
            and (name[0].isalpha() or name[0] == "_")
            and all(c.isalnum() or c == "_" for c in name))


def helper_index(cov):
    """Validate and index every named RV64 helper without importing factory code."""
    require(type(cov) is dict, "coverage object")
    required = {"schema", "scope", "catalog_helpers", "qualified_names",
                "remaining_count", "qualified", "remaining", "evidence"}
    require(required <= cov.keys(), "missing coverage fields: " + ", ".join(sorted(required - cov.keys())))
    require(type(cov["schema"]) is int and cov["schema"] == 1, "coverage schema")
    for key in ("catalog_helpers", "qualified_names", "remaining_count"):
        require(type(cov[key]) is int and cov[key] >= 0, "invalid integer " + key)
    require(cov["scope"] == "bounded_helper_evidence_not_guest_isa_or_runtime_coverage", "coverage scope")
    qualified, remaining = cov["qualified"], cov["remaining"]
    require(isinstance(qualified, dict) and isinstance(remaining, list), "helper index types")
    require(cov["catalog_helpers"] <= MAX_HELPER_ENTRIES and
            len(qualified) + len(remaining) <= MAX_HELPER_ENTRIES,
            "helper index budget")
    require(all(valid_helper_name(n) for n in list(qualified) + remaining), "helper name")
    require(len(qualified) == cov["qualified_names"], "qualified count")
    require(len(set(remaining)) == len(remaining) == cov["remaining_count"], "remaining count")
    require(not set(qualified).intersection(remaining), "overlapping helpers")
    require(len(qualified) + len(remaining) == cov["catalog_helpers"], "catalog count")
    require(type(cov["evidence"]) is list, "evidence list")
    require(len(cov["evidence"]) <= len(qualified), "evidence count budget")
    evidence = {}
    for entry in cov["evidence"]:
        require(type(entry) is dict, "evidence entry object")
        required_entry = {"revision", "helpers", "cases_per_host",
                          "manifest_sha256", "receipt_sha256"}
        require(required_entry <= entry.keys(),
                "missing evidence fields: " + ", ".join(sorted(required_entry - entry.keys())))
        revision = entry["revision"]
        require(isinstance(revision, str) and bool(revision.strip()), "invalid evidence revision")
        require(revision not in evidence, "duplicate evidence revision")
        for key in ("manifest_sha256", "receipt_sha256"):
            digest = entry[key]
            require(valid_sha256(digest), "evidence digest")
        require(type(entry["cases_per_host"]) is int and entry["cases_per_host"] > 0, "case count")
        require(type(entry["helpers"]) is int and entry["helpers"] > 0, "helper count")
        evidence[revision] = entry
    counts = {}
    for revision in qualified.values():
        require(isinstance(revision, str) and bool(revision.strip()), "invalid helper revision")
        require(revision in evidence, "missing helper evidence")
        counts[revision] = counts.get(revision, 0) + 1
    require(counts == {r: e["helpers"] for r, e in evidence.items()}, "revision helper counts")
    return {n: {"isa": "rv64", "helper": n, "status": "factory_qualified",
                "revision": r, "evidence": evidence[r], "runtime_admitted": False}
            for n, r in qualified.items()} | {
            n: {"isa": "rv64", "helper": n, "status": "not_qualified",
                "runtime_admitted": False} for n in remaining}

def validate_helper_query(name):
    require(valid_helper_name(name), "invalid helper query")


def lookup_helper(name, index):
    """Exact helper symbol only; never infer equivalence to another guest ISA."""
    validate_helper_query(name)
    return index.get(name, {"isa": "rv64", "helper": name, "status": "unknown",
                            "runtime_admitted": False})


def validate_artifact_query(name):
    require(isinstance(name, str) and name and chr(0) not in name and
            not name.startswith("/") and
            all(part not in ("", ".", "..") for part in name.split("/")),
            "invalid artifact query")


def lookup_artifact(name, paths):
    """Discover exact paths or basenames in the pinned tree; not a proof of support."""
    validate_artifact_query(name)
    matches = [path for path in paths
               if path == name or ("/" not in name and path.rsplit("/", 1)[-1] == name)]
    return [{"path": path, "status": "source_candidate_only",
             "runtime_admitted": False} for path in sorted(matches)]

# Only the bounded group-2 forms described by the R112 registry are
# candidates. /6 and rotations in the narrow one/CL family are not covered.
SHIFT_GROUPS = {
    **dict.fromkeys(("c0", "c1"), frozenset({0, 1, 2, 3, 4, 5, 7})),
    **dict.fromkeys(("d0", "d1", "d2", "d3"), frozenset({4, 5, 7})),
}


def audit(root, archive, registry, helper=None, artifact=None):
    if helper is not None:
        validate_helper_query(helper)
    if artifact is not None:
        validate_artifact_query(artifact)
    require(type(registry) is dict, "registry object")
    require(type(registry.get("schema")) is int and registry["schema"] == 1, "unknown registry schema")
    for key, length in (("source_commit", 40), ("source_tree", 40),
                        ("archive_commit", 40), ("bundle_sha256", 64),
                        ("coverage_sha256", 64)):
        require(valid_hex_digest(registry.get(key), length), "invalid registry identity: " + key)
    license_id = registry.get("source_license")
    require(isinstance(license_id, str) and bool(license_id.strip()), "registry source license")
    families = registry.get("families")
    require(type(families) is list, "registry families list")
    require(len(families) <= MAX_REGISTRY_FAMILIES, "invalid registry family count")
    seen = set()
    receipt_hashes = {}
    receipt_scopes = {}
    for rule in families:
        require(type(rule) is dict, "registry family object")
        identity = rule.get("id")
        require(isinstance(identity, str) and bool(identity.strip()), "registry family id")
        require(identity not in seen, "duplicate registry family id")
        seen.add(identity)
        opcodes = rule.get("opcode")
        require(type(opcodes) is list and bool(opcodes) and
                all(isinstance(op, str) and op in SHIFT_GROUPS for op in opcodes) and
                len(set(opcodes)) == len(opcodes), "registry opcode")
        groups = rule.get("groups")
        require(type(groups) is list and bool(groups) and
                all(type(group) is int and all(group in SHIFT_GROUPS[op] for op in opcodes)
                    for group in groups) and
                len(set(groups)) == len(groups), "registry groups")
        candidates = rule.get("candidate_prs")
        require(type(candidates) is list, "registry candidate PRs")
        require(len(candidates) <= MAX_CANDIDATE_PRS, "invalid registry candidate PR count")
        require(all(type(pr) is int and pr > 0 for pr in candidates) and
                len(set(candidates)) == len(candidates), "registry candidate PRs")
        scope = rule.get("scope")
        require(isinstance(scope, str) and bool(scope.strip()), "registry family scope")
        admission = rule.get("admission")
        require(isinstance(admission, str) and bool(admission.strip()), "registry family admission")
        if "receipt" not in rule:
            require(not ({"templates", "logical_sha256", "receipt_sha256"} & rule.keys()),
                    "incomplete shift registry metadata")
        if "receipt" in rule:
            filename = rule["receipt"]
            require(isinstance(filename, str) and filename.endswith(".json") and
                    len(filename) > 5 and filename.isascii() and
                    all(c.isalnum() or c in "._-" for c in filename),
                    "invalid receipt filename")
            require(type(rule.get("templates")) is int and rule["templates"] > 0,
                    "invalid shift template count")
            require(valid_sha256(rule.get("logical_sha256")), "shift proof identity")
            require(valid_sha256(rule.get("receipt_sha256")), "shift receipt hash identity")
            require(receipt_hashes.setdefault(filename, rule["receipt_sha256"]) == rule["receipt_sha256"],
                    "conflicting receipt hash: " + filename)
            scope_identity = (rule["templates"], rule["logical_sha256"])
            require(receipt_scopes.setdefault(filename, scope_identity) == scope_identity,
                    "conflicting receipt scope: " + filename)
    receipt = read(archive / "manifest.json")
    require(type(receipt) is dict, "manifest object")
    fields = {"source_commit", "source_tree", "bundle_sha256", "source_license",
              "kind", "coverage", "source_history_commits"}
    require(fields <= receipt.keys(), "missing manifest fields")
    coverage = receipt["coverage"]
    require(type(coverage) is dict, "manifest coverage object")
    for key in ("qualified", "catalog", "remaining"):
        require(type(coverage.get(key)) is int and coverage[key] >= 0,
                "invalid manifest coverage count: " + key)
    require(coverage["qualified"] + coverage["remaining"] == coverage["catalog"],
            "manifest coverage partition")
    require(type(receipt["source_history_commits"]) is int and
            receipt["source_history_commits"] > 0, "invalid manifest source history count")
    require(receipt["source_history_commits"] <= MAX_SOURCE_HISTORY, "source history budget")
    for key in ("source_commit", "source_tree", "bundle_sha256", "source_license"):
        require(receipt[key] == registry[key], "archive " + key)
    require(receipt["kind"] == "immutable_factory_archive_not_runtime", "archive boundary")
    bundle = archive / "factory-r112.bundle"
    cov = read_verified(archive / "coverage.json", registry["coverage_sha256"])
    index = helper_index(cov)
    for key, expected in (("qualified", cov["qualified_names"]),
                          ("catalog", cov["catalog_helpers"]),
                          ("remaining", cov["remaining_count"])):
        require(coverage[key] == expected, "manifest coverage counts: " + key)
    # Unbundle into a disposable bare repository. Do not check out or run any source.
    with tempfile.TemporaryDirectory(prefix="skr-factory-intake-") as tmp:
        # Hash a private snapshot and give Git that same snapshot, never the
        # mutable archive path. Copy in bounded chunks rather than into RAM.
        snapshot = Path(tmp) / bundle.name
        snapshot_bundle(bundle, snapshot)
        require(sha(snapshot) == registry["bundle_sha256"], "bundle hash")
        subprocess.run(["git", "init", "--bare", "-q", "--template=", "--object-format=sha1", tmp],
                       check=True, env=git_env(), timeout=GIT_TIMEOUT_SECONDS)
        git(tmp, "bundle", "verify", str(snapshot.resolve()))
        git(tmp, "bundle", "unbundle", str(snapshot.resolve()))
        commit = registry["source_commit"]
        require(git(tmp, "cat-file", "-t", commit) == "commit", "source identity is not a commit")
        require(git(tmp, "rev-parse", commit + "^{tree}") == registry["source_tree"], "source tree")
        expected_history = receipt["source_history_commits"]
        require(int(git(tmp, "rev-list", "--count", f"--max-count={expected_history + 1}", commit))
                == expected_history, "source history")
        raw_records = source_tree_bytes(tmp, commit)
        require(raw_records.count(b"\0") <= MAX_SOURCE_TREE_ENTRIES, "source tree entry budget")
        records = raw_records.split(b"\0")
        del raw_records
        paths, source_files = [], []
        for record in records:
            if not record:
                continue
            metadata, raw_path = record.split(b"\t", 1)
            mode, kind, _oid = metadata.split(b" ")
            path = raw_path.decode("utf-8", errors="surrogateescape")
            paths.append(path)
            if mode in (b"100644", b"100755") and kind == b"blob":
                source_files.append(path)
        artifact_matches = lookup_artifact(artifact, source_files) if artifact is not None else None
    families = []
    # Reuse the first observed digest across families in this report.
    runtime_hashes = {}
    # Registry preflight enforces identical hash and scope for shared receipts.
    receipt_backends = {}
    for rule in registry["families"]:
        backend = {}
        if "receipt" in rule:
            filename = rule["receipt"]
            backend_fields = (("source/usir.c", "usir_semantics_sha256"),
                              ("source/aarch64_emit.c", "native_emitter_sha256"))
            if filename not in receipt_backends:
                proof = read_verified(archive / filename, rule["receipt_sha256"], "shift receipt")
                require(type(proof) is dict and {"metadata", "blocked"} <= proof.keys(),
                        "invalid shift receipt object or missing fields")
                meta = proof["metadata"]
                require(type(meta) is dict and {"counts", "logical_sha256",
                        "usir_semantics_sha256", "native_emitter_sha256"} <= meta.keys(),
                        "invalid shift receipt metadata or missing fields")
                require(type(rule["templates"]) is int and rule["templates"] > 0 and
                        isinstance(meta["counts"], dict) and set(meta["counts"]) == {"model_proven"} and
                        type(meta["counts"]["model_proven"]) is int and
                        meta["counts"]["model_proven"] == rule["templates"] and
                        type(proof["blocked"]) is list and not proof["blocked"], "shift receipt scope")
                require(valid_sha256(meta["logical_sha256"]) and
                        meta["logical_sha256"] == rule["logical_sha256"], "shift proof identity")
                for _, key in backend_fields:
                    require(valid_sha256(meta[key]), "invalid shift backend digest: " + key)
                receipt_backends[filename] = {key: meta[key] for _, key in backend_fields}
                del proof, meta
            for path, key in backend_fields:
                if path not in runtime_hashes:
                    runtime_hashes[path] = backend_sha(root / path)
                backend[path] = {"factory": receipt_backends[filename][key], "runtime": runtime_hashes[path]}
                backend[path]["exact"] = backend[path]["factory"] == backend[path]["runtime"]
        families.append({"id": rule["id"], "candidate_prs": rule["candidate_prs"],
                         "backend_hashes": backend, "status": "not_admitted", "scope": rule["scope"],
                         "reason": rule["admission"]})
    report = {"source_commit": registry["source_commit"], "archive_commit": registry["archive_commit"],
            "coverage": {k: cov[k] for k in ("scope","catalog_helpers","qualified_names","remaining_count")},
            "families": families, "admitted": 0,
            "helper_index": {"isa": "rv64", "indexed": len(index), "runtime_admitted": 0}}
    if helper is not None:
        report["helper_match"] = lookup_helper(helper, index)
    # Keep total tree entries distinct from actual archived regular files.
    report["source_inventory"] = {"paths": len(paths),
                                  "regular_source_files": len(source_files),
                                  "non_regular_entries": len(paths) - len(source_files),
                                  "runtime_admitted": 0}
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
    if group not in SHIFT_GROUPS[f"{op:02x}"]:
        return []
    return [f["id"] for f in registry["families"]
            if f"{op:02x}" in f["opcode"] and group in f["groups"]]

def main():
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument("--root", type=Path, default=Path("."))
    p.add_argument("--archive", type=Path, required=True)
    def opcode_argument(raw):
        try:
            code = bytes.fromhex(raw)
        except ValueError as exc:
            raise argparse.ArgumentTypeError("opcode must be hexadecimal bytes") from exc
        if not 1 <= len(code) <= 15:
            raise argparse.ArgumentTypeError("opcode must contain 1 to 15 bytes")
        return raw
    p.add_argument("--opcode", type=opcode_argument)
    def query_argument(validator):
        def parse(raw):
            try:
                validator(raw)
            except ValueError as exc:
                raise argparse.ArgumentTypeError(str(exc)) from exc
            return raw
        return parse
    p.add_argument("--helper", type=query_argument(validate_helper_query),
                   help="Exact RV64 helper symbol, not an opcode")
    p.add_argument("--artifact", type=query_argument(validate_artifact_query),
                   help="Exact factory path or basename (discovery only)")
    a = p.parse_args()
    try:
        registry = read(a.root / "tools/factory-intake-r112.json")
        report = audit(a.root, a.archive, registry, a.helper, a.artifact)
        if a.opcode is not None:
            report["matches"] = lookup(a.opcode, registry)
    except (ValueError, OSError, subprocess.CalledProcessError, subprocess.TimeoutExpired) as exc:
        print(f"factory intake: {exc}", file=sys.stderr)
        raise SystemExit(1) from None
    print(json.dumps(report, sort_keys=True, indent=2))

if __name__ == "__main__":
    main()
