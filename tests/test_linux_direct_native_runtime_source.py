"""Source policy for the isolated profile15 bare-metal native runtime."""
from pathlib import Path
import subprocess
import tempfile
import textwrap
import unittest


ROOT = Path(__file__).resolve().parents[1]


class LinuxDirectNativeRuntimeSourceTest(unittest.TestCase):
    def setUp(self):
        self.header = (ROOT / "include/skrillex/linux_direct.h").read_text()
        self.runner = (ROOT / "source/linux_direct.c").read_text()
        self.cache = (ROOT / "tools/exoboot/linux_direct_cache_mmu.c").read_text()
        self.cache_header = (
            ROOT / "tools/exoboot/linux_direct_cache_mmu.h"
        ).read_text()
        self.script = (
            ROOT / "tools/exoboot/build_linux_direct_runtime.sh"
        ).read_text()
        self.makefile = (ROOT / "Makefile").read_text()
        self.workflow = (
            ROOT / ".github/workflows/linux-direct-elf4.yml"
        ).read_text()

    def test_native_report_mode_is_distinct_and_exact(self):
        self.assertIn("SKR_LINUX_DIRECT_F_NATIVE = 1u << 9", self.header)
        self.assertIn("SKR_LINUX_DIRECT_F_NATIVE_PASS_MASK", self.header)
        self.assertIn("SKR_LINUX_DIRECT_RUN_MODE SKR_X64_RUN_NATIVE", self.runner)
        self.assertIn("SKR_LINUX_DIRECT_MODE_FLAG SKR_LINUX_DIRECT_F_NATIVE",
                      self.runner)
        self.assertIn("SKR_LINUX_DIRECT_EXPECTED_PASS_MASK", self.runner)
        self.assertIn("SKR_LINUX_DIRECT_RUN_MODE, &result", self.runner)
        self.assertNotIn("SKR_X64_RUN_REFERENCE, &result", self.runner)

    def test_native_variant_is_heapless_borrowed_and_not_reference_only(self):
        case = self.script.split("cache-native|cache-native-fixed)", 1)[1].split(";;", 1)[0]
        self.assertIn("image=linux-direct-elf4-native-v4", case)
        self.assertIn("native_define=-DSKR_LINUX_DIRECT_NATIVE=1", case)
        self.assertIn("linux_direct_cache_mmu.c", case)
        self.assertIn("aarch64_emit.c", case)
        self.assertIn("native_code.c", case)

        native = self.script.split(
            'if [ -n "${native_define:-}" ]', 1
        )[1].split("else", 1)[0]
        for define in (
            "SKR_X64_NATIVE_BORROWED=1",
            "SKR_X64_REFERENCE_BORROWED=1",
            "SKR_X64_CACHE_ENTRIES=0",
            "SKR_USIR_NO_HEAP=1",
            "SKR_BLOCK_CACHE_NO_HEAP=1",
            "SKR_NATIVE_CODE_BARE_METAL=1",
            "SKR_X64_NATIVE_EMITTER_ARENA_ALIGNMENT=0x1000u",
        ):
            self.assertIn(define, native)
        self.assertNotIn("SKR_X64_REFERENCE_ONLY", native)

    def test_fixed_cache_variant_is_explicit_and_separate(self):
        self.assertIn('fixed_cache_define=""', self.script)
        case = self.script.split("cache-native|cache-native-fixed)", 1)[1].split(";;", 1)[0]
        self.assertEqual(case.count("-DSKR_X64_NATIVE_FIXED_CACHE=1"), 1)
        branch = case.split('if [ "$variant" = cache-native-fixed ]; then', 1)[1].split("\n        fi", 1)[0]
        self.assertIn("image=linux-direct-elf4-native-fixed-cache", branch)
        self.assertIn("-DSKR_X64_NATIVE_FIXED_CACHE=1", branch)
        self.assertIn("-mno-outline-atomics", branch)
        self.assertIn("sh tests/check_x64_native_fixed_cache.sh", self.workflow)
        self.assertIn("5dc6e1601b8eec5194bca75da505f5e62eb910da811338b9c0c4f6f5642cc82f", self.workflow)

    def test_native_backend_and_mmu_share_exact_arena_geometry(self):
        self.assertIn("SKR_NATIVE_CODE_BARE_METAL_BASE=0xb0400000u",
                      self.script)
        self.assertIn("SKR_NATIVE_CODE_BARE_METAL_BYTES=0x800000u",
                      self.script)
        self.assertIn(
            "SKR_LD_CACHE_MMU_PROFILE15_NATIVE_ARENA UINT64_C(0xb0400000)",
            self.cache_header,
        )
        self.assertIn(
            "SKR_LD_CACHE_MMU_PROFILE15_NATIVE_ARENA_BYTES UINT64_C(0x00800000)",
            self.cache_header,
        )
        self.assertIn("#ifdef SKR_LINUX_DIRECT_NATIVE", self.cache)
        self.assertIn("skr_linux_direct_cache_mmu_build_profile15", self.cache)
        self.assertIn("SKR_NATIVE_CODE_BARE_METAL_BASE", self.cache)
        self.assertIn("SKR_NATIVE_CODE_BARE_METAL_BYTES", self.cache)
        self.assertIn("native backend and EL3 arena base diverged", self.cache)
        self.assertIn("native backend and EL3 arena size diverged", self.cache)

    def test_native_artifact_is_mandatory_ci_output(self):
        self.assertIn("linux-direct-runtime-native-v4", self.makefile)
        self.assertIn("linux-direct-elf4-native-v4.bin", self.makefile)
        self.assertIn("linux-direct-runtime-native-v4", self.workflow)
        self.assertIn(
            "537173a33d6d8e349a04346a0859a56e4350d7c004362de8043fcd6db87649c2",
            self.workflow,
        )
        self.assertIn(
            "SHA256SUMS.linux-direct-elf4-native-v4.txt", self.workflow
        )
        self.assertIn("build/aarch64/linux-direct-native-report", self.workflow)

    def test_prepared_optimizer_and_allocator_symbols_are_forbidden(self):
        for symbol in (
            "malloc", "calloc", "realloc", "free",
            "skr_native_code_prepare_machine",
            "skr_native_code_execute_prepared_machine",
            "skr_native_code_release",
            "skr_usir_fold_constants",
            "skr_usir_eliminate_dead_values",
        ):
            self.assertIn(symbol, self.script)
            self.assertIn(symbol, self.workflow)


    def test_inspection_tool_failure_cannot_pass(self):
        lines = self.workflow.splitlines()
        start = next(i for i, line in enumerate(lines)
                     if 'for candidate in "$elf"' in line) + 1
        end = next(i for i in range(start, len(lines))
                   if 'aarch64-linux-gnu-nm -a "$candidate"' in lines[i])
        fragment = textwrap.dedent("\n".join(lines[start:end]))
        for status, output, passed in (
            (0, "", True), (0, " U missing", False),
            (1, "", False), (1, " U missing", False),
        ):
            with self.subTest(status=status, output=output):
                result = subprocess.run(
                    ["bash", "-c", 'set -euo pipefail\n'
                     'aarch64-linux-gnu-nm() { printf "%s" "$OUTPUT"; return "$STATUS"; }\n'
                     'candidate=fixture\n' + fragment],
                    env={"PATH": "/usr/bin:/bin", "OUTPUT": output,
                         "STATUS": str(status)}, capture_output=True,
                )
                self.assertEqual(result.returncode == 0, passed, result.stderr)

    def test_pinned_hash_tool_failure_cannot_pass(self):
        lines = self.workflow.splitlines()
        cases = (
            ('"$PINNED_KERNEL"', "python3 tools/linux/make_smoke_initramfs.py",
             "a" * 64),
            ("build/linux-smoke-initramfs.cpio", "make -j2 build/linux-direct-elf4",
             "1d4f46893301bd15c214524dab0e44c33d79cf549bc0bb14711ab2224b548d40"),
            ("build/linux-direct-host-report.bin", "sh tests/check_linux_direct_native_replay.sh",
             "b79d00cf54e0c33199fae9585de0c711af7f41ddc08dafcc931a8fe61b23e64f"),
        )
        for arg, next_line, digest in cases:
            start = next(i for i, line in enumerate(lines)
                         if "sha256sum" in line and arg in line)
            end = next(i for i in range(start + 1, len(lines))
                       if next_line in lines[i])
            fragment = textwrap.dedent("\n".join(lines[start:end]))
            for status, output, passed in (
                (0, digest, True), (0, "0" * 64, False),
                (1, digest, False), (1, "", False),
            ):
                with self.subTest(arg=arg, status=status, output=output), tempfile.TemporaryDirectory() as folder:
                    root = Path(folder)
                    (root / "build").mkdir()
                    for name in ("kernel", "build/linux-smoke-initramfs.cpio",
                                 "build/linux-direct-host-report.bin"):
                        (root / name).touch()
                    result = subprocess.run(
                        ["bash", "-c", 'set -euo pipefail\n'
                         'sha256sum() { printf "%s  -\n" "$OUTPUT"; return "$STATUS"; }\n'
                         'PINNED_KERNEL=kernel\nexpected=' + digest + "\n" + fragment],
                        cwd=folder, env={"PATH": "/usr/bin:/bin", "OUTPUT": output,
                                         "STATUS": str(status)}, capture_output=True,
                    )
                    self.assertEqual(result.returncode == 0, passed, result.stderr)


if __name__ == "__main__":
    unittest.main()
