#!/usr/bin/env python3
"""Verify the sealed x87 memory qualification without executing guest code."""
import argparse
import hashlib
import io
import json
from pathlib import Path, PurePosixPath
import re
import stat
import tarfile

BASE = '0d04fe6fe3e4d69ab48af848053f99de344b12d1'
PRODUCTION = '6192e8fd6d7e305c80f20a9126fc21ef1c490e97'
HARNESS_FIXED = 'bddad8ca0e481800bd3350ce57fbaa162e0aeb13'
CANDIDATE = '03716e7b7da7cd1f09d86ee72dd53b25459febaf'
TREE = '7a701d91b96a30741f41e0be73abd98c33fd4482'
SOURCE_SHA = '943602c2b8409480dc482b21614743d224d2d92b028a96bff256ff0e497bd528'
ORACLE = 'tests/x64_x87_memory_native_oracle.c'
OLD_ORACLE_SHA = '8e5e9b60c6211920d03f6478c91216f2da8f9e52d0ba67f96c2ae349bf29a7a9'
ORACLE_SHA = 'ff706fe9741016139f6948645c498c36d68c5d899da181efcde2dc72ceb160a6'
CORPUS = 'ba72b97764968f6663214140ef0328241e9bca256c73fc8d3f80c62dc1785d56'
DONOR = {'head': 'f393c2468a791dbaf3c8d740eebcc2539623e246',
         'tree': 'a3a37993b2203f63f440b75341591e6fed73adf5', 'status': ''}

def require(condition, message):
    if not condition: raise ValueError(message)

def sha(data): return hashlib.sha256(data).hexdigest()

def safe_name(name):
    require(isinstance(name, str) and bool(name), 'Invalid artifact name')
    p = PurePosixPath(name)
    require(not p.is_absolute() and '..' not in p.parts and str(p) == name and '\\' not in name,
            'Unsafe artifact name: ' + name)
    return p

def content(root, name):
    safe_name(name)
    path = root / name
    st = path.lstat()
    require(stat.S_ISREG(st.st_mode) and st.st_size < 8 * 1024**2, 'Nonregular/oversize artifact: ' + name)
    return path.read_bytes()

def read_json(root, name): return json.loads(content(root, name))

def inventory(root):
    files = set()
    for path in root.rglob('*'):
        mode = path.lstat().st_mode
        require(stat.S_ISREG(mode) or stat.S_ISDIR(mode), 'Unexpected filesystem object: ' + str(path))
        if stat.S_ISREG(mode): files.add(path.relative_to(root).as_posix())
    return files

def check_manifest(root, name='manifest.json'):
    manifest = read_json(root, name)
    entries = manifest['artifacts']
    require(isinstance(entries, dict) and 0 < len(entries) < 500, 'Invalid artifact manifest')
    require(inventory(root) == set(entries) | {name}, 'Artifact inventory differs from manifest')
    for path, seal in entries.items():
        data = content(root, path)
        require(len(data) == seal['bytes'] and sha(data) == seal['sha256'], 'Artifact seal mismatch: ' + path)
    return len(entries)

def commands(root, directory, expected_count, allowed_failures=None):
    allowed_failures = allowed_failures or {}
    records = read_json(root, directory + '/commands.json')
    require(len(records) == expected_count, 'Command count: ' + directory)
    names = set()
    for record in records:
        name = record['name']; safe_name(name)
        require('/' not in name and name not in names, 'Duplicate/unsafe command name')
        names.add(name)
        code = record.get('returncode', record.get('exit_code'))
        require(code == allowed_failures.get(name, 0), 'Unexpected command exit: ' + directory + '/' + name)
        require(isinstance(record['argv'], list) and record['argv'], 'Missing argv')
        for stream in ('stdout', 'stderr'):
            data = content(root, directory + '/' + name + '.' + stream)
            require(sha(data) == record[stream + '_sha256'], 'Command stream seal: ' + name + '.' + stream)
    require(set(allowed_failures) <= names, 'Missing retained failure')
    return records

