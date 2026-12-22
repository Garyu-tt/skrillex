# SPDX-License-Identifier: GPL-3.0-or-later
"""Run in the private Xvfb namespace created by the accompanying harness."""
import ctypes as C
import hashlib
import json
import os
from pathlib import Path
import re
import select
import subprocess as sp
import time

def require(ok, label):
    if not ok:
        raise ValueError(label)

lib=C.CDLL("libX11.so.6")
ptr=C.c_void_p
ui=C.c_uint
ul=C.c_ulong
ip=C.POINTER
ci=C.c_int
def api(name,r,*args):
    f=getattr(lib,name)
    f.restype=r
    f.argtypes=args
    return f
open_display=api('XOpenDisplay',ptr,C.c_char_p)
close_display=api('XCloseDisplay',ci,ptr)
get_root=api('XDefaultRootWindow',ul,ptr)
query=api('XQueryTree',ci,ptr,ul,ip(ul),ip(ul),ip(ip(ul)),ip(ui))
xfree=api('XFree',ci,ptr)
# Full XWindowAttributes buffer. Access only the field layout through map_state.
class Attr(C.Structure):
    _fields_=[(s,ci) for s in 'x y width height border depth'.split()]+[
        ('visual',ptr),('root',ul),('klass',ci),('bit_gravity',ci),('win_gravity',ci),
        ('backing_store',ci),('planes',ul),('pixel',ul),('save_under',ci),
        ('colormap',ul),('map_installed',ci),('map_state',ci),('unused',C.c_byte*256)]
attrs=api('XGetWindowAttributes',ci,ptr,ul,ip(Attr))
def find_window(d):
    root,pa,n=ul(),ul(),ui()
    children=ip(ul)()
    require(query(d,get_root(d),C.byref(root),C.byref(pa),C.byref(children),C.byref(n)),'XQueryTree')
    ret=[]
    try:
        for i in range(n.value):
            a=Attr()
            require(attrs(d,children[i],C.byref(a)),'attributes')
            if a.map_state==2:
                ret.append([a.x,a.y,a.width,a.height,a.depth])
    finally:
        if children: xfree(children)
    return ret
def work():
    loader='/original/ld-linux-x86-64.so.2'
    app='/usr/bin/xmessage'
    prefix=[loader,'--inhibit-cache','--library-path','/original']
    link=sp.run(prefix+['--list',app],env={'LC_ALL':'C'},check=True,capture_output=True)
    deps={}
    for line in link.stdout.decode().splitlines():
        if 'linux-vdso' in line: continue
        target=line.split(' => ')[1].split(' (')[0]
        require(target.startswith('/original/'),'external client dependency')
        deps[Path(target).name]=hashlib.sha256(Path(target).read_bytes()).hexdigest()
    require(deps['libXaw.so.7']=='18e0e839eb69d2abe4f025c288582f88e6cc8264efd3d66a9cd51e8350833ac9','Xaw identity')
    with sp.Popen(['/local/usr/bin/Xvfb','-displayfd','1','-screen','0','1280x720x24',
                   '-nolisten','tcp','-noreset','-fp','built-ins','-extension','GLX'],
                   env=dict(os.environ,LD_LIBRARY_PATH='/local/usr/lib/x86_64-linux-gnu'),
                   stdout=sp.PIPE) as p:
        try:
            require(select.select([p.stdout],[],[],5)[0],'display timeout')
            num=p.stdout.readline(8).strip()
            require(num.isdigit() and p.poll() is None,'display')
            display=':'+num.decode()
            d=open_display(display.encode())
            require(d and find_window(d)==[],'private root')
            results=[]
            for cmd in [[],['/usr/bin/qemu-x86_64','-cpu','qemu64','-d','in_asm,exec,nochain','-D','/tmp/trace']]:
                args=cmd+prefix+[app,'-display',display,'-geometry','520x140+40+40','-bg','#102040',
                                '-fg','white','-buttons','OK:0','-timeout','2',
                                'G02 original Ubuntu Xorg / virtio_gpu  '+'0123456789abcdef'*2]
                with sp.Popen(args,stdout=sp.PIPE,stderr=sp.PIPE) as c:
                    windows=[]
                    deadline=time.monotonic()+17
                    while c.poll() is None and time.monotonic()<deadline:
                        windows=find_window(d)
                        if windows: break
                        time.sleep(.025)
                    out,err=c.communicate(timeout=6)
                    require(c.returncode==0 and windows==[[40,40,520,140,24]] and not out and not err,'client or geometry')
                    require(find_window(d)==[],'client closed')
                    results.append(dict(mode='qemu-user' if cmd else 'amd64',status=c.returncode,windows=windows,stderr_bytes=len(err)))
            close_display(d)
            from collections import Counter
            counts=Counter()
            data=bytearray()
            trace_re=re.compile(rb'Trace 0: 0x[0-9a-f]+ \[([0-9a-f]+)/([0-9a-f]{16})/([0-9a-f]+)/([0-9a-f]+)\] ?(__vdso_gettimeofday)?\n')
            labeled=0
            with open('/tmp/trace','rb') as f:
                for line in f:
                    if line.startswith(b'Trace '):
                        m=trace_re.fullmatch(line)
                        require(m is not None, 'unexpected trace label')
                        counts[int(m[2],16)]+=1
                        labeled+=bool(m[5])
                    else:data.extend(line)
            trace=bytes(data)
            result=process(trace,counts)
            result.update(scope="isolated Xvfb with synthetic label and 2 s client timeout",
                          libraries=deps, windows=results, labeled_vdso_entries=labeled,
                          physical_execution=False,guest_pixels_captured=False)
            print(json.dumps(result,sort_keys=True,indent=2))
        finally:
            if p.poll() is None:
                p.terminate()
                p.wait(timeout=4)

