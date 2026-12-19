#!/usr/bin/env python3
"""Read an existing ext4 image; never mount it or execute its ELF files."""
from pathlib import Path, PurePosixPath
from collections import deque
import fcntl, hashlib, json, os, re, resource, stat, struct, subprocess, time, traceback

D = Path(__file__).resolve().parent
IMAGE = Path('/srv/mirbi/memory/projects/p1-a6a743/stock-desktop-hosted-01/inputs/ubuntu-desktop.ext4')
EXPECTED = '32cf6249beec88a14072c836c8da97bfd145e6f7ecbd71a21310e3988010b202'
resource.setrlimit(resource.RLIMIT_CORE, (0, 0))
resource.setrlimit(resource.RLIMIT_AS, (768*1024**2, 768*1024**2))
os.nice(10)

def sha(data): return hashlib.sha256(data).hexdigest()
def identity(s):
    return {k:getattr(s,k) for k in ('st_dev','st_ino','st_mode','st_size','st_mtime_ns','st_ctime_ns')}
def hash_fd(fd):
    h=hashlib.sha256(); offset=0
    while True:
        data=os.pread(fd,4*1024**2,offset)
        if not data:return h.hexdigest()
        h.update(data);offset+=len(data)

class Image:
    def __init__(self):
        self.fd=os.open(IMAGE,os.O_RDONLY|os.O_NOFOLLOW|os.O_CLOEXEC)
        fcntl.flock(self.fd,fcntl.LOCK_SH|fcntl.LOCK_NB)
        assert stat.S_ISREG(os.fstat(self.fd).st_mode)
        self.before=identity(os.fstat(self.fd)); self.stats={};self.links={};self.data={};self.commands=[]
        self.total_bytes=0
        (D/'raw').mkdir();(D/'extracted').mkdir()
        assert (fcntl.fcntl(self.fd,fcntl.F_GETFL)&os.O_ACCMODE)==os.O_RDONLY
        self.source_sha256=hash_fd(self.fd);assert self.source_sha256==EXPECTED
    def command(self,query):
        n=len(self.commands);args=['/usr/sbin/debugfs','-R',query,'/proc/self/fd/'+str(self.fd)]
        r=subprocess.run(args,pass_fds=(self.fd,),capture_output=True,timeout=20)
        (D/'raw'/('%04d.stdout'%n)).write_bytes(r.stdout)
        (D/'raw'/('%04d.stderr'%n)).write_bytes(r.stderr)
        self.commands.append({'query':query,'argv':args,'exit_code':r.returncode,
          'stdout':'raw/%04d.stdout'%n,'stdout_sha256':sha(r.stdout),
          'stderr':'raw/%04d.stderr'%n,'stderr_sha256':sha(r.stderr)})
        assert r.returncode==0,(query,r.stderr.decode())
        return r.stdout.decode()
    def inode(self,path):
        assert re.fullmatch(r'/[A-Za-z0-9_./+@:=,-]*',path),path
        if path not in self.stats:
            s=self.command('stat '+path)
            m=re.search(r'Inode:\s+(\d+)\s+Type:\s+(\w+)\s+Mode:\s+([0-7]+)',s)
            if not m:self.stats[path]=None
            else:
                z=re.search(r'User:\s+(\d+)\s+Group:\s+(\d+).*?Size:\s+(\d+)',s)
                item={'inode':int(m[1]),'type':m[2],'mode':int(m[3],8),'uid':int(z[1]),'gid':int(z[2]),'bytes':int(z[3])}
                if m[2]=='symlink':
                    link=re.search(r'Fast link dest: "(.*)"',s)
                    assert link,'Long symlink needs separate reader: '+path
                    item['target']=link[1]
                self.stats[path]=item
        return self.stats[path]
    def resolve(self,path):
        assert path.startswith('/')
        todo=deque(PurePosixPath(path).parts[1:]);done=[];hops=0
        while todo:
            part=todo.popleft()
            if part=='.':continue
            if part=='..':
                if done:done.pop()
                continue
            current='/'+ '/'.join(done+[part]);entry=self.inode(current)
            if entry is None:return None
            if entry['type']=='symlink':
                hops+=1;assert hops<=40,'symlink loop'
                target=PurePosixPath(entry['target']);pieces=list(target.parts)
                if target.is_absolute():done=[];pieces=pieces[1:]
                todo=deque(pieces+list(todo));self.links[current]=entry['target']
            else:
                if todo:assert entry['type']=='directory',current
                done.append(part)
        return '/'+ '/'.join(done)
    def listing(self,path):
        p=self.resolve(path)
        if p is None:return []
        assert self.inode(p)['type']=='directory'
        result=[]
        for line in self.command('ls -p '+p).splitlines():
            fields=line.split('/')
            if len(fields)>=7 and fields[5] not in ('.','..'):
                result.append({'name':fields[5],'inode':int(fields[1]),'mode':int(fields[2],8),
                               'bytes':int(fields[6]) if fields[6] else None})
        return result
    def read(self,path):
        p=self.resolve(path)
        if p is None:return None,None
        entry=self.inode(p);assert entry['type']=='regular',p
        if p not in self.data:
            assert entry['bytes']<=256*1024**2,p
            out=D/'extracted'/p.lstrip('/');out.parent.mkdir(parents=True,exist_ok=True)
            assert not out.exists()
            self.command('dump '+p+' '+str(out))
            b=out.read_bytes();assert len(b)==entry['bytes'],p
            self.total_bytes+=len(b);assert self.total_bytes<=768*1024**2
            self.data[p]={'bytes':len(b),'sha256':sha(b),'md5':hashlib.md5(b).hexdigest(),'inode':entry['inode'],'mode':entry['mode'],'local':str(out.relative_to(D))}
        return p,(D/self.data[p]['local']).read_bytes()

