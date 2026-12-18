#!/usr/bin/env python3
import pathlib,json,hashlib,struct,subprocess,os,tarfile
P=pathlib.Path('/srv/mirbi/memory/projects/p1-a6a743');D=P/'alpine-rootfs-06-network';R=D/'reference-0dbfcf2-network-04';f=P/'alpine-host-02/usr/lib/libcrypto.so.3';b=f.read_bytes();needle=bytes.fromhex('0f28d8f30f7e40084883c008660f73');off=b.find(needle);assert off==0x9ceee and b.find(needle,off+1)==-1
h=struct.unpack_from('<16sHHIQQQIHHHHHH',b);headers=[]
for i in range(h[10]):
 x=struct.unpack_from('<IIQQQQQQ',b,h[5]+i*h[9]);headers.append(dict(zip(['type','flags','offset','vaddr','paddr','filesz','memsz','align'],x)))
rx=[x for x in headers if x['type']==1 and x['offset']<=off<x['offset']+x['filesz']];assert len(rx)==1 and rx[0]['flags']==5
rip=0x7f572d105eee;va=rx[0]['vaddr']+off-rx[0]['offset'];record={'source_commit':'0dbfcf2f0c9475414dfc48cfeec2b74e3ca37b65','instruction':'MOVAPS xmm3,xmm0 register form','guest_rip':hex(rip),'guest_bytes':needle.hex(),'retired':414068191,'calls':89561,'elf':str(f),'elf_bytes':len(b),'elf_sha256':hashlib.sha256(b).hexdigest(),'file_offset':off,'elf_vaddr':va,'inferred_aslr_base':hex(rip-va),'rx_segment':rx[0],'neighbor_bytes':b[off-32:off+64].hex(),'qualification':'Actual MOVAPS register stop after XORPS fix. Adjacent ORPS bytes are static inspection only, not an observed subsequent stop. Original ELF is unmodified.'}
(D/'movaps-register-attribution.json').write_text(json.dumps(record,indent=2)+'\n')
deps=pathlib.Path('/srv/mirbi/memory/projects/exoboot-visual-20261217-3eb8805d/exodus-build/host-deps');env=dict(os.environ);env['LD_LIBRARY_PATH']=str(deps/'usr/lib/x86_64-linux-gnu')+':'+str(deps/'lib/x86_64-linux-gnu')
cmd=[str(deps/'usr/bin/objdump'),'-d','-Mintel','--start-address=0x9cea0','--stop-address=0x9cf70',str(f)];run=subprocess.run(cmd,env=env,capture_output=True);assert run.returncode==0
(D/'movaps-register-libcrypto-disassembly.stdout').write_bytes(run.stdout);(D/'movaps-register-libcrypto-disassembly.stderr').write_bytes(run.stderr);record['disassembly_command']=cmd
(D/'movaps-register-attribution.json').write_text(json.dumps(record,indent=2)+'\n')
files=[(R/x,'reference-0dbfcf2-network-04/'+x) for x in ['started.json','result.json','serial.log','runner.log']]+[(D/x,x) for x in ['run-reference-0dbfcf2-network-04.py','run-reference-0dbfcf2-network-03.py','reference-0dbfcf2-network-03.supervisor.log','inspect-network-movaps-register.py','movaps-register-attribution.json','movaps-register-libcrypto-disassembly.stdout','movaps-register-libcrypto-disassembly.stderr']]
B=pathlib.Path('/srv/mirbi/memory/projects/exoboot-skrillex-b130-20261217-cab492/p1-net-xorps-a6a743');files += [(B/'build.json','runtime-build.json')]
archive=D/'network-movaps-register-evidence.tgz';assert not archive.exists()
with tarfile.open(archive,'w:gz') as t:
 for source,name in files:assert source.is_file();t.add(source,arcname=name,recursive=False)
raw=archive.read_bytes();print(json.dumps({'archive':str(archive),'bytes':len(raw),'sha256':hashlib.sha256(raw).hexdigest(),'attribution':record},indent=2))
S=P/'stock-ubuntu-6.8.0-151';Q=S/'reference-stock-12c-02';archive=S/'stock-cold-3.2b-bound.tgz';assert not archive.exists()
with tarfile.open(archive,'w:gz') as t:
 for name in ['started.json','result.json','serial.log','runner.log']:t.add(Q/name,arcname='reference-stock-12c-02/'+name,recursive=False)
 t.add(S/'run-reference-stock-12c-02.py',arcname='run-reference-stock-12c-02.py',recursive=False)
raw=archive.read_bytes();print(json.dumps({'archive':str(archive),'bytes':len(raw),'sha256':hashlib.sha256(raw).hexdigest()}))
