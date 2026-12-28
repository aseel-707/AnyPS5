import contextlib
import io
import json
import sys
import tempfile
import unittest
from contextlib import redirect_stderr, redirect_stdout
from pathlib import Path
from unittest import mock

TOOLS_DIR = Path(__file__).resolve().parents[1]
if str(TOOLS_DIR) not in sys.path:
    sys.path.insert(0, str(TOOLS_DIR))

import experiment_runner as runner


class ExperimentRunnerTests(unittest.TestCase):
    def test_default_host_import_limit_is_8_gb(self):
        self.assertEqual(runner.DEFAULT_ENV["APS5_HOST_IMPORT_MIB"], "8192")

    def test_alternating_schedule_and_import_sweep_schedule(self):
        ab = runner.build_schedule("ab", 3, only_a=False)
        self.assertEqual([s["arm"] for s in ab], ["A", "B", "A", "B", "A", "B"])
        only_a = runner.build_schedule("ab", 2, only_a=True)
        self.assertEqual([s["arm"] for s in only_a], ["A", "A"])
        sweep = runner.build_schedule("import-sweep", 1, import_limits_gb=(5, 6, 8))
        self.assertEqual([(s["arm"], s["import_mib"]) for s in sweep], [("import-5gb", 5120), ("import-6gb", 6144), ("import-8gb", 8192)])

    def test_pre_guard_stop_triggers_before_24gb_guard(self):
        stop = runner.evaluate_stop_condition(
            private_mib=23600,
            commit_head_mib=8000,
            flip=190,
            elapsed_s=120,
            guard_mib=24576,
            soft_limit_mib=23552,
            target_flip=305,
            pending_shots=[210],
            max_seconds=600,
        )
        self.assertIsNotNone(stop)
        self.assertIn("pre-guard stop", stop)
        self.assertIn("headroom 976 MiB", stop)

        commit_stop = runner.evaluate_stop_condition(
            private_mib=18000,
            commit_head_mib=900,
            flip=190,
            elapsed_s=120,
            guard_mib=24576,
            soft_limit_mib=23552,
            target_flip=305,
            pending_shots=[],
            max_seconds=600,
        )
        self.assertIn("COMMIT_HEAD", commit_stop)

        hard_stop = runner.evaluate_stop_condition(
            private_mib=24800,
            commit_head_mib=8000,
            flip=190,
            elapsed_s=120,
            guard_mib=24576,
            soft_limit_mib=23552,
            target_flip=305,
            pending_shots=[],
            max_seconds=600,
        )
        self.assertEqual(hard_stop, "PM guard (24576 MiB)")

    def test_stage_verify_and_restore_libs(self):
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            backup = root / "backup"
            libs = root / "libs"
            base = root / "base"
            runtime = root / "runtime"
            for d in (backup, libs, base, runtime):
                d.mkdir()
            (backup / "libSceAgcDriver.prx").write_bytes(b"orig-driver")
            (backup / "libkernel.prx").write_bytes(b"orig-kernel")
            (libs / "libSceAgcDriver.prx").write_bytes(b"orig-driver")
            (libs / "libkernel.prx").write_bytes(b"orig-kernel")
            (base / "libkernel.prx").write_bytes(b"new-kernel")
            (runtime / "libwinpthread-1.dll").write_bytes(b"pthread")
            new_driver = root / "new-driver.prx"
            new_driver.write_bytes(b"new-driver")

            self.assertEqual(runner.verify_libs(libs, backup), ([], []))
            runner.stage_libs(libs, base, new_driver, runtime)
            bad, extra = runner.verify_libs(libs, backup)
            self.assertEqual(sorted(bad), ["libSceAgcDriver.prx", "libkernel.prx"])
            self.assertEqual(extra, ["libwinpthread-1.dll"])

            self.assertEqual(runner.restore_libs(libs, backup), ([], []))
            self.assertEqual((libs / "libSceAgcDriver.prx").read_bytes(), b"orig-driver")

    def test_fixed_table_formatting_ab_and_sweep(self):
        sample = [
            {
                "run": "exp-a-1",
                "arm": "A",
                "cache_state": "warm",
                "cache_hits": 2000,
                "cache_misses": 10,
                "cap_mib": 24576,
                "import_limit_mib": 5120,
                "ms_per_flip": {"180_200": 1500.0, "200_240": 1400.0, "240_300": 1300.0},
                "peak_mib": {"100": 14000, "150": 15000, "200": 19000, "300": 19500, "menu": 19500, "overall": 19500},
                "headroom_mib": 5076,
                "min_commit_head_mib": 14000,
                "shots": 5,
                "shot_flips_captured": [190, 210, 230, 260, 290],
                "stop": "target flip 305",
            },
            {
                "run": "exp-a-2",
                "arm": "A",
                "cache_state": "warm",
                "cache_hits": 2010,
                "cache_misses": 0,
                "cap_mib": 24576,
                "import_limit_mib": 5120,
                "ms_per_flip": {"180_200": 1520.0, "200_240": 1410.0, "240_300": 1310.0},
                "peak_mib": {"100": 14100, "150": 15100, "200": 19200, "300": 19600, "menu": 19600, "overall": 19600},
                "headroom_mib": 4976,
                "min_commit_head_mib": 13900,
                "shots": 5,
                "shot_flips_captured": [190, 210, 230, 260, 290],
                "stop": "target flip 305",
            },
        ]
        ab_table = runner.format_fixed_table(sample, "ab")
        self.assertIn("1510.0 (spread 20.0", ab_table)
        self.assertIn("14100/15100/19200/19600/19600", ab_table)
        self.assertIn("190,210,230,260,290", ab_table)

        sweep_table = runner.format_fixed_table(sample[:1], "import-sweep")
        self.assertIn("Import-Limit Sweep", sweep_table)
        self.assertIn("5076 MiB", sweep_table)

    def test_main_invokes_agent_build_warmup_and_alternating_runs(self):
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            log_path = root / "exp.jsonl"
            fake_result = {
                "run": "demo-run",
                "arm": "A",
                "commit": "059cbc411c5",
                "prs": [],
                "cache_state": "warm",
                "cache_hits": 100,
                "cache_misses": 0,
                "cap_mib": 24576,
                "import_limit_mib": 5120,
                "vram_budget_mib": 4608,
                "ms_per_flip": {"180_200": 1500.0, "200_240": 1400.0, "240_300": 1300.0},
                "peak_mib": {"100": 14000, "150": 15000, "200": 19000, "300": 19500, "menu": 19500, "overall": 19500},
                "headroom_mib": 5076,
                "min_commit_head_mib": 14000,
                "last_flip": 305,
                "seconds": 300.0,
                "shots": 2,
                "shot_flips_captured": [190, 210],
                "stop": "target flip 305",
                "note": None,
            }
            calls = []

            def fake_run(**kwargs):
                calls.append((kwargs["arm"], kwargs["is_warmup"], kwargs["extra_env"]))
                out = dict(fake_result)
                out["arm"] = kwargs["arm"]
                out["run"] = kwargs["run_name"]
                return out

            with mock.patch.object(runner, "build_via_agent_build") as mock_build, mock.patch.object(
                runner, "execute_single_run", side_effect=fake_run
            ):
                stdout = io.StringIO()
                with redirect_stdout(stdout):
                    rc = runner.main(
                        [
                            "--name",
                            "demo",
                            "--game-dir",
                            str(root),
                            "--libs-backup",
                            str(root),
                            "--base-libs",
                            str(root),
                            "--driver-a",
                            str(root / "drv.prx"),
                            "--cache-dir-a",
                            str(root / "cache"),
                            "--out-root",
                            str(root / "runs"),
                            "--log",
                            str(log_path),
                            "--agent-build",
                            str(root / "agent_build.ps1"),
                            "--src-a",
                            str(root),
                            "--build-a",
                            str(root / "build"),
                            "--commit",
                            "059cbc411c5",
                            "--repeats",
                            "2",
                            "--shot-flips",
                            "190,210",
                            "--env-a",
                            "APS5_TEST_SWITCH=0",
                            "--env-b",
                            "APS5_TEST_SWITCH=1",
                        ]
                    )
            self.assertEqual(rc, 0)
            self.assertIn("Warming shader cache", stdout.getvalue())
            mock_build.assert_called_once()
            self.assertEqual([c[0] for c in calls], ["warmup", "warmup", "A", "B", "A", "B"])
            self.assertTrue(calls[0][1])
            self.assertTrue(calls[1][1])
            self.assertEqual(calls[0][2]["APS5_TEST_SWITCH"], "0")
            self.assertEqual(calls[1][2]["APS5_TEST_SWITCH"], "1")
            self.assertEqual(calls[2][2]["APS5_TEST_SWITCH"], "0")
            self.assertEqual(calls[3][2]["APS5_TEST_SWITCH"], "1")
            lines = log_path.read_text(encoding="utf-8").splitlines()
            self.assertEqual(len(lines), 6)
            self.assertEqual(json.loads(lines[-1])["arm"], "B")

    def test_import_sweep_mode_sets_limits_and_soft_guard(self):
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            log_path = root / "sweep.jsonl"
            seen = []

            def fake_run(**kwargs):
                seen.append((kwargs["arm"], kwargs["extra_env"].get("APS5_HOST_IMPORT_MIB"), kwargs["soft_limit_mib"]))
                return {
                    "run": kwargs["run_name"],
                    "arm": kwargs["arm"],
                    "commit": "059cbc411c5",
                    "prs": [],
                    "cache_state": "warm",
                    "cache_hits": 500,
                    "cache_misses": 0,
                    "cap_mib": kwargs["guard_mib"],
                    "import_limit_mib": int(kwargs["extra_env"].get("APS5_HOST_IMPORT_MIB", "5120")),
                    "vram_budget_mib": 4608,
                    "ms_per_flip": {"180_200": 1500.0, "200_240": 1400.0, "240_300": 1300.0},
                    "peak_mib": {"100": 14000, "150": 15000, "200": 19000, "300": 20000, "menu": 20000, "overall": 20000},
                    "headroom_mib": kwargs["guard_mib"] - 20000,
                    "min_commit_head_mib": 14000,
                    "last_flip": 305,
                    "seconds": 300.0,
                    "shots": 0,
                    "shot_flips_captured": [],
                    "stop": "target flip 305",
                    "note": None,
                }

            with mock.patch.object(runner, "execute_single_run", side_effect=fake_run):
                stdout = io.StringIO()
                with redirect_stdout(stdout):
                    rc = runner.main(
                        [
                            "--mode",
                            "import-sweep",
                            "--name",
                            "imp",
                            "--skip-build",
                            "--no-warmup",
                            "--game-dir",
                            str(root),
                            "--libs-backup",
                            str(root),
                            "--base-libs",
                            str(root),
                            "--driver-a",
                            str(root / "drv.prx"),
                            "--cache-dir-a",
                            str(root / "cache"),
                            "--out-root",
                            str(root / "runs"),
                            "--log",
                            str(log_path),
                            "--commit",
                            "059cbc411c5",
                            "--guard-mib",
                            "24576",
                            "--stop-before-guard-mib",
                            "1024",
                        ]
                    )
            self.assertEqual(rc, 0)
            self.assertEqual(
                seen,
                [
                    ("import-5gb", "5120", 23552),
                    ("import-6gb", "6144", 23552),
                    ("import-8gb", "8192", 23552),
                ],
            )
            self.assertIn("Import-Limit Sweep", stdout.getvalue())
            self.assertEqual(len(log_path.read_text(encoding="utf-8").splitlines()), 3)

    def test_log_tool1_handles_unknown_cache_and_dash_values(self):
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            fake_tool = root / "experiment_log.py"
            fake_tool.write_text("import sys\nsys.exit(0)\n", encoding="utf-8")
            result = {
                "run": "r-1",
                "arm": "A",
                "commit": "059cbc411c5",
                "prs": [],
                "cache_state": "unknown",
                "cache_hits": None,
                "cache_misses": None,
                "cap_mib": 24576,
                "import_limit_mib": 5120,
                "vram_budget_mib": 4608,
                "ms_per_flip": {"180_200": None, "200_240": None, "240_300": None},
                "peak_mib": {"100": None, "150": None, "200": None, "300": None, "menu": None, "overall": 12000},
                "headroom_mib": 12576,
                "min_commit_head_mib": 15000,
                "last_flip": 50,
                "seconds": 30.0,
                "shots": 0,
                "stop": "-early-exit",
                "note": "-test-note",
            }
            captured = []

            def fake_subproc(cmd, **kwargs):
                captured.append(cmd)
                return mock.Mock(returncode=0, stderr="")

            with mock.patch.object(runner.subprocess, "run", side_effect=fake_subproc):
                runner.log_run_via_tool1(fake_tool, root / "log.jsonl", result)
            self.assertEqual(len(captured), 1)
            self.assertIn("--cache-state=auto", captured[0])
            self.assertIn("--stop=-early-exit", captured[0])
            self.assertIn("--note=-test-note", captured[0])

    def test_busy_check_runs_after_lock_and_rejects_unreachable_shot_flip(self):
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            stderr = io.StringIO()
            with redirect_stderr(stderr):
                rc = runner.main(
                    [
                        "--name",
                        "bad",
                        "--skip-build",
                        "--game-dir",
                        str(root),
                        "--libs-backup",
                        str(root),
                        "--base-libs",
                        str(root),
                        "--driver-a",
                        str(root / "drv.prx"),
                        "--cache-dir-a",
                        str(root / "cache"),
                        "--out-root",
                        str(root / "runs"),
                        "--log",
                        str(root / "exp.jsonl"),
                        "--target-flip",
                        "200",
                        "--shot-flips",
                        "190,250",
                    ]
                )
            self.assertEqual(rc, 2)
            self.assertIn("exceeds --target-flip", stderr.getvalue())

            game_dir = root / "game"
            (game_dir / "libs").mkdir(parents=True)
            (game_dir / "game.exe").write_bytes(b"exe")
            backup = root / "backup"
            backup.mkdir()
            base = root / "base"
            base.mkdir()
            drv = root / "drv.prx"
            drv.write_bytes(b"drv")
            order = []

            @contextlib.contextmanager
            def fake_lock(*args, **kwargs):
                order.append("lock")
                yield

            def fake_busy():
                order.append("busy")
                return ["game.exe"]

            with mock.patch.object(runner, "build_lock", side_effect=fake_lock), mock.patch.object(
                runner, "check_busy_processes", side_effect=fake_busy
            ):
                with self.assertRaisesRegex(RuntimeError, "busy processes"):
                    runner.execute_single_run(
                        run_name="t",
                        arm="A",
                        commit="abc",
                        prs=[],
                        game_dir=game_dir,
                        libs_backup=backup,
                        base_libs=base,
                        driver_path=drv,
                        runtime_dir=None,
                        cache_dir=root / "cache",
                        out_root=root / "runs",
                        lock_file=None,
                        guard_mib=24576,
                        soft_limit_mib=None,
                        target_flip=305,
                        max_seconds=60,
                        shot_flips=(),
                        extra_env={},
                    )
            self.assertEqual(order, ["lock", "busy"])

            incomplete_png = root / "partial.png"
            incomplete_png.write_bytes(b"\x89PNG\r\n\x1a\n" + b"0" * 30)
            self.assertFalse(runner.is_image_complete(incomplete_png))
            complete_png = root / "done.png"
            complete_png.write_bytes(b"\x89PNG\r\n\x1a\n" + b"0" * 20 + b"\x00\x00\x00\x00IEND\xaeB`\x82")
            self.assertTrue(runner.is_image_complete(complete_png))


if __name__ == "__main__":
    unittest.main()
