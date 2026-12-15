"""Source policy for the isolated profile15 bare-metal native runtime."""
from pathlib import Path
import os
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
        self.assertIn("2d12fcc95237fa0367f076b502cf586d37bd3f64de3abd12465e0f2f9802a077", self.workflow)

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


class LinuxDirectInspectorFailureTest(unittest.TestCase):
    def test_inspector_errors_never_publish_a_runtime_receipt(self):
        with tempfile.TemporaryDirectory() as path:
            directory = Path(path)
            stub = directory / 'tool'
            stub.write_text('''#!/bin/sh
printf '%s:%s\\n' "${0##*/}" "${1:-}" >> "$CALL_LOG"
case "${0##*/}" in
  cc) for arg do
        case "$arg" in -Map=*) printf map > "${arg#-Map=}";; esac
        last=$arg
      done
      printf elf > "$last" ;;
  nm) case "$1:$SCENARIO" in
      -u:undefined-error|-a:symbol-error) exit 7 ;;
      -u:undefined) echo ' U missing' ;;
      -a:allocator) echo '00000000 T _start'; echo '00000004 T malloc' ;;
      -a:optimizer) echo '00000000 T _start'; echo '00000004 T skr_usir_fold_constants' ;;
      -a:symbol-empty) : ;;
      -a:symbol-unknown) echo 'unrecognized output' ;;
      -a:symbol-local) echo '00000000 t _start' ;;
      -a:symbol-offset) echo '00000004 T _start' ;;
      -a:*) echo '00000000 T _start' ;;
      -n:entry-error) echo '00000000 T _start'; exit 7 ;;
      -n:bad-entry) echo '00000004 T _start' ;;
      -n:local-entry) echo '00000000 t _start' ;;
      -n:local-decoy) printf '%s\\n' '00000000 t _start' '00000004 T _start' ;;
      -n:*) echo '00000000 T _start' ;;
    esac ;;
  readelf) case "$1:$SCENARIO" in
      -hW:header-error) echo '  Class: ELF64'; echo "  Data: 2's complement, little endian"; echo '  Type: EXEC (Executable file)'; echo '  Machine: AArch64'; echo '  Entry point address: 0x0'; exit 7 ;;
      -hW:header-missing) echo '  Class: ELF64'; echo "  Data: 2's complement, little endian"; echo '  Machine: AArch64' ;;
      -hW:header-machine) echo '  Class: ELF64'; echo "  Data: 2's complement, little endian"; echo '  Machine: Advanced Micro Devices X86-64'; echo '  Entry point address: 0x0' ;;
      -hW:header-machine-missing) echo '  Entry point address: 0x0' ;;
      -hW:header-nonzero) echo '  Class: ELF64'; echo "  Data: 2's complement, little endian"; echo '  Machine: AArch64'; echo '  Entry point address: 0x4' ;;
      -hW:header-class) echo '  Class: ELF32'; echo "  Data: 2's complement, little endian"; echo '  Type: EXEC (Executable file)'; echo '  Machine: AArch64'; echo '  Entry point address: 0x0' ;;
      -hW:header-class-missing) echo "  Data: 2's complement, little endian"; echo '  Type: EXEC (Executable file)'; echo '  Machine: AArch64'; echo '  Entry point address: 0x0' ;;
      -hW:header-data) echo '  Class: ELF64'; echo "  Data: 2's complement, big endian"; echo '  Type: EXEC (Executable file)'; echo '  Machine: AArch64'; echo '  Entry point address: 0x0' ;;
      -hW:header-data-missing) echo '  Class: ELF64'; echo '  Type: EXEC (Executable file)'; echo '  Machine: AArch64'; echo '  Entry point address: 0x0' ;;
      -hW:header-type) echo '  Class: ELF64'; echo "  Data: 2's complement, little endian"; echo '  Type: REL (Relocatable file)'; echo '  Machine: AArch64'; echo '  Entry point address: 0x0' ;;
      -hW:header-type-dyn) echo '  Class: ELF64'; echo "  Data: 2's complement, little endian"; echo '  Type: DYN (Shared object file)'; echo '  Machine: AArch64'; echo '  Entry point address: 0x0' ;;
      -hW:header-type-suffix) echo '  Class: ELF64'; echo "  Data: 2's complement, little endian"; echo '  Type: EXEC (Executable file) trailing'; echo '  Machine: AArch64'; echo '  Entry point address: 0x0' ;;
      -hW:header-type-prefix) echo '  Class: ELF64'; echo "  Data: 2's complement, little endian"; echo '  Type: XEXEC (Executable file)'; echo '  Machine: AArch64'; echo '  Entry point address: 0x0' ;;
      -hW:header-type-description) echo '  Class: ELF64'; echo "  Data: 2's complement, little endian"; echo '  Type: EXEC (Shared object file)'; echo '  Machine: AArch64'; echo '  Entry point address: 0x0' ;;
      -hW:header-type-missing) echo '  Class: ELF64'; echo "  Data: 2's complement, little endian"; echo '  Machine: AArch64'; echo '  Entry point address: 0x0' ;;
      -hW:*) echo '  Class: ELF64'; echo "  Data: 2's complement, little endian"; echo '  Type: EXEC (Executable file)'; echo '  Machine: AArch64'; echo '  Entry point address: 0x0' ;;
      -rW:relocation-error) exit 7 ;;
      -rW:relocation) echo 'R_AARCH64_ABS64' ;;
      -rW:relocation-unknown) echo 'unrecognized: 123' ;;
      -rW:relocation-relr) echo '3 offsets' ;;
      -rW:relocation-empty) : ;;
      -rW:relocation-mixed) echo 'There are no relocations in this file.'; echo 'Relocation section' ;;
      -rW:*) echo 'There are no relocations in this file.' ;;
    esac ;;
  objcopy) for last do :; done; dd if=/dev/zero of="$last" bs=2097152 count=1 2>/dev/null ;;
esac
''', encoding='utf-8')
            stub.chmod(0o700)
            log = directory / 'calls'
            env = {**os.environ, 'CPPFLAGS': '', 'CALL_LOG': str(log)}
            stages = ['nm:-u', 'nm:-a', 'nm:-n', 'readelf:-hW', 'readelf:-rW', 'objcopy:-O']
            stop_after = {'undefined-error': 1, 'undefined': 1,
                          'symbol-error': 2, 'allocator': 2, 'optimizer': 2,
                          'symbol-empty': 2, 'symbol-unknown': 2,
                          'symbol-local': 2, 'symbol-offset': 2,
                          'entry-error': 3, 'bad-entry': 3,
                          'local-entry': 3, 'local-decoy': 3,
                          'header-error': 4, 'header-missing': 4, 'header-nonzero': 4,
                          'header-machine': 4, 'header-machine-missing': 4,
                          'header-class': 4, 'header-class-missing': 4,
                          'header-data': 4, 'header-data-missing': 4,
                          'header-type': 4, 'header-type-dyn': 4, 'header-type-missing': 4,
                          'header-type-suffix': 4, 'header-type-prefix': 4, 'header-type-description': 4,
                          'relocation-error': 5, 'relocation': 5,
                          'relocation-unknown': 5, 'relocation-relr': 5,
                          'relocation-empty': 5, 'relocation-mixed': 5, 'valid': 6}
            for name in ('cc', 'nm', 'readelf', 'objcopy'):
                tool = directory / name
                tool.symlink_to(stub)
                env[name.upper()] = str(tool)
            for scenario in ('undefined-error', 'symbol-error', 'entry-error',
                             'relocation-error', 'undefined', 'allocator',
                             'optimizer', 'symbol-empty', 'symbol-unknown',
                             'symbol-local', 'symbol-offset', 'bad-entry', 'local-entry', 'local-decoy',
                             'header-error', 'header-missing', 'header-nonzero',
                             'header-machine', 'header-machine-missing',
                             'header-class', 'header-class-missing', 'header-data',
                             'header-data-missing', 'header-type', 'header-type-dyn', 'header-type-missing',
                             'header-type-suffix', 'header-type-prefix', 'header-type-description',
                             'relocation', 'relocation-unknown', 'relocation-relr',
                             'relocation-empty', 'relocation-mixed', 'valid'):
                with self.subTest(scenario=scenario):
                    out = directory / scenario
                    previous = {}
                    if scenario in ('allocator', 'optimizer') or scenario.startswith(('header-type', 'relocation', 'symbol-')):
                        out.mkdir()
                        for name in ('linux-direct-elf4.elf', 'linux-direct-elf4.map',
                                     'linux-direct-elf4.bin', 'SHA256SUMS.linux-direct.txt'):
                            artifact = out / name
                            artifact.write_bytes(('previous ' + name).encode('ascii'))
                            previous[artifact] = (artifact.read_bytes(), artifact.stat().st_ino)
                    log.write_text('')
                    result = subprocess.run(
                        ['sh', str(ROOT / 'tools/exoboot/build_linux_direct_runtime.sh'), str(out)],
                        env={**env, 'SCENARIO': scenario}, capture_output=True,
                        text=True, timeout=20, check=False)
                    calls = log.read_text().splitlines()
                    self.assertTrue(calls and calls[0].startswith('cc:'), calls)
                    self.assertEqual(calls[1:], stages[:stop_after[scenario]])
                    raw = out / 'linux-direct-elf4.bin'
                    receipt = out / 'SHA256SUMS.linux-direct.txt'
                    if scenario == 'valid':
                        self.assertEqual(result.returncode, 0, result.stderr)
                        self.assertEqual(raw.stat().st_size, 2097152)
                        self.assertTrue(receipt.is_file())
                    else:
                        self.assertNotEqual(result.returncode, 0, result.stdout)
                        if previous:
                            for artifact, (data, inode) in previous.items():
                                self.assertEqual(artifact.read_bytes(), data)
                                self.assertEqual(artifact.stat().st_ino, inode)
                            self.assertEqual(set(out.iterdir()), set(previous))
                        else:
                            self.assertFalse(raw.exists())
                            self.assertFalse(receipt.exists())
                        self.assertNotIn('image-sha256 ', result.stdout)
                        if scenario == 'allocator':
                            self.assertIn('retained an allocator or hosted-libc symbol', result.stderr)
                        if scenario == 'optimizer':
                            self.assertIn('retained a prepared or optimizer symbol', result.stderr)
                        if scenario in ('symbol-empty', 'symbol-unknown', 'symbol-local', 'symbol-offset'):
                            self.assertIn('lacks complete symbol evidence', result.stderr)
                        if scenario in ('header-class', 'header-class-missing'):
                            self.assertIn('ELF class is not ELF64', result.stderr)
                        if scenario in ('header-data', 'header-data-missing'):
                            self.assertIn('ELF data encoding is not little endian', result.stderr)
                        if scenario.startswith('header-type'):
                            self.assertIn('ELF type is not executable', result.stderr)


