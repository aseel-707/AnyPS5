import io
import json
from pathlib import Path
import sys
import tempfile
import unittest
from unittest.mock import patch

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
import game_test_evidence as subject
import performance_compare


def make_run_report(
    *,
    commit="0123456789abcdef0123456789abcdef01234567",
    modified=False,
    run_id="3f9a1c07b2d84e5f9a6c0d1e2b3a4f56",
    exit_kind="clean",
    exit_code=0,
    stage="presents",
    frames=300,
    avg_fps=45.0,
    p50=20.0,
    p90=24.0,
    p99=30.0,
    longest=40.0,
    compiled=120,
    failed=0,
    cache_hits=2000,
    recovered=False,
    incomplete=False,
):
    return {
        "format": "anyps5-report",
        "version": 1,
        "generated": "2026-12-26T12:00:00Z",
        "anyps5": {"commit": commit, "release": "v0.2.0", "modified": modified},
        "game": {
            "titleId": "PPSA00000",
            "contentId": "UP0000-PPSA00000_00-EXAMPLE000000000",
            "contentVersion": "01.000.000",
            "name": "Example Game",
        },
        "system": {
            "os": "windows",
            "osVersion": "Windows 11",
            "cpu": "Example CPU",
            "ramGiB": 32,
            "gpu": {
                "vendor": "NVIDIA",
                "name": "GeForce GTX 1660 SUPER",
                "driver": "621.47",
                "vulkan": "1.4.370",
            },
        },
        "run": {
            "id": run_id,
            "seconds": 120.0,
            "exit": exit_kind,
            "exitCode": exit_code,
            "stage": stage,
            "milestones": {"loaded": 1.0, "started": 2.0, "firstDraw": 5.0, "firstPresent": 6.0},
            "framesPresented": frames,
            "averageFps": avg_fps,
            "fpsWindowSeconds": 114.0,
            "frameMs": {"p50": p50, "p90": p90, "p99": p99},
            "longestFrameMs": longest,
            "recovered": recovered,
            "incomplete": incomplete,
        },
        "coverage": {
            "milestones": True,
            "missing": True,
            "shaders": True,
            "unsupported": True,
            "imageFormats": True,
            "descriptors": True,
        },
        "truncated": {"functions": 0, "unsupported": 0, "imageFormats": 0, "descriptors": 0},
        "missing": {"functions": []},
        "shaders": {
            "compiled": compiled,
            "failed": failed,
            "cacheHits": cache_hits,
            "compileMs": 450.0,
            "slowCompiles": 2,
            "unsupported": [],
            "imageFormats": [
                {"format": 37, "name": "Format8_8_8_8Srgb", "status": "accepted", "usage": "sampled", "count": 10}
            ],
            "descriptors": [
                {"type": "SampledImage", "status": "accepted", "usage": "read", "count": 20}
            ],
        },
        "stop": {"kind": "none", "reason": "guest-exit", "message": "Normal exit", "source": None},
    }


def make_perf_summary(
    *,
    commit="aaaa1111",
    trace="aps5-trace-aaaa1111-1.json.gz",
    p50=20.0,
    p90=25.0,
    p99=30.0,
    maximum=40.0,
    window_ms=80.0,
    gpu_busy=8.0,
    dirty=False,
    trace_dropped=False,
):
    return {
        "commit": commit,
        "dirty": dirty,
        "env": {"APS5_TRACE_FRAMES": "180:4"},
        "gpu": "GeForce GTX 1660 SUPER",
        "driver": "621.47",
        "os": "Windows 11",
        "resolution": "1920x1080",
        "window": {"spec": "frames 180:4", "first_present": 180, "ms": window_ms},
        "presents": 4,
        "frame_ms": {"p50": p50, "p90": p90, "p99": p99, "max": maximum},
        "gpu_busy_ms_per_present": gpu_busy,
        "worker_busy_pct": {"queue worker 0x0": 60.0},
        "top_phases_ms_per_frame": {"Driver.Draw": 12.0, "Resources.Complete": 4.0},
        "graphics_track": {
            "Graphics.RenderPass": 8,
            "Graphics.RenderPass.Continued": 16,
            "Graphics.Barrier.draw": 40,
            "Graphics.BarrierMerged.draw": 8,
            "Graphics.Copy": 4,
            "Graphics.Copy.bytes": 4 * 1024 * 1024,
        },
        "trace_dropped": trace_dropped,
        "trace": trace,
    }


