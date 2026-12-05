#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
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
# Validation must precede any write to a distinct output path.
with tempfile.TemporaryDirectory() as tmp:
    src = Path(tmp) / "invalid.bin"
    dst = Path(tmp) / "existing.bin"
    absent = Path(tmp) / "absent.bin"
    sentinel = b"previous output\x00\xff"
    for bad, reason in (
        (b"", "expected an already linked raw BPMP first stage"),
        (b"\x7fELF", "expected an already linked raw BPMP first stage"),
        (b"MZ", "expected an already linked raw BPMP first stage"),
        (bytes(16)+b"NRO0", "expected an already linked raw BPMP first stage"),
        (p, "input already contains a blank V1 trailer"),
        (bytes(m.MAX_PAYLOAD-143), "launcher exceeds Exoboot payload limit"),
    ):
        src.write_bytes(bad)
        dst.write_bytes(sentinel)
        for output in (dst, absent):
            rejected = subprocess.run([sys.executable, spec.origin, str(src), str(output)],
                                      capture_output=True, text=True, timeout=10)
            assert rejected.returncode == 2, rejected.stderr
            assert rejected.stdout == ""
            assert rejected.stderr.splitlines()[-1].endswith(": error: " + reason), rejected.stderr
            assert src.read_bytes() == bad
            assert dst.read_bytes() == sentinel
            assert not absent.exists()
# An already patched slot must not acquire a second blank trailer.
for residue in range(16):
    raw = bytes(range(32 + residue))
    original = m.pack(raw)
    for name in (b"skrillex/machines/a.ini", b"skrillex/machines/" + b"x" * 60 + b".ini"):
        patched = bytearray(original)
        patched[-132:-128] = len(name).to_bytes(4, "little")
        patched[-128:-128 + len(name)] = name
        try:
            m.pack(bytes(patched))
        except ValueError as exc:
            assert str(exc) == "input already contains a nonblank V1 trailer"
        else:
            raise AssertionError("accepted patched trailer")
    with tempfile.TemporaryDirectory() as tmp:
        src = Path(tmp) / "input.bin"
        dst = Path(tmp) / "output.bin"
        src.write_bytes(patched)
        dst.write_bytes(b"previous")
        rejected = subprocess.run([sys.executable, spec.origin, str(src), str(dst)],
                                  capture_output=True, timeout=10)
        assert rejected.returncode == 2
        assert dst.read_bytes() == b"previous" and src.read_bytes() == patched
    assert m.pack(raw) == original
print("Exoboot launcher packaging: PASS")
