#!/usr/bin/env python3
import hashlib,json,os,subprocess,tarfile,time,urllib.request
from pathlib import Path
BASE=Path('/srv/mirbi/memory/projects/exoboot-skrillex-b130-20261217-cab492/p0-tiny-linux-6.12.117')
META=BASE.parent/'p0-shell-input-0614b9b/metadata'
WANT={'linux-source-6.12','make','bc','bison','flex','m4','libelf-dev','libelf1t64','zlib1g-dev','libzstd-dev'}
def digest(p):
 h=hashlib.sha256()
 with p.open('rb') as f:
  for b in iter(lambda:f.read(1048576),b''): h.update(b)
 return h.hexdigest()
def main():
 BASE.mkdir()
 (BASE/'debs').mkdir();(BASE/'tools').mkdir();(BASE/'source-package').mkdir();(BASE/'logs').mkdir();(BASE/'evidence').mkdir()
 assert digest(META/'InRelease')=='bfacad4ca61899ce20d4a0d439f29339f66541561b67506364efb88e27dee870'
 assert digest(META/'Packages')=='2efd6103f013081f8118f4c9f228739bc97bff2e4e1de496f80458c7e72a24ac'
 found={}
 with (META/'Packages').open() as f:
  block=[]
  for line in f:
   if line.strip():block.append(line.rstrip('\n'));continue
   fields={}
   for item in block:
    if item and not item[0].isspace() and ': ' in item:
     k,v=item.split(': ',1);fields[k]=v
   if fields.get('Package') in WANT:
    found[fields['Package']]=fields
    (BASE/'evidence'/('package-'+fields['Package']+'.txt')).write_text('\n'.join(block)+'\n')
   block=[]
 assert set(found)==WANT
 receipts=[]
 for name in sorted(found):
  item=found[name];url='https://deb.debian.org/debian/'+item['Filename'];target=BASE/'debs'/Path(item['Filename']).name
  print('DOWNLOAD',name,item['Version'],item['Size'],flush=True)
  part=target.with_name(target.name+'.part')
  with urllib.request.urlopen(url,timeout=60) as response,part.open('xb') as f:
   while True:
    data=response.read(1048576)
    if not data:break
    f.write(data)
  if part.stat().st_size!=int(item['Size']) or digest(part)!=item['SHA256']:raise RuntimeError('package checksum mismatch '+name)
  part.rename(target)
  dest=BASE/('source-package' if name=='linux-source-6.12' else 'tools')
  subprocess.run(['dpkg-deb','--extract',str(target),str(dest)],check=True)
  receipts.append({'package':name,'version':item['Version'],'url':url,'bytes':target.stat().st_size,'sha256':item['SHA256']})
  print('VERIFIED_EXTRACTED',name,flush=True)
 source=BASE/'source-package/usr/src/linux-source-6.12.tar.xz'
 print('EXTRACT_SOURCE',source.stat().st_size,digest(source),flush=True)
 with tarfile.open(source) as archive:archive.extractall(BASE,filter='data')
 manifest={'status':'SOURCE_AND_TASK_LOCAL_TOOLS_READY','source_package':'linux-source-6.12','source_version':found['linux-source-6.12']['Version'],'source_tar':{'path':str(source),'bytes':source.stat().st_size,'sha256':digest(source)},'source_directory':str(BASE/'linux-source-6.12'),'package_receipts':receipts,'authentication':{'inrelease_sha256':digest(META/'InRelease'),'packages_sha256':digest(META/'Packages'),'previous_signature_verification':str(META/'signature-verification.log'),'keyring_sha256':digest(META/'debian-archive-keyring.pgp')},'system_install':False,'kernel_execution':False}
 (BASE/'evidence/source-provenance.json').write_text(json.dumps(manifest,sort_keys=True,indent=2)+'\n')
 print('READY',str(BASE),flush=True)
if __name__=='__main__':
 try: main()
 except BaseException as e:
  if BASE.exists():(BASE/'prepare-failure.txt').write_text(repr(e)+'\n')
  raise