def value_output(root, name, modes, hardware):
    text = content(root, name).decode()
    found = re.findall(r'x87 memory value corpus (reference|native) PASS cases=(\d+) native-oracle=(\d+) sha256=([0-9a-f]{64})', text)
    require(found == [(mode, '8960', '8960' if hardware else '0', CORPUS) for mode in modes],
            'Value corpus/count/mode mismatch: ' + name)
    controls = re.findall(r'x87 memory transaction/control (reference|native) PASS cases=(\d+)', text)
    require(controls == [(mode, '1049') for mode in modes], 'Control count/mode mismatch: ' + name)

def fault_output(root, name):
    text = content(root, name).decode()
    require('native x87 fault oracle PASS cases=164;' in text and
            'full-span #PF precedes stack; pending #MF precedes operands; RSP/RBP=#SS, R12/R13=#GP' in text,
            'Native fault oracle result: ' + name)
    require(re.search(r'vendor=(AuthenticAMD|GenuineIntel) signature=[0-9a-f]{8} cpuid7_ebx=[0-9a-f]{8}', text),
            'Missing native CPU identity: ' + name)

def default_output(root, name):
    require(content(root, name).decode().strip() ==
            'x87 memory value diagnostic default-disabled PASS; CPUID.FPU absent', 'Default boundary: ' + name)

def profile_output(root, name, intel=False):
    text = content(root, name).decode()
    identity = ('GenuineIntel', '000806c1', 'f1bf27ab') if intel else ('AuthenticAMD', '00a10f11', 'f1bf07ab')
    require('vendor=%s signature=%s cpuid7_ebx=%s' % identity in text, 'Native profile CPU identity: ' + name)
    profile = 'intel-empty-first-split-store' if intel else 'guest-memory-first-transactional'
    require('native fault profile=' + profile + '; a profile result describes this CPU only' in text,
            'Native profile selection: ' + name)
    expected = ('native x87 fault profile PASS cases=188 suppressed=%d partial_stores=%d guest_contract=%s; '
                'pending #MF precedes operands; RSP/RBP=#SS, R12/R13=#GP') % (
                    24 if intel else 0, 12 if intel else 0, 'separate' if intel else 'matched')
    require(expected in text, 'Native profile result: ' + name)

def transport(root, directory, digest):
    data = content(root, directory + '/evidence-01.tgz')
    receipt = read_json(root, directory + '/export-receipt.json')
    require(sha(data) == digest == receipt['sha256'] and len(data) == receipt['bytes'], 'Transport seal: ' + directory)
    names = receipt['files']
    require(len(names) == len(set(names)) and len(names) < 200, 'Transport inventory: ' + directory)
    with tarfile.open(fileobj=io.BytesIO(data), mode='r:gz') as archive:
        members = archive.getmembers()
        require(len(members) == len(names) and {m.name for m in members} == set(names), 'Transport members: ' + directory)
        for member in members:
            safe_name(member.name)
            require(member.isfile() and member.size < 8 * 1024**2, 'Transport type/size')
            require(archive.extractfile(member).read() == content(root, directory + '/' + member.name),
                    'Transport content: ' + directory + '/' + member.name)

