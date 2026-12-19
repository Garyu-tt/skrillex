#!/usr/bin/env python3
"""Additional read-only image checks, using the frozen static-audit reader."""
from pathlib import Path
import hashlib, json, os, re, time, traceback

BASE=Path(__file__).resolve().parent
HELPER=BASE/'audit_image.py'
assert hashlib.sha256(HELPER.read_bytes()).hexdigest()=='b16389e2a950997cc764d126ebf6b5db0a160c5e4101ee70b444f91a4d7acae6'
prefix=HELPER.read_text().split('started=time.monotonic();reader=None;',1)[0]
ns={'__file__':str(HELPER),'__name__':'audit_reader_only'}
exec(compile(prefix,str(HELPER),'exec'),ns)
D=BASE/'supplement-01';D.mkdir();ns['D']=D
original=json.loads((BASE/'result.json').read_text())
assert original['source_unchanged'] and original['passed_static_dependency_scan']
reader=None;started=time.monotonic();report={'schema':'p1-stock-graphics-supplement-v1','whole_guest_executed':False,'mounts':[],'image_writes':False,'main_result_sha256':hashlib.sha256((BASE/'result.json').read_bytes()).hexdigest()}
packages=['kwin-wayland','kwin-common','plasma-workspace-wayland','plasma-workspace','plasma-desktop','sddm','xserver-xorg-core','xwayland','mesa-libgallium','libgl1-mesa-dri','libegl-mesa0','libgbm1','libdrm2','libpam-systemd','dbus-user-session','qtwayland5','libegl1','libglx-mesa0','libgl1','libllvm20','libqt5core5t64','libqt5gui5t64','libqt5waylandclient5','libqt5waylandcompositor5','libc6','libepoxy0']
try:
    reader=ns['Image']();report['source_before']=reader.before;report['source_sha256']=reader.source_sha256
    kroot='/usr/lib/modules/6.8.0-151-generic'
    listings={p:reader.listing(p) for p in [kroot+'/kernel/drivers/gpu/drm/virtio',kroot+'/kernel/drivers/virtio','/etc/modprobe.d','/etc/X11/xorg.conf.d','/usr/lib/xorg/modules/drivers','/usr/lib/xorg/modules','/usr/lib/x86_64-linux-gnu/security','/usr/lib/x86_64-linux-gnu/qt5/qml/org/kde/plasma/core']}
    texts={};absent=[]
    paths=[kroot+'/modules.dep',kroot+'/modules.alias',kroot+'/modules.builtin','/etc/X11/xorg.conf','/etc/pam.d/common-auth','/etc/pam.d/common-account','/etc/pam.d/common-session','/etc/pam.d/sddm-autologin','/usr/lib/systemd/system/systemd-logind.service','/usr/lib/systemd/user/dbus.service','/usr/share/wayland-sessions/plasmawayland.desktop']
    for directory in ['/etc/modprobe.d','/etc/X11/xorg.conf.d']:
        for entry in listings[directory]:
            if entry['mode']&0o170000 in (0o100000,0o120000):paths.append(directory+'/'+entry['name'])
    for path in paths:
        resolved,b=reader.read(path)
        if resolved:texts[path]={'resolved':resolved,'text':b.decode()}
        else:absent.append(path)
    module_map={}
    for line in texts.get(kroot+'/modules.dep',{}).get('text','').splitlines():
        name,dependencies=line.split(':',1);module_map[name]=dependencies.split()
    module_roots=[p for p in module_map if p.endswith(('/virtio-gpu.ko.zst','/virtio_input.ko.zst'))]
    required=set(module_roots)
    for p in module_roots:required.update(module_map[p])
    module_files={p:reader.inode(kroot+'/'+p) for p in sorted(required)}
    aliases=[line for line in texts.get(kroot+'/modules.alias',{}).get('text','').splitlines() if line.endswith((' virtio_gpu',' virtio_input'))]
    md5_records=[];md5_metadata_missing=[]
    for package in packages:
        fields=original['packages'][package]
        candidates=['/var/lib/dpkg/info/'+package+':'+fields['Architecture']+'.md5sums','/var/lib/dpkg/info/'+package+'.md5sums']
        resolved=None;data=None
        for candidate in candidates:
            resolved,data=reader.read(candidate)
            if resolved:break
        if not resolved:md5_metadata_missing.append(package);continue
        for line in data.decode().splitlines():
            expected,path=line.split(None,1)
            path='/'+path.lstrip('/')
            if path not in original['files'] and not any(path.startswith(p) for p in ['/lib/','/bin/','/sbin/']):continue
            canonical=reader.resolve(path)
            if canonical in original['files']:
                actual=original['files'][canonical]['md5']
                md5_records.append({'package':package,'path':path,'canonical':canonical,'expected':expected,'actual':actual,'match':actual==expected})
    elfs={};additional_missing=[]
    for path in ['/usr/lib/xorg/modules/drivers/modesetting_drv.so','/usr/lib/xorg/modules/libglamoregl.so','/usr/lib/x86_64-linux-gnu/security/pam_systemd.so','/usr/lib/x86_64-linux-gnu/security/pam_loginuid.so','/usr/lib/x86_64-linux-gnu/qt5/qml/org/kde/plasma/core/libcorebindingsplugin.so']:
        canonical,blob=reader.read(path)
        if canonical:elfs[canonical]=ns['elf'](blob)
        else:additional_missing.append(path)
    kwin_path=next(p for p in original['files'] if '/libkwin.so.' in p)
    blob=(BASE/original['files'][kwin_path]['local']).read_bytes()
    kwin_tokens=sorted(set(m[0].decode() for m in re.finditer(rb'[ -~]{8,180}',blob) if any(s in m[0] for s in [b'DrmBackend',b'kwin_wayland_drm',b'KWIN_DRM_',b'gbm_create_device'])))
    report.update(directory_inventory=listings,texts=texts,optional_paths_absent=absent,module_roots=module_roots,module_files=module_files,virtio_aliases=aliases,package_md5_records=md5_records,package_md5_metadata_absent=md5_metadata_missing,additional_elfs=elfs,additional_seed_objects_absent=additional_missing,kwin_backend_tokens=kwin_tokens)
except BaseException:
    report['error']=traceback.format_exc()
finally:
    if reader:
        report['source_after']=ns['identity'](os.fstat(reader.fd));report['source_final_sha256']=ns['hash_fd'](reader.fd)
        report['source_unchanged']=report['source_after']==reader.before and report['source_final_sha256']==ns['EXPECTED']
        report['files']=reader.data;report['symlinks']=reader.links;report['stat_inventory']=reader.stats;report['commands']=reader.commands;os.close(reader.fd)
    report['elapsed_seconds']=time.monotonic()-started
    (D/'result.json').write_text(json.dumps(report,indent=2)+'\n')
    print(json.dumps({k:v for k,v in report.items() if k not in ['texts','directory_inventory','package_md5_records','kwin_backend_tokens','additional_elfs','files','symlinks','stat_inventory','commands']},indent=2),flush=True)
    if 'error' in report:raise SystemExit(1)
