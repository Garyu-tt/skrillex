#!/usr/bin/env python3
"""Black-box checks for the optional replay-only low RAM map."""
import pathlib
import struct
import subprocess
import sys
import tempfile
from linux_replay_cli import image

normal, low = sys.argv[1:]
standard = [(0, 0x100000, 2), (0x100000, 0x1f00000, 1)]
experimental = [(0, 0x10000, 2), (0x10000, 0x70000, 1),
                (0x80000, 0x80000, 2), (0x100000, 0x1f00000, 1)]
with tempfile.TemporaryDirectory() as workspace:
    p = pathlib.Path(workspace)
    bz = p / 'synthetic'
    data = image()
    # Test guest sends E820 count followed by first four entries over COM1.
    code = bytes.fromhex('ba f8 03 00 00') + b''.join(
        bytes.fromhex('8a 86') + struct.pack('<I', offset) + b'\xee'
        for offset in [0x1e8, *range(0x2d0, 0x2d0 + 80)]
    ) + b'\xf4'
    data[3072:3072 + len(code)] = code
    bz.write_bytes(data)
    def run(binary, *opts):
        return subprocess.run([binary, str(bz), '-', '32', '20000', 'reference', *opts],
                              capture_output=True, timeout=30)
    for binary, ranges in [(normal, standard), (low, experimental)]:
        result = run(binary)
        expected = bytes([len(ranges)]) + b''.join(struct.pack('<QQI', *r) for r in ranges)
        assert result.returncode == 3 and result.stdout == expected.ljust(81,b'\x00'), result
        assert b'guest halted until an eligible interrupt' in result.stderr, result
    bz.write_bytes(image(long_rep=True))
    for tag, left, other in [('normal', normal, low), ('low', low, normal)]:
        checkpoint = p / f'{tag}.state'
        saved = run(left, f'--save-local={checkpoint}', '--after=1')
        assert b'saved-local retired=' in saved.stderr and checkpoint.is_file(), saved
        match = run(left, f'--resume-local={checkpoint}')
        deny = run(other, f'--resume-local={checkpoint}')
        assert b'resumed-local retired=' in match.stderr and match.returncode == 3, match
        assert deny.returncode == 2 and b'Local replay snapshot rejected' in deny.stderr and not deny.stdout, deny
print('Normal/low-RAM E820 bytes; same-profile snapshot restore and cross-profile rejection (both ways): PASS')
