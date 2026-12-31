import argparse
import collections
import errno
import gzip
import json
import os
import sys
import zlib
from pathlib import Path

import trace_digest

DESCRIPTION = """Compares two APS5_TRACE_FRAMES / APS5_TRACE_SECONDS captures (aps5-trace-*.json.gz) per frame: the busy
and wait time of each thread, the largest slices of either capture, and optional full GPU command class and
program breakdowns (--gpu-programs). A thread or slice present in one capture counts as zero in the other. Times
are per frame, so captures with different frame counts compare directly.

Warnings flag large unaccounted frame or container-slice time deltas and gpu_write_waits reported in matching
aps5-summary.jsonl records (including waits not covered by traced Recorder.SyncThrough.wait or
Recorder.Batch.wait.unlocked slices).

The deltas are B minus A. A capture's digest is built by trace_digest.py, so the same caveats apply: buffer-full
losses make the slice timings describe retained events only. Use --a-frames or --b-frames to select the matching
scene in each capture. Both captures need at least one complete frame between recorded presents."""

UNACCOUNTED_WARN_MS = 5.0
GPU_WRITE_WAIT_WARN_MS = 1.0
PROGRAM_PREFIX = "program "


class FrameWindowError(ValueError):
    pass


def is_worker_wait(name):
    return name == "Driver.WorkerWait" or name.startswith("Driver.WorkerWait.")


def is_gpu_write_wait_slice(name):
    return name == "Recorder.Batch.wait.unlocked" or name == "Recorder.SyncThrough.wait" or name.startswith("Recorder.SyncThrough.wait.")


def interval_union_us(intervals):
    if not intervals:
        return 0.0
    ordered = sorted(intervals)
    total = 0.0
    cur_start, cur_end = ordered[0]
    for start, end in ordered[1:]:
        if start <= cur_end:
            if end > cur_end:
                cur_end = end
        else:
            total += cur_end - cur_start
            cur_start, cur_end = start, end
    total += cur_end - cur_start
    return total


def capture_diagnostics(trace, frames):
    win_start = frames[0][1]
    win_end = frames[-1][2]
    count = len(frames)
    active_intervals = []
    traced_wait_us = 0.0
    self_totals_us = collections.defaultdict(float)
    containers = set()

    def finalize(entry, thread_name):
        _, _, _, c_begin, c_end, name, child_intervals, has_child = entry
        overlap = max(c_end - c_begin, 0.0)
        children_us = interval_union_us(child_intervals)
        self_us = max(overlap - children_us, 0.0)
        self_totals_us[(thread_name, name)] += self_us
        if has_child:
            containers.add((thread_name, name))

    for tid, slices in trace.slices.items():
        thread_name = trace.name(tid)
        gpu = thread_name == "gpu"
        wait_intervals = []
        stack = []
        for ts, dur, name, _, _ in slices:
            c_begin = max(ts, win_start)
            c_end = min(ts + dur, win_end)
            if c_end > c_begin:
                if not is_worker_wait(name):
                    active_intervals.append((c_begin, c_end))
                if is_gpu_write_wait_slice(name):
                    wait_intervals.append((c_begin, c_end))
            if gpu:
                continue
            start_ns_key = round(ts * 1000)
            while stack and start_ns_key >= stack[-1][0]:
                finalize(stack.pop(), thread_name)
            if stack and c_end > c_begin:
                parent = stack[-1]
                p_begin = max(c_begin, parent[3])
                p_end = min(c_end, parent[4])
                if p_end > p_begin:
                    parent[6].append((p_begin, p_end))
                    parent[7] = True
            end_ns_key = start_ns_key + round(dur * 1000)
            stack.append([end_ns_key, ts, ts + dur, c_begin, c_end, name, [], False])
        while stack:
            finalize(stack.pop(), thread_name)
        traced_wait_us += interval_union_us(wait_intervals)

    active_covered_ms = interval_union_us(active_intervals) / 1000.0 / count
    traced_gpu_write_wait_ms = traced_wait_us / 1000.0 / count
    slice_self = {key: value / 1000.0 / count for key, value in self_totals_us.items()}
    return {
        "frame_ms": (win_end - win_start) / 1000.0 / count,
        "active_covered_ms": active_covered_ms,
        "traced_gpu_write_wait_ms": traced_gpu_write_wait_ms,
        "slice_self": slice_self,
        "containers": containers,
    }


