"""Host-only regression of the witness wrapper, not Ubuntu execution.

Use a synthetic repository and substitute its commit pin in a temporary copy.
Run: python3 test_reproduce_init.py
"""
import hashlib
import os
from pathlib import Path
import subprocess
import tempfile
import unittest

WRAPPER = Path(__file__).with_name("reproduce-init.sh")
PIN = "aa5d3d7818b006df47593e1ffb6346739e8af259"
REPLAY = "#!/bin/sh\nprintf 'SKRILLEX_INIT_OK\\n'\nprintf 'trace\\n' >&2\nexit 3\n"


class ReproduceInitTest(unittest.TestCase):
    def test_fresh_build_and_failure_cleanup(self):
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            src, inputs = root / "source", root / "inputs"
            src.mkdir(); inputs.mkdir()
            (src / "evidence").mkdir()
            for name in ("bzImage", "initramfs.gz"):
                (inputs / name).write_bytes(name.encode())
            snapshot = root / "snapshot"
            snapshot.write_bytes(b"synthetic snapshot")
            digest = lambda p: hashlib.sha256(p.read_bytes()).hexdigest()
            (src / "evidence/INPUT-SHA256SUMS").write_text("".join(
                f"{digest(inputs / name)}  {name}\n" for name in ("bzImage", "initramfs.gz")))
            (src / "evidence/CHECKPOINT-SHA256SUMS").write_text(f"{digest(snapshot)}  snapshot\n")
            (src / "evidence/serial.log").write_text("SKRILLEX_INIT_OK\n")
            (src / "evidence/replay.log").write_text("trace\n")
            (src / "verify_init_witness.py").write_text("# synthetic verifier\n")
            (src / "replay.sh").write_text(REPLAY)
            (src / "Makefile").write_text(
                "$(BUILD_DIR)/linux-replay: replay.sh\n"
                "\ttest \"$$FAIL_BUILD\" != 1\n"
                "\tprintf 'fresh-build\\n'\n"
                "\tcp $< $@\n\tchmod +x $@\n")
            (src / ".gitignore").write_text("diagnostic-build/\n")
            def git(*args):
                return subprocess.check_output(["git", "-C", str(src), *args], text=True)
            git("init", "-q"); git("add", ".")
            git("-c", "user.name=Fixture", "-c", "user.email=fixture@example.invalid", "commit", "-qm", "fixture")
            wrapper = root / "wrapper.sh"
            original = WRAPPER.read_text()
            self.assertEqual(original.count(PIN), 1)
            wrapper.write_text(original.replace(PIN, git("rev-parse", "HEAD").strip()))
            stale = src / "diagnostic-build/linux-replay"
            stale.parent.mkdir(); stale.write_text(REPLAY); stale.chmod(0o755)
            for mode, should_pass in (("normal", True), ("dry-run", True), ("build-error", False), ("recovery", True)):
                with self.subTest(mode=mode):
                    out = root / mode
                    env = dict(os.environ)
                    for key in ("MAKEFLAGS", "MFLAGS", "GNUMAKEFLAGS", "MAKEOVERRIDES", "FAIL_BUILD"):
                        env.pop(key, None)
                    if mode == "dry-run":
                        env["MAKEFLAGS"] = "-n"
                    if mode == "build-error":
                        env["FAIL_BUILD"] = "1"
                    result = subprocess.run(["sh", str(wrapper), str(src), str(inputs), str(snapshot), str(out)],
                                            env=env, capture_output=True, text=True, timeout=30)
                    self.assertEqual(result.returncode == 0, should_pass, result.stderr)
                    self.assertEqual(list(src.glob(".witness-build.*")), [])
                    self.assertEqual(stale.read_text(), REPLAY)
                    if should_pass:
                        self.assertIn("\nfresh-build\n", (out / "build.log").read_text())
                        self.assertEqual((out / "serial.log").read_text(), "SKRILLEX_INIT_OK\n")
                        self.assertTrue((out / "RESULT-SHA256SUMS").is_file())
                    else:
                        self.assertFalse((out / "RESULT-SHA256SUMS").exists())


if __name__ == "__main__":
    unittest.main()
