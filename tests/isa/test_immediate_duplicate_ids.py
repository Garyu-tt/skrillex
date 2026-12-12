# SPDX-License-Identifier: GPL-3.0-or-later
"""An assembler comparison must not silently select one of two form records."""
import copy
import unittest
from unittest.mock import patch

from check_immediate_bytes import verify


class ImmediateDuplicateIdTests(unittest.TestCase):
    def test_duplicate_ids_are_rejected_before_assembly(self):
        for identity in ("xed:ddb3af822c76b8b42791b6e0", "xed:" + "a" * 24):
            form = {"id": identity, "patterns": []}
            other = {"id": identity, "patterns": [{"literal_bytes": ["0XC8"]}]}
            for records in ([form, copy.deepcopy(form)], [form, other], [other, form]):
                with self.subTest(identity=identity, records=records):
                    with patch("check_immediate_bytes.subprocess.run") as run:
                        with self.assertRaisesRegex(ValueError, "duplicate form ID: " + identity):
                            verify(records)
                        run.assert_not_called()


if __name__ == "__main__":
    unittest.main()
