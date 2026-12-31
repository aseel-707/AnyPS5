import gzip
import json
import os
import subprocess
import sys
import tempfile
import unittest
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
import trace_diff


def complete(tid, name, ts, dur):
    return {"name": name, "ph": "X", "ts": ts, "dur": dur, "pid": 7, "tid": tid}


def events(draw_us, extra_thread=False):
    items = [
        {"name": "thread_name", "ph": "M", "ts": 0, "pid": 7, "tid": 1, "args": {"name": "queue worker 0x0"}},
        {"name": "thread_name", "ph": "M", "ts": 0, "pid": 7, "tid": 2, "args": {"name": "presenter"}},
        complete(1, "Driver.Packet", 0, draw_us),
        complete(2, "Driver.Present", 0, 2000),
        {"name": "present", "ph": "i", "ts": 0, "pid": 7, "tid": 2, "s": "g", "args": {"present": 600}},
        {"name": "present", "ph": "i", "ts": 20000, "pid": 7, "tid": 2, "s": "g", "args": {"present": 601}},
    ]
    if extra_thread:
        items.insert(2, {"name": "thread_name", "ph": "M", "ts": 0, "pid": 7, "tid": 3, "args": {"name": "gpu"}})
        items.append(complete(3, "Vulkan.Submit", 0, 1000))
    return items


def with_duplicate_present(items):
    first = items[-2]
    duplicate = {**first, "args": {"present": first["args"]["present"] - 1}}
    return [*items[:-2], duplicate, *items[-2:]]


def stepped(overrides):
    items = [
        {"name": "thread_name", "ph": "M", "ts": 0, "pid": 7, "tid": 1, "args": {"name": "queue worker 0x0"}},
        {"name": "thread_name", "ph": "M", "ts": 0, "pid": 7, "tid": 2, "args": {"name": "presenter"}},
        {"name": "present", "ph": "i", "ts": 0, "pid": 7, "tid": 2, "s": "g", "args": {"present": 600}},
        {"name": "present", "ph": "i", "ts": 100000, "pid": 7, "tid": 2, "s": "g", "args": {"present": 601}},
    ]
    ts = 0
    for index in range(11):
        dur_us = round(overrides.get(index, 10.0 - 0.5 * index) * 1000)
        items.append(complete(1, f"S{index:02d}", ts, dur_us))
        ts += dur_us
    return items


def write_trace(directory, name, items):
    path = Path(directory) / name
    with gzip.open(path, "wt", encoding="utf-8") as handle:
        json.dump({"traceEvents": items}, handle)
    return path


