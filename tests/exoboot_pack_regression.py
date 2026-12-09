#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
import importlib.util
import io
import os
import subprocess
import sys
import tempfile
from contextlib import redirect_stderr, redirect_stdout
from pathlib import Path
from unittest.mock import patch, MagicMock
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
# Broken input links and cycles on either side must remain untouched.
if hasattr(os, "symlink") and os.name != "nt":
    with tempfile.TemporaryDirectory() as tmp:
        root = Path(tmp)
        src, dst = root / "raw.bin", root / "packed.bin"
        missing = root / "missing.bin"
        dangling, first, second = (root / name for name in ("dangling", "first", "second"))
        src.write_bytes(raw)
        dst.write_bytes(b"existing output")
        dangling.symlink_to(missing.name)
        first.symlink_to(second.name)
        second.symlink_to(first.name)
        for source, output, diagnostics in (
            (dangling, dst, ("cannot read raw launcher:",)),
            (first, dst, ("cannot inspect launcher paths:", "cannot read raw launcher:")),
            (src, first, ("cannot inspect launcher paths:", "cannot write packed launcher:")),
        ):
            refused = subprocess.run([sys.executable, spec.origin, str(source), str(output)],
                                     capture_output=True, text=True, timeout=10)
            assert refused.returncode == 2, refused.stderr
            assert refused.stdout == "" and any(d in refused.stderr for d in diagnostics), refused.stderr
            assert "Traceback" not in refused.stderr
            assert src.read_bytes() == raw and dst.read_bytes() == b"existing output"
            assert not missing.exists()
            assert all(link.is_symlink() and os.readlink(link) == target.name
                       for link, target in ((dangling, missing), (first, second), (second, first)))
# Resolve() alone cannot detect two distinct hardlink names behind symlinks.
if hasattr(os, "symlink") and os.name != "nt":
    with tempfile.TemporaryDirectory() as tmp:
        root = Path(tmp)
        src, alias = root / "raw.bin", root / "hardlink.bin"
        input_link, output_link = root / "input-link", root / "output-link"
        dst = root / "packed.bin"
        src.write_bytes(raw)
        os.link(src, alias)
        input_link.symlink_to(src.name)
        output_link.symlink_to(alias.name)
        for source, output in ((src, output_link), (input_link, alias), (input_link, output_link)):
            assert source.resolve() != output.resolve() and source.samefile(output)
            refused = subprocess.run([sys.executable, spec.origin, str(source), str(output)],
                                     capture_output=True, text=True, timeout=10)
            assert refused.returncode == 2, refused.stderr
            assert refused.stdout == "" and refused.stderr.splitlines()[-1].endswith(": error: input and output must differ")
            assert src.read_bytes() == alias.read_bytes() == raw
            assert src.samefile(alias)
            assert input_link.is_symlink() and os.readlink(input_link) == src.name
            assert output_link.is_symlink() and os.readlink(output_link) == alias.name
        ok = subprocess.run([sys.executable, spec.origin, str(input_link), str(dst)],
                            capture_output=True, text=True, timeout=10)
        assert ok.returncode == 0 and dst.read_bytes() == p, ok.stderr
        assert src.read_bytes() == alias.read_bytes() == raw
