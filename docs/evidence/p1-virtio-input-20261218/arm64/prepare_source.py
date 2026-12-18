"""Recreate the exact small build input from the source Git tree, without checkout changes."""
import argparse
import gzip
import hashlib
import io
import json
from pathlib import Path
import subprocess
import tarfile

parser = argparse.ArgumentParser()
parser.add_argument('output', type=Path)
args = parser.parse_args()
assert not args.output.exists(), 'preserve an existing artifact'
receipt = Path(__file__).with_name('source-manifest.json').read_bytes()
manifest = json.loads(receipt)
buffer = io.BytesIO()
with tarfile.open(fileobj=buffer, mode='w') as archive:
    for path in sorted(manifest['files']):
        data = subprocess.check_output(['git', 'show', manifest['source_tree'] + ':' + path])
        assert hashlib.sha256(data).hexdigest() == manifest['files'][path], path
        member = tarfile.TarInfo(path)
        member.size, member.mode = len(data), 0o644
        archive.addfile(member, io.BytesIO(data))
    member = tarfile.TarInfo('source-manifest.json')
    member.size, member.mode = len(receipt), 0o644
    archive.addfile(member, io.BytesIO(receipt))
with args.output.open('wb') as output:
    with gzip.GzipFile(filename='', mode='wb', fileobj=output, mtime=0) as compressed:
        compressed.write(buffer.getvalue())
digest = hashlib.sha256(args.output.read_bytes()).hexdigest()
assert digest == 'b4a5cfe2a01cf38f10b8c1959f6aba8a7de79e9069a6f10b1143e76ef2f8223d', digest
print(digest)
