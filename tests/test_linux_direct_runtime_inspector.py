"""Exercise inspector failures in the three baseline ELF4 build variants."""
import os
from pathlib import Path
import subprocess
import tempfile
import unittest


class InspectorFailureTest(unittest.TestCase):
    def test_failed_inspectors_cannot_publish_receipt(self):
        script = Path(__file__).resolve().parents[1] / 'tools/exoboot/build_linux_direct_runtime.sh'
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            tool_source = '''#!/bin/sh
case "${0##*/}" in
  cc) for last do :; done; printf elf > "$last" ;;
  nm) case "$1" in
      -u) [ "$SCENARIO" != undefined-error ] || exit 7 ;;
      -a) [ "$SCENARIO" != symbol-error ] || exit 7 ;;
      -n) echo '00000000 T _start'; [ "$SCENARIO" != entry-error ] || exit 7 ;;
      esac ;;
  readelf) [ "$SCENARIO" != relocation-error ] || exit 7 ;;
  objcopy) for last do :; done; dd if=/dev/zero of="$last" bs=2097152 count=1 2>/dev/null ;;
esac
'''
            env = dict(os.environ)
            for name in ('cc', 'nm', 'readelf', 'objcopy'):
                tool = root / name
                tool.write_text(tool_source, encoding='utf-8')
                tool.chmod(0o755)
                env[name.upper()] = str(tool)
            for variant in ('standard', 'progress', 'cache-mmu'):
                for scenario in ('undefined-error', 'symbol-error', 'entry-error', 'relocation-error', 'valid'):
                    with self.subTest(variant=variant, scenario=scenario):
                        out = root / (variant + '-' + scenario)
                        result = subprocess.run(['sh', str(script), str(out), variant],
                                                env={**env, 'SCENARIO': scenario},
                                                capture_output=True, text=True, timeout=15)
                        if scenario == 'valid':
                            self.assertEqual(result.returncode, 0, result.stderr)
                            self.assertEqual(len(list(out.glob('SHA256SUMS.*.txt'))), 1)
                        else:
                            self.assertNotEqual(result.returncode, 0, result.stdout)
                            self.assertFalse(list(out.glob('SHA256SUMS.*.txt')))
                            self.assertFalse(list(out.glob('*.bin')))
                            self.assertNotIn('image-sha256', result.stdout)


if __name__ == '__main__':
    unittest.main()