# Different input/output inodes remain valid even through chains of links.
if hasattr(os, "symlink") and os.name != "nt":
    with tempfile.TemporaryDirectory() as tmp:
        root = Path(tmp)
        src, source_alias = root / "raw.bin", root / "source-hardlink"
        dst, dest_alias = root / "packed.bin", root / "dest-hardlink"
        input_link, output_link = root / "input-link", root / "output-link"
        outer_link = root / "outer-link"
        src.write_bytes(raw)
        os.link(src, source_alias)
        dst.write_bytes(b"old output")
        os.link(dst, dest_alias)
        input_link.symlink_to(source_alias.name)
        output_link.symlink_to(dest_alias.name)
        outer_link.symlink_to(output_link.name)
        assert not input_link.samefile(outer_link)
        ok = subprocess.run([sys.executable, spec.origin, str(input_link), str(outer_link)],
                            capture_output=True, text=True, timeout=10)
        assert ok.returncode == 0, ok.stderr
        assert dst.read_bytes() == dest_alias.read_bytes() == p
        assert src.read_bytes() == source_alias.read_bytes() == raw
        assert src.samefile(source_alias) and dst.samefile(dest_alias)
        assert all(link.is_symlink() and os.readlink(link) == target.name
                   for link, target in ((input_link, source_alias), (output_link, dest_alias),
                                        (outer_link, output_link)))
        # Invalid input must not modify distinct output aliases after validation fails.
        for invalid, diagnostic in (
            (b"", "expected an already linked raw BPMP first stage"),
            (b"MZ", "expected an already linked raw BPMP first stage"),
            (p, "input already contains a V1 trailer"),
            (bytes(m.MAX_PAYLOAD - len(m.SLOT) + 1), "launcher exceeds Exoboot payload limit"),
        ):
            src.write_bytes(invalid)
            dst.write_bytes(b"preserve linked output")
            refused = subprocess.run([sys.executable, spec.origin, str(input_link), str(outer_link)],
                                     capture_output=True, text=True, timeout=10)
            assert refused.returncode == 2, refused.stderr
            assert refused.stdout == "" and refused.stderr.splitlines()[-1].endswith(": error: " + diagnostic)
            assert src.read_bytes() == source_alias.read_bytes() == invalid
            assert dst.read_bytes() == dest_alias.read_bytes() == b"preserve linked output"
            assert src.samefile(source_alias) and dst.samefile(dest_alias)
            assert not input_link.samefile(outer_link)
            assert all(link.is_symlink() and os.readlink(link) == target.name
                       for link, target in ((input_link, source_alias), (output_link, dest_alias),
                                            (outer_link, output_link)))
        # A failure opening or reading a regular input must never attempt output writes.
        src.write_bytes(raw)
        dst.write_bytes(b"preserve linked output")
        for phase in ("open", "read"):
            stdout, stderr = io.StringIO(), io.StringIO()
            error = OSError("injected input " + phase + " failure")
            with patch.object(sys, "argv", [spec.origin, str(input_link), str(outer_link)]), \
                 patch.object(Path, "open", autospec=True) as open_file, \
                 patch.object(Path, "write_bytes", autospec=True) as write_output, \
                 redirect_stdout(stdout), redirect_stderr(stderr):
                stream = open_file.return_value.__enter__.return_value
                if phase == "open":
                    open_file.side_effect = error
                else:
                    stream.read.side_effect = error
                try:
                    m.main()
                except SystemExit as exc:
                    assert exc.code == 2, stderr.getvalue()
                else:
                    raise AssertionError("input I/O failure accepted")
                open_file.assert_called_once_with(input_link, "rb")
                write_output.assert_not_called()
                if phase == "read":
                    stream.read.assert_called_once_with(m.MAX_PAYLOAD - len(m.SLOT) + 1)
                    open_file.return_value.__exit__.assert_called_once()
                    assert open_file.return_value.__exit__.call_args.args[:2] == (OSError, error)
                else:
                    stream.read.assert_not_called()
            assert stdout.getvalue() == ""
            assert stderr.getvalue().splitlines()[-1].endswith(": error: cannot read raw launcher: " + str(error))
            assert src.read_bytes() == source_alias.read_bytes() == raw
            assert dst.read_bytes() == dest_alias.read_bytes() == b"preserve linked output"
            assert src.samefile(source_alias) and dst.samefile(dest_alias)
            assert not input_link.samefile(outer_link)
            assert all(link.is_symlink() and os.readlink(link) == target.name
                       for link, target in ((input_link, source_alias), (output_link, dest_alias),
                                            (outer_link, output_link)))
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
# Output I/O failures can occur before writing, after a partial write, or
# after all bytes were written (e.g. a failed close). Never report success.
# A failed output is not guaranteed intact and must not be used.
with tempfile.TemporaryDirectory() as tmp:
    src, dst = Path(tmp)/'raw.bin', Path(tmp)/'packed.bin'
    raw = b'R'*19
    src.write_bytes(raw)
    expected = m.pack(raw)
    original_write = Path.write_bytes
    for count in (None, 7, len(expected)):
        dst.write_bytes(b'old output')
        error = OSError('injected output I/O failure')
        stdout, stderr = io.StringIO(), io.StringIO()
        def fail_write(path, data):
            assert path == dst and data == expected
            if count is not None:
                original_write(path, data[:count])
            raise error
        with patch.object(sys, 'argv', [spec.origin, str(src), str(dst)]), patch.object(Path, 'write_bytes', autospec=True, side_effect=fail_write) as write, redirect_stdout(stdout), redirect_stderr(stderr):
            try:
                m.main()
            except SystemExit as exc:
                assert exc.code == 2
            else:
                raise AssertionError('output I/O failure reported success')
            write.assert_called_once_with(dst, expected)
        assert stdout.getvalue() == '' and 'Traceback' not in stderr.getvalue()
        assert stderr.getvalue().splitlines()[-1].endswith(': error: cannot write packed launcher: ' + str(error))
        assert src.read_bytes() == raw
        assert dst.read_bytes() == (b'old output' if count is None else expected[:count])
        with patch.object(sys, 'argv', [spec.origin, str(src), str(dst)]):
            m.main()
        assert dst.read_bytes() == expected and src.read_bytes() == raw