def verify_host(root, freeze):
    commands(root, 'host', 27, {'asan-ubsan-x64-x87-memory': 1})
    require('LeakSanitizer does not work under ptrace' in content(root, 'host/asan-ubsan-x64-x87-memory.stderr').decode(),
            'Retained sanitizer exit has a different cause')
    for profile in ('o2', 'o0'):
        value_output(root, 'host/' + profile + '-x64-x87-memory.stdout', ['reference'], True)
        default_output(root, 'host/' + profile + '-x64-x87-memory-default.stdout')
        fault_output(root, 'host/' + profile + '-x64-x87-memory-native-oracle.stdout')
    value_output(root, 'host/asan-ubsan-x64-x87-memory-no-lsan.stdout', ['reference'], True)
    require(not content(root, 'host/asan-ubsan-x64-x87-memory-no-lsan.stderr'), 'Sanitizer reported an error')
    result = read_json(root, 'host/result.json')
    require(result['status'] == 'PASS' and result['commands'] == 27 and not result['physical_execution'], 'Host result')
    require(result['source']['head'] == PRODUCTION and result['source']['base'] == BASE, 'Host source identity')
    prior = dict(result['source']['files'])
    oracle = ORACLE
    require(prior[oracle] == 'a15d7396d0d5772ac946298d9474cc48d61622e2e47dff1c26de8586cb06f7a4', 'Wrong old harness')
    prior[oracle] = freeze['files'][oracle]
    require(prior == freeze['files'], 'Production changed after host qualification')
    require({x['file'] for x in result['default_objects_identical']} == {'x64_run.c', 'x64_lift.c', 'x64_cpuid.c'},
            'Host default object comparison scope')
    commands(root, 'host-oracle-fix', 2)
    fault_output(root, 'host-oracle-fix/run.stdout')
    check_manifest(root / 'independent')
    commands(root, 'independent', 9, {'o3-build': 2})
    require('clobbered' in content(root, 'independent/o3-build.stderr').decode(), 'Wrong retained independent build failure')
    review = read_json(root, 'independent/review.json')
    require(review['status'] == 'PASS' and review['production_commit'] == PRODUCTION and
            review['harness_followup_commit'] == HARNESS_FIXED and review['unchanged_after_run'], 'Independent review status')
    prior = dict(review['source_sha256'])
    require(prior[ORACLE] == OLD_ORACLE_SHA, 'Independent original harness identity')
    prior[ORACLE] = ORACLE_SHA
    require(prior == freeze['files'] and review['corpus_sha256'] == CORPUS, 'Independent source/corpus')
    require((review['value_cases'], review['control_cases'], review['additional_native_value_controls'],
             review['native_fault_cases'], review['oracle_paths_audited']) == (8960, 1049, 56, 164, 4), 'Independent scope')
    value_output(root, 'independent/run-x64-x87-memory.stdout', ['reference'], True)
    default_output(root, 'independent/run-x64-x87-memory-default.stdout')
    fault_output(root, 'independent/run-x64-x87-memory-native-oracle.stdout')

def verify_profiles(root, freeze):
    require(freeze['files'][ORACLE] == ORACLE_SHA, 'Final oracle source')
    commands(root, 'native-profiles', 6)
    require(sha(content(root, 'native-profiles/source.c')) == ORACLE_SHA, 'Native profile source copy')
    for mode in ('O0', 'O2', 'O3'):
        profile_output(root, 'native-profiles/run-' + mode + '.stdout')
    require(sha(content(root, 'native-intel/probe.c')) == ORACLE_SHA, 'Intel profile source copy')
    records = read_json(root, 'native-intel/result.json')
    require(len(records) == 3 and [r['code'] for r in records] == [0, 0, 6], 'Intel profile and negative exits')
    for i, record in enumerate(records):
        require(record['argv'], 'Intel argv missing')
        for stream in ('stdout', 'stderr'):
            require(content(root, 'native-intel/%d.%s' % (i, stream)).decode() == record[stream], 'Intel raw stream')
    profile_output(root, 'native-intel/1.stdout', True)
    require('--guest-contract' in str(records[2]['argv']) and
            'memory width=10 store=1 full=0 unmasked=1 pending=0 signal=0 trap=0 error=0' in records[2]['stderr'] and
            'PASS' not in records[2]['stdout'], 'Original guest-contract negative was weakened')
    require('x86_64' in content(root, 'native-intel/metadata-0.stdout').decode() and
            'WSL2' in content(root, 'native-intel/metadata-0.stdout').decode(), 'Intel execution environment')
    observation = 'discovery-priority-02/'
    require(sha(content(root, observation + 'priority.c')) ==
            '5a74dd1f5d59dd9380127eac968b6de09924b7f05f9fa87e6515a25259a52c53', 'Observation probe source')
    for name, suppressed, partial in [('amd.stdout', 0, 0), ('intel-1.stdout', 24, 12)]:
        text = content(root, observation + name).decode()
        require('priority observation complete cases=188 suppressed=%d partial_stores=%d' % (suppressed, partial) in text,
                'Native observation scope')
        changes = re.findall(r'ram kind=(?:none|readonly) family=\d+ split=\d+ full=\d+ unmasked=\d+ changed=(\d+)', text)
        require(len(changes) == 148 and changes.count('8') == partial and changes.count('0') == 148 - partial,
                'Native partial-write observation')
    review_root = root / 'independent-profiles'
    inner = read_json(review_root, 'manifest.json')['files']
    require(len(inner) == 18 and inventory(review_root) == set(inner) | {'manifest.json'}, 'Profile review inventory')
    for name, seal in inner.items():
        data = content(review_root, name)
        require(len(data) == seal['size'] and sha(data) == seal['sha256'], 'Profile review seal')
    commands(root, 'independent-profiles', 6)
    review = read_json(review_root, 'review.json')
    require(review['status'] == 'PASS' and review['candidate_commit'] == CANDIDATE and
            review['source_sha256'] == {ORACLE: ORACLE_SHA} and review['production_unchanged'] is True and
            review['source_modified'] is False and review['blocking_findings'] == [] and review['native_cases'] == 188,
            'Profile independent review')
    profile_output(root, 'independent-profiles/native-profile.stdout')
    profile_output(root, 'independent-profiles/guest-contract.stdout')

