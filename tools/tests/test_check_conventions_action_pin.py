import os
import sys
import tempfile
import unittest
from collections import defaultdict
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
sys.path.insert(0, str(Path(__file__).resolve().parent))
import check_conventions
from check_conventions import Check
from test_check_conventions_ci_gate import WORKFLOWS, commit, run_checker, workflow_path

SHA = "3d3c42e5aac5ba805825da76410c181273ba90b1"
OTHER_SHA = "55cc8345863c7cc4c66a329aec7e433d2d1c52a9"


def workflow(steps, trigger="  push:\n    branches: [main]\n"):
    return f"name: Test\n\non:\n{trigger}\njobs:\n  build:\n    runs-on: ubuntu-latest\n    steps:\n{steps}"


CASES = {
    "pinned_with_comment": workflow(f"      - uses: actions/checkout@{SHA} # v7.0.1\n"),
    "pinned_subpath_with_comment": workflow(f"      - name: Restore\n        uses: actions/cache/restore@{OTHER_SHA} # v6.1.0\n"),
    "pinned_quoted": workflow(f"      - uses: 'actions/checkout@{SHA}' # v7.0.1\n"),
    "local_action": workflow("      - uses: ./.github/actions/setup\n"),
    "docker_action": workflow("      - uses: docker://alpine:3.20\n"),
    "unpinned_tag": workflow("      - uses: actions/checkout@v7\n"),
    "unpinned_subpath_tag": workflow("      - uses: actions/cache/restore@v6\n"),
    "unpinned_quoted_tag": workflow('      - uses: "actions/checkout@v7"\n'),
    "short_sha": workflow("      - uses: actions/checkout@3d3c42e5\n"),
    "non_hex_ref": workflow("      - uses: actions/checkout@" + "g" * 40 + "\n"),
    "uses_in_run_block": workflow("      - run: |\n          uses: actions/checkout@v7\n"),
    "commented_uses": workflow("      # - uses: actions/checkout@v7\n      - run: echo ok\n"),
    "unpinned_after_run_block": workflow("      - run: |\n          echo ok\n      - uses: actions/checkout@v7\n"),
}


class ActionPinTests(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        directory = tempfile.TemporaryDirectory()
        cls.addClassCleanup(directory.cleanup)
        root = Path(directory.name)
        commit(root, {f"{case}.yml": text for case, text in CASES.items()})
        original = Path.cwd()
        try:
            os.chdir(root)
            check = Check("HEAD~1", "HEAD")
            check.workflows()
        finally:
            os.chdir(original)
        cls.checked = set(check.status)
        cls.findings = defaultdict(list)
        for finding in check.findings:
            cls.findings[finding[1]].append(finding)

    def assertPinned(self, case):
        self.assertIn(workflow_path(case), self.checked)
        self.assertEqual([finding for finding in self.findings[workflow_path(case)] if finding[0] == "action-pin"], [])

    def assertUnpinned(self, case, detail):
        findings = self.findings[workflow_path(case)]
        self.assertIn(workflow_path(case), self.checked)
        self.assertIn(detail, [found_detail for rule, _, _, found_detail in findings if rule == "action-pin"], findings)

    def test_valid_sha_pins_with_comments_pass(self):
        self.assertPinned("pinned_with_comment")
        self.assertPinned("pinned_subpath_with_comment")
        self.assertPinned("pinned_quoted")

    def test_local_and_docker_actions_pass(self):
        self.assertPinned("local_action")
        self.assertPinned("docker_action")

    def test_uses_inside_run_block_and_comments_are_ignored(self):
        self.assertPinned("uses_in_run_block")
        self.assertPinned("commented_uses")

    def test_unpinned_tag_fails_with_exit_code_one(self):
        self.assertUnpinned("unpinned_tag", "actions/checkout@v7")
        result = run_checker({"test.yml": CASES["unpinned_tag"]})
        self.assertEqual(result.returncode, 1, result.stdout + result.stderr)
        self.assertIn("[action-pin]", result.stdout)
        self.assertIn("actions/checkout@v7", result.stdout)

    def test_unpinned_subpath_and_quoted_tags_fail(self):
        self.assertUnpinned("unpinned_subpath_tag", "actions/cache/restore@v6")
        self.assertUnpinned("unpinned_quoted_tag", "actions/checkout@v7")

    def test_short_sha_and_non_hex_ref_fail(self):
        self.assertUnpinned("short_sha", "actions/checkout@3d3c42e5")
        self.assertUnpinned("non_hex_ref", "actions/checkout@" + "g" * 40)

    def test_unpinned_after_run_block_fails(self):
        self.assertUnpinned("unpinned_after_run_block", "actions/checkout@v7")

    def test_unpinned_actions_helper_handles_all_cases(self):
        self.assertEqual(check_conventions.unpinned_actions([f"      - uses: actions/checkout@{SHA} # v7.0.1"]), [])
        self.assertEqual(check_conventions.unpinned_actions(["      - uses: ./local"]), [])
        self.assertEqual(check_conventions.unpinned_actions(["      - uses: actions/checkout@v7"]), [(1, "actions/checkout@v7")])

    def test_repository_workflows_pass(self):
        files = {path.name: path.read_text(encoding="utf-8") for path in WORKFLOWS.glob("*.y*ml")}
        self.assertGreaterEqual(len(files), 26)
        result = run_checker(files)
        self.assertEqual(result.returncode, 0, result.stdout + result.stderr)
        self.assertNotIn("action-pin", result.stdout, result.stdout + result.stderr)


if __name__ == "__main__":
    unittest.main()