# An output stream can fail opening, writing, or closing. No success is
# reported; input bytes and link topology remain unchanged. Output bytes
# after a write/close failure are deliberately not guaranteed.
if hasattr(os, 'symlink') and os.name != 'nt':
    with tempfile.TemporaryDirectory() as tmp:
        root = Path(tmp)
        src, dst, alias = root/'raw.bin', root/'packed.bin', root/'output-link'
        raw = b'R'*19
        src.write_bytes(raw)
        dst.write_bytes(b'old')
        alias.symlink_to(dst.name)
        expected = m.pack(raw)
        real_open = Path.open
        for phase in ('open', 'write', 'close'):
            dst.write_bytes(b'old')
            error = OSError('injected output '+phase+' failure')
            stream = MagicMock()
            stream.__enter__.return_value = stream
            stream.write.return_value = len(expected)
            if phase == 'write':
                stream.write.side_effect = error
            if phase == 'close':
                stream.__exit__.side_effect = error
            def open_path(path, mode='r', *args, **kwargs):
                if path == alias and mode == 'wb':
                    if phase == 'open':
                        raise error
                    return stream
                return real_open(path, mode, *args, **kwargs)
            stdout, stderr = io.StringIO(), io.StringIO()
            with patch.object(sys, 'argv', [m.__file__, str(src), str(alias)]), patch.object(Path, 'open', autospec=True, side_effect=open_path) as opened, redirect_stdout(stdout), redirect_stderr(stderr):
                try:
                    m.main()
                except SystemExit as exc:
                    assert exc.code == 2, stderr.getvalue()
                else:
                    raise AssertionError('output I/O failure reported success')
                opened.assert_any_call(alias, mode='wb')
            assert stdout.getvalue() == '' and stderr.getvalue().splitlines()[-1].endswith(': error: cannot write packed launcher: '+str(error))
            if phase == 'open':
                stream.write.assert_not_called()
                assert dst.read_bytes() == b'old'
            else:
                stream.write.assert_called_once_with(expected)
                stream.__exit__.assert_called_once()
            assert src.read_bytes() == raw and alias.is_symlink() and os.readlink(alias) == dst.name
        with patch.object(sys, 'argv', [m.__file__, str(src), str(alias)]):
            m.main()
        assert dst.read_bytes() == expected and src.read_bytes() == raw and alias.is_symlink()
# Inject output failures only after successful input packing. These failures
# happen before any bytes are written; partial-write recovery is not asserted.
if hasattr(os, "symlink") and os.name != "nt":
    raw = bytes(range(17))
    with tempfile.TemporaryDirectory() as tmp:
        root = Path(tmp)
        src, dst = root / 'raw.bin', root / 'packed.bin'
        alias, output = root / 'hardlink', root / 'output-link'
        src.write_bytes(raw)
        dst.write_bytes(b'old output')
        os.link(dst, alias)
        output.symlink_to(alias.name)
        for phase in ('stat', 'write'):
            error = PermissionError('injected output ' + phase + ' failure')
            stdout, stderr = io.StringIO(), io.StringIO()
            real_stat, real_pack = Path.stat, m.pack
            packed = False
            def pack_input(data):
                global packed
                result = real_pack(data)
                packed = True
                return result
            def stat_path(path, *args, **kwargs):
                if phase == 'stat' and packed and path == output:
                    raise error
                return real_stat(path, *args, **kwargs)
            with patch.object(sys, 'argv', [spec.origin, str(src), str(output)]), \
                 patch.object(m, 'pack', side_effect=pack_input) as pack_call, \
                 patch.object(Path, 'stat', autospec=True, side_effect=stat_path), \
                 patch.object(Path, 'write_bytes', autospec=True, side_effect=error) as write, \
                 redirect_stdout(stdout), redirect_stderr(stderr):
                try:
                    m.main()
                except SystemExit as exc:
                    assert exc.code == 2, stderr.getvalue()
                else:
                    raise AssertionError('output failure accepted')
                pack_call.assert_called_once_with(raw)
                if phase == 'stat':
                    write.assert_not_called()
                else:
                    write.assert_called_once_with(output, real_pack(raw))
            assert stdout.getvalue() == ''
            assert stderr.getvalue().splitlines()[-1].endswith(': error: cannot write packed launcher: ' + str(error))
            assert src.read_bytes() == raw and dst.read_bytes() == alias.read_bytes() == b'old output'
            assert dst.samefile(alias) and output.is_symlink() and os.readlink(output) == alias.name
print("Exoboot launcher packaging: PASS")
