import contextlib
import gzip
import io
import json
from pathlib import Path
import sys
import tempfile
import unittest

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
import trace_digest
import trace_health


def complete(tid, name, ts, dur, args=None):
    event = {"name": name, "ph": "X", "ts": ts, "dur": dur, "pid": 7, "tid": tid}
    if args is not None:
        event["args"] = args
    return event


def present(ts, number, tid=2):
    return {"name": "present", "ph": "i", "ts": ts, "pid": 7, "tid": tid, "s": "g", "args": {"present": number}}


def thread_meta(tid, name):
    return {"name": "thread_name", "ph": "M", "ts": 0, "pid": 7, "tid": tid, "args": {"name": name}}


def timing_line(at_ms, metrics):
    fields = " ".join(f"{name}={value}" for name, value in metrics)
    return f"[FrameTiming] frame=1 submissions=1:2 flip_complete_at_ms={at_ms:.3f} metrics=inclusive(count,sum_ms,max_ms[,bytes]) {fields}\n"


def sample_run_report(
    *,
    exit_kind="clean",
    stage="presents",
    stop_kind="none",
    stop_reason="guest-exit",
    stop_message="The game exited normally.",
    frames=600,
    average_fps=60.0,
    frame_ms=None,
    longest_frame_ms=None,
    compiled=100,
    failed=0,
    cache_hits=900,
    compile_ms=None,
    slow_compiles=None,
    recovered=False,
    incomplete=False,
):
    shaders = {
        "compiled": compiled,
        "failed": failed,
        "cacheHits": cache_hits,
        "unsupported": [],
        "imageFormats": [],
        "descriptors": [],
    }
    if compile_ms is not None:
        shaders["compileMs"] = compile_ms
    if slow_compiles is not None:
        shaders["slowCompiles"] = slow_compiles

    run = {
        "id": "3f9a1c07b2d84e5f9a6c0d1e2b3a4f56",
        "seconds": 30.0,
        "exit": exit_kind,
        "exitCode": None if recovered else (0 if exit_kind == "clean" else 134),
        "stage": stage,
        "milestones": {"loaded": 0.5, "started": 0.8, "firstDraw": 1.2, "firstPresent": 1.5}
        if stage == "presents"
        else {"loaded": 0.5, "started": 0.8, "firstDraw": 1.2},
        "framesPresented": frames,
        "averageFps": average_fps if frames > 1 else None,
        "fpsWindowSeconds": 28.5 if frames > 1 else None,
        "recovered": recovered,
        "incomplete": incomplete,
    }
    if frame_ms is not None:
        run["frameMs"] = frame_ms
    if longest_frame_ms is not None:
        run["longestFrameMs"] = longest_frame_ms

    return {
        "format": "anyps5-report",
        "version": 1,
        "generated": "2026-10-29T12:00:00Z",
        "anyps5": {
            "commit": "40f2a9c3d1b7e5864a0c9d2e7f13b5a8c6d49e01",
            "release": "v0.1.3",
            "modified": False,
        },
        "game": {
            "titleId": "PPSA12345",
            "contentId": "UP9000-PPSA12345_00-EXAMPLE00000000A",
            "contentVersion": "01.000.000",
            "name": "Example Game",
        },
        "system": {
            "os": "windows",
            "osVersion": "Windows 11",
            "cpu": "AMD Ryzen 7",
            "ramGiB": 32,
            "gpu": {
                "vendor": "AMD",
                "name": "Radeon RX 6800",
                "driver": "24.10.1",
                "vulkan": "1.3.289",
            },
        },
        "run": run,
        "coverage": {
            "milestones": True,
            "missing": True,
            "shaders": True,
            "unsupported": True,
            "imageFormats": True,
            "descriptors": True,
        },
        "truncated": {
            "functions": 0,
            "unsupported": 0,
            "imageFormats": 0,
            "descriptors": 0,
        },
        "missing": {"functions": []},
        "shaders": shaders,
        "stop": {
            "kind": stop_kind,
            "reason": stop_reason,
            "message": stop_message,
            "source": None,
        },
    }


