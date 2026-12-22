#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Validate the saved pair and prove selected corruptions fail without rebuilding."""
from copy import deepcopy
import json
from unittest import TestCase, main

from run import HERE, check


class TestReport(TestCase):
    def setUp(self):
        self.pair=json.loads((HERE/'result.json').read_text())

    def test_pair(self):
        check(self.pair)

    def test_edited_values(self):
        for case,key in (('self','retired'),('cross','fetch'),('exact','polls'),
                         ('change','emitter_calls'),('condition','oversized'),
                         ('clear_a','overflow_hits'),('nx','emits'),('tail','lifts'),
                         ('migrate','sync_bytes'),('unmap','hits'),('reenter','syncs')):
            with self.subTest(case=case,key=key):
                altered=deepcopy(self.pair)
                altered['loop'][case][key]+=1
                with self.assertRaises(ValueError):
                    check(altered)

    def test_missing_case(self):
        del self.pair['stock']['partial']
        with self.assertRaises(ValueError):
            check(self.pair)


if __name__=='__main__':
    main()
