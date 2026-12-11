#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later
import importlib.util
import os
import subprocess
import sys
import tempfile
from pathlib import Path
from unittest.mock import patch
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
# Verify the read request itself is bounded; a size check after read_bytes
# would still let a large file exhaust host memory.
with tempfile.TemporaryDirectory() as tmp:
    src = Path(tmp) / "raw.bin"
    dst = Path(tmp) / "packed.bin"
    limit = m.MAX_PAYLOAD - len(m.SLOT)
    src.write_bytes(bytes(limit))
    assert m.read_raw(src) == bytes(limit)
    ok = subprocess.run([sys.executable, spec.origin, str(src), str(dst)],
                        capture_output=True, text=True, timeout=10)
    assert ok.returncode == 0, ok.stderr
    assert dst.read_bytes() == m.pack(bytes(limit))
    before = dst.read_bytes()
    for length in (limit + 1, limit * 16):
        src.write_bytes(bytes(length))
        with patch.object(Path, "open", autospec=True) as open_file:
            stream = open_file.return_value.__enter__.return_value
            stream.read.return_value = bytes(limit + 1)
            try:
                m.read_raw(src)
            except ValueError as exc:
                assert str(exc) == "launcher exceeds Exoboot payload limit"
            else:
                raise AssertionError("oversized raw launcher accepted")
            open_file.assert_called_once_with(src, "rb")
            stream.read.assert_called_once_with(limit + 1)
        rejected = subprocess.run([sys.executable, spec.origin, str(src), str(dst)],
                                  capture_output=True, text=True, timeout=10)
        assert rejected.returncode == 2, rejected.stderr
        assert "launcher exceeds Exoboot payload limit" in rejected.stderr
        assert dst.read_bytes() == before and src.read_bytes() == bytes(length)
# Named pipes are not launcher files: opening them without a peer can hang.
if hasattr(os, "mkfifo"):
    with tempfile.TemporaryDirectory() as tmp:
        root = Path(tmp)
        src = root / "raw.bin"
        dst = root / "packed.bin"
        fifo = root / "pipe"
        alias = root / "pipe-link"
        src.write_bytes(raw)
        dst.write_bytes(b"existing output")
        os.mkfifo(fifo)
        alias.symlink_to(fifo)
        for path in (fifo, alias):
            for source, output, diagnostic in (
                (path, dst, "cannot read raw launcher: expected a regular input file"),
                (src, path, "cannot write packed launcher: expected a regular output file"),
            ):
                refused = subprocess.run([sys.executable, spec.origin, str(source), str(output)],
                                         capture_output=True, text=True, timeout=3)
                assert refused.returncode == 2, refused.stderr
                assert refused.stdout == "" and diagnostic in refused.stderr, refused.stderr
                assert fifo.is_fifo() and alias.is_symlink() and alias.is_fifo()
                assert src.read_bytes() == raw and dst.read_bytes() == b"existing output"
        ok = subprocess.run([sys.executable, spec.origin, str(src), str(dst)],
                            capture_output=True, text=True, timeout=3)
        assert ok.returncode == 0 and dst.read_bytes() == p, ok.stderr
# A dangling output link is not an absent output pathname. Do not create its target.
if hasattr(os, "symlink") and os.name != "nt":
    with tempfile.TemporaryDirectory() as tmp:
        root = Path(tmp)
        src = root / "raw.bin"
        target = root / "destination.bin"
        alias = root / "output-link"
        src.write_bytes(raw)
        alias.symlink_to(target.name)
        def run(output):
            return subprocess.run([sys.executable, spec.origin, str(src), str(output)],
                                  capture_output=True, text=True, timeout=15)
        refused = run(alias)
        assert refused.returncode == 2, refused.stderr
        assert refused.stdout == "" and "cannot write packed launcher: dangling output symlink" in refused.stderr
        assert alias.is_symlink() and os.readlink(alias) == target.name and not target.exists()
        assert src.read_bytes() == raw
        # A genuinely absent output and a link to an existing regular output remain supported.
        created = run(target)
        assert created.returncode == 0 and target.read_bytes() == p, created.stderr
        target.write_bytes(b"old output")
        replaced = run(alias)
        assert replaced.returncode == 0 and target.read_bytes() == p, replaced.stderr
        assert alias.is_symlink() and os.readlink(alias) == target.name and src.read_bytes() == raw
print("Exoboot launcher packaging: PASS")
