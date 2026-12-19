#!/usr/bin/env python3
"""Verify exact original-loader fixture bytes and saved contract receipts."""
import argparse
import hashlib
import json
from pathlib import Path
import re

HERE = Path(__file__).resolve().parent
REPO = HERE.parents[2]


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("--original-loader", type=Path)
    args = parser.parse_args()
    manifest = json.loads((HERE / "MANIFEST.json").read_text())
    for name, receipt in manifest["files"].items():
        path = Path(name)
        assert not path.is_absolute() and ".." not in path.parts
        data = (HERE / path).read_bytes()
        assert len(data) == receipt["bytes"] and hashlib.sha256(data).hexdigest() == receipt["sha256"]
    header = (REPO / "tests/fixtures/p1_ubuntu_isa_gate.h").read_text()
    original = args.original_loader.read_bytes() if args.original_loader else None
    if original is not None:
        assert hashlib.sha256(original).hexdigest() == "cd4df4f3c7b83673d61189bf2eaebd33ca4f2853ab9772b8a25e025ef99b1e81"
    spans = json.loads((HERE / "fixture-spans.json").read_text())
    for span in spans:
        body = re.search(r"static const uint8_t " + span["name"] + r"\[\] = \{(.*?)\};", header, re.S).group(1)
        data = bytes(int(x, 16) for x in re.findall(r"0x([0-9a-f]{2})", body))
        assert len(data) == span["bytes"] and hashlib.sha256(data).hexdigest() == span["sha256"]
        if original is not None:
            assert original[span["start"]:span["end"]] == data
    records = json.loads((HERE / "notes-01/inputs.json").read_text())["records"]
    libc = next(x for x in records if x["kind"] == "libc")
    properties = [p for n in libc["notes"] for p in n.get("properties", [])]
    assert [p["uint32"] for p in properties if p["type"] == 0xc0008002] == [1]
    results = json.loads((HERE / "tests.json").read_text())
    assert len(results) == 2 and all(r["exit_code"] == 0 for r in results)
    for result in results:
        first = json.loads(result["stdout"].splitlines()[0])
        assert first["isa_1"] == 0 and first["libc_needed"] == 1 and first["rejected"]
    print(f"PASS: {len(manifest['files'])} artifact hashes, {len(spans)} exact stock spans, "
          "original libc baseline property and both frozen-profile rejection receipts")


if __name__ == "__main__":
    main()
