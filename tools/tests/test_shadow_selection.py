import json
import os
import sys
import tempfile
import unittest
from pathlib import Path
from unittest import mock

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))

import shadow_selection


def entry(target, registered="core/libs/CMakeLists.txt"):
    return {"registered": [registered], "arguments": [], "sets": [], "requires": [], "depends": [], "target": target}


GRAPH = {
    "tests": {"alpha": entry("alpha_tests"), "beta": entry("beta_tests")},
    "closures": {"alpha_tests": ["core/libs/alpha/a.cpp", "core/libs/alpha/a.hpp"],
                 "beta_tests": ["core/libs/beta/b.cpp"]},
}

LOG = """
1/3 Test #1: alpha ............................   Passed    0.10 sec
2/3 Test #2: beta .............................***Failed    0.20 sec
3/3 Test #3: gamma ............................***Failed    0.20 sec

The following tests FAILED:
\t  2 - beta (Failed)
\t  3 - gamma (Failed)
Total Test time (real) =   0.55 sec
Errors while running CTest
"""


RETRY_LOG = """
1/2 Test #1: alpha ............................***Failed    0.10 sec
2/2 Test #1: alpha ............................   Passed    0.10 sec
"""


class ShadowSelectionTests(unittest.TestCase):
    def test_tests_that_did_not_execute_do_not_count_as_ran(self):
        log = ("1/3 Test #1: alpha ............................***Not Run (Disabled)   0.00 sec\n"
               "2/3 Test #2: beta .............................***Skipped   0.01 sec\n"
               "3/3 Test #3: gamma ............................***Not Run   0.00 sec\n")
        ran, failed = shadow_selection.ctest_results(log)
        self.assertEqual((ran, failed), (set(), set()))

    def test_reads_test_times(self):
        seconds, wall = shadow_selection.ctest_seconds(LOG + RETRY_LOG)
        self.assertEqual(wall, 0.55)
        self.assertAlmostEqual(seconds["alpha"], 0.30)
        self.assertAlmostEqual(seconds["beta"], 0.20)

    def test_failed_attempt_that_passes_on_retry_still_counts(self):
        ran, failed = shadow_selection.ctest_results(RETRY_LOG)
        self.assertEqual(ran, {"alpha"})
        self.assertEqual(failed, {"alpha"})

    def test_ctest_results_reads_ran_and_failed(self):
        ran, failed = shadow_selection.ctest_results(LOG)
        self.assertEqual(ran, {"alpha", "beta", "gamma"})
        self.assertEqual(failed, {"beta", "gamma"})

    def test_failed_test_outside_the_selection_is_missed(self):
        report = shadow_selection.compare(GRAPH, ["core/libs/alpha/a.hpp"], {"alpha", "beta"}, {"beta"})
        self.assertEqual(report["mode"], "selected")
        self.assertEqual(report["selected"], 1)
        self.assertEqual(report["missed"], ["beta"])
        self.assertEqual((report["omitted"], report["omitted_that_ran"]), (1, 1))

    def test_counts_left_out_tests_that_did_not_run(self):
        report = shadow_selection.compare(GRAPH, ["core/libs/alpha/a.hpp"], {"alpha"}, set())
        self.assertEqual((report["omitted"], report["omitted_that_ran"]), (1, 0))

    def test_failed_test_inside_the_selection_is_not_missed(self):
        report = shadow_selection.compare(GRAPH, ["core/libs/beta/b.cpp"], {"beta"}, {"beta"})
        self.assertEqual(report["missed"], [])

    def test_tests_missing_from_the_graph_are_reported_apart(self):
        report = shadow_selection.compare(GRAPH, ["core/libs/alpha/a.cpp"], set(), {"gamma"})
        self.assertEqual(report["missed"], [])
        self.assertEqual(report["unknown"], ["gamma"])

    def test_build_wide_change_is_a_full_run(self):
        report = shadow_selection.compare(GRAPH, ["CMakeLists.txt"], {"alpha"}, {"beta"})
        self.assertEqual(report["mode"], "full")
        self.assertEqual(report["missed"], [])

    def test_full_run_still_reports_failures_outside_the_graph(self):
        report = shadow_selection.compare(GRAPH, ["CMakeLists.txt"], {"alpha"}, {"beta", "new_test"})
        self.assertEqual(report["mode"], "full")
        self.assertEqual(report["unknown"], ["new_test"])

    def test_compare_and_replay_commands_finish(self):
        with tempfile.TemporaryDirectory() as temp, \
                mock.patch.dict(os.environ, {"GITHUB_STEP_SUMMARY": str(Path(temp) / "summary.md")}):
            root = Path(temp)
            (root / "graph.json").write_text(json.dumps(GRAPH), encoding="utf-8")
            (root / "changed.txt").write_text("core/libs/alpha/a.hpp\n", encoding="utf-8")
            (root / "ctest.log").write_text(LOG, encoding="utf-8")
            records = [{"pr": 1, "changed": ["core/libs/alpha/a.hpp"], "failed": ["beta"]},
                       {"pr": 2, "changed": ["core/libs/beta/b.cpp"], "failed": ["beta"]}]
            (root / "records.json").write_text(json.dumps(records), encoding="utf-8")
            self.assertEqual(shadow_selection.main(["compare", str(root / "graph.json"), str(root / "changed.txt"),
                                                    str(root / "ctest.log"), "--json", str(root / "out.json")]), 0)
            self.assertEqual(json.loads((root / "out.json").read_text(encoding="utf-8"))["missed"], ["beta"])
            self.assertEqual(shadow_selection.main(["replay", str(root / "graph.json"), str(root / "records.json")]), 0)
            self.assertEqual(shadow_selection.main(["compare", str(root / "graph.json"), str(root / "changed.txt"),
                                                    str(root / "missing.log")]), 0)
            self.assertIn("CTest did not run", (root / "summary.md").read_text(encoding="utf-8"))


if __name__ == "__main__":
    unittest.main()
