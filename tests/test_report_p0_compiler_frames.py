# SPDX-License-Identifier: GPL-2.0-or-later
import unittest

from report_p0_compiler_frames import ENTRY, INDIRECT, direct_frames


class CompilerFrames(unittest.TestCase):
    def test_closed_direct_chain_and_indirect_boundary(self):
        frame = {ENTRY: (128, 'static'), 'leaf': (32, 'dynamic,bounded')}
        edge = {ENTRY: {'leaf', INDIRECT}}
        self.assertEqual(direct_frames(frame, edge), ((160, (ENTRY, 'leaf')), 2))
        bad = (
            ({ENTRY: (128, 'static')}, edge, 'missing'),
            (frame, dict(edge, leaf={ENTRY}), 'cycle'),
            (dict(frame, leaf=(32, 'dynamic')), edge, 'no bounded'),
            (frame, {ENTRY: {'leaf'}}, 'runner boundary'),
            (frame, dict(edge, leaf={INDIRECT}), 'runner boundary'),
        )
        for frames, edges, message in bad:
            with self.subTest(message=message, edges=edges):
                with self.assertRaisesRegex(ValueError, message):
                    direct_frames(frames, edges)

    def test_deep_chain_and_deep_cycle(self):
        names = [ENTRY] + [f'fn{i}' for i in range(2000)]
        frames = {name: (8, 'static') for name in names}
        edges = {a: {b} for a, b in zip(names, names[1:])}
        edges[ENTRY].add(INDIRECT)
        self.assertEqual(direct_frames(frames, edges),
                         ((8 * len(names), tuple(names)), len(names)))
        edges[names[-1]] = {names[1000]}
        with self.assertRaisesRegex(ValueError, 'cycle'):
            direct_frames(frames, edges)

    def test_shared_suffix_and_tie_break(self):
        frames = {ENTRY: (8, 'static'), 'a': (16, 'static'),
                  'b': (16, 'static'), 'leaf': (0, 'static')}
        edges = {ENTRY: {'a', 'b', INDIRECT}, 'a': {'leaf'}, 'b': {'leaf'}}
        self.assertEqual(direct_frames(frames, edges),
                         ((24, (ENTRY, 'b', 'leaf')), 4))
        edges['leaf'] = {INDIRECT}
        with self.assertRaisesRegex(ValueError, 'runner boundary'):
            direct_frames(frames, edges)


if __name__ == '__main__':
    unittest.main()
