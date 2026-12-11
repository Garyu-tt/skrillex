#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later
import importlib.util
import io
from contextlib import redirect_stderr, redirect_stdout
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
# A short write is an error, not a successfully packaged launcher.
# This does not promise atomic replacement or preservation of partial output.
with tempfile.TemporaryDirectory() as tmp:
    src, dst = Path(tmp)/'raw.bin', Path(tmp)/'packed.bin'
    raw = b'R'*19
    src.write_bytes(raw)
    expected = m.pack(raw)
    for count in (0, len(expected)-1, len(expected)):
        stderr, stdout = io.StringIO(), io.StringIO()
        dst.write_bytes(b'old')
        with patch.object(sys,'argv',[spec.origin,str(src),str(dst)]), patch.object(Path,'write_bytes',autospec=True,return_value=count) as write, redirect_stderr(stderr), redirect_stdout(stdout):
            try:
                m.main()
            except SystemExit as exc:
                assert count != len(expected) and exc.code == 2
                assert 'short write' in stderr.getvalue()
            else:
                assert count == len(expected), 'short write reported success'
            write.assert_called_once_with(dst,expected)
        assert stdout.getvalue()=='' and src.read_bytes()==raw
    with patch.object(sys,'argv',[spec.origin,str(src),str(dst)]):
        m.main()
    assert dst.read_bytes()==expected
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
    # Path.resolve can raise RuntimeError on some supported Python versions.
    stderr, stdout = io.StringIO(), io.StringIO()
    with patch.object(sys, "argv", [spec.origin, str(src), str(dst)]), patch.object(Path, "resolve", autospec=True, side_effect=RuntimeError("symlink loop")), redirect_stderr(stderr), redirect_stdout(stdout):
        try:
            m.main()
        except SystemExit as exc:
            assert exc.code == 2
        else:
            raise AssertionError("path inspection error accepted")
    assert "cannot inspect launcher paths: symlink loop" in stderr.getvalue()
    assert stdout.getvalue() == "" and src.read_bytes() == raw and dst.read_bytes() == b"existing output"
# Named pipes are not launcher files: opening them without a peer can hang.
if hasattr(os, "mkfifo"):
    with tempfile.TemporaryDirectory() as tmp:
        root = Path(tmp)
        src, dst = root / "raw.bin", root / "packed.bin"
        fifo, alias = root / "pipe", root / "pipe-link"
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
        assert ok.returncode == 0 and dst.read_bytes() == m.pack(raw), ok.stderr
# A dangling output link is not an absent output pathname.
if hasattr(os, "symlink") and os.name != "nt":
    with tempfile.TemporaryDirectory() as tmp:
        root = Path(tmp)
        src, target = root / "raw.bin", root / "destination.bin"
        alias = root / "output-link"
        src.write_bytes(raw)
        alias.symlink_to(target.name)
        def run(output):
            return subprocess.run([sys.executable, spec.origin, str(src), str(output)],
                                  capture_output=True, text=True, timeout=10)
        refused = run(alias)
        assert refused.returncode == 2 and refused.stdout == "", refused.stderr
        assert "cannot write packed launcher: dangling output symlink" in refused.stderr
        assert alias.is_symlink() and os.readlink(alias) == target.name and not target.exists()
        assert src.read_bytes() == raw
        created = run(target)
        assert created.returncode == 0 and target.read_bytes() == m.pack(raw), created.stderr
        target.write_bytes(b"old output")
        replaced = run(alias)
        assert replaced.returncode == 0 and target.read_bytes() == m.pack(raw), replaced.stderr
        assert alias.is_symlink() and os.readlink(alias) == target.name and src.read_bytes() == raw
# Integrate the terminal-slot and direct-allocation contracts from #568/#570.
# Run main in-process for the full alignment matrix, but use real files.
import tracemalloc
oversized = b'R' * (m.MAX_PAYLOAD * 16 + 1)
tracemalloc.start()
try:
    try:
        m.pack(oversized)
    except ValueError as exc:
        assert str(exc) == 'launcher exceeds Exoboot payload limit'
    else:
        raise AssertionError('oversize accepted')
    _, peak = tracemalloc.get_traced_memory()
finally:
    tracemalloc.stop()
assert peak < m.MAX_PAYLOAD, peak
try:
    m.pack(oversized + m.SLOT)
except ValueError as exc:
    assert 'already contains' in str(exc)
else:
    raise AssertionError('existing terminal accepted')

def terminal_case(source, output):
    stdout, stderr = io.StringIO(), io.StringIO()
    with patch.object(sys, 'argv', [spec.origin, str(source), str(output)]), redirect_stderr(stderr), redirect_stdout(stdout):
        try:
            m.main()
        except SystemExit as exc:
            status = exc.code
        else:
            status = 0
    return status, stdout.getvalue(), stderr.getvalue()

with tempfile.TemporaryDirectory() as tmp:
    root = Path(tmp)
    src, dst = root / 'raw.bin', root / 'packed.bin'
    for residue in range(16):
        for field in (0, 1, 128, 129, 0xffffffff):
            bad = b'R' * (32 + residue) + m.MAGIC + field.to_bytes(4, 'little') + b'x' + bytes(127)
            try:
                m.pack(bad)
            except ValueError as exc:
                assert 'already contains' in str(exc)
            else:
                raise AssertionError('second terminal slot accepted')
            src.write_bytes(bad)
            dst.write_bytes(b'prior output')
            status, stdout, stderr = terminal_case(src, dst)
            assert status == 2 and 'already contains' in stderr and not stdout
            assert src.read_bytes() == bad and dst.read_bytes() == b'prior output'
        # An interior magic sequence is not a terminal slot.
        valid = b'R' * (32 + residue) + m.MAGIC + bytes(160)
        packed = valid + bytes(-len(valid) % 16) + m.SLOT
        assert m.pack(valid) == packed
        src.write_bytes(valid)
        status, stdout, stderr = terminal_case(src, dst)
        assert status == 0 and dst.read_bytes() == packed and src.read_bytes() == valid
    limit = m.MAX_PAYLOAD - len(m.SLOT)
    for delta in range(16):
        valid = b'R' * (limit - delta)
        assert m.pack(valid) == valid + bytes(delta) + m.SLOT
        try:
            m.pack(b'R' * (limit + 1 + delta))
        except ValueError as exc:
            assert 'payload limit' in str(exc)
        else:
            raise AssertionError('oversize accepted')
print("Exoboot launcher packaging: PASS")