def load_optional_summary(summary_path, trace_path):
    if summary_path is not None:
        resolved = trace_digest.resolve_summary_path(summary_path)
        if not resolved.is_file():
            raise FrameWindowError(f"summary file not found: {summary_path}")
        record = trace_digest.load_summary(summary_path, trace_path)
        if record is None:
            raise FrameWindowError(f"{summary_path}: no summary record for {Path(trace_path).name}")
        return record
    return trace_digest.load_summary(None, trace_path)


def diff_gpu_entries(a_map, b_map, a_presents, b_presents):
    rows = []
    for name in a_map.keys() | b_map.keys():
        left = a_map.get(name)
        right = b_map.get(name)
        a_ms = left["ms_per_timed_present"] if left else 0.0
        b_ms = right["ms_per_timed_present"] if right else 0.0
        a_ranges = left["ranges"] if left else 0
        b_ranges = right["ranges"] if right else 0
        a_calls = a_ranges / a_presents if a_ranges and a_presents else 0.0
        b_calls = b_ranges / b_presents if b_ranges and b_presents else 0.0
        a_per_call = left["ms"] / a_ranges if left and a_ranges else None
        b_per_call = right["ms"] / b_ranges if right and b_ranges else None
        rows.append({
            "name": name,
            "a_ms_per_present": a_ms,
            "b_ms_per_present": b_ms,
            "delta_ms_per_present": b_ms - a_ms,
            "a_calls_per_present": a_calls,
            "b_calls_per_present": b_calls,
            "a_ms_per_call": a_per_call,
            "b_ms_per_call": b_per_call,
        })
    rows.sort(key=lambda row: (-abs(row["delta_ms_per_present"]), row["name"]))
    return rows


def partition_gpu_classes(gpu):
    classes = {}
    programs = {}
    if not gpu:
        return classes, programs
    for entry in gpu.get("classes", []):
        name = entry["name"]
        if name.startswith(PROGRAM_PREFIX):
            programs[name.removeprefix(PROGRAM_PREFIX)] = entry
        else:
            classes[name] = entry
    return classes, programs


def compare_gpu_programs(a_digest, b_digest):
    a_gpu = a_digest.get("gpu_classes")
    b_gpu = b_digest.get("gpu_classes")
    a_presents = a_gpu["timed_presents"] if a_gpu else 0
    b_presents = b_gpu["timed_presents"] if b_gpu else 0
    a_classes, a_programs = partition_gpu_classes(a_gpu)
    b_classes, b_programs = partition_gpu_classes(b_gpu)
    return {
        "timed_presents": {"a": a_presents, "b": b_presents},
        "classes": diff_gpu_entries(a_classes, b_classes, a_presents, b_presents),
        "programs": diff_gpu_entries(a_programs, b_programs, a_presents, b_presents),
    }


