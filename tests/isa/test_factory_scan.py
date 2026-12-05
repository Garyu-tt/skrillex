# SPDX-License-Identifier: GPL-3.0-or-later
from collections import Counter
import unittest

from tools.isa.factory_scan import validate_counts


class FactoryScanAccountingTests(unittest.TestCase):
    def test_valid_accounting(self):
        validate_counts([{"probe_count": 2}, {"probe_count": 1}],
                        Counter(candidate=1, lowering_blocked=1),
                        Counter(decoded_probes=3, decode_rejected_probes=106493),
                        106496)

    def test_inconsistent_reports_are_rejected(self):
        rows = [{"probe_count": 2}, {"probe_count": 1}]
        states = Counter(candidate=1, lowering_blocked=1)
        counts = Counter(decoded_probes=3, decode_rejected_probes=106493)
        cases = [
            (rows, states, Counter(decoded_probes=3, decode_rejected_probes=106492),
             106495, "probe budget"),
            (rows, Counter(candidate=1), counts, 106496, "state total"),
            (rows, states, Counter(decoded_probes=3, decode_rejected_probes=106492),
             106496, "decoded/rejected total"),
            ([{"probe_count": 1}, {"probe_count": 1}], states, counts,
             106496, "duplicate-count total"),
            (rows, Counter(candidate=2), counts, 106496, "both candidates"),
            (rows, Counter(lowering_blocked=2), counts, 106496, "both candidates"),
        ]
        for rows_, states_, counts_, samples, diagnostic in cases:
            with self.subTest(diagnostic=diagnostic, states=states_):
                with self.assertRaisesRegex(RuntimeError, diagnostic):
                    validate_counts(rows_, states_, counts_, samples)


if __name__ == "__main__":
    unittest.main()
