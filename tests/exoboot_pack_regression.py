#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later
import importlib.util
import io
import os
import stat
from types import SimpleNamespace
from contextlib import redirect_stderr
from unittest.mock import MagicMock, Mock, patch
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
# Reuse #573's short-write contract without giving up exclusive creation.
with tempfile.TemporaryDirectory() as tmp:
    source, target = Path(tmp) / "raw.bin", Path(tmp) / "new.bin"
    source.write_bytes(raw)
    expected = m.pack(raw)
    real_open = Path.open
    for count in (0, len(expected)-1, len(expected)):
        writer = Mock()
        writer.write.return_value = count
        context = MagicMock()
        context.__enter__.return_value = writer
        def injected_open(path, mode, *args, **kwargs):
            if path == target:
                assert mode == "xb"
                return context
            return real_open(path, mode, *args, **kwargs)
        stderr = io.StringIO()
        with patch.object(Path, "open", injected_open), patch.object(sys, "argv", [spec.origin, str(source), str(target)]), redirect_stderr(stderr):
            try:
                m.main()
            except SystemExit as exc:
                assert count != len(expected) and exc.code == 2
                assert "short write" in stderr.getvalue()
            else:
                assert count == len(expected), "short write reported success"
        writer.write.assert_called_once_with(expected)
        context.__exit__.assert_called_once()
        assert source.read_bytes() == raw
    with patch.object(sys, "argv", [spec.origin, str(source), str(target)]):
        m.main()
    assert target.read_bytes() == expected
# Port the regular-input refusal from #227 to the exclusive-output contract.
# A FIFO without a writer must fail promptly; no output may be created or replaced.
with tempfile.TemporaryDirectory() as tmp:
    root = Path(tmp)
    source, target, fresh = root / "raw.bin", root / "existing.bin", root / "fresh.bin"
    source.write_bytes(raw)
    target.write_bytes(b"recovery fixture")
    invalid = [root / "directory"]
    invalid[0].mkdir()
    if hasattr(os, "mkfifo"):
        fifo, alias = root / "fifo", root / "fifo-link"
        os.mkfifo(fifo)
        alias.symlink_to(fifo.name)
        invalid += [fifo, alias]
    for path in invalid:
        for output in (target, fresh):
            bad = subprocess.run([sys.executable, spec.origin, str(path), str(output)],
                                 capture_output=True, text=True, timeout=2)
            assert bad.returncode == 2 and "expected a regular input file" in bad.stderr, bad.stderr
            assert not bad.stdout and not fresh.exists()
            assert target.read_bytes() == b"recovery fixture" and source.read_bytes() == raw
    if hasattr(os, "mkfifo"):
        assert fifo.is_fifo() and alias.is_symlink() and alias.is_fifo()
    ok = subprocess.run([sys.executable, spec.origin, str(source), str(fresh)],
                        capture_output=True, text=True, timeout=2)
    assert ok.returncode == 0 and fresh.read_bytes() == m.pack(raw)
# Path resolution can raise OSError, or RuntimeError for loops on older Python.
with tempfile.TemporaryDirectory() as tmp:
    root = Path(tmp)
    source, target, fresh = root / "raw.bin", root / "existing.bin", root / "fresh.bin"
    source.write_bytes(raw)
    target.write_bytes(b"recovery fixture")
    real_resolve = Path.resolve
    for failing_side in (source, target, fresh):
        output = fresh if failing_side == fresh else target
        for error in (OSError("resolution denied"), RuntimeError("Symlink loop")):
            def injected_resolve(path, *args, **kwargs):
                if path == failing_side:
                    raise error
                return real_resolve(path, *args, **kwargs)
            stderr = io.StringIO()
            with patch.object(Path, "resolve", injected_resolve), patch.object(sys, "argv", [spec.origin, str(source), str(output)]), redirect_stderr(stderr):
                try:
                    m.main()
                except SystemExit as exc:
                    assert exc.code == 2 and "cannot inspect launcher paths:" in stderr.getvalue()
                else:
                    raise AssertionError("path resolution failure reported success")
            assert source.read_bytes() == raw and target.read_bytes() == b"recovery fixture" and not fresh.exists()
    if hasattr(os, "symlink") and os.name != "nt":
        missing, dangling, first, second = (root / name for name in ("missing", "dangling", "first", "second"))
        dangling.symlink_to(missing.name)
        first.symlink_to(second.name)
        second.symlink_to(first.name)
        for input_path, output in ((dangling, target), (first, target), (source, first), (source, dangling)):
            refused = subprocess.run([sys.executable, spec.origin, str(input_path), str(output)],
                                     capture_output=True, text=True, timeout=10)
            assert refused.returncode == 2 and not refused.stdout and "Traceback" not in refused.stderr, refused.stderr
            assert source.read_bytes() == raw and target.read_bytes() == b"recovery fixture" and not missing.exists()
            assert all(link.is_symlink() and os.readlink(link) == dest.name
                       for link, dest in ((dangling, missing), (first, second), (second, first)))
    ok = subprocess.run([sys.executable, spec.origin, str(source), str(fresh)], capture_output=True, text=True, timeout=10)
    assert ok.returncode == 0 and fresh.read_bytes() == m.pack(raw)