def collect_warnings(a_diag, b_diag, a_summary, b_summary, windowed):
    warnings = []
    if a_diag is not None and b_diag is not None:
        frame_delta = b_diag["frame_ms"] - a_diag["frame_ms"]
        a_unaccounted = max(a_diag["frame_ms"] - a_diag["active_covered_ms"], 0.0)
        b_unaccounted = max(b_diag["frame_ms"] - b_diag["active_covered_ms"], 0.0)
        unaccounted_delta = b_unaccounted - a_unaccounted
        if abs(frame_delta) >= UNACCOUNTED_WARN_MS and abs(unaccounted_delta) >= UNACCOUNTED_WARN_MS and unaccounted_delta * frame_delta > 0:
            warnings.append({
                "kind": "unaccounted_frame_time",
                "a_frame_ms": a_diag["frame_ms"],
                "b_frame_ms": b_diag["frame_ms"],
                "frame_delta_ms": frame_delta,
                "a_unaccounted_ms": a_unaccounted,
                "b_unaccounted_ms": b_unaccounted,
                "unaccounted_delta_ms": unaccounted_delta,
                "message": (
                    f"Unaccounted frame time changed by {unaccounted_delta:+.3f} ms/frame "
                    f"({a_unaccounted:.3f} -> {b_unaccounted:.3f} ms/frame outside active traced slices; "
                    f"frame time {a_diag['frame_ms']:.3f} -> {b_diag['frame_ms']:.3f} ms/frame, {frame_delta:+.3f} ms/frame)"
                ),
            })

        slice_changes = []
        for key in a_diag["containers"] | b_diag["containers"]:
            a_self = a_diag["slice_self"].get(key, 0.0)
            b_self = b_diag["slice_self"].get(key, 0.0)
            delta = b_self - a_self
            if abs(delta) >= UNACCOUNTED_WARN_MS:
                slice_changes.append((key[0], key[1], a_self, b_self, delta))
        slice_changes.sort(key=lambda item: (-abs(item[4]), item[0], item[1]))
        for thread_name, slice_name, a_self, b_self, delta in slice_changes:
            warnings.append({
                "kind": "unaccounted_slice_time",
                "thread": thread_name,
                "slice": slice_name,
                "a_self_ms_per_frame": a_self,
                "b_self_ms_per_frame": b_self,
                "self_delta_ms_per_frame": delta,
                "message": (
                    f"Unaccounted self time in {slice_name} ({thread_name}) changed by {delta:+.3f} ms/frame "
                    f"({a_self:.3f} -> {b_self:.3f} ms/frame not covered by child slices)"
                ),
            })

    a_waits = trace_digest.gpu_write_waits_per_present(a_summary) if a_summary else None
    b_waits = trace_digest.gpu_write_waits_per_present(b_summary) if b_summary else None
    if a_waits is not None or b_waits is not None:
        a_ms = a_waits["ms"] if a_waits is not None else None
        b_ms = b_waits["ms"] if b_waits is not None else None
        a_count = a_waits["count"] if a_waits is not None else None
        b_count = b_waits["count"] if b_waits is not None else None
        delta_ms = (b_ms - a_ms) if (a_ms is not None and b_ms is not None) else None
        a_traced = a_diag["traced_gpu_write_wait_ms"] if a_diag is not None else 0.0
        b_traced = b_diag["traced_gpu_write_wait_ms"] if b_diag is not None else 0.0
        a_unattr = max(a_ms - a_traced, 0.0) if a_ms is not None else None
        b_unattr = max(b_ms - b_traced, 0.0) if b_ms is not None else None
        changed = delta_ms is not None and abs(delta_ms) >= GPU_WRITE_WAIT_WARN_MS
        missing = (a_unattr is not None and a_unattr >= GPU_WRITE_WAIT_WARN_MS) or (b_unattr is not None and b_unattr >= GPU_WRITE_WAIT_WARN_MS)
        single_large = (delta_ms is None) and ((a_ms is not None and a_ms >= GPU_WRITE_WAIT_WARN_MS) or (b_ms is not None and b_ms >= GPU_WRITE_WAIT_WARN_MS))
        if changed or missing or single_large:
            prefix = "gpu_write_waits (whole-capture summary)" if windowed else "gpu_write_waits"
            if delta_ms is not None:
                parts = [f"{prefix}: {a_ms:.3f} -> {b_ms:.3f} ms/present ({delta_ms:+.3f} ms/present)"]
            elif a_ms is not None:
                parts = [f"{prefix}: A {a_ms:.3f} ms/present (B summary missing)"]
            else:
                parts = [f"{prefix}: B {b_ms:.3f} ms/present (A summary missing)"]
            if missing:
                unattr_parts = []
                if a_unattr is not None:
                    unattr_parts.append(f"A {a_unattr:.3f} ms/present")
                if b_unattr is not None:
                    unattr_parts.append(f"B {b_unattr:.3f} ms/present")
                parts.append("unattributed outside traced GPU-write wait slices: " + ", ".join(unattr_parts))
            warnings.append({
                "kind": "gpu_write_waits",
                "a_ms_per_present": a_ms,
                "b_ms_per_present": b_ms,
                "delta_ms_per_present": delta_ms,
                "a_count_per_present": a_count,
                "b_count_per_present": b_count,
                "a_traced_ms_per_present": a_traced,
                "b_traced_ms_per_present": b_traced,
                "a_unattributed_ms_per_present": a_unattr,
                "b_unattributed_ms_per_present": b_unattr,
                "windowed": windowed,
                "message": "; ".join(parts),
            })

    return warnings


