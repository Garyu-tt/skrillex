#!/usr/bin/env python3
"""Pin the native06 source-equivalent hosted runtime and unchanged stock inputs."""
import hashlib,json,os,pathlib,re,subprocess,time
D=pathlib.Path(__file__).resolve().parent
P=D.parent
def sha(path):
    h=hashlib.sha256()
    with pathlib.Path(path).open('rb') as f:
        for b in iter(lambda:f.read(1024*1024),b''):h.update(b)
    return h.hexdigest()
def pin(path,expected=None,size=None):
    path=pathlib.Path(path)
    assert path.is_file() and not path.is_symlink(),str(path)
    if size is not None:assert path.stat().st_size==size,str(path)
    digest=sha(path)
    if expected is not None:assert digest==expected,(str(path),digest)
    print('pinned',path.name,path.stat().st_size,digest,flush=True)
    return dict(path=str(path),bytes=path.stat().st_size,sha256=digest)
def write_new(path,value):
    with pathlib.Path(path).open('x') as f:json.dump(value,f,indent=2);f.write('\n');f.flush();os.fsync(f.fileno())
assert not (D/'run-plan.json').exists() and not (D/'run-01').exists()
build=json.loads((D/'runtime/build-result.json').read_text())
assert build['exit_code']==0 and build['source_clean_after'] and build['controls_passed']
assert build['local_commit']=='ac1dd1c592bb4586727509f2f79e8b28d7e1bdc7'
assert build['remote_commit']=='e54aca180464a89d424a7fbc60101d88360feb44'
assert build['source_tree']=='957c402c2a6c078a231cbe098126615c3d65257e'
assert build['binary_sha256']=='43b13d30a1ef9c114e240167a7bea937f1e4ab47e7ac2906036f3167d05d036b'
assert {x['name'] for x in build['controls']}=={'x64-stock-cpu-init','x64-stock-cpu-init-probe','x64-system-syscall'}
files={}
def add(*a,**kw):
    entry=pin(*a,**kw);files[entry['path']]=entry;return entry
for name,digest,size in (
    ('hosted-build-01.tar.gz','83a1fdb3ea6d0d0edbb47453c1c903d8005e7a8e0652bf6a42eacc7eac606e62',302038),
    ('hosted-deps-01.tar.gz','829f629aa5d44db2cf2a7cd77652928dabd2c3b16a0b79985bf4d6f3cd628c86',79280158)):
    add(D/name,digest,size)
manifest=json.loads((D/'deps/MANIFEST.json').read_text())
assert len(manifest['files'])==49
for name,entry in manifest['files'].items():add(D/name,entry['sha256'],entry['bytes'])
binary=add(D/'runtime/bin/ld16-amd64v1-probe',build['binary_sha256'],480536)
source=add(P/'p1-stock-ubuntu-desktop-a6a743-v1/ubuntu-desktop.ext4','32cf6249beec88a14072c836c8da97bfd145e6f7ecbd71a21310e3988010b202',3221225472)
kernel=add(P/'p1-stock-ubuntu-desktop-a6a743-v1/vmlinuz-6.8.0-151-generic','fc6f2a37b8dafff46ac1ff66361503b1f6eeab0e2df680447299235b7d6453be',15128968)
original_initrd=add(P/'p1-stock-ubuntu-desktop-a6a743-v1/initrd.img-6.8.0-151-generic','6877e6f862d7812c061b192add26ac849f6bd8ed00d15eececda9ba590d35863',19657493)
initrd=add(P/'p1-runtime-probe-bbd0941-02/inputs/initrd.expanded.cpio','fa8616079b7f71ac7bbe011c8a169395a29a215497d177f749bb4de404a05874',38792704)
base=add(P/'p1-compressed-rootfs-proshka-20261218-v1/ubuntu-desktop.skrz','91d4da61021610118583bac9bd1509312ca8f84ee63f12e548abfc27f8467d5f',682305938)
for path in ('deps/MANIFEST.json','runtime/source-manifest.json','runtime/build-result.json','runtime/controls.json',
             'build_runtime.py','make_plan.py','observe_probe.py','launch.py','initrd-preparation.json',
             'runtime/pf-continuation.stdout','runtime/pf-continuation.stderr'):
    add(D/path)
assert b'Page-fault continuation reference: recovery and precise retry guards PASS' in (D/'runtime/pf-continuation.stdout').read_bytes().splitlines()
for control in build['controls']:
    for extension in ('stdout','stderr'):
        add(D/('runtime/'+control['name']+'.'+extension),control[extension+'_sha256'])
env={'__EGL_VENDOR_LIBRARY_FILENAMES':str(D/'deps/share/50_mesa.json'),
     'LIBGL_DRIVERS_PATH':str(D/'deps/lib/dri'),'LIBGL_ALWAYS_SOFTWARE':'1',
     'GALLIUM_DRIVER':'llvmpipe','MESA_SHADER_CACHE_DISABLE':'true','LP_NUM_THREADS':'1'}
