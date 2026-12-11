#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later
import importlib.util
import contextlib
import io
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
# Extend the #225 last-alignment-boundary matrix through the actual CLI.
# Compare to independently constructed bytes, not another call to pack().
with tempfile.TemporaryDirectory() as tmp:
    src = Path(tmp) / "raw.bin"
    dst = Path(tmp) / "packed.bin"
    trailer = b"SKRHAND1\x01\x00\x00\x00" + bytes(132)
    limit = 0x30000 - len(trailer)
    for delta in range(-15, 17):
        raw = b"\xa5" * (limit + delta)
        src.write_bytes(raw)
        for existing in (False, True):
            dst.unlink(missing_ok=True)
            sentinel = b"previous output"
            if existing:
                dst.write_bytes(sentinel)
            stderr = io.StringIO()
            with patch.object(sys, "argv", [spec.origin, str(src), str(dst)]), contextlib.redirect_stderr(stderr):
                try:
                    m.main()
                    code = 0
                except SystemExit as exc:
                    code = exc.code
            if delta <= 0:
                assert code == 0, (delta, existing, stderr.getvalue())
                expected = raw + bytes(-delta) + trailer
                assert len(expected) == 0x30000
                assert dst.read_bytes() == expected, (delta, existing)
            else:
                assert code == 2, (delta, existing, stderr.getvalue())
                assert "launcher exceeds Exoboot payload limit" in stderr.getvalue()
                if existing:
                    assert dst.read_bytes() == sentinel, delta
                else:
                    assert not dst.exists(), delta
            assert src.read_bytes() == raw, (delta, existing)
print("Exoboot launcher packaging: PASS")
