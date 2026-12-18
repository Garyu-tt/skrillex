#!/usr/bin/env python3
"""Package only static read receipts; no ELF payloads or guest runtime secrets."""
from pathlib import Path
import gzip,hashlib,io,json,tarfile,time
D=Path(__file__).resolve().parent;E=D/'export';E.mkdir()
def sha(b):return hashlib.sha256(b).hexdigest()
def put(name,b):
    p=E/name;p.parent.mkdir(parents=True,exist_ok=True);p.write_bytes(b)
def pack(name,source):put(name,gzip.compress((D/source).read_bytes(),compresslevel=9,mtime=0))
a=json.loads((D/'result.json').read_text());s=json.loads((D/'supplement-01/result.json').read_text());t=json.loads((D/'dependency-tail-01/result.json').read_text());p=json.loads((D/'package-status-corrected.json').read_text());deps=json.loads((D/'package-dependencies.json').read_text())
assert all(x.get('source_unchanged') for x in [a,s,t])
assert a['passed_static_dependency_scan'] and t['passed'] and deps['passed']
assert not s['additional_seed_objects_absent'] and all(x['match'] for x in s['package_md5_records'])
assert all(v and v['type']=='regular' for v in s['module_files'].values())
for name,source in [('raw/main-result.json.gz','result.json'),('raw/supplement-result.json.gz','supplement-01/result.json'),('raw/dependency-tail-result.json.gz','dependency-tail-01/result.json'),('raw/package-dependencies.json.gz','package-dependencies.json'),('raw/package-status-corrected.json.gz','package-status-corrected.json')]:pack(name,source)
status=(D/a['files']['/var/lib/dpkg/status']['local']).read_bytes();assert sha(status)==deps['status_sha256'];put('raw/dpkg-status.gz',gzip.compress(status,9,mtime=0))
for name in ['audit_image.py','supplement.py','dependency_tail.py','package_dependencies.py','package_dependencies_v2.py','export_evidence.py']:
    put('scripts/'+name,(D/name).read_bytes())
for name in ['launch.json','audit.stdout','audit.stderr','supplement-launch.json','supplement.stdout','supplement.stderr','dependency-tail-launch.json','dependency-tail.stdout','dependency-tail.stderr','package-dependencies-first-failure.json','package-dependencies-first-failure.stdout','package-dependencies-first-failure.stderr','package-dependencies-receipt.json','package-dependencies.stdout','package-dependencies.stderr','ldconfig-cache.stdout','ldconfig-cache.stderr','late-probes.json','unit-probes.json']:
    put('raw/'+name,(D/name).read_bytes())
records=io.BytesIO()
with tarfile.open(fileobj=records,mode='w') as archive:
    roots=[('main',D/'raw'),('supplement',D/'supplement-01/raw'),('tail',D/'dependency-tail-01/raw'),('',D/'late-probes'),('',D/'unit-probes')]
    for prefix,root in roots:
        for path in sorted(root.iterdir()):
            b=path.read_bytes();name=(prefix+'/' if prefix else '')+root.name+'/'+path.name
            item=tarfile.TarInfo(name);item.size=len(b);item.mode=0o644;item.mtime=0;archive.addfile(item,io.BytesIO(b))