def elf(blob):
    if not blob.startswith(b'\x7fELF'):
        return {'kind':'script' if blob.startswith(b'#!') else 'data',
                'first_line':blob.split(b'\n',1)[0].decode(errors='replace')[:200]}
    assert len(blob)>=64 and blob[:7]==b'\x7fELF\x02\x01\x01'
    h=struct.unpack_from('<16sHHIQQQIHHHHHH',blob);assert h[2]==62
    assert h[9]>=56 and h[5]+h[9]*h[10]<=len(blob)
    ph=[struct.unpack_from('<IIQQQQQQ',blob,h[5]+i*h[9]) for i in range(h[10])]
    for x in ph:assert x[2]+x[5]<=len(blob)
    def offset(v,n):
        for x in ph:
            if x[0]==1 and x[3]<=v and v+n<=x[3]+x[5]:return x[2]+v-x[3]
        raise ValueError('ELF virtual range not file-backed')
    dynamic=[]
    for x in ph:
        if x[0]==2:
            for i in range(x[2],x[2]+x[5],16):
                tag,value=struct.unpack_from('<qQ',blob,i)
                if not tag:break
                dynamic.append((tag,value))
    def cstring(table,i):
        assert 0<=i<len(table);end=table.index(0,i);return table[i:end].decode()
    tags=dict(dynamic);strings=b''
    if 5 in tags:
        o=offset(tags[5],tags[10]);strings=blob[o:o+tags[10]]
    result={'kind':'ELF64-LSB-x86-64','type':h[1],
        'needed':[cstring(strings,v) for t,v in dynamic if t==1],
        'rpath':cstring(strings,tags[15]) if 15 in tags else None,
        'runpath':cstring(strings,tags[29]) if 29 in tags else None,
        'soname':cstring(strings,tags[14]) if 14 in tags else None,
        'interpreter':next((blob[x[2]:x[2]+x[5]].rstrip(b'\0').decode() for x in ph if x[0]==3),None)}
    exports=[]
    if h[11]>=64 and h[6]+h[11]*h[12]<=len(blob):
        sh=[struct.unpack_from('<IIQQQQIIQQ',blob,h[6]+i*h[11]) for i in range(h[12])]
        for x in sh:
            if x[1]!=11:continue
            st=sh[x[6]];table=blob[st[4]:st[4]+st[5]];assert x[9]>=24
            for o in range(x[4],x[4]+x[5],x[9]):
                name,info,other,section,value,size=struct.unpack_from('<IBBHQQ',blob,o)
                n=cstring(table,name)
                if section and re.search(r'virgl|virtio|dril|gbm_create_device|eglGetProcAddress|drmGetVersion',n,re.I):exports.append(n)
    result['selected_defined_exports']=exports
    if any(n in blob for n in [b'virgl',b'virtio_gpu']):
        selected=set()
        for match in re.finditer(rb'[ -~]{5,180}',blob):
            value=match[0]
            if b'virgl' in value.lower() or b'virtio_gpu' in value.lower():
                selected.add(value.decode(errors='replace'))
                if len(selected)>=60:break
        result['selected_driver_strings']=sorted(selected)
    return result

