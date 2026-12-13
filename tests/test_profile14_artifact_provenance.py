# SPDX-License-Identifier: GPL-2.0-or-later
"""Synthetic CLI regression: hashes alone do not establish profile-14 provenance."""
import hashlib
from pathlib import Path
import subprocess
import sys
import tempfile
import unittest
import zipfile

VERIFIER = Path(__file__).resolve().parents[1] / "tools/linux/verify_profile14_artifact.py"
SOURCE = "a" * 40
RUN = "123"
ATTEMPT = "2"


def digest(data):
    return hashlib.sha256(data).hexdigest()


def receipt(outcome):
    return (f"source_commit={SOURCE}\nworkflow_run={RUN}\nrun_attempt={ATTEMPT}\n"
            "compiler=fixture-compiler\nqualification=host-and-aarch64-diagnostics-only\n"
            f"pinned_kernel_replay={outcome}\n").encode("utf-8")


def make_archive(path, info):
    image = bytes(2 * 1024 * 1024)
    members = {
        "linux-direct-elf4.bin": image,
        "linux-direct-elf4.elf": b"synthetic elf",
        "linux-direct-elf4.map": b"synthetic map",
        "SHA256SUMS.linux-direct.txt": f"image-bytes {len(image)}\nimage-sha256 {digest(image)}\n".encode("ascii"),
        "BUILD_INFO.txt": info,
    }
    manifest = "".join(f"{digest(data)}  {name}\n" for name, data in members.items())
    with zipfile.ZipFile(path, "w", compression=zipfile.ZIP_DEFLATED) as archive:
        for name, data in members.items():
            archive.writestr(name, data)
        archive.writestr("SHA256SUMS.artifact", manifest)


class Profile14ProvenanceTests(unittest.TestCase):
    def test_receipt_contract_even_when_all_digests_match(self):
        good = receipt("not-run-kernel-unavailable")
        bad = {
            "source": (good.replace(SOURCE.encode(), b"b" * 40), "receipt provenance mismatch"),
            "run": (good.replace(b"workflow_run=123", b"workflow_run=124"), "receipt provenance mismatch"),
            "attempt": (good.replace(b"run_attempt=2", b"run_attempt=1"), "receipt provenance mismatch"),
            "duplicate": (good + b"run_attempt=2\n", "receipt provenance mismatch"),
            "missing newline": (good[:-1], "receipt provenance mismatch"),
            "empty compiler": (good.replace(b"compiler=fixture-compiler", b"compiler="), "invalid compiler or qualification"),
            "wrong qualification": (good.replace(b"host-and-aarch64-diagnostics-only", b"hardware-qualified"), "invalid compiler or qualification"),
            "unknown replay": (receipt("skipped"), "invalid replay outcome"),
            "empty replay": (receipt(""), "invalid replay outcome"),
            "invalid utf8": (good.replace(b"fixture-compiler", b"\xff"), "codec can't decode"),
            "oversized receipt": (good.replace(b"fixture-compiler", b"x" * 4096), "oversized receipt or manifest"),
        }
        with tempfile.TemporaryDirectory() as directory:
            path = Path(directory) / "fixture.zip"
            for label, info, diagnostic in [
                ("not-run", good, None),
                ("passed", receipt("passed"), None),
                *((name, data, message) for name, (data, message) in bad.items()),
            ]:
                with self.subTest(case=label):
                    make_archive(path, info)
                    original = path.read_bytes()
                    result = subprocess.run(
                        [sys.executable, str(VERIFIER), str(path), "--archive-sha", digest(original),
                         "--source", SOURCE, "--run", RUN, "--attempt", ATTEMPT],
                        capture_output=True, text=True, timeout=20,
                    )
                    self.assertEqual(path.read_bytes(), original)
                    self.assertEqual(list(Path(directory).iterdir()), [path])
                    if diagnostic is None:
                        self.assertEqual(result.returncode, 0, result.stderr)
                        self.assertEqual(result.stderr, "")
                        self.assertIn(info.decode().splitlines()[-1], result.stdout)
                    else:
                        self.assertEqual(result.returncode, 2, result.stderr)
                        self.assertEqual(result.stdout, "")
                        self.assertIn("Profile 14 artifact refused:", result.stderr)
                        self.assertIn(diagnostic, result.stderr)
                        self.assertNotIn("Traceback", result.stderr)


if __name__ == "__main__":
    unittest.main()
