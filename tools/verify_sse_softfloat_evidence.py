#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Verify the sealed masked SSE qualification; optionally bind current source."""
import argparse
import hashlib
import json
from pathlib import Path, PurePosixPath
import subprocess
import sys

CORPUS = '7f2c6d44b4a39dfc422668fd6d3a5034223ffd7cce45df6cc8c84fb220b2230e'
PRODUCTION = '3a78c2c15b782279a36cfb535aaaecc6af69dddb'
QUALIFIED = '1de175cc1b78287f854e2f3017a6607983290463'
BASELINE = '7d9a40acf1982c1d6649082636af077f31c84d47'
DEFAULT = 'Default/previous diagnostic profile: all 40 SoftFloat forms remain unavailable PASS'
FAULTS = 'Native AMD64 operand boundary: 20 #GP/#PF and 20 exact-end reads PASS'


def require(condition, message):
    if not condition:
        raise SystemExit('SSE SoftFloat evidence: FAIL: ' + message)


def sha(data):
    return hashlib.sha256(data).hexdigest()


def relative(name):
    path = PurePosixPath(name)
    # The same inventory must name the same relative files on POSIX and Windows.
    # Reject drive/ADS syntax, backslash separators, and Win32 trailing aliases.
    require(bool(path.parts) and not path.is_absolute() and '..' not in path.parts
            and str(path) == name and '\\' not in name and ':' not in name
            and all(ord(ch) >= 32 and ord(ch) != 127 for ch in name)
            and all(not part.endswith(('.', ' ')) for part in path.parts),
            'unsafe evidence path: ' + name)
    return path


