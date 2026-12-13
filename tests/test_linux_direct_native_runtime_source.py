"""Source policy for the isolated profile15 bare-metal native runtime."""
from pathlib import Path
import os
import re
import shutil
import subprocess
import tempfile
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
        case_header = re.search(
            r"(?m)^[ \t]*cache-native(?:\|cache-native-fixed)?\)[ \t]*$",
            self.script,
        )
        self.assertIsNotNone(case_header, "missing cache-native builder arm")
        case = self.script[case_header.end():].split(";;", 1)[0]
        self.assertIn("image=linux-direct-elf4-native-v4", case)
        self.assertIn("native_define=-DSKR_LINUX_DIRECT_NATIVE=1", case)
        self.assertIn("linux_direct_cache_mmu.c", case)
        self.assertIn("aarch64_emit.c", case)
        self.assertIn("native_code.c", case)
        if "cache-native-fixed" in case_header.group():
            fixed = re.search(
                r'if \[ "\$variant" = cache-native-fixed \]; then(.*?)\n[ \t]*fi[ \t]*(?=\n|$)',
                case, re.DOTALL,
            )
            self.assertIsNotNone(fixed, "fixed cache must be explicitly selected")
            self.assertIn("image=linux-direct-elf4-native-fixed-cache", fixed[1])
            self.assertIn("SKR_X64_NATIVE_FIXED_CACHE=1", fixed[1])
            self.assertNotIn("SKR_X64_NATIVE_FIXED_CACHE=1", case[:fixed.start()])
            self.assertNotIn("SKR_X64_NATIVE_FIXED_CACHE=1", case[fixed.end():])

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


    @unittest.skipUnless(os.name == "posix" and shutil.which("sh")
                         and shutil.which("grep"), "requires POSIX shell")
    def test_native_builder_rejects_inspection_tool_failures(self):
        # Execute the actual checked-in inspection section, not a reimplementation.
        start = self.script.index('undefined=$("$nm"')
        end = self.script.index('"$objcopy"', start)
        inspection = self.script[start:end]
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            nm = root / "nm"
            nm.write_text("""#!/bin/sh
case "$1" in
-u) [ "$MODE" != nm_u_error ] || exit 7
    if [ "$MODE" = undefined ]; then echo ' U foo'; fi ;;
-a) case "$MODE" in
      allocator) echo '0 T malloc';;
      optimizer) echo '0 T skr_usir_fold_constants';;
      similar) echo '0 T free_other';;
      nm_a_error) exit 7;;
      nm_a_partial) echo '0 T allowed'; exit 7;;
    esac ;;
-n) case "$MODE" in
      missing_entry) echo '1 T _start';;
      nm_n_error) echo '0 T _start'; exit 7;;
      *) echo '0 T _start';;
    esac ;;
esac
""", encoding="ascii")
            readelf = root / "readelf"
            readelf.write_text("""#!/bin/sh
case "$MODE" in
  relocation) echo 'R_AARCH64_ABS64';;
  readelf_error) exit 8;;
  readelf_partial) echo 'There are no relocations'; exit 8;;
esac
""", encoding="ascii")
            for tool in (nm, readelf):
                tool.chmod(0o700)
            for mode in ("good", "similar", "undefined", "allocator",
                         "optimizer", "missing_entry", "relocation",
                         "nm_u_error", "nm_a_error", "nm_a_partial",
                         "nm_n_error", "readelf_error", "readelf_partial"):
                with self.subTest(mode=mode):
                    env = {**os.environ, "MODE": mode, "nm": str(nm),
                           "readelf": str(readelf), "out": directory,
                           "image": "sample"}
                    result = subprocess.run(
                        ["sh", "-ec", inspection + "\necho INSPECTION_OK"],
                        env=env, capture_output=True, text=True, timeout=10,
                    )
                    if mode in ("good", "similar"):
                        self.assertEqual(result.returncode, 0, result.stderr)
                        self.assertIn("INSPECTION_OK", result.stdout)
                    else:
                        self.assertNotEqual(result.returncode, 0, result.stdout)
                        self.assertNotIn("INSPECTION_OK", result.stdout)


if __name__ == "__main__":
    unittest.main()
