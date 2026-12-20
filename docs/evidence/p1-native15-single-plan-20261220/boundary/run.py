#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Build a native x86-64 byte comparator. Generated AArch64 code is only data."""
import argparse
import hashlib
import importlib.util
import json
import os
from pathlib import Path
import platform
import resource
import subprocess
import tempfile

HERE=Path(__file__).resolve().parent
GCC=Path('/usr/bin/gcc')
PATCH_SHA='6e1d819e568c441527edc447b6cca1c65a44a8f1850ef16027ed71590d076379'
SEALS={
    'source/usir.c':'f88857f897c7597916a6f78d934d034156271776d91768b367cd0180131cf307',
    'source/x64_native_fixed_cache.h':'9f071727f32d10eecc0e0ea22f0a54a6bc8587198349b39f3c51add7fe69c157',
    'tests/x64_native_fixed_cache_config.h':'52dbc323d36c4a67a6e8fbefa304389ca05e5eae6b533c563a02db94a3794b18',
    'include/skrillex/usir.h':'951836de1dc57ec33fd344d1aa1b53b228279ef897a61deca150d5d24b853ddd',
    'include/skrillex/aarch64_emit.h':'b384960dc4ccfca2a4c65e54b6c92360ab2f1df9b1e69008900a970f668d81ea',
}


def sha(path):
    return hashlib.sha256(path.read_bytes()).hexdigest()


def check(ok, label):
    if not ok:
        raise ValueError(label)


def run(root, patch_path):
    check(platform.machine()=='x86_64' and sha(patch_path)==PATCH_SHA,'host or patch')
    for f,h in SEALS.items():
        check(sha(root/f)==h,f)
    spec=importlib.util.spec_from_file_location('plan07_patch',patch_path)
    patch=importlib.util.module_from_spec(spec)
    spec.loader.exec_module(patch)
    os.nice(19-os.nice(0))
    os.sched_setaffinity(0,{min(os.sched_getaffinity(0))})
    os.umask(0o077)
    resource.setrlimit(resource.RLIMIT_CORE,(0,0))
    with tempfile.TemporaryDirectory(dir=HERE) as name:
        tmp=Path(name)
        env={'LC_ALL':'C','PATH':'/usr/bin:/bin','TMPDIR':str(tmp),
             'ASAN_OPTIONS':'halt_on_error=1:detect_leaks=1','UBSAN_OPTIONS':'halt_on_error=1'}
        def execute(cmd):
            return subprocess.check_output(cmd,cwd=tmp,env=env,stdin=subprocess.DEVNULL,timeout=60)
        check(execute([GCC,'-dumpmachine']).strip()==b'x86_64-linux-gnu','need native GCC')
        for label,single in (('stock',False),('single',True)):
            patch.generate(root,tmp/label,single)
        common=[GCC,'-std=c11','-Wall','-Wextra','-Werror','-Wpedantic','-UNDEBUG',
                '-include',root/'tests/x64_native_fixed_cache_config.h',
                '-DSKR_X64_FIXED_CACHE_2WAY=1','-DSKR_X64_FIXED_CACHE_DENSE=1',
                '-DSKR_DIAGNOSTIC_FIXED_CACHE=1','-I',root/'include']
        results=[]
        for flags in [['-O2'],['-O1','-no-pie','-g','-fno-omit-frame-pointer',
                               '-fsanitize=address,undefined','-fno-sanitize-recover=all']]:
            cmd=common+flags
            for label in ('stock','single'):
                execute(cmd+['-I',tmp/label,'-I',root/'source','-DPREFIX='+label+'_',
                             '-c',HERE/'variant.c','-o',label+'.o'])
            execute(cmd+['-I',root/'source',HERE/'boundary.c',root/'source/aarch64_emit.c',
                         root/'source/usir.c','stock.o','single.o','-o','boundary'])
            results.append(json.loads(execute([tmp/'boundary'])))
        check(results[0]==results[1],'inconsistent sanitized results')
        data=results[0]
        check(data['cases']==66 and data['preflights']==[72,54] and data['reserve']==18,
              'case count or retries')
        return dict(scope='AMD64 byte comparison, generated code never executed',
                    compiler=execute([GCC,'-dumpfullversion']).decode().strip(),
                    gcc_sha256=sha(GCC),patch_sha256=PATCH_SHA,
                    source_sha256={**SEALS,**patch.SEALS},
                    fixture_sha256={f:sha(HERE/f) for f in ('boundary.c','variant.c')},
                    modes=['O2','O1+ASan+UBSan'],columns=['bytes','usir_ops','decision',
                    'stock_preflights','single_preflights'],order=['stock','single'],**data)


if __name__=='__main__':
    args=argparse.ArgumentParser(description=__doc__)
    args.add_argument('source',type=Path)
    args.add_argument('patch',type=Path)
    opts=args.parse_args()
    print(json.dumps(run(opts.source.resolve(strict=True),opts.patch.resolve(strict=True)),indent=2))
