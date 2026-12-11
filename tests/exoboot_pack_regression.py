#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later
import importlib.util
import io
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
# A buffered writer may report a full write and still fail on context exit.
with tempfile.TemporaryDirectory() as tmp:
    source, target = Path(tmp) / "raw.bin", Path(tmp) / "new.bin"
    source.write_bytes(raw)
    expected = m.pack(raw)
    real_open = Path.open
    for phase in ("write", "close"):
        writer = Mock()
        writer.write.return_value = len(expected)
        context = MagicMock()
        context.__enter__.return_value = writer
        diagnostic = "synthetic output " + phase + " failure"
        if phase == "write":
            writer.write.side_effect = OSError(diagnostic)
        else:
            context.__exit__.side_effect = OSError(diagnostic)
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
                assert exc.code == 2 and diagnostic in stderr.getvalue()
            else:
                raise AssertionError(phase + " failure reported success")
        writer.write.assert_called_once_with(expected)
        context.__exit__.assert_called_once()
        assert source.read_bytes() == raw
    # The injected writers did not create an artifact; retry a real fresh path.
    assert not target.exists()
    with patch.object(sys, "argv", [spec.origin, str(source), str(target)]):
        m.main()
    assert target.read_bytes() == expected
print("Exoboot launcher packaging: PASS")