def sample_interval(
    start_s,
    end_s,
    *,
    presents=60,
    p50=16.0,
    p90=16.5,
    p99=16.6,
    max_ms=16.7,
    gpu_busy=8.0,
    trace_dropped=False,
    commit="abc123",
    gpu_write_waits_pp=None,
    transfer_bytes=None,
    device_allocations=None,
):
    record = {
        "commit": commit,
        "dirty": False,
        "env": {},
        "gpu": "GPU",
        "driver": "Driver 1",
        "os": "Windows",
        "resolution": "1920x1080",
        "interval_start_s": start_s,
        "interval_end_s": end_s,
        "presents": presents,
        "frame_ms": {"p50": p50, "p90": p90, "p99": p99, "max": max_ms},
        "gpu_busy_ms_per_present": gpu_busy,
        "worker_busy_pct": {"queue worker 0x0": 40.0},
        "top_phases_ms_per_frame": {"Driver.Packet": 4.0},
        "trace_dropped": trace_dropped,
    }
    if gpu_write_waits_pp is not None:
        record["gpu_write_waits_per_present"] = gpu_write_waits_pp
    if transfer_bytes is not None:
        record["transfer_bytes"] = transfer_bytes
    if device_allocations is not None:
        record["device_allocations"] = device_allocations
    return record


