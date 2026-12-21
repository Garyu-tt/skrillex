#!/usr/bin/env python3
"""Build one isolated hosted fault-finding runtime from the frozen source tree."""
import hashlib, json, os, pathlib, shutil, subprocess, time

D = pathlib.Path(__file__).resolve().parent
S = pathlib.Path('/workspace/scratch/643a1bdca0ea/skrillex-integration')
R = D / 'runtime'
R.mkdir(exist_ok=True)
B = R / 'build'
DEPS = pathlib.Path('/workspace/scratch/a6a743c60dfe')
COMMIT = 'ac1dd1c592bb4586727509f2f79e8b28d7e1bdc7'
REMOTE = 'e54aca180464a89d424a7fbc60101d88360feb44'
TREE = '957c402c2a6c078a231cbe098126615c3d65257e'
def git(*a): return subprocess.check_output(['git', '-C', str(S), *a], text=True).strip()
def sha(p): return hashlib.sha256(pathlib.Path(p).read_bytes()).hexdigest()
assert git('rev-parse', 'HEAD') == COMMIT
assert git('rev-parse', 'HEAD^{tree}') == TREE
assert not git('status', '--porcelain', '--untracked-files=no')
assert not (R / 'build-result.json').exists()
defines = ['SKR_DIAGNOSTIC_TRACK_OS_XMM', 'SKR_DIAGNOSTIC_X87_SOFTFLOAT',
           'SKR_DIAGNOSTIC_SSE_SOFTFLOAT', 'SKR_DIAGNOSTIC_SSE_UNMASKED',
           'SKR_DIAGNOSTIC_PROBE_AMD64_V1']
common = ['BUILD_DIR=' + str(B), 'CC=/usr/bin/cc', 'CXX=/usr/bin/c++',
          'CFLAGS=-O2', 'CXXFLAGS=-O2',
          'CPPFLAGS=-Iinclude ' + ' '.join('-D' + x for x in defines)]
libs = [str(B / 'libskrillex-x87-softfloat.a'), str(B / 'libskrillex-softfloat.a')]
plain = [x for x in common if not x.startswith('CPPFLAGS=')]
commands = [
    ['/usr/bin/python3', 'docs/evidence/p1-stock-loader-cpu-init-20261218/verify_fixture.py'],
    ['make', '-s', '-j2', *libs, *common],
    ['make', '-s', '-j2', str(B/'x64-stock-cpu-init'), str(B/'x64-stock-cpu-init-probe'), *plain],
    ['make', '-s', str(B/'x64-system-syscall'), str(B/'x64-pf-continuation'), *common, 'LDFLAGS='+' '.join(libs)],
    ['make', '-s', str(B / 'ld16-reference-software-capture'), *common,
     'LDFLAGS=' + ' '.join(libs),
     'VIRGL_CPPFLAGS=' + ' '.join('-I' + str(DEPS / p) for p in (
         'virgl-probe/native-deps/usr/include', 'egl-probe-validation/include',
         'virgl-probe/virglrenderer-ca50e008863837e094747a69974dde3ae148aeaa-ca50e008863837e094747a69974dde3ae148aeaa/src',
         'virgl-probe/build-native/src')),
     'VIRGL_LDLIBS=' + str(DEPS / 'virgl-probe/build-native/src/libvirglrenderer.so.1') + ' -l:libepoxy.so.0',
     'SLIRP_CFLAGS=-I' + str(DEPS / 'skrillex-net-user-p1/build/net-user-deps/include/slirp'),
     'SLIRP_LIBS=' + str(DEPS / 'skrillex-net-user-p1/build/net-user-deps/lib/libslirp.so.0'),
     'ZSTD_CFLAGS=-I/usr/include', 'ZSTD_LIBS=-l:libzstd.so.1']]
record = dict(local_commit=COMMIT, remote_commit=REMOTE, source_tree=TREE,
              defines=defines, commands=commands, experimental_cpuid=True,
              physical_execution=False, started_utc=time.strftime('%Y-%m-%dT%H:%M:%SZ', time.gmtime()))
