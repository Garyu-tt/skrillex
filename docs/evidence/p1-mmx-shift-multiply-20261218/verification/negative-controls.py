#!/usr/bin/env python3
"""Verify corruption rejection in isolated copies; never mutate qualified source."""
import hashlib
import json
from pathlib import Path
import shutil
import subprocess
import sys
import tempfile

repo = Path(sys.argv[1]).resolve()
out = Path(sys.argv[2]).resolve()
out.mkdir(parents=True, exist_ok=False)
relative = Path("docs/evidence/p1-mmx-shift-multiply-20261218")
packet = repo / relative
inputs = json.loads((packet / "transport/arm-input-manifest.json").read_bytes())


def sha(path):
    return hashlib.sha256(path.read_bytes()).hexdigest()


def write(path, value):
    path.write_text(json.dumps(value, indent=2) + "\n")


def reseal(directory, name="evidence-manifest.json"):
    path = directory / name
    value = json.loads(path.read_bytes())
    value["files"] = {p.relative_to(directory).as_posix():
                      {"bytes": p.stat().st_size, "sha256": sha(p)}
                      for p in sorted(directory.rglob("*")) if p.is_file() and p != path}
    write(path, value)


def mutate(candidate, name):
    root = candidate / relative
    if name == "artifact-tamper":
        with (root / "host/expanded-matrix.stdout").open("ab") as stream:
            stream.write(b"changed\n")
    elif name == "unexpected-artifact":
        (root / "unexpected.txt").write_text("must be rejected\n")
    elif name == "current-source-tamper":
        with (candidate / "source/x64_mmx_alu.h").open("ab") as stream:
            stream.write(b"\n/* changed */\n")
    elif name == "resealed-wrong-corpus":
        path = root / "host/expanded-matrix.stdout"
        path.write_text(path.read_text().replace(inputs["corpus_sha256"], "0" * 64))
        records = json.loads((root / "host/commands.json").read_bytes())
        for record in records:
            if record["name"] == "expanded-matrix":
                record["stdout_sha256"] = sha(path)
        write(root / "host/commands.json", records)
        reseal(root)
    elif name == "resealed-review-source":
        path = root / "independent/review.json"
        value = json.loads(path.read_bytes())
        value["source_sha256"]["source/x64_mmx_alu.h"] = "0" * 64
        write(path, value)
        reseal(root / "independent", "manifest.json")
        reseal(root)
    elif name == "resealed-prepared-source":
        path = root / "arm/prepared.json"
        value = json.loads(path.read_bytes())
        value["source_sha256"]["source/x64_mmx_alu.h"] = "0" * 64
        write(path, value)
        reseal(root)
    elif name == "resealed-driver-exit":
        path = root / "arm/driver-result.json"
        value = json.loads(path.read_bytes())
        value["exit_code"] = 1
        write(path, value)
        reseal(root)
    else:
        raise ValueError(name)


controls = {
    "artifact-tamper": "artifact seal: host/expanded-matrix.stdout",
    "unexpected-artifact": "artifact inventory:",
    "current-source-tamper": "current source: source/x64_mmx_alu.h",
    "resealed-wrong-corpus": "corpus semantics: host/expanded-matrix.stdout",
    "resealed-review-source": "independent source review",
    "resealed-prepared-source": "prepared source identity",
    "resealed-driver-exit": "driver outcome and donor preservation",
}
records = []
for name, marker in controls.items():
    with tempfile.TemporaryDirectory(prefix="mmx-shift-evidence-negative-") as directory:
        candidate = Path(directory)
        for file in inputs["files"]:
            destination = candidate / file
            destination.parent.mkdir(parents=True, exist_ok=True)
            shutil.copyfile(repo / file, destination)
        shutil.copytree(packet, candidate / relative)
        mutate(candidate, name)
        for optimized in (False, True):
            command = [sys.executable, "-B"] + (["-O"] if optimized else [])
            command += [str(candidate / relative / "verify.py"), "--strict-source"]
            result = subprocess.run(command, capture_output=True, timeout=30)
            stem = name + ("-optimized" if optimized else "-normal")
            for kind, blob in (("stdout", result.stdout), ("stderr", result.stderr)):
                (out / (stem + "." + kind)).write_bytes(blob)
            if result.returncode != 1 or marker not in result.stderr.decode():
                raise RuntimeError((name, optimized, result.returncode, result.stderr.decode()))
            records.append({"name": name, "python_optimized": optimized,
                            "returncode": result.returncode, "expected_marker": marker,
                            "stdout_sha256": sha(out / (stem + ".stdout")),
                            "stderr_sha256": sha(out / (stem + ".stderr"))})
write(out / "result.json", {"status": "PASS", "controls": len(controls),
                          "executions": len(records), "verifier_sha256": sha(packet / "verify.py"),
                          "records": records, "source_modified": False})
print("MMX evidence negative controls PASS: seven mutations, normal and Python -O; 14 rejected copies")
