"""Source policy for the isolated profile15 bare-metal native runtime."""
from pathlib import Path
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
        self.assertIn("e6ea461eec4d78ca1ed28bc595e6c9141cf415bd9a17d95ee44b125865a01bb4", self.workflow)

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



    def test_variant_ignores_inherited_internal_builder_state(self):
        import os
        import subprocess
        import tempfile

        polluted = {
            "progress_define": "-DSKR_LINUX_DIRECT_PROGRESS=1",
            "cache_mmu_define": "-DSKR_LINUX_DIRECT_CACHE_MMU=1",
            "native_define": "-DSKR_LINUX_DIRECT_NATIVE=1",
            "cache_mmu_source": "unexpected-cache.c",
            "native_sources": "unexpected-native.c",
            "fixed_cache_define": "-DSKR_X64_NATIVE_FIXED_CACHE=1",
        }
        with tempfile.TemporaryDirectory() as path:
            directory = Path(path)
            compiler = directory / "fake-cc"
            compiler.write_text('#!/bin/sh\nprintf "%s\\n" "$@"\nexit 99\n')
            compiler.chmod(0o700)
            for dirty in (False, True):
                env = {k: v for k, v in os.environ.items() if k not in polluted}
                env.update(CC=str(compiler), CPPFLAGS="")
                if dirty:
                    env.update(polluted)
                for variant in ("standard", "progress", "cache-mmu",
                                "cache-native", "cache-native-fixed"):
                    with self.subTest(dirty=dirty, variant=variant):
                        result = subprocess.run(
                            ["sh", str(ROOT / "tools/exoboot/build_linux_direct_runtime.sh"),
                             str(directory / variant), variant],
                            env=env, capture_output=True, text=True, check=False,
                        )
                        self.assertEqual(result.returncode, 99, result.stderr)
                        flags = result.stdout.splitlines()
                        native = variant in ("cache-native", "cache-native-fixed")
                        cache = native or variant == "cache-mmu"
                        for flag, expected in (
                            ("-DSKR_LINUX_DIRECT_PROGRESS=1", variant != "standard"),
                            ("-DSKR_LINUX_DIRECT_CACHE_MMU=1", cache),
                            ("-DSKR_LINUX_DIRECT_NATIVE=1", native),
                            ("-DSKR_X64_REFERENCE_ONLY=1", not native),
                            ("-DSKR_X64_NATIVE_BORROWED=1", native),
                            ("-DSKR_X64_NATIVE_FIXED_CACHE=1", variant == "cache-native-fixed"),
                            (str(ROOT / "tools/exoboot/linux_direct_cache_mmu.c"), cache),
                            (str(ROOT / "source/aarch64_emit.c"), native),
                            (str(ROOT / "source/native_code.c"), native),
                        ):
                            self.assertEqual(flag in flags, expected, flag)
                        self.assertFalse(any("unexpected-" in flag for flag in flags))


class LinuxDirectRuntimeInspectionTest(unittest.TestCase):
    def test_inspection_errors_cannot_produce_binary_or_receipt(self):
        import os
        import subprocess
        import tempfile

        stub = '''#!/usr/bin/env python3
import os
from pathlib import Path
import sys
name = Path(sys.argv[0]).name
mode = os.environ["INSPECTION_CASE"]
if name == "cc":
    Path(sys.argv[-1]).write_bytes(b"stub ELF")
elif name == "nm":
    if sys.argv[1] == "-a":
        if mode == "symbols-error":
            sys.exit(7)
        if mode == "forbidden-symbol":
            print("00000000 T malloc")
        if mode == "optimizer-symbol":
            print("00000000 T skr_usir_fold_constants")
    elif sys.argv[1] == "-n":
        print("00000000 T _start")
        if mode == "entry-error":
            sys.exit(7)
elif name == "readelf":
    if mode == "relocation-error":
        sys.exit(7)
    if mode == "relocation-present":
        print("R_AARCH64_ABS64")
elif name == "objcopy":
    Path(sys.argv[-1]).write_bytes(bytes(0x200000))
'''
        with tempfile.TemporaryDirectory() as tmp:
            directory = Path(tmp)
            env = {**os.environ, "CPPFLAGS": ""}
            for name in ("cc", "nm", "readelf", "objcopy"):
                tool = directory / name
                tool.write_text(stub, encoding="utf-8")
                tool.chmod(0o700)
                env[name.upper()] = str(tool)
            for mode in ("clean", "symbols-error", "entry-error",
                         "relocation-error", "forbidden-symbol",
                         "optimizer-symbol", "relocation-present"):
                with self.subTest(mode=mode):
                    out = directory / mode
                    result = subprocess.run(
                        ["sh", str(ROOT / "tools/exoboot/build_linux_direct_runtime.sh"),
                         str(out), "standard"],
                        env={**env, "INSPECTION_CASE": mode},
                        capture_output=True, text=True, check=False,
                    )
                    binary = out / "linux-direct-elf4.bin"
                    receipt = out / "SHA256SUMS.linux-direct.txt"
                    if mode == "clean":
                        self.assertEqual(result.returncode, 0, result.stderr)
                        self.assertEqual(binary.stat().st_size, 0x200000)
                        self.assertTrue(receipt.is_file())
                    else:
                        self.assertNotEqual(result.returncode, 0, result.stdout)
                        self.assertFalse(binary.exists())
                        self.assertFalse(receipt.exists())


if __name__ == "__main__":
    unittest.main()
