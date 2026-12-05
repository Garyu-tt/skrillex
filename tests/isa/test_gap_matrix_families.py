# SPDX-License-Identifier: GPL-3.0-or-later
from pathlib import Path
import sys
import unittest

ROOT = Path(__file__).resolve().parents[2]
if str(ROOT) not in sys.path:
    sys.path.insert(0, str(ROOT))

from tools.isa.gaps import build_gap_matrix


class GapFamilyTests(unittest.TestCase):
    def test_family_counts_partition_every_stage_and_state(self):
        stages = ("decode", "semantics", "translation", "verification")
        states = ("missing", "partial", "implemented_unverified", "verified", "unsupported_by_design")
        # Five state profiles, each repeated in two distinct families. The third
        # family shares an extension but not a category. All IDs share a mnemonic.
        families = (("BASE", "BINARY"), ("AVX", "SIMD"), ("BASE", "LOGICAL"))
        profiles = (
            ("missing",) * 4,
            ("partial", "missing", "unsupported_by_design", "missing"),
            ("implemented_unverified", "partial", "partial", "implemented_unverified"),
            ("verified",) * 4,
            ("unsupported_by_design",) * 4,
        )
        source = {"name": "intel-xed", "revision": "fixture"}
        catalog = {"schema_version": 1, "architecture": "x86", "catalog_state": "catalogued",
                   "scope": "all", "source": source, "forms": []}
        support = {"schema_version": 1, "architecture": "x86", "catalog_source": source, "forms": {}}
        expected = {}
        def stage_claim(state):
            claim = {"state": state, "evidence": []}
            if state == "unsupported_by_design":
                claim["rationale"] = "synthetic exclusion"
            elif state == "verified":
                claim["evidence"] = ["test:tests/isa/test_gap_matrix_families.py"]
            elif state != "missing":
                claim["evidence"] = ["code:tools/isa/gaps.py"]
            return claim
        for family_index, family in enumerate(families):
            chosen = profiles if family_index < 2 else profiles[1:4]
            expected[family] = chosen
            for index, profile in enumerate(chosen):
                ident = f"fixture-{family_index}-{index}"
                catalog["forms"].append({"id": ident, "state": "catalogued", "iclass": "ADD",
                                         "extension": family[0], "category": family[1]})
                if profile != profiles[0]:
                    support["forms"][ident] = {s: stage_claim(state) for s, state in zip(stages, profile)}
        report = build_gap_matrix(catalog, support, ROOT)
        self.assertEqual(report["entry_count"], 13)
        self.assertEqual(len(report["forms"]), 13)
        groups = {(g["extension"], g["category"]): g for g in report["families"]}
        self.assertEqual(set(groups), set(families))
        for family, profiles_for_family in expected.items():
            group = groups[family]
            self.assertEqual(group["entries"], len(profiles_for_family))
            for i, stage in enumerate(stages):
                want = {state: sum(p[i] == state for p in profiles_for_family) for state in states}
                self.assertEqual(group["stage_counts"][stage], want, (family, stage))
        for i, stage in enumerate(stages):
            want = {state: sum(p[i] == state for ps in expected.values() for p in ps) for state in states}
            self.assertEqual(report["stage_counts"][stage], want, stage)
            self.assertEqual(sum(want.values()), report["entry_count"])
        for row in report["forms"]:
            family_index, index = map(int, row["id"].split("-")[1:])
            profile = expected[families[family_index]][index]
            self.assertEqual(row["work_stages"], [s for s, state in zip(stages, profile)
                                                 if state in ("missing", "partial", "implemented_unverified")])
            self.assertEqual(row["excluded_stages"], [s for s, state in zip(stages, profile)
                                                     if state == "unsupported_by_design"])
        self.assertEqual(report["stage_counts"]["verification"]["verified"], 3)


if __name__ == "__main__":
    unittest.main()