class TraceHealthCoreTests(unittest.TestCase):
    def test_healthy_trace_scores_100_with_no_anomalies(self):
        events = [
            thread_meta(1, "queue worker 0x0"),
            thread_meta(2, "presenter"),
            thread_meta(3, "gpu"),
        ]
        for frame_index in range(10):
            ts = frame_index * 16000
            events.append(present(ts, 100 + frame_index))
            events.append(complete(1, "Driver.Packet", ts + 500, 4000, {"batch": frame_index + 1}))
            events.append(complete(3, "batch", ts + 5000, 5000, {"batch": frame_index + 1}))
        events.append({"name": "present window end", "ph": "i", "ts": 160000, "pid": 7, "tid": 2, "s": "g"})

        result = trace_health.analyze_artifacts(trace=trace_digest.Trace(events), budget_ms=16.667, top=10)
        self.assertEqual(result["schema_version"], 1)
        self.assertEqual(result["format"], "anyps5-trace-health")
        self.assertEqual(result["health"]["status"], "healthy")
        self.assertEqual(result["health"]["score"], 100)
        self.assertEqual(result["anomalies"], [])
        self.assertEqual(result["top_bottlenecks"], [])
        stats = result["metrics"]["trace"]["frame_stats"]
        self.assertEqual(stats["p50_ms"], 16.0)
        self.assertEqual(stats["p95_ms"], 16.0)
        self.assertEqual(stats["p99_ms"], 16.0)
        self.assertAlmostEqual(stats["average_fps"], 62.5, places=1)

    def test_detects_hitches_waits_batch_gaps_shader_bursts_and_memory_slices(self):
        events = [
            thread_meta(1, "queue worker 0x0"),
            thread_meta(2, "presenter"),
            thread_meta(3, "gpu"),
            present(0, 1),
            present(16000, 2),
            present(76000, 3),
            present(126000, 4),
            present(142000, 5),
            {"name": "present window end", "ph": "i", "ts": 158000, "pid": 7, "tid": 2, "s": "g"},
            complete(1, "Driver.Packet.shader_compile_and_link", 17000, 18000),
            complete(1, "Vulkan.GraphicsPipeline.create", 36000, 14000),
            complete(1, "Shader.PrepareArtifact", 51000, 6000),
            complete(2, "Driver.Present.inflight_wait", 18000, 45000),
            complete(1, "StorageImage.Flush", 77000, 18000),
            complete(1, "Driver.Packet.memory_wait", 96000, 14000),
            complete(1, "Recorder.Batch.submit", 1000, 2000, {"batch": 10}),
            complete(3, "batch", 35000, 4000, {"batch": 10}),
        ]

        result = trace_health.analyze_artifacts(trace=trace_digest.Trace(events), budget_ms=16.667, top=10)
        ids = {item["id"] for item in result["anomalies"]}
        self.assertIn("frame_pacing.p99_spike", ids)
        self.assertIn("frame_pacing.hitch_runs", ids)
        self.assertIn("queue_stall.long_wait", ids)
        self.assertIn("queue_stall.cpu_gpu_batch_gap", ids)
        self.assertIn("shader_burst.trace_compile_burst", ids)
        self.assertIn("memory_pressure.trace_storage_memory_slices", ids)
        self.assertEqual(result["health"]["status"], "critical")
        self.assertLess(result["health"]["score"], 55)
        self.assertEqual([item["rank"] for item in result["top_bottlenecks"]], list(range(1, len(result["top_bottlenecks"]) + 1)))

        shader_summary = result["metrics"]["trace"]["shader_summary"]
        self.assertEqual(shader_summary["events"], 3)
        self.assertEqual(shader_summary["by_phase_ms"]["compile"], 18.0)
        self.assertEqual(shader_summary["by_phase_ms"]["create"], 14.0)
        self.assertEqual(shader_summary["by_phase_ms"]["prepare"], 6.0)

    def test_detects_p95_spike_without_p99_trigger_when_moderate(self):
        events = [thread_meta(1, "worker"), thread_meta(2, "presenter")]
        ts = 0
        for index in range(20):
            events.append(present(ts, index))
            ts += 22000 if index >= 18 else 15000
        events.append({"name": "present window end", "ph": "i", "ts": ts, "pid": 7, "tid": 2, "s": "g"})

        result = trace_health.analyze_artifacts(trace=trace_digest.Trace(events), budget_ms=16.667, top=10)
        ids = {item["id"] for item in result["anomalies"]}
        self.assertIn("frame_pacing.p95_spike", ids)
        self.assertNotIn("frame_pacing.p99_spike", ids)

    def test_handles_zero_frame_trace_and_buffer_loss_gracefully(self):
        events = [
            thread_meta(1, "queue worker 0x0"),
            complete(1, "Driver.Packet.memory_wait", 1000, 30000),
            {"name": "trace buffer full", "ph": "i", "ts": 31000, "pid": 7, "tid": 1, "args": {"events_lost": 2500}},
        ]
        result = trace_health.analyze_artifacts(trace=trace_digest.Trace(events), budget_ms=16.667, top=10)
        ids = {item["id"] for item in result["anomalies"]}
        self.assertIn("data_quality.trace_event_loss", ids)
        self.assertIn("queue_stall.long_wait", ids)
        self.assertTrue(result["health"]["incomplete_evidence"])
        self.assertTrue(any("no positive frame intervals" in w for w in result["warnings"]))

    def test_summary_record_detects_capsync_submits_transfers_and_allocations(self):
        summary = {
            "commit": "abc",
            "dirty": False,
            "env": {},
            "gpu": "GPU",
            "driver": "Driver 1",
            "os": "Windows",
            "resolution": "1920x1080",
            "window": {"spec": "frames 1:10", "first_present": 1, "ms": 200.0},
            "presents": 10,
            "frame_ms": {"p50": 16.0, "p90": 22.0, "p99": 45.0, "max": 60.0},
            "gpu_busy_ms_per_present": 12.0,
            "worker_busy_pct": {"queue worker 0x0": 60.0},
            "top_phases_ms_per_frame": {"Driver.Packet": 10.0},
            "trace_dropped": False,
            "gpu_write_waits_per_present": {"count": 14.0, "ms": 8.5},
            "submits_per_present": {"total": 44.0, "guest_wait": 10.0, "label_deadline": 4.0},
            "transfer_bytes": {
                "storage_image_write_back": 600 * trace_health.MIB,
                "resident_mirror_readback": 200 * trace_health.MIB,
                "total": 800 * trace_health.MIB,
            },
            "device_allocations_per_present": {
                "buffer_pool": {"allocations": 60.0, "allocated_bytes": 70.0 * trace_health.MIB, "frees": 50.0, "freed_bytes": 60.0 * trace_health.MIB},
            },
            "device_allocations": {
                "buffer_pool": {"allocations": 600, "allocated_bytes": 700 * trace_health.MIB, "frees": 400, "freed_bytes": 500 * trace_health.MIB},
            },
            "graphics_track": {
                "Graphics.RenderPass": 200,
                "Graphics.RenderPass.Close.Barrier": 500,
                "Graphics.Barrier.Image": 2200,
                "Graphics.BarrierMerged.Image": 100,
                "Graphics.Copy": 100,
                "Graphics.Copy.bytes": 500 * trace_health.MIB,
            },
        }
        result = trace_health.analyze_artifacts(window_summaries=[summary], budget_ms=16.667, top=10)
        ids = {item["id"] for item in result["anomalies"]}
        self.assertIn("frame_pacing.summary_p99_spike", ids)
        self.assertIn("queue_stall.gpu_write_waits", ids)
        self.assertIn("queue_stall.submit_fragmentation", ids)
        self.assertIn("memory_pressure.transfer_bandwidth", ids)
        self.assertIn("memory_pressure.device_allocation_churn", ids)
        self.assertIn("memory_pressure.net_device_allocation_growth", ids)
        self.assertIn("memory_pressure.graphics_track_churn", ids)

    def test_intervals_detect_spikes_drift_drop_and_identity_change(self):
        records = [
            sample_interval(
                0.0,
                5.0,
                p99=16.5,
                max_ms=17.0,
                device_allocations={"buffer_pool": {"allocations": 20, "allocated_bytes": 30 * trace_health.MIB, "frees": 5, "freed_bytes": 2 * trace_health.MIB}},
            ),
            sample_interval(
                5.0,
                10.0,
                p99=42.0,
                max_ms=70.0,
                trace_dropped=True,
                gpu_write_waits_pp={"count": 6.0, "ms": 4.2},
                transfer_bytes={"staging_copy_back": 3000 * trace_health.MIB, "total": 3000 * trace_health.MIB},
                device_allocations={"buffer_pool": {"allocations": 20, "allocated_bytes": 30 * trace_health.MIB, "frees": 5, "freed_bytes": 2 * trace_health.MIB}},
            ),
            sample_interval(
                10.0,
                15.0,
                p99=18.0,
                max_ms=20.0,
                commit="def456",
                device_allocations={"buffer_pool": {"allocations": 20, "allocated_bytes": 30 * trace_health.MIB, "frees": 5, "freed_bytes": 2 * trace_health.MIB}},
            ),
        ]
        result = trace_health.analyze_artifacts(intervals=records, budget_ms=16.667, top=10)
        ids = {item["id"] for item in result["anomalies"]}
        self.assertIn("data_quality.interval_trace_dropped", ids)
        self.assertIn("data_quality.interval_identity_changed", ids)
        self.assertIn("frame_pacing.interval_p99_spikes", ids)
        self.assertIn("queue_stall.interval_gpu_write_waits", ids)
        self.assertIn("memory_pressure.interval_transfer_spikes", ids)
        self.assertIn("memory_pressure.interval_allocation_drift", ids)
        self.assertTrue(result["health"]["incomplete_evidence"])

    def test_run_report_anomalies_and_repo_fixtures(self):
        report = sample_run_report(
            frame_ms={"p50": 15.0, "p90": 25.0, "p99": 48.0},
            longest_frame_ms=180.0,
            compiled=200,
            failed=3,
            cache_hits=50,
            compile_ms=6500.0,
            slow_compiles=12,
            incomplete=True,
        )
        result = trace_health.analyze_artifacts(report=report, budget_ms=16.667, top=10)
        ids = {item["id"] for item in result["anomalies"]}
        self.assertIn("data_quality.incomplete_run_report", ids)
        self.assertIn("frame_pacing.report_p99_spike", ids)
        self.assertIn("frame_pacing.report_longest_frame_stall", ids)
        self.assertIn("shader_burst.report_shader_failures", ids)
        self.assertIn("shader_burst.report_slow_compiles", ids)
        self.assertIn("shader_burst.low_shader_cache_hit_rate", ids)

        repo_root = Path(__file__).resolve().parents[2]
        clean_fixture = repo_root / "docs" / "run-report-fixtures" / "stop-none.json"
        missing_fixture = repo_root / "docs" / "run-report-fixtures" / "stop-missing-function.json"
        if clean_fixture.is_file() and missing_fixture.is_file():
            clean_res = trace_health.analyze_artifacts(
                report=json.loads(clean_fixture.read_text(encoding="utf-8")),
                budget_ms=16.667,
            )
            self.assertEqual(clean_res["health"]["status"], "healthy")
            stop_res = trace_health.analyze_artifacts(
                report=json.loads(missing_fixture.read_text(encoding="utf-8")),
                budget_ms=16.667,
            )
            self.assertIn("frame_pacing.abnormal_run_stop", {item["id"] for item in stop_res["anomalies"]})

    def test_frame_timing_log_analysis_and_edge_cases(self):
        lines = [
            "unrelated stderr\n",
            timing_line(1000.0, [("Driver.Draw.total", "(10,4.000,1.000)")]),
            timing_line(
                1016.0,
                [
                    ("Driver.Present.inflight_wait", "(1,12.000,12.000)"),
                    ("Driver.Shader.compile", "(2,14.000,11.000)"),
                    ("StorageImage.Flush", "(4,5.000,2.500,67108864)"),
                ],
            ),
            timing_line(
                1068.0,
                [
                    ("Driver.Present.inflight_wait", "(1,40.000,40.000)"),
                    ("StorageImage.Flush", "(4,6.000,3.000,67108864)"),
                ],
            ),
            timing_line(1065.0, [("Driver.Draw.total", "(5,2.000,0.500)")]),
            "[FrameTiming] flip_complete_at_ms=1080.0",
        ]
        parsed = trace_health.parse_frame_timing_lines(lines)
        self.assertEqual(parsed["skipped_unterminated"], 1)
        self.assertEqual(parsed["non_monotonic_flips"], 1)

        result = trace_health.analyze_artifacts(frame_timing=parsed, budget_ms=16.667, top=10)
        ids = {item["id"] for item in result["anomalies"]}
        self.assertIn("frame_pacing.timing_log_flip_spikes", ids)
        self.assertIn("queue_stall.timing_log_wait_stage", ids)
        self.assertIn("shader_burst.timing_log_shader_stage", ids)
        self.assertIn("memory_pressure.timing_log_transfer_stages", ids)

    def test_memory_trace_detects_churn_and_ignores_reservations_for_net_growth(self):
        lines = ["[memory] reserve 0x100000000+0x400000000\n"]
        for index in range(20):
            lines.append(f"[memory] map direct 0x200000000+0x4000000 phys=0x{index * 0x4000000:x}\n")
            lines.append("[memory] protect 0x200000000+0x4000000 prot=rw\n")
        events = list(trace_health.memory_trace_address.iter_events(lines))
        result = trace_health.analyze_artifacts(memory_events=events, top=5)
        ids = {item["id"] for item in result["anomalies"]}
        self.assertIn("memory_pressure.mapping_churn", ids)
        self.assertIn("memory_pressure.net_guest_mapping_growth", ids)
        self.assertGreaterEqual(result["metrics"]["memory_trace"]["reserved_mib"], 16384.0)

        reserve_only = list(trace_health.memory_trace_address.iter_events(["[memory] reserve 0x100000000+0x400000000\n"]))
        reserve_res = trace_health.analyze_artifacts(memory_events=reserve_only, top=5)
        self.assertEqual(reserve_res["anomalies"], [])

    def test_determinism_top_zero_and_markdown_escaping(self):
        events = [
            thread_meta(1, "worker|<a>*"),
            thread_meta(2, "presenter"),
            present(0, 1),
            present(55000, 2),
            {"name": "present window end", "ph": "i", "ts": 70000, "pid": 7, "tid": 2, "s": "g"},
            complete(1, "StorageImage.Flush|<bad>", 1000, 25000),
            complete(1, "Driver.Present.inflight_wait", 27000, 20000),
        ]
        first = trace_health.analyze_artifacts(trace=trace_digest.Trace(events), budget_ms=16.667, top=10)
        second = trace_health.analyze_artifacts(trace=trace_digest.Trace(events), budget_ms=16.667, top=10)
        self.assertEqual(json.dumps(first, sort_keys=True), json.dumps(second, sort_keys=True))
        md_first = trace_health.render_markdown(first)
        md_second = trace_health.render_markdown(second)
        self.assertEqual(md_first, md_second)
        self.assertIn("&lt;bad&gt;", md_first)
        self.assertNotIn("<bad>", md_first)

        zero_top = trace_health.analyze_artifacts(trace=trace_digest.Trace(events), budget_ms=16.667, top=0)
        self.assertEqual(zero_top["top_bottlenecks"], [])
        self.assertEqual(zero_top["bottlenecks_omitted"], len(zero_top["anomalies"]))
        self.assertGreater(zero_top["bottlenecks_omitted"], 0)


