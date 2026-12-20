# SPDX-License-Identifier: GPL-3.0-or-later
"""Counter model tests. These never compile, run guest code or time anything."""
import unittest
import compare as c


def mock(a, timed=False):
    lines = [] if timed else [
        'Canonical low/high remaps, poll changes, NX and one-instruction budget: 20 PASS',
        'Mixed four exact budgets PASS',
        'SoftFloat ADDSS=3 FLD1+FADD=2 PASS']
    count = 8192 if timed else 128
    for clear in (0,1):
        nums = list(c.expected(a,clear,count).values()) + [1000000 if timed else 0]
        lines.append('mixed ' + ' '.join(map(str,nums)))
    return '\n'.join(lines)+'\n'


class Model(unittest.TestCase):
    def test_counts(self):
        for a in range(2):
            for clear in range(2):
                v = c.expected(a,clear,1)
                self.assertEqual((v['retired'],v['native_blocks'],v['executed_hits']),(4,2,2))
                self.assertEqual(v['exec_bytes'], ((2882,3842),(1939,3859))[a][clear])
                self.assertEqual(v['exec_spans'], ((5,7),(5,9))[a][clear])
                self.assertEqual(v['full_fetches'],3-a)
                self.assertEqual(v['fetch_ad_commits'],clear)
                self.assertEqual(v['hit_prefix']+v['hit_full'],v['executed_hits'])

    def test_roundtrip(self):
        for a in (0,1):
            for t in (False,True):
                data = c.parse(mock(a,t),a,t)
                self.assertEqual([x['clear_A'] for x in data],[0,1])
                for row in data:
                    self.assertEqual(row['thread_ns']>0,t)
                with self.assertRaises(ValueError):
                    c.parse(mock(a,t),1-a,t)

    def test_corrupt_count_in_either_phase(self):
        for a in (0,1):
            for idx in (-2,-1):
                for i in range(len(c.FIELDS)):
                    text = mock(a).splitlines()
                    fields = text[idx].split()
                    fields[i+1] = str(int(fields[i+1])+1)
                    text[idx] = ' '.join(fields)
                    with self.assertRaises(ValueError):
                        c.parse('\n'.join(text),a,False)

    def test_invalid_framing(self):
        x = mock(1)
        for t in (x.split('\n',1)[1], x+x, x.replace('mixed ','mixed 0'),
                  x.rsplit('\n',2)[0], x.replace(' PASS',' FAIL')):
            with self.assertRaises(ValueError):
                c.parse(t,1,False)


if __name__ == '__main__':
    unittest.main()
