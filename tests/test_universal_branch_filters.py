#!/usr/bin/env python3
"""Guard the Universal workflow's branch filters against stacked-PR regressions."""
from pathlib import Path
import re
import unittest

WORKFLOW = Path(__file__).resolve().parents[1] / ".github" / "workflows" / "switch.yml"


def branch_filter(source: str, event: str) -> set[str]:
    match = re.search(
        rf"(?m)^  {re.escape(event)}:\n    branches: \[([^\]]*)\]$",
        source,
    )
    if match is None:
        raise AssertionError(f"missing {event}.branches inline list")
    values = [part.strip().strip("'\"") for part in match.group(1).split(",")]
    if any(not value for value in values):
        raise AssertionError(f"{event}.branches contains an empty entry")
    if len(values) != len(set(values)):
        raise AssertionError(f"{event}.branches contains duplicate entries")
    return set(values)


class UniversalBranchFilterTests(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.source = WORKFLOW.read_text(encoding="utf-8")

    def test_push_runs_for_supported_working_branches(self):
        self.assertTrue(
            {"main", "fix/linux-*", "chat/**", "qa/**", "ci/**"}
            <= branch_filter(self.source, "push")
        )

    def test_pull_request_runs_for_stacked_target_branches(self):
        self.assertTrue(
            {"main", "fix/linux-*", "chat/**", "qa/**", "codex/**", "mirbi/**", "ci/**"}
            <= branch_filter(self.source, "pull_request")
        )


if __name__ == "__main__":
    unittest.main()
