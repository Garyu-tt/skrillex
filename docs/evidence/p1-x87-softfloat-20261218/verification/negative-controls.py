#!/usr/bin/env python3
"""Corrupt isolated copies, including resealed summaries, without editing the source."""
import hashlib
import json
from pathlib import Path
import shutil
import subprocess
import sys
import tempfile

root = Path(sys.argv[1]).resolve()
out = Path(sys.argv[2]).resolve()
out.mkdir(parents=True, exist_ok=False)
relative = Path('docs/evidence/p1-x87-softfloat-20261218')
freeze = json.loads((root / relative / 'integration/source-freeze.json').read_bytes())
tool = 'tools/verify_x87_softfloat_evidence.py'


def sha(path):
    return hashlib.sha256(path.read_bytes()).hexdigest()


def write(path, value):
    path.write_text(json.dumps(value, indent=2) + '\n')


def reseal(path, manifest_name='manifest.json'):
    document = json.loads((path / manifest_name).read_bytes())
    document['files'] = {p.relative_to(path).as_posix(): {'bytes': p.stat().st_size, 'sha256': sha(p)}
                         for p in sorted(path.rglob('*')) if p.is_file() and p != path / manifest_name}
    write(path / manifest_name, document)


def mutate(candidate, name):
    packet = candidate / relative
    if name == 'artifact-tamper':
        with (packet / 'host/native-oracle.stdout').open('ab') as stream:
            stream.write(b'changed\n')
    elif name == 'unexpected-artifact':
        (packet / 'unexpected.txt').write_text('must be rejected\n')
    elif name == 'resealed-wrong-corpus':
        path = packet / 'host/native-oracle.stdout'
        path.write_text(path.read_text().replace('e18682f241b2e36c642366bdccbba9f3462fb6f43087c43f4ccdf31067db3b6b', '0' * 64))
        records = json.loads((packet / 'host/commands.json').read_bytes())
        for record in records:
            if record['name'] == 'native-oracle':
                record['stdout_sha256'] = sha(path)
        write(packet / 'host/commands.json', records)
        reseal(packet)
    elif name == 'resealed-wrong-exit':
        records = json.loads((packet / 'host/commands.json').read_bytes())
        for record in records:
            if record['name'] == 'wrong-corpus':
                record['exit_code'] = record['expected_exit'] = 0
        write(packet / 'host/commands.json', records)
        reseal(packet)
    elif name == 'current-source-tamper':
        with (candidate / 'source/x87_softfloat.cc').open('ab') as stream:
            stream.write(b'\n/* changed */\n')
    elif name == 'resealed-review-source':
        review = packet / 'independent'
        for filename in ['source-before.json', 'source-after.json']:
            path = review / filename
            document = json.loads(path.read_bytes())
            document['source/x87_softfloat.cc'] = '0' * 64
            write(path, document)
        path = review / 'result.json'
        document = json.loads(path.read_bytes())
        for field in ['source_before', 'source_after']:
            document[field]['source/x87_softfloat.cc'] = '0' * 64
        write(path, document)
        reseal(review, 'evidence-manifest.json')
        reseal(packet)
    elif name == 'vendor-tamper':
        with (candidate / 'third_party/bochs-softfloat3e/ext80-upstream/extF80_sqrt.cc').open('ab') as stream:
            stream.write(b'\n/* changed */\n')
    else:
        raise ValueError(name)


controls = {
    'artifact-tamper': 'artifact size host/native-oracle.stdout',
    'unexpected-artifact': 'complete artifact inventory',
    'resealed-wrong-corpus': 'typed corpus result',
    'resealed-wrong-exit': 'command exit wrong-corpus',
    'current-source-tamper': 'current source source/x87_softfloat.cc',
    'resealed-review-source': 'independent source subset',
    'vendor-tamper': 'Ext80 source verification failed',
}
records = []
for name, marker in controls.items():
    for optimized in (False, True):
        with tempfile.TemporaryDirectory(prefix='ext80-evidence-negative-') as temporary:
            candidate = Path(temporary)
            for path in set(freeze['files']) | {tool}:
                destination = candidate / path
                destination.parent.mkdir(parents=True, exist_ok=True)
                shutil.copyfile(root / path, destination)
            shutil.copytree(root / relative, candidate / relative)
            mutate(candidate, name)
            command = [sys.executable] + (['-O'] if optimized else []) + ['-B', str(candidate / tool)]
            if name != 'vendor-tamper':
                command.append('--strict-source')
            result = subprocess.run(command, capture_output=True, timeout=30)
            stem = name + ('-optimized' if optimized else '-normal')
            (out / (stem + '.stdout')).write_bytes(result.stdout)
            (out / (stem + '.stderr')).write_bytes(result.stderr)
            if result.returncode != 1 or marker not in result.stderr.decode():
                raise RuntimeError((name, optimized, result.returncode, result.stderr.decode()))
            records.append(dict(name=name, python_optimized=optimized, exit_code=result.returncode,
                                expected_marker=marker, stdout_sha256=sha(out / (stem + '.stdout')),
                                stderr_sha256=sha(out / (stem + '.stderr'))))
write(out / 'result.json', dict(status='PASS', controls=7, executions=14, verifier_sha256=sha(root / tool), records=records))
print('Ext80 evidence negative controls PASS: 7 mutations, normal and python -O; 14 rejected copies')
