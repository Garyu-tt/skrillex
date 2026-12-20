# SPDX-License-Identifier: GPL-2.0-or-later
import unittest

from report_p0_compiler_frames import ENTRY, INDIRECT, direct_frames


class CompilerFrames(unittest.TestCase):
    def test_deep_direct_chain_and_cycle(self):
        names = [ENTRY] + [f"f{i:04d}" for i in range(2500)]
        frame = {name: (16, 'static') for name in names}
        edge = {name: {target} for name, target in zip(names, names[1:])}
        edge[ENTRY].add(INDIRECT)
        self.assertEqual(direct_frames(frame, edge),
                         ((16 * len(names), tuple(names)), len(names)))
        edge[names[-1]] = {names[1]}
        with self.assertRaisesRegex(ValueError, 'cycle'):
            direct_frames(frame, edge)
        edge[names[-1]] = {'absent'}
        with self.assertRaisesRegex(ValueError, 'missing'):
            direct_frames(frame, edge)

    def test_shared_callee_and_equal_cost_tie(self):
        frame = {ENTRY: (16, 'static'), 'a': (0, 'static'),
                 'b': (0, 'static'), 'shared': (0, 'static')}
        edge = {ENTRY: {'a', 'b', INDIRECT}, 'a': {'shared'}, 'b': {'shared'}}
        self.assertEqual(direct_frames(frame, edge),
                         ((16, (ENTRY, 'b', 'shared')), 4))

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


if __name__ == '__main__':
    unittest.main()
