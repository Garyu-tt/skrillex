#!/usr/bin/env python3
"""Bounded original glibc image replay after the generic SYSRET PF guard fix."""
import hashlib,json,os,resource,subprocess,time
from pathlib import Path
BASE=Path('/srv/mirbi/memory/projects/exoboot-skrillex-b130-20261217-cab492')
OUT=BASE/'p1-cpu-a6a743'
SOURCE=OUT/'source'
RUN=OUT/'glibc-after'
KERNEL=BASE/'p0-tiny-linux-6.12.117/build-1/arch/x86/boot/bzImage'
INITRD=BASE/'p0-shell-input-0614b9b/shell-input/initramfs-shell.cpio.gz'
EXE=SOURCE/'build/ld16-reference'
def sha(p): return hashlib.sha256(p.read_bytes()).hexdigest()
def limits():
 resource.setrlimit(resource.RLIMIT_AS,(4*1024**3,4*1024**3))
 resource.setrlimit(resource.RLIMIT_CORE,(0,0))
 os.nice(10)
assert sha(KERNEL)=='5e43f34f7364836e86267b5510000188c989d9117b08acf325db2f5ac85e7db7'
assert sha(INITRD)=='f70507a9ce1f00baac2b7b4c6b087221154edade07dabd3509e5e231515b355c'
assert sha(EXE)=='e9e751fbb68dd3538911935895e2fb7bff3d2f9d8a8c1818d5ba87c0a42b72ec'
assert sha(SOURCE/'source/x64_run.c')=='7a612473d5f2841d1e0f4a37f0d0906f6b4784a93f62f2e3d36beb084fd7eba3'
RUN.mkdir()
os.mkfifo(RUN/'input',0o600)
keeper=os.open(RUN/'input',os.O_RDWR|os.O_NONBLOCK)
reader=os.open(RUN/'input',os.O_RDONLY)
command=['/usr/bin/timeout','-s','TERM','-k','5','600',str(EXE),str(KERNEL),str(INITRD),'1536','3200000000','reference','--profile16','--max-calls=440000','--progress=4000000','--serial-stdin','--cmdline=console=ttyS0,115200 earlyprintk=serial,ttyS0,115200 nokaslr maxcpus=1 rdinit=/init nolapic noapic acpi=off hpet=disable']
record={'purpose':'Generic SYSRET page-fault guard fix: original glibc image hosted diagnostic','physical_execution':False,'guest_commands_sent':[],'base_commit':'796464fae024c06d781b269788fbcca54792622e','patch_sha256':sha(OUT/'sysret-pf.patch'),'binary_sha256':sha(EXE),'inputs':{'kernel_sha256':sha(KERNEL),'initrd_sha256':sha(INITRD)},'command':command,'started_utc':time.strftime('%Y-%m-%dT%H:%M:%SZ',time.gmtime())}
start=time.monotonic()
with (RUN/'serial.log').open('xb') as serial,(RUN/'runner.log').open('xb') as runner:
 child=subprocess.Popen(command,stdin=reader,stdout=serial,stderr=runner,preexec_fn=limits,close_fds=True)
 os.close(reader)
 record['pid']=child.pid
 (RUN/'started.json').write_text(json.dumps(record,indent=2)+'\n')
 status=child.wait()
os.close(keeper)
record.update(exit_code=status,elapsed_seconds=round(time.monotonic()-start,6))
record['artifacts']={name:{'bytes':(RUN/name).stat().st_size,'sha256':sha(RUN/name)} for name in ['serial.log','runner.log']}
(RUN/'result.json').write_text(json.dumps(record,indent=2)+'\n')
print(json.dumps(record),flush=True)