class LinuxDirectSourceArgvTest(unittest.TestCase):
    def test_native_paths_are_separate_compiler_arguments(self):
        with tempfile.TemporaryDirectory() as path:
            directory = Path(path)
            repo = directory / 'checkout, [with space]'
            script = repo / 'tools/exoboot/build_linux_direct_runtime.sh'
            script.parent.mkdir(parents=True)
            script.write_bytes((ROOT / 'tools/exoboot/build_linux_direct_runtime.sh').read_bytes())
            stub = directory / 'cc'
            stub.write_text('''#!/bin/sh
printf '%s\\n' "$@" > "$ARG_LOG"
exit 73
''', encoding='utf-8')
            stub.chmod(0o700)
            log = directory / 'args'
            for variant in ('standard', 'progress', 'cache-mmu', 'cache-native',
                            'cache-native-fixed'):
                with self.subTest(variant=variant):
                    result = subprocess.run(
                        ['sh', str(script), str(directory / 'out, [with space]'), variant],
                        env={**os.environ, 'CC': str(stub), 'CPPFLAGS': '',
                             'ARG_LOG': str(log)}, capture_output=True,
                        text=True, timeout=10, check=False)
                    self.assertEqual(result.returncode, 73, result.stderr)
                    args = log.read_text().splitlines()
                    expected = [str(repo / 'source' / name) for name in
                                ('aarch64_emit.c', 'native_code.c')]
                    actual = [arg for arg in args if arg.endswith(
                        ('/aarch64_emit.c', '/native_code.c'))]
                    self.assertEqual(actual, expected if variant.startswith('cache-native') else [])
                    self.assertIn(str(repo / 'source/usir.c'), args)
                    self.assertIn(str(repo / 'source/block_cache.c'), args)
                    maps = [arg for arg in args if arg.startswith('-Map=')]
                    self.assertEqual(len(maps), 1, args)
                    map_path = Path(maps[0].removeprefix('-Map='))
                    self.assertEqual(map_path.parent.parent, directory / 'out, [with space]')
                    self.assertEqual(args[args.index(maps[0])-1], '-Xlinker')
                    script_arg = str(repo / 'tools/exoboot/linux_direct_runtime.ld')
                    index = args.index(script_arg)
                    self.assertEqual(args[index-3:index], ['-Xlinker', '-T', '-Xlinker'])


