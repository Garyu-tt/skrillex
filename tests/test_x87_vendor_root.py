#!/usr/bin/env python3
"""Isolated filesystem regression for the ext80 vendor verifier."""
import hashlib
import json
from pathlib import Path
import shutil
import subprocess
import sys
import tempfile
import unittest

VERIFIER = Path(__file__).resolve().parents[1] / "tools/verify_x87_softfloat_manifest.py"
PIN = "0fa85971024ed751d9660a3c9fdc56df07e6984b"


class VendorRootTest(unittest.TestCase):
    def test_symlinked_vendor_directories_are_rejected(self):
        for optimized in (False, True):
            for link_name in (None, "third_party", "bochs-softfloat3e", "ext80-upstream", "ext80-manifest.json"):
                with self.subTest(optimized=optimized, link=link_name), tempfile.TemporaryDirectory() as tmp:
                    repo = Path(tmp) / "repo"
                    tools = repo / "tools"
                    tools.mkdir(parents=True)
                    script = tools / VERIFIER.name
                    shutil.copyfile(VERIFIER, script)
                    shutil.copyfile(VERIFIER.with_name("verify_x87_softfloat_vendor.py"), tools / "verify_x87_softfloat_vendor.py")
                    # The shared verifier has its own tests; isolate the ext80 path here.
                    (tools / "verify_softfloat_vendor.py").write_text("pass\n")
                    root = repo / "third_party/bochs-softfloat3e"
                    source = root / "ext80-upstream"
                    source.mkdir(parents=True)
                    files = []
                    for n in range(28):
                        name = f"fixture{n}.cc"
                        data = f"// Redistribution and use in source and binary forms {n}\n".encode()
                        (source / name).write_bytes(data)
                        files.append(dict(path=name, size=len(data), sha256=hashlib.sha256(data).hexdigest(),
                                          git_blob=hashlib.sha1(b"blob " + str(len(data)).encode() + b"\0" + data).hexdigest(),
                                          url=f"https://raw.githubusercontent.com/bochs-emu/Bochs/{PIN}/bochs/cpu/softfloat3e/{name}"))
                    manifest = root / "ext80-manifest.json"
                    manifest.write_text(json.dumps(dict(upstream="https://github.com/bochs-emu/Bochs", commit=PIN,
                                                         errors=[], shared_manifest="manifest.json", files=files)))
                    if link_name:
                        victim = {"third_party": root.parent, "bochs-softfloat3e": root,
                                  "ext80-upstream": source, "ext80-manifest.json": manifest}[link_name]
                        outside = Path(tmp) / "outside"
                        victim.rename(outside)
                        victim.symlink_to(outside, target_is_directory=outside.is_dir())
                    result = subprocess.run([sys.executable, *(["-O"] if optimized else []), str(script)],
                                            capture_output=True, text=True)
                    if link_name:
                        self.assertNotEqual(result.returncode, 0, result.stdout)
                        self.assertIn("symlink", result.stderr)
                    else:
                        self.assertEqual(result.returncode, 0, result.stderr)


if __name__ == "__main__":
    unittest.main()