def verify_retained_arm_failure(root):
    transport(root, 'arm-failed', '1dbeec210e943f4fcf62cfcfceb822b26e7425fce4d6f8b258298ce68801f921')
    driver = read_json(root, 'arm-failed/driver-result.json')
    require(driver['exit_code'] == 1 and driver['donor_before'] == DONOR and driver['donor_after'] == DONOR and
            driver['physical_execution'] is False, 'Retained ARM driver failure')
    manifest = read_json(root, 'arm-failed/manifest.json')
    require(manifest['candidate_commit'] == HARNESS_FIXED and manifest['files'][ORACLE] == OLD_ORACLE_SHA and
            manifest['native_fault_cases'] == 164, 'Retained pre-profile source')
    directory = 'arm-failed/qualification-01'
    commands(root, directory, 6, {'run-native-x64-x87-memory-native-oracle': -6})
    value_output(root, directory + '/run-native-x64-x87-memory.stdout', ['reference'], True)
    require('caught && trap == (pending ? 16 : 14)' in content(root, directory + '/run-native-x64-x87-memory-native-oracle.stderr').decode(),
            'Retained native fault mismatch')
    require(not (root / directory / 'result.json').exists(), 'Failed pre-ARM attempt falsely completed')

def verify_arm(root, freeze):
    manifest = read_json(root, 'arm/manifest.json')
    require(manifest['candidate_commit'] == CANDIDATE and manifest['candidate_tree'] == TREE and
            manifest['base_commit'] == BASE, 'ARM candidate identity')
    require(manifest['donor_commit'] == DONOR['head'] and manifest['donor_tree'] == DONOR['tree'], 'ARM donor identity')
    require(len(manifest['baseline_files']) == 271 and len(manifest['files']) == 275, 'ARM input inventory count')
    require(all(manifest['files'].get(p) == h for p, h in freeze['files'].items()), 'ARM/source seal disagreement')
    require(manifest['corpus_sha256'] == CORPUS and manifest['guest_value_cases_per_mode'] == 8960 and
            manifest['guest_control_cases_per_mode'] == 1049 and manifest['native_fault_cases'] == 188,
            'ARM expected semantic values')
    for kind in ('baseline', 'candidate'):
        require(sha(content(root, 'arm/' + kind + '.patch')) == manifest[kind + '_patch_sha256'], 'ARM input patch seal')
    prepared = read_json(root, 'arm/prepared.json')
    require(prepared['archive_sha256'] == 'ecec48dd0c85199a24fd2ff30bdc94f625c4632083d0fbb2def89801ca749a15',
            'Wrong ARM input archive')
    require(prepared['donor_before'] == DONOR and prepared['source_sha256'] == manifest['files'], 'ARM prepared source')
    driver = read_json(root, 'arm/driver-result.json')
    require(driver['schema'] == 'x87-memory-wsl-driver-v1' and driver['exit_code'] == 0 and
            not driver['physical_execution'] and driver['donor_before'] == DONOR and driver['donor_after'] == DONOR,
            'ARM driver status or donor changed')
    directory = 'arm/qualification-01'
    commands(root, directory, 22)
    result = read_json(root, directory + '/result.json')
    require(result['status'] == 'PASS' and result['commands'] == 22 and not result['physical_execution'], 'ARM result')
    require({x['file'] for x in result['default_objects_identical']} == {'x64_run.c', 'x64_lift.c', 'x64_cpuid.c'},
            'ARM default object comparison scope')
    value_output(root, directory + '/run-native-x64-x87-memory.stdout', ['reference'], True)
    profile_output(root, directory + '/run-native-x64-x87-memory-native-oracle.stdout', True)
    value_output(root, directory + '/run-x64-x87-memory.stdout', ['reference', 'native'], False)
    default_output(root, directory + '/run-x64-x87-memory-default.stdout')
    require(content(root, 'arm/validation.stdout').decode().strip() == 'ARM X87 MEMORY QUALIFICATION PASS 22',
            'ARM completion marker')
    transport(root, 'arm', 'b6fde405e1b11fbb63622ce7d2ac46c93143763266dcacf847338278ddc9c2d0')