class LinuxDirectVariantEnvironmentTest(unittest.TestCase):
    def test_private_variant_state_does_not_leak_from_environment(self):
        with tempfile.TemporaryDirectory() as path:
            directory = Path(path)
            compiler = directory / 'cc'
            compiler.write_text('#!/bin/sh\nprintf "%s\\n" "$@"\nexit 73\n')
            compiler.chmod(0o700)
            env = {**os.environ, 'CC': str(compiler), 'CPPFLAGS': '',
                   'progress_define': '-DUNEXPECTED_PROGRESS',
                   'cache_mmu_define': '-DUNEXPECTED_MMU',
                   'native_define': '-DUNEXPECTED_NATIVE',
                   'cache_mmu_source': str(directory / 'unexpected.c'),
                   'fixed_cache_define': '-DUNEXPECTED_FIXED'}
            for variant in ('standard', 'progress', 'cache-mmu',
                            'cache-native', 'cache-native-fixed'):
                with self.subTest(variant=variant):
                    result = subprocess.run(
                        ['sh', str(ROOT / 'tools/exoboot/build_linux_direct_runtime.sh'),
                         str(directory / 'out'), variant],
                        env=env, capture_output=True, text=True, timeout=10)
                    self.assertEqual(result.returncode, 73, result.stderr)
                    args = result.stdout.splitlines()
                    self.assertFalse(any('UNEXPECTED_' in a or 'unexpected.c' in a for a in args), args)
                    native = variant.startswith('cache-native')
                    mmu = variant.startswith('cache-')
                    self.assertEqual('-DSKR_LINUX_DIRECT_NATIVE=1' in args, native)
                    self.assertEqual('-DSKR_X64_REFERENCE_ONLY=1' in args, not native)
                    self.assertEqual('-DSKR_LINUX_DIRECT_CACHE_MMU=1' in args, mmu)
                    self.assertEqual('-DSKR_LINUX_DIRECT_PROGRESS=1' in args, variant != 'standard')
                    self.assertEqual('-DSKR_X64_NATIVE_FIXED_CACHE=1' in args, variant == 'cache-native-fixed')
                    self.assertEqual(str(ROOT / 'tools/exoboot/linux_direct_cache_mmu.c') in args, mmu)



