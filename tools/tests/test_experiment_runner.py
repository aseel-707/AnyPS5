import contextlib
import io
import json
import struct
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

    def _write_fake_pipeline_journal(self, path, pipelines, modules, *, hash_offset=0):
        path = Path(path)
        path.parent.mkdir(parents=True, exist_ok=True)
        buf = bytearray(struct.pack("<IIIIQQ", runner.PIPELINE_JOURNAL_MAGIC, 1, 1, 1, 0, 0))
        for idx in range(modules):
            payload = struct.pack("<QQII", idx + 1 + hash_offset, 0, 0, 0)
            record = struct.pack("<IIQQ", runner.PIPELINE_JOURNAL_MODULE_RECORD, 0, len(payload), idx + 1000 + hash_offset)
            buf.extend(record)
            buf.extend(payload)
            pad = (-len(buf)) % 8
            if pad:
                buf.extend(b"\x00" * pad)
        for idx in range(pipelines):
            payload = struct.pack("<QQB", idx + 1 + hash_offset, 0, 0)
            record = struct.pack("<IIQQ", runner.PIPELINE_JOURNAL_COMPUTE_RECORD, 0, len(payload), idx + 1 + hash_offset)
            buf.extend(record)
            buf.extend(payload)
            pad = (-len(buf)) % 8
            if pad:
                buf.extend(b"\x00" * pad)
        path.write_bytes(bytes(buf))

    def test_case1_same_root_different_keys_existing_history_is_invalid(self):
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            shared_cache = root / "cache-root"
            key_a = "aaaa111111111111"
            key_b = "bbbb222222222222"
            self._write_fake_pipeline_journal(shared_cache / key_a / "pipelines.journal", 1644, 1500)
            self._write_fake_pipeline_journal(shared_cache / key_b / "pipelines.journal", 1560, 1420)

            start_a = runner.inspect_cache_start(shared_cache)
            start_b = runner.inspect_cache_start(shared_cache)
            self.assertEqual(start_a["keys"][key_a], {"key": key_a, "state": "existing", "pipelines": 1644, "modules": 1500})
            self.assertEqual(start_b["keys"][key_b], {"key": key_b, "state": "existing", "pipelines": 1560, "modules": 1420})

            runs = [
                self.make_run("A", "dec29-a-1", cache_dir=str(shared_cache), cache_key=key_a, pipelines=1644, modules=1500),
                self.make_run("B", "dec29-b-1", cache_dir=str(shared_cache), cache_key=key_b, pipelines=1560, modules=1420, commit="bbb22222222"),
            ]
            prep = {
                "A": {**start_a, "warmups": [{"run": "w-a", "target_flip": 305, "settings": dict(runner.DEFAULT_ENV)}]},
                "B": {**start_b, "warmups": [{"run": "w-b", "target_flip": 305, "settings": dict(runner.DEFAULT_ENV)}]},
            }
            runner.record_arm_key_start(prep["A"], key_a, runs[0]["pipeline_journal"])
            runner.record_arm_key_start(prep["B"], key_b, runs[1]["pipeline_journal"])
            res = runner.evaluate_fairness(runs, cache_prep=prep)
            self.assertEqual(res["status"], "INVALID")
            self.assertEqual(res["checks"]["cache_preparation"], "invalid")
            self.assertEqual(res["checks"]["pipeline_journal"], "warn")
            rendered = runner.format_fixed_table(runs, "ab", fairness=res)
            self.assertTrue(rendered.startswith("### Comparison Status: INVALID\n- different cache keys with pre-existing cache history"))
            self.assertIn("key=existing (1644/1500)", rendered)
            self.assertIn("key=existing (1560/1420)", rendered)

            manual_existing_prep = self.make_prep(
                start_a="existing",
                folder_a=str(shared_cache),
                start_b="existing",
                folder_b=str(shared_cache),
            )
            res_manual = runner.evaluate_fairness(runs, cache_prep=manual_existing_prep)
            self.assertEqual(res_manual["status"], "INVALID")
            self.assertEqual(res_manual["checks"]["cache_preparation"], "invalid")

            one_existing_root = root / "cache-one-existing"
            self._write_fake_pipeline_journal(one_existing_root / key_a / "pipelines.journal", 1644, 1500)
            one_a = runner.inspect_cache_start(one_existing_root)
            one_b = runner.inspect_cache_start(one_existing_root)
            prep_one = {
                "A": {**one_a, "warmups": [{"run": "w-a", "target_flip": 305, "settings": dict(runner.DEFAULT_ENV)}]},
                "B": {**one_b, "warmups": [{"run": "w-b", "target_flip": 305, "settings": dict(runner.DEFAULT_ENV)}]},
            }
            runner.record_arm_key_start(prep_one["A"], key_a, runs[0]["pipeline_journal"])
            runner.record_arm_key_start(prep_one["B"], key_b, runs[1]["pipeline_journal"])
            self.assertEqual(prep_one["A"]["key_start"]["state"], "existing")
            self.assertEqual(prep_one["B"]["key_start"]["state"], "absent")
            res_one = runner.evaluate_fairness(runs, cache_prep=prep_one)
            self.assertEqual(res_one["status"], "INVALID")

            unrelated_root = root / "cache-unrelated"
            self._write_fake_pipeline_journal(unrelated_root / "cccc333333333333" / "pipelines.journal", 10, 10)
            abs_a = runner.inspect_cache_start(unrelated_root)
            abs_b = runner.inspect_cache_start(unrelated_root)
            prep_abs = {
                "A": {**abs_a, "warmups": [{"run": "w-a", "target_flip": 305, "settings": dict(runner.DEFAULT_ENV)}]},
                "B": {**abs_b, "warmups": [{"run": "w-b", "target_flip": 305, "settings": dict(runner.DEFAULT_ENV)}]},
            }
            runner.record_arm_key_start(prep_abs["A"], key_a, runs[0]["pipeline_journal"])
            runner.record_arm_key_start(prep_abs["B"], key_b, runs[1]["pipeline_journal"])
            res_abs = runner.evaluate_fairness(runs, cache_prep=prep_abs)
            self.assertEqual(res_abs["status"], "WARN")
            self.assertEqual(res_abs["invalid_reasons"], [])
            self.assertEqual(res_abs["checks"]["cache_preparation"], "pass")
            self.assertEqual(res_abs["checks"]["pipeline_journal"], "warn")

            explicit_same_a = runner.inspect_cache_start(shared_cache, "clean-305")
            explicit_same_b = runner.inspect_cache_start(shared_cache, "clean-305")
            prep_explicit_same = {
                "A": {**explicit_same_a, "warmups": [{"run": "w-a", "target_flip": 305, "settings": dict(runner.DEFAULT_ENV)}]},
                "B": {**explicit_same_b, "warmups": [{"run": "w-b", "target_flip": 305, "settings": dict(runner.DEFAULT_ENV)}]},
            }
            res_explicit_same = runner.evaluate_fairness(runs, cache_prep=prep_explicit_same)
            self.assertEqual(res_explicit_same["status"], "WARN")
            self.assertEqual(res_explicit_same["invalid_reasons"], [])
            self.assertEqual(res_explicit_same["checks"]["cache_preparation"], "pass")
            self.assertEqual(res_explicit_same["checks"]["pipeline_journal"], "warn")

            explicit_diff_a = runner.inspect_cache_start(shared_cache, "prep-1")
            explicit_diff_b = runner.inspect_cache_start(shared_cache, "prep-2")
            prep_explicit_diff = {
                "A": {**explicit_diff_a, "warmups": [{"run": "w-a", "target_flip": 305, "settings": dict(runner.DEFAULT_ENV)}]},
                "B": {**explicit_diff_b, "warmups": [{"run": "w-b", "target_flip": 305, "settings": dict(runner.DEFAULT_ENV)}]},
            }
            res_explicit_diff = runner.evaluate_fairness(runs, cache_prep=prep_explicit_diff)
            self.assertEqual(res_explicit_diff["status"], "INVALID")
            self.assertEqual(res_explicit_diff["checks"]["cache_preparation"], "invalid")

    def test_case2_same_key_growing_counts_invalid_and_snapshot_keeps_runs_valid(self):
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            key = "46b8ae1c1a1f8721"
            prep = self.make_prep()
            growing_runs = [
                self.make_run("A", "g-a-1", cache_key=key, pipelines=1558, modules=1400),
                self.make_run("B", "g-b-1", cache_key=key, pipelines=1561, modules=1403),
                self.make_run("A", "g-a-2", cache_key=key, pipelines=1580, modules=1420),
                self.make_run("B", "g-b-2", cache_key=key, pipelines=1597, modules=1435),
            ]
            bad = runner.evaluate_fairness(growing_runs, cache_prep=prep)
            self.assertEqual(bad["status"], "INVALID")
            self.assertEqual(bad["checks"]["pipeline_journal"], "invalid")

            orig_cache = root / "orig-cache"
            journal_rel = Path(key) / "pipelines.journal"
            self._write_fake_pipeline_journal(orig_cache / journal_rel, 1558, 1400)
            orig_bytes = (orig_cache / journal_rel).read_bytes()
            out_root = root / "runs"
            seen_loaded = []
            seen_dirs = []

            def fake_run(**kwargs):
                cdir = Path(kwargs["cache_dir"])
                seen_dirs.append(cdir)
                counts = runner.read_pipeline_journal_counts(cdir / journal_rel)
                seen_loaded.append((kwargs["arm"], counts["pipelines"], counts["modules"]))
                if kwargs["is_warmup"]:
                    self._write_fake_pipeline_journal(cdir / journal_rel, 1560, 1402)
                else:
                    self._write_fake_pipeline_journal(cdir / journal_rel, counts["pipelines"] + 15, counts["modules"] + 10)
                return self.make_run(
                    kwargs["arm"],
                    kwargs["run_name"],
                    cache_dir=str(cdir),
                    cache_key=key,
                    pipelines=counts["pipelines"],
                    modules=counts["modules"],
                )

            with mock.patch.object(runner, "execute_single_run", side_effect=fake_run):
                stdout = io.StringIO()
                with redirect_stdout(stdout):
                    rc = runner.main([
                        "--name", "snap",
                        "--skip-build",
                        "--game-dir", str(root),
                        "--libs-backup", str(root),
                        "--base-libs", str(root),
                        "--driver-a", str(root / "drv.prx"),
                        "--cache-dir-a", str(orig_cache),
                        "--out-root", str(out_root),
                        "--log", str(root / "exp.jsonl"),
                        "--commit", "aaa11111111",
                        "--repeats", "2",
                    ])
            self.assertEqual(rc, 0)
            self.assertEqual(seen_loaded[0], ("warmup", 1558, 1400))
            self.assertEqual(
                seen_loaded[1:],
                [("A", 1560, 1402), ("B", 1560, 1402), ("A", 1560, 1402), ("B", 1560, 1402)],
            )
            self.assertIn("### Comparison Status: VALID", stdout.getvalue())
            self.assertEqual((orig_cache / journal_rel).read_bytes(), orig_bytes)
            for seen_dir in seen_dirs:
                self.assertNotEqual(seen_dir.resolve(), orig_cache.resolve())
                self.assertFalse(seen_dir.exists())
            self.assertEqual([p.name for p in out_root.glob(".cache-work-*")], [])

    def test_fresh_copy_per_run_shared_snapshot_and_originals_unchanged(self):
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            cache_a = root / "cache-a"
            cache_b = root / "cache-b"
            key = "5555666677778888"
            self._write_fake_pipeline_journal(cache_a / key / "pipelines.journal", 100, 90)
            (cache_a / key / "shader.bin").write_bytes(b"orig-a")
            self._write_fake_pipeline_journal(cache_b / key / "pipelines.journal", 200, 180)
            (cache_b / key / "shader.bin").write_bytes(b"orig-b")

            def tree_snapshot(base):
                return {
                    str(p.relative_to(base)): p.read_bytes()
                    for p in sorted(base.rglob("*"))
                    if p.is_file()
                }

            before_a = tree_snapshot(cache_a)
            before_b = tree_snapshot(cache_b)
            out_root = root / "runs"
            observations = []

            def fake_run(**kwargs):
                cdir = Path(kwargs["cache_dir"])
                markers = sorted(p.name for p in cdir.glob("marker-*.bin"))
                observations.append((kwargs["run_name"], kwargs["arm"], cdir, markers))
                (cdir / f"marker-{kwargs['run_name']}.bin").write_bytes(b"dirty")
                if not kwargs["is_warmup"]:
                    (cdir / key / "shader.bin").write_bytes(b"overwritten")
                return self.make_run(
                    kwargs["arm"],
                    kwargs["run_name"],
                    cache_dir=str(cdir),
                    cache_key=key,
                    pipelines=100,
                    modules=90,
                )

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
            ):
                stdout = io.StringIO()
                with redirect_stdout(stdout):
                    rc = runner.main([
                        "--name", "iso",
                        "--skip-build",
                        "--game-dir", str(root),
                        "--libs-backup", str(root),
                        "--base-libs", str(root),
                        "--driver-a", str(root / "drv-a.prx"),
                        "--driver-b", str(root / "drv-b.prx"),
                        "--cache-dir-a", str(cache_a),
                        "--cache-dir-b", str(cache_b),
                        "--out-root", str(out_root),
                        "--log", str(root / "exp.jsonl"),
                        "--commit", "aaa11111111",
                        "--commit-b", "bbb22222222",
                        "--repeats", "2",
                        "--sample-runs",
                    ])
            self.assertEqual(rc, 0)
            after_warmups = observations[2:]
            self.assertEqual([obs[1] for obs in after_warmups], ["A", "B", "A", "B", "sample-A", "sample-B"])
            self.assertEqual(len({obs[2] for obs in after_warmups}), 6)
            for _name, _arm, cdir, markers in after_warmups:
                self.assertEqual(markers, ["marker-iso-warmup-a.bin"])
                self.assertFalse(cdir.exists())
            self.assertEqual(tree_snapshot(cache_a), before_a)
            self.assertEqual(tree_snapshot(cache_b), before_b)
            self.assertEqual([p.name for p in out_root.glob(".cache-work-*")], [])

            work_root = root / "tool-work"
            work_root.mkdir()
            with self.assertRaisesRegex(RuntimeError, "refusing to delete"):
                runner.remove_tool_cache_dir(cache_a, work_root, [cache_a])
            self.assertTrue(cache_a.exists())

    def test_low_disk_space_stops_before_copying_or_running(self):
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            orig_cache = root / "orig-cache"
            orig_cache.mkdir()
            (orig_cache / "shader.bin").write_bytes(b"x" * (1024 * 1024))
            out_root = root / "runs"

            low_usage = mock.Mock(total=100 * 1024 * 1024, used=90 * 1024 * 1024, free=10 * 1024 * 1024)
            with mock.patch.object(runner.shutil, "disk_usage", return_value=low_usage):
                with self.assertRaisesRegex(runner.InsufficientDiskSpaceError, r"10\.0 MiB free"):
                    runner.check_free_disk_space(out_root, 5 * 1024 * 1024, min_free_bytes=20 * 1024 * 1024)

            with mock.patch.object(runner.shutil, "disk_usage", return_value=low_usage), mock.patch.object(
                runner, "execute_single_run"
            ) as mock_run:
                stderr = io.StringIO()
                with redirect_stderr(stderr):
                    rc = runner.main([
                        "--name", "lowdisk",
                        "--skip-build",
                        "--game-dir", str(root),
                        "--libs-backup", str(root),
                        "--base-libs", str(root),
                        "--driver-a", str(root / "drv.prx"),
                        "--cache-dir-a", str(orig_cache),
                        "--out-root", str(out_root),
                        "--log", str(root / "exp.jsonl"),
                        "--commit", "aaa11111111",
                        "--min-free-disk-mib", "64",
                    ])
            self.assertEqual(rc, 1)
            self.assertIn("insufficient free disk space", stderr.getvalue())
            mock_run.assert_not_called()
            self.assertTrue((orig_cache / "shader.bin").is_file())
            self.assertEqual(list(out_root.glob(".cache-work-*")) if out_root.exists() else [], [])

    def test_separate_warmup_end_to_end_keeps_per_arm_snapshots_and_warns_counts(self):
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            orig_cache = root / "orig-cache"
            key = "46b8ae1c1a1f8721"
            journal_rel = Path(key) / "pipelines.journal"
            self._write_fake_pipeline_journal(orig_cache / journal_rel, 1558, 1400)
            orig_bytes = (orig_cache / journal_rel).read_bytes()
            out_root = root / "runs"

            stderr = io.StringIO()
            with redirect_stderr(stderr):
                rc_bad = runner.main([
                    "--name", "badsep",
                    "--skip-build",
                    "--separate-warmup",
                    "--no-warmup",
                    "--game-dir", str(root),
                    "--libs-backup", str(root),
                    "--base-libs", str(root),
                    "--driver-a", str(root / "drv.prx"),
                    "--cache-dir-a", str(orig_cache),
                    "--out-root", str(out_root),
                    "--log", str(root / "bad.jsonl"),
                ])
            self.assertEqual(rc_bad, 2)
            self.assertIn("--separate-warmup cannot be combined with --no-warmup", stderr.getvalue())

            observations = []

            def fake_run(**kwargs):
                cdir = Path(kwargs["cache_dir"])
                counts = runner.read_pipeline_journal_counts(cdir / journal_rel)
                markers = sorted(p.name for p in cdir.glob("marker-*.bin"))
                observations.append((kwargs["run_name"], kwargs["arm"], counts, markers))
                if kwargs["is_warmup"]:
                    if kwargs["run_name"].endswith("-warmup-a"):
                        self._write_fake_pipeline_journal(cdir / journal_rel, 1560, 1402)
                        (cdir / "marker-a.bin").write_bytes(b"a")
                    else:
                        self._write_fake_pipeline_journal(cdir / journal_rel, 1561, 1403)
                        (cdir / "marker-b.bin").write_bytes(b"b")
                env_settings = dict(runner.DEFAULT_ENV)
                env_settings.update(kwargs["extra_env"])
                return self.make_run(
                    kwargs["arm"],
                    kwargs["run_name"],
                    cache_dir=str(cdir),
                    cache_key=key,
                    pipelines=counts["pipelines"],
                    modules=counts["modules"],
                    env_settings=env_settings,
                )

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
            ):
                stdout = io.StringIO()
                with redirect_stdout(stdout):
                    rc = runner.main([
                        "--name", "sep",
                        "--skip-build",
                        "--separate-warmup",
                        "--tested-setting", "APS5_COLD_INDIRECT_CHECK_WORDS",
                        "--env-a", "APS5_COLD_INDIRECT_CHECK_WORDS=1",
                        "--env-b", "APS5_COLD_INDIRECT_CHECK_WORDS=0",
                        "--game-dir", str(root),
                        "--libs-backup", str(root),
                        "--base-libs", str(root),
                        "--driver-a", str(root / "drv.prx"),
                        "--cache-dir-a", str(orig_cache),
                        "--out-root", str(out_root),
                        "--log", str(root / "exp.jsonl"),
                        "--commit", "aaa11111111",
                        "--repeats", "2",
                        "--sample-runs",
                    ])
            self.assertEqual(rc, 0)
            self.assertEqual(observations[0][2], {"pipelines": 1558, "modules": 1400})
            self.assertEqual(observations[1][2], {"pipelines": 1558, "modules": 1400})
            for _name, arm, counts, markers in observations[2:]:
                if arm in ("A", "sample-A"):
                    self.assertEqual(counts, {"pipelines": 1560, "modules": 1402})
                    self.assertEqual(markers, ["marker-a.bin"])
                else:
                    self.assertEqual(counts, {"pipelines": 1561, "modules": 1403})
                    self.assertEqual(markers, ["marker-b.bin"])
            self.assertEqual((orig_cache / journal_rel).read_bytes(), orig_bytes)
            self.assertEqual([p.name for p in out_root.glob(".cache-work-*")], [])
            out_text = stdout.getvalue()
            self.assertIn("### Comparison Status: WARN", out_text)
            self.assertIn("Warmup mode: separate (--separate-warmup, per-arm snapshots)", out_text)
            self.assertIn("1560/1402", out_text)
            self.assertIn("1561/1403", out_text)

    def test_separate_warmup_rejects_untested_diff_same_arm_drift_and_different_starts(self):
        key = "46b8ae1c1a1f8721"
        env_a = dict(runner.DEFAULT_ENV)
        env_a["APS5_COLD_INDIRECT_CHECK_WORDS"] = "1"
        env_b = dict(runner.DEFAULT_ENV)
        env_b["APS5_COLD_INDIRECT_CHECK_WORDS"] = "0"

        def make_sep_prep(start_a="D:\\cache", start_b="D:\\cache", warm_env_a=None, warm_env_b=None):
            return {
                "A": {
                    "starting": "existing",
                    "starting_folder": start_a,
                    "warmup_mode": "separate",
                    "snapshot_id": "snapshot-a",
                    "warmups": [{"run": "w-a", "target_flip": 305, "settings": dict(env_a if warm_env_a is None else warm_env_a)}],
                },
                "B": {
                    "starting": "existing",
                    "starting_folder": start_b,
                    "warmup_mode": "separate",
                    "snapshot_id": "snapshot-b",
                    "warmups": [{"run": "w-b", "target_flip": 305, "settings": dict(env_b if warm_env_b is None else warm_env_b)}],
                },
            }

        runs = [
            self.make_run("A", "s-a-1", cache_key=key, pipelines=1560, modules=1402, env_settings=env_a),
            self.make_run("B", "s-b-1", cache_key=key, pipelines=1561, modules=1403, env_settings=env_b),
            self.make_run("A", "s-a-2", cache_key=key, pipelines=1560, modules=1402, env_settings=env_a),
            self.make_run("B", "s-b-2", cache_key=key, pipelines=1561, modules=1403, env_settings=env_b),
        ]

        res_ok = runner.evaluate_fairness(
            runs,
            tested_settings=("APS5_COLD_INDIRECT_CHECK_WORDS",),
            cache_prep=make_sep_prep(),
            separate_warmup=True,
        )
        self.assertEqual(res_ok["status"], "WARN")
        self.assertEqual(res_ok["invalid_reasons"], [])
        self.assertEqual(res_ok["warmup_mode"], "separate")
        self.assertEqual(res_ok["checks"]["pipeline_journal"], "warn")

        res_unlisted = runner.evaluate_fairness(
            runs,
            tested_settings=(),
            cache_prep=make_sep_prep(),
            separate_warmup=True,
        )
        self.assertEqual(res_unlisted["status"], "INVALID")
        self.assertEqual(res_unlisted["checks"]["cache_preparation"], "invalid")
        self.assertTrue(any("APS5_COLD_INDIRECT_CHECK_WORDS" in r for r in res_unlisted["invalid_reasons"]))

        bad_warm_b = dict(env_b)
        bad_warm_b["APS5_HOST_IMPORT_MIB"] = "5120"
        res_bad_warm = runner.evaluate_fairness(
            runs,
            tested_settings=("APS5_COLD_INDIRECT_CHECK_WORDS",),
            cache_prep=make_sep_prep(warm_env_b=bad_warm_b),
            separate_warmup=True,
        )
        self.assertEqual(res_bad_warm["status"], "INVALID")
        self.assertTrue(any("APS5_HOST_IMPORT_MIB" in r for r in res_bad_warm["invalid_reasons"]))

        drift_runs = [
            self.make_run("A", "s-a-1", cache_key=key, pipelines=1560, modules=1402, env_settings=env_a),
            self.make_run("B", "s-b-1", cache_key=key, pipelines=1561, modules=1403, env_settings=env_b),
            self.make_run("A", "s-a-2", cache_key=key, pipelines=1560, modules=1402, env_settings=env_a),
            self.make_run("B", "s-b-2", cache_key=key, pipelines=1565, modules=1407, env_settings=env_b),
        ]
        res_drift = runner.evaluate_fairness(
            drift_runs,
            tested_settings=("APS5_COLD_INDIRECT_CHECK_WORDS",),
            cache_prep=make_sep_prep(),
            separate_warmup=True,
        )
        self.assertEqual(res_drift["status"], "INVALID")
        self.assertEqual(res_drift["checks"]["pipeline_journal"], "invalid")
        self.assertTrue(any("same arm" in r for r in res_drift["invalid_reasons"]))

        res_diff_start = runner.evaluate_fairness(
            runs,
            tested_settings=("APS5_COLD_INDIRECT_CHECK_WORDS",),
            cache_prep=make_sep_prep(start_a="D:\\cache-1", start_b="D:\\cache-2"),
            separate_warmup=True,
        )
        self.assertEqual(res_diff_start["status"], "INVALID")
        self.assertTrue(any("different existing folders" in r for r in res_diff_start["invalid_reasons"]))

    def test_shared_snapshot_warns_when_b_builds_missing_pipelines(self):
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            orig_cache = root / "orig-cache"
            key = "46b8ae1c1a1f8721"
            journal_rel = Path(key) / "pipelines.journal"
            self._write_fake_pipeline_journal(orig_cache / journal_rel, 1558, 1400)
            orig_bytes = (orig_cache / journal_rel).read_bytes()
            out_root = root / "runs"

            def fake_run(**kwargs):
                cdir = Path(kwargs["cache_dir"])
                counts = runner.read_pipeline_journal_counts(cdir / journal_rel)
                if kwargs["is_warmup"]:
                    self._write_fake_pipeline_journal(cdir / journal_rel, 1560, 1402)
                elif kwargs["arm"] == "B":
                    self._write_fake_pipeline_journal(cdir / journal_rel, 1561, 1403)
                env_settings = dict(runner.DEFAULT_ENV)
                env_settings.update(kwargs["extra_env"])
                return self.make_run(
                    kwargs["arm"],
                    kwargs["run_name"],
                    cache_dir=str(cdir),
                    cache_key=key,
                    pipelines=counts["pipelines"],
                    modules=counts["modules"],
                    env_settings=env_settings,
                )

            with mock.patch.object(runner, "execute_single_run", side_effect=fake_run):
                stdout = io.StringIO()
                with redirect_stdout(stdout):
                    rc = runner.main([
                        "--name", "shwarn",
                        "--skip-build",
                        "--tested-setting", "APS5_COLD_INDIRECT_CHECK_WORDS",
                        "--env-a", "APS5_COLD_INDIRECT_CHECK_WORDS=1",
                        "--env-b", "APS5_COLD_INDIRECT_CHECK_WORDS=0",
                        "--game-dir", str(root),
                        "--libs-backup", str(root),
                        "--base-libs", str(root),
                        "--driver-a", str(root / "drv.prx"),
                        "--cache-dir-a", str(orig_cache),
                        "--out-root", str(out_root),
                        "--log", str(root / "exp.jsonl"),
                        "--commit", "aaa11111111",
                        "--repeats", "2",
                    ])
            self.assertEqual(rc, 0)
            self.assertEqual((orig_cache / journal_rel).read_bytes(), orig_bytes)
            out_text = stdout.getvalue()
            self.assertIn("Warmup mode: shared snapshot (default)", out_text)
            self.assertIn("### Comparison Status: WARN", out_text)
            self.assertIn("arm B timing may include pipeline build time", out_text)
            self.assertIn("--separate-warmup", out_text)

        env_a = dict(runner.DEFAULT_ENV)
        env_a["APS5_COLD_INDIRECT_CHECK_WORDS"] = "1"
        env_b = dict(runner.DEFAULT_ENV)
        env_b["APS5_COLD_INDIRECT_CHECK_WORDS"] = "0"
        prep = self.make_prep(warm_env_a=env_a, warm_env_b=env_b)
        clean_runs = [
            self.make_run("A", "c-a-1", cache_key=key, env_settings=env_a, misses=0),
            self.make_run("B", "c-b-1", cache_key=key, env_settings=env_b, misses=0),
        ]
        clean_runs[0]["pipelines_built"] = 0
        clean_runs[1]["pipelines_built"] = 0
        res_clean = runner.evaluate_fairness(
            clean_runs,
            tested_settings=("APS5_COLD_INDIRECT_CHECK_WORDS",),
            cache_prep=prep,
            separate_warmup=False,
        )
        self.assertEqual(res_clean["status"], "VALID")
        self.assertNotIn("shared_snapshot_builds", res_clean["checks"])

        miss_runs = [
            self.make_run("A", "m-a-1", cache_key=key, env_settings=env_a, misses=0),
            self.make_run("B", "m-b-1", cache_key=key, env_settings=env_b, misses=2),
        ]
        res_miss = runner.evaluate_fairness(
            miss_runs,
            tested_settings=("APS5_COLD_INDIRECT_CHECK_WORDS",),
            cache_prep=prep,
            separate_warmup=False,
        )
        self.assertEqual(res_miss["status"], "WARN")
        self.assertEqual(res_miss["checks"]["shared_snapshot_builds"], "warn")
        self.assertTrue(any("--separate-warmup" in w for w in res_miss["warnings"]))

    def test_metric_window_adds_span_and_default_output_unchanged(self):
        self.assertEqual(runner.parse_metric_window("305:420"), (305, 420))
        for bad in ("305", "420:305", "-1:10", "a:b", "300:300"):
            with self.assertRaises(ValueError):
                runner.parse_metric_window(bad)

        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            game_dir = root / "game"
            (game_dir / "libs").mkdir(parents=True)
            (game_dir / "game.exe").write_bytes(b"exe")
            backup = root / "backup"
            backup.mkdir()
            base = root / "base"
            base.mkdir()
            drv = root / "drv.prx"
            drv.write_bytes(b"drv")

            @contextlib.contextmanager
            def fake_lock(*_args, **_kwargs):
                yield

            class FakeProc:
                pid = 1234

                def poll(self):
                    return 0

                returncode = 0

                def kill(self):
                    pass

                def wait(self, timeout=None):
                    return 0

            def run_once(name, metric_window=None):
                out_root = root / f"runs-{name}"

                def fake_popen(_cmd, env=None, **_kwargs):
                    tel = Path(env["APS5_VIDEOOUT_TELEMETRY_DIR"])
                    lines = []
                    for flip, us in ((180, 0), (200, 10000000), (240, 30000000), (300, 60000000), (305, 62500000), (420, 114250000)):
                        lines.append(json.dumps({"ev": "flip_complete", "n": flip, "process_us": us}))
                    (tel / "videoout.jsonl").write_text("\n".join(lines) + "\n", encoding="utf-8")
                    return FakeProc()

                with mock.patch.object(runner, "build_lock", side_effect=fake_lock), mock.patch.object(
                    runner, "check_busy_processes", return_value=[]
                ), mock.patch.object(runner, "get_free_commit_mib", return_value=16000), mock.patch.object(
                    runner, "verify_libs", return_value=([], [])
                ), mock.patch.object(runner, "stage_libs"), mock.patch.object(
                    runner, "restore_libs", return_value=([], [])
                ), mock.patch.object(runner.subprocess, "Popen", side_effect=fake_popen):
                    return runner.execute_single_run(
                        run_name=name,
                        arm="A",
                        commit="aaa11111111",
                        prs=[],
                        game_dir=game_dir,
                        libs_backup=backup,
                        base_libs=base,
                        driver_path=drv,
                        runtime_dir=None,
                        cache_dir=root / "cache",
                        out_root=out_root,
                        lock_file=None,
                        guard_mib=24576,
                        soft_limit_mib=None,
                        target_flip=425,
                        max_seconds=60,
                        shot_flips=(),
                        extra_env={},
                        metric_window=metric_window,
                    )

            default_res = run_once("default")
            self.assertEqual(set(default_res["ms_per_flip"].keys()), {"180_200", "200_240", "240_300"})
            default_txt = (Path(default_res["run_dir"]) / "result.txt").read_text(encoding="utf-8")
            self.assertNotIn("305-420", default_txt)

            extra_res = run_once("extra", metric_window=(305, 420))
            self.assertEqual(set(extra_res["ms_per_flip"].keys()), {"180_200", "200_240", "240_300", "305_420"})
            self.assertAlmostEqual(extra_res["ms_per_flip"]["305_420"], 450.0, places=1)
            extra_txt = (Path(extra_res["run_dir"]) / "result.txt").read_text(encoding="utf-8")
            self.assertIn("305-420 450.0", extra_txt)


if __name__ == "__main__":
    unittest.main()