CONFIGS=[
 '/etc/environment','/etc/profile','/home/p1/.profile','/home/p1/.bashrc',
 '/etc/sddm.conf.d/10-p1-software-control.conf','/etc/X11/default-display-manager',
 '/usr/share/wayland-sessions/plasmawayland.desktop','/usr/share/xsessions/plasma.desktop',
 '/usr/share/sddm/scripts/wayland-session','/usr/lib/x86_64-linux-gnu/libexec/plasma-dbus-run-session-if-needed',
 '/usr/lib/systemd/system/sddm.service','/usr/lib/systemd/user/plasma-kwin_wayland.service',
 '/usr/lib/systemd/user/plasma-workspace-wayland.target','/usr/lib/systemd/user/plasma-workspace.target',
 '/usr/lib/systemd/user/plasma-plasmashell.service','/etc/pam.d/sddm-autologin','/etc/pam.d/common-session',
 '/usr/share/glvnd/egl_vendor.d/50_mesa.json','/boot/config-6.8.0-151-generic',
 '/usr/lib/udev/rules.d/50-udev-default.rules','/usr/lib/udev/rules.d/70-uaccess.rules',
 '/etc/passwd','/etc/group','/etc/nsswitch.conf']
DIRS=['/usr/lib/x86_64-linux-gnu/dri','/usr/lib/x86_64-linux-gnu/gbm',
 '/usr/lib/x86_64-linux-gnu/qt5/plugins/platforms','/usr/lib/x86_64-linux-gnu/qt5/plugins/kwin/plugins',
 '/etc/profile.d','/etc/environment.d','/usr/lib/environment.d','/etc/systemd/user.conf.d',
 '/etc/systemd/system/sddm.service.d','/etc/systemd/user','/home/p1/.config/environment.d',
 '/home/p1/.config/plasma-workspace/env','/etc/xdg/plasma-workspace/env']
ROOTS=['/usr/bin/sddm','/usr/bin/sddm-greeter','/usr/lib/x86_64-linux-gnu/sddm/sddm-helper',
 '/usr/lib/x86_64-linux-gnu/sddm/sddm-helper-start-wayland','/usr/bin/startplasma-wayland',
 '/usr/bin/kwin_wayland_wrapper','/usr/bin/kwin_wayland','/usr/bin/plasmashell','/usr/bin/Xwayland',
 '/usr/lib/xorg/Xorg','/usr/bin/dbus-run-session','/usr/bin/dbus-daemon','/usr/bin/bash',
 '/usr/lib/x86_64-linux-gnu/libEGL.so.1','/usr/lib/x86_64-linux-gnu/libEGL_mesa.so.0',
 '/usr/lib/x86_64-linux-gnu/libGLX_mesa.so.0','/usr/lib/x86_64-linux-gnu/libGL.so.1',
 '/usr/lib/x86_64-linux-gnu/libgbm.so.1','/usr/lib/x86_64-linux-gnu/libdrm.so.2',
 '/usr/lib/x86_64-linux-gnu/gbm/dri_gbm.so','/usr/lib/x86_64-linux-gnu/dri/virtio_gpu_dri.so',
 '/usr/lib/x86_64-linux-gnu/qt5/plugins/platforms/libqwayland-egl.so',
 '/usr/lib/x86_64-linux-gnu/qt5/plugins/platforms/libqwayland-generic.so',
 '/usr/lib/x86_64-linux-gnu/qt5/plugins/platforms/libqxcb.so']

