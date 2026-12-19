#!/usr/bin/env python3
"""Reject corrupt or ambiguous historical source archives, also under python -O."""
import hashlib
import io
from pathlib import Path
import sys
import tarfile
import tempfile
import unittest

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "tools"))
from historical_source import load_source_snapshot


class HistoricalSourceTest(unittest.TestCase):
    name = "source/original.cc"
    content = b"historical bytes\n"

    def setUp(self):
        self.directory = tempfile.TemporaryDirectory()
        self.addCleanup(self.directory.cleanup)
        self.archive = Path(self.directory.name) / "source.tar.gz"
        self.hashes = {self.name: hashlib.sha256(self.content).hexdigest()}

    def write(self, records):
        with tarfile.open(self.archive, "w:gz") as packed:
            for name, content, kind in records:
                member = tarfile.TarInfo(name)
                member.type = kind
                if kind in (tarfile.SYMTYPE, tarfile.LNKTYPE):
                    member.linkname = self.name
                else:
                    member.size = len(content)
                packed.addfile(member, io.BytesIO(content))

    def test_exact_bytes_and_sizes(self):
        self.write([(self.name, self.content, tarfile.REGTYPE)])
        self.assertEqual(load_source_snapshot(self.archive, self.hashes,
                                              {self.name: len(self.content)}),
                         {self.name: self.content})
        with self.assertRaisesRegex(ValueError, "recorded size"):
            load_source_snapshot(self.archive, self.hashes, {self.name: 1})

    def test_corruption_and_inventory(self):
        good = (self.name, self.content, tarfile.REGTYPE)
        for records, error in [
                ([(self.name, b"changed", tarfile.REGTYPE)], "source digest"),
                ([good, good], "duplicate"),
                ([], "complete source inventory"),
                ([good, ("extra.cc", b"extra", tarfile.REGTYPE)], "unexpected")]:
            with self.subTest(error=error):
                self.write(records)
                with self.assertRaisesRegex(ValueError, error):
                    load_source_snapshot(self.archive, self.hashes)

    def test_unsafe_paths_and_links(self):
        for name in ("../source.cc", "/source.cc", "source/../original.cc",
                     "./source.cc", "source//original.cc", "source\\original.cc", "."):
            with self.subTest(name=name):
                self.write([(name, self.content, tarfile.REGTYPE)])
                with self.assertRaisesRegex(ValueError, "unsafe path"):
                    load_source_snapshot(self.archive, self.hashes)
        for kind in (tarfile.SYMTYPE, tarfile.LNKTYPE, tarfile.DIRTYPE):
            with self.subTest(kind=kind):
                self.write([(self.name, b"", kind)])
                with self.assertRaisesRegex(ValueError, "non-regular source"):
                    load_source_snapshot(self.archive, self.hashes)


if __name__ == "__main__":
    unittest.main()
