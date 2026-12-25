# SPDX-License-Identifier: GPL-2.0-or-later
import itertools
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

    def test_nonlexical_topology_and_unreachable_cycle(self):
        # A compiler's symbols need not be in topological or lexical order.
        names = (ENTRY, 'z', 'a', 'm', 'b')
        possible = tuple(itertools.combinations(names, 2))
        frames = {name: (size, 'static')
                  for name, size in zip(names, (8, 16, 0, 16, 4))}
        frames.update(unreachable1=(9999, 'dynamic'), unreachable2=(9999, 'static'))
        for mask in range(1 << len(possible)):
            edges = {name: set() for name in reversed(names)}
            for bit, (source, target) in enumerate(possible):
                if mask & (1 << bit):
                    edges[source].add(target)
            edges[ENTRY].add(INDIRECT)
            edges.update(unreachable1={'unreachable2'}, unreachable2={'unreachable1'})
            paths = [(ENTRY,)]
            for path in paths:
                paths.extend(path + (target,) for target in edges[path[-1]]
                             if target != INDIRECT)
            expected = max((sum(frames[name][0] for name in path), path)
                           for path in paths)
            reachable = len({name for path in paths for name in path})
            with self.subTest(mask=mask):
                self.assertEqual(direct_frames(frames, edges), (expected, reachable))

    def test_exhaustive_small_dags_against_path_enumeration(self):
        # Independent, intentionally simple path oracle for a bounded graph.
        # Exhaust every forward-edge subset and two frame-size profiles.
        names = (ENTRY, 'a', 'b', 'c', 'd')
        possible = tuple(itertools.combinations(names, 2))
        for sizes in ((0, 0, 0, 0, 0), (8, 0, 16, 16, 4)):
            frames = {name: (size, 'static') for name, size in zip(names, sizes)}
            for mask in range(1 << len(possible)):
                edges = {name: set() for name in names}
                for bit, (source, target) in enumerate(possible):
                    if mask & (1 << bit):
                        edges[source].add(target)
                edges[ENTRY].add(INDIRECT)
                paths = [(ENTRY,)]
                for path in paths:
                    paths.extend(path + (target,) for target in edges[path[-1]]
                                 if target != INDIRECT)
                expected = max((sum(frames[name][0] for name in path), path)
                               for path in paths)
                reachable = len({name for path in paths for name in path})
                with self.subTest(mask=mask, sizes=sizes):
                    self.assertEqual(direct_frames(frames, edges),
                                     (expected, reachable))


if __name__ == '__main__':
    unittest.main()
