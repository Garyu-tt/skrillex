#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Guard the branch filters that make stacked Universal PRs receive full CI."""

from pathlib import Path
import re
import unittest

ROOT = Path(__file__).resolve().parents[1]
WORKFLOW = ROOT / ".github" / "workflows" / "switch.yml"
EXPECTED = {"main", "chat/**", "qa/**", "ci/**"}


def branch_filter(section: str) -> set[str]:
    match = re.search(r"(?m)^\s+branches:\s*\[([^]]*)\]\s*$", section)
    if not match:
        raise AssertionError("branch filter must use the reviewed inline list form")
    values = [item.strip().strip(chr(34) + "'") for item in match.group(1).split(",")]
    if any(not value for value in values):
        raise AssertionError("branch filter contains an empty entry")
    if len(values) != len(set(values)):
        raise AssertionError("branch filter contains duplicate entries")
    return set(values)


def top_level_block(text: str, key: str) -> list[str]:
    lines = text.splitlines()
    starts = [i for i, line in enumerate(lines) if line == f"{key}:"]
    if len(starts) != 1:
        raise AssertionError(f"expected exactly one top-level {key!r} section, found {len(starts)}")
    start = starts[0]
    end = next(
        (i for i in range(start + 1, len(lines)) if lines[i] and not lines[i][0].isspace()),
        len(lines),
    )
    return lines[start + 1:end]


class UniversalWorkflowContract(unittest.TestCase):
    def test_push_and_pull_request_cover_the_same_integration_branches(self):
        text = WORKFLOW.read_text(encoding="utf-8")
        push = re.search(r"(?ms)^  push:\n(.*?)(?=^  pull_request:)", text)
        pull = re.search(r"(?ms)^  pull_request:\n(.*?)(?=^  workflow_dispatch:)", text)
        self.assertIsNotNone(push, "push trigger section is missing")
        self.assertIsNotNone(pull, "pull_request trigger section is missing")
        self.assertEqual(branch_filter(push.group(1)), EXPECTED)
        self.assertEqual(branch_filter(pull.group(1)), EXPECTED)

    def test_full_qualification_jobs_remain_wired(self):
        text = WORKFLOW.read_text(encoding="utf-8")
        for job in ("host-regression:", "aarch64-execution:", "build:"):
            with self.subTest(job=job):
                self.assertIn("\n  " + job, text)
        self.assertRegex(
            text,
            r"(?m)^    needs:\s*\[host-regression,\s*aarch64-execution\]\s*$",
        )

    def test_manual_dispatch_and_read_only_permissions_remain_available(self):
        text = WORKFLOW.read_text(encoding="utf-8")
        triggers = top_level_block(text, "on")
        permissions = [line.strip() for line in top_level_block(text, "permissions") if line.strip()]
        self.assertIn("  workflow_dispatch:", triggers)
        self.assertEqual(permissions, ["contents: read"])

    def test_duplicate_top_level_sections_are_rejected(self):
        duplicate = "on:\n  workflow_dispatch:\npermissions:\n  contents: read\non:\n  push:\n"
        with self.assertRaisesRegex(AssertionError, "exactly one top-level 'on'"):
            top_level_block(duplicate, "on")
        with self.assertRaisesRegex(AssertionError, "exactly one top-level 'permissions'"):
            top_level_block("on:\n  workflow_dispatch:\npermissions:\n  contents: read\npermissions:\n  contents: write\n", "permissions")

    def test_duplicate_branch_filters_are_rejected(self):
        duplicate = "    branches: [main, chat/**, main]"
        with self.assertRaisesRegex(AssertionError, "duplicate entries"):
            branch_filter(duplicate)

    def test_empty_branch_filter_entries_are_rejected(self):
        empty = "    branches: [main, , chat/**]"
        with self.assertRaisesRegex(AssertionError, "empty entry"):
            branch_filter(empty)


if __name__ == "__main__":
    unittest.main()
