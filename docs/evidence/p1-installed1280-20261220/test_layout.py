"""Exercise private, read-only replay logs. Never invoke a runner."""
import os
from pathlib import Path
import unittest

import verify_layout as v


@unittest.skipUnless(os.environ.get('P1_LAYOUT_ROOT'), 'private early Ubuntu replay logs')
class Layout(unittest.TestCase):
    def setUp(self):
        self.root = Path(os.environ['P1_LAYOUT_ROOT'])

    def test_exact_profiles(self):
        for limit in (64000000, 256000000):
            small, baseline = v.examine(self.root, limit)
            self.assertEqual(baseline['e820_usable']-small['e820_usable'], 256 << 20)
            self.assertEqual(small['retired'], baseline['retired'])
            self.assertEqual(small['initrd_page_start'], '0x4df01000')
            self.assertEqual(baseline['initrd_page_start'], '0x5df01000')

    def test_reject_early_log_changes(self):
        p = self.root/'reference-64M'
        raw = v.read(p/'1280.stdout')
        log = v.read(p/'1280.stderr')
        for x in (raw.replace(b'0x4df01000', b'0x5df01000'),
                  raw.replace(b'0x00000000503fffff', b'0x00000000603fffff'),
                  raw.replace(b'NODE_DATA(0)', b'NODE_DATA(1)'), raw+b'Kernel panic\n',
                  raw.replace(b'rootwait', b'rootdelay'), v.read(p/'1536.stdout')):
            with self.assertRaises(ValueError):
                v.inspect(x, log, 1280, 64000000)
        for x in (log.replace(b'accounting-fault=0', b'accounting-fault=1', 1),
                  log.replace(b'counter-overflow=0', b'counter-overflow=1', 1),
                  log.replace(b'initrd-at=4df0', b'initrd-at=5df0'),
                  log.replace(b'final=1', b'final=0'), log.replace(b'stop=', b'other='),
                  v.read(p/'1536.stderr')):
            with self.assertRaises(ValueError):
                v.inspect(raw, x, 1280, 64000000)

    def test_no_memory_extrapolation(self):
        p = self.root/'reference-256M'
        raw = v.read(p/'1280.stdout')
        log = v.read(p/'1280.stderr')
        for x in (raw.replace(b'1189520K', b'1447044K'), raw.split(b'Memory:')[0]):
            with self.assertRaises(ValueError):
                v.inspect(x, log, 1280, 256000000)
