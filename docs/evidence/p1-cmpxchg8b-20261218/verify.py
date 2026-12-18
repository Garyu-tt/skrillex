#!/usr/bin/env python3
"""Verify preserved CMPXCHG8B qualification bytes and their result contracts."""
import argparse
import hashlib
import json
from pathlib import Path
import subprocess


def sha256(data):
    return hashlib.sha256(data).hexdigest()


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--check-source', action='store_true',
                        help='also read the original qualified Git object')
    args = parser.parse_args()
    root = Path(__file__).resolve().parent
    manifest = json.loads((root / 'manifest.json').read_text())
    observed = {p.relative_to(root).as_posix() for p in root.rglob('*')
                if p.is_file() and p.name != 'manifest.json' and '__pycache__' not in p.parts}
    assert observed == set(manifest['artifacts']), 'artifact inventory mismatch'
    for name, seal in manifest['artifacts'].items():
        data = (root / name).read_bytes()
        assert len(data) == seal['bytes'], name
        assert sha256(data) == seal['sha256'], name

    def commands(directory, rows):
        for row in rows:
            assert row['exit_code'] == row.get('expected', 0), row['name']
            for kind in ['stdout', 'stderr']:
                data = (directory / (row['name'] + '.' + kind)).read_bytes()
                assert sha256(data) == row[kind + '_sha256'], row['name']

    arm = json.loads((root / 'arm/result.json').read_text())
    assert arm['candidate'] == manifest['source_commit']
    assert arm['tree'] == manifest['source_tree']
    assert arm['complete'] and arm['passed']
    assert not arm['physical_execution'] and not arm['full_runtime_build']
    assert arm['donor_before'] == arm['donor_after'] == [manifest['parent_commit'], '']
    assert set(arm['phases']) == {'prepare', 'default', 'fixed', 'stock'}
    assert len(arm['commands']) == 14 and len(arm['tracked_input_seals']) == 265
    commands(root / 'arm', arm['commands'])
    for name in ['host-final-01', 'asan-01', 'baseline-final-01', 'stock-gate']:
        directory = root / 'host' / name
        report = json.loads((directory / 'result.json').read_text())
        commands(directory, report['commands'] if isinstance(report, dict) else report)
    review = json.loads((root / 'independent/result.json').read_text())
    assert review['passed'] and review['source_commit'] == manifest['source_commit']
    assert review['source_tree'] == manifest['source_tree']
    commands(root / 'independent', review['commands'])
    for profile in ['default', 'diagnostic']:
        text = (root / 'arm' / ('stock-' + profile + '.stdout')).read_text()
        assert '"isa_1":0' in text and '"rejected":true' in text
    remote = json.loads((root / 'recovery-remote-seal.json').read_text())
    for seal in remote['files']:
        path = root / 'arm' / seal['path']
        if path.is_file():
            data = path.read_bytes()
            assert len(data) == seal['bytes'] and sha256(data) == seal['sha256']
    if args.check_source:
        repo = root.parents[2]
        commit = manifest['source_commit']
        tree = subprocess.check_output(['git', 'rev-parse', commit + '^{tree}'], cwd=repo).decode().strip()
        assert tree == manifest['source_tree']
        for seal in arm['tracked_input_seals']:
            data = subprocess.check_output(['git', 'show', commit + ':' + seal['path']], cwd=repo)
            assert len(data) == seal['bytes'] and sha256(data) == seal['sha256'], seal['path']
            blob = hashlib.sha1(b'blob ' + str(len(data)).encode() + b'\0' + data).hexdigest()
            assert blob == seal['git_blob'], seal['path']
    print(f"CMPXCHG8B evidence: PASS ({len(observed)} artifacts; 14 ARM commands; "
          f"265 source seals; host/oracle/sanitizer/negative-baseline/stock/review contracts)")


if __name__ == '__main__':
    main()
