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
    return {item.strip().strip("\"'") for item in match.group(1).split(",")}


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


    def test_host_job_keeps_sanitizer_and_isa_qualification(self):
        text = WORKFLOW.read_text(encoding="utf-8")
        host = re.search(r"(?ms)^  host-regression:\\n(.*?)(?=^  aarch64-execution:)", text)
        self.assertIsNotNone(host, "host-regression job is missing")
        for required in (
            "Address and undefined behavior sanitizers",
            "Verify the pinned Intel XED inventory",
            "Verify the pinned SPIR-V inventory",
        ):
            with self.subTest(required=required):
                self.assertIn(required, host.group(1))

    def test_switch_build_keeps_binary_validation_and_artifact_upload(self):
        text = WORKFLOW.read_text(encoding="utf-8")
        build = re.search(r"(?ms)^  build:\\n(.*)$", text)
        self.assertIsNotNone(build, "Switch build job is missing")
        for required in (
            "make switch",
            'test "$(dd if=build/Skrillex-Universal.nro bs=1 skip=16 count=4 2>/dev/null)" = NRO0',
            "actions/upload-artifact@v4",
            "Skrillex-Universal.nro",
            "SHA256SUMS",
        ):
            with self.subTest(required=required):
                self.assertIn(required, build.group(1))

if __name__ == "__main__":
    unittest.main()
