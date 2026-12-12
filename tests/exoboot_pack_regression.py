#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later
import importlib.util
import io
import os
import stat
from types import SimpleNamespace
from contextlib import redirect_stderr, redirect_stdout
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

# Inject the replacement at the open boundary, but use real OS open/fstat/close.
# A real inode replacement must never become a packed output.
for kind in ('regular', 'symlink', 'fifo') if os.name == 'posix' else ('regular',):
    with tempfile.TemporaryDirectory() as tmp:
        root = Path(tmp)
        source, backup, other, target = (root / name for name in ('raw', 'backup', 'other', 'new'))
        source.write_bytes(raw)
        other.write_bytes(b'other valid raw stage')
        real_open = os.open
        def swap_on_open(path, flags, *args, **kwargs):
            assert path == source
            source.rename(backup)
            if kind == 'regular':
                source.write_bytes(other.read_bytes())
            elif kind == 'symlink':
                source.symlink_to(other.name)
            else:
                assert flags & os.O_NONBLOCK, 'FIFO open must not block'
                os.mkfifo(source)
            return real_open(path, flags, *args, **kwargs)
        error = io.StringIO()
        with patch.object(m.os, 'open', side_effect=swap_on_open), \
             patch.object(sys, 'argv', [spec.origin, str(source), str(target)]), redirect_stderr(error):
            try:
                m.main()
            except SystemExit as exc:
                assert exc.code == 2 and 'input changed' in error.getvalue(), error.getvalue()
            else:
                raise AssertionError('replacement input accepted')
        assert backup.read_bytes() == raw and other.read_bytes() == b'other valid raw stage'
        assert not target.exists()
        source.unlink()
        backup.rename(source)
        with patch.object(sys, 'argv', [spec.origin, str(source), str(target)]):
            m.main()
        assert target.read_bytes() == m.pack(raw) and source.read_bytes() == raw

# Reuse #902's final-block alignment matrix with exclusive output creation.
with tempfile.TemporaryDirectory() as tmp:
    src = Path(tmp) / "raw.bin"
    dst = Path(tmp) / "packed.bin"
    fresh = Path(tmp) / "unwritten.bin"
    limit = m.MAX_PAYLOAD - len(m.SLOT)
    for padding in range(16):
        payload = b'\xa5' * (limit - padding)
        src.write_bytes(payload)
        expected = payload + bytes(padding) + m.SLOT
        assert len(expected) == m.MAX_PAYLOAD
        assert m.pack(payload) == expected
        ok = subprocess.run([sys.executable, spec.origin, str(src), str(dst)],
                            capture_output=True, text=True, timeout=10)
        assert ok.returncode == 0, ok.stderr
        assert src.read_bytes() == payload and dst.read_bytes() == expected
        oversized = b'\xa5' * (limit + padding + 1)
        src.write_bytes(oversized)
        for output in (dst, fresh):
            rejected = subprocess.run([sys.executable, spec.origin, str(src), str(output)],
                                      capture_output=True, text=True, timeout=10)
            assert rejected.returncode == 2, rejected.stderr
            assert "launcher exceeds Exoboot payload limit" in rejected.stderr
            assert src.read_bytes() == oversized and dst.read_bytes() == expected
            assert not fresh.exists()
        dst.unlink()
# A competing creator wins immediately before the actual exclusive open.
for kind in ('regular', 'hardlink', 'symlink') if os.name == 'posix' else ('regular',):
    with tempfile.TemporaryDirectory() as tmp:
        root = Path(tmp)
        source, target, recovery, fresh = (root / name for name in ('raw', 'target', 'recovery', 'fresh'))
        source.write_bytes(raw)
        recovery.write_bytes(b'competing recovery artifact')
        real_open = Path.open
        attempts = []
        def competitor(path, mode, *args, **kwargs):
            if path == target:
                attempts.append(mode)
                assert not target.exists()
                if kind == 'regular':
                    with real_open(target, 'xb') as winner:
                        winner.write(recovery.read_bytes())
                elif kind == 'hardlink':
                    os.link(recovery, target)
                else:
                    target.symlink_to(recovery.name)
            return real_open(path, mode, *args, **kwargs)
        err = io.StringIO()
        with patch.object(Path, 'open', competitor), patch.object(sys, 'argv', [spec.origin, str(source), str(target)]), redirect_stderr(err):
            try:
                m.main()
            except SystemExit as exc:
                assert exc.code == 2 and 'output already exists' in err.getvalue()
            else:
                raise AssertionError('competing output overwritten')
        assert attempts == ['xb']
        assert source.read_bytes() == raw and recovery.read_bytes() == target.read_bytes() == b'competing recovery artifact'
        if kind == 'hardlink':
            assert target.samefile(recovery)
        if kind == 'symlink':
            assert target.is_symlink() and os.readlink(target) == recovery.name
        with patch.object(sys, 'argv', [spec.origin, str(source), str(fresh)]):
            m.main()
        assert fresh.read_bytes() == m.pack(raw)
        assert target.read_bytes() == b'competing recovery artifact'

