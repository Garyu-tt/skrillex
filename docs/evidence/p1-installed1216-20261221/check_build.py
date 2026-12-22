#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Check both hosted header APIs and CLI build exclusions without linking a guest."""
import argparse
from pathlib import Path
import subprocess


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--cc', default='cc')
    args = parser.parse_args()
    count = 0

    def compile_check(unit, macros, rejection=None):
        nonlocal count
        cmd = [args.cc, '-std=c11', '-O2', '-Wall', '-Wextra', '-Wpedantic', '-Werror',
               '-fsyntax-only', '-Iinclude', '-Itools/linux', *['-D'+m for m in macros]]
        if unit.startswith('#'):
            cmd.extend(['-x', 'c', '-'])
            source = unit
        else:
            cmd.append(unit)
            source = ''
        result = subprocess.run(cmd, input=source, text=True, capture_output=True, timeout=30)
        if ((rejection is None and result.returncode != 0) or
                (rejection is not None and (result.returncode <= 0 or rejection not in result.stderr))):
            raise SystemExit(f'Unexpected compiler result for {cmd} {source}\n{result.stderr}')
        count += 1

    canonical = ['SKR_X64_SYSTEM_CANONICAL_PAIR', 'SKR_DIAGNOSTIC_TRACK_OS_XMM']
    entry = 'tools/linux/replay.c'
    adapter = 'tools/linux/replay_installed1280.c'
    both = ['SKR_REPLAY_INSTALLED1216=1', 'SKR_REPLAY_INSTALLED1280=1']
    compile_check(entry, canonical)
    compile_check(adapter, [], 'requires an explicit layout')
    compile_check(adapter, both, 'Select exactly one installed replay layout')
    compile_check(entry, canonical + both, 'Select exactly one installed replay layout')
    for size, other in [(1216, 1280), (1280, 1216)]:
        symbol = f'SKR_REPLAY_INSTALLED{size}'
        selected = [symbol+'=1']
        compile_check(adapter, selected)
        compile_check(entry, canonical + selected)
        compile_check('tests/replay_installed1280.c', selected)
        compile_check(f'#include "replay_installed{other}.h"\n', selected,
                      'requires the matching hosted build')
        for val in (0, 2):
            compile_check(adapter, [f'{symbol}={val}'], 'requires an explicit layout')
        for flags in [[], canonical + ['SKR_LD16_HOST_MEASURE']]:
            compile_check(entry, flags + selected, 'installed replay requires hosted canonical windows')
        # Mirror how the v2 external makefile imports the original variable.
        target = f'print-hosted-{size}'
        rule = f'{target}: ; @echo $(INSTALLED{size})'
        result = subprocess.run(['make', '-s', '--eval='+rule, target], check=True,
                                capture_output=True, text=True, timeout=30)
        expected = [adapter, 'tools/linux/replay_installed.h', f'tools/linux/replay_installed{size}.h']
        if result.stdout.split() != expected or not all(Path(p).is_file() for p in expected):
            raise SystemExit(f'Unexpected input list for {size}')
    print(f'{args.cc} passed {count} compile checks and 2 external make dependencies')


if __name__ == '__main__':
    main()
