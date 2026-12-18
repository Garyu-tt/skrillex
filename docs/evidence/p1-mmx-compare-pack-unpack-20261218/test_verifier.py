#!/usr/bin/env python3
"""Exercise evidence rejection using temporary copies, without editing inputs."""
import hashlib
import json
from pathlib import Path
import shutil
import subprocess
import sys
import tempfile

SOURCE = Path(__file__).resolve().parent
RESULTS = []


def sha(path):
    return hashlib.sha256(path.read_bytes()).hexdigest()


def check(root, name, expected, marker, optimized=False):
    argv = [sys.executable] + (["-O"] if optimized else []) + [str(root / "verify.py")]
    run = subprocess.run(argv, capture_output=True, text=True)
    if run.returncode != expected or marker not in run.stdout + run.stderr:
        raise SystemExit("unexpected verifier outcome: " + name + "\n" +
                         run.stdout + run.stderr)
    RESULTS.append({"name": name, "python_optimized": optimized,
                    "returncode": run.returncode, "expected_returncode": expected,
                    "stdout": run.stdout, "stderr": run.stderr})


with tempfile.TemporaryDirectory(prefix="mmx-compare-verifier-") as temporary:
    root = Path(temporary) / "evidence"
    shutil.copytree(SOURCE, root)
    check(root, "pristine", 0, "EVIDENCE PASS")
    check(root, "pristine-python-O", 0, "EVIDENCE PASS", optimized=True)
    stream_name = "host/x64-mmx-compare-pack.stdout"
    stream = root / stream_name
    original = stream.read_bytes()
    stream.write_bytes(original + b"tampered\n")
    check(root, "unsealed-stream-change", 1, "artifact seal: " + stream_name)

    # A newly sealed stream must still contain the independently pinned corpus.
    digest = b"be25426e712b62b3be177d37236d9007d065ddd37670be85d8a4373c363b9604"
    if digest not in original:
        raise SystemExit("missing original corpus identity")
    stream.write_bytes(original.replace(digest, b"0" * 64))
    commands_path = root / "host/commands.json"
    records = json.loads(commands_path.read_text())
    matching = [r for r in records if r["name"] == "x64-mmx-compare-pack"]
    if len(matching) != 1:
        raise SystemExit("ambiguous original command")
    matching[0]["stdout_sha256"] = sha(stream)
    commands_path.write_text(json.dumps(records, indent=2) + "\n")
    manifest_path = root / "evidence-manifest.json"
    manifest = json.loads(manifest_path.read_text())
    for name in (stream_name, "host/commands.json"):
        path = root / name
        manifest["files"][name] = {"bytes": path.stat().st_size, "sha256": sha(path)}
    manifest_path.write_text(json.dumps(manifest, indent=2) + "\n")
    check(root, "resealed-wrong-corpus", 1, "corpus: " + stream_name, optimized=True)

print(json.dumps({"schema": "mmx-compare-verifier-controls-v1", "pass": True,
                  "verifier_sha256": sha(SOURCE / "verify.py"),
                  "source_inputs_modified": False, "results": RESULTS}, indent=2))
