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


    @unittest.skipUnless(os.name == "posix", "POSIX shell regression")
    def test_builder_ignores_inherited_internal_variant_inputs(self):
        with tempfile.TemporaryDirectory() as tmp:
            dir_path = Path(tmp)
            compiler = dir_path / "fake-cc"
            compiler.write_text('#!/bin/sh\nprintf "%s\\n" "$@"\nexit 99\n')
            compiler.chmod(0o700)
            dirty = {
                "progress_define": "-DSTALE_PROGRESS",
                "cache_mmu_define": "-DSTALE_MMU",
                "native_define": "-DSTALE_NATIVE",
                "cache_mmu_source": "/stale/cache_mmu.c",
                "native_sources": "/stale/native.c",
                "fixed_cache_define": "-DSTALE_FIXED",
            }
            clean = {k: v for k, v in os.environ.items() if k not in dirty}
            clean.update(CC=str(compiler), CPPFLAGS="-DSKR_TEST_CALLER_FLAG=1")
            for variant in ("standard", "progress", "cache-mmu", "cache-native",
                            "cache-native-fixed", "cache-native-profile",
                            "cache-native-live", "cache-native-timed"):
                with self.subTest(variant=variant):
                    command = ["sh", str(ROOT / "tools/exoboot/build_linux_direct_runtime.sh"),
                               str(dir_path / "out"), variant]
                    plain = subprocess.run(command, env=clean, capture_output=True,
                                           text=True, check=False)
                    inherited = subprocess.run(
                        command, env={**clean, **dirty}, capture_output=True,
                        text=True, check=False,
                    )
                    self.assertEqual(plain.returncode, 99, plain.stderr)
                    self.assertEqual(inherited.returncode, 99, inherited.stderr)
                    self.assertIn("-DSKR_TEST_CALLER_FLAG=1", plain.stdout.splitlines())
                    self.assertEqual(inherited.stdout.splitlines(), plain.stdout.splitlines())

    def test_binary_inspection_rejects_failed_and_partial_tools(self):
        # Exercise the actual inspector commands without cross-compilation.
        block = self.script.split('undefined=$(', 1)[1].split(
            '"$objcopy" -O binary', 1
        )[0]
        block = 'undefined=$(' + block + '\nprintf "accepted\\n"\n'
        stub = """#!/bin/sh
case "$1" in
-u) [ "$CASE" != undefined ] || echo ' U missing'
    [ "$CASE" != fail-u ] || exit 9;;
-a) case "$CASE" in
    allocator) echo '000 T malloc';;
    optimizer) echo '000 T skr_usir_fold_constants';;
    fail-a) exit 9;;
    partial-a) echo '000 T harmless'; exit 9;;
    esac;;
-n) case "$CASE" in
    bad-entry) echo '100 T _start';;
    partial-n) echo '000 T _start'; exit 9;;
    fail-n) exit 9;;
    *) echo '000 T _start';;
    esac;;
-rW) case "$CASE" in
    relocation) echo R_AARCH64_ABS64;;
    fail-r) exit 9;;
    partial-r) echo 'partial innocuous output'; exit 9;;
    esac;;
esac
exit 0
"""
        cases = (
            "clean", "undefined", "fail-u", "allocator", "optimizer",
            "fail-a", "partial-a", "bad-entry", "partial-n", "fail-n",
            "relocation", "fail-r", "partial-r",
            "grep-allocator", "grep-optimizer", "grep-relocation",
        )
        with tempfile.TemporaryDirectory() as directory:
            inspector = Path(directory) / "inspect tool"
            inspector.write_text(stub, encoding="utf-8")
            inspector.chmod(0o755)
            grep = Path(directory) / "grep"
            grep.write_text("""#!/bin/sh
case "$CASE:$2" in
    grep-allocator:*malloc*|grep-optimizer:*skr_usir*|grep-relocation:*R_AARCH64_*) exit 2;;
esac
exec "$REAL_GREP" "$@"
""", encoding="utf-8")
            grep.chmod(0o755)
            real_grep = shutil.which("grep")
            self.assertIsNotNone(real_grep)
            for case in cases:
                with self.subTest(case=case):
                    env = dict(os.environ, CASE=case, nm=str(inspector),
                               readelf=str(inspector), out=directory,
                               image="test", REAL_GREP=real_grep,
                               PATH=directory + os.pathsep + os.environ["PATH"])
                    result = subprocess.run(
                        ["sh", "-ec", block], env=env,
                        capture_output=True, text=True, timeout=5,
                    )
                    if case == "clean":
                        self.assertEqual(result.returncode, 0, result.stderr)
                        self.assertIn("accepted", result.stdout)
                    else:
                        self.assertNotEqual(result.returncode, 0)
                        self.assertNotIn("accepted", result.stdout)

    @unittest.skipUnless(os.name == "posix", "POSIX shell regression")
    def test_builder_preserves_source_paths_with_spaces(self):
        # Compare the actual compiler argv in two relocated checkout roots.
        with tempfile.TemporaryDirectory() as tmp:
            directory = Path(tmp)
            compiler = directory / "fake-cc"
            compiler.write_text('#!/bin/sh\nprintf "%s\\n" "$@"\nexit 99\n')
            compiler.chmod(0o700)
            env = dict(os.environ, CC=str(compiler), CPPFLAGS="-DSKR_TEST_CALLER_FLAG=1")
            roots = [directory / "repo", directory / "repo [x] with spaces"]
            relative = Path("tools/exoboot/build_linux_direct_runtime.sh")
            for root in roots:
                script = root / relative
                script.parent.mkdir(parents=True)
                shutil.copyfile(ROOT / relative, script)
            for variant in ("standard", "progress", "cache-mmu", "cache-native",
                            "cache-native-fixed", "cache-native-profile",
                            "cache-native-live", "cache-native-timed"):
                with self.subTest(variant=variant):
                    normalized = []
                    for root in roots:
                        result = subprocess.run(
                            ["sh", str(root / relative), str(directory / "out"), variant],
                            env=env, capture_output=True, text=True, timeout=5,
                        )
                        self.assertEqual(result.returncode, 99, result.stderr)
                        args = result.stdout.splitlines()
                        self.assertIn("-DSKR_TEST_CALLER_FLAG=1", args)
                        for name in ("aarch64_emit.c", "native_code.c"):
                            expected = str(root / "source" / name)
                            self.assertEqual(args.count(expected), int(variant.startswith("cache-native")))
                        normalized.append([arg.replace(str(root), "<repo>") for arg in args])
                    self.assertEqual(normalized[0], normalized[1])


    def test_unknown_variant_refuses_before_touching_output(self):
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            compiler = root / "fake-cc"
            compiler.write_text('#!/bin/sh\nprintf "compiler invoked\\n"\nexit 99\n',
                                encoding="ascii")
            compiler.chmod(0o700)
            env = {**os.environ, "CC": str(compiler), "CPPFLAGS": ""}
            script = ROOT / "tools/exoboot/build_linux_direct_runtime.sh"
            for index, variant in enumerate(("unknown", "cache-native-fixed-typo",
                                             "STANDARD", " ")):
                for kind in ("missing", "existing", "file"):
                    with self.subTest(variant=variant, kind=kind):
                        out = root / f"{index}-{kind}" / "target"
                        if kind == "existing":
                            out.mkdir(parents=True)
                            (out / "sentinel").write_bytes(b"keep")
                        elif kind == "file":
                            out.parent.mkdir(parents=True)
                            out.write_bytes(b"keep")
                        result = subprocess.run(
                            ["sh", str(script), str(out), variant],
                            env=env, capture_output=True, text=True, timeout=10,
                        )
                        self.assertEqual(result.returncode, 2, result.stderr)
                        self.assertIn("unknown linux-direct runtime variant:",
                                      result.stderr)
                        self.assertEqual(result.stdout, "")
                        if kind == "missing":
                            self.assertFalse(out.parent.exists())
                        elif kind == "existing":
                            self.assertEqual(list(out.iterdir()), [out / "sentinel"])
                            self.assertEqual((out / "sentinel").read_bytes(), b"keep")
                        else:
                            self.assertEqual(out.read_bytes(), b"keep")


    @unittest.skipUnless(shutil.which("bash"), "Bash workflow regression")
    def test_terminal_and_live_pins_apply_before_artifact_upload(self):
        terminal = "bfb110761c61edf4eecc09a7b470040e9e8704d3c3967026eb0de6009142e493"
        live = "1d6529f6ab67fa009cf55bf983806748eee04e61ff5a29a63809a91f0e39c530"
        cases = (
            ("Build distinct instrumented runtime candidate", "bytes=", "profile",
             "native-profile", "cache-native-profile", terminal),
            ("Build separate live-boundary telemetry candidate", "live_image=", "live",
             "native-live", "cache-native-live", live),
        )
        stub = """set -euo pipefail
stat() { printf '2097152\n'; }
sha256sum() {
 case "$1" in
  build/profile/*) printf '%s  %s\n' "$PROFILE" "$1";;
  build/live/*) printf '%s  %s\n' "$LIVE" "$1";;
  *) return 8;;
 esac
}
"""
        for step, start, folder, basename, variant, pin in cases:
            upload = self.workflow.split(step, 1)[1]
            block = start + upload.split("          " + start, 1)[1].split("      - uses:", 1)[0]
            for label, digest in (("pinned", pin), ("other", "a" * 64)):
                with self.subTest(variant=variant, case=label), tempfile.TemporaryDirectory() as root:
                    target = Path(root) / "build" / folder
                    target.mkdir(parents=True)
                    (target / f"SHA256SUMS.linux-direct-elf4-{basename}.txt").write_text(
                        f"variant {variant}\nimage-bytes 2097152\nimage-sha256 {digest}\n",
                        encoding="ascii",
                    )
                    env = dict(os.environ, PROFILE=digest if folder == "profile" else terminal,
                               LIVE=digest if folder == "live" else live)
                    result = subprocess.run(
                        ["bash", "-c", stub + block + '\nprintf "upload-ready\\n"\n'],
                        cwd=root, env=env, capture_output=True, text=True, timeout=5,
                    )
                    self.assertEqual(result.returncode == 0, label == "pinned",
                                     result.stdout + result.stderr)
                    self.assertEqual("upload-ready" in result.stdout, label == "pinned")

    @unittest.skipUnless(shutil.which("bash"), "Bash workflow regression")
    def test_timed_candidate_must_match_exoboot_pin(self):
        # Execute the actual post-build workflow block with synthetic inspector results.
        block = self.workflow.split("Build distinct timed native candidate", 1)[1]
        block = 'timed_image=' + block.split('          timed_image=', 1)[1].split('      - uses:', 1)[0]
        fixed = "2d12fcc95237fa0367f076b502cf586d37bd3f64de3abd12465e0f2f9802a077"
        native_v4 = "537173a33d6d8e349a04346a0859a56e4350d7c004362de8043fcd6db87649c2"
        live = "1d6529f6ab67fa009cf55bf983806748eee04e61ff5a29a63809a91f0e39c530"
        terminal = "bfb110761c61edf4eecc09a7b470040e9e8704d3c3967026eb0de6009142e493"
        timed = "ec7f392411fddfecade3e280ab75f665ffefd5aad5cb470e05c3f2c9406cd62c"
        stub = r'''set -eu
stat() {
 printf '%s\n' "$BYTES"
 if [ "$CASE" = fail-stat ]; then return 9; fi
}
sha256sum() {
 case "$1" in
  *native-timed.bin) printf '%s  %s\n' "$TIMED" "$1"; if [ "$CASE" = fail-timed ]; then return 9; fi;;
  *native-live.bin) printf '%s  %s\n' "$LIVE" "$1"; if [ "$CASE" = fail-live ]; then return 9; fi;;
  *native-profile.bin) printf '%s  %s\n' "$TERMINAL" "$1"; if [ "$CASE" = fail-terminal ]; then return 9; fi;;
  *) return 8;;
 esac
}
'''
        cases = (
            ("pinned", timed, "2097152", True, True),
            ("wrong-valid", "a" * 64, "2097152", True, False),
            ("fixed", fixed, "2097152", True, False),
            ("native-v4", native_v4, "2097152", True, False),
            ("live", live, "2097152", True, False),
            ("terminal", terminal, "2097152", True, False),
            ("malformed", "xyz", "2097152", True, False),
            ("size", timed, "2097151", True, False),
            ("manifest", timed, "2097152", False, False),
        )
        # Correct-looking partial output must not mask a nonzero tool status.
        cases += tuple((case, timed, "2097152", True, False) for case in
                       ("fail-stat", "fail-timed", "fail-live", "fail-terminal",
                        "wrong-live", "wrong-terminal"))
        for name, digest, size, manifest, expected in cases:
            with self.subTest(case=name), tempfile.TemporaryDirectory() as root:
                target = Path(root) / "build/timed"
                target.mkdir(parents=True)
                manifest_digest = digest if manifest else "b" * 64
                (target / "SHA256SUMS.linux-direct-elf4-native-timed.txt").write_bytes(
                    f"variant cache-native-timed\nimage-bytes {size}\nimage-sha256 {manifest_digest}\n".encode("ascii")
                )
                env = dict(os.environ, CASE=name, BYTES=size, TIMED=digest,
                           LIVE="c" * 64 if name == "wrong-live" else live,
                           TERMINAL="d" * 64 if name == "wrong-terminal" else terminal)
                result = subprocess.run(["bash", "-c", stub + block], cwd=root, env=env,
                                        capture_output=True, text=True, timeout=5)
                self.assertEqual(result.returncode == 0, expected, result.stdout + result.stderr)
                self.assertEqual("image-sha256 " in result.stdout, expected)


    @unittest.skipUnless(shutil.which("bash"), "Bash workflow regression")
    def test_workflow_binary_inspection_fails_closed(self):
        # Execute the actual workflow checks, separately from builder checks.
        start = self.workflow.index('undefined=$(aarch64-linux-gnu-nm -u "$candidate")')
        end = self.workflow.index('aarch64-linux-gnu-readelf -hW "$candidate"', start)
        block = self.workflow[start:end]
        stub = r'''set -euo pipefail
candidate='test image.elf'
aarch64-linux-gnu-nm() {
 case "$1:$CASE" in
  -u:undefined) echo ' U missing';;
  -u:fail-u|-a:fail-a) return 9;;
  -a:partial-a) echo '000 T harmless'; return 9;;
  -a:hosted) echo '000 T malloc';;
  -a:optimizer) echo '000 T skr_usir_fold_constants';;
  -a:forbidden:*|-a:allowed:*) printf '000 T %s\n' "${CASE#*:}";;
  -a:large) for ((i=0;i<20000;i++)); do echo '000 T harmless'; done; echo '000 T malloc';;
 esac
}
aarch64-linux-gnu-readelf() {
 case "$CASE" in
  relocation) echo 'R_AARCH64_ABS64';;
  fail-r) return 9;;
  partial-r) echo 'partial output'; return 9;;
 esac
}
grep() {
 case "$CASE:$2" in
  grep-symbol:*malloc*|grep-relocation:*R_AARCH64_*) return 2;;
 esac
 command grep "$@"
}
'''
        cases = ("clean", "undefined", "fail-u", "hosted", "optimizer",
                 "fail-a", "partial-a", "relocation", "fail-r", "partial-r",
                 "grep-symbol", "grep-relocation", "large")
        forbidden = (
            "malloc", "calloc", "realloc", "free", "printf", "fprintf", "abort",
            "skr_native_code_prepare_machine", "skr_native_code_execute_prepared_machine",
            "skr_native_code_release", "skr_usir_fold_constants", "skr_usir_eliminate_dead_values",
        )
        cases += tuple("forbidden:" + symbol for symbol in forbidden)
        cases += tuple("allowed:" + name for symbol in forbidden
                       for name in ("local_" + symbol, symbol + "_local"))
        for case in cases:
            with self.subTest(case=case):
                result = subprocess.run(
                    ["bash", "-c", stub + block + '\nprintf "accepted\\n"\n'],
                    env=dict(os.environ, CASE=case), capture_output=True,
                    text=True, timeout=10,
                )
                expected = case == "clean" or case.startswith("allowed:")
                self.assertEqual(result.returncode == 0, expected,
                                 result.stdout + result.stderr)
                self.assertEqual("accepted" in result.stdout, expected)



    @unittest.skipUnless(shutil.which("bash"), "Bash workflow regression")
    def test_legacy_runtime_manifests_are_exact(self):
        # Exercise the actual workflow gates, not a second implementation.
        cases = (
            ("standard", "standard_sha", "build/linux-direct-runtime/SHA256SUMS.linux-direct.txt",
             "70cfe0f3896bd819ea04165d2196bbe4f6db4b926559a72d920ac00c20a1511f",
             "progress_elf="),
            ("progress", "progress_sha", "build/linux-direct-runtime-progress/SHA256SUMS.linux-direct-elf4-progress.txt",
             'test "$progress_sha" != "$standard_sha"', "cache_elf="),
            ("cache-mmu", "cache_sha", "build/linux-direct-runtime-cache-v3/SHA256SUMS.linux-direct-elf4-cache-v3.txt",
             'test "$cache_sha" != "$progress_sha"', "native_elf="),
            ("cache-native", "native_sha", "build/linux-direct-runtime-native-v4/SHA256SUMS.linux-direct-elf4-native-v4.txt",
             'test "$native_sha" != "$cache_sha"', "for candidate "),
        )
        digest = "a" * 64
        for variant, variable, path, start, end in cases:
            block = self.workflow.split(start + "\n", 1)[1].split("          " + end, 1)[0]
            prefix = "" if variant == "standard" else f"variant {variant}\n"
            valid = prefix + f"image-bytes 2097152\nimage-sha256 {digest}\n"
            wrong_variant = ("variant progress\n" if variant == "standard" else "variant wrong\n" + prefix) + valid[len(prefix):]
            payloads = (
                ("valid", valid),
                ("wrong-size", valid.replace("2097152", "1")),
                ("missing-size", valid.replace("image-bytes 2097152\n", "")),
                ("duplicate-digest", valid + "image-sha256 " + "b" * 64 + "\n"),
                ("wrong-variant", wrong_variant),
                ("extra-line", valid + "extra\n"),
                ("missing-digest", prefix + "image-bytes 2097152\n"),
                ("missing-file", None),
                ("no-final-newline", valid.rstrip("\n")),
            )
            for label, payload in payloads:
                with self.subTest(variant=variant, case=label), tempfile.TemporaryDirectory() as root:
                    target = Path(root) / path
                    target.parent.mkdir(parents=True)
                    if payload is not None:
                        target.write_bytes(payload.encode("ascii"))
                    env = dict(os.environ, bytes="2097152", **{variable: digest})
                    result = subprocess.run(
                        ["bash", "-euo", "pipefail", "-c", block], cwd=root,
                        env=env, capture_output=True, text=True, timeout=5,
                    )
                    self.assertEqual(result.returncode == 0, label == "valid",
                                     result.stdout + result.stderr)


if __name__ == "__main__":
    unittest.main()
