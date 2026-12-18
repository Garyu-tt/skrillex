# SPDX-License-Identifier: GPL-3.0-or-later
"""Check LD16 Make targets select the cross tools, without building an image."""

import json
import os
from pathlib import Path
import shutil
import subprocess
import sys
import tempfile
import unittest


ROOT = Path(__file__).resolve().parents[1]


@unittest.skipUnless(shutil.which("make"), "GNU make is required")
class LinuxDirect16BuildTools(unittest.TestCase):
    def check_target(self, target, variant):
        with tempfile.TemporaryDirectory(prefix="ld16-build-tools-") as directory:
            work = Path(directory)
            record = work / "compiler.json"
            tools = work / "tool paths"
            tools.mkdir()
            cross = {}
            host = {}
            for key in ("CC", "NM", "OBJCOPY", "READELF"):
                cross[key] = str(tools / ("cross-" + key.lower()))
                host[key] = str(tools / ("host-" + key.lower()))
            # Stop at the compiler boundary. No substitute owner, linked
            # receiver, ELF or raw image is produced by this regression.
            for kind, values in (("host", host), ("cross", cross)):
                compiler = Path(values["CC"])
                compiler.write_text(
                    f"#!{sys.executable}\n"
                    "import json, os, sys\n"
                    "from pathlib import Path\n"
                    f"Path({str(record)!r}).write_text(json.dumps({{\n"
                    f"    'kind': {kind!r}, 'argv': sys.argv[1:],\n"
                    "    'tools': {k: os.environ.get(k) for k in\n"
                    "              ('CC', 'NM', 'OBJCOPY', 'READELF')}\n"
                    "}))\n"
                    "raise SystemExit(73)\n",
                    encoding="utf-8",
                )
                compiler.chmod(0o755)
            environment = os.environ.copy()
            for key in ("MAKEFLAGS", "MFLAGS", "MAKELEVEL"):
                environment.pop(key, None)
            result = subprocess.run(
                ["make", "--no-print-directory", "-s", target,
                 f"BUILD_DIR={work / 'build'}",
                 *(f"{key}={value}" for key, value in host.items()),
                 *(f"CROSS_{key}={value}" for key, value in cross.items())],
                cwd=ROOT, env=environment, text=True, capture_output=True,
                timeout=30,
            )
            self.assertNotEqual(result.returncode, 0, result.stdout + result.stderr)
            self.assertTrue(record.is_file(), result.stdout + result.stderr)
            invocation = json.loads(record.read_text(encoding="utf-8"))
            self.assertEqual(invocation["kind"], "cross", invocation)
            # A relocatable receiver never invokes objcopy or readelf. The
            # virt image uses all four tools selected by the Make invocation.
            selected = ("CC", "NM") if variant == "receiver" else tuple(cross)
            self.assertEqual(
                {key: invocation["tools"][key] for key in selected},
                {key: cross[key] for key in selected}, invocation,
            )
            self.assertIn("-mcpu=cortex-a57", invocation["argv"])
            self.assertIn("-DSKR_LINUX_DIRECT16_ABI2=1", invocation["argv"])
            self.assertFalse(any(arg.startswith("-DSKR_DIAGNOSTIC_ADVERTISE_PARTIAL_X87")
                                 for arg in invocation["argv"]), invocation)
            self.assertIn(
                "-USKR_LINUX_DIRECT16_VIRT" if variant == "receiver" else
                "-DSKR_LINUX_DIRECT16_VIRT=1", invocation["argv"],
            )
            self.assertFalse(list((work / "build").rglob("*.o")))
            self.assertFalse(list((work / "build").rglob("*.elf")))
            self.assertFalse(list((work / "build").rglob("*.bin")))

    def test_virt_uses_selected_cross_tools_despite_host_overrides(self):
        self.check_target("linux-direct16-runtime", "virt")

    def test_receiver_uses_selected_cross_tools_despite_host_overrides(self):
        self.check_target("linux-direct16-receiver", "receiver")


if __name__ == "__main__":
    unittest.main()
