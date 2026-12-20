# SPDX-License-Identifier: GPL-3.0-or-later
"""Cheap offline checks for the four-profile report. No compilation or device."""
import copy
import json
import os
from pathlib import Path
import unittest

import pixman
import run


def report():
    return json.loads((run.HERE/'result.json').read_bytes())


def rows_to_output(profile):
    raw = []
    for idx, k in enumerate(run.MODES):
        row = dict(split=idx//2, **{'pass':idx%2}, **profile['measurements'][k])
        raw.append(' '.join(f'{key}={value}' for key, value in row.items()))
    return ('\n'.join(raw)+'\n').encode(), (
        f"native replay total syncs={profile['syncs_including_calibration']}\n").encode()


class Offline(unittest.TestCase):
    def test_artifacts(self):
        r = report()
        self.assertEqual((r['full_guest'],r['physical_execution']), (False,False))
        self.assertEqual(r['native_amd64']['oracle_stream_sha256'], run.STREAM)
        self.assertEqual(r['library_sha256'], pixman.SHA)
        self.assertEqual(r['sources_sha256'], run.INPUTS)
        self.assertEqual(r['source'], run.SOURCE)
        for key in ('run.py','pixman.py','probe.c'):
            self.assertEqual(pixman.digest((run.HERE/key).read_bytes()), r['test_sha256'][key])
        with self.assertRaises(ValueError):
            pixman.checked(run.HERE/'run.py')

    def test_geometry(self):
        c = {}
        for kind, boxes, q in pixman.queries():
            outcome, hit = pixman.geometry(kind, boxes, q)
            self.assertEqual(hit is not None, kind == 0 and outcome == 1)
            key = ('rectangle' if kind else 'point')+'_'+str(outcome)
            c[key] = c.get(key, 0) + 1
        self.assertEqual(c, dict(point_0=56, point_1=40, rectangle_0=46, rectangle_1=18, rectangle_2=32))
        self.assertEqual(c, report()['native_amd64']['results'])
        boxes = [(1, 2, 4, 6), (7, 2, 9, 6)]
        self.assertEqual(pixman.geometry(0, boxes, (4,3,5,4)), (0,None))
        self.assertEqual(pixman.geometry(1, boxes, (3,2,8,6)), (2,None))
        self.assertEqual(pixman.geometry(1, boxes, (7,2,9,6)), (1,None))

    @unittest.skipUnless('PIXMAN' in os.environ, 'optional original Ubuntu Pixman ELF')
    def test_original_library(self):
        stream, meta = pixman.oracle(Path(os.environ['PIXMAN']))
        self.assertEqual(pixman.digest(stream), run.STREAM)
        self.assertEqual(report()['native_amd64'], meta)

    def test_matrix(self):
        profiles = report()['profiles']
        run.check_matrix(profiles)
        for p in profiles.values():
            out, err = rows_to_output(p)
            self.assertEqual(run.parse(out, err), p)
            for x, y in ((out, err+b'x'), (out.splitlines()[0], err), (out+out, err)):
                with self.assertRaises(ValueError):
                    run.parse(x, y)
            for key in ('retired','slices','push','lookups','emitter_calls','full_fetches'):
                bad = copy.deepcopy(p)
                bad['measurements']['exact_warm'][key] += 1
                with self.assertRaises(ValueError):
                    run.parse(*rows_to_output(bad))
        for key in ('executable_bytes', 'hit_full', 'miss_budget'):
            bad = copy.deepcopy(profiles)
            bad['2way_lookahead']['measurements']['exact_warm'][key] = 99999999
            with self.assertRaises(ValueError):
                run.check_matrix(bad)


if __name__ == '__main__':
    unittest.main()
