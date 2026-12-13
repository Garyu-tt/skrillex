"""Source policy for the isolated profile14 diagnostic runtime."""
from pathlib import Path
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

    def test_standard_build_does_not_define_progress(self):
        script = (ROOT / "tools/exoboot/build_linux_direct_runtime.sh").read_text()
        standard = script.split("case \"$variant\" in", 1)[1].split("progress)", 1)[0]
        self.assertNotIn("SKR_LINUX_DIRECT_PROGRESS", standard)
        self.assertIn("progress_define=-DSKR_LINUX_DIRECT_PROGRESS=1", script)


if __name__ == "__main__":
    unittest.main()
