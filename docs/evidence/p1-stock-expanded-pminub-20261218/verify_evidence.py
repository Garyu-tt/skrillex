#!/usr/bin/env python3
"""Verify archived bytes and semantic claims; never execute or mutate a guest."""
import argparse,hashlib,json,pathlib,re
p=argparse.ArgumentParser();p.add_argument('--loader',type=pathlib.Path);a=p.parse_args()
root=pathlib.Path(__file__).resolve().parent
sha=lambda b:hashlib.sha256(b).hexdigest()
manifest=json.loads((root/'MANIFEST.json').read_bytes())
for name,item in manifest['files'].items():
 path=root/name;assert path.is_file() and not path.is_symlink(),name
 b=path.read_bytes();assert len(b)==item['bytes'] and sha(b)==item['sha256'],name
x=json.loads((root/'analysis/attribution.json').read_bytes())
old=json.loads((root/'original-control/result.json').read_bytes())
new=json.loads((root/'final/run-01/result.json').read_bytes())
assert sha((root/'final/run-01/result.json').read_bytes())==x['expanded_result_sha256']
assert sha((root/'original-control/result.json').read_bytes())==x['original_result_sha256']
assert new['exit_code']==3 and new['stop_reason'] is None
assert old['exit_code']==-15 and old['stop_reason']=='supervisor-signal'
assert not old['physical_execution'] and not new['physical_execution']
for key in ['source_commit','source_tree','binary_sha256','source_disk_final_sha256']:
 expected=x['rootfs']['sha256'] if key=='source_disk_final_sha256' else x[key]
 assert new[key]==old[key]==expected
assert new['source_commit']=='f393c2468a791dbaf3c8d740eebcc2539623e246'
for run,folder in [(new,'final/run-01'),(old,'original-control')]:
 args=(root/folder/'runner.argv.nul').read_bytes().split(b'\0');args=[s.decode() for s in args if s]
 assert args==run['command'][6:],folder
 assert run['source_disk_unchanged'] and run['mutable_disk_final']['sha256']==run['source_disk_final_sha256']
assert [d['index'] for d in x['argv_differences']]==[6,8,21,24]
assert new['initrd_preparation']['all_cpio_archive_bytes_and_order_preserved']
assert not new['initrd_preparation']['guest_files_extracted_or_repacked']
assert not x['host_random_seed']['value_disclosed'] and not x['host_random_seed']['deterministic_replay_claimed']
scan=json.loads((root/'analysis/static-fingerprint-matches.json').read_bytes())
assert len(scan['elf_files'])==45 and sum(e['windows_compared'] for e in scan['elf_files'])==2203
assert not scan['errors'] and len(scan['matches'])==1
match=scan['matches'][0];assert match['file_offset']=='0x28c05' and match['elf_sha256']==x['fingerprint']['elf_sha256']
window=(root/'analysis/window.bin').read_bytes();block=(root/'analysis/stock-block.bin').read_bytes()
assert len(window)==15 and sha(window)==x['fingerprint']['sha256'] and window==block[5:20]
assert len(block)==28 and sha(block)==x['original_stock_block']['sha256']
assert x['expanded_stop']['retired']==1258106569 and x['expanded_stop']['calls']==157377
log=(root/'final/run-01/runner.log').read_text()
assert 'stop=unsupported guest instruction rip=0000701e590d9c05 retired=1258106569 opcode=66' in log
assert 'window=15 length=15 complete=1 sha256='+sha(window) in log
assert 'software-output close-ok=1 frames=0' in log and 'fences=0 commands=0' in log
cross=json.loads((root/'qualification/aarch64/result.json').read_bytes());assert cross['status']=='PASS'
assert all(c['exit']==0 for c in cross['commands'])
assert 'native AArch64' in (root/'qualification/aarch64/x64-pminub.stdout').read_text()
assert 'PASS' in (root/'qualification/aarch64/x64-pminub-default.stdout').read_text()
assert '16384 vector cases' in (root/'qualification/native.stdout').read_text()
for folder,names in [('qualification',['after','default','before','native']),('qualification/aarch64',['x64-pminub','x64-pminub-default'])]:
 for name in names:assert (root/folder/(name+'.stderr')).read_bytes()==b''
if a.loader:
 elf=a.loader.read_bytes();assert sha(elf)==x['fingerprint']['elf_sha256']
 assert elf[0x28c05:0x28c14]==window and elf[0x28c00:0x28c1c]==block
print(f"PASS: {len(manifest['files'])} artifact hashes, exact stock fingerprint/block, isolated run inputs and ARM/host receipts")
