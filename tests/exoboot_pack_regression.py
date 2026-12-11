#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later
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
# Exercise the real CLI: rejecting an alias must not truncate the source.
with tempfile.TemporaryDirectory() as tmp:
    root = Path(tmp)
    src = root / "raw.bin"
    src.write_bytes(raw)
    hard = root / "hard.bin"
    os.link(src, hard)
    sym = root / "sym.bin"
    sym.symlink_to(src)
    for alias in (src, hard, sym):
        result = subprocess.run([sys.executable, spec.origin, str(src), str(alias)],
                                capture_output=True, text=True)
        assert result.returncode == 2 and "input and output must differ" in result.stderr
        assert src.read_bytes() == hard.read_bytes() == sym.read_bytes() == raw
    dest = root / "packed.bin"
    for existing in (False, True):
        if existing:
            dest.write_bytes(b"old output")
        result = subprocess.run([sys.executable, spec.origin, str(src), str(dest)],
                                capture_output=True, text=True)
        assert result.returncode == 0, result.stderr
        assert dest.read_bytes() == p and src.read_bytes() == raw
print("Exoboot launcher packaging: PASS")
