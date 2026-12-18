#!/usr/bin/env python3
"""Bounded qualification of the frozen standalone ext80 numerical closure."""
from __future__ import annotations
import hashlib, json, os, pathlib, re, subprocess, sys, time

SOURCE=pathlib.Path(sys.argv[1]).resolve()
OUT=pathlib.Path(sys.argv[2]).resolve()
MODE=sys.argv[3]
FREEZE=pathlib.Path(sys.argv[4]).resolve()
OUT.mkdir(parents=True,exist_ok=False)
commands=[]

def require(ok, detail):
    if not ok: raise RuntimeError(detail)

def sha(path): return hashlib.sha256(path.read_bytes()).hexdigest()

def run(name,argv,expected=0,environment=None):
    env=os.environ.copy(); env.update(environment or {})
    start=time.monotonic()
    with (OUT/(name+'.stdout')).open('xb') as out,(OUT/(name+'.stderr')).open('xb') as err:
        result=subprocess.run(argv,cwd=SOURCE,stdout=out,stderr=err,env=env,timeout=240)
    record={'name':name,'argv':[str(x) for x in argv],'cwd':str(SOURCE),
        'environment':environment or {},'exit_code':result.returncode,'expected_exit':expected,
        'elapsed_seconds':time.monotonic()-start,
        'stdout_sha256':sha(OUT/(name+'.stdout')),'stderr_sha256':sha(OUT/(name+'.stderr'))}
    commands.append(record); (OUT/'commands.json').write_text(json.dumps(commands,indent=2)+'\n')
    require(result.returncode==expected,record)
    return (OUT/(name+'.stdout')).read_text()

def check_inputs(freeze):
    observed={name:sha(SOURCE/name) for name in freeze['files']}
    require(observed==freeze['files'],'frozen source hashes')
    return observed

def main():
    require(MODE in ('host','arm'),'mode')
    freeze=json.loads(FREEZE.read_bytes()); before=check_inputs(freeze)
    (OUT/'source-freeze.json').write_bytes(FREEZE.read_bytes())
    run('platform',['uname','-a'])
    run('gcc',['gcc','--version']); run('gxx',['g++','--version'])
    run('vendor-python-O',[sys.executable,'-O','tools/verify_x87_softfloat_vendor.py'])
    native=OUT/'build-native'
    run('native-oracle',['make','-j4','BUILD_DIR='+str(native),'check-x87-softfloat-oracle'])
    run('old-foundation-oracle',['make','-j4','BUILD_DIR='+str(native),'check-x86-softfloat-oracle'])
    run('native-vectors',[str(native/'x87-softfloat'),'--vectors'])
    run('wrong-corpus',[str(native/'x87-softfloat'),'--expect='+'0'*64],expected=1)
    if MODE=='host':
        sanitized=OUT/'build-sanitized'
        run('sanitized-oracle',['make','-j4','BUILD_DIR='+str(sanitized),
            'CFLAGS=-std=c11 -O2 -fsanitize=address,undefined -fno-sanitize-recover=all',
            'CXXFLAGS=-O2 -fsanitize=address,undefined -fno-sanitize-recover=all',
            'LDFLAGS=-fsanitize=address,undefined','check-x87-softfloat-oracle'],
            environment={'ASAN_OPTIONS':'detect_leaks=0'})
        library=native/'libskrillex-x87-softfloat.a'; prefix=''; closure=native/'closure.o'
    else:
        run('arm-gcc',['aarch64-linux-gnu-gcc','--version'])
        run('arm-gxx',['aarch64-linux-gnu-g++','--version'])
        run('qemu',['qemu-aarch64','--version'])
        run('arm-corpus',['make','-j4','BUILD_DIR='+str(native),'check-x87-softfloat-aarch64'])
        run('old-foundation-arm',['make','-j4','BUILD_DIR='+str(native),'check-x86-softfloat-aarch64'])
        library=native/'aarch64/libskrillex-x87-softfloat.a'; prefix='aarch64-linux-gnu-'; closure=native/'aarch64/closure.o'
    members=run('archive-members',[prefix+'ar','t',str(library)]).splitlines()
    require(len(members)==61 and len(set(members))==61,('archive members',len(members)))
    run('closure-link',[prefix+'ld','-r','--whole-archive',str(library),'--no-whole-archive','-o',str(closure)])
    require(run('closure-undefined',[prefix+'nm','-u',str(closure)]).strip()=='','undefined closure symbols')
    run('closure-symbols',[prefix+'readelf','-Ws',str(closure)])
    sections=run('closure-sections',[prefix+'readelf','-SW',str(closure)])
    require(not any(x in sections for x in ('.tdata','.tbss','.init_array','.ctors','.eh_frame')), 'TLS/constructors/unwind')
    size=run('closure-size',[prefix+'size',str(closure)]).splitlines()[-1].split()
    require(int(size[0])>0 and size[1:3]==['0','0'],'mutable storage in closure')
    assembly=run('closure-disassembly',[prefix+'objdump','-drwC',str(closure)])
    forbidden={'fadd','fsub','fmul','fdiv','fsqrt','fcmp','fcmpe','fcvt','fcvtzs','fcvtzu',
        'scvtf','ucvtf','frintn','frintm','frintp','frintz','frinta','frintx','frinti',
        'addss','addsd','subss','subsd','mulss','mulsd','divss','divsd','sqrtss','sqrtsd',
        'addps','addpd','subps','subpd','mulps','mulpd','divps','divpd','sqrtps','sqrtpd'}
    found=[]
    for line in assembly.splitlines():
        if ':' in line and '\t' in line:
            instruction=line.split('\t')[-1].strip().split(' ',1)[0]
            if instruction in forbidden: found.append(line)
    require(not found,('host floating-point arithmetic',found))
    require(before==check_inputs(freeze),'source changed during qualification')
    result={'schema':'x87-softfloat-qualification-v1','mode':MODE,'status':'PASS',
        'candidate_commit':freeze['candidate_commit'],'candidate_tree':freeze['candidate_tree'],
        'source_count':len(before),'commands':len(commands),'archive_members':len(members),
        'closure_text':int(size[0]),'closure_data':0,'closure_bss':0,
        'undefined_symbols':0,'tls_or_constructors':False,'floating_arithmetic_instructions':[],
        'corpus_sha256':'e18682f241b2e36c642366bdccbba9f3462fb6f43087c43f4ccdf31067db3b6b',
        'physical_execution':False}
    (OUT/'result.json').write_text(json.dumps(result,indent=2)+'\n');print(json.dumps(result))

main()