# The OS descriptor is the authority for what will be read.
with tempfile.TemporaryDirectory() as tmp:
    source, target = Path(tmp) / "raw.bin", Path(tmp) / "unused.bin"
    source.write_bytes(raw)
    initial = source.stat()
    for mode, inode in ((stat.S_IFIFO, initial.st_ino), (stat.S_IFREG, initial.st_ino + 1)):
        error = io.StringIO()
        fake = SimpleNamespace(st_mode=mode, st_dev=initial.st_dev, st_ino=inode)
        real_close = os.close
        with patch.object(m.os, "fstat", return_value=fake), \
             patch.object(m.os, "fdopen", side_effect=AssertionError("different input was read")), \
             patch.object(m.os, "close", wraps=real_close) as close, \
             patch.object(sys, "argv", [spec.origin, str(source), str(target)]), redirect_stderr(error):
            try:
                m.main()
            except SystemExit as exc:
                assert exc.code == 2 and "input changed" in error.getvalue()
            else:
                raise AssertionError("descriptor mismatch accepted")
            close.assert_called_once()
        assert source.read_bytes() == raw and not target.exists()
# Input descriptor failures must never reach output creation, even with an
# existing recovery artifact. Release only the descriptor that was acquired.
with tempfile.TemporaryDirectory() as tmp:
    root = Path(tmp)
    source, existing, fresh = root / "raw.bin", root / "existing.bin", root / "fresh.bin"
    source.write_bytes(raw)
    existing.write_bytes(b"recovery fixture")
    real_open, real_fstat, real_close = os.open, os.fstat, os.close
    for stage in ("open", "fstat", "fdopen", "read"):
        for target in (existing, fresh):
            acquired = []
            def tracked_open(path, flags, *args, **kwargs):
                if stage == "open":
                    raise OSError("injected input failure")
                fd = real_open(path, flags, *args, **kwargs)
                acquired.append(fd)
                return fd
            def tracked_fstat(fd):
                if stage == "fstat":
                    raise OSError("injected input failure")
                return real_fstat(fd)
            class FailedReader:
                def __enter__(self):
                    return self
                def __exit__(self, *args):
                    return False
                def read(self, size):
                    assert size == m.MAX_PAYLOAD - len(m.SLOT) + 1
                    raise OSError("injected input failure")
            def failed_fdopen(fd, mode, *, closefd):
                assert fd == acquired[0] and mode == "rb" and closefd is False
                if stage == "fdopen":
                    raise OSError("injected input failure")
                assert stage == "read"
                return FailedReader()
            stderr = io.StringIO()
            with patch.object(m.os, "open", tracked_open), patch.object(m.os, "fstat", tracked_fstat), \
                 patch.object(m.os, "fdopen", failed_fdopen), patch.object(m.os, "close", wraps=real_close) as closed, \
                 patch.object(sys, "argv", [spec.origin, str(source), str(target)]), redirect_stderr(stderr):
                try:
                    m.main()
                except SystemExit as exc:
                    assert exc.code == 2 and "injected input failure" in stderr.getvalue()
                else:
                    raise AssertionError("input failure reported success")
                if stage == "open":
                    assert not acquired
                    closed.assert_not_called()
                else:
                    assert len(acquired) == 1
                    closed.assert_called_once_with(acquired[0])
            for fd in acquired:
                try:
                    real_fstat(fd)
                except OSError as exc:
                    import errno
                    assert exc.errno == errno.EBADF
                else:
                    raise AssertionError("input descriptor leaked")
            assert source.read_bytes() == raw and existing.read_bytes() == b"recovery fixture" and not fresh.exists()
    with patch.object(sys, "argv", [spec.origin, str(source), str(fresh)]):
        m.main()
    assert fresh.read_bytes() == m.pack(raw)
print("Exoboot launcher packaging: PASS")
