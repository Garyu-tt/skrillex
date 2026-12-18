#!/usr/bin/env python3
from pathlib import Path
import hashlib, json, os, stat, subprocess, time
D = Path('/srv/mirbi/memory/projects/p1-proshka-20261218/stock-baseline-honest-02')
OLD = Path('/srv/mirbi/memory/projects/p1-a6a743/stock-desktop-hosted-01')
hash_cache = {}
def sha(p):
    p = Path(p)
    st = p.stat()
    key = (str(p.resolve()), st.st_size, st.st_mtime_ns)
    if key in hash_cache: return hash_cache[key]
    h = hashlib.sha256()
    with Path(p).open('rb') as f:
        for b in iter(lambda: f.read(4*1024**2), b''): h.update(b)
    hash_cache[key] = h.hexdigest()
    return hash_cache[key]
def pin(p):
    p = Path(p)
    return dict(path=str(p), resolved=str(p.resolve()), bytes=p.stat().st_size, sha256=sha(p))
def ident(p):
    s = os.stat(p, follow_symlinks=False)
    return {k:getattr(s,k) for k in ('st_dev','st_ino','st_mode','st_nlink','st_size','st_mtime_ns','st_ctime_ns')}
old = json.loads((OLD/'run-plan.json').read_text())
build = json.loads((D/'runtime/build-result.json').read_text())
manifest = json.loads((D/'runtime/source-manifest.json').read_text())
assert build['exit_code'] == 0 and build['source_clean_after']
assert build['source_commit'] == '0d04fe6fe3e4d69ab48af848053f99de344b12d1'
assert build['partial_x87_advertisement'] is False
assert '-DSKR_DIAGNOSTIC_ADVERTISE_PARTIAL_X87' not in ' '.join(build['argv'])
assert '0000a170' in (D/'runtime/isa-gate.stdout').read_text()
runner = D/'runtime/bin/ld16-reference-software-capture'
assert sha(runner) == build['outputs']['ld16-reference-software-capture']['sha256']
source = OLD/'inputs/ubuntu-desktop.ext4'
disk = D/'inputs/ubuntu-desktop.ext4'
expected = '32cf6249beec88a14072c836c8da97bfd145e6f7ecbd71a21310e3988010b202'
assert sha(source) == sha(disk) == expected
assert ident(source)['st_ino'] != ident(disk)['st_ino']
expanded=D/'inputs/initrd.expanded.cpio'
expansion=json.loads((D/'inputs/initrd-expansion-manifest.json').read_text())
assert expansion['input_sha256']=='6877e6f862d7812c061b192add26ac849f6bd8ed00d15eececda9ba590d35863'
assert expansion['output_sha256']==sha(expanded)=='fa8616079b7f71ac7bbe011c8a169395a29a215497d177f749bb4de404a05874'
assert expansion['output_bytes']==expanded.stat().st_size==38792704
assert expansion['all_cpio_archive_bytes_and_order_preserved'] and not expansion['guest_files_extracted_or_repacked']
control=Path('/srv/mirbi/memory/projects/p1-proshka-20261218/stock-desktop-rdssp-01')
control_plan=json.loads((control/'run-plan.json').read_text())
assert control_plan['source_commit']=='f393c2468a791dbaf3c8d740eebcc2539623e246'
concurrent_control={'directory':str(control/'run-01'),'plan_sha256':sha(control/'run-plan.json'),'runner_identity':json.loads((control/'run-01/runner-identity.json').read_text()),'original_initrd_sha256':expansion['input_sha256'],'may_continue_concurrently':False,'status':json.loads((control/'run-01/result.json').read_text())['status']}
env = old['environment'].copy()
env['LD_LIBRARY_PATH'] = str(D/'runtime/lib')+':'+env['LD_LIBRARY_PATH']
pins = []
for e in old['pinned_files']:
    if e['path'] == old['argv'][0]: continue
    assert Path(e['path']).stat().st_size == e['bytes'] and sha(e['path']) == e['sha256'], e['path']
    pins.append(e)
for p in [runner,D/'runtime/bin/replay-software-output',D/'runtime/source.tar.gz',
          D/'runtime/source-manifest.json',D/'runtime/build.py',D/'runtime/build-result.json',
          D/'runtime/isa-gate.stdout',D/'runtime/isa-gate.stderr',
          D/'runtime/lib/libvirglrenderer.so.1',D/'runtime/lib/libslirp.so.0',D/'runtime/lib/libzstd.so.1',
          expanded,D/'inputs/initrd-expansion-manifest.json']:
    pins.append(pin(p))
