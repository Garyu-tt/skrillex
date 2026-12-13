# SPDX-License-Identifier: GPL-3.0-or-later
"""Fault-injection coverage for atomic persistence of verified rewrites."""

from pathlib import Path
import tempfile
import unittest
from unittest.mock import patch

from tools.superopt import bitwise


def verified_record():
    before = bitwise.parse_graph({
        "format": bitwise.GRAPH_FORMAT, "inputs": ["x"],
        "nodes": [["INPUT", "x"], ["IAND", 0, 0]], "output": 1,
    })
    after = bitwise.parse_graph({
        "format": bitwise.GRAPH_FORMAT, "inputs": ["x"],
        "nodes": [["INPUT", "x"]], "output": 0,
    })
    return bitwise.make_record(before, after)


class AtomicWriteTests(unittest.TestCase):
    def test_write_failure_preserves_destination_and_removes_temporary_file(self):
        record = verified_record()
        for stage in ("serialize", "replace"):
            for existing in (False, True):
                with self.subTest(stage=stage, existing=existing), \
                        tempfile.TemporaryDirectory() as directory:
                    parent = Path(directory)
                    destination = parent / "rewrite.json"
                    previous = b"previous bytes must survive\n"
                    if existing:
                        destination.write_bytes(previous)
                    failure = OSError("injected " + stage)
                    if stage == "serialize":
                        def partial_dump(value, output, **kwargs):
                            output.write('{"partial":')
                            raise failure
                        fault = patch.object(bitwise.json, "dump", side_effect=partial_dump)
                    else:
                        fault = patch.object(Path, "replace", side_effect=failure)
                    with fault as injected, self.assertRaises(OSError) as raised:
                        bitwise.write_record(destination, record)
                    self.assertIs(raised.exception, failure)
                    injected.assert_called_once()
                    self.assertEqual(set(parent.iterdir()), {destination} if existing else set())
                    if existing:
                        self.assertEqual(destination.read_bytes(), previous)
                    # Retry without the fault; persist a complete independently verified record.
                    bitwise.write_record(destination, record)
                    self.assertEqual(bitwise.verify_record(bitwise.read_json(destination)), record)
                    self.assertEqual(set(parent.iterdir()), {destination})


if __name__ == "__main__":
    unittest.main()