def select_scene_presents(trace, path, window):
    start, count = window
    if start < 0 or count <= 0:
        raise FrameWindowError(f"{path}: a frame window needs a nonnegative start and a positive count")
    end = start + count
    bounds = trace.frame_boundaries()
    available = max(0, len(bounds) - 1)
    if end > available:
        raise FrameWindowError(f"{path}: frame window {start}:{count} exceeds the complete frame count of {available}")
    trace.presents = trace.presents[start:end]
    trace.window_end = bounds[end]
    return {"start": start, "count": count, "start_ms": bounds[start] / 1000, "end_ms": bounds[end] / 1000}


def add_program_ranges(trace, frames, digested):
    gpu_classes = digested.get("gpu_classes")
    if not gpu_classes or not gpu_classes.get("timed_presents"):
        return
    gpu = {tid for tid, name in trace.threads.items() if name == "gpu"}
    in_window = {batch for tid, ts, _, name, batch in trace.batched
                 if tid in gpu and name == "batch" and (not frames or frames[0][1] <= ts < frames[-1][2])}
    timed = {batch for tid, _, _, name, batch in trace.batched
             if tid in gpu and batch in in_window and name != "batch" and not name.startswith(PROGRAM_PREFIX)}
    programs = collections.defaultdict(lambda: [0, 0.0])
    for tid, _, dur, name, batch in trace.batched:
        if tid in gpu and batch in timed and name.startswith(PROGRAM_PREFIX):
            programs[name][0] += 1
            programs[name][1] += dur
    presents = gpu_classes["timed_presents"]
    gpu_classes["classes"] = list(gpu_classes.get("classes", [])) + [
        {"name": name, "ranges": number, "ms": us / 1000.0, "ms_per_timed_present": us / 1000.0 / presents}
        for name, (number, us) in sorted(programs.items(), key=lambda entry: -entry[1][1])]


def digest_capture(path, window, *, include_batches=False):
    try:
        trace = trace_digest.load_trace(path, include_batches=include_batches)
    except (EOFError, gzip.BadGzipFile, zlib.error) as error:
        raise ValueError(f"{path}: {error}") from error
    selected = select_scene_presents(trace, path, window) if window is not None else None
    bounds = trace.frame_boundaries()
    if any(left >= right for left, right in zip(bounds, bounds[1:])):
        raise FrameWindowError(f"{path}: compared frames need strictly increasing present timestamps")
    digested = trace_digest.digest(trace, None, None, 0, None)
    frames = trace.frames(None)
    if include_batches:
        add_program_ranges(trace, frames, digested)
    diag = capture_diagnostics(trace, frames) if frames else None
    return digested, selected, diag


