"""Regression for the synthetic EFI fixture builder, including Python -O."""
from pathlib import Path
import struct
import subprocess
import tempfile
import unittest
from unittest.mock import patch
from test_fragment import main


class FragmentGuards(unittest.TestCase):
    def check_case(self, raw_size=512, raw_offset=512, image_len=1024,
                   code_len=1, source="fragment_read.S", valid=False):
        with tempfile.TemporaryDirectory() as temp:
            control = Path(temp) / "control.efi"
            image = bytearray(image_len)
            pe = 128
            section = pe + 24 + 240
            struct.pack_into("<I", image, 60, pe)
            struct.pack_into("<II", image, section + 16, raw_size, raw_offset)
            control.write_bytes(image)
            runners = []

            def fake_run(args, **kwargs):
                if args[0] == "as":
                    return subprocess.CompletedProcess(args, 0)
                if args[0] == "objcopy":
                    Path(args[-1]).write_bytes(b"\x90" * code_len)
                    return subprocess.CompletedProcess(args, 0)
                runners.append(args[0])
                probe = Path(args[-1]).read_bytes()
                capacity = 1024 if source == "subdir_read.S" else 512
                self.assertEqual(len(probe), 512 + capacity)
                self.assertEqual(struct.unpack_from("<I", probe, section + 8)[0], code_len)
                self.assertEqual(probe[512:], b"\x90" * code_len + bytes(capacity-code_len))
                status = 0 if args[0] == "fragment" else 1
                return subprocess.CompletedProcess(args, status, f"EFI return 0x{status:x},\n", "")

            with patch("test_fragment.subprocess.run", side_effect=fake_run):
                if valid:
                    main("fragment", "original", control, source)
                    self.assertEqual(runners, ["fragment", "original"])
                else:
                    with self.assertRaises(ValueError):
                        main("fragment", "original", control, source)
                    self.assertEqual(runners, [])
            self.assertEqual(control.read_bytes(), image)

    def test_bad_geometry(self):
        for kwargs in ({"raw_size": 511}, {"raw_offset": 511}, {"image_len": 1025}):
            with self.subTest(**kwargs):
                self.check_case(**kwargs)

    def test_code_bounds(self):
        for source, capacity in (("fragment_read.S", 512), ("subdir_read.S", 1024)):
            for size, valid in ((0, False), (1, True), (capacity, True), (capacity+1, False)):
                with self.subTest(source=source, size=size):
                    self.check_case(code_len=size, source=source, valid=valid)


if __name__ == "__main__":
    unittest.main()