started=time.monotonic();reader=None;report={'schema':'p1-stock-graphics-static-audit-v1','whole_guest_executed':False,'mounts':[],'image_writes':False}
try:
    reader=Image();report['source_image']=str(IMAGE);report['source_before']=reader.before;report['source_sha256']=reader.source_sha256
    config={};missing=[]
    listings={p:reader.listing(p) for p in DIRS}
    config_paths=list(CONFIGS)
    for directory in DIRS:
        if directory.startswith(('/etc/','/home/','/usr/lib/environment')):
            for e in listings[directory]:
                if stat.S_ISREG(e['mode']) or stat.S_ISLNK(e['mode']):config_paths.append(directory+'/'+e['name'])
    for p in dict.fromkeys(config_paths):
        resolved,data=reader.read(p)
        if resolved:config[p]={'resolved':resolved,'text':data.decode()}
        else:missing.append(p)
    _,raw=reader.read('/var/lib/dpkg/status');packages={}
    for block in raw.decode().split('\n\n'):
        fields={};last=None
        for line in block.splitlines():
            if line.startswith((' ','\t')) and last:fields[last]+=' '+line.strip()
            elif ': ' in line:last,v=line.split(': ',1);fields[last]=v
        if 'Package' in fields:packages[fields['Package']]=fields
    cache_path,_=reader.read('/etc/ld.so.cache')
    cp=subprocess.run(['/sbin/ldconfig','-p','-C',str(D/reader.data[cache_path]['local'])],capture_output=True,timeout=20)
    assert cp.returncode==0
    (D/'ldconfig-cache.stdout').write_bytes(cp.stdout);(D/'ldconfig-cache.stderr').write_bytes(cp.stderr)
    cache={}
    for name,abi,path in re.findall(r'^\s*(\S+) \(([^)]+)\) => (\S+)$',cp.stdout.decode(),re.M):
        if 'x86-64' in abi:cache.setdefault(name,[]).append(path)
    todo=deque(ROOTS);graph={};missing_roots=[];unresolved=[]
    while todo:
        requested=todo.popleft();path,blob=reader.read(requested)
        if path is None:
            missing_roots.append(requested);continue
        if path in graph:continue
        assert len(graph)<512,'dependency graph cap'
        info=elf(blob);info['requested']=requested;graph[path]=info
        if info['kind']!='ELF64-LSB-x86-64':continue
        info['resolved_needed']={}
        if info['interpreter']:todo.append(info['interpreter'])
        paths=[]
        for d in (info['runpath'] or info['rpath'] or '').split(':'):
            if d:
                d=d.replace('${ORIGIN}',str(PurePosixPath(path).parent)).replace('$ORIGIN',str(PurePosixPath(path).parent))
                if '$' not in d and d.startswith('/'):paths.append(d)
        for name in info['needed']:
            assert re.fullmatch(r'[A-Za-z0-9_+.,@=-]+',name),name
            candidates=[d+'/'+name for d in paths]+cache.get(name,[])+[d+'/'+name for d in ['/lib/x86_64-linux-gnu','/usr/lib/x86_64-linux-gnu','/lib','/usr/lib']]
            found=next((x for x in candidates if reader.resolve(x) is not None),None)
            info['resolved_needed'][name]=found
            if found:todo.append(found)
            else:unresolved.append({'object':path,'needed':name,'candidates':candidates})
        if len(graph)%25==0:(D/'progress.json').write_text(json.dumps({'objects':len(graph),'bytes_extracted':reader.total_bytes,'elapsed_seconds':time.monotonic()-started})+'\n')
    report.update(config=config,optional_config_paths_absent=missing,directory_inventory=listings,
                  packages=packages,elf_graph=graph,missing_seed_objects=missing_roots,unresolved_needed=unresolved)
    report['passed_static_dependency_scan']=not missing_roots and not unresolved
except BaseException:
    report['error']=traceback.format_exc()
finally:
    if reader:
        report['source_after']=identity(os.fstat(reader.fd))
        report['source_final_sha256']=hash_fd(reader.fd)
        report['source_unchanged']=(report['source_after']==reader.before and report['source_final_sha256']==EXPECTED)
        report['files']=reader.data;report['symlinks']=reader.links;report['stat_inventory']=reader.stats
        report['commands']=reader.commands;os.close(reader.fd)
    report['elapsed_seconds']=time.monotonic()-started
    (D/'result.json').write_text(json.dumps(report,indent=2)+'\n')
    print(json.dumps({k:v for k,v in report.items() if k not in ['config','directory_inventory','packages','elf_graph','files','symlinks','stat_inventory','commands']},indent=2),flush=True)
    if 'error' in report:raise SystemExit(1)
