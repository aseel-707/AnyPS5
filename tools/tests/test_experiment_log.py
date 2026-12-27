import io
import json
import sys
import tempfile
import unittest
from contextlib import redirect_stderr, redirect_stdout
from pathlib import Path

TOOLS_DIR = Path(__file__).resolve().parents[1]
if str(TOOLS_DIR) not in sys.path:
    sys.path.insert(0, str(TOOLS_DIR))

import experiment_log as log_tool


class ExperimentLogTests(unittest.TestCase):
    def test_append_and_summary_markdown(self):
        with tempfile.TemporaryDirectory() as tmp:
            log_path = Path(tmp) / "nested" / "runs.jsonl"
            stdout = io.StringIO()
            with redirect_stdout(stdout):
                rc = log_tool.main(
                    [
                        "append",
                        "--log",
                        str(log_path),
                        "--run",
                        "main-warm-1",
                        "--arm",
                        "A",
                        "--commit",
                        "059cbc411c5",
                        "--prs",
                        "344, #345",
                        "--cache-hits",
                        "2050",
                        "--cache-misses",
                        "12",
                        "--cap-mib",
                        "24576",
                        "--import-limit-mib",
                        "5120",
                        "--ms-180-200",
                        "1596.2",
                        "--ms-200-240",
                        "1494.2",
                        "--ms-240-300",
                        "1526.0",
                        "--peak-100",
                        "15137",
                        "--peak-150",
                        "15417",
                        "--peak-200",
                        "19795",
                        "--peak-300",
                        "20141",
                        "--peak-menu",
                        "20141",
                        "--peak-overall",
                        "20141",
                        "--shots",
                        "5",
                        "--stop",
                        "target flip 305",
                        "--metric",
                        "hand_black=0",
                    ]
                )
            self.assertEqual(rc, 0)
            lines = log_path.read_text(encoding="utf-8").splitlines()
            self.assertEqual(len(lines), 1)
            entry = json.loads(lines[0])
            self.assertEqual(entry["cache_state"], "warm")
            self.assertEqual(entry["prs"], ["#344", "#345"])
            self.assertEqual(entry["headroom_mib"], 4435)
            self.assertEqual(entry["metrics"]["hand_black"], 0)

            summary_out = io.StringIO()
            with redirect_stdout(summary_out):
                rc2 = log_tool.main(["summary", "--log", str(log_path)])
            self.assertEqual(rc2, 0)
            md = summary_out.getvalue()
            self.assertIn("main-warm-1 (A)", md)
            self.assertIn("`059cbc411c5`", md)
            self.assertIn("#344, #345", md)
            self.assertIn("warm (2050/12)", md)
            self.assertIn("24576/5120", md)
            self.assertIn("15137/15417/19795/20141/20141", md)
            self.assertIn("4435 MiB", md)

    def test_import_run_directory(self):
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            run_dir = root / "sample-run"
            (run_dir / "shots").mkdir(parents=True)
            (run_dir / "shots" / "shot1.png").write_bytes(b"x")
            (run_dir / "shots" / "shot2.png").write_bytes(b"y")
            (run_dir / "settings.txt").write_text(
                "APS5_HOST_IMPORT_MIB=6144\nAPS5_DEVICE_LOCAL_BUDGET_MIB=4608\nlimit_mib=24576\n",
                encoding="utf-8",
            )
            (run_dir / "videoout.jsonl").write_text(
                "\n".join(
                    [
                        json.dumps({"ev": "flip_complete", "n": 180, "process_us": 100_000_000}),
                        json.dumps({"ev": "flip_complete", "n": 200, "process_us": 130_000_000}),
                        json.dumps({"ev": "flip_complete", "n": 240, "process_us": 186_000_000}),
                        json.dumps({"ev": "flip_complete", "n": 300, "process_us": 264_000_000}),
                    ]
                )
                + "\n",
                encoding="utf-8",
            )
            (run_dir / "memory.csv").write_text(
                "Seconds,Flip,PrivateMiB,CommitHead\n"
                "50.0,100,14000,20000\n"
                "90.0,150,15200,19000\n"
                "130.0,200,19000,15500\n"
                "210.0,300,19800,14800\n",
                encoding="utf-8",
            )
            (run_dir / "err.log").write_text(
                "[shader-disk-cache] (10 s): 0 hits, 100 misses (totals: 0 hits, 100 misses, 100 writes)\n"
                "[shader-disk-cache] (10 s): 10 hits, 20 misses (totals: 10 hits, 120 misses, 120 writes)\n",
                encoding="utf-8",
            )
            (run_dir / "result.txt").write_bytes(
                "last flip 300, stopped by target flip 300, exit -1, 212 s\n".encode("utf-16")
            )
            log_path = root / "exp.jsonl"
            stdout = io.StringIO()
            with redirect_stdout(stdout):
                rc = log_tool.main(
                    [
                        "import-run",
                        "--log",
                        str(log_path),
                        "--run-dir",
                        str(run_dir),
                        "--commit",
                        "abc12345678",
                        "--prs",
                        "none",
                    ]
                )
            self.assertEqual(rc, 0)
            entry = json.loads(stdout.getvalue())
            self.assertEqual(entry["cache_state"], "cold")
            self.assertEqual(entry["cache_hits"], 10)
            self.assertEqual(entry["cache_misses"], 120)
            self.assertEqual(entry["ms_per_flip"], {"180_200": 1500.0, "200_240": 1400.0, "240_300": 1300.0})
            self.assertEqual(entry["peak_mib"]["100"], 14000)
            self.assertEqual(entry["peak_mib"]["300"], 19800)
            self.assertEqual(entry["headroom_mib"], 4776)
            self.assertEqual(entry["min_commit_head_mib"], 14800)
            self.assertEqual(entry["shots"], 2)
            self.assertEqual(entry["stop"], "target flip 300")
            self.assertNotIn(str(root), log_path.read_text(encoding="utf-8"))

    def test_rejects_invalid_inputs_and_corrupt_log(self):
        with tempfile.TemporaryDirectory() as tmp:
            log_path = Path(tmp) / "bad.jsonl"
            stderr = io.StringIO()
            with redirect_stderr(stderr):
                rc = log_tool.main(
                    [
                        "append",
                        "--log",
                        str(log_path),
                        "--run",
                        "bad",
                        "--commit",
                        "deadbeef",
                        "--cap-mib",
                        "-5",
                    ]
                )
            self.assertEqual(rc, 2)
            log_path.write_text("{not-json\n", encoding="utf-8")
            stderr = io.StringIO()
            with redirect_stderr(stderr):
                rc = log_tool.main(["summary", "--log", str(log_path)])
            self.assertEqual(rc, 2)

    def test_filters_and_last_limit(self):
        with tempfile.TemporaryDirectory() as tmp:
            log_path = Path(tmp) / "runs.jsonl"
            for idx, sha in enumerate(("aaa111", "bbb222", "aaa111"), 1):
                log_tool.append_record(
                    log_path,
                    log_tool.build_record(run=f"run-{idx}", commit=sha, cache_hits=5, cache_misses=0),
                )
            stdout = io.StringIO()
            with redirect_stdout(stdout):
                rc = log_tool.main(["summary", "--log", str(log_path), "--commit", "aaa", "--last", "1", "--json"])
            self.assertEqual(rc, 0)
            parsed = json.loads(stdout.getvalue())
            self.assertEqual(len(parsed), 1)
            self.assertEqual(parsed[0]["run"], "run-3")

    def test_rejects_non_finite_metric_and_accepts_unknown_cache_state(self):
        with tempfile.TemporaryDirectory() as tmp:
            log_path = Path(tmp) / "runs.jsonl"
            for bad in ("x=nan", "x=inf", "x=-inf"):
                stderr = io.StringIO()
                with redirect_stderr(stderr):
                    rc = log_tool.main(
                        ["append", "--log", str(log_path), "--run", "r", "--commit", "abc", "--metric", bad]
                    )
                self.assertEqual(rc, 2)
            stdout = io.StringIO()
            with redirect_stdout(stdout):
                rc = log_tool.main(
                    [
                        "append",
                        "--log",
                        str(log_path),
                        "--run",
                        "r-unknown",
                        "--commit",
                        "abc123",
                        "--cache-state",
                        "unknown",
                        "--cap-mib",
                        "24576",
                        "--peak-200",
                        "19000",
                        "--peak-menu",
                        "20000",
                        "--stop",
                        r"error in C:\Users\secret\run\err.log" + "\nline2",
                    ]
                )
            self.assertEqual(rc, 0)
            rec = json.loads(stdout.getvalue())
            self.assertEqual(rec["cache_state"], "unknown")
            self.assertEqual(rec["peak_mib"]["overall"], 20000)
            self.assertEqual(rec["headroom_mib"], 4576)

            bom_log = Path(tmp) / "bom.jsonl"
            bom_log.write_bytes(b"\xef\xbb\xbf" + log_path.read_bytes())
            summary_out = io.StringIO()
            with redirect_stdout(summary_out):
                rc_sum = log_tool.main(["summary", "--log", str(bom_log)])
            self.assertEqual(rc_sum, 0)
            md = summary_out.getvalue()
            self.assertNotIn("C:\\Users\\secret", md)
            self.assertIn("<local-path>", md)
            self.assertEqual(len(md.strip().splitlines()), 3)

    def test_import_run_ignores_non_image_shots_and_negative_flip_span(self):
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            run_dir = root / "edge-run"
            (run_dir / "shots").mkdir(parents=True)
            (run_dir / "shots" / "shot1.png").write_bytes(b"x")
            (run_dir / "shots" / "shots.json").write_text("{}", encoding="utf-8")
            (run_dir / "videoout.jsonl").write_text(
                "\n".join(
                    [
                        json.dumps({"ev": "flip_complete", "n": True, "process_us": 1}),
                        json.dumps({"ev": "flip_complete", "n": 180, "process_us": 200_000_000}),
                        json.dumps({"ev": "flip_complete", "n": 200, "process_us": 100_000_000}),
                    ]
                )
                + "\n",
                encoding="utf-8",
            )
            (run_dir / "result.txt").write_text("== edge guard=24576 MiB\n", encoding="utf-8")
            rec = log_tool.parse_run_directory(run_dir, commit="deadbeef")
            self.assertEqual(rec["shots"], 1)
            self.assertIsNone(rec["ms_per_flip"]["180_200"])
            self.assertEqual(rec["cap_mib"], 24576)


if __name__ == "__main__":
    unittest.main()
