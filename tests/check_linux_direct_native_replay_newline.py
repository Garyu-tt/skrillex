# SPDX-License-Identifier: GPL-3.0-or-later
# Synthetic native replay path regression; no kernel or cross compiler required.
import os
import pathlib
import subprocess
import tempfile

script = pathlib.Path(__file__).resolve().with_name('check_linux_direct_native_replay.sh')
for scenario in ('plain', 'kernel-newline', 'initramfs-newline', 'parent-newline', 'symlink-target-newline'):
    with tempfile.TemporaryDirectory() as td:
        root = pathlib.Path(td)
        bin_dir = root / 'bin'
        bin_dir.mkdir()
        kernel = root / ('kernel\n' if scenario in ('kernel-newline', 'symlink-target-newline') else 'kernel')
        initramfs = root / ('initramfs\n' if scenario == 'initramfs-newline' else 'initramfs')
        report_dir = root / ('output\n' if scenario == 'parent-newline' else 'output')
        report_dir.mkdir()
        kernel.write_bytes(b'k')
        initramfs.write_bytes(b'ii')
        report = report_dir / 'report'
        kernel_arg = kernel
        if scenario == 'symlink-target-newline':
            kernel_arg = root / 'kernel-link'
            kernel_arg.symlink_to(kernel)
        # Decoys have the same test digest but are not the requested paths.
        (root / 'kernel').write_bytes(b'k')
        (root / 'initramfs').write_bytes(b'ii')
        (root / 'output').mkdir(exist_ok=True)

        def stub(name, body):
            path = bin_dir / name
            path.write_text('#!/bin/sh\nset -eu\n' + body)
            path.chmod(0o755)

        stub('cc-stub', 'exit 0\n')
        stub('qemu-stub', '''[ "$2" = "$EXPECTED_KERNEL" ]
[ "$3" = "$EXPECTED_INITRAMFS" ]
head -c 348 /dev/zero > "$4"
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
                   CROSS_CC='cc-stub', QEMU_AARCH64='qemu-stub',
                   EXPECTED_KERNEL=str(kernel), EXPECTED_INITRAMFS=str(initramfs))
        result = subprocess.run(['sh', str(script), str(kernel_arg), str(initramfs), str(report)],
                                env=env, capture_output=True, text=True)
        ok = result.returncode == 0 and report.is_file() and report.stat().st_size == 348
        if scenario == 'parent-newline':
            ok = ok and not (root / 'output' / 'report').exists()
        print(scenario, 'PASS' if ok else 'FAIL', result.returncode)
        if not ok:
            raise AssertionError((scenario, result.stdout, result.stderr))
