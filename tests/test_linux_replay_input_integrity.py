"""Offline regression for replay input integrity, with a synthetic runtime."""
from pathlib import Path
import subprocess
import tempfile
import unittest
import os

WORKFLOW = Path(__file__).resolve().parents[1] / '.github/workflows/linux-real-replay.yml'


class ReplayInputTest(unittest.TestCase):
    def test_recorded_inputs(self):
        raw = WORKFLOW.read_text(encoding='utf-8')
        step = raw.split('      - name: Run real x86-64 Linux under Skrillex\n', 1)[1].split('      - name: Publish diagnostic evidence\n', 1)[0]
        script = '\n'.join(line[10:] for line in step.split('        run: |\n', 1)[1].splitlines()) + '\n'
        for scenario, expected_calls, expected_ok in [('normal',1,True),('fallback',2,True),('before',0,False),('primary',1,False),('short',2,False)]:
            with self.subTest(scenario=scenario), tempfile.TemporaryDirectory() as temp:
                root=Path(temp); inputs=root/'build'/'real-linux'; inputs.mkdir(parents=True)
                for name in ('kernel.deb','bzImage','initramfs.gz'):
                    (inputs/name).write_bytes(name.encode())
                with (inputs/'SHA256SUMS').open('wb') as manifest:
                    subprocess.run(['sha256sum','kernel.deb','bzImage','initramfs.gz'],cwd=inputs,stdout=manifest,check=True)
                if scenario=='before': (inputs/'bzImage').write_bytes(b'changed')
                replay=inputs.parent/'linux-replay'
                replay.write_text('''#!/bin/bash
set -eu
printf '%s\\n' "$4" >> calls.txt
printf 'stop=synthetic\\n' >&2
if [[ "$4" == 1500000000 ]]; then
  if [[ "$SCENARIO" == primary ]]; then printf changed > bzImage; fi
  if [[ "$SCENARIO" != normal ]]; then exit 124; fi
else
  if [[ "$SCENARIO" == short ]]; then printf changed > initramfs.gz; fi
fi
exit 3
''',encoding='utf-8'); replay.chmod(0o755)
                result=subprocess.run(['bash','-c',script],cwd=root,env={**os.environ,'SCENARIO':scenario},capture_output=True,text=True,timeout=10)
                calls=inputs/'calls.txt'
                self.assertEqual(len(calls.read_text().splitlines()) if calls.exists() else 0,expected_calls,result.stdout+result.stderr)
                self.assertEqual(result.returncode==0,expected_ok,result.stdout+result.stderr)


if __name__=='__main__': unittest.main()
