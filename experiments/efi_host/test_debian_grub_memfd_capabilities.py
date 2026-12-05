"""Package-free checks for missing Python/Linux snapshot capabilities."""
import fcntl
import os
import unittest
from unittest.mock import patch

from debian_grub_preflight import sealed_file


class MemfdCapabilities(unittest.TestCase):
    def test_missing_capabilities_are_reported_before_allocation(self):
        for module, names in ((os, ('memfd_create', 'MFD_CLOEXEC', 'MFD_ALLOW_SEALING')),
                              (fcntl, ('F_ADD_SEALS', 'F_SEAL_WRITE', 'F_SEAL_GROW',
                                       'F_SEAL_SHRINK', 'F_SEAL_SEAL'))):
            for name in names:
                with self.subTest(name=name), patch.object(os, 'memfd_create') as allocate:
                    # patch.object restores the capability even if an assertion fails.
                    with patch.object(module, name):
                        delattr(module, name)
                        with self.assertRaisesRegex(OSError, 'Linux memfd sealing support is required'):
                            sealed_file('test', b'fixture')
                    allocate.assert_not_called()

    def test_supported_host_still_returns_a_sealed_rewound_snapshot(self):
        with sealed_file('test', b'fixture') as stream:
            self.assertEqual(stream.tell(), 0)
            self.assertEqual(stream.read(), b'fixture')
            seals = fcntl.fcntl(stream, fcntl.F_GET_SEALS)
            expected = (fcntl.F_SEAL_WRITE | fcntl.F_SEAL_GROW |
                        fcntl.F_SEAL_SHRINK | fcntl.F_SEAL_SEAL)
            self.assertEqual(seals & expected, expected)


if __name__ == '__main__':
    unittest.main()