class LinuxDirectCompilerFlagsTest(unittest.TestCase):
    def test_cppflags_are_split_without_pathname_expansion(self):
        with tempfile.TemporaryDirectory() as path:
            directory = Path(path)
            compiler = directory / 'cc'
            compiler.write_text('#!/bin/sh\nprintf "%s\\n" "$@"\nexit 73\n')
            compiler.chmod(0o700)
            for name in ('-DSTAR=unexpected', '-DCHOICE=A', '-DQUESTION=X'):
                (directory / name).touch()
            flags = ['-DSTAR=*', '-DCHOICE=[AB]', '-DQUESTION=?', '-DPLAIN=7']
            env = {**os.environ, 'CC': str(compiler), 'CPPFLAGS': ' '.join(flags)}
            for variant in ('standard', 'progress', 'cache-mmu',
                            'cache-native', 'cache-native-fixed'):
                with self.subTest(variant=variant):
                    result = subprocess.run(
                        ['sh', str(ROOT / 'tools/exoboot/build_linux_direct_runtime.sh'),
                         str(directory / 'out'), variant],
                        cwd=directory, env=env, capture_output=True,
                        text=True, timeout=10, check=False)
                    self.assertEqual(result.returncode, 73, result.stderr)
                    args = result.stdout.splitlines()
                    self.assertEqual(args[:len(flags)], flags)
                    self.assertIn('-DSKR_X64_CACHE_ENTRIES=0', args)
                    self.assertEqual('-DSKR_X64_NATIVE_FIXED_CACHE=1' in args,
                                     variant == 'cache-native-fixed')
                    self.assertEqual('-mno-outline-atomics' in args,
                                     variant == 'cache-native-fixed')


