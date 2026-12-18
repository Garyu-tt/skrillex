#!/usr/bin/env python3
import hashlib,json,os,subprocess,time
from pathlib import Path
BASE=Path(__file__).resolve().parent
SRC=BASE/'linux-source-6.12';OUT=BASE/'build-1';TOOLS=BASE/'tools'
OLD=Path('/srv/mirbi/memory/projects/exoboot-visual-20261217-3eb8805d/exodus-build/host-deps')
def sha(p):return hashlib.sha256(p.read_bytes()).hexdigest()
def environment():
 e=os.environ.copy();e.update({'PATH':str(BASE/'bin')+':'+str(TOOLS/'usr/bin')+':'+str(OLD/'usr/bin')+':/usr/bin:/bin','LD_LIBRARY_PATH':str(TOOLS/'usr/lib/x86_64-linux-gnu')+':'+str(OLD/'usr/lib/x86_64-linux-gnu'),'BISON_PKGDATADIR':str(TOOLS/'usr/share/bison'),'M4':str(TOOLS/'usr/bin/m4'),'LC_ALL':'C','TZ':'UTC','SOURCE_DATE_EPOCH':'0','KBUILD_BUILD_TIMESTAMP':'Thu Jan 1 00:00:00 UTC 1970','KBUILD_BUILD_USER':'exoboot','KBUILD_BUILD_HOST':'p0','KBUILD_BUILD_VERSION':'1','KCONFIG_NOTIMESTAMP':'1','PKG_CONFIG_SYSROOT_DIR':str(TOOLS),'PKG_CONFIG_LIBDIR':str(TOOLS/'usr/lib/x86_64-linux-gnu/pkgconfig')})
 return e
def make_args():
 return [str(TOOLS/'usr/bin/make'),'-C',str(SRC),'O='+str(OUT),'ARCH=x86_64','CC='+str(BASE/'bin/cc'),'HOSTCC='+str(BASE/'bin/cc'),'LD='+str(OLD/'usr/bin/ld'),'AR='+str(OLD/'usr/bin/ar'),'NM='+str(OLD/'usr/bin/nm'),'OBJCOPY='+str(OLD/'usr/bin/objcopy'),'OBJDUMP='+str(OLD/'usr/bin/objdump'),'STRIP='+str(OLD/'usr/bin/strip'),'HOSTCFLAGS=-O2 -I'+str(TOOLS/'usr/include'),'HOSTLDFLAGS=-L'+str(TOOLS/'usr/lib/x86_64-linux-gnu'),'KCFLAGS=-ffile-prefix-map='+str(SRC)+'=. -ffile-prefix-map='+str(OUT)+'=build']
def run(cmd,name):
 print('RUN',name,flush=True)
 with (BASE/'logs'/name).open('xb') as f:r=subprocess.run(cmd,env=environment(),stdout=f,stderr=subprocess.STDOUT)
 print('RC',name,r.returncode,flush=True)
 if r.returncode:raise RuntimeError('failed '+name)
def main():
 assert (BASE/'evidence/source-provenance.json').is_file()
 (BASE/'bin').mkdir();OUT.mkdir()
 wrapper=BASE/'bin/cc';wrapper.write_text('#!/bin/sh\nexec '+str(OLD/'usr/bin/gcc')+' --sysroot='+str(OLD)+' -B'+str(OLD/'usr/bin')+'/ "$@"\n');wrapper.chmod(0o755)
 run(make_args()+['tinyconfig'],'config-tiny.log')
 run(['sh',str(SRC/'scripts/kconfig/merge_config.sh'),'-m','-O',str(OUT),str(OUT/'.config'),str(BASE/'minimal.config')],'config-merge.log')
 run(make_args()+['olddefconfig'],'config-resolve.log')
 config=(OUT/'.config').read_text();values={}
 for line in config.splitlines():
  if line.startswith('CONFIG_') and '=' in line:k,v=line.split('=',1);values[k]=v
 required=['64BIT','X86_64','RELOCATABLE','KERNEL_LZ4','BLK_DEV_INITRD','RD_GZIP','BINFMT_ELF','BINFMT_SCRIPT','TTY','SERIAL_8250','SERIAL_8250_CONSOLE','EARLY_PRINTK','PROC_FS','SYSFS','DEVTMPFS','FUTEX','MULTIUSER','POSIX_TIMERS','HZ_100','HZ_PERIODIC']
 missing=[k for k in required if values.get('CONFIG_'+k)!='y'];assert not missing,missing
 tools={}
 for p in (OLD/'usr/bin/gcc',OLD/'usr/bin/as',OLD/'usr/bin/ld',OLD/'usr/libexec/gcc/x86_64-linux-gnu/14/cc1',OLD/'usr/libexec/gcc/x86_64-linux-gnu/14/collect2',TOOLS/'usr/bin/make',TOOLS/'usr/bin/bison',TOOLS/'usr/bin/flex',TOOLS/'usr/bin/bc',TOOLS/'usr/bin/lz4'):
  tools[str(p)]={'bytes':p.stat().st_size,'sha256':sha(p)}
 rec={'status':'CONFIG_READY_FOR_REVIEW','source_provenance_sha256':sha(BASE/'evidence/source-provenance.json'),'fragment_sha256':sha(BASE/'minimal.config'),'config_sha256':sha(OUT/'.config'),'make_arguments':make_args(),'environment':{k:v for k,v in environment().items() if k in ('PATH','LD_LIBRARY_PATH','BISON_PKGDATADIR','M4','LC_ALL','TZ','SOURCE_DATE_EPOCH','KBUILD_BUILD_TIMESTAMP','KBUILD_BUILD_USER','KBUILD_BUILD_HOST','KBUILD_BUILD_VERSION','KCONFIG_NOTIMESTAMP','PKG_CONFIG_SYSROOT_DIR','PKG_CONFIG_LIBDIR')},'tool_files':tools,'required_features':{k:values['CONFIG_'+k] for k in required},'kernel_executed':False,'system_install':False}
 (BASE/'evidence/configure.json').write_text(json.dumps(rec,sort_keys=True,indent=2)+'\n')
 print('CONFIG_READY',rec['config_sha256'],flush=True)
if __name__=='__main__':main()
