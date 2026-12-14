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


    def test_shared_callee_is_counted_once_per_chain(self):
        frames = {ENTRY: (128, 'static'), 'left': (48, 'static'),
                  'right': (64, 'dynamic,bounded'), 'shared': (32, 'static'),
                  'unused': (9999, 'dynamic')}
        edges = {ENTRY: {'left', 'right', INDIRECT}, 'left': {'shared'},
                 'right': {'shared'}, 'unused': {'unused', INDIRECT}}
        self.assertEqual(direct_frames(frames, edges),
                         ((224, (ENTRY, 'right', 'shared')), 4))
        # Equal totals use a stable lexical tie-break, independent of input order.
        frames['left'] = (64, 'static')
        for order in (('left', 'right'), ('right', 'left')):
            reordered = {ENTRY: set((*order, INDIRECT)),
                         **{name: {'shared'} for name in order},
                         'unused': edges['unused']}
            self.assertEqual(direct_frames(frames, reordered),
                             ((224, (ENTRY, 'right', 'shared')), 4))
        # A shared callee is not a cycle, but a back edge really is one.
        with self.assertRaisesRegex(ValueError, 'cycle'):
            direct_frames(frames, dict(edges, shared={'left'}))
        with self.assertRaisesRegex(ValueError, 'no bounded'):
            direct_frames(frames, dict(edges, shared={'unused'}))


if __name__ == '__main__':
    unittest.main()