class LinuxDirectFreshArtifactsTest(unittest.TestCase):
    def test_fresh(self):
        from hashlib import sha256
        with tempfile.TemporaryDirectory() as path:
            directory = Path(path)
            stub = directory / 'tool'
            stub.write_text('''#!/bin/sh
case "${0##*/}" in
  cc) [ "$SCENARIO" != missing-elf ] || exit 0
      for arg do
        case "$arg" in -Map=*) printf map > "${arg#-Map=}";; esac
        last=$arg
      done
      printf fresh > "$last"
      if [ "$SCENARIO" = empty-elf ]; then
        : > "$last"
      elif [ "$SCENARIO" = empty-map ]; then
        : > "${last%.elf}.map"
      elif [ "$SCENARIO" = linked-elf ]; then
        rm "$last"; ln -s "$TARGET" "$last"
      elif [ "$SCENARIO" = linked-map ]; then
        rm "${last%.elf}.map"; ln -s "$TARGET" "${last%.elf}.map"
      elif [ "$SCENARIO" = hardlinked-elf ]; then
        rm "$last"; ln "$TARGET" "$last"
      elif [ "$SCENARIO" = hardlinked-map ]; then
        rm "${last%.elf}.map"; ln "$TARGET" "${last%.elf}.map"
      fi ;;
  nm) case "$1" in -a|-n) echo '00000000 T _start' ;; esac ;;
  readelf) case "$1" in
      -hW) echo '  Class: ELF64'; echo "  Data: 2's complement, little endian"; echo '  Type: EXEC (Executable file)'; echo '  Machine: AArch64'; echo '  Entry point address: 0x0' ;;
      -rW) echo 'There are no relocations in this file.' ;;
    esac ;;
  objcopy) [ "$SCENARIO" != missing-bin ] || exit 0
      for last do :; done
      case "$SCENARIO" in
        late-empty-elf|late-empty-map)
          if [ "$SCENARIO" = late-empty-elf ]; then : > "$3"; else : > "${3%.elf}.map"; fi
          dd if=/dev/zero of="$last" bs=2097152 count=1 2>/dev/null ;;
        undersize) dd if=/dev/zero of="$last" bs=1 count=0 seek=2097151 2>/dev/null ;;
        oversize) dd if=/dev/zero of="$last" bs=1 count=0 seek=2097153 2>/dev/null ;;
        huge-bin) dd if=/dev/zero of="$last" bs=1 count=0 seek=134217728 2>/dev/null ;;
        linked-bin) ln -s "$TARGET" "$last" ;;
        hardlinked-bin) ln "$TARGET" "$last" ;;
        fifo-bin) mkfifo "$last" ;;
        staged-receipt-link|staged-receipt-file|staged-receipt-fifo)
          dd if=/dev/zero of="$last" bs=2097152 count=1 2>/dev/null
          receipt="$(dirname "$last")/SHA256SUMS.linux-direct.txt"
          case "$SCENARIO" in
            staged-receipt-link) ln -s "$TARGET" "$receipt" ;;
            staged-receipt-file) printf stale > "$receipt" ;;
            staged-receipt-fifo) mkfifo "$receipt" ;;
          esac ;;
        *) dd if=/dev/zero of="$last" bs=2097152 count=1 2>/dev/null ;;
      esac ;;
esac
''')
            stub.chmod(0o700)
            env = {**os.environ, 'CPPFLAGS': ''}
            for name in ('cc', 'nm', 'readelf', 'objcopy'):
                tool = directory / name
                tool.symlink_to(stub)
                env[name.upper()] = str(tool)
            out = directory / 'output [with space]'
            out.mkdir()
            image = 'linux-direct-elf4'
            old = {image+'.elf': b'previous elf', image+'.map': b'previous map',
                   image+'.bin': b'X'*2097152, 'SHA256SUMS.linux-direct.txt': b'previous receipt'}
            target = directory / 'external-target'
            target.write_bytes(b'Z'*2097152)
            env['TARGET'] = str(target)
            for scenario in ('missing-elf', 'empty-elf', 'empty-map', 'late-empty-elf', 'late-empty-map', 'missing-bin', 'undersize', 'oversize', 'huge-bin',
                             'linked-elf', 'linked-map', 'linked-bin', 'fifo-bin',
                             'hardlinked-elf', 'hardlinked-map', 'hardlinked-bin',
                             'staged-receipt-link', 'staged-receipt-file', 'staged-receipt-fifo',
                             'blocked-receipt', 'valid'):
                with self.subTest(scenario=scenario):
                    for name, data in old.items():
                        (out/name).write_bytes(data)
                    receipt = out/'SHA256SUMS.linux-direct.txt'
                    if scenario == 'blocked-receipt':
                        receipt.unlink()
                        receipt.mkdir()
                    result = subprocess.run(
                        ['sh', str(ROOT/'tools/exoboot/build_linux_direct_runtime.sh'), str(out)],
                        env={**env, 'SCENARIO': scenario}, capture_output=True, text=True, timeout=15)
                    if scenario == 'valid':
                        self.assertEqual(result.returncode, 0, result.stderr)
                        raw = (out/(image+'.bin')).read_bytes()
                        self.assertEqual(raw, b'\0'*2097152)
                        self.assertIn(sha256(raw).hexdigest(),
                                      (out/'SHA256SUMS.linux-direct.txt').read_text())
                    else:
                        self.assertNotEqual(result.returncode, 0, result.stdout)
                        if scenario in ('empty-elf', 'empty-map'):
                            self.assertIn('compiler produced empty ELF or map file', result.stderr)
                        if scenario in ('late-empty-elf', 'late-empty-map'):
                            self.assertIn('empty staged runtime artifact', result.stderr)
                        if scenario in ('linked-elf', 'linked-map'):
                            self.assertIn('compiler did not produce fresh ELF and map files', result.stderr)
                        if scenario in ('missing-bin', 'linked-bin', 'fifo-bin'):
                            self.assertIn('objcopy did not produce a fresh regular binary', result.stderr)
                        if scenario.startswith('hardlinked-'):
                            self.assertIn('nonexclusive staged runtime artifact', result.stderr)
                        if scenario.startswith('staged-receipt-'):
                            self.assertIn('staged runtime receipt already exists', result.stderr)
                        if scenario == 'undersize':
                            self.assertIn('raw runtime is 2097151 bytes', result.stderr)
                        if scenario in ('oversize', 'huge-bin'):
                            self.assertIn('raw runtime exceeds exact 2 MiB slot', result.stderr)
                        for name, data in old.items():
                            if scenario == 'blocked-receipt' and out/name == receipt:
                                self.assertTrue(receipt.is_dir())
                                self.assertIn('nonregular runtime publication destination', result.stderr)
                            else:
                                self.assertEqual((out/name).read_bytes(), data)
                        if scenario == 'blocked-receipt':
                            receipt.rmdir()
                            receipt.write_bytes(old[receipt.name])
                    self.assertEqual(set(p.name for p in out.iterdir()), set(old))
                    self.assertEqual(target.read_bytes(), b'Z'*2097152)
                    self.assertEqual(target.stat().st_nlink, 1)