def process(trace,counts):
    import struct
    blocks=[(int(pc,16),bytes.fromhex(t.replace(b'OBJD-T: ',b'').decode())) for pc,t in re.findall(rb'(?m)^0x([a-fA-F0-9]+): +\n((?:OBJD-T: [0-9A-Fa-f]+\n)+)',trace)]
    require(len(blocks)==trace.count(b'IN: ') and 1000<len(blocks)<50000, 'trace format')
    xaw=Path('/original/libXaw.so.7').read_bytes()
    target=xaw[0x24c38:0x24c68]
    require(hashlib.sha256(target).hexdigest()=='6037eae269d3954b81fac982347932814075eb6511a59a9697cd911638f84038','window')
    found=[(i,pc) for i,(pc,code) in enumerate(blocks) if code==target and pc%4096==0xc38]
    require(len(found)==1,'libXaw source')
    index,first=found[0]
    base=first-0x24c38
    spans=[(i,pc-base,code) for i,(pc,code) in enumerate(blocks) if 0<=pc-base<len(xaw)]
    require(all(xaw[o:o+len(t)]==t for _,o,t in spans),'Xaw code identity')
    raw=b''.join(struct.pack('<QQ',pc,len(code))+code for pc,code in blocks)
    report=sp.run(['/run/lift'],input=raw,stdout=sp.PIPE,check=True)
    stats=[list(map(int,r.split())) for r in report.stdout.splitlines()]
    require(len(stats)==len(blocks),'lift report')
    prev=sp.run(['/run/old'],input=raw,stdout=sp.PIPE,check=True)
    old=[list(map(int,r.split())) for r in prev.stdout.splitlines()]
    require(len(old)==len(stats),'shape')
    entries={pc for pc,_ in blocks}
    require(len(entries)==len(blocks) and entries==set(counts),'translation and entry PCs')
    loop=first+8
    require(dict(blocks).get(loop)==target[8:],'loop body')
    require([counts[i] for i in [first,loop,first+48]]==[1,31,1],'entry totals')
    require(hashlib.sha256(target[12:27]).hexdigest()=='f1b30103c93d35a34e8fca8c0d0a136fafaa9d2cd879dae1cd63bc1070862da1','G09 fingerprint')
    failures=[i for i,rec in enumerate(old) if rec[2]!=0]
    require(len(failures)==2 and {blocks[i][0] for i in failures}=={first,loop},'G09 stops')
    require(all(blocks[i][0]+old[i][0]==base+0x24c44 and old[i][2]==3
                for i in failures),'G09 stop offset')
    require(all(left==right for left,right in zip(old,stats) if left[2]==0),'unrelated change')
    require(all(code_len==len(t) and ins>0 and fail==0
                for (pc,t),(code_len,ins,fail) in zip(blocks,stats)),'new decode')
    require(stats[index]==[48,13,0] and stats[blocks.index((loop,target[8:]))]==[40,10,0],
            'G10 counts')
    return dict(blocks=len(blocks),entries=sum(counts.values()),xaw_verified_blocks=len(spans),
                translated_instruction_positions=sum(s[1] for s in stats),
                baseline_unsupported_blocks=len(failures),baseline_stop_offset="0x24c44",
                candidate_unsupported_blocks=0,first_block_instructions=13,loop_body_instructions=10,
                first_block_entries=counts[first],loop_back_entries=counts[loop],
                following_block_entries=counts[first+48],
                window_sha256=hashlib.sha256(target).hexdigest(),
                blocks_entered_with_word_imul=counts[first]+counts[loop])

if __name__=='__main__':
    work()
