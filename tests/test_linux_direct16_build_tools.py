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
            self.assertIn(
                "-USKR_LINUX_DIRECT16_VIRT" if variant == "receiver" else
                "-DSKR_LINUX_DIRECT16_VIRT=1", invocation["argv"],
            )
            self.assertFalse(list((work / "build").rglob("*.o")))
            self.assertFalse(list((work / "build").rglob("*.elf")))
            self.assertFalse(list((work / "build").rglob("*.bin")))

    def test_receiver_publication_uses_exact_paths(self):
        # Synthetic compiler/inspector outputs exercise publication only;
        # they are not evidence of a valid receiver or physical ownership.
        image = "linux-direct16-a57-receiver"
        for blocked in (None, image + ".map", image + ".o"):
            with self.subTest(blocked=blocked), tempfile.TemporaryDirectory() as directory:
                work = Path(directory)
                publish = work / "publish"
                publish.mkdir()
                destinations = [publish / (image + suffix) for suffix in (".map", ".o")]
                for destination in destinations:
                    if destination.name == blocked:
                        destination.mkdir()
                        (destination / "sentinel").write_bytes(b"preserve")
                    else:
                        destination.write_bytes(b"old artifact")
                cc = work / "cc"
                cc.write_text("#!/bin/sh\n"
                              'for arg do case "$arg" in -Wl,-Map,*) printf map > "${arg#-Wl,-Map,}";; esac; done\n'
                              'for arg do if [ "$arg" = -o ]; then shift; printf object > "$1"; exit 0; fi; shift; done\n')
                nm = work / "nm"
                nm.write_text("#!/bin/sh\n"
                              'if [ "$1" = -u ]; then printf "%s\\n" "U __bss_end" "U __bss_start" "U skr_linux_direct16_platform_owns"; '
                              'else printf "%s\\n" "0 T _start" "0 T linux_direct_runtime_main" "0 T skr_linux_direct16_mmu_enable" "0 T ld16_run_guest_verified"; fi\n')
                for tool in (cc, nm):
                    tool.chmod(0o755)
                result = subprocess.run(
                    ["sh", str(ROOT / "tools/exoboot/build_linux_direct_runtime.sh"),
                     str(publish), "profile16-receiver"],
                    env={**os.environ, "CC": str(cc), "NM": str(nm)},
                    text=True, capture_output=True, timeout=30,
                )
                if blocked is None:
                    self.assertEqual(result.returncode, 0, result.stdout + result.stderr)
                    self.assertEqual(destinations[0].read_bytes(), b"map")
                    self.assertEqual(destinations[1].read_bytes(), b"object")
                else:
                    self.assertNotEqual(result.returncode, 0, result.stdout + result.stderr)
                    self.assertIn("publication path is a directory", result.stderr)
                    for destination in destinations:
                        if destination.name == blocked:
                            sentinel = destination / "sentinel"
                            self.assertEqual(sentinel.read_bytes(), b"preserve")
                            self.assertEqual(list(destination.iterdir()), [sentinel])
                        else:
                            self.assertEqual(destination.read_bytes(), b"old artifact")
                self.assertEqual(set(publish.iterdir()), set(destinations))

    def test_virt_uses_selected_cross_tools_despite_host_overrides(self):
        self.check_target("linux-direct16-runtime", "virt")

    def test_receiver_uses_selected_cross_tools_despite_host_overrides(self):
        self.check_target("linux-direct16-receiver", "receiver")


if __name__ == "__main__":
    unittest.main()
