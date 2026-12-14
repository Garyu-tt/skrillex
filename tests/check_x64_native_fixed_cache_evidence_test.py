#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Exercise the actual fixed-cache shell gate, not the guest runtime.

All compiler, emulator and evidence producers are test doubles. In particular,
matching output with a nonzero exit code must never produce a PASS report.
"""
import os
from pathlib import Path
import subprocess
import tempfile
import unittest

SCRIPT = Path(__file__).with_name('check_x64_native_fixed_cache.sh')


class EvidenceGate(unittest.TestCase):
    def run_gate(self, mode='ok', pinned=True):
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            tools = root / 'bin'
            tools.mkdir()
            for name, body in {
                'cc': 'exit 0\n',
                'qemu': '''if [ "$#" -eq 4 ] && [ "$MODE" != missing-report ]; then
    printf R > "$4"
fi
exit 0
''',
                'sha256sum': '''if [ "$#" -eq 0 ]; then
    content=$(cat)
else
    content=$(cat "$1")
fi
case "$content" in
    K) kind=kernel; hash=d540850bfbf1beba3ded6b2965b9d0249b23fbcb3e90e7dc0845ac7ad86bc861 ;;
    I) kind=initramfs; hash=1d4f46893301bd15c214524dab0e44c33d79cf549bc0bb14711ab2224b548d40 ;;
    R) kind=report; hash=464171e68d8448b8ce83a977a40541b572dae334b0a43f05610e67cfa05815b2 ;;
    *) exit 9 ;;
esac
if [ "$MODE" = "wrong-$kind" ]; then hash=bad; fi
printf '%s  -\\n' "$hash"
if [ "$MODE" = "fail-$kind" ]; then exit 9; fi
''',
                'wc': '''if [ "$MODE" = wrong-size ]; then echo 347; else echo 348; fi
if [ "$MODE" = fail-size ]; then exit 9; fi
''',
            }.items():
                executable = tools / name
                executable.write_text('#!/bin/sh\nset -eu\n' + body)
                executable.chmod(0o755)
            kernel, initramfs = root / 'kernel', root / 'initramfs'
            kernel.write_text('K')
            initramfs.write_text('I')
            # Preserve the original script's directory-relative behavior.
            tests = root / 'tests'
            tests.mkdir()
            script = tests / SCRIPT.name
            script.write_bytes(SCRIPT.read_bytes())
            args = ['sh', str(script)]
            if pinned:
                args += [str(kernel), str(initramfs)]
            result = subprocess.run(args, env={**os.environ,
                'PATH': str(tools) + os.pathsep + os.environ['PATH'],
                'CROSS_CC': str(tools / 'cc'), 'QEMU_AARCH64': str(tools / 'qemu'),
                'FIXED_CACHE_ASSOC': '1', 'MODE': mode},
                capture_output=True, text=True, timeout=15)
            return result

    def test_valid_and_unpinned(self):
        for pinned in (False, True):
            with self.subTest(pinned=pinned):
                result = self.run_gate(pinned=pinned)
                self.assertEqual(result.returncode, 0, result.stderr)
                self.assertIn('Fixed native cache regression suite PASS', result.stdout)
                self.assertEqual('Pinned hosted' in result.stdout, pinned)

    def test_failed_evidence_is_never_pass(self):
        for mode in ('fail-kernel', 'fail-initramfs', 'fail-report', 'fail-size',
                     'wrong-kernel', 'wrong-initramfs', 'wrong-report',
                     'wrong-size', 'missing-report'):
            with self.subTest(mode=mode):
                result = self.run_gate(mode)
                self.assertNotEqual(result.returncode, 0, result.stdout)
                self.assertNotIn('PASS', result.stdout)


if __name__ == '__main__':
    unittest.main()