def verify(root, source_root=None):
    count = check_manifest(root)
    require(sha(content(root, 'source-freeze.json')) == SOURCE_SHA, 'Frozen source record changed')
    freeze = read_json(root, 'source-freeze.json')
    require(freeze['head'] == CANDIDATE and freeze['tree'] == TREE and freeze['base'] == BASE and
            len(freeze['files']) == 13, 'Frozen source identity')
    if source_root:
        for path, digest in freeze['files'].items():
            require(sha(content(source_root, path)) == digest, 'Live source differs: ' + path)
    verify_host(root, freeze)
    verify_profiles(root, freeze)
    verify_retained_arm_failure(root)
    verify_arm(root, freeze)
    summary = expected_summary()
    require(read_json(root, 'summary.json') == summary, 'Summary does not match verified evidence')
    return {'status': 'PASS', 'artifacts': count, **summary}

def expected_summary():
    return {
        'status': 'PASS', 'source_commit': CANDIDATE, 'source_tree': TREE, 'production_commit': PRODUCTION,
        'base_commit': BASE, 'source_seals': 13, 'arm_input_seals': 275,
        'value_cases_per_mode': 8960, 'control_cases_per_mode': 1049,
        'additional_native_value_controls': 56, 'native_fault_cases_per_profile': 188,
        'original_native_fault_cases': 164, 'native_profile_host_commands': 6,
        'native_fault_profile_amd': {'suppressed': 0, 'partial_stores': 0, 'guest_contract': 'matched'},
        'native_fault_profile_intel': {'suppressed': 24, 'partial_stores': 12, 'guest_contract': 'separate'},
        'corpus_sha256': CORPUS, 'host_commands': 27, 'host_oracle_followup_commands': 2,
        'independent_commands': 9, 'independent_artifacts': 24, 'arm_commands': 22,
        'independent_profile_commands': 6, 'independent_profile_artifacts': 18,
        'retained_pre_arm_failure': True,
        'cpuid_fpu_promoted': False, 'full_x87_qualified': False,
        'physical_execution': False, 'guest_smp_qualified': False,
        'metadata_boundary': 'Guest Intel-style metadata asserted separately from the numerical hardware oracle',
        'ad_boundary': 'Guest transaction assertions; physical CPU A/D effects not measured',
        'guest_memory_contract': 'Complete operand validation before a new stack exception; transactional RAM/A-D commit',
    }

def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--evidence-dir', type=Path, default=Path(__file__).resolve().parent)
    parser.add_argument('--source-root', type=Path)
    args = parser.parse_args()
    result = verify(args.evidence_dir.resolve(), args.source_root.resolve() if args.source_root else None)
    print(json.dumps(result, indent=2))

if __name__ == '__main__':
    try:
        main()
    except (ValueError, KeyError, TypeError, OSError, json.JSONDecodeError) as error:
        raise SystemExit('FAIL: ' + str(error))