class LinuxDirectMissingMapTest(unittest.TestCase):
    def test_missing_map_preserves_every_variant_and_allows_retry(self):
        from hashlib import sha256
        with tempfile.TemporaryDirectory() as path:
            directory = Path(path)
            stub = directory / 'tool'
            stub.write_text('''#!/bin/sh
case "${0##*/}" in
  cc) for arg do
        case "$arg" in -Map=*)
          if [ "$SCENARIO" = valid ]; then printf map > "${arg#-Map=}"; fi;;
        esac
        last=$arg
      done
      printf elf > "$last" ;;
  nm) case "$1" in -a|-n) echo '00000000 T _start' ;; esac ;;
  readelf) case "$1" in
      -hW) echo '  Class: ELF64'; echo "  Data: 2's complement, little endian"; echo '  Type: EXEC (Executable file)'; echo '  Machine: AArch64'; echo '  Entry point address: 0x0' ;;
      -rW) echo 'There are no relocations in this file.' ;;
    esac ;;
  objcopy) for last do :; done
      dd if=/dev/zero of="$last" bs=2097152 count=1 2>/dev/null ;;
esac
''')
            stub.chmod(0o700)
            env = {**os.environ, 'CPPFLAGS': ''}
            for name in ('cc', 'nm', 'readelf', 'objcopy'):
                tool = directory / name
                tool.symlink_to(stub)
                env[name.upper()] = str(tool)
            for variant, image in (
                ('standard', 'linux-direct-elf4'),
                ('progress', 'linux-direct-elf4-progress'),
                ('cache-mmu', 'linux-direct-elf4-cache-v3'),
                ('cache-native', 'linux-direct-elf4-native-v4'),
                ('cache-native-fixed', 'linux-direct-elf4-native-fixed-cache'),
            ):
                with self.subTest(variant=variant):
                    out = directory / variant
                    out.mkdir()
                    receipt = ('SHA256SUMS.linux-direct.txt' if variant == 'standard'
                               else f'SHA256SUMS.{image}.txt')
                    old = {image+'.elf': b'old elf', image+'.map': b'old map',
                           image+'.bin': b'old bin', receipt: b'old receipt'}
                    for name, data in old.items():
                        (out/name).write_bytes(data)
                    def run(scenario):
                        return subprocess.run(
                            ['sh', str(ROOT/'tools/exoboot/build_linux_direct_runtime.sh'),
                             str(out), variant], env={**env, 'SCENARIO': scenario},
                            capture_output=True, text=True, timeout=15)
                    failed = run('missing-map')
                    self.assertNotEqual(failed.returncode, 0, failed.stdout)
                    self.assertIn('compiler did not produce fresh ELF and map files', failed.stderr)
                    self.assertEqual({p.name: p.read_bytes() for p in out.iterdir()}, old)
                    valid = run('valid')
                    self.assertEqual(valid.returncode, 0, valid.stderr)
                    raw = b'\0'*2097152
                    prefix = '' if variant == 'standard' else f'variant {variant}\n'
                    expected = {image+'.elf': b'elf', image+'.map': b'map', image+'.bin': raw,
                                receipt: (f'{prefix}image-bytes {len(raw)}\n'
                                          f'image-sha256 {sha256(raw).hexdigest()}\n').encode('ascii')}
                    self.assertEqual({p.name: p.read_bytes() for p in out.iterdir()}, expected)



