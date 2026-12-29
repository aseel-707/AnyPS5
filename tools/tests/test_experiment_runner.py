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


class FairnessGuardAndSamplingTests(unittest.TestCase):
    def make_run(
        self,
        arm,
        run_name,
        *,
        commit="aaa11111111",
        cache_dir="D:\\cache-a",
        cache_key="46b8ae1c1a1f8721",
        hits=3400,
        misses=0,
        state="warm",
        pipelines=1670,
        modules=1525,
        env_settings=None,
        gpu_clock_mhz=1905.0,
        gpu_temp_c=60.0,
        ms=420.0,
    ):
        base_env = dict(runner.DEFAULT_ENV)
        base_env["ANYPS5_SHADER_CACHE_DIR"] = cache_dir
        if env_settings is not None:
            base_env = env_settings
        return {
            "run": run_name,
            "arm": arm,
            "commit": commit,
            "prs": [],
            "cache_dir": cache_dir,
            "cache_key": cache_key,
            "cache_format": 127,
            "cache_state": state,
            "cache_hits": hits,
            "cache_misses": misses,
            "pipeline_journal": {"pipelines": pipelines, "modules": modules},
            "env_settings": base_env,
            "gpu_clock_mhz": gpu_clock_mhz,
            "gpu_temp_c": gpu_temp_c,
            "cap_mib": 24576,
            "import_limit_mib": 8192,
            "vram_budget_mib": 4608,
            "ms_per_flip": {"180_200": ms, "200_240": ms, "240_300": ms},
            "peak_mib": {"100": 14000, "150": 15000, "200": 16000, "300": 16500, "menu": 16500, "overall": 16500},
            "headroom_mib": 8076,
            "min_commit_head_mib": 14000,
            "last_flip": 305,
            "seconds": 200.0,
            "shots": 2,
            "shot_flips_captured": [190, 210],
            "stop": "target flip 305",
            "note": None,
        }

    def make_prep(self, *, start_a="empty", folder_a="D:\\cache-a", start_b="empty", folder_b="D:\\cache-b", warm_env_a=None, warm_env_b=None):
        ea = dict(runner.DEFAULT_ENV) if warm_env_a is None else dict(warm_env_a)
        eb = dict(runner.DEFAULT_ENV) if warm_env_b is None else dict(warm_env_b)
        return {
            "A": {
                "starting": start_a,
                "starting_folder": folder_a,
                "warmups": [{"run": "w-a", "target_flip": 305, "settings": ea}],
            },
            "B": {
                "starting": start_b,
                "starting_folder": folder_b,
                "warmups": [{"run": "w-b", "target_flip": 305, "settings": eb}],
            },
        }

    def test_parse_shader_cache_info_pipeline_journal_and_gpu_telemetry(self):
        with tempfile.TemporaryDirectory() as tmp:
            err = Path(tmp) / "err.log"
            err.write_text(
                "[shader-disk-cache] D:\\cache\\46b8ae1c1a1f8721 (source version 46b8ae1c1a1f8721, format 127)\n"
                "[pipeline-journal] loaded 1670 pipelines and 1525 modules (227.7 MiB) from D:\\cache\\pipelines.journal in 2523 ms\n",
                encoding="utf-8",
            )
            info = runner.parse_shader_cache_info(err)
            self.assertEqual(info["key"], "46b8ae1c1a1f8721")
            self.assertEqual(info["format"], 127)
            pj = runner.parse_pipeline_journal(err)
            self.assertEqual(pj, {"pipelines": 1670, "modules": 1525})

            empty_err = Path(tmp) / "empty.log"
            empty_err.write_text("unrelated log line\n", encoding="utf-8")
            self.assertIsNone(runner.parse_shader_cache_info(empty_err)["key"])
            self.assertEqual(runner.parse_pipeline_journal(empty_err), {"pipelines": None, "modules": None})

        with mock.patch.object(runner.shutil, "which", return_value=None):
            self.assertIsNone(runner.query_gpu_telemetry())

        with mock.patch.object(runner.shutil, "which", return_value="C:\\nvidia-smi.exe"), mock.patch.object(
            runner.subprocess, "run", return_value=mock.Mock(returncode=0, stdout="1905, 60\n")
        ):
            self.assertEqual(runner.query_gpu_telemetry(), {"clock_mhz": 1905.0, "temp_c": 60.0})

    def test_fair_pair_and_different_cache_keys_warning(self):
        runs = [
            self.make_run("A", "exp-a-1", gpu_clock_mhz=1905.0, gpu_temp_c=60.0),
            self.make_run("B", "exp-b-1", gpu_clock_mhz=1899.0, gpu_temp_c=61.0),
        ]
        prep = self.make_prep()
        fair = runner.evaluate_fairness(runs, cache_prep=prep)
        self.assertEqual(fair["status"], "VALID")
        self.assertEqual(fair["invalid_reasons"], [])
        self.assertEqual(fair["checks"]["cache_preparation"], "pass")
        self.assertEqual(fair["checks"]["cache_warmth"], "pass")
        self.assertEqual(fair["checks"]["settings"], "pass")
        self.assertEqual(fair["checks"]["cache_key"], "same")
        self.assertEqual(fair["checks"]["pipeline_journal"], "pass")
        self.assertEqual(fair["checks"]["gpu_telemetry"], "pass")

        diff_key_runs = [
            self.make_run("A", "exp-a-1", cache_key="1111111111111111", pipelines=1670, modules=1525),
            self.make_run("B", "exp-b-1", cache_key="2222222222222222", pipelines=1665, modules=1520, commit="bbb22222222"),
        ]
        diff_key = runner.evaluate_fairness(diff_key_runs, cache_prep=prep)
        self.assertEqual(diff_key["status"], "WARN")
        self.assertEqual(diff_key["invalid_reasons"], [])
        self.assertEqual(diff_key["checks"]["cache_key"], "different")
        self.assertEqual(diff_key["checks"]["pipeline_journal"], "warn")
        self.assertTrue(any("pipeline journal counts differ" in w for w in diff_key["warnings"]))

        same_key_diff_pj = [
            self.make_run("A", "exp-a-1", cache_key="1111111111111111", pipelines=1670, modules=1525),
            self.make_run("B", "exp-b-1", cache_key="1111111111111111", pipelines=1669, modules=1524),
        ]
        bad_pj = runner.evaluate_fairness(same_key_diff_pj, cache_prep=prep)
        self.assertEqual(bad_pj["status"], "INVALID")
        self.assertEqual(bad_pj["checks"]["pipeline_journal"], "invalid")
        rendered = runner.format_fixed_table(same_key_diff_pj, "ab", fairness=bad_pj)
        self.assertTrue(rendered.startswith("### Comparison Status: INVALID\n- pipeline journal counts differ under the same cache key"))

    def test_invalid_on_different_cache_preparation(self):
        runs = [self.make_run("A", "exp-a-1"), self.make_run("B", "exp-b-1")]
        mixed_start = self.make_prep(start_a="existing", folder_a="D:\\cache-pre", start_b="empty")
        res_mixed = runner.evaluate_fairness(runs, cache_prep=mixed_start)
        self.assertEqual(res_mixed["status"], "INVALID")
        self.assertEqual(res_mixed["checks"]["cache_preparation"], "invalid")
        text = runner.format_fixed_table(runs, "ab", fairness=res_mixed)
        self.assertTrue(text.startswith("### Comparison Status: INVALID\n- arms' caches started differently"))

        diff_folders = self.make_prep(start_a="existing", folder_a="D:\\cache-pre", start_b="existing", folder_b="D:\\cache-post")
        res_folders = runner.evaluate_fairness(runs, cache_prep=diff_folders)
        self.assertEqual(res_folders["status"], "INVALID")
        self.assertTrue(any("different existing folders" in r for r in res_folders["invalid_reasons"]))

        warm_a = dict(runner.DEFAULT_ENV)
        warm_a["APS5_COLD_INDIRECT_CHECK_WORDS"] = "18446744073709551615"
        res_warm_env = runner.evaluate_fairness(runs, cache_prep=self.make_prep(warm_env_a=warm_a))
        self.assertEqual(res_warm_env["status"], "INVALID")
        self.assertTrue(any("APS5_COLD_INDIRECT_CHECK_WORDS" in r for r in res_warm_env["invalid_reasons"]))

    def test_invalid_on_cold_arm_and_missing_cache_totals(self):
        prep = self.make_prep()
        cold_runs = [
            self.make_run("A", "exp-a-1", hits=3400, misses=0, state="warm"),
            self.make_run("B", "exp-b-1", hits=0, misses=500, state="cold"),
        ]
        res_cold = runner.evaluate_fairness(cold_runs, cache_prep=prep)
        self.assertEqual(res_cold["status"], "INVALID")
        self.assertEqual(res_cold["checks"]["cache_warmth"], "invalid")
        rendered = runner.format_fixed_table(cold_runs, "ab", fairness=res_cold)
        self.assertTrue(rendered.startswith("### Comparison Status: INVALID\n- arm B run exp-b-1 is cold"))

        missing_runs = [
            self.make_run("A", "exp-a-1", hits=3400, misses=0, state="warm"),
            self.make_run("B", "exp-b-1", hits=None, misses=None, state="unknown"),
        ]
        res_missing = runner.evaluate_fairness(missing_runs, cache_prep=prep)
        self.assertEqual(res_missing["status"], "INVALID")
        self.assertEqual(res_missing["checks"]["cache_warmth"], "unknown")
        self.assertIn("unknown/unknown (unknown)", runner.format_fixed_table(missing_runs, "ab", fairness=res_missing))

    def test_invalid_on_changed_setting_and_allows_tested_setting(self):
        prep = self.make_prep()
        env_a = dict(runner.DEFAULT_ENV)
        env_b = dict(runner.DEFAULT_ENV)
        env_b["APS5_HOST_IMPORT_MIB"] = "5120"
        changed_runs = [
            self.make_run("A", "exp-a-1", env_settings=env_a),
            self.make_run("B", "exp-b-1", env_settings=env_b),
        ]
        res_changed = runner.evaluate_fairness(changed_runs, cache_prep=prep)
        self.assertEqual(res_changed["status"], "INVALID")
        self.assertEqual(res_changed["checks"]["settings"], "invalid")
        self.assertTrue(any("APS5_HOST_IMPORT_MIB" in r for r in res_changed["invalid_reasons"]))

        tested_b = dict(runner.DEFAULT_ENV)
        tested_b["APS5_FAST_F32"] = "1"
        tested_a = dict(runner.DEFAULT_ENV)
        tested_a["APS5_FAST_F32"] = "0"
        tested_runs = [
            self.make_run("A", "exp-a-1", env_settings=tested_a),
            self.make_run("B", "exp-b-1", env_settings=tested_b),
        ]
        res_tested = runner.evaluate_fairness(tested_runs, tested_settings=("APS5_FAST_F32",), cache_prep=prep)
        self.assertEqual(res_tested["status"], "VALID")
        self.assertEqual(res_tested["checks"]["settings"], "pass")

        missing_env_runs = [
            self.make_run("A", "exp-a-1"),
            self.make_run("B", "exp-b-1"),
        ]
        missing_env_runs[1]["env_settings"] = None
        res_missing_env = runner.evaluate_fairness(missing_env_runs, cache_prep=prep)
        self.assertEqual(res_missing_env["status"], "INVALID")
        self.assertEqual(res_missing_env["checks"]["settings"], "unknown")

    def test_missing_nvidia_smi_and_gpu_clock_temp_warnings(self):
        prep = self.make_prep()
        no_gpu_runs = [
            self.make_run("A", "exp-a-1", gpu_clock_mhz=None, gpu_temp_c=None),
            self.make_run("B", "exp-b-1", gpu_clock_mhz=None, gpu_temp_c=None),
        ]
        res_unknown = runner.evaluate_fairness(no_gpu_runs, cache_prep=prep)
        self.assertEqual(res_unknown["status"], "WARN")
        self.assertEqual(res_unknown["checks"]["gpu_telemetry"], "unknown")
        self.assertTrue(any("nvidia-smi" in w for w in res_unknown["warnings"]))
        rendered = runner.format_fixed_table(no_gpu_runs, "ab", fairness=res_unknown)
        self.assertIn("| unknown | unknown |", rendered)

        drift_runs = [
            self.make_run("A", "exp-a-1", gpu_clock_mhz=1905.0, gpu_temp_c=58.0),
            self.make_run("B", "exp-b-1", gpu_clock_mhz=1840.0, gpu_temp_c=68.0),
        ]
        res_drift = runner.evaluate_fairness(drift_runs, cache_prep=prep)
        self.assertEqual(res_drift["status"], "WARN")
        self.assertEqual(res_drift["checks"]["gpu_telemetry"], "warn")
        self.assertTrue(any("GPU clock differs" in w for w in res_drift["warnings"]))
        self.assertTrue(any("GPU temperature differs" in w for w in res_drift["warnings"]))

        relaxed = runner.evaluate_fairness(drift_runs, cache_prep=prep, gpu_clock_warn_mhz=100.0, gpu_temp_warn_c=15.0)
        self.assertEqual(relaxed["status"], "VALID")
        self.assertEqual(relaxed["checks"]["gpu_telemetry"], "pass")

    def test_sampled_run_window_comparison_and_exclusion_from_timing(self):
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            libs = root / "libs"
            libs.mkdir()
            header = "# module libSceAgcDriver.prx 0x100000 0x12345678\n# module ntdll.dll 0x100000 0x11111111\n"

            def write_snap(name, stacks):
                path = root / name
                lines = [header.rstrip("\n")] + [f"{frame} {count}" for frame, count in stacks]
                path.write_text("\n".join(lines) + "\n", encoding="utf-8")
                return path

            a_before = write_snap("a-worker.before.collapsed.txt", [
                ("ntdll.dll+0x1;libSceAgcDriver.prx+0x9000", 500),
                ("ntdll.dll+0x1;libSceAgcDriver.prx+0x1000", 10),
            ])
            a_after = write_snap("a-worker.after.collapsed.txt", [
                ("ntdll.dll+0x1;libSceAgcDriver.prx+0x9000", 500),
                ("ntdll.dll+0x1;libSceAgcDriver.prx+0x1000", 60),
                ("ntdll.dll+0x1;libSceAgcDriver.prx+0x2000", 2),
                ("ntdll.dll+0x1;libSceAgcDriver.prx+0x3000", 20),
                ("ntdll.dll+0x1;libSceAgcDriver.prx+0x4000", 15),
                ("ntdll.dll+0x1;libSceAgcDriver.prx+0x5000", 13),
            ])
            b_before = write_snap("b-worker.before.collapsed.txt", [
                ("ntdll.dll+0x1;libSceAgcDriver.prx+0x9000", 500),
                ("ntdll.dll+0x1;libSceAgcDriver.prx+0x1000", 10),
            ])
            b_after = write_snap("b-worker.after.collapsed.txt", [
                ("ntdll.dll+0x1;libSceAgcDriver.prx+0x9000", 500),
                ("ntdll.dll+0x1;libSceAgcDriver.prx+0x1000", 60),
                ("ntdll.dll+0x1;libSceAgcDriver.prx+0x2000", 52),
                ("ntdll.dll+0x1;libSceAgcDriver.prx+0x3000", 20),
                ("ntdll.dll+0x1;libSceAgcDriver.prx+0x4000", 15),
                ("ntdll.dll+0x1;libSceAgcDriver.prx+0x5000", 13),
            ])
            sample_a = {
                "sample_window": {
                    "worker": {
                        "before": str(a_before),
                        "after": str(a_after),
                        "before_flip": 180,
                        "after_flip": 200,
                        "window_frames": 20,
                        "window_ms": 2000.0,
                    }
                }
            }
            sample_b = {
                "sample_window": {
                    "worker": {
                        "before": str(b_before),
                        "after": str(b_after),
                        "before_flip": 180,
                        "after_flip": 200,
                        "window_frames": 20,
                        "window_ms": 3000.0,
                    }
                }
            }
            report = runner.compare_sampled_runs(sample_a, sample_b, libs_a=[libs], libs_b=[libs], flag_growth_ms=5.0, top=5)
            worker = report["threads"]["worker"]
            self.assertEqual(worker["status"], "ok")
            symbols = [row["symbol"] for row in worker["top"]]
            self.assertNotIn("ntdll.dll+0x1", symbols)
            self.assertNotIn("libSceAgcDriver.prx+0x9000", symbols)
            self.assertEqual(len(worker["top"]), 5)
            grown = next(row for row in worker["top"] if row["symbol"] == "libSceAgcDriver.prx+0x2000")
            self.assertTrue(grown["flagged"])
            self.assertGreater(grown["delta_ms_per_frame"], 5.0)
            self.assertEqual(report["threads"]["committer"]["status"], "unknown")

            md = runner.format_sample_report(report)
            self.assertIn("running + waiting", md)
            self.assertIn("excluded from timing results", md)
            self.assertIn("FLAG (>= +5.0 ms)", md)
            self.assertIn("unknown (missing A sampled flip window)", md)

    def test_main_runs_sampled_passes_after_timed_runs_and_keeps_them_separate(self):
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            log_path = root / "exp.jsonl"
            calls = []

            def fake_run(**kwargs):
                calls.append((kwargs["arm"], kwargs.get("is_sampled", False)))
                return self.make_run(kwargs["arm"], kwargs["run_name"])

            fake_sample_report = {
                "flag_growth_ms": 5.0,
                "note": "Sample counts include both running and waiting time over the measured flip window (excluding loading); sampled runs are excluded from timing results.",
                "threads": {
                    "worker": {"status": "unknown", "reason": "fake test"},
                    "committer": {"status": "unknown", "reason": "fake test"},
                },
            }

            with mock.patch.object(runner, "execute_single_run", side_effect=fake_run), mock.patch.object(
                runner, "compare_sampled_runs", return_value=fake_sample_report
            ) as mock_compare:
                stdout = io.StringIO()
                with redirect_stdout(stdout):
                    rc = runner.main([
                        "--name", "smp",
                        "--skip-build",
                        "--game-dir", str(root),
                        "--libs-backup", str(root),
                        "--base-libs", str(root),
                        "--driver-a", str(root / "drv.prx"),
                        "--cache-dir-a", str(root / "cache-a"),
                        "--out-root", str(root / "runs"),
                        "--log", str(log_path),
                        "--commit", "aaa11111111",
                        "--repeats", "1",
                        "--sample-runs",
                    ])
            self.assertEqual(rc, 0)
            self.assertEqual(calls, [("warmup", False), ("A", False), ("B", False), ("sample-A", True), ("sample-B", True)])
            mock_compare.assert_called_once()
            logged_arms = [json.loads(line)["arm"] for line in log_path.read_text(encoding="utf-8").splitlines()]
            self.assertEqual(logged_arms, ["warmup", "A", "B"])
            out_text = stdout.getvalue()
            self.assertIn("### Comparison Status: VALID", out_text)
            self.assertIn("### Sampled Profile (running + waiting time, excluded from timing results)", out_text)
            self.assertNotIn("sample-A", out_text.split("### Sampled Profile")[0])


if __name__ == "__main__":
    unittest.main()
