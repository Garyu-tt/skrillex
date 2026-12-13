"""Source policy for the isolated profile14 diagnostic runtime."""
from pathlib import Path
import os
import subprocess
import tempfile
import unittest


ROOT = Path(__file__).resolve().parents[1]


class LinuxDirectProgressSourceTest(unittest.TestCase):
    def test_progress_is_compile_gated_and_uses_only_words_88_through_95(self):
        header = (ROOT / "include/skrillex/linux_direct.h").read_text()
        runtime = (ROOT / "tools/exoboot/linux_direct_runtime.c").read_text()
        entry = (ROOT / "tools/exoboot/linux_direct_runtime.S").read_text()
        self.assertIn("SKR_LINUX_DIRECT_PROGRESS_WORD = 88", header)
        self.assertIn("SKR_LINUX_DIRECT_PROGRESS_WORDS = 8", header)
        self.assertIn("#ifdef SKR_LINUX_DIRECT_PROGRESS", runtime)
        self.assertIn("mailbox[SKR_LINUX_DIRECT_REPORT_WORDS] = 0;", runtime)
        diagnostic = entry.split("#ifdef SKR_LINUX_DIRECT_PROGRESS", 1)[1].split(
            "#endif", 1)[0]
        self.assertIn("PROGRESS_PADDING_WORD * 4", diagnostic)
        self.assertIn("PROGRESS_CLEAR_WORDS", diagnostic)

    def test_success_clears_journal_before_report_and_stop(self):
        runtime = (ROOT / "tools/exoboot/linux_direct_runtime.c").read_text()
        main = runtime.split("void linux_direct_runtime_main", 1)[1]
        clear = main.rindex("clear_progress(&progress);")
        report = main.rindex("publish_report(mailbox, &report);")
        stop = main.rindex("publish_and_clean_stop(mailbox);")
        self.assertLess(clear, report)
        self.assertLess(report, stop)

    def test_rejection_preserves_last_diagnostic_phase(self):
        runtime = (ROOT / "tools/exoboot/linux_direct_runtime.c").read_text()
        rejected = runtime.split("static void publish_rejected", 1)[1].split(
            "void linux_direct_runtime_main", 1)[0]
        self.assertNotIn("clear_progress", rejected)
        icache_failure = runtime.split(
            "SKR_LINUX_DIRECT_PROGRESS_ICACHE_FAILED", 1
        )[1].split("return;", 1)[0]
        self.assertIn("publish_rejected", icache_failure)

    def test_pre_runner_phases_are_bounded_and_icache_only(self):
        direct = (ROOT / "source/linux_direct.c").read_text()
        runtime = (ROOT / "tools/exoboot/linux_direct_runtime.c").read_text()
        self.assertIn("PROGRESS_CHUNK_BYTES = 0x00100000", direct)
        for phase in ("HASH_PROGRESS", "GUEST_ZERO_PROGRESS",
                      "KERNEL_COPY_PROGRESS", "RUNNER"):
            self.assertIn("SKR_LINUX_DIRECT_PROGRESS_" + phase, direct)
        self.assertIn('"ic iallu\\n\\tdsb sy\\n\\tisb"', runtime)
        self.assertIn("sctlr_el3", runtime)
        self.assertNotIn("ttbr", runtime.lower())
        self.assertNotIn("mair", runtime.lower())

    def test_build_variant_controls_progress_macro(self):
        script = ROOT / "tools/exoboot/build_linux_direct_runtime.sh"
        macro = "SKR_LINUX_DIRECT_PROGRESS"
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            probe = root / "compiler-probe"
            probe.write_text('#!/bin/sh\nprintf "%s\\n" "$@"\nexit 73\n')
            probe.chmod(0o755)
            for variant in (None, "standard", "progress"):
                for cppflags, inherited in (
                    ("", ""),
                    ("", f"-D{macro}=1"),
                    (f"-D{macro}=0", ""),
                    (f"-D{macro}=1", ""),
                    (f"-U{macro}", f"-D{macro}=1"),
                ):
                    with self.subTest(variant=variant, cppflags=cppflags,
                                      inherited=inherited):
                        env = dict(os.environ, CC=str(probe), CPPFLAGS=cppflags,
                                   progress_define=inherited)
                        cmd = ["sh", str(script), str(root / "out")]
                        if variant is not None:
                            cmd.append(variant)
                        result = subprocess.run(cmd, env=env, text=True,
                                                capture_output=True, timeout=10)
                        self.assertEqual(result.returncode, 73, result.stderr)
                        flags = [arg for arg in result.stdout.splitlines()
                                 if arg == f"-U{macro}" or
                                 arg == f"-D{macro}" or
                                 arg.startswith(f"-D{macro}=")]
                        macros = subprocess.run(
                            ["cc", *flags, "-E", "-dM", "-x", "c", "-"],
                            input="", text=True, capture_output=True,
                            check=True, timeout=10).stdout.splitlines()
                        definitions = [line for line in macros if
                                       line.startswith(f"#define {macro} ")]
                        expected = [f"#define {macro} 1"] if variant == "progress" else []
                        self.assertEqual(definitions, expected)


    def test_unknown_build_variant_has_no_side_effects(self):
        script = ROOT / "tools/exoboot/build_linux_direct_runtime.sh"
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            probe = root / "compiler-probe"
            marker = root / "compiler-called"
            probe.write_text('#!/bin/sh\n: > "$PROBE_MARKER"\nexit 73\n')
            probe.chmod(0o755)
            env = dict(os.environ, CC=str(probe), PROBE_MARKER=str(marker))
            for variant in ("invalid", "Progress", "--help", "standard progress"):
                with self.subTest(variant=variant):
                    out = root / "absent" / "out"
                    result = subprocess.run(
                        ["sh", str(script), str(out), variant], env=env,
                        text=True, capture_output=True, timeout=10)
                    self.assertEqual(result.returncode, 2, result.stderr)
                    self.assertIn("unknown linux-direct runtime variant: " + variant,
                                  result.stderr)
                    self.assertFalse(out.parent.exists())
                    self.assertFalse(marker.exists())
            out = root / "existing"
            out.mkdir()
            sentinel = out / "linux-direct-elf4.bin"
            sentinel.write_bytes(b"existing artifact")
            result = subprocess.run(
                ["sh", str(script), str(out), "invalid"], env=env,
                text=True, capture_output=True, timeout=10)
            self.assertEqual(result.returncode, 2, result.stderr)
            self.assertEqual(sentinel.read_bytes(), b"existing artifact")
            self.assertEqual(list(out.iterdir()), [sentinel])
            self.assertFalse(marker.exists())
            for variant in (None, "standard", "progress"):
                with self.subTest(variant=variant):
                    out = root / (variant or "default")
                    cmd = ["sh", str(script), str(out)]
                    if variant is not None:
                        cmd.append(variant)
                    result = subprocess.run(cmd, env=env, text=True,
                                            capture_output=True, timeout=10)
                    self.assertEqual(result.returncode, 73, result.stderr)
                    self.assertTrue(out.is_dir())
                    self.assertTrue(marker.is_file())
                    marker.unlink()


if __name__ == "__main__":
    unittest.main()