class LinuxDirectRelativeOutputTest(unittest.TestCase):
    def test_relative_output_names_starting_with_dash_are_literal(self):
        from hashlib import sha256
        with tempfile.TemporaryDirectory() as path:
            directory = Path(path)
            stub = directory / 'tool'
            stub.write_text('''#!/bin/sh
case "${0##*/}" in
  cc) for arg do
        case "$arg" in -Map=*) printf map > "${arg#-Map=}";; esac
        last=$arg
      done
      printf elf > "$last" ;;
  nm) case "$1" in -a|-n) echo '00000000 T _start' ;; esac ;;
  readelf) case "$1" in
      -hW) echo '  Class: ELF64'; echo "  Data: 2's complement, little endian"; echo '  Type: EXEC (Executable file)'; echo '  Machine: AArch64'; echo '  Entry point address: 0x0' ;;
      -rW) echo 'There are no relocations in this file.' ;;
    esac ;;
  objcopy) for last do :; done
      dd if=/dev/zero of="$last" bs=2097152 count=1 2>/dev/null ;;
esac
''')
            stub.chmod(0o700)
            env = {**os.environ, 'CPPFLAGS': ''}
            for name in ('cc', 'nm', 'readelf', 'objcopy'):
                tool = directory / name
                tool.symlink_to(stub)
                env[name.upper()] = str(tool)
            for variant, image in (
                ('standard', 'linux-direct-elf4'),
                ('progress', 'linux-direct-elf4-progress'),
                ('cache-mmu', 'linux-direct-elf4-cache-v3'),
                ('cache-native', 'linux-direct-elf4-native-v4'),
                ('cache-native-fixed', 'linux-direct-elf4-native-fixed-cache'),
            ):
                for name in ('-output [literal]', 'output [literal]'):
                    with self.subTest(variant=variant, name=name):
                        relative = f'{name} {variant}'
                        result = subprocess.run(
                            ['sh', str(ROOT/'tools/exoboot/build_linux_direct_runtime.sh'),
                             relative, variant], cwd=directory, env=env,
                            capture_output=True, text=True, timeout=15)
                        self.assertEqual(result.returncode, 0, result.stderr)
                        raw = b'\0'*2097152
                        receipt = ('SHA256SUMS.linux-direct.txt' if variant == 'standard'
                                   else f'SHA256SUMS.{image}.txt')
                        prefix = '' if variant == 'standard' else f'variant {variant}\n'
                        expected = {image+'.elf': b'elf', image+'.map': b'map', image+'.bin': raw,
                                    receipt: (f'{prefix}image-bytes {len(raw)}\n'
                                              f'image-sha256 {sha256(raw).hexdigest()}\n').encode('ascii')}
                        self.assertEqual({p.name: p.read_bytes() for p in (directory/relative).iterdir()}, expected)


if __name__ == "__main__":
    unittest.main()
