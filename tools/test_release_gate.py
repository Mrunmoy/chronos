# SPDX-License-Identifier: MIT
# Copyright (c) 2026 Mrunmoy <mrunmoy@gmail.com>
"""Local checks for tools/release_gate.py. Does not publish."""

from __future__ import annotations

import unittest

import release_gate


class ChronosReleaseGateTest(unittest.TestCase):
    def test_dispatch_requires_successful_ci_push_on_main(self) -> None:
        sha = "a" * 40
        ok, reason = release_gate.decide("workflow_dispatch", sha, runs=[])
        self.assertFalse(ok)
        self.assertIn("no successful CI", reason)

        ok, reason = release_gate.decide(
            "workflow_dispatch",
            sha,
            runs=[
                {
                    "name": "ci",
                    "path": ".github/workflows/ci.yml",
                    "head_sha": sha,
                    "head_branch": "main",
                    "event": "push",
                    "conclusion": "success",
                }
            ],
        )
        self.assertTrue(ok)

    def test_workflow_run_requires_merged_main_pr(self) -> None:
        sha = "b" * 40
        ok, _ = release_gate.decide(
            "workflow_run",
            sha,
            ci_conclusion="success",
            ci_event="push",
            ci_head_branch="main",
            pulls=[],
        )
        self.assertFalse(ok)
        ok, _ = release_gate.decide(
            "workflow_run",
            sha,
            ci_conclusion="success",
            ci_event="push",
            ci_head_branch="main",
            pulls=[
                {
                    "merged_at": "2026-01-01T00:00:00Z",
                    "base": {"ref": "main"},
                    "merge_commit_sha": sha,
                }
            ],
        )
        self.assertTrue(ok)


if __name__ == "__main__":
    unittest.main()