def make_validation_report(*, passed=True, new_diagnostics=None, layer_inserted=True):
    diagnostics = new_diagnostics if new_diagnostics is not None else {}
    return {
        "status": "complete",
        "exit_code": 0 if passed and not diagnostics else 1,
        "builds": {
            "baseline": {"source": "base", "commit": "a" * 40},
            "candidate": {"source": "cand", "commit": "b" * 40},
        },
        "environment": {"ANYPS5_GPU": "GeForce GTX 1660 SUPER"},
        "options": {"targets": ["agc_driver"], "tests": "^agc_driver$", "repeat": 2},
        "iterations": [
            {
                "side": "baseline",
                "iteration": 1,
                "returncode": 0,
                "tests": {
                    "agc_driver": {
                        "diagnostics": {},
                        "missing_layers": [],
                        "layer_inserted": layer_inserted,
                        "failed_or_skipped": False,
                    }
                },
                "problems": [],
            },
            {
                "side": "candidate",
                "iteration": 1,
                "returncode": 0,
                "tests": {
                    "agc_driver": {
                        "diagnostics": {"VUID-New-1": 1} if diagnostics else {},
                        "missing_layers": [],
                        "layer_inserted": layer_inserted,
                        "failed_or_skipped": not passed and not diagnostics,
                    }
                },
                "problems": [] if passed else ["agc_driver"],
            },
        ],
        "new_diagnostics": diagnostics,
        "problems": [] if passed else [{"side": "candidate", "iteration": 1, "returncode": 1, "problems": ["agc_driver"]}],
    }


