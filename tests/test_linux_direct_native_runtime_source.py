"""Source policy for the isolated profile15 bare-metal native runtime."""
from pathlib import Path
import os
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



    def test_native_source_paths_survive_whitespace_and_glob_characters(self):
        import os
        import shutil
        import subprocess
        import tempfile

        with tempfile.TemporaryDirectory() as tmp:
            directory = Path(tmp)
            compiler = directory / "fake-cc"
            compiler.write_text('#!/bin/sh\nprintf "%s\\n" "$@"\nexit 99\n')
            compiler.chmod(0o700)
            for name in ("plain", "checkout with spaces", "checkout [literal]"):
                root = directory / name
                script = root / "tools/exoboot/build_linux_direct_runtime.sh"
                script.parent.mkdir(parents=True)
                shutil.copyfile(ROOT / "tools/exoboot/build_linux_direct_runtime.sh", script)
                env = {**os.environ, "CC": str(compiler), "CPPFLAGS": "",
                       "native_emit_source": "unexpected-emitter.c",
                       "native_code_source": "unexpected-native.c"}
                for variant in ("standard", "progress", "cache-mmu",
                                "cache-native", "cache-native-fixed"):
                    with self.subTest(name=name, variant=variant):
                        result = subprocess.run(
                            ["sh", str(script), str(directory / "out"), variant],
                            env=env, capture_output=True, text=True, check=False,
                        )
                        self.assertEqual(result.returncode, 99, result.stderr)
                        native = variant in ("cache-native", "cache-native-fixed")
                        flags = result.stdout.splitlines()
                        for source in ("aarch64_emit.c", "native_code.c"):
                            self.assertEqual(flags.count(str(root / "source" / source)),
                                             int(native), flags)
                        self.assertFalse(any("unexpected-" in flag for flag in flags))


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


    def test_fixed_cache_flag_comes_only_from_explicit_variant(self):
        if "cache-native|cache-native-fixed)" not in self.script:
            self.skipTest("this builder has no fixed-cache variant")
        with tempfile.TemporaryDirectory() as path:
            directory = Path(path)
            compiler = directory / "fake-cc"
            compiler.write_text('#!/bin/sh\nprintf "%s\\n" "$@"\nexit 99\n')
            compiler.chmod(0o700)
            env = {**os.environ, "CC": str(compiler), "CPPFLAGS": "",
                   "fixed_cache_define": "-DSKR_X64_NATIVE_FIXED_CACHE=1"}
            for variant, name, fixed in (
                ("standard", "linux-direct-elf4", False),
                ("progress", "linux-direct-elf4-progress", False),
                ("cache-mmu", "linux-direct-elf4-cache-v3", False),
                ("cache-native", "linux-direct-elf4-native-v4", False),
                ("cache-native-fixed", "linux-direct-elf4-native-fixed-cache", True),
            ):
                with self.subTest(variant=variant):
                    out = directory / variant
                    result = subprocess.run(
                        ["sh", str(ROOT / "tools/exoboot/build_linux_direct_runtime.sh"),
                         str(out), variant],
                        env=env, capture_output=True, text=True, check=False,
                    )
                    self.assertEqual(result.returncode, 99, result.stderr)
                    flags = result.stdout.splitlines()
                    self.assertEqual("-DSKR_X64_NATIVE_FIXED_CACHE=1" in flags, fixed)
                    self.assertIn(str(out / (name + ".elf")), flags)
                    self.assertEqual("-DSKR_LINUX_DIRECT_PROGRESS=1" in flags,
                                     variant != "standard")
                    self.assertEqual("-DSKR_LINUX_DIRECT_CACHE_MMU=1" in flags,
                                     variant in ("cache-mmu", "cache-native",
                                                 "cache-native-fixed"))


@unittest.skipUnless(os.name == "posix" and shutil.which("sh")
                     and shutil.which("python3"), "requires POSIX shell and python3")
class LinuxDirectBuilderReceiptTest(unittest.TestCase):
    def test_exact_slot_and_variant_receipts(self):
        from hashlib import sha256

        variants = (
            ("standard", "linux-direct-elf4"),
            ("progress", "linux-direct-elf4-progress"),
            ("cache-mmu", "linux-direct-elf4-cache-v3"),
            ("cache-native", "linux-direct-elf4-native-v4"),
            ("cache-native-fixed", "linux-direct-elf4-native-fixed-cache"),
        )
        slot = 2 * 1024 * 1024
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            # The real builder runs throughout; only the cross-toolchain is stubbed.
            scripts = {
                "cc": '#!/bin/sh\nexit 0\n',
                "nm": '#!/bin/sh\nif [ "$1" = -n ]; then echo "0 T _start"; fi\n',
                "readelf": '#!/bin/sh\nexit 0\n',
                "objcopy": '#!/usr/bin/env python3\nimport os, sys\n'
                           'from pathlib import Path\n'
                           'Path(sys.argv[-1]).write_bytes(b"\\xa5" * int(os.environ["TEST_SLOT_BYTES"]))\n',
            }
            env = {**os.environ, "CPPFLAGS": ""}
            for name, script in scripts.items():
                tool = root / name
                tool.write_text(script, encoding="ascii")
                tool.chmod(0o700)
                env[name.upper()] = str(tool)
            digest = sha256(b"\xa5" * slot).hexdigest()
            for variant, image in variants:
                for size in (0, slot - 1, slot, slot + 1):
                    with self.subTest(variant=variant, size=size):
                        out = root / f"{variant} {size}"
                        result = subprocess.run(
                            ["sh", str(ROOT / "tools/exoboot/build_linux_direct_runtime.sh"),
                             str(out), variant], env={**env, "TEST_SLOT_BYTES": str(size)},
                            capture_output=True, text=True, timeout=10,
                        )
                        receipt = "SHA256SUMS.linux-direct.txt" if variant == "standard" else f"SHA256SUMS.{image}.txt"
                        self.assertEqual((out / f"{image}.bin").stat().st_size, size)
                        if size != slot:
                            self.assertNotEqual(result.returncode, 0, result.stdout)
                            self.assertIn("exact 2 MiB slot is required", result.stderr)
                            self.assertEqual(list(out.glob("SHA256SUMS*")), [])
                            self.assertNotIn("image-sha256", result.stdout)
                        else:
                            self.assertEqual(result.returncode, 0, result.stderr)
                            prefix = "" if variant == "standard" else f"variant {variant}\n"
                            expected = f"image-bytes {slot}\nimage-sha256 {digest}\n"
                            self.assertEqual(result.stdout, expected)
                            self.assertEqual((out / receipt).read_bytes(), (prefix + expected).encode("ascii"))
                            self.assertEqual(list(out.glob("SHA256SUMS*")), [out / receipt])

if __name__ == "__main__":
    unittest.main()
