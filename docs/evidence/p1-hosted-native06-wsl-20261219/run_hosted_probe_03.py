#!/usr/bin/env python3
"""One bounded hosted stock-guest probe; no physical access or acceptance claim."""
import argparse, fcntl, hashlib, json, os, pathlib, resource, signal, stat, subprocess, time

D = pathlib.Path(__file__).resolve().parent
def digest(path):
    h=hashlib.sha256()
    with pathlib.Path(path).open('rb') as f:
        for data in iter(lambda:f.read(1024*1024),b''): h.update(data)
    return h.hexdigest()
def identity(path):
    s=os.stat(path,follow_symlinks=False)
    return {k:getattr(s,k) for k in ('st_dev','st_ino','st_mode','st_size','st_mtime_ns','st_ctime_ns')}
def utc(): return time.strftime('%Y-%m-%dT%H:%M:%SZ',time.gmtime())
def write_new(path,value):
    with pathlib.Path(path).open('x') as f: json.dump(value,f,indent=2);f.write('\n');f.flush();os.fsync(f.fileno())
def proc_start(pid):
    try:
        s=pathlib.Path('/proc/%d/stat'%pid).read_text()
        return s[s.rfind(')')+2:].split()[19]
    except FileNotFoundError:return None
def read_tail(path,limit=16384):
    with pathlib.Path(path).open('rb') as f:
        f.seek(max(0,os.fstat(f.fileno()).st_size-limit));return f.read(limit)
def memory_available():
    return int(next(l.split()[1] for l in pathlib.Path('/proc/meminfo').read_text().splitlines() if l.startswith('MemAvailable:')))*1024
def windows_memory(plan_sha256):
    # Detached WSL sessions lose their initial interop socket. The Windows host
    # answers this exact request through the existing laptop control plane.
    request=dict(schema='skrillex-hosted-windows-admission-v1',plan_sha256=plan_sha256,
                 supervisor_pid=os.getpid(),supervisor_starttime=proc_start(os.getpid()),
                 wsl_boot_id=pathlib.Path('/proc/sys/kernel/random/boot_id').read_text().strip(),
                 nonce=os.urandom(16).hex(),request_epoch=time.time())
    write_new(D/'run-admission-03-request.json',request)
    response=D/'run-admission-03.json';deadline=time.monotonic()+120
    while not response.exists():
        assert time.monotonic()<deadline, 'Windows memory handshake timeout'
        time.sleep(1)
    value=json.loads(response.read_text(encoding='utf-8-sig'))
    assert all(value.get(k)==request[k] for k in ('schema','plan_sha256','supervisor_pid','supervisor_starttime','wsl_boot_id','nonce')), 'Windows admission identity mismatch'
    assert 0<=time.time()-value['observed_epoch']<=15, 'Windows memory admission stale'
    assert value['source']=='Win32_OperatingSystem', 'Windows memory source changed'
    return value
def child_limits():
    resource.setrlimit(resource.RLIMIT_CORE,(0,0))
    resource.setrlimit(resource.RLIMIT_AS,(6*1024**3,6*1024**3))
    os.setpriority(os.PRIO_PROCESS,0,19)

