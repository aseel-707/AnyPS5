import io
import json
import sys
import tempfile
import unittest
from contextlib import redirect_stdout
from pathlib import Path
from unittest import mock

TOOLS_DIR = Path(__file__).resolve().parents[1]
if str(TOOLS_DIR) not in sys.path:
    sys.path.insert(0, str(TOOLS_DIR))

import bad_draw_finder as finder


class BadDrawFinderTests(unittest.TestCase):
    def test_replays_use_the_same_host_import_limit_as_the_experiment_runner(self):
        import experiment_runner
        self.assertEqual(finder.DEFAULT_REPLAY_ENV["APS5_HOST_IMPORT_MIB"], experiment_runner.DEFAULT_ENV["APS5_HOST_IMPORT_MIB"])

    def test_parse_shaders_output_ignores_summary_and_deduplicates(self):
        sample = "\n".join(
            [
                "[time] scheduler tick raised",
                json.dumps({"ordinal": 1, "in_window": False, "code": 0x1000, "bytes": 224, "type": 0, "hash": "aaa"}),
                json.dumps({"ordinal": 2, "in_window": True, "code": 0x1000, "bytes": 224, "type": 0, "hash": "aaa"}),
                json.dumps({"ordinal": 3, "in_window": True, "code": 0x2000, "bytes": 512, "type": 2, "hash": "bbb"}),
                json.dumps({"total": 3}),
            ]
        )
        parsed = finder.parse_shaders_output(sample)
        self.assertEqual(len(parsed), 2)
        self.assertEqual(parsed[0]["id"], "0x1000")
        self.assertTrue(parsed[0]["in_window"])
        self.assertEqual(parsed[0]["stage"], "CS")
        self.assertEqual(parsed[1]["stage"], "VS")

    def test_bisect_finds_single_culprit_shader_in_log_steps(self):
        items = [{"id": f"0x{0x1000 + i:x}", "hex": f"{0x1000 + i:x}", "stage": "PS"} for i in range(32)]
        culprit = "0x1013"

        def fake_eval(subset, trial, label):
            ids = {s["id"] for s in subset}
            val = 10.0 if culprit in ids else 1000.0
            return {"metric": val, "seconds": 1.5, "stop": "exited"}

        found, history, completed = finder.bisect_candidates(
            items,
            fake_eval,
            baseline_value=1000.0,
            drop_fraction=0.5,
            max_trials=30,
        )
        self.assertTrue(completed)
        self.assertEqual([c["id"] for c in found], [culprit])
        self.assertLessEqual(len(history), 12)

    def test_bisect_no_culprit_returns_empty_without_false_positive(self):
        items = [{"id": f"0x{i:x}", "hex": f"{i:x}", "stage": "PS"} for i in range(4)]

        def fake_eval(subset, trial, label):
            return {"metric": 500.0, "seconds": 1.0, "stop": "exited"}

        found, history, completed = finder.bisect_candidates(
            items,
            fake_eval,
            baseline_value=500.0,
            drop_fraction=0.5,
            max_trials=20,
        )
        self.assertTrue(completed)
        self.assertGreater(len(history), 0)
        self.assertEqual(found, [])

    def test_bisect_handles_no_picture_trial_by_splitting(self):
        items = [{"id": f"0x{i:x}", "hex": f"{i:x}", "stage": "VS"} for i in range(8)]
        culprit = "0x5"

        def fake_eval(subset, trial, label):
            ids = {s["id"] for s in subset}
            if len(subset) == 4 and "0x4" in ids:
                return {"metric": None, "seconds": 2.0, "stop": "PM guard"}
            val = 0.0 if culprit in ids else 500.0
            return {"metric": val, "seconds": 1.0, "stop": "exited"}

        found, history, completed = finder.bisect_candidates(
            items,
            fake_eval,
            baseline_value=500.0,
            drop_fraction=0.5,
            max_trials=30,
        )
        self.assertTrue(completed)
        self.assertEqual([c["id"] for c in found], [culprit])
        self.assertTrue(any(h["metric"] is None for h in history))

    def test_main_shader_bisect_end_to_end_mocked(self):
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            cap = root / "menu-240"
            cap.mkdir()
            (cap / "reference-0.bmp").write_bytes(b"ref")
            shaders_file = root / "shaders.txt"
            shaders_file.write_text("0x100\n0x200\n0x300\n0x400\n", encoding="utf-8-sig")
            json_out = root / "report.json"

            def fake_replay(**kwargs):
                frame = Path(kwargs["frames_dir"]) / "replay-0.bmp"
                frame.parent.mkdir(parents=True, exist_ok=True)
                skipped = Path(kwargs["skip_shader_file"]).read_text(encoding="ascii").split() if kwargs["skip_shader_file"] else []
                frame.write_text("clean" if "300" in skipped else "bad", encoding="utf-8")
                return {"frame_path": frame, "exit_code": 0, "seconds": 1.2, "peak_mib": 4000, "stop": "exited"}

            def fake_score(checker, frame_path, ref_path, regions_path, metric_name, checker_extra_args=None):
                state = Path(frame_path).read_text(encoding="utf-8")
                val = 5.0 if state == "clean" else 5000.0
                return val, {metric_name: val}

            with mock.patch.object(finder, "run_replay_trial", side_effect=fake_replay), mock.patch.object(
                finder, "score_frame_with_tool3", side_effect=fake_score
            ):
                stdout = io.StringIO()
                with redirect_stdout(stdout):
                    rc = finder.main(
                        [
                            "--capture",
                            str(cap),
                            "--replay-exe",
                            str(root / "agc_frame_replay.exe"),
                            "--shader-list",
                            str(shaders_file),
                            "--metric",
                            "dark_excess_vs_ref",
                            "--no-lock",
                            "--json-out",
                            str(json_out),
                        ]
                    )
            self.assertEqual(rc, 0)
            out = stdout.getvalue()
            self.assertIn("shader `0x300`", out)
            report = json.loads(json_out.read_text(encoding="utf-8"))
            self.assertEqual(report[0]["culprits"][0]["id"], "0x300")

    def test_bisect_finds_two_culprits_and_respects_max_subset_size(self):
        items = [{"id": f"0x{i:x}", "hex": f"{i:x}", "stage": "PS"} for i in range(8)]
        found, history, completed = finder.bisect_candidates(
            items,
            lambda sub, t, l: {
                "metric": 0.0 if ({"0x1", "0x6"} <= {x["id"] for x in sub}) else 1000.0,
                "seconds": 1.0,
                "stop": "exited",
            },
            baseline_value=1000.0,
            drop_fraction=0.5,
            max_trials=30,
        )
        self.assertTrue(completed)
        self.assertEqual([c["id"] for c in found], ["0x1", "0x6"])

        items600 = [{"id": f"0x{i:x}", "hex": f"{i:x}", "stage": "PS"} for i in range(600)]
        max_seen = [0]

        def eval_capped(sub, t, l):
            if len(sub) > max_seen[0]:
                max_seen[0] = len(sub)
            active = {x["id"] for x in sub[:256]}
            return {"metric": 0.0 if "0x250" in active else 1000.0, "seconds": 1.0, "stop": "exited"}

        found_cap, _, completed_cap = finder.bisect_candidates(
            items600,
            eval_capped,
            baseline_value=1000.0,
            drop_fraction=0.5,
            max_trials=30,
            max_subset_size=256,
        )
        self.assertTrue(completed_cap)
        self.assertLessEqual(max_seen[0], 256)
        self.assertEqual([c["id"] for c in found_cap], ["0x250"])

    def test_bisect_edge_cases_clean_baseline_and_zero_trials(self):
        items = [{"id": f"0x{i:x}", "hex": f"{i:x}", "stage": "PS"} for i in range(4)]
        called = [0]

        def count_eval(sub, t, l):
            called[0] += 1
            return {"metric": 0.0, "seconds": 1.0, "stop": "exited"}

        found_clean, hist_clean, done_clean = finder.bisect_candidates(
            items, count_eval, baseline_value=0.0, target_value=0.0, max_trials=10
        )
        self.assertTrue(done_clean)
        self.assertEqual(found_clean, [])
        self.assertEqual(hist_clean, [])
        self.assertEqual(called[0], 0)

        found_zero, hist_zero, done_zero = finder.bisect_candidates(
            [items[0]], count_eval, baseline_value=500.0, max_trials=0
        )
        self.assertFalse(done_zero)
        self.assertEqual(found_zero, [])
        self.assertEqual(hist_zero, [])
        self.assertEqual(called[0], 0)

    def test_filter_plan_format_call_filtering_and_baseline_ref_preservation(self):
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            plan_contents = []

            def fake_subproc(cmd, **kwargs):
                if cmd[1] == "inspect":
                    payload = {
                        "calls": [
                            {"index": 0, "kind": "frame-start", "memory_group": None},
                            {"index": 1, "kind": "register-shader", "memory_group": None},
                            {"index": 2, "kind": "submit", "memory_group": None},
                            {"index": 3, "kind": "flip", "memory_group": None},
                            {"index": 4, "kind": "submit", "memory_group": None},
                            {"index": 5, "kind": "end", "memory_group": None},
                        ],
                        "chunks": [],
                    }
                    return mock.Mock(returncode=0, stdout=json.dumps(payload), stderr="")
                if cmd[1] == "apply":
                    plan_contents.append(Path(cmd[3]).read_text(encoding="ascii"))
                    return mock.Mock(returncode=0, stdout="", stderr="")
                raise AssertionError(f"unexpected cmd {cmd}")

            with mock.patch.object(finder.subprocess, "run", side_effect=fake_subproc):
                submits = finder.discover_calls(root / "filter.exe", root, None)
                self.assertEqual([c["index"] for c in submits], [2, 4])
                all_calls = finder.discover_calls(root / "filter.exe", root, None, call_kinds=("all",))
                self.assertEqual([c["index"] for c in all_calls], [1, 2, 3, 4])
                finder.materialize_filtered_capture(root / "filter.exe", root, [4, 2], root / "out_cap", None)
            self.assertEqual(plan_contents, ["aps5-frame-filter 1\ncall 2\ncall 4\n"])

            cap = root / "cap-no-ref"
            cap.mkdir()
            shaders_file = root / "shaders.txt"
            shaders_file.write_text("0x100\n0x200\n", encoding="utf-8")
            seen_refs = []

            def fake_replay(**kwargs):
                fdir = Path(kwargs["frames_dir"])
                fdir.mkdir(parents=True, exist_ok=True)
                frame = fdir / "replay-0.bmp"
                ref_frame = fdir / "reference-0.bmp"
                skipped = Path(kwargs["skip_shader_file"]).read_text(encoding="ascii").split() if kwargs["skip_shader_file"] else []
                frame.write_text("clean" if "200" in skipped else "bad", encoding="utf-8")
                if not kwargs["skip_shader_file"]:
                    ref_frame.write_bytes(b"baseline-ref-bmp")
                return {
                    "frame_path": frame,
                    "ref_frame_path": ref_frame if ref_frame.is_file() else None,
                    "exit_code": 0,
                    "seconds": 0.5,
                    "peak_mib": 3000,
                    "stop": "exited",
                }

            def fake_score(checker, frame_path, ref_path, regions_path, metric_name, checker_extra_args=None):
                self.assertIsNotNone(ref_path)
                self.assertTrue(Path(ref_path).is_file())
                seen_refs.append(Path(ref_path).read_bytes())
                state = Path(frame_path).read_text(encoding="utf-8")
                val = 0.0 if state == "clean" else 800.0
                return val, {metric_name: val}

            with mock.patch.object(finder, "run_replay_trial", side_effect=fake_replay), mock.patch.object(
                finder, "score_frame_with_tool3", side_effect=fake_score
            ):
                stdout = io.StringIO()
                with redirect_stdout(stdout):
                    rc = finder.main(
                        [
                            "--capture",
                            str(cap),
                            "--replay-exe",
                            str(root / "agc_frame_replay.exe"),
                            "--shader-list",
                            str(shaders_file),
                            "--no-lock",
                        ]
                    )
            self.assertEqual(rc, 0)
            self.assertIn("shader `0x200`", stdout.getvalue())
            self.assertGreaterEqual(len(seen_refs), 2)
            self.assertTrue(all(b == b"baseline-ref-bmp" for b in seen_refs))


if __name__ == "__main__":
    unittest.main()
