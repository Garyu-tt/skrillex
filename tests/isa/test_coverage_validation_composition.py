# SPDX-License-Identifier: GPL-3.0-or-later
import tempfile
from pathlib import Path
import sys
import unittest

ROOT = Path(__file__).resolve().parents[2]
if str(ROOT) not in sys.path:
    sys.path.insert(0, str(ROOT))
from tools.isa import coverage


class CoverageValidationCompositionTests(unittest.TestCase):
    def test_strict_schema_and_evidence_preserve_local_path_collection(self):
        source = {'name':'synthetic','revision':'fixture'}
        catalog = {'schema_version':1,'architecture':'x86','catalog_state':'catalogued',
                   'source':source,'forms':[{'id':'fixture','state':'catalogued'}]}
        claim = {stage:{'state':'missing','evidence':[]} for stage in coverage.STAGES}
        support = {'schema_version':1,'architecture':'x86','catalog_source':source,
                   'forms':{'fixture':claim}}
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory).resolve()
            evidence = root / 'test.txt'
            evidence.write_text('synthetic', encoding='utf-8')
            claim['decode'] = {'state':'verified','evidence':['test:test.txt::case']}
            versions = [1,True,False,1.0,0,2,'1',None,[],{}]
            for cv in versions:
                for sv in versions:
                    with self.subTest(cv=cv,sv=sv):
                        paths = set()
                        c = {**catalog,'schema_version':cv}
                        s = {**support,'schema_version':sv}
                        if type(cv) is int and cv == 1 and type(sv) is int and sv == 1:
                            counts = coverage.validate_support(c,s,root,local_paths=paths)
                            self.assertEqual(counts['decode']['verified'],1)
                            self.assertEqual(paths,{evidence})
                        else:
                            with self.assertRaisesRegex(coverage.XedFormatError,'schema version 1'):
                                coverage.validate_support(c,s,root,local_paths=paths)
                            self.assertEqual(paths,set())
            for kind in ('test','code','hardware','external','command'):
                for suffix in ('',' \t','\u2003'):
                    with self.subTest(kind=kind,suffix=suffix):
                        claim['decode'] = {'state':'partial','evidence':[kind+':'+suffix]}
                        with self.assertRaisesRegex(coverage.XedFormatError,'evidence detail must be non-empty'):
                            coverage.validate_support(catalog,support,root,local_paths=set())
            for item in ('test:test.txt','code:test.txt','hardware:fixture','external:fixture','command:fixture'):
                with self.subTest(item=item):
                    paths = set()
                    claim['decode'] = {'state':'partial','evidence':[item]}
                    counts = coverage.validate_support(catalog,support,root,local_paths=paths)
                    self.assertEqual(counts['decode']['partial'],1)
                    self.assertEqual(paths,{evidence} if item.startswith(('test:','code:')) else set())


if __name__ == '__main__':
    unittest.main()