class TraceHealthCliTests(unittest.TestCase):
    def test_cli_directory_discovery_json_markdown_output_and_fail_on(self):
        events = [
            thread_meta(1, "queue worker 0x0"),
            thread_meta(2, "presenter"),
            present(0, 1),
            present(65000, 2),
            {"name": "present window end", "ph": "i", "ts": 80000, "pid": 7, "tid": 2, "s": "g"},
            complete(1, "Driver.Packet.shader_compile", 1000, 35000),
        ]
        report = sample_run_report(frame_ms={"p50": 16.0, "p90": 20.0, "p99": 45.0})

        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            trace_path = root / "aps5-trace-abc-1.json.gz"
            with gzip.open(trace_path, "wt", encoding="utf-8") as handle:
                json.dump(events, handle)
            (root / "anyps5-report.json").write_text(json.dumps(report), encoding="utf-8")
            (root / "frame-timing.log").write_text(
                timing_line(1000.0, [("Driver.Draw.total", "(10,4.000,1.000)")])
                + timing_line(1016.0, [("Driver.Draw.total", "(10,4.000,1.000)")]),
                encoding="utf-8",
            )

            out_json = io.StringIO()
            with contextlib.redirect_stdout(out_json):
                code = trace_health.main([str(root), "--json"])
            self.assertEqual(code, 0)
            payload = json.loads(out_json.getvalue())
            self.assertIn("trace", payload["metrics"])
            self.assertIn("run_report", payload["metrics"])
            self.assertIn("frame_timing", payload["metrics"])

            out_file = root / "health-report.md"
            code = trace_health.main([str(root), "--format", "markdown", "-o", str(out_file), "--fail-on", "high"])
            self.assertEqual(code, 1)
            text = out_file.read_text(encoding="utf-8")
            self.assertIn("# AnyPS5 Trace & Frame Health Report", text)
            self.assertIn("## Top Ranked Bottlenecks", text)

            err = io.StringIO()
            with contextlib.redirect_stderr(err):
                overwrite_code = trace_health.main([str(trace_path), "-o", str(trace_path)])
            self.assertEqual(overwrite_code, 2)
            self.assertIn("must not overwrite input artifact", err.getvalue())

    def test_cli_validation_errors(self):
        for bad_args in (
            [],
            ["--budget-ms", "0"],
            ["--budget-ms", "nan"],
            ["--top", "-1"],
        ):
            with self.subTest(bad_args=bad_args):
                with contextlib.redirect_stderr(io.StringIO()), self.assertRaises(SystemExit) as ctx:
                    trace_health.main(bad_args)
                self.assertEqual(ctx.exception.code, 2)

        with tempfile.TemporaryDirectory() as directory:
            missing = Path(directory) / "missing.json.gz"
            err = io.StringIO()
            with contextlib.redirect_stderr(err):
                code = trace_health.main([str(missing)])
            self.assertEqual(code, 2)
            self.assertIn("input not found", err.getvalue())

            report_path = Path(directory) / "anyps5-report.json"
            report_path.write_text(json.dumps(sample_run_report()), encoding="utf-8")
            err = io.StringIO()
            with contextlib.redirect_stderr(err):
                code = trace_health.main([str(report_path), "--thread", "presenter"])
            self.assertEqual(code, 2)
            self.assertIn("--thread requires an event trace", err.getvalue())


if __name__ == "__main__":
    unittest.main()
