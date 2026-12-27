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


if __name__ == "__main__":
    unittest.main()
