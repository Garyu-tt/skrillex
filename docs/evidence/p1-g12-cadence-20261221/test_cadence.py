import json
from pathlib import Path
import runpy
import unittest

c = runpy.run_path(str(Path(__file__).with_name("cadence.py")))
Used, CAP, compare = c["Used"], c["CAP"], c["compare"]


class Cadence(unittest.TestCase):
    def test_pre_xorg(self):
        r = c["report"]()
        self.assertEqual(r["pre_xorg_g11_minus_g10"]["sum"],
                         (4106077716, 567733, 7696820554980, 14447))
        self.assertEqual(r["g11_begin_to_help_minus_g10_prompt_to_help"][:2],
                         (1928989918, 267216))
        self.assertEqual(r["manifests_to_client_g11_minus_g10"],
                         (-71998425, 2671, -176329452))

    def test_right_censor(self):
        r = c["report"]()
        self.assertFalse(r["predictive_bound"])
        self.assertEqual(r["g11_tail_without_resource"], (354247465, 43755, 737792364))
        self.assertEqual(r["g11_tail_minus_g10_first"], (10099786, 1290, -2619270))
        self.assertEqual(r["g11_tail_runner_ns"], 750478526693)
        self.assertEqual(r["g11_unused_at_stop"], (0, 88210, 1938000000))
        self.assertEqual(r["g10_unused_at_stop"], (939153477, 0, 2937000000))

    def test_latest_client(self):
        b = compare("client", c["G11"]["client"])
        self.assertEqual(b["historical_cut"], (11591812846, 1596531, 23138588366))
        self.assertEqual(b["signed_difference"], (-53939689, 78496, 1814380730))

    def test_whole_paths(self):
        # Dispatch uses the larger G10 instruction total and G11 call total.
        self.assertEqual(c["remaining"]("dispatch"), (2969439595, 378968, 5912055075))
        for stage in c["STAGES"]:
            wanted = c["remaining"](stage) + c["LAST"]
            for run in (c["G10"], c["G11"]):
                path = run["client"] - run[stage] + c["LAST"]
                self.assertGreaterEqual(min(wanted - path), 0)

    def test_distinct_caps(self):
        for stage in c["STAGES"]:
            cut = CAP - c["remaining"](stage) - c["LAST"]
            self.assertEqual(compare(stage, cut)["signed_difference"], (0, 0, 0))
            for unit in (Used(1, 0, 0), Used(0, 1, 0), Used(0, 0, 1)):
                self.assertEqual(min(compare(stage, cut + unit)["signed_difference"]), -1)

    def test_invalid(self):
        self.assertRaises(ValueError, compare, "cursor", CAP)
        for sample in (Used(-1, 0, 0), Used(True, 0, 0), Used(0, 1.0, 1),
                       Used(0, 1650001, 0), Used(12000000001, 0, 0), Used(0, 0, 24000000001)):
            self.assertRaises(ValueError, compare, "ready", sample)
        for item in (("a", "00:00:02", 2, 2), ("b", "00:00:00", 2, 2),
                     ("b", "00:00:02", 2, 1), ("b", "00:00:02", 1, 2)):
            self.assertRaises(ValueError, c["cuts"], "00:00:00", [("a", "00:00:01", 1, 1), item])

    def test_frozen_output(self):
        path = Path(__file__).with_name("result.json")
        self.assertEqual(path.read_text(encoding="ascii"),
                         json.dumps(c["report"](), sort_keys=True, indent=2) + "\n")


if __name__ == "__main__":
    unittest.main()
