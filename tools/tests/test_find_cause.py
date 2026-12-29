import gzip
import io
import json
import sys
import tempfile
import unittest
from contextlib import redirect_stderr, redirect_stdout
from pathlib import Path
from unittest import mock

TOOLS_DIR = Path(__file__).resolve().parents[1]
REPO_ROOT = TOOLS_DIR.parent
if str(TOOLS_DIR) not in sys.path:
    sys.path.insert(0, str(TOOLS_DIR))

import find_cause


def write_trace_gz(path, events):
    payload = json.dumps({"traceEvents": events}).encode("utf-8")
    with gzip.open(path, "wb") as handle:
        handle.write(payload)


def make_experiment_payload(a_values, b_values, *, fairness_status="VALID", invalid_reasons=(), warnings=(), stop_a="target flip 305", stop_b="target flip 305", omit_windows=()):
    def build_map(val):
        mapping = {"180_200": val, "200_240": val, "240_300": val, "305_420": val}
        for key in omit_windows:
            mapping.pop(key, None)
        return mapping

    runs = []
    for idx, val in enumerate(a_values, 1):
        runs.append(
            {
                "run": f"exp-a-{idx}",
                "arm": "A",
                "ms_per_flip": build_map(val),
                "stop": stop_a,
            }
        )
    for idx, val in enumerate(b_values, 1):
        runs.append(
            {
                "run": f"exp-b-{idx}",
                "arm": "B",
                "ms_per_flip": build_map(val),
                "stop": stop_b,
            }
        )
    return {
        "runs": runs,
        "fairness": {
            "status": fairness_status,
            "invalid_reasons": list(invalid_reasons),
            "warnings": list(warnings),
        },
    }


