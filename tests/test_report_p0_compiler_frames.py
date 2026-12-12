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


if __name__ == '__main__':
    unittest.main()