class DiffTests(unittest.TestCase):
    def test_coverage_counts_threads_that_share_a_name_separately(self):
        items = events(10000)
        a = write_trace(self.tmp.name, "a.json.gz", items)
        b = write_trace(self.tmp.name, "b.json.gz", items + [dict(items[0], tid=3), complete(3, "Driver.Packet", 0, 4000)])
        result = trace_diff.compare(a, b, coverage=True)

        self.assertEqual(result["coverage"]["a"]["threads"], 2)
        self.assertEqual(result["coverage"]["b"]["threads"], 3)
        self.assertEqual(result["coverage"]["delta"]["untraced_ms_per_frame"], 16.0)

    def test_selects_through_the_recorded_capture_end(self):
        items = events(10000)
        items.extend([complete(1, "Driver.Final", 25000, 1000),
                      {"name": "present window end", "ph": "i", "ts": 32000, "pid": 7, "tid": 2, "s": "g"}])
        a = write_trace(self.tmp.name, "a.json.gz", items)
        b = write_trace(self.tmp.name, "b.json.gz", items)
        result = trace_diff.compare(a, b, a_frames=(0, 1), b_frames=(1, 1))

        self.assertEqual(result["frames"], {"a": 1, "b": 1})
        self.assertEqual(result["windows"]["a"]["end_ms"], 20.0)
        self.assertEqual(result["windows"]["b"]["end_ms"], 32.0)
        final = next(row for row in result["slices"] if row["name"] == "Driver.Final")
        self.assertEqual((final["a_ms_per_frame"], final["b_ms_per_frame"]), (0.0, 1.0))

    def setUp(self):
        self.tmp = tempfile.TemporaryDirectory()
        self.addCleanup(self.tmp.cleanup)

    def diff(self, a_items, b_items):
        a = write_trace(self.tmp.name, "a.json.gz", a_items)
        b = write_trace(self.tmp.name, "b.json.gz", b_items)
        return trace_diff.compare(a, b, top=10)

    def test_markdown_escapes_thread_and_slice_names_without_changing_comparison(self):
        items = events(10000)
        items[0]["args"]["name"] = "worker|lane\nnext"
        items[2]["name"] = "draw|pass\nnext"
        result = self.diff(items, items)

        self.assertIn("worker|lane\nnext", [row["thread"] for row in result["threads"]])
        self.assertIn("draw|pass\nnext", [row["name"] for row in result["slices"]])
        rendered = trace_diff.markdown(result)
        self.assertIn("| worker&#124;lane<br>next |", rendered)
        self.assertIn("| draw&#124;pass<br>next |", rendered)

    def test_independent_windows_match_the_digest_of_the_same_scene(self):
        a = write_trace(self.tmp.name, "a.json.gz", events(10000))
        b = Path(self.tmp.name) / "b.json"
        shifted = [dict(event, ts=event["ts"] + 30000) for event in events(10000)]
        shifted += [dict(shifted[-2], ts=0, args={"present": 599}), complete(1, "warmup", 0, 25000),
                    complete(1, "crosses boundary", 25000, 10000), complete(1, "after the scene", 51000, 1000)]
        b.write_text(json.dumps(shifted), encoding="utf-8")
        done = subprocess.run([sys.executable, trace_diff.__file__, a, b, "--a-frames", "0:1", "--b-frames", "1:1", "--json"],
                              capture_output=True, text=True)
        self.assertEqual(done.returncode, 0, done.stderr)
        result = json.loads(done.stdout)
        self.assertEqual(result["frames"], {"a": 1, "b": 1})
        self.assertEqual(result["windows"], {"a": {"start": 0, "count": 1, "start_ms": 0.0, "end_ms": 20.0},
                                              "b": {"start": 1, "count": 1, "start_ms": 30.0, "end_ms": 50.0}})
        self.assertEqual(result["event_loss"], {"a": [], "b": []})
        slices = {row["name"]: row for row in result["slices"]}
        self.assertEqual(slices["Driver.Packet"]["delta_ms_per_frame"], 0.0)
        self.assertEqual(slices["crosses boundary"]["b_ms_per_frame"], 5.0)
        self.assertNotIn("warmup", slices)
        self.assertNotIn("after the scene", slices)

    def test_window_keeps_loss_markers_and_the_recorded_prefix(self):
        a_items = events(10000)
        a_items += [dict(a_items[-1], ts=40000, args={"present": 602}),
                    {"name": "trace buffer full", "ph": "i", "ts": 21000, "tid": 1, "args": {"events_lost": 3}}]
        a = write_trace(self.tmp.name, "a.json.gz", a_items)
        b = write_trace(self.tmp.name, "b.json.gz", events(10000))
        result = trace_diff.compare(a, b, a_frames=(0, 2))
        self.assertEqual(result["frames"], {"a": 2, "b": 1})
        self.assertIsNone(result["windows"]["b"])
        self.assertEqual(result["event_loss"]["b"], [])
        loss, = result["event_loss"]["a"]
        self.assertEqual(loss["events_lost"], 3)
        self.assertEqual(loss["frames_before_full"], 1)
        self.assertEqual(loss["recorded_ms"], 20.0)
        rows = {row["name"]: row for row in result["slices"]}
        self.assertEqual(rows["Driver.Packet"]["a_ms_per_frame"], 5.0)
        rendered = trace_diff.markdown(result)
        self.assertIn("A window: 0:2 (0 to 40 ms in the capture)", rendered)
        self.assertIn("B window: whole capture", rendered)
        self.assertIn("3 events lost", rendered)

    def test_whole_captures_keep_loss_markers_and_warn_for_either_side(self):
        for a_lost, b_lost in ((3, 0), (0, 300), (3, 300)):
            with self.subTest(a_lost=a_lost, b_lost=b_lost):
                captures = []
                for draw_us, lost in ((10000, a_lost), (5000, b_lost)):
                    items = events(draw_us)
                    if lost:
                        items.append({"name": "trace buffer full", "ph": "i", "ts": 5000,
                                      "tid": 1, "args": {"events_lost": lost}})
                    captures.append(items)
                result = self.diff(*captures)
                self.assertNotIn("windows", result)
                rendered = trace_diff.markdown(result)
                for side, lost in (("a", a_lost), ("b", b_lost)):
                    self.assertEqual([loss["events_lost"] for loss in result["event_loss"][side]],
                                     [lost] if lost else [])
                    if lost:
                        self.assertIn(f"- {side.upper()} capture:\n  - queue worker 0x0: {lost} events lost; "
                                      "buffer full at 5 ms in the capture.", rendered)
                self.assertEqual(rendered.count("Timings describe retained events only."), 1)
                packet = next(row for row in result["slices"] if row["name"] == "Driver.Packet")
                self.assertEqual(packet["delta_ms_per_frame"], -5.0)

    def test_whole_capture_cli_reports_loss_in_json_and_markdown(self):
        a = write_trace(self.tmp.name, "a.json.gz", events(10000))
        b = write_trace(self.tmp.name, "b.json.gz", events(5000) + [
            {"name": "trace buffer full", "ph": "i", "ts": 5000, "tid": 1, "args": {"events_lost": 300}}
        ])
        for options in ([], ["--json"]):
            with self.subTest(options=options):
                done = subprocess.run([sys.executable, trace_diff.__file__, a, b, *options],
                                      capture_output=True, text=True)
                self.assertEqual(done.returncode, 0, done.stderr)
                if options:
                    result = json.loads(done.stdout)
                    self.assertEqual(result["event_loss"]["a"], [])
                    self.assertEqual(result["event_loss"]["b"][0]["events_lost"], 300)
                else:
                    self.assertIn("B capture:", done.stdout)
                    self.assertIn("300 events lost", done.stdout)
                    self.assertIn("Timings describe retained events only.", done.stdout)

    def test_window_requires_real_present_bounds(self):
        a = write_trace(self.tmp.name, "a.json.gz", events(10000))
        b = write_trace(self.tmp.name, "b.json.gz", events(10000))
        for window, message in (("1:1", "complete frame count of 1"), ("0:0", "positive count"), ("1", "START:COUNT")):
            with self.subTest(window=window):
                done = subprocess.run([sys.executable, trace_diff.__file__, a, b, "--a-frames", window],
                                      capture_output=True, text=True)
                self.assertEqual(done.returncode, 2)
                self.assertIn(message, done.stderr)
                self.assertIn("error:", done.stderr)
                self.assertNotIn("Traceback", done.stderr)
                self.assertEqual(done.stdout, "")

    def test_windowed_comparison_needs_a_complete_frame_in_both_captures(self):
        a = write_trace(self.tmp.name, "a.json.gz", events(10000))
        b = write_trace(self.tmp.name, "b.json.gz", events(10000)[:-1])
        with self.assertRaisesRegex(ValueError, "needs at least one complete frame in each capture"):
            trace_diff.compare(a, b, a_frames=(0, 1))

    def test_whole_capture_diff_rejects_unframed_timings(self):
        items = events(8000)
        markers = [item for item in items if item["name"] == "present"]
        work = [item for item in items if item["name"] != "present"]
        framed = write_trace(self.tmp.name, "whole.json.gz", items)
        for presents in (0, 1):
            unframed = write_trace(self.tmp.name, "unframed.json.gz", work + markers[:presents])
            for a, b, options in ((unframed, framed, []), (framed, unframed, ["--json"])):
                with self.subTest(presents=presents, a=a):
                    result = subprocess.run([sys.executable, trace_diff.__file__, a, b, *options],
                                            capture_output=True, text=True)
                    self.assertEqual(result.returncode, 2, result.stdout)
                    self.assertEqual(result.stdout, "")
                    self.assertIn(str(unframed), result.stderr)
                    self.assertIn("complete frame", result.stderr)

    def test_direction_filters_slices_before_the_cap_and_keeps_threads(self):
        a = write_trace(self.tmp.name, "a.json.gz", stepped({}))
        b = write_trace(self.tmp.name, "b.json.gz", stepped({0: 11, 2: 5, 3: 12.5}))
        both = trace_diff.compare(a, b, top=10)
        increases = trace_diff.compare(a, b, top=1, direction="increase")
        decreases = trace_diff.compare(a, b, top=10, direction="decrease")
        self.assertTrue(increases["slices"])
        self.assertTrue(all(row["delta_ms_per_frame"] > 0 for row in increases["slices"]))
        self.assertTrue(all(row["delta_ms_per_frame"] < 0 for row in decreases["slices"]))
        self.assertEqual(decreases["slices"], [row for row in both["slices"] if row["delta_ms_per_frame"] < 0])
        self.assertEqual(increases["slices"][0]["name"],
                         max((row for row in both["slices"] if row["delta_ms_per_frame"] > 0),
                             key=lambda row: row["delta_ms_per_frame"])["name"])
        self.assertEqual(increases["threads"], both["threads"])
        self.assertTrue(all(row["delta_ms_per_frame"] != 0 for row in decreases["slices"] + increases["slices"]))

    def test_coverage_is_opt_in_and_reports_untraced_and_folded_time(self):
        items = events(10000)
        a = write_trace(self.tmp.name, "a.json.gz", items)
        b = write_trace(self.tmp.name, "b.json.gz", items)
        self.assertNotIn("coverage", trace_diff.compare(a, b, top=10))
        result = trace_diff.compare(a, b, top=10, coverage=True)
        coverage = result["coverage"]
        self.assertFalse(coverage["a"]["missing"])
        self.assertEqual(coverage["a"]["threads"], len({row["thread"] for row in result["threads"]}))
        self.assertEqual(coverage["delta"]["untraced_ms_per_frame"], 0)
        self.assertEqual(coverage["delta"]["folded_ms_per_frame"], 0)
        rendered = trace_diff.markdown(result)
        self.assertIn("| side | untraced ms/frame | folded ms/frame | threads |", rendered)
        self.assertNotIn("missing", rendered)

    def test_slice_limit_ranks_absolute_changes_then_names(self):
        a = write_trace(self.tmp.name, "a.json.gz", stepped({}))
        b = write_trace(self.tmp.name, "b.json.gz", stepped({0: 11, 2: 5, 3: 12.5}))
        result = trace_diff.compare(a, b, top=1)
        self.assertEqual([row["name"] for row in result["slices"]], ["S02"])
        self.assertEqual(result["slices"][0]["delta_ms_per_frame"], -4)
        reverse = trace_diff.compare(b, a, top=1)
        self.assertEqual(reverse["slices"], [dict(result["slices"][0], a_ms_per_frame=5,
                                                 b_ms_per_frame=9, delta_ms_per_frame=4)])
        summary = trace_diff.compare(a, b, top=0)
        self.assertEqual(summary["slices"], [])
        self.assertEqual(summary["threads"], result["threads"])
        self.assertTrue(summary["threads"])


    def test_identical_traces_have_zero_deltas(self):
        result = self.diff(events(10000), events(10000))
        self.assertEqual(set(result), {"a", "b", "frames", "threads", "slices"})
        self.assertTrue(trace_diff.markdown(result).startswith("Frames: A 1, B 1\n\n| thread"))
        for row in result["threads"]:
            self.assertAlmostEqual(row["busy_delta_ms_per_frame"], 0.0)
            self.assertAlmostEqual(row["wait_delta_ms_per_frame"], 0.0)
        for row in result["slices"]:
            self.assertAlmostEqual(row["delta_ms_per_frame"], 0.0)

    def test_unwindowed_capture_rejects_duplicate_present_timestamps(self):
        items = events(6000)
        a = write_trace(self.tmp.name, "a.json.gz", items)
        b = write_trace(self.tmp.name, "repeated.json.gz", with_duplicate_present(items))
        for options in ([], ["--a-frames", "0:1"]):
            with self.subTest(options=options):
                result = subprocess.run([sys.executable, trace_diff.__file__, a, b, "--json", *options],
                                        capture_output=True, text=True, timeout=20)
                self.assertEqual(result.returncode, 2, result.stdout)
                self.assertEqual(result.stdout, "")
                self.assertIn(str(b), result.stderr)
                self.assertIn("strictly increasing present timestamps", result.stderr)

    def test_selected_window_can_exclude_duplicate_present_timestamps(self):
        items = events(6000)
        a = write_trace(self.tmp.name, "a.json.gz", items)
        b = write_trace(self.tmp.name, "repeated.json.gz", with_duplicate_present(items))
        result = trace_diff.compare(a, b, b_frames=(1, 1))
        self.assertEqual(result["frames"], {"a": 1, "b": 1})
        for row in result["slices"]:
            self.assertEqual(row["delta_ms_per_frame"], 0.0)

    def test_mixed_comparison_rejects_empty_frames_without_slice_events(self):
        items = events(6000)
        a = write_trace(self.tmp.name, "a.json.gz", items)
        for markers in ([], [items[-2]]):
            with self.subTest(presents=len(markers)):
                b = write_trace(self.tmp.name, "empty.json.gz", markers)
                with self.assertRaisesRegex(trace_diff.FrameWindowError, "needs at least one complete frame") as error:
                    trace_diff.compare(a, b, a_frames=(0, 1))
                self.assertIn(str(b), str(error.exception))

    def test_busier_side_shows_a_positive_delta(self):
        result = self.diff(events(10000), events(16000))
        packet = next(row for row in result["slices"] if row["name"] == "Driver.Packet")
        self.assertGreater(packet["delta_ms_per_frame"], 0.0)
        self.assertAlmostEqual(packet["b_ms_per_frame"] - packet["a_ms_per_frame"], packet["delta_ms_per_frame"])

    def test_a_thread_present_on_one_side_counts_as_zero_on_the_other(self):
        result = self.diff(events(10000), events(10000, extra_thread=True))
        gpu = next(row for row in result["threads"] if row["thread"] == "gpu")
        self.assertEqual(gpu["a_busy_ms_per_frame"], 0.0)
        self.assertGreater(gpu["b_busy_ms_per_frame"], 0.0)
        self.assertEqual(gpu["busy_delta_ms_per_frame"], gpu["b_busy_ms_per_frame"])

    def test_threads_with_the_same_name_contribute_to_one_total(self):
        baseline = events(10000)
        candidate = baseline + [
            {"name": "thread_name", "ph": "M", "ts": 0, "pid": 7, "tid": 3,
             "args": {"name": "queue worker 0x0"}},
            complete(3, "Driver.Packet", 0, 4000),
        ]
        result = self.diff(baseline, candidate)
        worker = next(row for row in result["threads"] if row["thread"] == "queue worker 0x0")
        self.assertEqual(worker["a_busy_ms_per_frame"], 10.0)
        self.assertEqual(worker["b_busy_ms_per_frame"], 14.0)

    def test_a_slice_below_the_top_cut_on_one_side_keeps_its_real_delta(self):
        result = self.diff(stepped({}), stepped({9: 4.0, 10: 9.8}))
        rows = {row["name"]: row for row in result["slices"]}
        self.assertAlmostEqual(rows["S10"]["a_ms_per_frame"], 5.0)
        self.assertAlmostEqual(rows["S10"]["b_ms_per_frame"], 9.8)
        self.assertAlmostEqual(rows["S10"]["delta_ms_per_frame"], 4.8)
        self.assertAlmostEqual(rows["S09"]["a_ms_per_frame"], 5.5)
        self.assertAlmostEqual(rows["S09"]["b_ms_per_frame"], 4.0)
        self.assertAlmostEqual(rows["S09"]["delta_ms_per_frame"], -1.5)

    def test_truncated_gzip_names_the_damaged_input_on_either_side(self):
        good = write_trace(self.tmp.name, "good.json.gz", events(10000))
        broken = Path(self.tmp.name) / "partial.json.gz"
        broken.write_bytes(good.read_bytes()[:-8])
        for pair in ((good, broken), (broken, good)):
            with self.subTest(pair=pair):
                done = subprocess.run([sys.executable, trace_diff.__file__, *map(str, pair), "--json"],
                                      capture_output=True, text=True, timeout=10)
                self.assertEqual(done.returncode, 2)
                self.assertEqual(done.stdout, "")
                self.assertIn(broken.name, done.stderr)
                self.assertNotIn(good.name, done.stderr)
                self.assertNotIn("Traceback", done.stderr)

    def test_the_cli_writes_json_and_rejects_a_missing_file(self):
        a = write_trace(self.tmp.name, "a.json.gz", events(10000))
        b = write_trace(self.tmp.name, "b.json.gz", events(12000))
        tool = Path(trace_diff.__file__)
        done = subprocess.run([sys.executable, str(tool), str(a), str(b), "--json"], capture_output=True, text=True)
        self.assertEqual(done.returncode, 0, done.stderr)
        self.assertIn("threads", json.loads(done.stdout))
        missing = subprocess.run([sys.executable, str(tool), str(a), str(Path(self.tmp.name) / "none.json.gz")], capture_output=True, text=True)
        self.assertEqual(missing.returncode, 2)
        self.assertIn("FAIL", missing.stderr)


    def test_absent_stdout_still_checks_both_captures(self):
        from unittest.mock import patch

        a = write_trace(self.tmp.name, "a.json.gz", events(10000))
        b = write_trace(self.tmp.name, "b.json.gz", events(12000))
        with patch.object(sys, "stdout", None):
            self.assertEqual(trace_diff.main([str(a), str(b)]), 0)
            self.assertEqual(trace_diff.main([str(a), str(b), "--json"]), 0)
            with self.assertRaises(FileNotFoundError):
                trace_diff.main([str(a), str(b) + ".missing"])


    def test_closed_output_pipe_keeps_the_exit_status_without_a_traceback(self):
        a = write_trace(self.tmp.name, "a.json.gz", events(10000))
        b = write_trace(self.tmp.name, "b.json.gz", events(12000))
        for flags in ([], ["--json"]):
            with self.subTest(flags=flags):
                read_fd, write_fd = os.pipe()
                os.close(read_fd)
                try:
                    done = subprocess.run([sys.executable, trace_diff.__file__, str(a), str(b), *flags],
                                          stdout=write_fd, stderr=subprocess.PIPE)
                finally:
                    os.close(write_fd)
                self.assertEqual(done.returncode, 0, done.stderr)
                self.assertEqual(done.stderr, b"")