class FindCauseTests(unittest.TestCase):
    def test_repeated_per_frame_wait_ranks_above_single_spike(self):
        with tempfile.TemporaryDirectory() as tmp:
            trace_path = Path(tmp) / "aps5-trace-repeat.json.gz"
            events = [
                {"name": "thread_name", "ph": "M", "tid": 1, "ts": 0, "args": {"name": "queue worker 0x0"}},
            ]
            for frame in range(5):
                start = frame * 500000.0
                events.append({"name": "present", "ph": "i", "tid": 1, "ts": start, "args": {"present": frame + 1}})
                events.append({"name": "Vulkan.CheckColdIndirectArguments", "ph": "X", "tid": 1, "ts": start + 10000.0, "dur": 85000.0})
                events.append({"name": "Recorder.SyncThrough.wait.indirect-args", "ph": "X", "tid": 1, "ts": start + 12000.0, "dur": 80000.0})
                if frame == 0:
                    events.append({"name": "Graphics.Wait", "ph": "X", "tid": 1, "ts": start + 100000.0, "dur": 300000.0})
            events.append({"name": "present window end", "ph": "i", "tid": 1, "ts": 2500000.0})
            write_trace_gz(trace_path, events)

            ranking = find_cause.rank_trace_waits(trace_path, top=3)
            self.assertEqual(ranking["frame_count"], 5)
            self.assertAlmostEqual(ranking["frame_ms"], 500.0, places=1)
            self.assertAlmostEqual(ranking["unexplained_ms"], 355.0, places=1)
            self.assertEqual(len(ranking["suspects"]), 2)
            first, second = ranking["suspects"]
            self.assertEqual(first["timer"], "Recorder.SyncThrough.wait")
            self.assertEqual(first["reason"], "indirect-args")
            self.assertEqual(first["contexts"], ["Vulkan.CheckColdIndirectArguments"])
            self.assertAlmostEqual(first["ms_per_frame"], 80.0, places=1)
            self.assertEqual(first["frames_hit"], 5)
            self.assertEqual(second["timer"], "Graphics.Wait")
            self.assertAlmostEqual(second["ms_per_frame"], 60.0, places=1)
            self.assertAlmostEqual(second["max_single_ms"], 300.0, places=1)

    def test_nested_waits_counted_once_and_threads_kept_separate(self):
        with tempfile.TemporaryDirectory() as tmp:
            trace_path = Path(tmp) / "aps5-trace-nested.json.gz"
            events = [
                {"name": "thread_name", "ph": "M", "tid": 1, "ts": 0, "args": {"name": "queue worker 0x0"}},
                {"name": "thread_name", "ph": "M", "tid": 2, "ts": 0, "args": {"name": "draw committer"}},
                {"name": "present", "ph": "i", "tid": 1, "ts": 0.0, "args": {"present": 1}},
                {"name": "Recorder.WaitSerial", "ph": "X", "tid": 1, "ts": 10000.0, "dur": 100000.0},
                {"name": "Vulkan.CheckColdIndirectArguments", "ph": "X", "tid": 1, "ts": 15000.0, "dur": 90000.0},
                {"name": "Recorder.SyncThrough.wait.indirect-args", "ph": "X", "tid": 1, "ts": 20000.0, "dur": 80000.0},
                {"name": "GpuMutex.wait.hook", "ph": "X", "tid": 2, "ts": 20000.0, "dur": 50000.0},
                {"name": "present window end", "ph": "i", "tid": 1, "ts": 200000.0},
            ]
            write_trace_gz(trace_path, events)

            ranking = find_cause.rank_trace_waits(trace_path, top=5)
            by_key = {(s["thread"], s["timer"], s["reason"]): s for s in ranking["suspects"]}
            inner = by_key[("queue worker 0x0", "Recorder.SyncThrough.wait", "indirect-args")]
            outer = by_key[("queue worker 0x0", "Recorder.WaitSerial", None)]
            other = by_key[("draw committer", "GpuMutex.wait", "hook")]
            self.assertAlmostEqual(inner["ms_per_frame"], 80.0, places=1)
            self.assertIn("Vulkan.CheckColdIndirectArguments", inner["contexts"])
            self.assertIn("Recorder.WaitSerial", inner["contexts"])
            self.assertAlmostEqual(outer["ms_per_frame"], 20.0, places=1)
            self.assertAlmostEqual(other["ms_per_frame"], 50.0, places=1)
            threads = {t["thread"]: t["wait_ms_per_frame"] for t in ranking["threads"]}
            self.assertAlmostEqual(threads["queue worker 0x0"], 100.0, places=1)
            self.assertAlmostEqual(threads["draw committer"], 50.0, places=1)

    def test_lost_events_and_empty_frame_window_stop_with_clear_message(self):
        with tempfile.TemporaryDirectory() as tmp:
            lost_path = Path(tmp) / "aps5-trace-lost.json.gz"
            write_trace_gz(
                lost_path,
                [
                    {"name": "thread_name", "ph": "M", "tid": 1, "ts": 0, "args": {"name": "queue worker 0x0"}},
                    {"name": "trace buffer full", "ph": "i", "tid": 1, "ts": 1000.0, "args": {"events_lost": 5}},
                    {"name": "present", "ph": "i", "tid": 1, "ts": 0.0, "args": {"present": 1}},
                    {"name": "present window end", "ph": "i", "tid": 1, "ts": 16667.0},
                ],
            )
            stderr = io.StringIO()
            with redirect_stderr(stderr):
                rc = find_cause.main([str(lost_path)])
            self.assertEqual(rc, 2)
            self.assertIn("lost 5 event", stderr.getvalue())

            empty_path = Path(tmp) / "aps5-trace-empty.json.gz"
            write_trace_gz(
                empty_path,
                [
                    {"name": "thread_name", "ph": "M", "tid": 1, "ts": 0, "args": {"name": "queue worker 0x0"}},
                    {"name": "present", "ph": "i", "tid": 1, "ts": 0.0, "args": {"present": 1}},
                ],
            )
            stderr = io.StringIO()
            with redirect_stderr(stderr):
                rc = find_cause.main([str(empty_path)])
            self.assertEqual(rc, 2)
            self.assertIn("no complete frames", stderr.getvalue())

    def test_known_answer_confirmed_verdict(self):
        switches = find_cause.load_cause_switches()
        cold_switch = switches[0]
        payload = make_experiment_payload(
            [522.0, 543.0],
            [460.0, 429.0],
            fairness_status="WARN",
            warnings=["pipeline journal counts differ"],
        )
        verdict = find_cause.evaluate_verdict(payload, repeats=2, metric="240_300", returncode=0, switch=cold_switch)
        self.assertEqual(verdict["verdict"], "CONFIRMED")
        self.assertAlmostEqual(verdict["saved_ms"], 88.0, places=1)
        self.assertEqual(verdict["a_range"], [522.0, 543.0])
        self.assertEqual(verdict["b_range"], [429.0, 460.0])
        self.assertEqual(verdict["fairness_warnings"], ["pipeline journal counts differ"])

        report = {
            "dry_run": False,
            "planned_game_starts": 6,
            "ranking": {
                "trace": "trace.json.gz",
                "frame_count": 5,
                "frame_ms": 530.0,
                "unexplained_ms": 100.0,
                "threads": [{"thread": "queue worker 0x0", "wait_ms_per_frame": 80.0}],
            },
            "results": [
                {
                    "thread": "queue worker 0x0",
                    "timer": "Recorder.SyncThrough.wait",
                    "reason_key": "indirect-args",
                    "contexts": ["Vulkan.CheckColdIndirectArguments"],
                    "ms_per_frame": 80.0,
                    "source_file": "core/libs/prx/libSceAgcDriver/Graphics/src/Recorder.cpp",
                    "switch": cold_switch,
                    "command": ["python", "experiment_runner.py"],
                    "planned_game_starts": 6,
                    "verdict": verdict["verdict"],
                    "verdict_reason": verdict["reason"],
                    "fairness_status": verdict["fairness_status"],
                    "fairness_warnings": verdict["fairness_warnings"],
                    "diagnostic_only": verdict["diagnostic_only"],
                    "a_range": verdict["a_range"],
                    "b_range": verdict["b_range"],
                    "saved_ms": verdict["saved_ms"],
                }
            ],
        }
        md = find_cause.format_markdown_report(report)
        first_line = md.splitlines()[0]
        self.assertTrue(first_line.startswith("Confirmed cause:"))
        self.assertIn("88.0 ms/frame saved", first_line)
        self.assertIn("pipeline journal counts differ", md)

    def test_overlapping_arms_and_not_the_cause(self):
        sw = find_cause.load_cause_switches()[0]
        overlap = find_cause.evaluate_verdict(
            make_experiment_payload([450.0, 580.0], [420.0, 510.0]),
            repeats=2,
            switch=sw,
        )
        self.assertNotEqual(overlap["verdict"], "CONFIRMED")
        self.assertEqual(overlap["verdict"], "UNCERTAIN")

        flat = find_cause.evaluate_verdict(
            make_experiment_payload([500.0, 504.0], [499.0, 503.0]),
            repeats=2,
            switch=sw,
        )
        self.assertEqual(flat["verdict"], "NOT THE CAUSE")

        slower = find_cause.evaluate_verdict(
            make_experiment_payload([500.0, 505.0], [530.0, 535.0]),
            repeats=2,
            switch=sw,
        )
        self.assertEqual(slower["verdict"], "NOT THE CAUSE")

    def test_invalid_fairness_crashed_run_missing_run_and_unreadable_result_give_uncertain(self):
        sw = find_cause.load_cause_switches()[0]

        invalid = find_cause.evaluate_verdict(
            make_experiment_payload([522.0, 543.0], [460.0, 429.0], fairness_status="INVALID", invalid_reasons=["cold arm"]),
            repeats=2,
            switch=sw,
        )
        self.assertEqual(invalid["verdict"], "UNCERTAIN")
        self.assertIn("cold arm", invalid["reason"])

        crashed = find_cause.evaluate_verdict(
            make_experiment_payload([522.0, 543.0], [460.0, 429.0], stop_b="exited"),
            repeats=2,
            switch=sw,
        )
        self.assertEqual(crashed["verdict"], "UNCERTAIN")
        self.assertIn("crashed or failed", crashed["reason"])

        missing = find_cause.evaluate_verdict(
            make_experiment_payload([522.0, 543.0], [460.0]),
            repeats=2,
            switch=sw,
        )
        self.assertEqual(missing["verdict"], "UNCERTAIN")
        self.assertIn("missing run", missing["reason"])

        unreadable = find_cause.evaluate_verdict(None, repeats=2, returncode=0, switch=sw)
        self.assertEqual(unreadable["verdict"], "UNCERTAIN")
        self.assertIn("unreadable", unreadable["reason"])

        nonzero = find_cause.evaluate_verdict(
            make_experiment_payload([522.0, 543.0], [460.0, 429.0]),
            repeats=2,
            returncode=1,
            switch=sw,
        )
        self.assertEqual(nonzero["verdict"], "UNCERTAIN")

    def test_suspect_without_switch_and_diagnostic_only_switch(self):
        switches = find_cause.load_cause_switches()
        unmatched = {
            "thread": "present",
            "timer": "Vulkan.BindlessPresentWait",
            "reason": None,
            "contexts": [],
            "ms_per_frame": 25.0,
            "source_file": find_cause.TIMER_SOURCE_FILES["Vulkan.BindlessPresentWait"],
        }
        self.assertIsNone(find_cause.match_switch(unmatched, switches))
        verdict = find_cause.evaluate_verdict(None, switch=None)
        self.assertEqual(verdict["verdict"], "SUSPECT ONLY")

        diag_switch = next(item for item in switches if item["environment"] == "APS5_WRITE_EVIDENCE_AFTER")
        self.assertFalse(diag_switch["safe_for_play"])
        diag_verdict = find_cause.evaluate_verdict(
            make_experiment_payload([522.0, 543.0], [460.0, 429.0]),
            repeats=2,
            switch=diag_switch,
        )
        self.assertTrue(diag_verdict["diagnostic_only"])

        report = {
            "dry_run": False,
            "planned_game_starts": 6,
            "ranking": {
                "trace": "trace.json.gz",
                "frame_count": 2,
                "frame_ms": 500.0,
                "unexplained_ms": 100.0,
                "threads": [],
            },
            "results": [
                {
                    "thread": "present",
                    "timer": "Vulkan.BindlessPresentWait",
                    "reason_key": None,
                    "contexts": [],
                    "ms_per_frame": 25.0,
                    "source_file": unmatched["source_file"],
                    "switch": None,
                    "command": None,
                    "planned_game_starts": 0,
                    "verdict": "SUSPECT ONLY",
                    "verdict_reason": "no matching switch",
                    "fairness_status": None,
                    "fairness_warnings": [],
                    "diagnostic_only": False,
                },
                {
                    "thread": "queue worker 0x0",
                    "timer": "Recorder.SyncThrough.wait",
                    "reason_key": "capture",
                    "contexts": [],
                    "ms_per_frame": 40.0,
                    "source_file": diag_switch["source_file"],
                    "switch": diag_switch,
                    "command": ["python", "experiment_runner.py"],
                    "planned_game_starts": 6,
                    "verdict": diag_verdict["verdict"],
                    "verdict_reason": diag_verdict["reason"],
                    "fairness_status": "VALID",
                    "fairness_warnings": [],
                    "diagnostic_only": True,
                    "a_range": diag_verdict["a_range"],
                    "b_range": diag_verdict["b_range"],
                    "saved_ms": diag_verdict["saved_ms"],
                },
            ],
        }
        md = find_cause.format_markdown_report(report)
        self.assertIn("SUSPECT ONLY", md)
        self.assertIn("VulkanDevice.cpp", md)
        self.assertIn("diagnosis only, not a fix", md)

    def test_dry_run_starts_no_process_and_command_flags(self):
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            trace_path = root / "aps5-trace-dry.json.gz"
            json_out = root / "report.json"
            write_trace_gz(
                trace_path,
                [
                    {"name": "thread_name", "ph": "M", "tid": 1, "ts": 0, "args": {"name": "queue worker 0x0"}},
                    {"name": "present", "ph": "i", "tid": 1, "ts": 0.0, "args": {"present": 1}},
                    {"name": "Vulkan.CheckColdIndirectArguments", "ph": "X", "tid": 1, "ts": 5000.0, "dur": 85000.0},
                    {"name": "Recorder.SyncThrough.wait.indirect-args", "ph": "X", "tid": 1, "ts": 6000.0, "dur": 80000.0},
                    {"name": "Recorder.SyncThrough.wait.capture", "ph": "X", "tid": 1, "ts": 100000.0, "dur": 30000.0},
                    {"name": "present window end", "ph": "i", "tid": 1, "ts": 200000.0},
                ],
            )
            stdout = io.StringIO()
            with mock.patch.object(find_cause.subprocess, "run") as mock_subproc, redirect_stdout(stdout):
                rc = find_cause.main(
                    [
                        str(trace_path),
                        "--guard-mib",
                        "20480",
                        "--lock-file",
                        str(root / "lock.txt"),
                        "--cache-dir-a",
                        str(root / "cache-a"),
                        "--out-root",
                        str(root / "out"),
                        "--json-out",
                        str(json_out),
                    ]
                )
            self.assertEqual(rc, 0)
            mock_subproc.assert_not_called()
            text = stdout.getvalue()
            self.assertIn("dry run", text)
            self.assertIn("Planned game starts: 12 (0 executed)", text)

            payload = json.loads(json_out.read_text(encoding="utf-8"))
            self.assertTrue(payload["dry_run"])
            cmd_cold = payload["results"][0]["command"]
            self.assertIn("--separate-warmup", cmd_cold)
            self.assertIn("--tested-setting", cmd_cold)
            self.assertIn("APS5_COLD_INDIRECT_CHECK_WORDS", cmd_cold)
            self.assertIn("20480", cmd_cold)
            self.assertIn(str(root / "lock.txt"), cmd_cold)
            self.assertIn(str(root / "cache-a"), cmd_cold)
            self.assertIn(str(root / "out"), cmd_cold)

            cmd_capture = payload["results"][1]["command"]
            self.assertNotIn("--separate-warmup", cmd_capture)
            self.assertIn("APS5_WRITE_EVIDENCE_AFTER", cmd_capture)

            stderr = io.StringIO()
            with redirect_stderr(stderr):
                rc_trace = find_cause.main([str(trace_path), "--env-common", "APS5_TRACE_FRAMES=5"])
            self.assertEqual(rc_trace, 2)
            self.assertIn("forbidden on timed runs", stderr.getvalue())

    def test_run_mode_with_fake_runner_script(self):
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            trace_path = root / "aps5-trace-run.json.gz"
            write_trace_gz(
                trace_path,
                [
                    {"name": "thread_name", "ph": "M", "tid": 1, "ts": 0, "args": {"name": "queue worker 0x0"}},
                    {"name": "present", "ph": "i", "tid": 1, "ts": 0.0, "args": {"present": 1}},
                    {"name": "Vulkan.CheckColdIndirectArguments", "ph": "X", "tid": 1, "ts": 5000.0, "dur": 85000.0},
                    {"name": "Recorder.SyncThrough.wait.indirect-args", "ph": "X", "tid": 1, "ts": 6000.0, "dur": 80000.0},
                    {"name": "present window end", "ph": "i", "tid": 1, "ts": 200000.0},
                ],
            )
            fake_runner = root / "fake_runner.py"
            fake_payload = make_experiment_payload(
                [522.0, 543.0],
                [460.0, 429.0],
                fairness_status="WARN",
                warnings=["different pipeline counts across arms"],
            )
            fake_runner.write_text(
                "import json, sys\n"
                "from pathlib import Path\n"
                "idx = sys.argv.index('--json-out')\n"
                "out = Path(sys.argv[idx + 1])\n"
                "out.parent.mkdir(parents=True, exist_ok=True)\n"
                f"out.write_text({json.dumps(json.dumps(fake_payload))}, encoding='utf-8')\n",
                encoding="utf-8",
            )
            json_out = root / "summary.json"
            stdout = io.StringIO()
            with redirect_stdout(stdout):
                rc = find_cause.main(
                    [
                        str(trace_path),
                        "--run",
                        "--runner",
                        str(fake_runner),
                        "--game-dir",
                        str(root / "game"),
                        "--libs-backup",
                        str(root / "backup"),
                        "--base-libs",
                        str(root / "base"),
                        "--driver-a",
                        str(root / "driver.prx"),
                        "--cache-dir-a",
                        str(root / "cache-a"),
                        "--out-root",
                        str(root / "out"),
                        "--log",
                        str(root / "exp.jsonl"),
                        "--json-out",
                        str(json_out),
                    ]
                )
            self.assertEqual(rc, 0)
            text = stdout.getvalue()
            self.assertTrue(text.splitlines()[0].startswith("Confirmed cause:"))
            self.assertIn("different pipeline counts across arms", text)
            saved = json.loads(json_out.read_text(encoding="utf-8"))
            self.assertFalse(saved["dry_run"])
            self.assertEqual(saved["results"][0]["verdict"], "CONFIRMED")

    def test_cause_switches_exist_in_environment_md_and_source_files_exist(self):
        env_md = (REPO_ROOT / "docs" / "dev" / "ENVIRONMENT.md").read_text(encoding="utf-8")
        switches = find_cause.load_cause_switches()
        self.assertGreaterEqual(len(switches), 1)
        for entry in switches:
            self.assertIn(f"| `{entry['environment']}` |", env_md)
            self.assertTrue((REPO_ROOT / entry["source_file"]).is_file(), f"missing source file: {entry['source_file']}")
        for source_file in find_cause.TIMER_SOURCE_FILES.values():
            self.assertTrue((REPO_ROOT / source_file).is_file(), f"missing timer source file: {source_file}")

    def test_switched_suspect_below_top3_is_included_with_true_rank_and_min_wait_and_omitted_count(self):
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            trace_path = root / "aps5-trace-rank4.json.gz"
            json_out = root / "rank4.json"
            write_trace_gz(
                trace_path,
                [
                    {"name": "thread_name", "ph": "M", "tid": 1, "ts": 0, "args": {"name": "t-label"}},
                    {"name": "thread_name", "ph": "M", "tid": 2, "ts": 0, "args": {"name": "t-mutex"}},
                    {"name": "thread_name", "ph": "M", "tid": 3, "ts": 0, "args": {"name": "t-bindless"}},
                    {"name": "thread_name", "ph": "M", "tid": 4, "ts": 0, "args": {"name": "t-indirect"}},
                    {"name": "thread_name", "ph": "M", "tid": 5, "ts": 0, "args": {"name": "t-tiny"}},
                    {"name": "present", "ph": "i", "tid": 1, "ts": 0.0, "args": {"present": 1}},
                    {"name": "Driver.MemoryWait.blocked.label", "ph": "X", "tid": 1, "ts": 1000.0, "dur": 400000.0},
                    {"name": "GpuMutex.wait.hook", "ph": "X", "tid": 2, "ts": 1000.0, "dur": 200000.0},
                    {"name": "Vulkan.BindlessPresentWait", "ph": "X", "tid": 3, "ts": 1000.0, "dur": 150000.0},
                    {"name": "Vulkan.CheckColdIndirectArguments", "ph": "X", "tid": 4, "ts": 1000.0, "dur": 95000.0},
                    {"name": "Recorder.SyncThrough.wait.indirect-args", "ph": "X", "tid": 4, "ts": 2000.0, "dur": 90000.0},
                    {"name": "Recorder.SyncThrough.wait.capture", "ph": "X", "tid": 5, "ts": 1000.0, "dur": 3000.0},
                    {"name": "present window end", "ph": "i", "tid": 1, "ts": 600000.0},
                ],
            )
            stdout = io.StringIO()
            with mock.patch.object(find_cause.subprocess, "run") as mock_subproc, redirect_stdout(stdout):
                rc = find_cause.main([str(trace_path), "--json-out", str(json_out)])
            self.assertEqual(rc, 0)
            mock_subproc.assert_not_called()
            saved = json.loads(json_out.read_text(encoding="utf-8"))
            self.assertEqual([row["rank"] for row in saved["results"]], [1, 2, 3, 4])
            self.assertEqual([row["verdict"] for row in saved["results"][:3]], ["SUSPECT ONLY", "SUSPECT ONLY", "SUSPECT ONLY"])
            self.assertEqual(saved["results"][3]["switch"]["environment"], "APS5_COLD_INDIRECT_CHECK_WORDS")
            self.assertAlmostEqual(saved["results"][3]["ms_per_frame"], 90.0, places=1)
            self.assertEqual(saved["planned_game_starts"], 6)
            self.assertEqual(saved["omitted_switched_count"], 0)
            self.assertIn("| 4 | t-indirect | Recorder.SyncThrough.wait | indirect-args |", stdout.getvalue())
            self.assertIn("Planned game starts: 6 (0 executed)", stdout.getvalue())

            omitted_trace = root / "aps5-trace-omitted.json.gz"
            omitted_json = root / "omitted.json"
            write_trace_gz(
                omitted_trace,
                [
                    {"name": "thread_name", "ph": "M", "tid": 1, "ts": 0, "args": {"name": "t-label"}},
                    {"name": "thread_name", "ph": "M", "tid": 2, "ts": 0, "args": {"name": "t-mutex"}},
                    {"name": "thread_name", "ph": "M", "tid": 3, "ts": 0, "args": {"name": "t-bindless"}},
                    {"name": "thread_name", "ph": "M", "tid": 4, "ts": 0, "args": {"name": "t-indirect"}},
                    {"name": "thread_name", "ph": "M", "tid": 5, "ts": 0, "args": {"name": "t-capture"}},
                    {"name": "present", "ph": "i", "tid": 1, "ts": 0.0, "args": {"present": 1}},
                    {"name": "Driver.MemoryWait.blocked.label", "ph": "X", "tid": 1, "ts": 1000.0, "dur": 400000.0},
                    {"name": "GpuMutex.wait.hook", "ph": "X", "tid": 2, "ts": 1000.0, "dur": 200000.0},
                    {"name": "Vulkan.BindlessPresentWait", "ph": "X", "tid": 3, "ts": 1000.0, "dur": 150000.0},
                    {"name": "Vulkan.CheckColdIndirectArguments", "ph": "X", "tid": 4, "ts": 1000.0, "dur": 95000.0},
                    {"name": "Recorder.SyncThrough.wait.indirect-args", "ph": "X", "tid": 4, "ts": 2000.0, "dur": 90000.0},
                    {"name": "Recorder.SyncThrough.wait.capture", "ph": "X", "tid": 5, "ts": 1000.0, "dur": 20000.0},
                    {"name": "present window end", "ph": "i", "tid": 1, "ts": 600000.0},
                ],
            )
            stdout_omitted = io.StringIO()
            with redirect_stdout(stdout_omitted):
                rc_omitted = find_cause.main([str(omitted_trace), "--top", "1", "--json-out", str(omitted_json)])
            self.assertEqual(rc_omitted, 0)
            saved_omitted = json.loads(omitted_json.read_text(encoding="utf-8"))
            self.assertEqual(saved_omitted["omitted_switched_count"], 1)
            self.assertIn("Omitted 1 additional suspect(s) with a switch", stdout_omitted.getvalue())

    def test_duplicate_switch_on_two_threads_runs_once_and_reuses_verdict(self):
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            trace_path = root / "aps5-trace-dup.json.gz"
            dry_json = root / "dry.json"
            write_trace_gz(
                trace_path,
                [
                    {"name": "thread_name", "ph": "M", "tid": 1, "ts": 0, "args": {"name": "queue worker 0x0"}},
                    {"name": "thread_name", "ph": "M", "tid": 2, "ts": 0, "args": {"name": "queue worker 0x1"}},
                    {"name": "present", "ph": "i", "tid": 1, "ts": 0.0, "args": {"present": 1}},
                    {"name": "Vulkan.CheckColdIndirectArguments", "ph": "X", "tid": 1, "ts": 1000.0, "dur": 95000.0},
                    {"name": "Recorder.SyncThrough.wait.indirect-args", "ph": "X", "tid": 1, "ts": 2000.0, "dur": 90000.0},
                    {"name": "Vulkan.CheckColdIndirectArguments", "ph": "X", "tid": 2, "ts": 1000.0, "dur": 65000.0},
                    {"name": "Recorder.SyncThrough.wait.indirect-args", "ph": "X", "tid": 2, "ts": 2000.0, "dur": 60000.0},
                    {"name": "present window end", "ph": "i", "tid": 1, "ts": 300000.0},
                ],
            )
            stdout_dry = io.StringIO()
            with redirect_stdout(stdout_dry):
                rc_dry = find_cause.main([str(trace_path), "--repeats", "2", "--json-out", str(dry_json)])
            self.assertEqual(rc_dry, 0)
            dry_payload = json.loads(dry_json.read_text(encoding="utf-8"))
            self.assertEqual(dry_payload["planned_game_starts"], 6)
            self.assertEqual(len(dry_payload["experiments"]), 1)
            self.assertEqual(len(dry_payload["results"]), 2)
            self.assertIn("Planned game starts: 6 (0 executed)", stdout_dry.getvalue())
            self.assertEqual(stdout_dry.getvalue().count("- `APS5_COLD_INDIRECT_CHECK_WORDS`:"), 1)

            count_file = root / "invocations.txt"
            fake_runner = root / "fake_runner.py"
            fake_payload = make_experiment_payload([522.0, 543.0], [460.0, 429.0])
            fake_runner.write_text(
                "import json, sys\n"
                "from pathlib import Path\n"
                f"counter = Path({json.dumps(str(count_file))})\n"
                "with counter.open('a', encoding='utf-8') as h:\n"
                "    h.write('run\\n')\n"
                "idx = sys.argv.index('--json-out')\n"
                "out = Path(sys.argv[idx + 1])\n"
                "out.parent.mkdir(parents=True, exist_ok=True)\n"
                f"out.write_text({json.dumps(json.dumps(fake_payload))}, encoding='utf-8')\n",
                encoding="utf-8",
            )
            run_json = root / "run.json"
            stdout_run = io.StringIO()
            with redirect_stdout(stdout_run):
                rc_run = find_cause.main(
                    [
                        str(trace_path),
                        "--run",
                        "--runner",
                        str(fake_runner),
                        "--game-dir",
                        str(root / "game"),
                        "--libs-backup",
                        str(root / "backup"),
                        "--base-libs",
                        str(root / "base"),
                        "--driver-a",
                        str(root / "driver.prx"),
                        "--cache-dir-a",
                        str(root / "cache-a"),
                        "--out-root",
                        str(root / "out"),
                        "--log",
                        str(root / "exp.jsonl"),
                        "--json-out",
                        str(run_json),
                    ]
                )
            self.assertEqual(rc_run, 0)
            self.assertEqual(len(count_file.read_text(encoding="utf-8").splitlines()), 1)
            run_payload = json.loads(run_json.read_text(encoding="utf-8"))
            self.assertEqual([row["verdict"] for row in run_payload["results"]], ["CONFIRMED", "CONFIRMED"])
            self.assertEqual([row["saved_ms"] for row in run_payload["results"]], [88.0, 88.0])
            self.assertEqual(run_payload["results"][1]["shared_with_rank"], 1)

    def test_minimum_saving_threshold_rejects_tiny_diff_and_keeps_known_answer_confirmed(self):
        sw = find_cause.load_cause_switches()[0]

        small_quiet = find_cause.evaluate_verdict(
            make_experiment_payload([504.0, 506.0], [500.0, 501.0]),
            repeats=2,
            switch=sw,
        )
        self.assertNotEqual(small_quiet["verdict"], "CONFIRMED")
        self.assertEqual(small_quiet["verdict"], "NOT THE CAUSE")
        self.assertAlmostEqual(small_quiet["saved_ms"], 4.5, places=1)
        self.assertAlmostEqual(small_quiet["min_saving_ms"], 10.1, places=1)

        small_noisy = find_cause.evaluate_verdict(
            make_experiment_payload([480.0, 530.0], [475.0, 526.0]),
            repeats=2,
            switch=sw,
        )
        self.assertNotEqual(small_noisy["verdict"], "CONFIRMED")
        self.assertEqual(small_noisy["verdict"], "UNCERTAIN")

        known_good = find_cause.evaluate_verdict(
            make_experiment_payload([522.0, 543.0], [460.0, 429.0]),
            repeats=2,
            switch=sw,
        )
        self.assertEqual(known_good["verdict"], "CONFIRMED")
        self.assertAlmostEqual(known_good["saved_ms"], 88.0, places=1)

        relaxed = find_cause.evaluate_verdict(
            make_experiment_payload([504.0, 506.0], [500.0, 501.0]),
            repeats=2,
            switch=sw,
            min_saving_ms=2.0,
            min_saving_pct=0.5,
        )
        self.assertEqual(relaxed["verdict"], "CONFIRMED")

    def test_real_trace_fixture_ranks_finish_up_to_and_matches_cold_indirect(self):
        fixture = TOOLS_DIR / "tests" / "fixtures" / "find_cause_menu_2frames.json.gz"
        self.assertTrue(fixture.is_file())
        self.assertLess(fixture.stat().st_size, 200 * 1024)
        with gzip.open(fixture, "rt", encoding="utf-8") as handle:
            raw_text = handle.read().lower()
        for token in ("users", "talal", "workspace", "claude", "c:\\", "d:\\", "e:\\", "c:/", "d:/", "e:/"):
            self.assertNotIn(token, raw_text)

        with tempfile.TemporaryDirectory() as tmp:
            json_out = Path(tmp) / "fixture-report.json"
            stdout = io.StringIO()
            with mock.patch.object(find_cause.subprocess, "run") as mock_subproc, redirect_stdout(stdout):
                rc = find_cause.main([str(fixture), "--json-out", str(json_out)])
            self.assertEqual(rc, 0)
            mock_subproc.assert_not_called()
            payload = json.loads(json_out.read_text(encoding="utf-8"))
            self.assertEqual(payload["metric_window"], "305:420")
            self.assertEqual(payload["target_flip"], 425)
            matches = [
                row
                for row in payload["results"]
                if row["timer"] == "Recorder.FinishUpTo"
                and "Vulkan.CheckColdIndirectArguments" in row["contexts"]
            ]
            self.assertEqual(len(matches), 1)
            hit = matches[0]
            self.assertEqual(hit["kind"], "wait or finish work")
            self.assertEqual(hit["switch"]["environment"], "APS5_COLD_INDIRECT_CHECK_WORDS")
            self.assertEqual(len(payload["experiments"]), 1)
            self.assertEqual(payload["planned_game_starts"], 6)
            cmd = payload["experiments"][0]["command"]
            self.assertIn("--metric-window", cmd)
            self.assertIn("305:420", cmd)
            self.assertIn("--target-flip", cmd)
            self.assertIn("425", cmd)
            self.assertIn("wait or finish work", stdout.getvalue())
            self.assertIn("Timing window: 305:420", stdout.getvalue())

    def test_finish_up_to_outside_cold_indirect_context_is_suspect_only(self):
        switches = find_cause.load_cause_switches()
        no_ctx = {
            "thread": "queue worker 0x0",
            "timer": "Recorder.FinishUpTo",
            "reason": None,
            "contexts": [],
            "ms_per_frame": 40.0,
            "source_file": find_cause.TIMER_SOURCE_FILES["Recorder.FinishUpTo"],
        }
        other_ctx = {
            "thread": "queue worker 0x0",
            "timer": "Recorder.FinishUpTo",
            "reason": None,
            "contexts": ["Vulkan.BindlessPresentWait"],
            "ms_per_frame": 40.0,
            "source_file": find_cause.TIMER_SOURCE_FILES["Recorder.FinishUpTo"],
        }
        self.assertIsNone(find_cause.match_switch(no_ctx, switches))
        self.assertIsNone(find_cause.match_switch(other_ctx, switches))
        self.assertEqual(find_cause.evaluate_verdict(None, switch=None)["verdict"], "SUSPECT ONLY")

    def test_nested_waits_inside_finish_up_to_and_sync_counted_once(self):
        with tempfile.TemporaryDirectory() as tmp:
            trace_path = Path(tmp) / "aps5-trace-finish-nested.json.gz"
            events = [
                {"name": "thread_name", "ph": "M", "tid": 1, "ts": 0, "args": {"name": "queue worker 0x0"}},
                {"name": "present", "ph": "i", "tid": 1, "ts": 0.0, "args": {"present": 1}},
                {"name": "Recorder.FinishUpTo", "ph": "X", "tid": 1, "ts": 10000.0, "dur": 100000.0},
                {"name": "Recorder.SyncThrough.wait.indirect-args", "ph": "X", "tid": 1, "ts": 20000.0, "dur": 70000.0},
                {"name": "Recorder.Sync", "ph": "X", "tid": 1, "ts": 120000.0, "dur": 60000.0},
                {"name": "GpuMutex.wait.hook", "ph": "X", "tid": 1, "ts": 130000.0, "dur": 25000.0},
                {"name": "present window end", "ph": "i", "tid": 1, "ts": 200000.0},
            ]
            write_trace_gz(trace_path, events)

            ranking = find_cause.rank_trace_waits(trace_path, top=None)
            by_key = {(s["timer"], s["reason"]): s for s in ranking["suspects"]}
            self.assertAlmostEqual(by_key[("Recorder.SyncThrough.wait", "indirect-args")]["ms_per_frame"], 70.0, places=1)
            self.assertAlmostEqual(by_key[("Recorder.FinishUpTo", None)]["ms_per_frame"], 30.0, places=1)
            self.assertEqual(by_key[("Recorder.FinishUpTo", None)]["kind"], "wait or finish work")
            self.assertAlmostEqual(by_key[("GpuMutex.wait", "hook")]["ms_per_frame"], 25.0, places=1)
            self.assertAlmostEqual(by_key[("Recorder.Sync", None)]["ms_per_frame"], 35.0, places=1)
            self.assertEqual(by_key[("Recorder.Sync", None)]["kind"], "wait or finish work")
            self.assertAlmostEqual(ranking["threads"][0]["wait_ms_per_frame"], 160.0, places=1)

    def test_metric_window_305_420_confirmed_and_missing_window_uncertain(self):
        sw = find_cause.load_cause_switches()[0]
        confirmed = find_cause.evaluate_verdict(
            make_experiment_payload([495.0, 503.0], [430.0, 429.0]),
            repeats=2,
            metric="305_420",
            switch=sw,
        )
        self.assertEqual(confirmed["verdict"], "CONFIRMED")
        self.assertAlmostEqual(confirmed["saved_ms"], 69.5, places=1)

        missing = find_cause.evaluate_verdict(
            make_experiment_payload([495.0, 503.0], [430.0, 429.0], omit_windows=("305_420",)),
            repeats=2,
            metric="305_420",
            switch=sw,
        )
        self.assertEqual(missing["verdict"], "UNCERTAIN")
        self.assertIn("305_420", missing["reason"])

    def test_context_split_small_inside_large_outside_starts_no_experiment(self):
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            trace_path = root / "aps5-trace-split-small.json.gz"
            json_out = root / "split-small.json"
            write_trace_gz(
                trace_path,
                [
                    {"name": "thread_name", "ph": "M", "tid": 1, "ts": 0, "args": {"name": "queue worker 0x0"}},
                    {"name": "present", "ph": "i", "tid": 1, "ts": 0.0, "args": {"present": 1}},
                    {"name": "Vulkan.CheckColdIndirectArguments", "ph": "X", "tid": 1, "ts": 1000.0, "dur": 2000.0},
                    {"name": "Recorder.FinishUpTo", "ph": "X", "tid": 1, "ts": 1200.0, "dur": 1000.0},
                    {"name": "Driver.Draw", "ph": "X", "tid": 1, "ts": 10000.0, "dur": 210000.0},
                    {"name": "Recorder.FinishUpTo", "ph": "X", "tid": 1, "ts": 12000.0, "dur": 200000.0},
                    {"name": "present", "ph": "i", "tid": 1, "ts": 250000.0, "args": {"present": 2}},
                    {"name": "Vulkan.CheckColdIndirectArguments", "ph": "X", "tid": 1, "ts": 251000.0, "dur": 2000.0},
                    {"name": "Recorder.FinishUpTo", "ph": "X", "tid": 1, "ts": 251200.0, "dur": 1000.0},
                    {"name": "Driver.Draw", "ph": "X", "tid": 1, "ts": 260000.0, "dur": 210000.0},
                    {"name": "Recorder.FinishUpTo", "ph": "X", "tid": 1, "ts": 262000.0, "dur": 200000.0},
                    {"name": "present window end", "ph": "i", "tid": 1, "ts": 500000.0},
                ],
            )
            ranking = find_cause.rank_trace_waits(trace_path, top=None)
            finish_rows = [s for s in ranking["suspects"] if s["timer"] == "Recorder.FinishUpTo"]
            self.assertEqual(len(finish_rows), 2)
            self.assertEqual(finish_rows[0]["rank"], 1)
            self.assertAlmostEqual(finish_rows[0]["ms_per_frame"], 200.0, places=1)
            self.assertIsNone(finish_rows[0]["matched_context"])
            self.assertEqual(finish_rows[0]["contexts"], ["Driver.Draw"])
            self.assertEqual(finish_rows[1]["rank"], 2)
            self.assertAlmostEqual(finish_rows[1]["ms_per_frame"], 1.0, places=1)
            self.assertEqual(finish_rows[1]["matched_context"], "Vulkan.CheckColdIndirectArguments")
            self.assertAlmostEqual(sum(r["ms_per_frame"] for r in finish_rows), 201.0, places=1)

            stdout = io.StringIO()
            with mock.patch.object(find_cause.subprocess, "run") as mock_subproc, redirect_stdout(stdout):
                rc = find_cause.main([str(trace_path), "--json-out", str(json_out)])
            self.assertEqual(rc, 0)
            mock_subproc.assert_not_called()
            saved = json.loads(json_out.read_text(encoding="utf-8"))
            self.assertEqual(saved["planned_game_starts"], 0)
            self.assertEqual(len(saved["experiments"]), 0)
            by_ctx = {r["matched_context"]: r for r in saved["results"] if r["timer"] == "Recorder.FinishUpTo"}
            self.assertEqual(len(by_ctx), 2)
            self.assertIsNone(by_ctx[None]["switch"])
            self.assertEqual(by_ctx[None]["verdict"], "SUSPECT ONLY")
            self.assertAlmostEqual(by_ctx[None]["ms_per_frame"], 200.0, places=1)
            self.assertEqual(by_ctx["Vulkan.CheckColdIndirectArguments"]["verdict"], "SUSPECT ONLY")
            self.assertEqual(by_ctx["Vulkan.CheckColdIndirectArguments"]["planned_game_starts"], 0)
            self.assertAlmostEqual(by_ctx["Vulkan.CheckColdIndirectArguments"]["ms_per_frame"], 1.0, places=1)

    def test_context_split_large_inside_and_outside_plans_only_inside_and_sums_total(self):
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            cases = [
                ("finish", "Recorder.FinishUpTo", "Recorder.FinishUpTo", None),
                ("sync", "Recorder.SyncThrough.wait.indirect-args", "Recorder.SyncThrough.wait", "indirect-args"),
            ]
            for label, slice_name, timer_name, reason_name in cases:
                trace_path = root / f"aps5-trace-split-{label}.json.gz"
                json_out = root / f"split-{label}.json"
                write_trace_gz(
                    trace_path,
                    [
                        {"name": "thread_name", "ph": "M", "tid": 1, "ts": 0, "args": {"name": "queue worker 0x0"}},
                        {"name": "present", "ph": "i", "tid": 1, "ts": 0.0, "args": {"present": 1}},
                        {"name": "Vulkan.CheckColdIndirectArguments", "ph": "X", "tid": 1, "ts": 1000.0, "dur": 95000.0},
                        {"name": slice_name, "ph": "X", "tid": 1, "ts": 2000.0, "dur": 90000.0},
                        {"name": "Driver.Draw", "ph": "X", "tid": 1, "ts": 100000.0, "dur": 210000.0},
                        {"name": slice_name, "ph": "X", "tid": 1, "ts": 102000.0, "dur": 200000.0},
                        {"name": "present", "ph": "i", "tid": 1, "ts": 350000.0, "args": {"present": 2}},
                        {"name": "Vulkan.CheckColdIndirectArguments", "ph": "X", "tid": 1, "ts": 351000.0, "dur": 95000.0},
                        {"name": slice_name, "ph": "X", "tid": 1, "ts": 352000.0, "dur": 90000.0},
                        {"name": "Driver.Draw", "ph": "X", "tid": 1, "ts": 450000.0, "dur": 210000.0},
                        {"name": slice_name, "ph": "X", "tid": 1, "ts": 452000.0, "dur": 200000.0},
                        {"name": "present window end", "ph": "i", "tid": 1, "ts": 700000.0},
                    ],
                )
                stdout = io.StringIO()
                with mock.patch.object(find_cause.subprocess, "run") as mock_subproc, redirect_stdout(stdout):
                    rc = find_cause.main([str(trace_path), "--json-out", str(json_out)])
                self.assertEqual(rc, 0)
                mock_subproc.assert_not_called()
                saved = json.loads(json_out.read_text(encoding="utf-8"))
                rows = [r for r in saved["results"] if r["timer"] == timer_name and r["reason_key"] == reason_name]
                self.assertEqual(len(rows), 2)
                self.assertAlmostEqual(sum(r["ms_per_frame"] for r in rows), 290.0, places=1)
                self.assertEqual(saved["planned_game_starts"], 6)
                self.assertEqual(len(saved["experiments"]), 1)
                outside = next(r for r in rows if r["matched_context"] is None)
                inside = next(r for r in rows if r["matched_context"] == "Vulkan.CheckColdIndirectArguments")
                self.assertEqual(outside["rank"], 1)
                self.assertAlmostEqual(outside["ms_per_frame"], 200.0, places=1)
                self.assertIsNone(outside["switch"])
                self.assertEqual(outside["verdict"], "SUSPECT ONLY")
                self.assertEqual(inside["rank"], 2)
                self.assertAlmostEqual(inside["ms_per_frame"], 90.0, places=1)
                self.assertEqual(inside["switch"]["environment"], "APS5_COLD_INDIRECT_CHECK_WORDS")
                self.assertEqual(inside["planned_game_starts"], 6)

    def test_real_trace_fixture_finish_up_to_split_sums_to_unsplit_total(self):
        fixture = TOOLS_DIR / "tests" / "fixtures" / "find_cause_menu_2frames.json.gz"
        unsplit = find_cause.rank_trace_waits(fixture, top=None, switches=())
        split = find_cause.rank_trace_waits(fixture, top=None)
        unsplit_by_thread = {}
        for item in unsplit["suspects"]:
            if item["timer"] == "Recorder.FinishUpTo":
                unsplit_by_thread[item["thread"]] = item["ms_per_frame"]
        split_by_thread = {}
        for item in split["suspects"]:
            if item["timer"] == "Recorder.FinishUpTo":
                split_by_thread[item["thread"]] = split_by_thread.get(item["thread"], 0.0) + item["ms_per_frame"]
        self.assertEqual(set(split_by_thread.keys()), set(unsplit_by_thread.keys()))
        for thread_name, expected_ms in unsplit_by_thread.items():
            self.assertAlmostEqual(split_by_thread[thread_name], expected_ms, places=2)
        inside_rows = [
            item
            for item in split["suspects"]
            if item["timer"] == "Recorder.FinishUpTo"
            and item["matched_context"] == "Vulkan.CheckColdIndirectArguments"
        ]
        self.assertEqual(len(inside_rows), 1)
        self.assertGreater(inside_rows[0]["ms_per_frame"], 0.0)


if __name__ == "__main__":
    unittest.main()
