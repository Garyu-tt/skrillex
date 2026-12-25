# SPDX-License-Identifier: GPL-2.0-or-later
import itertools
from pathlib import Path
import subprocess
import sys
import tempfile
import unittest

from report_p0_compiler_frames import ENTRY, INDIRECT, collect, direct_frames


def node(name, size, kind='static'):
    return f'node: {{ title: "{name}" label: "{name}\\nfixture.c:1:1\\n{size} bytes ({kind})" }}\n'


def edge(source, target):
    return f'edge: {{ sourcename: "{source}" targetname: "{target}" }}\n'


class CompilerFrameInputs(unittest.TestCase):
    def test_cross_file_diamond_and_order_independence(self):
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            chunks = (
                node(ENTRY, 128) + edge(ENTRY, 'left') + edge(ENTRY, 'right') + edge(ENTRY, INDIRECT),
                node('left', 24) + edge('left', 'shared') + node('right', 48) + edge('right', 'shared'),
                node('shared', 16, 'dynamic,bounded') + node('unreachable', 10000, 'dynamic') + edge('unreachable', INDIRECT),
            )
            paths = []
            for i, chunk in enumerate(chunks):
                path = root / f'{i}.ci'
                path.write_text('graph: {\n' + chunk + '}\n', encoding='utf-8')
                paths.append(path)
            for order in itertools.permutations(paths):
                with self.subTest(order=order):
                    self.assertEqual(direct_frames(*collect(order)), ((192, (ENTRY, 'right', 'shared')), 4))
            script = Path(__file__).with_name('report_p0_compiler_frames.py')
            result = subprocess.run([sys.executable, str(script), *map(str, paths)], capture_output=True, text=True, check=True)
            self.assertIn('V2_REPORTED_DIRECT_CHAIN_BYTES=192\n', result.stdout)
            self.assertIn('V2_END_TO_END_STACK_BUDGET=NOT_MEASURED\n', result.stdout)
            self.assertEqual(result.stderr, '')

    def test_cli_refuses_invalid_records_without_success_report(self):
        with tempfile.TemporaryDirectory() as directory:
            path = Path(directory) / 'fixture.ci'
            base = node(ENTRY, 128) + edge(ENTRY, INDIRECT)
            script = Path(__file__).with_name('report_p0_compiler_frames.py')
            for record, diagnostic in ((node(ENTRY, 128), 'ambiguous frame'),
                                       ('node: malformed\n', 'unreadable node'),
                                       ('edge: malformed\n', 'unreadable edge'),
                                       (edge(ENTRY, 'absent'), 'missing reachable frame')):
                with self.subTest(diagnostic=diagnostic):
                    path.write_text(base + record, encoding='utf-8')
                    result = subprocess.run([sys.executable, str(script), str(path)], capture_output=True, text=True)
                    self.assertEqual(result.returncode, 1)
                    self.assertEqual(result.stdout, '')
                    self.assertIn(diagnostic, result.stderr)
            path.write_text(base, encoding='utf-8')
            result = subprocess.run([sys.executable, str(script), str(path)], capture_output=True, text=True, check=True)
            self.assertIn('V2_REPORTED_DIRECT_CHAIN_BYTES=128\n', result.stdout)


    def test_truncated_records_cannot_produce_success(self):
        with tempfile.TemporaryDirectory() as directory:
            path = Path(directory) / 'fixture.ci'
            script = Path(__file__).with_name('report_p0_compiler_frames.py')
            base = node(ENTRY, 128) + edge(ENTRY, INDIRECT)
            for record, diagnostic in ((node('leaf', 64), 'unreadable node'),
                                       (edge(ENTRY, 'leaf'), 'unreadable edge')):
                with self.subTest(diagnostic=diagnostic):
                    # Required fields survive truncation, but the record does not.
                    truncated = record.rstrip().removesuffix('}')
                    path.write_text(base + (node('leaf', 64) if diagnostic == 'unreadable edge' else '') + truncated, encoding='utf-8')
                    result = subprocess.run([sys.executable, str(script), str(path)],
                                            capture_output=True, text=True)
                    self.assertEqual(result.returncode, 1)
                    self.assertEqual(result.stdout, '')
                    self.assertIn(diagnostic, result.stderr)

    def test_indented_edges_are_not_silently_omitted(self):
        with tempfile.TemporaryDirectory() as directory:
            path = Path(directory) / 'fixture.ci'
            script = Path(__file__).with_name('report_p0_compiler_frames.py')
            base = node(ENTRY, 128) + edge(ENTRY, INDIRECT)
            for prefix in (' ', '  ', '\t', ' \t'):
                with self.subTest(prefix=prefix):
                    path.write_text(base + prefix + node('leaf', 64) + prefix + edge(ENTRY, 'leaf'), encoding='utf-8')
                    result = subprocess.run([sys.executable, str(script), str(path)], capture_output=True, text=True)
                    self.assertEqual(result.returncode, 0, result.stderr)
                    self.assertIn('V2_REPORTED_DIRECT_CHAIN_BYTES=192\n', result.stdout)
                    self.assertIn('V2_REACHABLE_DIRECT_FUNCTIONS=2\n', result.stdout)
                    self.assertEqual(result.stderr, '')
                    for record, diagnostic in ((edge(ENTRY, 'absent'), 'missing reachable frame'),
                                               ('edge: malformed\n', 'unreadable edge'),
                                               ('node: malformed\n', 'unreadable node')):
                        path.write_text(base + prefix + record, encoding='utf-8')
                        result = subprocess.run([sys.executable, str(script), str(path)], capture_output=True, text=True)
                        self.assertEqual(result.returncode, 1)
                        self.assertEqual(result.stdout, '')
                        self.assertIn(diagnostic, result.stderr)


if __name__ == '__main__':
    unittest.main()
