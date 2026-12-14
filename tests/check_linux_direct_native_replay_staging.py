# SPDX-License-Identifier: GPL-3.0-or-later
# Synthetic replay verifies staged publication; no real kernel or compiler.
import os
from pathlib import Path
import subprocess
import tempfile

script = Path(__file__).resolve().with_name('check_linux_direct_native_replay.sh')
for scenario in ('regular', 'corrupt-copy', 'short-copy', 'copy-failure', 'final-hash-failure', 'final-hash-mismatch', 'destination-race'):
    with tempfile.TemporaryDirectory() as td:
        root = Path(td)
        bin_dir = root / 'bin'
        bin_dir.mkdir()
        kernel, initramfs, report = (root / n for n in ('kernel', 'initramfs', 'report'))
        kernel.write_bytes(b'k')
        initramfs.write_bytes(b'ii')

        def stub(name, body):
            path = bin_dir / name
            path.write_text(body)
            path.chmod(0o755)

        stub('cc-stub', '#!/bin/sh\nexit 0\n')
        stub('qemu-stub', '#!/bin/sh\nhead -c 348 /dev/zero > "$4"\n')
        stub('sha256sum', '''#!/usr/bin/env python3
import hashlib, os, sys
from pathlib import Path
counter = Path(os.environ['HASH_COUNTER'])
count = int(counter.read_text()) + 1 if counter.exists() else 1
counter.write_text(str(count))
if count == 5 and os.environ['SCENARIO'] == 'final-hash-failure':
    sys.exit(9)
if count == 5 and os.environ['SCENARIO'] == 'final-hash-mismatch':
    print('0' * 64, ' -')
    sys.exit(0)
data = Path(sys.argv[1]).read_bytes() if len(sys.argv) > 1 else sys.stdin.buffer.read()
pinned = {
    b'k': 'd540850bfbf1beba3ded6b2965b9d0249b23fbcb3e90e7dc0845ac7ad86bc861',
    b'ii': '1d4f46893301bd15c214524dab0e44c33d79cf549bc0bb14711ab2224b548d40',
    bytes(348): '464171e68d8448b8ce83a977a40541b572dae334b0a43f05610e67cfa05815b2',
}
print(pinned.get(data, hashlib.sha256(data).hexdigest()), ' -')
''')
        stub('cp', '''#!/bin/sh
set -eu
case "$SCENARIO" in
corrupt-copy) printf x > "$2"; head -c 347 /dev/zero >> "$2";;
short-copy) printf x > "$2";;
copy-failure) printf x > "$2"; exit 8;;
*) cat "$1" > "$2";;
esac
if [ "$SCENARIO" = destination-race ]; then
    printf existing > "$REPORT_PATH"
fi
''')
        env = dict(os.environ, PATH=str(bin_dir) + ':' + os.environ['PATH'],
                   CROSS_CC='cc-stub', QEMU_AARCH64='qemu-stub', SCENARIO=scenario,
                   REPORT_PATH=str(report), TMPDIR=td, HASH_COUNTER=str(root / 'hash-count'))
        result = subprocess.run(['sh', str(script), str(kernel), str(initramfs), str(report)],
                                env=env, capture_output=True, text=True, timeout=10)
        passed = 'PASS:' in result.stdout
        cleaned = not list(root.glob('.native-report.*')) and not list(root.glob('tmp.*'))
        if scenario == 'regular':
            ok = result.returncode == 0 and passed and report.read_bytes() == bytes(348)
        elif scenario in ('corrupt-copy', 'short-copy'):
            ok = result.returncode == 3 and not passed and not os.path.lexists(report) and 'SHA256 mismatch:' in result.stderr
        elif scenario == 'copy-failure':
            ok = result.returncode == 8 and not passed and not os.path.lexists(report)
        elif scenario == 'final-hash-failure':
            ok = result.returncode == 9 and not passed and report.read_bytes() == bytes(348)
        elif scenario == 'final-hash-mismatch':
            ok = result.returncode == 3 and not passed and 'SHA256 mismatch:' in result.stderr
        else:
            ok = result.returncode != 0 and not passed and report.read_bytes() == b'existing'
        print(scenario, 'PASS' if ok and cleaned else 'FAIL', result.returncode)
        if not ok or not cleaned:
            raise AssertionError((scenario, result.stdout, result.stderr, cleaned))
