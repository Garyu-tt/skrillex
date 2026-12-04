# SPDX-License-Identifier: GPL-3.0-or-later
"""Exercise the public bundler CLI against controlled GRUB tool outputs."""
import hashlib
import os
from pathlib import Path
import subprocess
import sys
import tempfile
import unittest

BUNDLER = Path(__file__).with_name("make_arch_grub_bundle.py")
ROOT_UUID = "a4abd3be-4ff4-4f9e-bcc8-cafa88633282"
TOOL = """#!/usr/bin/env python3
import os
from pathlib import Path
import sys

output = next((x[9:] for x in sys.argv if x.startswith('--output=')), None)
if output:
    kind = os.environ['FIXTURE_EFI']
    if kind == 'missing':
        sys.exit(0)
    pe = bytearray(0x200)
    pe[:2] = b'MZ'
    pe[0x3c:0x40] = (0x80).to_bytes(4, 'little')
    pe[0x80:0x84] = b'PE\\0\\0'
    pe[0x84:0x86] = (0xaa64 if kind == 'arm64' else 0x8664).to_bytes(2, 'little')
    pe[0x86:0x88] = (1).to_bytes(2, 'little')
    pe[0x94:0x96] = (0xf0).to_bytes(2, 'little')
    pe[0x98:0x9a] = (0x10b if kind == 'pe32' else 0x20b).to_bytes(2, 'little')
    pe[0xdc:0xde] = (3 if kind == 'console' else 10).to_bytes(2, 'little')
    Path(output).write_bytes(pe[:0x98] if kind == 'truncated' else pe)
"""


class BundleTests(unittest.TestCase):
    def setUp(self):
        self.root = Path(self.enterContext(tempfile.TemporaryDirectory()))
        self.kernel = self.root / "kernel"
        header = bytearray(0x238)
        header[0x1fe:0x200] = b"\x55\xaa"
        header[0x202:0x206] = b"HdrS"
        header[0x206:0x208] = b"\x0c\x02"
        header[0x211] = header[0x236] = 1
        self.kernel.write_bytes(header)
        self.initramfs = self.root / "initramfs"
        self.initramfs.write_bytes(b"synthetic archive")
        self.tool = self.root / "grub-tool"
        self.tool.write_text(TOOL, encoding="ascii")
        self.tool.chmod(0o700)
        self.output = self.root / "esp"

    def build(self, kind):
        return subprocess.run(
            [sys.executable, str(BUNDLER), "--kernel", str(self.kernel),
             "--initramfs", str(self.initramfs), "--root-partuuid", ROOT_UUID,
             "--grub-mkstandalone", str(self.tool), "--grub-script-check",
             str(self.tool), str(self.output)],
            env={**os.environ, "FIXTURE_EFI": kind}, capture_output=True, text=True,
            timeout=15, check=False,
        )

    def test_publishes_complete_bundle_and_manifest(self):
        result = self.build("valid")
        self.assertEqual(result.returncode, 0, result.stderr)
        manifest = self.output / "SHA256SUMS"
        entries = dict(line.split("  ", 1)[::-1] for line in manifest.read_text().splitlines())
        self.assertEqual(set(entries), {"EFI/BOOT/BOOTX64.EFI", "vmlinuz-linux",
                                      "initramfs-linux.img", "skrillex-arch.tag",
                                      "skrillex-grub.cfg"})
        for name, digest in entries.items():
            self.assertEqual(hashlib.sha256((self.output / name).read_bytes()).hexdigest(),
                             digest)
        self.assertIn("PARTUUID=" + ROOT_UUID,
                      (self.output / "skrillex-grub.cfg").read_text())
        before = manifest.read_bytes()
        self.assertNotEqual(self.build("valid").returncode, 0)
        self.assertEqual(manifest.read_bytes(), before)

    def test_refuses_successful_tool_with_wrong_or_missing_image(self):
        for kind in ("missing", "arm64", "pe32", "console", "truncated"):
            with self.subTest(kind=kind):
                result = self.build(kind)
                self.assertNotEqual(result.returncode, 0, result.stdout)
                self.assertIn("expected AMD64 PE32+ EFI application", result.stderr)
                self.assertFalse(self.output.exists())
                self.assertFalse(list(self.root.glob(".skrillex-grub-*")))


if __name__ == "__main__":
    unittest.main()