# A dangling link introduced after resolution must not create its missing target.
if os.name == 'posix':
    for kind in ('dangling-link', 'directory'):
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            source, target, missing, fresh = (root / name for name in ('raw', 'target', 'missing', 'fresh'))
            source.write_bytes(raw)
            real_open = Path.open
            attempts = []
            def competitor(path, mode, *args, **kwargs):
                if path == target:
                    attempts.append(mode)
                    assert not os.path.lexists(target)
                    if kind == 'dangling-link':
                        target.symlink_to(missing.name)
                    else:
                        target.mkdir()
                        with real_open(target / 'marker', 'xb') as marker:
                            marker.write(b'competing directory content')
                return real_open(path, mode, *args, **kwargs)
            err = io.StringIO()
            with patch.object(Path, 'open', competitor), patch.object(sys, 'argv', [spec.origin, str(source), str(target)]), redirect_stderr(err):
                try:
                    m.main()
                except SystemExit as exc:
                    assert exc.code == 2 and 'output already exists' in err.getvalue(), err.getvalue()
                else:
                    raise AssertionError('competing output accepted')
            assert attempts == ['xb'] and not missing.exists() and source.read_bytes() == raw
            if kind == 'dangling-link':
                assert target.is_symlink() and os.readlink(target) == missing.name
            else:
                assert target.is_dir() and list(target.iterdir()) == [target / 'marker']
                assert (target / 'marker').read_bytes() == b'competing directory content'
            with patch.object(sys, 'argv', [spec.origin, str(source), str(fresh)]):
                m.main()
            assert fresh.read_bytes() == m.pack(raw) and not missing.exists()
            print(kind, 'PASS')

# An input descriptor must be closed even if inspection, wrapping or reading fails.
for phase in ('fstat', 'fdopen', 'read'):
    with tempfile.TemporaryDirectory() as tmp:
        root = Path(tmp)
        source, target, fresh = (root / name for name in ('raw', 'existing', 'fresh'))
        source.write_bytes(raw)
        target.write_bytes(b'recovery artifact')
        for output in (target, fresh):
            real_open, real_close = os.open, os.close
            opened, closed = [], []
            def capture_open(path, flags, *args, **kwargs):
                fd = real_open(path, flags, *args, **kwargs)
                opened.append(fd)
                return fd
            def capture_close(fd):
                closed.append(fd)
                return real_close(fd)
            failure = OSError('injected input ' + phase + ' failure')
            reader = MagicMock()
            reader.__enter__.return_value.read.side_effect = failure
            stderr = io.StringIO()
            with patch.object(m.os, 'open', side_effect=capture_open), \
                 patch.object(m.os, 'close', side_effect=capture_close), \
                 patch.object(m.os, 'fstat', side_effect=failure if phase == 'fstat' else None,
                              wraps=os.fstat), \
                 patch.object(m.os, 'fdopen', side_effect=failure if phase == 'fdopen' else None,
                              return_value=reader) as wrap, \
                 patch.object(sys, 'argv', [spec.origin, str(source), str(output)]), redirect_stderr(stderr):
                try:
                    m.main()
                except SystemExit as exc:
                    assert exc.code == 2 and str(failure) in stderr.getvalue(), stderr.getvalue()
                else:
                    raise AssertionError('input failure accepted')
            try:
                assert len(opened) == 1 and closed == opened
                try:
                    os.fstat(opened[0])
                except OSError:
                    pass
                else:
                    raise AssertionError('descriptor remains open')
            finally:
                # Clean up even when a deliberately broken implementation leaks.
                for fd in opened:
                    if fd not in closed:
                        real_close(fd)
            if phase == 'fstat':
                wrap.assert_not_called()
            else:
                wrap.assert_called_once_with(opened[0], 'rb', closefd=False)
            if phase == 'read':
                reader.__enter__.return_value.read.assert_called_once_with(m.MAX_PAYLOAD - len(m.SLOT) + 1)
                reader.__exit__.assert_called_once()
            assert source.read_bytes() == raw and target.read_bytes() == b'recovery artifact'
            assert not fresh.exists()
        with patch.object(sys, 'argv', [spec.origin, str(source), str(fresh)]):
            m.main()
        assert fresh.read_bytes() == m.pack(raw) and target.read_bytes() == b'recovery artifact'
        print(phase, 'PASS')