def main():
    parser=argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--plan-sha256',required=True)
    parser.add_argument('--validate-only',action='store_true')
    args=parser.parse_args()
    plan_path=D/'run-plan-03.json'
    assert digest(plan_path)==args.plan_sha256,'plan changed'
    p=json.loads(plan_path.read_text())
    assert p['source_tree']=='957c402c2a6c078a231cbe098126615c3d65257e'
    assert p['local_commit']=='ac1dd1c592bb4586727509f2f79e8b28d7e1bdc7'
    assert p['experimental_cpuid'] and not p['physical_execution'] and not p['full_kde_acceptance']
    assert p['wall_bound_seconds']==7200 and p['cow_limit_bytes']==128*1024**2
    assert p['ram_mib']==1536 and p['retired_bound']==8000000000 and p['call_bound']==1100000
    assert digest(__file__)==p['supervisor_sha256']
    for pin in p['pinned_files']:
        path=pathlib.Path(pin['path'])
        assert path.stat().st_size==pin['bytes'] and digest(path)==pin['sha256'],str(path)
    source=pathlib.Path(p['source_disk']['path'])
    base=pathlib.Path(p['compressed_base']['path'])
    cow=pathlib.Path(p['cow_path'])
    assert cow.parent==D/'inputs' and not cow.exists() and not cow.is_symlink()
    assert not (D/'run-03').exists() and not pathlib.Path(p['capture_path']).exists()
    assert p['argv'][:4]==[str(D/'deps/lib/ld-linux-x86-64.so.2'),'--inhibit-cache','--library-path',str(D/'deps/lib')]
    assert p['argv'][4]==str(D/'runtime/bin/ld16-amd64v1-probe')
    assert p['argv'][5:10]==[p['kernel']['path'],p['initrd']['path'],'1536','8000000000','reference']
    assert p['binary_sha256']=='43b13d30a1ef9c114e240167a7bea937f1e4ab47e7ac2906036f3167d05d036b'
    assert p['address_space_limit_bytes']==6*1024**3 and p['log_bound_each_bytes']==64*1024**2
    assert p['nice']==19 and p['cli_dependency_control_passed']
    assert '--runtime-stats' in p['argv'] and '--disk-cow-limit-mib=128' in p['argv']
    assert '--disk-zstd='+str(base) in p['argv'] and '--disk-cow='+str(cow) in p['argv']
    assert not any(a.startswith('--disk-rw=') for a in p['argv'])
    mem=memory_available();assert mem>=4*1024**3,'WSL host memory admission'
    # WSL nominal free capacity can exceed physical RAM still available in Windows.
    windows=windows_memory(args.plan_sha256)
    assert windows['free_physical_bytes']>=4*1024**3,'Windows physical memory admission'
    assert os.statvfs(D).f_bavail*os.statvfs(D).f_frsize>=3*1024**3,'host disk admission'
    env={k:v for k,v in os.environ.items() if not k.startswith('LD_')}
    env.update(p['environment'])
    # Loader-owned --library-path survives exec and dlopen; never mix host glibc.
    assert not any(k.startswith('LD_') for k in env)
    source_before=identity(source);base_before=identity(base)
    fds=[]
    for path in (source,base):
        fd=os.open(path,os.O_RDONLY|os.O_NOFOLLOW|os.O_CLOEXEC)
        assert stat.S_ISREG(os.fstat(fd).st_mode)
        fcntl.flock(fd,fcntl.LOCK_SH|fcntl.LOCK_NB);fds.append(fd)
    if args.validate_only:
        print(json.dumps(dict(validation='PASS',whole_guest_started=False,plan_sha256=args.plan_sha256,
                             pinned_files=len(p['pinned_files']),mem_available_bytes=mem,windows_memory=windows)))
        return
    run=D/'run-03';run.mkdir()
    # /mnt/c is DrvFS: anonymous pipe is supported, filesystem FIFO is not.
    # Retain the writer without sending bytes so the guest never observes EOF.
    input_fd,input_writer_fd=os.pipe2(os.O_NONBLOCK|os.O_CLOEXEC)
    outer=['/usr/bin/timeout','-s','TERM','-k','5','7200',*p['argv']]
    record=dict(schema='skrillex-hosted-amd64v1-probe-v1',plan_sha256=args.plan_sha256,
                local_commit=p['local_commit'],remote_commit=p['remote_commit'],source_tree=p['source_tree'],
                binary_sha256=p['binary_sha256'],command=outer,experimental_cpuid=True,
                physical_execution=False,full_kde_acceptance=False,guest_commands_sent=0,stdin_transport='anonymous-pipe-held-writer',
                original_kernel_and_rootfs=True,initrd_container_transformed=True,
                source_disk_before=source_before,compressed_base_before=base_before,
                mem_available_bytes=mem,windows_memory=windows,start_utc=utc(),whole_guest_started=False,
                supervisor_pid=os.getpid(),supervisor_starttime=proc_start(os.getpid()),
                wsl_boot_id=pathlib.Path('/proc/sys/kernel/random/boot_id').read_text().strip())
    process=None;stop_reason=None;requested_signal=[];markers={};start=time.monotonic()
    for sig in (signal.SIGTERM,signal.SIGINT):signal.signal(sig,lambda s,f:requested_signal.append(s))
    def stop_owned(reason):
        nonlocal stop_reason
        if stop_reason is None:stop_reason=reason
        if process is not None and process.poll() is None:
            assert proc_start(process.pid)==record['supervisor_child_starttime'],'owned PID changed'
            os.killpg(process.pid,signal.SIGTERM)
            try:process.wait(timeout=10)
            except subprocess.TimeoutExpired:
                assert proc_start(process.pid)==record['supervisor_child_starttime']
                os.killpg(process.pid,signal.SIGKILL);process.wait(timeout=5)
    try:
        with (run/'serial.log').open('xb') as serial,(run/'runner.log').open('xb') as runner:
            process=subprocess.Popen(outer,stdin=input_fd,stdout=serial,stderr=runner,env=env,
                                     cwd=D,start_new_session=True,preexec_fn=child_limits)
            record.update(supervisor_child_pid=process.pid,supervisor_child_starttime=proc_start(process.pid),whole_guest_started=True)
            write_new(run/'started.json',record)
            last_progress=-10
            while process.poll() is None:
                elapsed=time.monotonic()-start
                if requested_signal:stop_owned('supervisor-signal');break
                if elapsed>=7200:stop_owned('supervisor-wall-bound');break
                serial_size=(run/'serial.log').stat().st_size;runner_size=(run/'runner.log').stat().st_size
                if serial_size>64*1024**2 or runner_size>64*1024**2:stop_owned('log-size-bound');break
                if cow.exists() and cow.stat().st_size>p['cow_limit_bytes']:stop_owned('cow-size-bound');break
                text=read_tail(run/'serial.log',32768)
                for key,token in (('init',b'Run /init as init process'),('systemd',b'systemd['),('plasmashell',b'plasmashell')):
                    if token in text and key not in markers:markers[key]=dict(utc=utc(),serial_bytes=serial_size)
                fatal=next((x for x in (b'Kernel panic - not syncing:',b'CPU ISA level is lower than required',
                    b'Giving up, no FPU found and no math emulation present.') if x in text),None)
                if fatal:
                    write_new(run/'observed-terminal.json',dict(marker=fatal.decode(),utc=utc(),serial_bytes=serial_size))
                    stop_owned('observed-terminal-guest-fault');break
                if not (run/'runner-identity.json').exists():
                    children=pathlib.Path('/proc/%d/task/%d/children'%(process.pid,process.pid))
                    if children.exists():
                        for item in children.read_text().split():
                            pid=int(item);cmd=pathlib.Path('/proc/%d/cmdline'%pid)
                            if cmd.exists() and cmd.read_bytes().split(b'\0')[0]==p['argv'][0].encode():
                                actual=cmd.read_bytes().rstrip(b'\0').split(b'\0')
                                assert actual==[a.encode() for a in p['argv']], 'runner argv changed'
                                exe=os.readlink('/proc/%d/exe'%pid)
                                assert exe==p['argv'][0], 'runner loader changed'
                                write_new(run/'runner-identity.json',dict(pid=pid,starttime=proc_start(pid),exe=exe,
                                    runner_binary=p['argv'][4],binary_sha256=p['binary_sha256'],
                                    nice=os.getpriority(os.PRIO_PROCESS,pid),
                                    address_space_limit=resource.prlimit(pid,resource.RLIMIT_AS)))
                                (run/'runner.maps.start').write_text(pathlib.Path('/proc/%d/maps'%pid).read_text())
                                (run/'runner.argv.nul').write_bytes(cmd.read_bytes())
                                break
                if elapsed-last_progress>=10:
                    progress=dict(elapsed_seconds=elapsed,serial_bytes=serial_size,runner_bytes=runner_size,
                                  observed_markers=markers,cow_bytes=cow.stat().st_size if cow.exists() else None)
                    (run/'progress.json.partial').write_text(json.dumps(progress,indent=2)+'\n')
                    os.replace(run/'progress.json.partial',run/'progress.json');last_progress=elapsed
                time.sleep(2)
            process.wait(timeout=10)
    except BaseException as e:
        record['supervisor_error']=repr(e);stop_owned('supervisor-exception');raise
    finally:
        os.close(input_fd);os.close(input_writer_fd)
        record.update(exit_code=process.returncode if process else None,stop_reason=stop_reason,
                      end_utc=utc(),elapsed_seconds=time.monotonic()-start,observed_markers=markers)
        record['source_disk_after']=identity(source);record['source_disk_final_sha256']=digest(source)
        record['source_disk_unchanged']=record['source_disk_after']==source_before and record['source_disk_final_sha256']==p['source_disk']['sha256']
        record['compressed_base_after']=identity(base);record['compressed_base_final_sha256']=digest(base)
        record['compressed_base_unchanged']=record['compressed_base_after']==base_before and record['compressed_base_final_sha256']==p['compressed_base']['sha256']
        if cow.exists():record['cow_final']=dict(bytes=cow.stat().st_size,sha256=digest(cow))
        record['artifacts']={x.name:dict(bytes=x.stat().st_size,sha256=digest(x)) for x in run.iterdir() if x.is_file()}
        capture=pathlib.Path(p['capture_path'])
        if capture.is_dir():record['capture_artifacts']={x.name:dict(bytes=x.stat().st_size,sha256=digest(x)) for x in capture.iterdir() if x.is_file()}
        write_new(run/'result.json',record)
        for fd in fds:os.close(fd)
        print(json.dumps({k:record[k] for k in ('exit_code','stop_reason','elapsed_seconds','observed_markers','source_disk_unchanged','compressed_base_unchanged')}))

if __name__=='__main__':main()
