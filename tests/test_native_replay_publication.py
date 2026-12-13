# SPDX-License-Identifier: GPL-3.0-or-later
"""Exercise report publication without a pinned kernel or native execution."""
import os
from pathlib import Path
import subprocess
import tempfile
import unittest

SCRIPT = Path(__file__).with_name("check_linux_direct_native_replay.sh").resolve()


class NativeReplayPublicationTests(unittest.TestCase):
    def test_exact_destination(self):
        # Only the compiler, emulator and qualified digest oracle are stubbed.
        # All filesystem operations, size validation and shell control flow are real.
        for case in ("fresh", "existing", "dangling", "race-file", "race-dir",
                     "race-symlink-dir", "race-dangling",
                     "hash-failure-kernel", "hash-failure-initramfs", "hash-failure-report"):
            with self.subTest(case=case), tempfile.TemporaryDirectory() as directory:
                root = Path(directory)
                dest = root / "output report"
                target = root / "absent target"
                other = root / "other directory"
                other.mkdir()
                kernel = root / "kernel"
                initramfs = root / "initramfs"
                kernel.touch()
                initramfs.touch()
                if case == "existing":
                    dest.write_bytes(b"original")
                elif case == "dangling":
                    dest.symlink_to(target)
                digest = root / "sha256sum"
                digest.write_text('''#!/bin/sh
case "${1##*/}" in
kernel) hash=d540850bfbf1beba3ded6b2965b9d0249b23fbcb3e90e7dc0845ac7ad86bc861;;
initramfs) hash=1d4f46893301bd15c214524dab0e44c33d79cf549bc0bb14711ab2224b548d40;;
*) hash=464171e68d8448b8ce83a977a40541b572dae334b0a43f05610e67cfa05815b2;;
esac
printf '%s  %s\\n' "$hash" "$1"
case "$CASE:${1##*/}" in
hash-failure-kernel:kernel|hash-failure-initramfs:initramfs|hash-failure-report:report.bin) exit 1;;
esac
''')
                emulator = root / "emulator"
                emulator.write_text('''#!/bin/sh
set -eu
head -c 348 /dev/zero > "$4"
case "$CASE" in
race-file) printf original > "$DEST";;
race-dir) mkdir "$DEST";;
race-symlink-dir) ln -s "$OTHER" "$DEST";;
race-dangling) ln -s "$TARGET" "$DEST";;
esac
''')
                for executable in (digest, emulator):
                    executable.chmod(0o700)
                env = dict(os.environ, PATH=str(root) + os.pathsep + os.environ["PATH"],
                           CROSS_CC="true", QEMU_AARCH64=str(emulator),
                           REPLAY_TIMEOUT="10", CASE=case, DEST=str(dest),
                           TARGET=str(target), OTHER=str(other))
                result = subprocess.run(
                    ["sh", str(SCRIPT), str(kernel), str(initramfs), str(dest)],
                    env=env, capture_output=True, timeout=20)
                if case == "fresh":
                    self.assertEqual(result.returncode, 0, result.stderr)
                    self.assertEqual(dest.read_bytes(), bytes(348))
                    self.assertIn(b"PASS:", result.stdout)
                else:
                    self.assertNotEqual(result.returncode, 0, result.stdout)
                    self.assertNotIn(b"PASS:", result.stdout)
                if case.startswith("hash-failure-"):
                    self.assertEqual(result.returncode, 3, result.stderr)
                    self.assertFalse(dest.exists())
                if case in ("existing", "race-file"):
                    self.assertEqual(dest.read_bytes(), b"original")
                if case in ("dangling", "race-dangling"):
                    self.assertEqual(dest.readlink(), target)
                if case == "race-dir":
                    self.assertTrue(dest.is_dir() and not dest.is_symlink())
                    self.assertEqual(list(dest.iterdir()), [])
                if case == "race-symlink-dir":
                    self.assertEqual(dest.readlink(), other)
                self.assertFalse(target.exists())
                self.assertEqual(list(other.iterdir()), [])
                self.assertEqual(list(root.glob(".native-report.*")), [])


if __name__ == "__main__":
    unittest.main()