def compare(a_path, b_path, top=10, *, a_frames=None, b_frames=None, direction="both", coverage=False, gpu_programs=False, a_summary=None, b_summary=None):
    a, a_window, a_diag = digest_capture(a_path, a_frames, include_batches=gpu_programs)
    b, b_window, b_diag = digest_capture(b_path, b_frames, include_batches=gpu_programs)
    windowed = a_window is not None or b_window is not None
    for path, digest in ((a_path, a), (b_path, b)):
        if not digest["frames"]:
            raise FrameWindowError(f"{path}: comparison needs at least one complete frame in each capture")

    a_summary_record = load_optional_summary(a_summary, a_path)
    b_summary_record = load_optional_summary(b_summary, b_path)

    a_threads = thread_timings(a["threads"])
    b_threads = thread_timings(b["threads"])
    threads = []
    for name in sorted(a_threads.keys() | b_threads.keys()):
        left = a_threads.get(name, {})
        right = b_threads.get(name, {})
        busy_a = left.get("busy_ms_per_frame", 0.0)
        busy_b = right.get("busy_ms_per_frame", 0.0)
        wait_a = left.get("wait_ms_per_frame", 0.0)
        wait_b = right.get("wait_ms_per_frame", 0.0)
        threads.append({"thread": name, "a_busy_ms_per_frame": busy_a, "b_busy_ms_per_frame": busy_b,
                        "busy_delta_ms_per_frame": busy_b - busy_a,
                        "a_wait_ms_per_frame": wait_a, "b_wait_ms_per_frame": wait_b,
                        "wait_delta_ms_per_frame": wait_b - wait_a})

    a_slices = {row["name"]: row["ms"] for row in a["top_slices_ms_per_frame"]}
    b_slices = {row["name"]: row["ms"] for row in b["top_slices_ms_per_frame"]}
    slices = []
    for name in a_slices.keys() | b_slices.keys():
        slice_a = a_slices.get(name, 0.0)
        slice_b = b_slices.get(name, 0.0)
        slices.append({"name": name, "a_ms_per_frame": slice_a, "b_ms_per_frame": slice_b, "delta_ms_per_frame": slice_b - slice_a})
    if direction == "increase":
        slices = [row for row in slices if row["delta_ms_per_frame"] > 0]
    elif direction == "decrease":
        slices = [row for row in slices if row["delta_ms_per_frame"] < 0]
    slices.sort(key=lambda row: (-abs(row["delta_ms_per_frame"]), row["name"]))

    result = {"a": str(a_path), "b": str(b_path), "frames": {"a": a["frames"], "b": b["frames"]},
              "threads": threads, "slices": slices[:top]}
    if windowed:
        result["windows"] = {"a": a_window, "b": b_window}
    event_loss = {"a": a.get("event_loss", []), "b": b.get("event_loss", [])}
    if windowed or any(event_loss.values()):
        result["event_loss"] = event_loss
    if coverage:
        result["coverage"] = coverage_section(a, b)
    if gpu_programs:
        result["gpu_programs"] = compare_gpu_programs(a, b)
    warnings = collect_warnings(a_diag, b_diag, a_summary_record, b_summary_record, windowed)
    if warnings:
        result["warnings"] = warnings
    return result


def coverage_section(a, b):
    sides = {}
    for side, digest in (("a", a), ("b", b)):
        rows = [row for row in digest["threads"] if "untraced_ms_per_frame" in row or "folded_ms_per_frame" in row]
        sides[side] = {"missing": not digest["threads"],
                       "threads": len(rows),
                       "untraced_ms_per_frame": sum(row.get("untraced_ms_per_frame", 0.0) for row in rows),
                       "folded_ms_per_frame": sum(row.get("folded_ms_per_frame", 0.0) for row in rows)}
    delta = {key: sides["b"][key] - sides["a"][key] for key in ("untraced_ms_per_frame", "folded_ms_per_frame")}
    return {"a": sides["a"], "b": sides["b"], "delta": delta}


def thread_timings(rows):
    timings = {}
    for row in rows:
        totals = timings.setdefault(row["thread"], {"busy_ms_per_frame": 0.0, "wait_ms_per_frame": 0.0})
        totals["busy_ms_per_frame"] += row["busy_ms_per_frame"]
        totals["wait_ms_per_frame"] += row["wait_ms_per_frame"]
    return timings


