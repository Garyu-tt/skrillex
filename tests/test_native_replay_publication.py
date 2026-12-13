# SPDX-License-Identifier: GPL-3.0-or-later
"""Exercise report publication without a pinned kernel or native execution."""
import os
import shutil
from pathlib import Path
import subprocess
import tempfile
import unittest

SCRIPT = Path(__file__).with_name("check_linux_direct_native_replay.sh").resolve()


class NativeReplayPublicationTests(unittest.TestCase):
    def test_exact_destination(self):
        # Only the compiler, emulator and qualified digest oracle are stubbed.
        # All filesystem operations, size validation and shell control flow are real.
        for case in ("fresh", "escaped-path", "newline-path", "existing", "dangling", "race-file", "race-dir",
                     "race-symlink-dir", "race-dangling",
                     "hash-failure-kernel", "hash-failure-initramfs", "hash-failure-report",
                     "trailing-input", "trailing-output", "trailing-parent", "leading-dash",
                     "trailing-slash", "existing-trailing", "dangling-trailing"):
            with self.subTest(case=case), tempfile.TemporaryDirectory() as directory:
                root = Path(directory)
                dest = root / "output report"
                if case in ("trailing-output", "existing-trailing", "dangling-trailing"):
                    dest = root / "output report\n"
                elif case == "trailing-parent":
                    dest = root / "parent\n" / "output report"
                    dest.parent.mkdir()
                target = root / "absent target"
                other = root / "other directory"
                other.mkdir()
                kernel = root / "kernel"
                initramfs = root / "initramfs"
                if case == "escaped-path":
                    kernel = root / "kernel\\fixture"
                    initramfs = root / "initramfs\\fixture"
                elif case == "newline-path":
                    kernel = root / "kernel\nfixture"
                    initramfs = root / "initramfs\nfixture"
                elif case == "trailing-input":
                    kernel = root / "kernel\n"
                    initramfs = root / "initramfs\n"
                elif case == "leading-dash":
                    kernel = root / "-kernel"
                    initramfs = root / "-initramfs"
                kernel.write_bytes(b"kernel")
                initramfs.write_bytes(b"initramfs")
                if case in ("existing", "existing-trailing"):
                    dest.write_bytes(b"original")
                elif case in ("dangling", "dangling-trailing"):
                    dest.symlink_to(target)
                digest = root / "sha256sum"
                digest.write_text('''#!/bin/sh
# Preserve the real GNU digest output format, including filename escaping.
raw=$("$REAL_SHA" "$@") || exit 1
field=${raw%% *}
prefix=
case "$field" in
    \\\\*) prefix='\\';;
esac
case "${field#"$prefix"}" in
6923dd1bc0460082c5d55a831908c24a282860b7f1cd6c2b79cf1bc8857c639c) stage=kernel; hash=d540850bfbf1beba3ded6b2965b9d0249b23fbcb3e90e7dc0845ac7ad86bc861;;
9752c38a9065f7646ffaac3621d1fa2f7dbe726c7e12e511eac7fdb14d4e2a24) stage=initramfs; hash=1d4f46893301bd15c214524dab0e44c33d79cf549bc0bb14711ab2224b548d40;;
2e384af86a480f952aa16443fd29646a9063865e62d7c403fc7ed697bb771243) stage=report.bin; hash=464171e68d8448b8ce83a977a40541b572dae334b0a43f05610e67cfa05815b2;;
*) exit 1;;
esac
printf '%s%s%s\\n' "$prefix" "$hash" "${raw#"$field"}"
case "$CASE:$stage" in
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
                           REAL_SHA=shutil.which("sha256sum"),
                           REPLAY_TIMEOUT="10", CASE=case, DEST=str(dest),
                           TARGET=str(target), OTHER=str(other))
                result = subprocess.run(
                    ["sh", str(SCRIPT),
                     kernel.name if case == "leading-dash" else str(kernel),
                     initramfs.name if case == "leading-dash" else str(initramfs),
                     str(dest) + ("/" if case == "trailing-slash" else "")],
                    cwd=root, env=env, capture_output=True, timeout=20)
                if case in ("fresh", "escaped-path", "newline-path", "trailing-input",
                            "trailing-output", "trailing-parent", "leading-dash"):
                    self.assertEqual(result.returncode, 0, result.stderr)
                    self.assertEqual(dest.read_bytes(), bytes(348))
                    self.assertIn(b"PASS:", result.stdout)
                else:
                    self.assertNotEqual(result.returncode, 0, result.stdout)
                    self.assertNotIn(b"PASS:", result.stdout)
                if case.startswith("hash-failure-"):
                    self.assertEqual(result.returncode, 3, result.stderr)
                    self.assertFalse(dest.exists())
                if case in ("existing", "race-file", "existing-trailing"):
                    self.assertEqual(dest.read_bytes(), b"original")
                if case in ("dangling", "race-dangling", "dangling-trailing"):
                    self.assertEqual(dest.readlink(), target)
                if case == "race-dir":
                    self.assertTrue(dest.is_dir() and not dest.is_symlink())
                    self.assertEqual(list(dest.iterdir()), [])
                if case == "race-symlink-dir":
                    self.assertEqual(dest.readlink(), other)
                if case == "trailing-slash":
                    self.assertFalse(dest.exists())
                if case in ("trailing-output", "existing-trailing", "dangling-trailing"):
                    self.assertFalse((root / "output report").exists())
                self.assertEqual(list(dest.parent.glob(".native-report.*")), [])
                self.assertFalse(target.exists())
                self.assertEqual(list(other.iterdir()), [])
                self.assertEqual(list(root.glob(".native-report.*")), [])


if __name__ == "__main__":
    unittest.main()
