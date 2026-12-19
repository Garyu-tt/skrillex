#!/usr/bin/env python3
"""Verify the saved static graphics audit without opening a guest disk."""
from pathlib import Path
import gzip,hashlib,io,json,sys,tarfile

D=Path(sys.argv[1]) if len(sys.argv)>1 else Path(__file__).resolve().parent
sha=lambda b:hashlib.sha256(b).hexdigest()
manifest=json.loads((D/'MANIFEST.json').read_text())
for path,expected in manifest['files'].items():
    raw=(D/path).read_bytes()
    assert len(raw)==expected['bytes'] and sha(raw)==expected['sha256'],path
def load(name):
    raw=gzip.decompress((D/'raw'/name).read_bytes())
    return json.loads(raw),raw
a,araw=load('main-result.json.gz');s,sraw=load('supplement-result.json.gz');t,traw=load('dependency-tail-result.json.gz')
deps,_=load('package-dependencies.json.gz');packages,_=load('package-status-corrected.json.gz')
summary=json.loads((D/'summary.json').read_text())
expected='32cf6249beec88a14072c836c8da97bfd145e6f7ecbd71a21310e3988010b202'
assert summary['source_sha256']==expected
for r in (a,s,t):
    assert 'error' not in r and r['source_unchanged']
    assert r['source_sha256']==expected==r['source_final_sha256']
    assert r['source_before']==r['source_after']==summary['source_identity']
    assert not r['whole_guest_executed'] and not r['image_writes'] and not r['mounts']
assert a['passed_static_dependency_scan'] and not a['unresolved_needed'] and not a['missing_seed_objects']
assert t['passed'] and not t['unresolved_needed'] and not s['additional_seed_objects_absent']
assert sha(araw)==s['main_result_sha256']==t['main_result_sha256']==deps['source_result_sha256']
assert sha(sraw)==t['supplement_result_sha256']
status=gzip.decompress((D/'raw/dpkg-status.gz').read_bytes())
assert sha(status)==deps['status_sha256']==packages['status_sha256']==a['files']['/var/lib/dpkg/status']['sha256']
assert deps['passed'] and not deps['unsatisfied']
for p in packages['packages'].values():assert not any(c.isspace() for c in p['Version'])
for name,p in summary['packages'].items():
    assert p=={key:packages['packages'][name].get(key) for key in p}
graph={**a['elf_graph'],**s['additional_elfs'],**t['objects']}
known={v.get('soname') for v in graph.values()}|{Path(path).name for path in graph}
for path,entry in graph.items():
    assert entry['kind']=='ELF64-LSB-x86-64',path
    assert all(needed in known for needed in entry['needed']),path
for record in s['package_md5_records']:
    assert record['match'] and record['actual']==record['expected']==a['files'][record['canonical']]['md5']
assert all(v and v['type']=='regular' for v in s['module_files'].values())
counts=summary['counts']
assert counts['primary_elf_objects']==len(a['elf_graph'])
assert counts['primary_dt_needed_edges']==sum(len(v['needed']) for v in a['elf_graph'].values())
assert counts['all_selected_elf_objects']==len(graph)
assert counts['selected_package_closure']==len(deps['checked_packages'])
assert counts['dependency_groups_checked']==len(deps['checks'])
assert counts['installed_metadata_md5_matches']==len(s['package_md5_records'])
command_count=0
with tarfile.open(fileobj=io.BytesIO((D/'raw/debugfs-records.tar.gz').read_bytes()),mode='r:gz') as archive:
    for prefix,r in [('main/',a),('supplement/',s),('tail/',t)]:
        for command in r['commands']:
            for stream in ('stdout','stderr'):
                raw=archive.extractfile(prefix+command[stream]).read()
                assert sha(raw)==command[stream+'_sha256'],command['query']
            command_count+=1
    for name in ['late-probes.json','unit-probes.json']:
        r=json.loads((D/'raw'/name).read_text());assert r['source_identity']==summary['source_identity']
        for command in r['queries']:
            for stream in ('stdout','stderr'):
                raw=archive.extractfile(command[stream]).read()
                assert sha(raw)==command[stream+'_sha256'],command['query']
            command_count+=1
print(json.dumps({'passed':True,'artifacts':len(manifest['files']),'debugfs_commands':command_count,**counts},indent=2))