control_env={k:v for k,v in os.environ.items() if not k.startswith('LD_')};control_env.update(env)
loader=[str(D/'deps/lib/ld-linux-x86-64.so.2'),'--inhibit-cache','--library-path',str(D/'deps/lib')]
checks=[]
for i,target in enumerate((binary['path'],str(D/'deps/lib/libEGL_mesa.so.0'),str(D/'deps/lib/dri/swrast_dri.so'))):
    command=loader+['--list',target]
    r=subprocess.run(command,capture_output=True,env=control_env,timeout=20)
    stdout=D/('dependency-control-%d.stdout'%i);stderr=D/('dependency-control-%d.stderr'%i)
    with stdout.open('xb') as f:f.write(r.stdout)
    with stderr.open('xb') as f:f.write(r.stderr)
    assert r.returncode==0 and b'not found' not in r.stdout+r.stderr,(target,r.returncode,r.stderr)
    resolved=re.findall(rb'=>\s+(/\S+)',r.stdout)
    assert resolved and all(s.startswith(str(D/'deps/lib').encode()+b'/') for s in resolved),(target,resolved)
    checks.append(dict(command=command,exit_code=r.returncode,resolved=[s.decode() for s in resolved],
                       stdout=add(stdout),stderr=add(stderr)))
r=subprocess.run(loader+[binary['path']],capture_output=True,env=control_env,timeout=10)
assert r.returncode==2 and not r.stdout and b'Usage:' in r.stderr and b'--runtime-stats' in r.stderr
with (D/'cli-dependency-control.stdout').open('xb') as f:f.write(r.stdout)
with (D/'cli-dependency-control.stderr').open('xb') as f:f.write(r.stderr)
checks.append(dict(command=loader+[binary['path']],exit_code=r.returncode,expected_refusal=True,
                   stdout=add(D/'cli-dependency-control.stdout'),stderr=add(D/'cli-dependency-control.stderr')))
write_new(D/'cli-dependency-control.json',dict(validation='PASS',checks=checks,guest_started=False))
add(D/'cli-dependency-control.json')
source_manifest=json.loads((D/'runtime/source-manifest.json').read_text())
assert source_manifest['source_tree']==build['source_tree'] and source_manifest['source_archive_sha256']==build['source_archive_sha256']
cow=str(D/'inputs/ubuntu-desktop.cow');capture=str(D/'capture')
assert not pathlib.Path(cow).exists() and not pathlib.Path(capture).exists()
cmdline='console=ttyS0,115200 earlyprintk=serial,ttyS0,115200 nokaslr maxcpus=1 root=UUID=8f40a6a7-43c6-40df-8fe1-000000000002 ro rootwait systemd.unit=graphical.target nolapic noapic acpi=off hpet=disable'
argv=loader+[binary['path'],kernel['path'],initrd['path'],'1536','8000000000','reference',
      '--extended-boot-budget','--profile16','--native-kernel-zstd','--rng-seed-host',
      '--code-fingerprint','--runtime-stats','--rtc-host','--net-user','--gpu-virgl=gl','--gpu-software-test',
      '--gpu-output=software-rgba:1280x720:16:'+capture,'--max-calls=1100000','--progress=4000000',
      '--disk-zstd='+base['path'],'--disk-cow='+cow,'--disk-cow-limit-mib=128','--serial-stdin','--cmdline='+cmdline]
plan=dict(schema='skrillex-hosted-native06-probe-plan-v1',local_commit=build['local_commit'],
    remote_commit=build['remote_commit'],source_tree=build['source_tree'],binary_sha256=binary['sha256'],
    supervisor_sha256=sha(D/'run_hosted_probe.py'),experimental_cpuid=True,cpuid_vendor='GenuineIntel',
    cpuid_leaf1_edx='0780a171',physical_execution=False,full_kde_acceptance=False,guest_files_modified=False,
    initrd_container_transformed=True,initrd_preparation=json.loads((D/'initrd-preparation.json').read_text()),
    kernel=kernel,initrd=initrd,original_initrd=original_initrd,source_disk=source,compressed_base=base,
    controls_passed=True,cli_dependency_control_passed=True,cow_path=cow,cow_limit_bytes=128*1024**2,
    capture_path=capture,capture_first_frames=16,ram_mib=1536,wall_bound_seconds=7200,retired_bound=8000000000,
    call_bound=1100000,address_space_limit_bytes=6*1024**3,log_bound_each_bytes=64*1024**2,nice=19,
    admission_mem_available_bytes=4*1024**3,admission_windows_free_physical_bytes=4*1024**3,
    admission_disk_available_bytes=3*1024**3,argv=argv,environment=env,pinned_files=list(files.values()),
    source_archive_off_host=dict(path='/workspace/scratch/643a1bdca0ea/hosted-native06/runtime/source.tar.gz',
                                 sha256=build['source_archive_sha256'],bytes=build['source_archive_bytes']),
    completion_policy='Continue after init/systemd. Stop on actual runner/fatal guest fault, explicit owner signal or fixed resource limits. No guest commands. No automatic KDE acceptance.',
    created_utc=time.strftime('%Y-%m-%dT%H:%M:%SZ',time.gmtime()))
(D/'inputs').mkdir(exist_ok=True)
write_new(D/'run-plan.json',plan)
result=dict(plan_sha256=sha(D/'run-plan.json'),pinned_files=len(files),source_tree=plan['source_tree'],whole_guest_started=False)
write_new(D/'plan-result.json',result)
print(json.dumps(result),flush=True)
