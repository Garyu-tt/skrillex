#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later
import contextlib
import importlib.util
import io
from pathlib import Path
import subprocess
import sys
import tempfile
from unittest.mock import patch

spec = importlib.util.spec_from_file_location('packer', Path(__file__).resolve().parents[1] / 'tools/exoboot/pack_launcher.py')
m = importlib.util.module_from_spec(spec)
spec.loader.exec_module(m)
with tempfile.TemporaryDirectory() as tmp:
    root = Path(tmp)
    source, target, fresh = root / 'raw.bin', root / 'existing.bin', root / 'fresh.bin'
    raw = bytes(range(17))
    source.write_bytes(raw)
    target.write_bytes(b'recovery')
    resolve = Path.resolve
    for output in (target, fresh):
        for failing_path in (source, output):
            for error in (OSError('inspection failed'), RuntimeError('symlink loop')):
                def fail(path, *args, **kwargs):
                    if path == failing_path:
                        raise error
                    return resolve(path, *args, **kwargs)
                stderr = io.StringIO()
                with patch.object(Path, 'resolve', fail), patch.object(sys, 'argv', [spec.origin, str(source), str(output)]), contextlib.redirect_stderr(stderr):
                    try:
                        m.main()
                    except SystemExit as exc:
                        assert exc.code == 2
                    else:
                        raise AssertionError('path inspection failure accepted')
                assert 'cannot inspect launcher paths:' in stderr.getvalue()
                assert source.read_bytes() == raw and target.read_bytes() == b'recovery' and not fresh.exists()
    # Actual successful retry after the injected inspection failures.
    result = subprocess.run([sys.executable, spec.origin, str(source), str(fresh)], capture_output=True, text=True, timeout=10)
    assert result.returncode == 0 and fresh.read_bytes() == m.pack(raw), result.stderr
print('Exoboot path inspection: PASS')
