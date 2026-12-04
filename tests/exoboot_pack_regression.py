#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
import importlib.util
import os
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
# The CLI must not overwrite the input through a different filesystem name.
with tempfile.TemporaryDirectory() as tmp:
    src = Path(tmp) / "raw.bin"
    alias = Path(tmp) / "alias.bin"
    dst = Path(tmp) / "packed.bin"
    src.write_bytes(raw)
    os.link(src, alias)
    def run(output):
        return subprocess.run([sys.executable, spec.origin, str(src), str(output)],
                              capture_output=True, text=True, timeout=10)
    for output in (src, alias):
        rejected = run(output)
        assert rejected.returncode == 2, rejected.stderr
        assert "input and output must differ" in rejected.stderr
        assert src.read_bytes() == alias.read_bytes() == raw
    ok = run(dst)
    assert ok.returncode == 0, ok.stderr
    assert dst.read_bytes() == p and src.read_bytes() == raw
print("Exoboot launcher packaging: PASS")
