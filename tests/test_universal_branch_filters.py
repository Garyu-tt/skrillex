#!/usr/bin/env python3
"""Guard the Universal workflow's branch filters against stacked-PR regressions."""
from pathlib import Path
import re
import unittest

WORKFLOW = Path(__file__).resolve().parents[1] / ".github" / "workflows" / "switch.yml"


def branch_filter(source: str, event: str) -> set[str]:
    lines = source.splitlines()
    on_headers = [
        index for index, line in enumerate(lines)
        if re.fullmatch(r"on\\s*:\\s*(?:#.*)?", line)
    ]
    if len(on_headers) != 1:
        raise AssertionError("expected exactly one top-level on block")

    start = on_headers[0] + 1
    end = next(
        (index for index in range(start, len(lines))
         if lines[index] and not lines[index][0].isspace()),
        len(lines),
    )
    event_pattern = re.compile(rf"^  {re.escape(event)}:$")
    event_lines = [
        index for index in range(start, end)
        if event_pattern.fullmatch(lines[index])
    ]
    if len(event_lines) != 1:
        raise AssertionError(f"expected exactly one {event} event directly under on")

    event_line = event_lines[0]
    if event_line + 1 >= end:
        raise AssertionError(f"missing {event}.branches inline list")
    match = re.fullmatch(r"    branches: \[([^\]]*)\]", lines[event_line + 1])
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

    def test_duplicate_top_level_on_block_is_rejected(self):
        source = (
            "on:\n  push:\n    branches: [main]\n"
            "on:\n  pull_request:\n    branches: [main]\n"
        )
        with self.assertRaisesRegex(AssertionError, "exactly one top-level on block"):
            branch_filter(source, "push")

    def test_duplicate_on_header_with_yaml_whitespace_and_comment_is_rejected(self):
        source = (
            "on: # first trigger root\\n  push:\\n    branches: [main]\\n"
            "on :   # duplicate trigger root\\n  pull_request:\\n    branches: [main]\\n"
        )
        with self.assertRaisesRegex(AssertionError, "exactly one top-level on block"):
            branch_filter(source, "push")

    def test_nested_job_named_like_event_does_not_satisfy_filter(self):
        source = (
            "on:\n  push:\n    branches: [main]\n"
            "jobs:\n  pull_request:\n    branches: [main, 'chat/**']\n"
        )
        with self.assertRaisesRegex(AssertionError, "exactly one pull_request"):
            branch_filter(source, "pull_request")

    def test_duplicate_top_level_event_is_rejected(self):
        source = (
            "on:\n  push:\n    branches: [main]\n"
            "  push:\n    branches: ['chat/**']\n"
        )
        with self.assertRaisesRegex(AssertionError, "exactly one push"):
            branch_filter(source, "push")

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