env = dict(os.environ)
for name in ('LD_PRELOAD', 'LD_AUDIT'): env.pop(name, None)
start = time.monotonic()
for i, command in enumerate(commands):
    with (R / ('build-%d.stdout' % i)).open('xb') as out, (R / ('build-%d.stderr' % i)).open('xb') as err:
        result = subprocess.run(command, cwd=S, env=env, stdout=out, stderr=err, timeout=600)
    if result.returncode:
        record.update(exit_code=result.returncode, failed_stage=i, elapsed_seconds=time.monotonic()-start)
        (R/'build-result.json').write_text(json.dumps(record, indent=2)+'\n')
        raise SystemExit(result.returncode)
controls=[]
result=subprocess.run([str(B/'x64-pf-continuation')],cwd=S,env=env,capture_output=True,timeout=60)
(R/'pf-continuation.stdout').write_bytes(result.stdout)
(R/'pf-continuation.stderr').write_bytes(result.stderr)
assert result.returncode==0 and b'Page-fault continuation reference: recovery and precise retry guards PASS' in result.stdout.splitlines()
for name,marker in [('x64-stock-cpu-init',b'Original loader vendor/raw/active/ISA path: PASS'),
                    ('x64-stock-cpu-init-probe',b'Original loader vendor/raw/active/ISA path: PASS'),
                    ('x64-system-syscall',b'MSR #GP(0): 84 atomic refusals, 7 CPL0/CPL3 frame/IRET recoveries, widths and bounded nesting: PASS')]:
    binary=B/name
    result=subprocess.run([str(binary)],cwd=S,env=env,capture_output=True,timeout=60)
    (R/(name+'.stdout')).write_bytes(result.stdout)
    (R/(name+'.stderr')).write_bytes(result.stderr)
    assert result.returncode==0 and marker in result.stdout.splitlines(),name
    if name=='x64-system-syscall':
        assert b'AMD64 system -> USIR -> guest WRMSR, SYSCALL and SYSRETQ: PASS' in result.stdout.splitlines()
    controls.append(dict(name=name,exit_code=result.returncode,required_marker=marker.decode(),
                         binary_sha256=sha(binary),stdout_sha256=sha(R/(name+'.stdout')),
                         stderr_sha256=sha(R/(name+'.stderr')),execution='host reference'))
(R/'controls.json').write_text(json.dumps(controls,indent=2)+'\n')
(R / 'bin').mkdir()
shutil.copy2(B / 'ld16-reference-software-capture', R / 'bin/ld16-amd64v1-probe')
with (R / 'source.tar.gz').open('xb') as out:
    subprocess.run(['git', '-C', str(S), 'archive', '--format=tar.gz', COMMIT,
                    'Makefile', 'source', 'include', 'third_party', 'tools', 'tests'], stdout=out, check=True)
tracked = subprocess.check_output(['git', '-C', str(S), 'ls-tree', '-r', '-z', COMMIT,
                                  'Makefile', 'source', 'include', 'third_party', 'tools', 'tests'])
files = {}
for entry in tracked.rstrip(b'\0').split(b'\0'):
    metadata, path = entry.split(b'\t', 1)
    name = path.decode()
    files[name] = dict(git_blob=metadata.decode().split()[2], sha256=sha(S/name), bytes=(S/name).stat().st_size)
(R/'source-manifest.json').write_text(json.dumps(dict(local_commit=COMMIT, remote_commit=REMOTE,
    source_tree=TREE, source_archive_sha256=sha(R/'source.tar.gz'), files=files), indent=2)+'\n')
record.update(exit_code=0, elapsed_seconds=time.monotonic()-start,
              controls_passed=True,controls=controls,
              binary_sha256=sha(R/'bin/ld16-amd64v1-probe'), binary_bytes=(R/'bin/ld16-amd64v1-probe').stat().st_size,
              source_archive_sha256=sha(R/'source.tar.gz'), source_archive_bytes=(R/'source.tar.gz').stat().st_size,
              source_clean_after=not git('status','--porcelain','--untracked-files=no'))
(R/'build-result.json').write_text(json.dumps(record, indent=2)+'\n')
print(json.dumps({k:record[k] for k in ('exit_code','elapsed_seconds','binary_sha256','binary_bytes','source_archive_bytes','source_clean_after')}))