# Reconcile the populated-trailer and preallocation contracts from #568/#570
# with exclusive output creation. Input validation precedes any output open.
with tempfile.TemporaryDirectory() as tmp:
    root = Path(tmp)
    source, existing, fresh = (root / name for name in ('raw', 'existing', 'fresh'))
    existing.write_bytes(b'recovery artifact')
    for alignment in range(16):
        for length in (0, 1, 128, 129, 0xffffffff):
            dirty = bytes(16 + alignment) + m.MAGIC + length.to_bytes(4, 'little') + bytes(127) + b'x'
            try:
                m.pack(dirty)
            except ValueError as exc:
                assert 'already contains' in str(exc), str(exc)
            else:
                raise AssertionError('existing V1 trailer accepted')
            source.write_bytes(dirty)
            for output in (existing, fresh):
                err = io.StringIO()
                with patch.object(sys, 'argv', [spec.origin, str(source), str(output)]), redirect_stderr(err):
                    try:
                        m.main()
                    except SystemExit as exc:
                        assert exc.code == 2 and 'already contains' in err.getvalue(), err.getvalue()
                    else:
                        raise AssertionError('existing trailer accepted by CLI')
                assert source.read_bytes() == dirty
                assert existing.read_bytes() == b'recovery artifact' and not fresh.exists()
    internal = bytes(16) + m.MAGIC + bytes(160)
    source.write_bytes(internal)
    with patch.object(sys, 'argv', [spec.origin, str(source), str(fresh)]):
        m.main()
    assert fresh.read_bytes() == m.pack(internal)
    assert m.pack(internal).startswith(internal) and existing.read_bytes() == b'recovery artifact'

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
for delta in range(16):
    payload = b'R' * (m.MAX_PAYLOAD - len(m.SLOT) - delta)
    assert m.pack(payload) == payload + bytes(delta) + m.SLOT
try:
    m.pack(oversized + m.SLOT)
except ValueError as exc:
    assert 'already contains' in str(exc)
else:
    raise AssertionError('oversized input with existing trailer accepted')

# Only FileExistsError from exclusive output creation denotes a collision.
with tempfile.TemporaryDirectory() as d:
    root = Path(d)
    source, fresh = root / "raw", root / "fresh"
    source.write_bytes(raw)
    for stage in ("input-open", "output-write", "output-close"):
        failure = FileExistsError("injected " + stage + " error")
        if stage == "input-open":
            inject = patch.object(m.os, "open", side_effect=failure)
        else:
            stream = MagicMock()
            stream.__enter__.return_value = stream
            stream.write.return_value = len(m.pack(raw))
            if stage == "output-write":
                stream.write.side_effect = failure
            else:
                stream.__exit__.side_effect = failure
            inject = patch.object(Path, "open", return_value=stream)
        err = io.StringIO()
        with inject, patch.object(sys, "argv", [spec.origin, str(source), str(fresh)]), redirect_stderr(err):
            try:
                m.main()
            except SystemExit as exc:
                assert exc.code == 2 and str(failure) in err.getvalue(), err.getvalue()
                assert "output already exists" not in err.getvalue()
            else:
                raise AssertionError(stage + " was accepted")
        assert source.read_bytes() == raw and not fresh.exists()
    fresh.write_bytes(b"existing output")
    err = io.StringIO()
    with patch.object(sys, "argv", [spec.origin, str(source), str(fresh)]), redirect_stderr(err):
        try:
            m.main()
        except SystemExit as exc:
            assert exc.code == 2 and "output already exists" in err.getvalue(), err.getvalue()
        else:
            raise AssertionError("existing output was accepted")
    assert source.read_bytes() == raw and fresh.read_bytes() == b"existing output"

# A failed write/close may leave an unqualified artifact. Never report success
# or silently replace it on retry; require a different fresh destination.
for phase in ('write', 'close'):
    with tempfile.TemporaryDirectory() as tmp:
        root = Path(tmp)
        source, target, fresh = (root / name for name in ('raw', 'failed', 'fresh'))
        source.write_bytes(raw)
        expected = m.pack(raw)
        opened = []
        real_open = Path.open
        failure = OSError('injected output ' + phase + ' failure')

        class FaultyOutput:
            def __init__(self, stream):
                self.stream = stream
            def __enter__(self):
                return self
            def write(self, data):
                assert data == expected
                if phase == 'write':
                    self.stream.write(data[:7])
                    raise failure
                return self.stream.write(data)
            def __exit__(self, *exc):
                self.stream.close()
                if phase == 'close':
                    raise failure

        def inject(path, mode, *args, **kwargs):
            stream = real_open(path, mode, *args, **kwargs)
            if path == target and mode == 'xb':
                opened.append(stream)
                return FaultyOutput(stream)
            return stream

        def invoke(output, diagnostic=None):
            err, out = io.StringIO(), io.StringIO()
            with patch.object(sys, 'argv', [spec.origin, str(source), str(output)]), \
                 redirect_stderr(err), redirect_stdout(out):
                try:
                    m.main()
                except SystemExit as exc:
                    assert diagnostic is not None and exc.code == 2
                    assert diagnostic in err.getvalue(), err.getvalue()
                    assert not out.getvalue()
                else:
                    assert diagnostic is None, 'output failure reported as success'

        with patch.object(Path, 'open', inject):
            invoke(target, str(failure))
        assert len(opened) == 1 and opened[0].closed
        residue = expected[:7] if phase == 'write' else expected
        assert target.read_bytes() == residue and source.read_bytes() == raw
        invoke(target, 'output already exists')
        assert target.read_bytes() == residue and source.read_bytes() == raw
        invoke(fresh)
        assert fresh.read_bytes() == expected and target.read_bytes() == residue
        print(phase, 'real-file fault and recovery: PASS')

print("Exoboot launcher packaging: PASS")
