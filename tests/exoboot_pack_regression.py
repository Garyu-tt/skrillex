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
# Filesystem failures must be controlled CLI errors, not Python tracebacks.
with tempfile.TemporaryDirectory() as tmp:
    root = Path(tmp)
    src = root / "raw.bin"
    dst = root / "packed.bin"
    directory = root / "directory"
    directory.mkdir()
    src.write_bytes(raw)
    dst.write_bytes(b"existing output")
    for source, output, diagnostic in (
        (root / "missing.bin", dst, "cannot read raw launcher"),
        (directory, dst, "cannot read raw launcher"),
        (src, directory, "cannot write packed launcher"),
        (src, root / "missing-parent" / "packed.bin", "cannot write packed launcher"),
    ):
        result = subprocess.run([sys.executable, spec.origin, str(source), str(output)],
                                capture_output=True, text=True, timeout=10)
        assert result.returncode == 2, result.stderr
        assert result.stdout == "" and diagnostic in result.stderr, result.stderr
        assert "Traceback (most recent call last)" not in result.stderr
        assert src.read_bytes() == raw and dst.read_bytes() == b"existing output"
        assert list(directory.iterdir()) == []
        assert not (root / "missing-parent").exists()
        assert not (root / "missing.bin").exists()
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
# Terminal slot may already be populated or malformed; never add a second slot.
with tempfile.TemporaryDirectory() as tmp:
    src=Path(tmp)/'raw.bin'; dst=Path(tmp)/'packed.bin'
    for length in (1, 10, 127, 128, 129, 0xffffffff):
        trailer=m.MAGIC+length.to_bytes(4,'little')+b'x'+bytes(127)
        for prefix in (bytes(16), bytes(32)):
            bad=prefix+trailer
            try:
                m.pack(bad)
            except ValueError as exc:
                assert 'already contains' in str(exc)
            else:
                raise AssertionError('existing V1 trailer accepted')
            src.write_bytes(bad);dst.write_bytes(b'old output')
            proc=subprocess.run([sys.executable,spec.origin,str(src),str(dst)],capture_output=True,text=True,timeout=5)
            assert proc.returncode==2 and 'already contains' in proc.stderr
            assert src.read_bytes()==bad and dst.read_bytes()==b'old output'
    # Magic elsewhere is not an existing terminal slot.
    internal=bytes(16)+m.MAGIC+bytes(160)
    assert m.pack(internal).startswith(internal)
# Zero length with nonzero path bytes is not a blank slot; all alignments
# must reject it without appending or changing either file.
with tempfile.TemporaryDirectory() as tmp:
    src = Path(tmp) / 'raw.bin'
    dst = Path(tmp) / 'packed.bin'
    for alignment in range(16):
        dirty = bytes(16 + alignment) + m.MAGIC + bytes(4) + bytes(127) + b'x'
        try:
            m.pack(dirty)
        except ValueError as exc:
            assert 'already contains' in str(exc)
        else:
            raise AssertionError('zero-length dirty V1 slot accepted')
        src.write_bytes(dirty)
        dst.write_bytes(b'prior output')
        refused = subprocess.run([sys.executable, spec.origin, str(src), str(dst)],
                                  capture_output=True, text=True, timeout=5)
        assert refused.returncode == 2 and 'already contains' in refused.stderr
        assert src.read_bytes() == dirty and dst.read_bytes() == b'prior output'
    # Every size in the final alignment block fits exactly; the next
    # sixteen sizes must fail rather than exceed the loader's hard limit.
    limit = m.MAX_PAYLOAD - len(m.SLOT)
    for delta in range(16):
        raw = b'R' * (limit - delta)
        packed = m.pack(raw)
        assert len(packed) == m.MAX_PAYLOAD
        assert packed == raw + bytes(delta) + m.SLOT
        too_large = b'R' * (limit + 1 + delta)
        try:
            m.pack(too_large)
        except ValueError as exc:
            assert 'payload limit' in str(exc)
        else:
            raise AssertionError('oversized aligned launcher accepted')

# A direct caller may already hold an oversized bytes object. The packer
# must reject it without allocating another payload-sized temporary.
import tracemalloc
oversized = b'R' * (m.MAX_PAYLOAD * 16 + 1)
tracemalloc.start()
try:
    try:
        m.pack(oversized)
    except ValueError as exc:
        assert str(exc) == 'launcher exceeds Exoboot payload limit'
    else:
        raise AssertionError('oversized direct input accepted')
    _, peak = tracemalloc.get_traced_memory()
finally:
    tracemalloc.stop()
assert peak < m.MAX_PAYLOAD, peak
# Preserve the terminal-trailer diagnostic even for oversized inputs.
try:
    m.pack(oversized + m.SLOT)
except ValueError as exc:
    assert 'already contains' in str(exc)
else:
    raise AssertionError('oversized input with existing trailer accepted')
print("Exoboot launcher packaging: PASS")