argv = [str(runner), str(OLD/'inputs/vmlinuz-6.8.0-151-generic'),
        str(expanded), '1536','8000000000','reference',
        '--extended-boot-budget','--profile16','--native-kernel-zstd','--rng-seed-host',
        '--code-fingerprint','--rtc-host','--net-user','--gpu-virgl=gl','--gpu-software-test',
        '--gpu-output=software-rgba:1280x720:120:'+str(D/'capture'),
        '--max-calls=1100000','--progress=4000000','--disk-rw='+str(disk),
        '--serial-stdin',
        '--cmdline=console=ttyS0,115200 earlyprintk=serial,ttyS0,115200 nokaslr maxcpus=1 root=UUID=8f40a6a7-43c6-40df-8fe1-000000000002 ro rootwait systemd.unit=graphical.target nolapic noapic acpi=off hpet=disable']
plan = dict(schema='p1-stock-ubuntu-full-os-software-capture-plan-v1', code_fingerprint_enabled=True, code_fingerprint_window=15,
    source_commit=build['source_commit'],source_tree=build['source_tree'],binary_sha256=sha(runner),
    source_archive_sha256=manifest['source_archive_sha256'],supervisor_sha256=sha(D/'run_stock_capture.py'),
    preparation_recipe_sha256=sha(__file__),argv=argv,environment=env,
    wall_bound_seconds=7200,termination_grace_seconds=5,retired_bound=8000000000,call_bound=1100000,
    ram_mib=1536,rlimit_as_bytes=6*1024**3,rlimit_core_bytes=0,nice_increment=10,
    mutable_disk=str(disk),mutable_disk_initial=pin(disk),mutable_disk_identity=ident(disk),
    source_disk=dict(path=str(source),sha256=expected,bytes=source.stat().st_size,identity=ident(source)),
    pinned_files=pins,dependency_closure=old['dependency_closure'],
    capture=dict(path=str(D/'capture'),width=1280,height=720,archive_first=120,requested_scanouts=1),
    whole_guest_started=False,physical_execution=False,guest_files_modified=False,
    preceding_failed_attempt='/srv/mirbi/memory/projects/p1-proshka-20261218/stock-baseline-honest-01/run-01',
    mutable_lock_policy='Supervisor releases preflight lock immediately before launch; runtime owns its own exclusive lock.',
    partial_x87_advertisement=False,cpuid_leaf1_edx='0000a170',
    cpuid_policy='No partial FPU/MMX/FXSR/SSE/SSE2 advertisement; keep the unmodified stock gate.',
    initrd_container_transformed=True,original_initrd_container_used=False,initrd_preparation=expansion,
    preceding_original_gzip_control=concurrent_control,
    previous_run=dict(directory='/srv/mirbi/memory/projects/p1-proshka-20261218/stock-desktop-expanded-01/run-01',source_commit='f393c2468a791dbaf3c8d740eebcc2539623e246',plan_sha256='ed369fbe699e61a3622130560ca3afe0b68cffe63ec4146d13f4ff7d878fc007'),
    scope='Original Ubuntu kernel and rootfs with exact original CPIO archives in a host-expanded initrd boot buffer; initrd container bytes differ; fresh mutable disk and one software scanout.',
    completion_policy='Continue after shell or systemd. Stop only on actual runner stop/fault, 8e9 instruction budget, 1.1m call budget, 7200-second wall bound, 256MiB per-log bound, a confirmed guest kernel panic or terminal CPU requirement refusal, or explicit owner signal. No guest commands are injected. Preserve frame progression and all logs. No automatic KDE acceptance.')
assert not (D/'capture').exists()
with (D/'run-plan.json').open('x') as f: json.dump(plan,f,indent=2);f.write('\n')
print(json.dumps(dict(plan_sha256=sha(D/'run-plan.json'),source_commit=plan['source_commit'],
                     source_tree=plan['source_tree'],binary_sha256=plan['binary_sha256'],
                     pinned_files=len(pins),supervisor_sha256=plan['supervisor_sha256'])))