def format_optional_ms(value):
    return "-" if value is None else f"{value:.3f}"


def markdown(result):
    lines = [f"Frames: A {result['frames']['a']}, B {result['frames']['b']}"]
    windows = result.get("windows", {})
    event_loss = result.get("event_loss", {})
    if windows or any(event_loss.values()):
        lines.append("")
        for side in ("a", "b"):
            if side in windows:
                window = windows[side]
                description = (f"{window['start']}:{window['count']} ({window['start_ms']:g} to {window['end_ms']:g} ms in the capture)"
                               if window is not None else "whole capture")
                lines.append(f"- {side.upper()} window: {description}")
            elif event_loss.get(side):
                lines.append(f"- {side.upper()} capture:")
            for loss in event_loss.get(side, []):
                name = trace_digest.markdown_text(loss["thread"])
                lines.append(f"  - {name}: {loss['events_lost']} events lost; buffer full at {loss['at_ms']:g} ms in the capture.")
        if any(event_loss.values()):
            lines += ["", "Timings describe retained events only. Loss markers refer to the original captures."]
    if "coverage" in result:
        coverage = result["coverage"]
        lines += ["", "| side | untraced ms/frame | folded ms/frame | threads |", "| --- | ---: | ---: | ---: |"]
        for side in ("a", "b"):
            entry = coverage[side]
            note = " (missing: no thread timings)" if entry["missing"] else ""
            lines.append(f"| {side.upper()}{note} | {entry['untraced_ms_per_frame']:.3f} | "
                         f"{entry['folded_ms_per_frame']:.3f} | {entry['threads']} |")
        lines.append(f"| delta | {coverage['delta']['untraced_ms_per_frame']:+.3f} | "
                     f"{coverage['delta']['folded_ms_per_frame']:+.3f} |  |")
    if result.get("warnings"):
        lines += ["", "Warnings:"]
        for warning in result["warnings"]:
            lines.append(f"- {trace_digest.markdown_text(warning['message'])}")
    lines += ["", "| thread | A busy ms/frame | B busy ms/frame | delta busy | A wait ms/frame | B wait ms/frame | delta wait |",
              "| --- | ---: | ---: | ---: | ---: | ---: | ---: |"]
    for row in result["threads"]:
        name = trace_digest.table_cell(row["thread"])
        lines.append(f"| {name} | {row['a_busy_ms_per_frame']:.3f} | {row['b_busy_ms_per_frame']:.3f} | {row['busy_delta_ms_per_frame']:+.3f} | "
                     f"{row['a_wait_ms_per_frame']:.3f} | {row['b_wait_ms_per_frame']:.3f} | {row['wait_delta_ms_per_frame']:+.3f} |")
    lines += ["", "| slice | A ms/frame | B ms/frame | delta |", "| --- | ---: | ---: | ---: |"]
    for row in result["slices"]:
        name = trace_digest.table_cell(row["name"])
        lines.append(f"| {name} | {row['a_ms_per_frame']:.3f} | {row['b_ms_per_frame']:.3f} | {row['delta_ms_per_frame']:+.3f} |")
    if "gpu_programs" in result:
        gpu = result["gpu_programs"]
        lines += ["", f"GPU timed presents: A {gpu['timed_presents']['a']:g}, B {gpu['timed_presents']['b']:g}"]
        for label, key in (("GPU class", "classes"), ("GPU program", "programs")):
            if not gpu[key]:
                continue
            lines += ["", f"| {label} | A ms/present | B ms/present | delta | A calls/present | B calls/present | A ms/call | B ms/call |",
                      "| --- | ---: | ---: | ---: | ---: | ---: | ---: | ---: |"]
            for row in gpu[key]:
                name = trace_digest.table_cell(row["name"])
                lines.append(
                    f"| {name} | {row['a_ms_per_present']:.3f} | {row['b_ms_per_present']:.3f} | {row['delta_ms_per_present']:+.3f} | "
                    f"{row['a_calls_per_present']:.3f} | {row['b_calls_per_present']:.3f} | "
                    f"{format_optional_ms(row['a_ms_per_call'])} | {format_optional_ms(row['b_ms_per_call'])} |"
                )
        if not gpu["classes"] and not gpu["programs"]:
            lines += ["", "No GPU class or program ranges recorded."]
    return "\n".join(lines) + "\n"


