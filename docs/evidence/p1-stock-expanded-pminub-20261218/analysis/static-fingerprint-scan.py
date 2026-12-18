#!/usr/bin/env python3
"""Read-only, bounded static ELF fingerprint comparison; no guest memory read."""
import argparse, hashlib, json, os, stat, struct, time
from pathlib import Path
p=argparse.ArgumentParser()
p.add_argument('root',type=Path)
p.add_argument('--sha256',required=True)
p.add_argument('--length',type=int,required=True)
p.add_argument('--page-offset',type=lambda x:int(x,0),required=True)
a=p.parse_args()
assert len(a.sha256)==64 and all(c in '0123456789abcdef' for c in a.sha256)
assert 1<=a.length<=15 and 0<=a.page_offset<4096
root=a.root.resolve(strict=True)
start=time.monotonic()
seen=set(); elf=[]; matches=[]; errors=[]; skipped={}
def skip(name): skipped[name]=skipped.get(name,0)+1
for d,dirs,names in os.walk(root,followlinks=False):
 dirs.sort(); names.sort()
 for name in names:
  path=Path(d)/name
  s=path.lstat()
  if not stat.S_ISREG(s.st_mode): skip('nonregular-or-symlink'); continue
  identity=(s.st_dev,s.st_ino)
  if identity in seen: skip('duplicate-inode'); continue
  seen.add(identity)
  if s.st_size<64: skip('short'); continue
  if s.st_size>256*1024*1024:
   errors.append({'path':str(path.relative_to(root)),'error':'over256MiB'}); continue
  with path.open('rb') as f:
   head=f.read(64)
   if head[:7]!=b'\x7fELF\x02\x01\x01': skip('not-ELF64LE'); continue
   h=struct.unpack('<16sHHIQQQIHHHHHH',head)
   if h[1] not in (2,3) or h[2]!=62: skip('not-x86_64-EXEC-DYN'); continue
   data=head+f.read()
  if len(data)!=s.st_size: errors.append({'path':str(path),'error':'size-changed'}); continue
  if h[9]<56 or h[9]>256 or h[10]>65535 or h[5]+h[9]*h[10]>len(data):
   errors.append({'path':str(path),'error':'program-header-bounds'}); continue
  item={'path':str(path.relative_to(root)),'bytes':len(data),
        'sha256':hashlib.sha256(data).hexdigest(),'windows_compared':0}
  for i in range(h[10]):
   ph=struct.unpack_from('<IIQQQQQQ',data,h[5]+i*h[9])
   typ,flags,off,va,pa,fs,ms,align=ph
   if typ!=1 or not flags&1: continue
   if off+fs>len(data) or fs>ms:
    errors.append({'path':item['path'],'error':'executable-segment-bounds','phdr':i}); continue
   first=va+((a.page_offset-va)%4096)
   for addr in range(first,va+fs-a.length+1,4096):
    fileoff=off+addr-va; code=data[fileoff:fileoff+a.length]
    item['windows_compared']+=1
    if hashlib.sha256(code).hexdigest()==a.sha256:
     matches.append({'path':item['path'],'elf_sha256':item['sha256'],
       'file_offset':hex(fileoff),'virtual_address':hex(addr),'phdr':i,
       'window_length':len(code),'window_sha256':a.sha256})
  after=path.stat()
  if (after.st_dev,after.st_ino,after.st_size,after.st_mtime_ns)!=(s.st_dev,s.st_ino,s.st_size,s.st_mtime_ns):
   errors.append({'path':item['path'],'error':'identity-changed'})
  elf.append(item)
print(json.dumps({'root':str(root),'sha256':a.sha256,'window_length':a.length,
 'page_offset':hex(a.page_offset),'constraint':'PT_LOAD PF_X, file-backed complete window, page-aligned load bias',
 'unique_regular_files':len(seen),'elf_files':elf,'skipped':skipped,'errors':errors,
 'matches':matches,'seconds':time.monotonic()-start},indent=2))
raise SystemExit(bool(errors))