put('raw/debugfs-records.tar.gz',gzip.compress(records.getvalue(),9,mtime=0))
selected=['plasma-desktop','plasma-workspace-wayland','plasma-workspace','kwin-wayland','kwin-common','sddm','xserver-xorg-core','xwayland','mesa-libgallium','libgl1-mesa-dri','libegl-mesa0','libgbm1','libdrm2','libpam-systemd','dbus-user-session','qtwayland5','libllvm20','libc6']
core_paths=['/usr/bin/sddm','/usr/bin/startplasma-wayland','/usr/bin/kwin_wayland_wrapper','/usr/bin/kwin_wayland','/usr/bin/plasmashell','/usr/bin/Xwayland','/usr/lib/x86_64-linux-gnu/libkwin.so.5.27.11','/usr/lib/x86_64-linux-gnu/libgallium-25.2.8-0ubuntu0.24.04.5.so','/usr/lib/x86_64-linux-gnu/dri/libdril_dri.so','/usr/lib/x86_64-linux-gnu/libEGL_mesa.so.0.0.0','/usr/lib/x86_64-linux-gnu/libgbm.so.1.0.0','/usr/lib/x86_64-linux-gnu/gbm/dri_gbm.so']
combined_graph={**a['elf_graph'],**s['additional_elfs'],**t['objects']}
summary={'schema':'p1-stock-graphics-readiness-summary-v1','created_utc':time.strftime('%Y-%m-%dT%H:%M:%SZ',time.gmtime()),'source_image':a['source_image'],'source_sha256':a['source_sha256'],'source_bytes':a['source_before']['st_size'],'source_identity':a['source_before'],'source_unchanged_all_three_full_hash_passes':True,'image_mounted':False,'image_writes':False,'guest_programs_executed':False,'static_result':'No absent required component found in the selected graphical stack; runtime graphics readiness is unproven.','counts':{'primary_elf_objects':len(a['elf_graph']),'primary_dt_needed_edges':sum(len(v.get('needed',[])) for v in a['elf_graph'].values()),'all_selected_elf_objects':len(combined_graph),'additional_elf_objects':len(s['additional_elfs']),'dependency_tail_objects':len(t['objects']),'selected_package_closure':len(deps['checked_packages']),'dependency_groups_checked':len(deps['checks']),'unique_version_comparisons':deps['comparison_count'],'installed_metadata_md5_matches':len(s['package_md5_records'])},'missing_seed_objects':a['missing_seed_objects']+s['additional_seed_objects_absent'],'unresolved_needed':a['unresolved_needed']+t['unresolved_needed'],'unsatisfied_package_dependencies':deps['unsatisfied'],'packages':{name:{k:p['packages'][name].get(k) for k in ['Version','Architecture','Status']} for name in selected},'core_file_hashes':{path:{k:a['files'][path][k] for k in ['bytes','sha256','md5']} for path in core_paths},'module_roots':s['module_roots'],'module_files':s['module_files'],'virtio_aliases':s['virtio_aliases'],'legacy_optional_packages_absent':[name for name in ['kwin-wayland-backend-drm','kwin-x11','dbus-x11'] if name not in p['packages']],'legacy_package_absence_interpretation':'The selected session is Plasma Wayland; KWin DRM is in libkwin; dbus-run-session and dbus-user-session are installed. These absent legacy/optional package names are not identified blockers.','analysis_parser_correction':deps['status_parser_note'],'scope_limits':['Static ELF lookup checks do not execute symbol version resolution, all QML/plugins, PAM, logind or session startup.','Kernel module registration, DRM nodes, VirGL capset negotiation and EGL context creation require the full guest run.','No guest frame, KWin session, renderer string or physical hardware acceleration is claimed by this audit.','The 45 MD5 matches compare to metadata inside the same image, not independent publisher signatures.']}
put('summary.json',(json.dumps(summary,indent=2)+'\n').encode())
put('selected-session-config.json',(json.dumps({path:value for path,value in a['config'].items() if any(token in path for token in ['sddm','plasma-workspace','plasma-kwin','plasma-plasmashell','50_mesa','/etc/environment','/home/p1/.profile'])},indent=2)+'\n').encode())
manifest={'schema':'p1-static-graphics-evidence-manifest-v1','files':{str(path.relative_to(E)):{'bytes':path.stat().st_size,'sha256':sha(path.read_bytes())} for path in sorted(E.rglob('*')) if path.is_file()}}
put('MANIFEST.json',(json.dumps(manifest,indent=2)+'\n').encode())
archive=io.BytesIO()
with tarfile.open(fileobj=archive,mode='w') as tar:
    for path in sorted(E.rglob('*')):
        if not path.is_file():continue
        b=path.read_bytes();item=tarfile.TarInfo(str(path.relative_to(E)));item.size=len(b);item.mode=0o644;item.mtime=0;tar.addfile(item,io.BytesIO(b))
blob=gzip.compress(archive.getvalue(),9,mtime=0);(D/'evidence-export.tar.gz').write_bytes(blob)
print(json.dumps({'files':len(manifest['files']),'bundle_bytes':len(blob),'bundle_sha256':sha(blob),'summary':summary['counts']},indent=2))
