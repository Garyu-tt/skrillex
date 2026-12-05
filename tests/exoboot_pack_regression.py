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
        with patch.object(m, "open", create=True) as open_file, patch.object(os, "fstat", return_value=src.stat()):
            stream = open_file.return_value.__enter__.return_value
            stream.read.return_value = bytes(limit + 1)
            try:
                m.read_raw(src)
            except ValueError as exc:
                assert str(exc) == "launcher exceeds Exoboot payload limit"
            else:
                raise AssertionError("oversized raw launcher accepted")
            open_file.assert_called_once_with(src, "rb", opener=m.open_raw)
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
# A path can change after the preliminary stat. Validate the actual opened
# descriptor before reading, and do not block on a substituted POSIX FIFO.
with tempfile.TemporaryDirectory() as tmp:
    root = Path(tmp)
    src, other, fifo = (root / name for name in ("raw", "other", "fifo"))
    src.write_bytes(raw)
    other.write_bytes(b"other")
    assert m.read_raw(src) == raw
    hard = root / "hard"
    os.link(src, hard)
    assert m.read_raw(hard) == raw
    if hasattr(os, "symlink") and os.name != "nt":
        link = root / "link"
        link.symlink_to(src.name)
        assert m.read_raw(link) == raw
    real_open = os.open
    # Patch both the previous Path.open and the descriptor opener so the
    # regression exercises replacement even against the old implementation.
    with patch.object(os, "open", side_effect=lambda path, flags: real_open(other, flags)), \
            patch.object(Path, "open", side_effect=lambda *args, **kwargs: open(other, "rb")):
        try:
            m.read_raw(src)
        except OSError as error:
            assert str(error) == "input file changed before opening"
        else:
            raise AssertionError("substituted input accepted")
    if hasattr(os, "mkfifo") and hasattr(os, "O_NONBLOCK"):
        os.mkfifo(fifo)
        with patch.object(os, "open", side_effect=lambda path, flags: real_open(fifo, flags)) as patched:
            try:
                m.read_raw(src)
            except OSError as error:
                assert str(error) == "expected a regular input file"
            else:
                raise AssertionError("substituted FIFO accepted")
            assert patched.call_args.args[1] & os.O_NONBLOCK
        assert fifo.is_fifo()
    assert src.read_bytes() == raw and other.read_bytes() == b"other"
# A substituted output must not be truncated before checking its descriptor.
if os.name != "nt" and hasattr(os, "mkfifo"):
    with tempfile.TemporaryDirectory() as tmp:
        root = Path(tmp)
        dst, other, saved = (root / name for name in ("output", "other", "saved"))
        for kind in ("regular", "fifo", "absent"):
            if kind != "absent":
                dst.write_bytes(raw)
            other.write_bytes(b"other contents")
            real_open = os.open
            def swap(path, flags, mode=0o777):
                assert flags & os.O_NONBLOCK and not flags & os.O_TRUNC
                if kind != "absent":
                    dst.rename(saved)
                if kind == "fifo":
                    os.mkfifo(dst)
                else:
                    os.link(other, dst)
                return real_open(path, flags, mode)
            with patch.object(os, "open", side_effect=swap):
                try:
                    m.write_packed(dst, p)
                except OSError:
                    pass
                else:
                    raise AssertionError("substituted output accepted")
            assert other.read_bytes() == b"other contents"
            if kind != "absent":
                assert saved.read_bytes() == raw
                saved.unlink()
            dst.unlink()
        m.write_packed(dst, p)
        assert dst.read_bytes() == p
        alias = root / "alias"
        alias.symlink_to(dst.name)
        m.write_packed(alias, b"next")
        assert alias.is_symlink() and dst.read_bytes() == b"next"
        hard = root / "hard"
        os.link(dst, hard)
        m.write_packed(hard, p)
        assert dst.read_bytes() == p and hard.read_bytes() == p
        dangling = root / "dangling"
        dangling.symlink_to("missing")
        try:
            m.write_packed(dangling, p)
        except OSError as exc:
            assert "dangling output symlink" in str(exc)
        else:
            raise AssertionError("dangling output accepted")
        assert dangling.is_symlink() and not (root / "missing").exists()
print("Exoboot launcher packaging: PASS")
