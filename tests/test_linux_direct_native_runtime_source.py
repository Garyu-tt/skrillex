"""Source policy for the isolated profile15 bare-metal native runtime."""
from pathlib import Path
import subprocess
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
        case = self.script.split("cache-native|cache-native-fixed|cache-native-profile)", 1)[1].split(";;", 1)[0]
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
        case = self.script.split("cache-native|cache-native-fixed|cache-native-profile)", 1)[1].split(";;", 1)[0]
        self.assertEqual(case.count("-DSKR_X64_NATIVE_FIXED_CACHE=1"), 1)
        branch = case.split('if [ "$variant" = cache-native-fixed ] || [ "$variant" = cache-native-profile ]; then', 1)[1].split("\n        fi", 1)[0]
        self.assertIn("image=linux-direct-elf4-native-fixed-cache", branch)
        self.assertIn("-DSKR_X64_NATIVE_FIXED_CACHE=1", branch)
        self.assertIn("-mno-outline-atomics", branch)
        self.assertIn("sh tests/check_x64_native_fixed_cache.sh", self.workflow)
        self.assertIn("2d12fcc95237fa0367f076b502cf586d37bd3f64de3abd12465e0f2f9802a077", self.workflow)

    def test_profile_variant_is_explicit_and_terminal_extension_is_separate(self):
        case = self.script.split("cache-native|cache-native-fixed|cache-native-profile)", 1)[1].split(";;", 1)[0]
        profile = case.split('if [ "$variant" = cache-native-profile ]; then', 1)[1].split("\n        fi", 1)[0]
        self.assertEqual(case.count("-DSKR_X64_NATIVE_PROFILE=1"), 1)
        self.assertIn("image=linux-direct-elf4-native-profile", profile)
        self.assertIn("-DSKR_X64_NATIVE_PROFILE=1", profile)
        self.assertIn("SKR_LD_PROFILE_OFFSET 0x400u", self.header)
        self.assertIn("SKR_LD_PROFILE_WORDS 40u", self.header)
        self.assertIn("SKR_LINUX_DIRECT_STOP_WORD = 136", self.header)
        runtime = (ROOT / "tools/exoboot/linux_direct_runtime.c").read_text()
        self.assertLess(runtime.rindex("publish_profile(mailbox"), runtime.rindex("publish_and_clean_stop(mailbox)"))
        self.assertIn("!skr_linux_direct_report_passed(report)", runtime)
        self.assertIn("native-profile-unqualified", self.workflow)

    def test_profile_candidate_inspection_fails_closed(self):
        step = self.workflow.split(
            "      - name: Build distinct instrumented runtime candidate\n", 1
        )[1].split("\n      - ", 1)[0]
        body = textwrap.dedent(step.split("        run: |\n", 1)[1])
        stubs = r'''
sh() { [[ "$1" == tools/exoboot/build_linux_direct_runtime.sh && "$mode" != build_fail ]]; }
stat() {
  case "$mode" in
    wrong_size) echo 2097151;;
    stat_fail) echo 2097152; return 7;;
    *) echo 2097152;;
  esac
}
sha256sum() {
  case "$mode" in
    same) echo '2d12fcc95237fa0367f076b502cf586d37bd3f64de3abd12465e0f2f9802a077  image';;
    malformed) echo 'not-a-digest  image';;
    empty) :;;
    uppercase) printf '%064d  image\n' 0 | tr 0 A;;
    short) echo '1234  image';;
    fail) printf '%064d  image\n' 1; return 9;;
    *) printf '%064d  image\n' 1;;
  esac
}
'''
        for mode in ("valid", "same", "wrong_size", "stat_fail", "malformed",
                     "empty", "uppercase", "short", "fail", "build_fail"):
            with self.subTest(mode=mode):
                result = subprocess.run(
                    ["bash", "--noprofile", "--norc", "-c",
                     "mode=$1\n" + stubs + "\n" + body, "profile-test", mode],
                    capture_output=True, text=True, timeout=10,
                )
                self.assertEqual(result.returncode == 0, mode == "valid",
                                 result.stdout + result.stderr)
                if mode == "valid":
                    self.assertEqual(result.stdout, "0" * 63 + "1  image\n")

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


if __name__ == "__main__":
    unittest.main()
