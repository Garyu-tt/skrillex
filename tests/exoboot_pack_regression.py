#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later
import importlib.util
import subprocess
import sys
import tempfile
from pathlib import Path
spec = importlib.util.spec_from_file_location("packer", Path(__file__).resolve().parents[1] / "tools/exoboot/pack_launcher.py")
m = importlib.util.module_from_spec(spec)
spec.loader.exec_module(m)
raw = bytes(range(17))
p = m.pack(raw)
assert p[:len(raw)] == raw and p[17:32] == bytes(15)
assert len(p) == 176 and p[-144:] == b"SKRHAND1\x01\x00\x00\x00" + bytes(132)
assert len(m.pack(bytes(m.MAX_PAYLOAD-144))) == m.MAX_PAYLOAD
for bad in (b"", b"\x7fELF", b"MZ", bytes(16)+b"NRO0", p, bytes(m.MAX_PAYLOAD-143)):
    try:
        m.pack(bad)
    except ValueError:
        continue
    raise AssertionError("invalid launcher accepted")
with tempfile.TemporaryDirectory() as tmp:
    d = Path(tmp)
    source = d / "raw source.bin"
    target = d / "new image.bin"
    source.write_bytes(raw)
    def cli(input_path, output_path):
        return subprocess.run([sys.executable, str(Path(m.__file__)), str(input_path), str(output_path)],
                              capture_output=True, text=True, timeout=10)
    assert cli(source, target).returncode == 0 and target.read_bytes() == p
    target.write_bytes(b"known recovery fixture")
    bad = cli(source, target)
    assert bad.returncode == 2 and "output already exists" in bad.stderr
    assert target.read_bytes() == b"known recovery fixture"
    oversized = d / "oversized.bin"
    with oversized.open("wb") as output:
        output.truncate(m.MAX_PAYLOAD * 32)
    fresh = d / "unwritten.bin"
    bad = cli(oversized, fresh)
    assert bad.returncode == 2 and "exceeds" in bad.stderr and not fresh.exists()
print("Exoboot launcher packaging: PASS")
