#!/usr/bin/env python3
"""Read immutable original ELF notes and emit a small, reproducible ISA receipt."""
import argparse, hashlib, json, os, stat, struct
from pathlib import Path
p=argparse.ArgumentParser()
p.add_argument("--loader", required=True);p.add_argument("--libc", required=True);p.add_argument("--output",required=True)
a=p.parse_args()
out=Path(a.output);out.mkdir(exist_ok=False)
records=[]
for kind, name, wanted in [
 ("loader",a.loader,"cd4df4f3c7b83673d61189bf2eaebd33ca4f2853ab9772b8a25e025ef99b1e81"),
 ("libc",a.libc,"8db37cf3f2169f59a0f07ef1fea308c35656668c64c8ff294e1860f4121eb161")]:
 fd=os.open(name,os.O_RDONLY|os.O_NOFOLLOW)
 before=os.fstat(fd);assert stat.S_ISREG(before.st_mode) and before.st_size<16*1024**2
 with os.fdopen(fd,"rb") as f: b=f.read();after=os.fstat(f.fileno())
 assert len(b)==before.st_size and before==after and hashlib.sha256(b).hexdigest()==wanted
 assert b[:7]==b"\x7fELF\x02\x01\x01" and struct.unpack_from("<H",b,18)[0]==62
 phoff=struct.unpack_from("<Q",b,32)[0];ents,nph=struct.unpack_from("<HH",b,54)
 assert ents==56 and nph<=128 and phoff+ents*nph<=len(b)
 notes=[]
 for i in range(nph):
  typ,flags,fo,va,pa,fs,ms,al=struct.unpack_from("<IIQQQQQQ",b,phoff+ents*i)
  if typ!=4:continue
  assert fo+fs<=len(b);end=fo+fs;k=fo
  while k+12<=end:
   ns,ds,t=struct.unpack_from("<III",b,k);d=(k+12+ns+3)&~3
   assert k+12+ns<=end and d+ds<=end
   owner=b[k+12:k+12+ns];desc=b[d:d+ds];record={"offset":k,"type":t,"owner_hex":owner.hex(),"descriptor_hex":desc.hex()}
   if owner==b"GNU\0" and t==5:
    props=[];pos=0
    while pos<len(desc):
     assert pos+8<=len(desc);ptype,size=struct.unpack_from("<II",desc,pos);begin=pos+8;limit=begin+size
     assert limit<=len(desc);payload=desc[begin:limit]
     props.append({"type":ptype,"size":size,"data_hex":payload.hex(),"uint32":struct.unpack("<I",payload)[0] if size==4 else None})
     pos=(limit+7)&~7;assert pos<=len(desc)
    record["properties"]=props
   notes.append(record);k=(d+ds+3)&~3
 rec={"kind":kind,"path":name,"bytes":len(b),"sha256":wanted,"identity_unchanged":True,"notes":notes,
      "version_strings":[s.decode(errors="replace") for s in b.split(b"\0") if b"Ubuntu GLIBC" in s]}
 records.append(rec)
 if kind=="libc":
  needed=[x["uint32"] for n in notes for x in n.get("properties",[]) if x["type"]==0xc0008002]
  assert needed==[1]
(out/"inputs.json").write_text(json.dumps({"schema":"p1-original-ubuntu-elf-isa-notes-v1","guest_changed":False,"records":records},indent=2)+"\n")
print(json.dumps({"output":str(out),"libc_needed":1,"input_digests_verified":True}))