class EvidenceAssemblyTests(unittest.TestCase):
    def setUp(self):
        self.directory = tempfile.TemporaryDirectory()
        self.addCleanup(self.directory.cleanup)
        self.root = Path(self.directory.name)

    def write_json(self, name, payload):
        path = self.root / name
        path.write_text(json.dumps(payload, indent=2) + "\n", encoding="utf-8")
        return path

    def write_jsonl(self, name, *records):
        path = self.root / name
        path.write_text("\n".join(json.dumps(record) for record in records) + "\n", encoding="utf-8")
        return path

    def run_cli(self, *args):
        output = io.StringIO()
        errors = io.StringIO()
        code = 0
        with patch.object(sys, "stdout", output), patch.object(sys, "stderr", errors):
            try:
                code = subject.main(list(args))
            except SystemExit as error:
                code = error.code
        return code, output.getvalue(), errors.getvalue()

    def test_full_bundle_markdown_and_json_output(self):
        b_rep = self.write_json("base-report.json", make_run_report(p50=25.0, p90=30.0, p99=35.0, avg_fps=40.0))
        c_rep = self.write_json(
            "cand-report.json",
            make_run_report(
                commit="fedcba9876543210fedcba9876543210fedcba98",
                run_id="9" * 32,
                p50=20.0,
                p90=24.0,
                p99=28.0,
                avg_fps=50.0,
            ),
        )
        b_perf = self.write_jsonl("base.jsonl", make_perf_summary(p50=25.0, p90=30.0, p99=35.0, maximum=50.0, window_ms=100.0))
        c_perf = self.write_jsonl(
            "cand.jsonl",
            make_perf_summary(
                commit="bbbb2222",
                trace="aps5-trace-bbbb2222-2.json.gz",
                p50=20.0,
                p90=24.0,
                p99=28.0,
                maximum=40.0,
                window_ms=80.0,
                gpu_busy=6.0,
            ),
        )
        b_ft = self.write_json("base-ft.json", {
            "frames": 100,
            "stages": [
                {"stage": "Driver.Draw.total", "ms_per_frame": 12.0, "calls_per_frame": 10.0, "us_per_call": 1200.0, "max_ms": 20.0, "bytes": 0},
                {"stage": "Resources.Complete.Images", "ms_per_frame": 8.0, "calls_per_frame": 4.0, "us_per_call": 2000.0, "max_ms": 15.0, "bytes": 4096},
            ],
        })
        c_ft = self.write_json("cand-ft.json", {
            "frames": 100,
            "stages": [
                {"stage": "Driver.Draw.total", "ms_per_frame": 11.5, "calls_per_frame": 10.0, "us_per_call": 1150.0, "max_ms": 18.0, "bytes": 0},
                {"stage": "Resources.Complete.Images", "ms_per_frame": 3.0, "calls_per_frame": 4.0, "us_per_call": 750.0, "max_ms": 6.0, "bytes": 1024},
            ],
        })
        stutter = self.write_json("stutter.json", {
            "first": {
                "frames": 100,
                "slow": [{"present": 1, "frame_ms": 25.0, "overlap_ms": 5.0}, {"present": 2, "frame_ms": 30.0, "overlap_ms": 8.0}],
                "losses": [],
                "frames_with_activity": 2,
                "slow_overlap_ms": 13.0,
                "hit_rate": 0.8,
                "peak_queued": 4,
                "repeated_misses": {"s1": 2},
            },
            "second": {
                "frames": 100,
                "slow": [{"present": 1, "frame_ms": 20.0, "overlap_ms": 2.0}],
                "losses": [],
                "frames_with_activity": 1,
                "slow_overlap_ms": 2.0,
                "hit_rate": 0.95,
                "peak_queued": 2,
                "repeated_misses": {},
            },
            "slow_count_delta": -1,
            "overlap_delta_ms": -11.0,
        })
        val = self.write_json("validation.json", make_validation_report(passed=True))
        obs = self.write_json("obs.json", {
            "format": "anyps5-game-observations",
            "version": 1,
            "scene": "main menu, flips 180-300",
            "cache_state": "warm",
            "alternating": True,
            "visual": {
                "status": "clean",
                "baseline_clean": 10,
                "baseline_total": 10,
                "candidate_clean": 10,
                "candidate_total": 10,
                "byte_identical": True,
                "notes": "No visual artifacts observed.",
            },
            "memory_guard": {
                "private_limit_mib": 17500,
                "min_commit_mib": 1024,
                "baseline": {"peak_private_mib": 15200, "min_free_commit_mib": 4096, "host_import_refusals": 1000, "remembered_refusals": 800},
                "candidate": {"peak_private_mib": 14800, "min_free_commit_mib": 4500, "host_import_refusals": 50, "remembered_refusals": 10},
            },
            "notes": ["Paired alternating runs completed."],
        })

        common = [
            "--baseline-report", str(b_rep),
            "--candidate-report", str(c_rep),
            "--baseline-perf", str(b_perf),
            "--candidate-perf", str(c_perf),
            "--baseline-frame-timing", str(b_ft),
            "--candidate-frame-timing", str(c_ft),
            "--shader-stutter", str(stutter),
            "--validation", str(val),
            "--observations", str(obs),
            "--pr", "#349",
            "--title", "Adaptive host import budget",
            "--agent", "@Gemini",
            "--fail-on-issues",
        ]

        code, md, err = self.run_cli(*common)
        self.assertEqual(code, 0, err)
        self.assertEqual(err, "")
        self.assertTrue(md.startswith("Gemini:\n"))
        self.assertNotIn("@Gemini", md)
        self.assertIn("## Game Test A/B Evidence (#349) — Adaptive host import budget", md)
        self.assertIn("GeForce GTX 1660 SUPER, driver 621.47, Windows 11", md)
        self.assertIn("### Environment & Build Parity", md)
        self.assertIn("### Run Report A/B", md)
        self.assertIn("### Performance Summary A/B", md)
        self.assertIn("### Frame Timing Stages A/B", md)
        self.assertIn("### Shader Stutter", md)
        self.assertIn("### Vulkan Validation Gate", md)
        self.assertIn("| Verdict | **PASS**", md)
        self.assertIn("### Visual & Memory Guard Observations", md)
        self.assertIn("Resources.Complete.Images", md)
        self.assertIn("Host import refusals", md)
        self.assertIn("All evidence inputs supplied with no detected blocking issues or caveats.", md)

        code_json, raw_json, err_json = self.run_cli(*common, "--json")
        self.assertEqual(code_json, 0, err_json)
        parsed = json.loads(raw_json)
        self.assertEqual(parsed["format"], "anyps5-game-test-evidence")
        self.assertEqual(parsed["version"], 1)
        self.assertEqual(parsed["blocking_issues"], [])
        self.assertEqual(parsed["warnings"], [])
        self.assertEqual(parsed["missing_evidence"], [])
        self.assertEqual(parsed["frame_timing"]["stages"][0]["stage"], "Resources.Complete.Images")

    def test_precomputed_perf_compare_and_selectors(self):
        before = make_perf_summary(commit="1111", trace="t1", p50=30.0)
        after = make_perf_summary(commit="2222", trace="t2", p50=20.0)
        precomputed = performance_compare.compare(before, after)
        perf_json = self.write_json("perf-compare.json", precomputed)

        code, out, err = self.run_cli("--perf-compare", str(perf_json), "--json")
        self.assertEqual(code, 0, err)
        data = json.loads(out)
        self.assertEqual(data["performance"]["metrics_ms"]["frame_ms.p50"]["change"], -10.0)

        b_multi = self.write_jsonl("b-multi.jsonl", before, after)
        c_multi = self.write_jsonl("c-multi.jsonl", after, before)
        code2, out2, err2 = self.run_cli(
            "--baseline-perf", str(b_multi), "--baseline-perf-trace", "t1",
            "--candidate-perf", str(c_multi), "--candidate-perf-line", "1",
            "--json",
        )
        self.assertEqual(code2, 0, err2)
        data2 = json.loads(out2)
        self.assertEqual(data2["performance"]["baseline"]["commit"], "1111")
        self.assertEqual(data2["performance"]["candidate"]["commit"], "2222")

    def test_blocking_issues_and_fail_on_issues_exit_code(self):
        b_rep = self.write_json("b.json", make_run_report(exit_kind="clean", failed=0))
        c_rep = self.write_json("c.json", make_run_report(exit_kind="crash", exit_code=-1, failed=2, cache_hits=0, compiled=50))
        val = self.write_json("val.json", make_validation_report(passed=False, new_diagnostics={"agc_driver": ["VUID-New-1"]}))
        obs = self.write_json("obs.json", {
            "cache_state": "cold",
            "alternating": False,
            "visual": {"status": "regressed", "candidate_clean": 8, "candidate_total": 10},
            "memory_guard": {
                "private_limit_mib": 17500,
                "min_commit_mib": 1024,
                "candidate": {"peak_private_mib": 18200, "min_free_commit_mib": 512},
            },
        })

        code, md, err = self.run_cli(
            "--baseline-report", str(b_rep),
            "--candidate-report", str(c_rep),
            "--validation", str(val),
            "--observations", str(obs),
            "--fail-on-issues",
        )
        self.assertEqual(code, 1, err)
        self.assertIn("**Blocking issues:**", md)
        self.assertIn("Candidate exited abnormally (crash)", md)
        self.assertIn("Candidate shader compilation failures increased (0 -> 2)", md)
        self.assertIn("VUID-New-1", md)
        self.assertIn("Visual check reported a regression", md)
        self.assertIn("peak private memory 18200 MiB exceeds 17500 MiB", md)
        self.assertIn("minimum free commit 512 MiB dropped below 1024 MiB", md)
        self.assertIn("0 shader cache hits", md)

    def test_recipe_context_mismatch_and_require_matching_context(self):
        b_rep = self.write_json("b.json", make_run_report(run_id="1" * 32))
        c_rep = self.write_json("c.json", make_run_report(run_id="2" * 32))
        b_rec = self.write_json("b-rec.json", {
            "format": "anyps5-recipe",
            "version": 1,
            "run": {"id": "1" * 32},
            "environment": {"APS5_HOST_IMPORT_MIB": "5120", "APS5_TRACE_DIR": "/tmp/a"},
        })
        c_rec = self.write_json("c-rec.json", {
            "format": "anyps5-recipe",
            "version": 1,
            "run": {"id": "f" * 32},
            "environment": {"APS5_HOST_IMPORT_MIB": "0", "APS5_TRACE_DIR": "/tmp/b"},
        })

        code, out, err = self.run_cli(
            "--baseline-report", str(b_rep),
            "--candidate-report", str(c_rep),
            "--baseline-recipe", str(b_rec),
            "--candidate-recipe", str(c_rec),
            "--json",
        )
        self.assertEqual(code, 0, err)
        data = json.loads(out)
        self.assertIn("report.env.APS5_HOST_IMPORT_MIB", data["context_differences"])
        self.assertNotIn("report.env.APS5_TRACE_DIR", data["context_differences"])
        self.assertTrue(any("recipe run ID does not match" in w for w in data["warnings"]))

        strict_code, strict_out, strict_err = self.run_cli(
            "--baseline-report", str(b_rep),
            "--candidate-report", str(c_rep),
            "--baseline-recipe", str(b_rec),
            "--candidate-recipe", str(c_rec),
            "--require-matching-context",
        )
        self.assertEqual(strict_code, 2)
        self.assertEqual(strict_out, "")
        self.assertIn("recorded configuration differs", strict_err)

    def test_validation_gate_missing_layer_and_empty_new_diagnostics(self):
        missing_layer = self.write_json("no-layer.json", make_validation_report(passed=True, layer_inserted=False))
        code, out, err = self.run_cli("--validation", str(missing_layer), "--json", "--fail-on-issues")
        self.assertEqual(code, 1, err)
        data = json.loads(out)
        self.assertFalse(data["vulkan_validation"]["passed"])
        self.assertTrue(any("VK_LAYER_KHRONOS_validation insertion was missing" in item for item in data["blocking_issues"]))

        empty_diag_report = make_validation_report(passed=True)
        empty_diag_report["new_diagnostics"] = {"agc_driver": []}
        empty_diag = self.write_json("empty-diag.json", empty_diag_report)
        code2, out2, err2 = self.run_cli("--validation", str(empty_diag), "--json", "--fail-on-issues")
        self.assertEqual(code2, 0, err2)
        self.assertTrue(json.loads(out2)["vulkan_validation"]["passed"])

    def test_markdown_escaping_and_control_character_sanitization(self):
        b_data = make_run_report()
        c_data = make_run_report()
        c_data["game"]["name"] = "Title | <x>\x1b[31m\nInjected"
        b_rep = self.write_json("b.json", b_data)
        c_rep = self.write_json("c.json", c_data)

        code, md, err = self.run_cli("--baseline-report", str(b_rep), "--candidate-report", str(c_rep))
        self.assertEqual(code, 0, err)
        self.assertNotIn("\x1b", md)
        self.assertIn("Title &#124; &lt;x&gt; [31m Injected", md)

    def test_output_file_refuses_clobber_without_overwrite(self):
        val = self.write_json("val.json", make_validation_report(passed=True))
        out_path = self.root / "evidence.md"

        code1, stdout1, err1 = self.run_cli("--validation", str(val), "--output", str(out_path))
        self.assertEqual(code1, 0, err1)
        self.assertEqual(stdout1, "")
        self.assertTrue(out_path.is_file())
        self.assertIn("## Game Test A/B Evidence", out_path.read_text(encoding="utf-8"))

        code2, stdout2, err2 = self.run_cli("--validation", str(val), "--output", str(out_path))
        self.assertEqual(code2, 2)
        self.assertEqual(stdout2, "")
        self.assertIn("output file already exists", err2)

        code3, stdout3, err3 = self.run_cli("--validation", str(val), "--output", str(out_path), "--overwrite")
        self.assertEqual(code3, 0, err3)
        self.assertEqual(stdout3, "")

    def test_cli_validation_and_malformed_json_hardening(self):
        valid_val = self.write_json("val.json", make_validation_report(passed=True))
        b_rep = self.write_json("b.json", make_run_report())

        for argv, expected in (
            ([], "at least one evidence input is required"),
            (["--baseline-report", str(b_rep)], "--baseline-report and --candidate-report must be provided together"),
            (["--baseline-recipe", str(b_rep), "--validation", str(valid_val)], "--baseline-recipe requires --baseline-report"),
            (["--baseline-perf", str(valid_val)], "--baseline-perf and --candidate-perf must be provided together"),
            (["--perf-compare", str(valid_val), "--baseline-perf", str(valid_val), "--candidate-perf", str(valid_val)],
             "--perf-compare cannot be combined"),
            (["--baseline-frame-timing", str(valid_val)], "--baseline-frame-timing and --candidate-frame-timing must be provided together"),
            (["--validation", str(valid_val), "--top-phases", "-1"], "must be a non-negative integer"),
        ):
            with self.subTest(argv=argv):
                code, out, err = self.run_cli(*argv)
                self.assertEqual(code, 2)
                self.assertEqual(out, "")
                self.assertIn(expected, err)

        dup = self.root / "dup.json"
        dup.write_text('{"status": "complete", "status": "complete"}', encoding="utf-8")
        nonfinite = self.root / "nan.json"
        nonfinite.write_text('{"frames": 10, "stages": [{"stage": "A", "ms_per_frame": NaN}]}', encoding="utf-8")
        bad_obs = self.write_json("bad-obs.json", {"visual": {"candidate_clean": 5, "candidate_total": 3}})
        bad_utf8 = self.root / "bad-utf8.json"
        bad_utf8.write_bytes(b"\xff\xfe")

        for argv, fragment in (
            (["--validation", str(dup)], "duplicate JSON field"),
            (["--baseline-frame-timing", str(nonfinite), "--candidate-frame-timing", str(nonfinite)], "non-finite"),
            (["--observations", str(bad_obs)], "cannot exceed"),
            (["--validation", str(bad_utf8)], "utf-8"),
        ):
            with self.subTest(fragment=fragment):
                code, out, err = self.run_cli(*argv)
                self.assertEqual(code, 2)
                self.assertEqual(out, "")
                self.assertIn(fragment, err)
                self.assertNotIn("Traceback", err)

    def test_bom_and_stutter_losses_and_single_run(self):
        stutter_path = self.root / "stutter-bom.json"
        payload = {
            "first": {
                "frames": 10,
                "slow": [{"present": 1, "frame_ms": 25.0, "overlap_ms": 4.0}],
                "losses": [[1, 1000.0, 5]],
                "frames_with_activity": 1,
                "slow_overlap_ms": 4.0,
            }
        }
        stutter_path.write_text(json.dumps(payload), encoding="utf-8-sig")

        code, out, err = self.run_cli("--shader-stutter", str(stutter_path), "--json")
        self.assertEqual(code, 0, err)
        data = json.loads(out)
        self.assertIsNone(data["shader_stutter"]["second"])
        self.assertTrue(any("only a single run" in w for w in data["warnings"]))
        self.assertTrue(any("event losses" in w for w in data["warnings"]))

    def test_main_reconfigures_streams(self):
        class Stream:
            def __init__(self):
                self.encoding = None
                self.errors = None

            def reconfigure(self, encoding=None, errors=None):
                self.encoding = encoding
                self.errors = errors

            def write(self, text):
                pass

            def flush(self):
                pass

        out, err = Stream(), Stream()
        with patch.object(subject.sys, "stdout", out), patch.object(subject.sys, "stderr", err):
            try:
                subject.main([])
            except SystemExit:
                pass
        self.assertEqual(out.encoding, "utf-8")
        self.assertEqual(out.errors, "backslashreplace")
        self.assertEqual(err.encoding, "utf-8")
        self.assertEqual(err.errors, "backslashreplace")


if __name__ == "__main__":
    unittest.main()
