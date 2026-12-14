# SPDX-License-Identifier: GPL-3.0-or-later
# Synthetic replay checks file type, publication and cleanup, not guest execution.
import os
from pathlib import Path
import subprocess
import tempfile
import unittest

SCRIPT = Path(__file__).resolve().with_name('check_linux_direct_native_replay.sh')


class ReplayAliases(unittest.TestCase):
    def test_report_aliases(self):
        for scenario in ('regular', 'generated-alias', 'staged-alias', 'published-alias'):
            with self.subTest(scenario=scenario), tempfile.TemporaryDirectory() as td:
                root = Path(td)
                bin_dir = root / 'bin'
                bin_dir.mkdir()
                kernel, initramfs, report, alias = (root / n for n in ('kernel', 'initramfs', 'report', 'alias'))
                kernel.write_bytes(b'k')
                initramfs.write_bytes(b'ii')
                alias.write_bytes(bytes(348))

                def stub(name, body):
                    path = bin_dir / name
                    path.write_text(body)
                    path.chmod(0o755)

                stub('cc-stub', '#!/bin/sh\nexit 0\n')
                stub('qemu-stub', '''#!/bin/sh
set -eu
if [ "$SCENARIO" = generated-alias ]; then
    /bin/ln -s "$ALIAS" "$4"
else
    head -c 348 /dev/zero > "$4"
fi
''')
                stub('cp', '''#!/bin/sh
set -eu
if [ "$SCENARIO" = staged-alias ]; then
    rm -- "$2"
    /bin/ln -s "$ALIAS" "$2"
else
    /bin/cp "$@"
fi
''')
                stub('ln', '''#!/bin/sh
set -eu
if [ "$SCENARIO" = published-alias ]; then
    /bin/ln -s "$ALIAS" "$4"
else
    /bin/ln "$@"
fi
''')
                stub('sha256sum', '''#!/usr/bin/env python3
import hashlib, sys
pinned = {
    b'k': 'd540850bfbf1beba3ded6b2965b9d0249b23fbcb3e90e7dc0845ac7ad86bc861',
    b'ii': '1d4f46893301bd15c214524dab0e44c33d79cf549bc0bb14711ab2224b548d40',
    bytes(348): '464171e68d8448b8ce83a977a40541b572dae334b0a43f05610e67cfa05815b2',
}
data = sys.stdin.buffer.read()
print(pinned.get(data, hashlib.sha256(data).hexdigest()), ' -')
''')
                env = dict(os.environ, PATH=str(bin_dir) + ':' + os.environ['PATH'],
                           CROSS_CC='cc-stub', QEMU_AARCH64='qemu-stub', SCENARIO=scenario,
                           ALIAS=str(alias), TMPDIR=td)
                result = subprocess.run(['sh', str(SCRIPT), str(kernel), str(initramfs), str(report)],
                                        env=env, capture_output=True, text=True, timeout=10)
                self.assertEqual(alias.read_bytes(), bytes(348))
                self.assertFalse(list(root.glob('.native-report.*')))
                self.assertFalse(list(root.glob('tmp.*')))
                if scenario == 'regular':
                    self.assertEqual(result.returncode, 0, result.stderr)
                    self.assertIn('PASS:', result.stdout)
                    self.assertFalse(report.is_symlink())
                    self.assertEqual(report.read_bytes(), bytes(348))
                else:
                    self.assertEqual(result.returncode, 3, (result.stdout, result.stderr))
                    self.assertNotIn('PASS:', result.stdout)
                    self.assertIn('Expected regular file:', result.stderr)
                    if scenario == 'published-alias':
                        self.assertTrue(report.is_symlink())
                    else:
                        self.assertFalse(os.path.lexists(report))


if __name__ == '__main__':
    unittest.main()