class MarkdownTests(unittest.TestCase):
    def test_markdown_renders_frames_threads_and_slices(self):
        result = {
            "frames": {"a": 3, "b": 4},
            "threads": [{"thread": "presenter", "a_busy_ms_per_frame": 1.5, "b_busy_ms_per_frame": 0.25,
                         "busy_delta_ms_per_frame": -1.25, "a_wait_ms_per_frame": 0.0,
                         "b_wait_ms_per_frame": 2.0, "wait_delta_ms_per_frame": 2.0}],
            "slices": [{"name": "Driver.Present", "a_ms_per_frame": 0.5, "b_ms_per_frame": 0.75, "delta_ms_per_frame": 0.25}],
        }
        text = trace_diff.markdown(result)
        self.assertEqual(text.splitlines()[0], "Frames: A 3, B 4")
        self.assertIn("| presenter | 1.500 | 0.250 | -1.250 | 0.000 | 2.000 | +2.000 |", text.splitlines())
        self.assertIn("| Driver.Present | 0.500 | 0.750 | +0.250 |", text.splitlines())
        self.assertTrue(text.endswith("\n"))


class GpuProgramsAndWarningsTests(unittest.TestCase):
    def setUp(self):
        self.tmp = tempfile.TemporaryDirectory()
        self.addCleanup(self.tmp.cleanup)

    def batched(self, tid, name, ts, dur, batch):
        return {"name": name, "ph": "X", "ts": ts, "dur": dur, "pid": 7, "tid": tid, "args": {"batch": batch}}

    def write_summary(self, directory, name, records):
        path = Path(directory) / name
        with path.open("w", encoding="utf-8") as handle:
            for record in records:
                handle.write(json.dumps(record) + "\n")
        return path

    def gpu_events(self, frame_us, program_us, *, include_extra_program=False, include_ranges=True):
        items = [
            {"name": "thread_name", "ph": "M", "ts": 0, "pid": 7, "tid": 1, "args": {"name": "queue worker 0x0"}},
            {"name": "thread_name", "ph": "M", "ts": 0, "pid": 7, "tid": 2, "args": {"name": "presenter"}},
            {"name": "thread_name", "ph": "M", "ts": 0, "pid": 7, "tid": 3, "args": {"name": "gpu"}},
            {"name": "present", "ph": "i", "ts": 0, "pid": 7, "tid": 2, "s": "g", "args": {"present": 100, "first_batch": 1}},
            {"name": "present", "ph": "i", "ts": frame_us, "pid": 7, "tid": 2, "s": "g", "args": {"present": 101, "first_batch": 2}},
            complete(1, "Driver.Packet", 0, frame_us),
        ]
        if include_ranges:
            items.append(self.batched(3, "batch", 0, frame_us, 1))
            items.append(self.batched(3, "draw", 0, 4000, 1))
            for index, dur in enumerate(program_us):
                items.append(self.batched(3, f"program 0x{index + 1:04x}", index * 100, dur, 1))
            if include_extra_program:
                items.append(self.batched(3, "program 0xonlyb", 2000, 3000, 1))
                items.append(self.batched(3, "program 0xonlyb", 5000, 1000, 1))
        return items

    def test_gpu_programs_compares_all_programs_without_top_cap(self):
        a_durations = [1000] * 15
        b_durations = [1000 + (index + 1) * 100 for index in range(15)]
        a = write_trace(self.tmp.name, "a.json.gz", self.gpu_events(20000, a_durations))
        b = write_trace(self.tmp.name, "b.json.gz", self.gpu_events(20000, b_durations, include_extra_program=True))

        plain = trace_diff.compare(a, b, top=0)
        self.assertNotIn("gpu_programs", plain)

        done = subprocess.run([sys.executable, trace_diff.__file__, a, b, "--gpu-programs", "--top", "0", "--json"],
                              capture_output=True, text=True)
        self.assertEqual(done.returncode, 0, done.stderr)
        result = json.loads(done.stdout)
        gpu = result["gpu_programs"]
        self.assertEqual(gpu["timed_presents"], {"a": 1, "b": 1})
        self.assertEqual(len(gpu["classes"]), 1)
        self.assertEqual(gpu["classes"][0]["name"], "draw")
        self.assertEqual(len(gpu["programs"]), 16)
        self.assertEqual(gpu["programs"][0]["name"], "0xonlyb")
        self.assertEqual(gpu["programs"][0]["a_ms_per_present"], 0.0)
        self.assertEqual(gpu["programs"][0]["b_ms_per_present"], 4.0)
        self.assertEqual(gpu["programs"][0]["delta_ms_per_present"], 4.0)
        self.assertEqual(gpu["programs"][0]["a_calls_per_present"], 0.0)
        self.assertEqual(gpu["programs"][0]["b_calls_per_present"], 2.0)
        self.assertIsNone(gpu["programs"][0]["a_ms_per_call"])
        self.assertEqual(gpu["programs"][0]["b_ms_per_call"], 2.0)
        p15 = next(row for row in gpu["programs"] if row["name"] == "0x000f")
        self.assertAlmostEqual(p15["a_ms_per_present"], 1.0)
        self.assertAlmostEqual(p15["b_ms_per_present"], 2.5)
        self.assertAlmostEqual(p15["delta_ms_per_present"], 1.5)

        md = trace_diff.markdown(result)
        self.assertIn("GPU timed presents: A 1, B 1", md)
        self.assertIn("| GPU class | A ms/present | B ms/present | delta | A calls/present | B calls/present | A ms/call | B ms/call |", md)
        self.assertIn("| GPU program | A ms/present | B ms/present | delta | A calls/present | B calls/present | A ms/call | B ms/call |", md)
        self.assertIn("| 0xonlyb | 0.000 | 4.000 | +4.000 | 0.000 | 2.000 | - | 2.000 |", md)

    def test_gpu_programs_handles_missing_gpu_batches(self):
        a = write_trace(self.tmp.name, "a.json.gz", events(10000))
        b = write_trace(self.tmp.name, "b.json.gz", events(10000))
        result = trace_diff.compare(a, b, gpu_programs=True)
        self.assertEqual(result["gpu_programs"], {"timed_presents": {"a": 0, "b": 0}, "classes": [], "programs": []})
        self.assertIn("No GPU class or program ranges recorded.", trace_diff.markdown(result))

    def test_unaccounted_frame_time_warns_even_when_worker_wait_fills_gap(self):
        def make_items(frame_us, packet_us):
            return [
                {"name": "thread_name", "ph": "M", "ts": 0, "pid": 7, "tid": 1, "args": {"name": "queue worker 0x0"}},
                {"name": "thread_name", "ph": "M", "ts": 0, "pid": 7, "tid": 2, "args": {"name": "queue worker 0x2c"}},
                {"name": "thread_name", "ph": "M", "ts": 0, "pid": 7, "tid": 3, "args": {"name": "presenter"}},
                complete(1, "Driver.Packet", 0, packet_us),
                complete(2, "Driver.WorkerWait.dequeue_order", 0, frame_us),
                {"name": "present", "ph": "i", "ts": 0, "pid": 7, "tid": 3, "s": "g", "args": {"present": 1}},
                {"name": "present", "ph": "i", "ts": frame_us, "pid": 7, "tid": 3, "s": "g", "args": {"present": 2}},
            ]

        a = write_trace(self.tmp.name, "a.json.gz", make_items(20000, 10000))
        b_gap = write_trace(self.tmp.name, "b_gap.json.gz", make_items(50000, 10000))
        b_traced = write_trace(self.tmp.name, "b_traced.json.gz", make_items(50000, 40000))

        gap_result = trace_diff.compare(a, b_gap)
        unaccounted = [w for w in gap_result.get("warnings", []) if w["kind"] == "unaccounted_frame_time"]
        self.assertEqual(len(unaccounted), 1)
        self.assertAlmostEqual(unaccounted[0]["a_unaccounted_ms"], 10.0)
        self.assertAlmostEqual(unaccounted[0]["b_unaccounted_ms"], 40.0)
        self.assertAlmostEqual(unaccounted[0]["unaccounted_delta_ms"], 30.0)
        self.assertIn("Warnings:", trace_diff.markdown(gap_result))

        traced_result = trace_diff.compare(a, b_traced)
        self.assertNotIn("warnings", traced_result)

    def test_unaccounted_slice_time_warns_for_container_self_growth(self):
        def make_items(parent_us, child_us):
            return [
                {"name": "thread_name", "ph": "M", "ts": 0, "pid": 7, "tid": 1, "args": {"name": "queue worker 0x0"}},
                {"name": "thread_name", "ph": "M", "ts": 0, "pid": 7, "tid": 2, "args": {"name": "presenter"}},
                complete(1, "Driver.Packet|pipe", 0, parent_us),
                complete(1, "Vulkan.Dispatch", 1000, child_us),
                {"name": "present", "ph": "i", "ts": 0, "pid": 7, "tid": 2, "s": "g", "args": {"present": 1}},
                {"name": "present", "ph": "i", "ts": max(parent_us, 50000), "pid": 7, "tid": 2, "s": "g", "args": {"present": 2}},
            ]

        a = write_trace(self.tmp.name, "a.json.gz", make_items(10000, 8000))
        b = write_trace(self.tmp.name, "b.json.gz", make_items(40000, 8000))
        result = trace_diff.compare(a, b)
        slice_warnings = [w for w in result.get("warnings", []) if w["kind"] == "unaccounted_slice_time"]
        self.assertEqual(len(slice_warnings), 1)
        self.assertEqual(slice_warnings[0]["slice"], "Driver.Packet|pipe")
        self.assertAlmostEqual(slice_warnings[0]["a_self_ms_per_frame"], 2.0)
        self.assertAlmostEqual(slice_warnings[0]["b_self_ms_per_frame"], 32.0)
        self.assertAlmostEqual(slice_warnings[0]["self_delta_ms_per_frame"], 30.0)
        self.assertIn("Driver.Packet&#124;pipe", trace_diff.markdown(result))

    def test_gpu_write_waits_warning_from_sibling_summary(self):
        a_dir = Path(self.tmp.name) / "a"
        b_dir = Path(self.tmp.name) / "b"
        a_dir.mkdir()
        b_dir.mkdir()
        a = write_trace(a_dir, "a.json.gz", events(10000))
        b = write_trace(b_dir, "b.json.gz", events(10000))
        self.write_summary(a_dir, "aps5-summary.jsonl", [
            {"trace": "a.json.gz", "gpu_write_waits_per_present": {"count": 6.0, "ms": 18.05}},
        ])
        self.write_summary(b_dir, "aps5-summary.jsonl", [
            {"trace": "b.json.gz", "gpu_write_waits_per_present": {"count": 8.0, "ms": 65.35}},
        ])

        result = trace_diff.compare(a, b)
        gpu_waits = [w for w in result["warnings"] if w["kind"] == "gpu_write_waits"]
        self.assertEqual(len(gpu_waits), 1)
        self.assertAlmostEqual(gpu_waits[0]["delta_ms_per_present"], 47.30)
        self.assertAlmostEqual(gpu_waits[0]["a_unattributed_ms_per_present"], 18.05)
        self.assertAlmostEqual(gpu_waits[0]["b_unattributed_ms_per_present"], 65.35)
        self.assertIn("unattributed outside traced GPU-write wait slices", gpu_waits[0]["message"])

        windowed = trace_diff.compare(a, b, a_frames=(0, 1))
        windowed_wait = [w for w in windowed["warnings"] if w["kind"] == "gpu_write_waits"][0]
        self.assertTrue(windowed_wait["windowed"])
        self.assertIn("whole-capture summary", windowed_wait["message"])

    def test_gpu_write_waits_credits_traced_sync_through_and_explicit_summary_errors(self):
        a = write_trace(self.tmp.name, "a.json.gz", events(10000) + [complete(1, "Recorder.SyncThrough.wait.indirect-args", 0, 10000)])
        b = write_trace(self.tmp.name, "b.json.gz", events(10000) + [complete(1, "Recorder.Batch.wait.unlocked", 0, 15000)])
        a_sum = self.write_summary(self.tmp.name, "sum_a.jsonl", [
            {"trace": "a.json.gz", "gpu_write_waits_per_present": {"count": 1.0, "ms": 10.0}},
        ])
        b_sum = self.write_summary(self.tmp.name, "sum_b.jsonl", [
            {"trace": "b.json.gz", "gpu_write_waits_per_present": {"count": 1.0, "ms": 15.0}},
        ])

        done = subprocess.run([sys.executable, trace_diff.__file__, a, b, "--a-summary", a_sum, "--b-summary", b_sum, "--json"],
                              capture_output=True, text=True)
        self.assertEqual(done.returncode, 0, done.stderr)
        gpu_wait = [w for w in json.loads(done.stdout)["warnings"] if w["kind"] == "gpu_write_waits"][0]
        self.assertAlmostEqual(gpu_wait["a_unattributed_ms_per_present"], 0.0)
        self.assertAlmostEqual(gpu_wait["b_unattributed_ms_per_present"], 0.0)
        self.assertNotIn("unattributed outside traced GPU-write wait slices", gpu_wait["message"])

        zero_sum = self.write_summary(self.tmp.name, "zero.jsonl", [
            {"trace": "a.json.gz", "gpu_write_waits_per_present": {"count": 0.0, "ms": 0.0}},
            {"trace": "b.json.gz", "gpu_write_waits_per_present": {"count": 0.0, "ms": 0.0}},
        ])
        zero_result = trace_diff.compare(a, b, a_summary=zero_sum, b_summary=zero_sum)
        self.assertEqual([w for w in zero_result.get("warnings", []) if w["kind"] == "gpu_write_waits"], [])

        missing = subprocess.run([sys.executable, trace_diff.__file__, a, b, "--a-summary", Path(self.tmp.name) / "nope.jsonl"],
                                 capture_output=True, text=True)
        self.assertEqual(missing.returncode, 2)
        self.assertIn("summary file not found", missing.stderr)

        unmatched = subprocess.run([sys.executable, trace_diff.__file__, a, b, "--a-summary", b_sum],
                                   capture_output=True, text=True)
        self.assertEqual(unmatched.returncode, 2)
        self.assertIn("no summary record", unmatched.stderr)


if __name__ == "__main__":
    unittest.main()
