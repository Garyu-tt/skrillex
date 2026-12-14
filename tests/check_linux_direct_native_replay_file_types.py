# SPDX-License-Identifier: GPL-3.0-or-later
# Synthetic file-type checks; no kernel or cross compiler required.
import os
from pathlib import Path
import subprocess
import tempfile

script = Path(__file__).resolve().with_name('check_linux_direct_native_replay.sh')
for scenario in ('regular', 'kernel-fifo', 'initramfs-fifo', 'report-fifo', 'kernel-directory', 'report-directory', 'missing-report'):
    with tempfile.TemporaryDirectory() as td:
        root = Path(td)
        bin_dir = root / 'bin'
        bin_dir.mkdir()
        kernel, initramfs, report = (root / n for n in ('kernel', 'initramfs', 'report'))
        for path, payload, kind in ((kernel, b'k', 'kernel'), (initramfs, b'ii', 'initramfs')):
            if scenario == kind + '-fifo':
                os.mkfifo(path)
            elif scenario == kind + '-directory':
                path.mkdir()
            else:
                path.write_bytes(payload)

        def stub(name, body):
            path = bin_dir / name
            path.write_text('#!/bin/sh\nset -eu\n' + body)
            path.chmod(0o755)

        stub('cc-stub', 'exit 0\n')
        stub('qemu-stub', '''case "$SCENARIO" in
report-fifo) mkfifo "$4";;
report-directory) mkdir "$4";;
missing-report) :;;
*) head -c 348 /dev/zero > "$4";;
esac
''')
        stub('sha256sum', '''if [ "$#" -eq 0 ]; then n=$(wc -c); else n=$(wc -c < "$1"); fi
case "$n" in
1) digest=d540850bfbf1beba3ded6b2965b9d0249b23fbcb3e90e7dc0845ac7ad86bc861;;
2) digest=1d4f46893301bd15c214524dab0e44c33d79cf549bc0bb14711ab2224b548d40;;
348) digest=464171e68d8448b8ce83a977a40541b572dae334b0a43f05610e67cfa05815b2;;
*) exit 9;;
esac
printf '%s  -\\n' "$digest"
''')
        env = dict(os.environ, PATH=str(bin_dir) + ':' + os.environ['PATH'],
                   CROSS_CC='cc-stub', QEMU_AARCH64='qemu-stub', SCENARIO=scenario,
                   TMPDIR=td)
        result = subprocess.run(['timeout', '-k', '1s', '2s', 'sh', str(script),
                                 str(kernel), str(initramfs), str(report)],
                                env=env, capture_output=True, text=True, timeout=5)
        if scenario == 'regular':
            ok = result.returncode == 0 and report.is_file() and report.stat().st_size == 348
        else:
            ok = (result.returncode == 3 and not os.path.lexists(report)
                  and 'Expected regular file:' in result.stderr and 'PASS:' not in result.stdout)
        print(scenario, 'PASS' if ok else 'FAIL', result.returncode)
        if not ok:
            raise AssertionError((scenario, result.stdout, result.stderr))