def verify(root, evidence, strict_source):
    def read(name):
        return (evidence / relative(name)).read_bytes()

    def record(name):
        return json.loads(read(name))

    manifest = record('evidence-manifest.json')
    require(manifest['schema'] == 'sse-softfloat-evidence-v1', 'manifest schema')
    actual = set()
    for path in evidence.rglob('*'):
        require(not path.is_symlink(), 'symlink: ' + str(path))
        if path.is_file():
            actual.add(path.relative_to(evidence).as_posix())
        else:
            require(path.is_dir(), 'special file: ' + str(path))
    require(actual == set(manifest['artifacts']) | {'evidence-manifest.json'},
            'complete artifact inventory')
    for name, seal in manifest['artifacts'].items():
        data = read(name)
        require(len(data) == seal['bytes'] and sha(data) == seal['sha256'],
                'artifact seal: ' + name)
    require(sha(Path(__file__).read_bytes()) == manifest['verifier_sha256'],
            'verifier seal')

    source = record('source-freeze.json')
    require(source['production_commit'] == PRODUCTION and
            source['source_commit'] == QUALIFIED and
            source['baseline_commit'] == BASELINE and
            source['corpus_sha256'] == CORPUS, 'source identity')
    if strict_source:
        for name, digest in source['source_files'].items():
            require(sha((root / relative(name)).read_bytes()) == digest,
                    'current source: ' + name)

    def output_seals(item, directory, name):
        for kind in ['stdout', 'stderr']:
            require(sha(read(directory + '/' + name + '.' + kind)) ==
                    item[kind + '_sha256'], 'command output seal: ' + name + '/' + kind)

    def commands(name, exit_key, exceptions=None):
        entries = record(name)
        exceptions = exceptions or {}
        directory = str(PurePosixPath(name).parent)
        seen = set()
        for item in entries:
            label = item['name']
            require(label not in seen, 'duplicate command: ' + label)
            seen.add(label)
            require(item[exit_key] == exceptions.get(label, 0), 'command exit: ' + label)
            output_seals(item, directory, label)
        return {item['name']: item for item in entries}

    def corpus(name, modes, native):
        text = read(name).decode()
        results = [json.loads(line) for line in text.splitlines() if line.startswith('{')]
        require(len(results) == len(modes), 'result count: ' + name)
        for item, mode in zip(results, modes):
            require(item == {'mode': mode, 'matrix_cases': 20480, 'total_cases': 32513,
                             'corpus_sha256': CORPUS, 'status': 'PASS'},
                    'corpus result: ' + name)
        require(text.count(DEFAULT) == 2, 'two disabled profiles: ' + name)
        require(text.count(FAULTS) == int(native), 'hardware boundary controls: ' + name)

    owner = record('host/review-fix-ubsan.json')
    require(owner['exit_code'] == 0 and owner['test_sha256'] ==
            source['source_files']['tests/x64_sse_softfloat_regression.c'], 'owner qualification')
    output_seals(owner, 'host', 'review-fix-ubsan')
    require(not read('host/review-fix-ubsan.stderr'), 'owner sanitizer stderr')
    corpus('host/review-fix-ubsan.stdout', ['reference'], True)
    host = commands('host/integration-commands.json', 'exit_code', {'cpu': 1, 'wrong-corpus': 1})
    require({'related-sse-build', 'related-sse-run', 'runtime-build', 'wrong-corpus'} <= set(host),
            'host integration command inventory')
    require(b'Guest corpus mismatch:' in read('host/wrong-corpus.stderr') and
            b'"status":"PASS"' not in read('host/wrong-corpus.stdout'),
            'wrong-corpus negative control')
    commands('host/parity-commands.json', 'exit_code')

    def parity(item, label):
        rows = item.get('object_parity', item.get('default_objects'))
        require(item['pass'] and not item['physical_execution'], label + ' result')
        require(len(rows) == 4 and {(r['profile'], r['file']) for r in rows} ==
                {(p, f) for p in ['default', 'previous-diagnostic']
                 for f in ['x64_lift.c', 'x64_run.c']}, label + ' four object pairs')
        require(all(r['bytes'] > 0 and len(r['sha256']) == 64 for r in rows), label + ' object seals')

    host_result = record('host/integration-result.json')
    require(host_result['baseline_commit'] == BASELINE, 'pinned host baseline')
    parity(host_result, 'host')

    review = record('independent-review.json')
    require(review['status'] == 'PASS' and review['reviewer'] == 'mmx_fx_recovery' and
            review['reviewed_production_commit'] == PRODUCTION and
            review['harness_followup_commit'] == QUALIFIED and
            review['unchanged_after_final_run'] and review['guest_controls'] == 32513 and
            review['matrix_cases'] == 20480 and review['native_oracle_paths_audited'] == 40 and
            review['native_memory_fault_controls'] == 20 and review['native_exact_end_reads'] == 20 and
            review['corpus_sha256'] == CORPUS, 'independent review')
    for name, digest in review['source_sha256'].items():
        require(digest == source['source_files'][name], 'review source identity: ' + name)
    independent = commands('independent/commands.json', 'returncode', {'o3-check': 2})
    require('o3-check-final' in independent and 'oracle-disassembly' in independent,
            'independent final build and disassembly')
    corpus('independent/o3-check-final.stdout', ['reference'], True)

    arm = commands('arm/qualification-01/commands.json', 'exit_code')
    require({'native-amd64', 'arm-all-profiles', 'arm-related-sse-build',
             'arm-related-sse-run', 'arm-fixed-runtime-build'} <= set(arm), 'ARM command inventory')
    corpus('arm/qualification-01/native-amd64.stdout', ['reference'], True)
    corpus('arm/qualification-01/arm-all-profiles.stdout', ['reference', 'native'], False)
    parity(record('arm/qualification-01/result.json'), 'ARM')
    driver = record('arm/driver-result.json')
    require(driver['exit_code'] == 0 and not driver['physical_execution'] and
            driver['donor_before'] == driver['donor_after'] and
            driver['donor_before']['status'] == '', 'ARM isolated donor and driver')
    prepared = record('arm/prepared.json')
    require(prepared['qualification_commit'] == QUALIFIED, 'ARM final harness identity')
    for name, digest in prepared['source_sha256'].items():
        require(digest == source['source_files'][name], 'ARM source identity: ' + name)
    require(prepared['archive_sha256'] == record('transfer/transfer.json')['payload_sha256'] and
            prepared['review_harness_patch_sha256'] == sha(read('transfer/review-harness.patch')),
            'ARM source transfer chain')
    subprocess.run([sys.executable, str(root / 'tools/verify_softfloat_vendor.py')], check=True)
    print('Masked SSE SoftFloat evidence: PASS (%d sealed artifacts; AMD64 oracle, UBSan, '
          'independent O3, ARM reference/native corpus, default object parity%s)' %
          (len(manifest['artifacts']), '; current source matches freeze' if strict_source else
           '; historical source freeze'))


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--root', type=Path, default=Path(__file__).resolve().parents[1])
    parser.add_argument('--evidence', type=Path)
    parser.add_argument('--strict-source', action='store_true')
    args = parser.parse_args()
    verify(args.root, args.evidence or args.root / 'docs/evidence/p1-sse-softfloat-20261218',
           args.strict_source)