def nonnegative_integer(value):
    try:
        number = int(value)
    except ValueError:
        raise argparse.ArgumentTypeError("must be a nonnegative integer")
    if number < 0:
        raise argparse.ArgumentTypeError("must be a nonnegative integer")
    return number


def frame_window(value):
    try:
        start, count = map(int, value.split(":"))
    except ValueError:
        raise argparse.ArgumentTypeError("must be START:COUNT") from None
    if start < 0 or count <= 0:
        raise argparse.ArgumentTypeError("needs a nonnegative start and a positive count")
    return start, count


def main(arguments=None):
    for stream in (sys.stdout, sys.stderr):
        if hasattr(stream, "reconfigure"):
            stream.reconfigure(encoding="utf-8", errors="backslashreplace")
    parser = argparse.ArgumentParser(description=DESCRIPTION)
    parser.add_argument("a", type=Path, help="the baseline capture (aps5-trace-*.json.gz or .json)")
    parser.add_argument("b", type=Path, help="the capture to compare with the baseline")
    parser.add_argument("--a-frames", type=frame_window, metavar="START:COUNT",
                        help="baseline scene window, starting at a zero-based complete frame (default: whole capture)")
    parser.add_argument("--b-frames", type=frame_window, metavar="START:COUNT",
                        help="candidate scene window, starting at a zero-based complete frame (default: whole capture)")
    parser.add_argument("--a-summary", type=Path,
                        help="summary file for baseline capture (default: aps5-summary.jsonl next to A)")
    parser.add_argument("--b-summary", type=Path,
                        help="summary file for candidate capture (default: aps5-summary.jsonl next to B)")
    parser.add_argument("--gpu-programs", action="store_true",
                        help="compare all recorded GPU command classes and programs per timed present")
    parser.add_argument("--top", type=nonnegative_integer, default=10, help="slices to list (default 10)")
    parser.add_argument("--direction", choices=("both", "increase", "decrease"), default="both",
                        help="rank slices that grew, shrank or both (zero changes are left out unless both; "
                             "the thread table is always complete)")
    parser.add_argument("--coverage", action="store_true",
                        help="add untraced and folded time per side, their deltas and the contributing thread counts")
    parser.add_argument("--json", action="store_true", help="print the comparison as JSON")
    options = parser.parse_args(arguments)
    try:
        result = compare(options.a, options.b, options.top, a_frames=options.a_frames, b_frames=options.b_frames,
                         direction=options.direction, coverage=options.coverage,
                         gpu_programs=options.gpu_programs, a_summary=options.a_summary, b_summary=options.b_summary)
    except FrameWindowError as error:
        parser.error(str(error))
    if sys.stdout is None:
        return 0
    output = json.dumps(result, indent=1) + "\n" if options.json else markdown(result)
    try:
        sys.stdout.write(output)
        sys.stdout.flush()
    except OSError as error:
        if not (isinstance(error, BrokenPipeError) or (sys.platform == "win32" and error.errno == errno.EINVAL)):
            raise
        devnull = os.open(os.devnull, os.O_WRONLY)
        try:
            os.dup2(devnull, sys.stdout.fileno())
        except (AttributeError, OSError, ValueError):
            pass
        finally:
            os.close(devnull)
    return 0


if __name__ == "__main__":
    try:
        sys.exit(main())
    except (EOFError, OSError, ValueError, zlib.error) as error:
        print(f"FAIL: {error}", file=sys.stderr)
        sys.exit(2)
