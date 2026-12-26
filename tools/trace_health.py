"""Trace and frame health anomaly analyzer for AnyPS5 captures and run reports.

Ingests AnyPS5 event traces (aps5-trace-*.json.gz / .json), periodic or window
summaries (aps5-summary.jsonl), version-1 run reports (anyps5-report.json),
frame-timing logs (frame-timing.log), and optional memory mapping traces
(APS5_TRACE_MEMORY), then detects pacing hitches, cross-queue waits/stalls,
shader compilation bursts, and storage-cache/memory pressure signals.
"""

import argparse
import bisect
import collections
from decimal import Decimal, InvalidOperation
import errno
import gzip
import io
import json
import math
import os
from pathlib import Path
import sys
import zlib

_TOOLS_DIR = str(Path(__file__).resolve().parent)
if _TOOLS_DIR not in sys.path:
    sys.path.insert(0, _TOOLS_DIR)

import frame_timing_report
import memory_trace_address
from performance_compare import unique_json_object
import run_report_summary
import trace_digest

SCHEMA_VERSION = 1
REPORT_FORMAT = "anyps5-trace-health"
DEFAULT_BUDGET_MS = 16.667
MIB = trace_digest.MIB

SEVERITY_RANK = {
    "critical": 4,
    "high": 3,
    "medium": 2,
    "low": 1,
}

SEVERITY_PENALTY = {
    "critical": 30,
    "high": 18,
    "medium": 9,
    "low": 3,
}

SEVERITY_IMPACT_BASE = {
    "critical": 80.0,
    "high": 60.0,
    "medium": 35.0,
    "low": 15.0,
}

CATEGORY_CAPS = {
    "frame_pacing": 40,
    "queue_stall": 35,
    "shader_burst": 30,
    "memory_pressure": 30,
    "data_quality": 15,
}

CATEGORIES = (
    "frame_pacing",
    "queue_stall",
    "shader_burst",
    "memory_pressure",
    "data_quality",
)

CROSS_QUEUE_WAIT_TOKENS = (
    "inflight",
    "semaphore",
    "fence",
    "label",
    "sync",
    "submit",
    "queue",
    "present",
    "acquire",
    "retire",
    "gpu_write",
    "capsync",
    "memory_wait",
    "batch",
)

MEMORY_SLICE_TOKENS = (
    "storage_image",
    "storageimage",
    "readback",
    "write_back",
    "writeback",
    "staging",
    "detile",
    "evict",
    "mirror",
    "memory_wait",
    "flush",
    "upload",
    "alloc",
    "vram",
    "host_import",
)

WRITEBACK_TRANSFER_REASONS = (
    "storage_image_write_back",
    "resident_mirror_readback",
    "staging_copy_back",
    "color_target_write_back",
    "buffer_write_back",
    "detile_upload",
)

SHADER_TIMING_TOKENS = (
    "shader",
    "pipeline",
    "spirv",
    "compile",
    "prebuild",
)

WAIT_TIMING_TOKENS = (
    "wait",
    "sync",
    "fence",
    "stall",
    "semaphore",
    "inflight",
    "retire",
)

MEMORY_MAP_OPS = {
    "remap fixed",
    "map direct",
    "map anon",
    "flexible backing",
    "map file",
    "map shared",
}

MEMORY_UNMAP_OPS = {
    "unmap",
    "unmap released view",
}

MEMORY_CHURN_OPS = {
    "remap fixed",
    "protect",
    "unmap released view",
    "unmap",
}

DIRECTORY_PATTERNS = (
    "aps5-trace-*.json.gz",
    "aps5-trace-*.json",
    "aps5-summary.jsonl",
    "anyps5-report.json",
    "frame-timing.log",
)


def _round(value, digits=3):
    if value is None:
        return None
    if isinstance(value, bool) or not isinstance(value, (int, float)) or not math.isfinite(value):
        return None
    return round(float(value), digits)


def nearest_rank_percentile(sorted_values, pct):
    if not sorted_values:
        return None
    index = min(len(sorted_values) - 1, max(0, math.ceil((pct / 100.0) * len(sorted_values)) - 1))
    return float(sorted_values[index])


def frame_stats(durations_ms):
    positive = [float(value) for value in durations_ms if isinstance(value, (int, float)) and math.isfinite(value) and value > 0.0]
    if not positive:
        return {
            "count": len(durations_ms),
            "positive_count": 0,
            "p50_ms": None,
            "p90_ms": None,
            "p95_ms": None,
            "p99_ms": None,
            "max_ms": None,
            "mean_ms": None,
            "average_fps": None,
        }
    ordered = sorted(positive)
    total_ms = sum(ordered)
    mean_ms = total_ms / len(ordered)
    return {
        "count": len(durations_ms),
        "positive_count": len(ordered),
        "p50_ms": _round(nearest_rank_percentile(ordered, 50.0)),
        "p90_ms": _round(nearest_rank_percentile(ordered, 90.0)),
        "p95_ms": _round(nearest_rank_percentile(ordered, 95.0)),
        "p99_ms": _round(nearest_rank_percentile(ordered, 99.0)),
        "max_ms": _round(ordered[-1]),
        "mean_ms": _round(mean_ms),
        "average_fps": _round(1000.0 / mean_ms, 2) if mean_ms > 0.0 else None,
    }


def union_ms(spans):
    total = 0.0
    until = -math.inf
    for start, end in sorted(spans):
        if end > start:
            total += max(0.0, end - max(until, start))
            until = max(until, end)
    return total / 1000.0


def shader_phase(name):
    lower = name.lower()
    if name.endswith((".shader_compile_and_link", ".shader_compile")) or "shader_compile" in lower:
        return "compile"
    if (
        name
        in (
            "Vulkan.GraphicsPipeline",
            "Vulkan.GraphicsPipeline.create",
            "Vulkan.GraphicsPipelineLibrary",
            "Vulkan.GraphicsPipelineLink",
        )
        or name.endswith(".pipeline_create")
    ):
        return "create"
    if name in ("Shader.PrepareArtifact", "Vulkan.GraphicsPipelinePrebuild", "Vulkan.ComputePipeline"):
        return "prepare"
    if "wait" in lower and any(token in lower for token in ("shader", "pipeline", "preparation")):
        return "wait"
    return None


def is_cross_queue_wait(name):
    lower = name.lower()
    if not trace_digest.is_wait(name) and "semaphore" not in lower and "fence" not in lower:
        return False
    return any(token in lower for token in CROSS_QUEUE_WAIT_TOKENS)


def is_memory_pressure_slice(name):
    lower = name.lower()
    return any(token in lower for token in MEMORY_SLICE_TOKENS)


def _impact(severity, ratio):
    base = SEVERITY_IMPACT_BASE[severity]
    clamped = max(0.0, min(1.0, float(ratio)))
    return round(min(100.0, base + 20.0 * clamped), 2)


def make_anomaly(
    anomaly_id,
    category,
    severity,
    title,
    summary,
    evidence,
    recommendation,
    *,
    magnitude_ratio=0.5,
    limitations=None,
    source=None,
):
    entry = {
        "id": anomaly_id,
        "category": category,
        "severity": severity,
        "impact_score": _impact(severity, magnitude_ratio),
        "title": title,
        "summary": summary,
        "evidence": evidence,
        "recommendation": recommendation,
        "limitations": limitations or [],
    }
    if source is not None:
        entry["source"] = source
    return entry


def parse_frame_timing_lines(lines):
    first = None
    flips = []
    stages = {}
    stage_spikes = []
    skipped_unterminated = 0
    non_monotonic = 0
    prev_at = None

    for line_number, line in enumerate(lines, 1):
        if not line.startswith("[FrameTiming]"):
            continue
        if not line.endswith("\n"):
            skipped_unterminated += 1
            continue
        flip = frame_timing_report.FLIP.search(line)
        if flip is None:
            continue
        try:
            at = Decimal(flip.group(1))
        except InvalidOperation as error:
            raise ValueError(f"line {line_number}: invalid flip timestamp") from error
        if not at.is_finite():
            raise ValueError(f"line {line_number}: non-finite flip timestamp")
        if first is None:
            first = at
        if prev_at is not None:
            delta = float(at - prev_at)
            if delta > 0.0:
                flips.append((line_number, float(at - first), delta))
            else:
                non_monotonic += 1
        prev_at = at

        metrics = frame_timing_report.METRIC.findall(line)
        if len(metrics) != line.count("=("):
            raise ValueError(f"line {line_number}: malformed frame timing metric")
        for name, count_s, total_s, max_s, size_s in metrics:
            count = int(count_s)
            total_ms = float(total_s)
            max_ms = float(max_s)
            size_bytes = int(size_s or 0)
            stage = stages.setdefault(
                name,
                {"count": 0, "total_ms": 0.0, "max_ms": 0.0, "bytes": 0, "frames_seen": 0, "peak_line": line_number},
            )
            stage["count"] += count
            stage["total_ms"] += total_ms
            if max_ms > stage["max_ms"]:
                stage["max_ms"] = max_ms
                stage["peak_line"] = line_number
            stage["bytes"] += size_bytes
            stage["frames_seen"] += 1
            if max_ms >= 5.0:
                stage_spikes.append((max_ms, total_ms, name, line_number, float(at - first)))

    frames = len(flips) + (1 if first is not None else 0)
    rows = []
    for name, stage in stages.items():
        rows.append(
            {
                "stage": name,
                "ms_per_frame": _round(stage["total_ms"] / frames if frames else 0.0),
                "calls_per_frame": _round(stage["count"] / frames if frames else 0.0),
                "us_per_call": _round(1000.0 * stage["total_ms"] / stage["count"] if stage["count"] else 0.0, 2),
                "max_ms": _round(stage["max_ms"]),
                "bytes": stage["bytes"],
                "bytes_per_frame": _round(stage["bytes"] / frames if frames else 0.0, 1),
                "peak_line": stage["peak_line"],
            }
        )
    rows.sort(key=lambda row: (-(row["ms_per_frame"] or 0.0), row["stage"]))
    stage_spikes.sort(key=lambda item: (-item[0], -item[1], item[2], item[3]))
    return {
        "frames": frames,
        "intervals": flips,
        "stages": rows,
        "stage_spikes": stage_spikes,
        "skipped_unterminated": skipped_unterminated,
        "non_monotonic_flips": non_monotonic,
    }


def load_frame_timing_log(path):
    with Path(path).open(encoding="utf-8", errors="replace") as handle:
        return parse_frame_timing_lines(handle)


def load_memory_trace_log(path):
    path = Path(path)
    with path.open("rb") as raw, memory_trace_address.decode_trace(raw) as handle:
        return list(memory_trace_address.iter_events(handle))


def load_jsonl_records(path):
    candidate = trace_digest.resolve_summary_path(path)
    intervals = []
    window_summaries = []
    for number, record in trace_digest.load_summary_lines(candidate, numbered=True, label=path):
        if "interval_start_s" in record or "interval_end_s" in record:
            try:
                trace_digest.validate_interval(record)
            except ValueError as error:
                raise ValueError(f"{path}:{number}: {error}") from error
            intervals.append(record)
        elif "window" in record and "frame_ms" in record:
            try:
                frames = record["frame_ms"]
                if not isinstance(frames, dict):
                    raise ValueError("frame_ms must be an object")
                values = [trace_digest.interval_number(frames.get(field), f"frame_ms.{field}") for field in ("p50", "p90", "p99", "max")]
                if values != sorted(values):
                    raise ValueError("frame_ms must satisfy p50 <= p90 <= p99 <= max")
                if "presents" in record and (type(record["presents"]) is not int or record["presents"] < 0):
                    raise ValueError("presents must be a non-negative integer")
                if "gpu_busy_ms_per_present" in record:
                    trace_digest.interval_number(record["gpu_busy_ms_per_present"], "gpu_busy_ms_per_present")
                trace_digest.validate_device_allocations(record)
                trace_digest.submits_per_present(record)
                trace_digest.gpu_write_waits_per_present(record)
                trace_digest.validate_cpu(record)
                trace_digest.validate_transfer_bytes(record)
            except ValueError as error:
                raise ValueError(f"{path}:{number}: {error}") from error
            window_summaries.append(record)
    return intervals, window_summaries


def _peek_json_kind(path):
    path = Path(path)
    lower = path.name.lower()
    if lower.endswith(".json.gz") or lower.endswith(".gz"):
        return "trace"
    if lower.endswith(".jsonl"):
        return "jsonl"
    if lower.endswith(".json"):
        text = path.read_text(encoding="utf-8-sig")
        try:
            document = json.loads(text, object_pairs_hook=unique_json_object)
        except (ValueError, RecursionError) as error:
            raise ValueError(f"{path}: invalid JSON: {error}") from error
        if isinstance(document, dict) and document.get("format") == "anyps5-report":
            return "report"
        if isinstance(document, list) or (isinstance(document, dict) and (not document or "traceEvents" in document)):
            return "trace"
        raise ValueError(f"{path}: unrecognized JSON artifact (expected trace events or version-1 run report)")
    if lower.endswith((".log", ".txt")):
        with path.open("rb") as raw, memory_trace_address.decode_trace(raw) as handle:
            has_timing = False
            has_memory = False
            for count, line in enumerate(handle, 1):
                if line.startswith("[FrameTiming]"):
                    has_timing = True
                    break
                if "[memory]" in line:
                    has_memory = True
                if count >= 4096 and has_memory:
                    break
        if has_timing:
            return "frame_timing"
        if has_memory:
            return "memory_log"
        raise ValueError(f"{path}: unrecognized log artifact (no [FrameTiming] or [memory] records found)")
    raise ValueError(f"{path}: unsupported artifact extension")


def discover_directory_artifacts(directory):
    found = []
    seen = set()
    root = Path(directory)
    for pattern in DIRECTORY_PATTERNS:
        for candidate in sorted(root.glob(pattern)):
            if candidate.is_file():
                resolved = str(candidate.resolve())
                if resolved not in seen:
                    seen.add(resolved)
                    found.append(candidate)
    if not found:
        raise ValueError(f"{directory}: no recognized AnyPS5 trace, summary, report, or frame-timing artifacts found")
    return found


def _analyze_trace(trace, summary, budget_ms, top, source_label):
    anomalies = []
    warnings = []
    window_end = trace.summary_end(summary) if summary else None
    base_digest = trace_digest.digest(trace, summary=summary, worst=max(top, 5), top=max(top, 10))
    frames = trace.frames(window_end)
    positive_frames = [frame for frame in frames if frame[2] > frame[1]]
    durations_ms = [trace_digest.frame_duration_ms(begin, end) for _, begin, end, _ in positive_frames]
    stats = frame_stats(durations_ms)
    incomplete = bool(base_digest.get("trace_incomplete"))
    incomplete_note = (
        "Trace recorded buffer-full event loss; slice durations and waits reflect retained events only."
        if incomplete
        else None
    )

    diagnostics = None
    if positive_frames:
        diagnostics = trace_digest.frame_diagnostics(trace, window_end, budget_ms, max(top, 10))
    else:
        warnings.append(f"{source_label}: no positive frame intervals recorded; frame-pacing diagnostics skipped.")

    if incomplete:
        total_lost = sum(entry["events_lost"] for entry in base_digest.get("event_loss", []))
        threads_lost = sorted({entry["thread"] for entry in base_digest.get("event_loss", [])})
        warnings.append(
            f"{source_label}: trace incomplete ({total_lost} events lost across {', '.join(threads_lost) or 'summary flag'})."
        )
        anomalies.append(
            make_anomaly(
                "data_quality.trace_event_loss",
                "data_quality",
                "high" if total_lost >= 1000 else "medium",
                "Trace buffer overflow dropped events",
                f"Lost {total_lost} trace events"
                + (f" on {', '.join(threads_lost)}" if threads_lost else " (flagged by summary trace_dropped)"),
                {
                    "events_lost": total_lost,
                    "threads": threads_lost,
                    "event_loss": base_digest.get("event_loss", [])[:top],
                },
                "Re-capture with a larger APS5_TRACE_EVENTS buffer or shorter APS5_TRACE_FRAMES / APS5_TRACE_SECONDS window.",
                magnitude_ratio=min(1.0, total_lost / 10000.0) if total_lost else 0.4,
                limitations=["Untraced gaps after buffer-full markers do not prove idle CPU or GPU time."],
                source=source_label,
            )
        )

    if positive_frames and diagnostics is not None:
        over_budget = diagnostics["over_budget"]
        total_frames = diagnostics["frames"]
        over_pct = 100.0 * over_budget / total_frames if total_frames else 0.0
        p50 = stats["p50_ms"] or 0.0
        p95 = stats["p95_ms"] or 0.0
        p99 = stats["p99_ms"] or 0.0
        max_ms = stats["max_ms"] or 0.0
        top_slow = base_digest.get("slowest_frames", [])[:3]
        top_phase_deltas = [
            row
            for row in diagnostics.get("phases", [])
            if row.get("delta_ms") is not None and row["delta_ms"] > 0.5
        ][:5]

        if p99 > budget_ms * 1.5 or (p99 > budget_ms and p50 > 0.0 and p99 / p50 >= 2.0):
            severity = "critical" if p99 >= max(budget_ms * 3.0, 50.0) else "high" if p99 >= budget_ms * 2.0 else "medium"
            ratio = (p99 - budget_ms) / max(budget_ms * 3.0, 1.0)
            anomalies.append(
                make_anomaly(
                    "frame_pacing.p99_spike",
                    "frame_pacing",
                    severity,
                    "Frame-time p99 spike above budget",
                    f"p99 frame time is {p99:.2f} ms (p95 {p95:.2f} ms, p50 {p50:.2f} ms, max {max_ms:.2f} ms) vs {budget_ms:g} ms budget ({over_budget}/{total_frames} frames over budget, {over_pct:.1f}%).",
                    {
                        "budget_ms": budget_ms,
                        "frame_stats": stats,
                        "over_budget_frames": over_budget,
                        "over_budget_pct": _round(over_pct, 2),
                        "slowest_frames": top_slow,
                        "top_over_budget_phases": top_phase_deltas,
                    },
                    f"Inspect the slowest presents with tools/trace_timeline.py and compare over-budget exclusive phases with tools/trace_digest.py --budget-ms {budget_ms:g}.",
                    magnitude_ratio=ratio,
                    limitations=[note for note in (incomplete_note,) if note],
                    source=source_label,
                )
            )
        elif p95 > budget_ms * 1.25:
            ratio = (p95 - budget_ms) / max(budget_ms * 2.0, 1.0)
            anomalies.append(
                make_anomaly(
                    "frame_pacing.p95_spike",
                    "frame_pacing",
                    "high" if p95 >= budget_ms * 1.75 else "medium",
                    "Frame-time p95 exceeds target budget",
                    f"p95 frame time is {p95:.2f} ms (p50 {p50:.2f} ms, p99 {p99:.2f} ms) vs {budget_ms:g} ms budget ({over_budget}/{total_frames} frames over budget).",
                    {
                        "budget_ms": budget_ms,
                        "frame_stats": stats,
                        "over_budget_frames": over_budget,
                        "over_budget_pct": _round(over_pct, 2),
                        "top_over_budget_phases": top_phase_deltas,
                    },
                    f"Run tools/trace_digest.py --budget-ms {budget_ms:g} to inspect exclusive phase deltas across over-budget presents.",
                    magnitude_ratio=ratio,
                    limitations=[note for note in (incomplete_note,) if note],
                    source=source_label,
                )
            )

        hitches = diagnostics.get("hitches", [])
        severe_hitches = [
            run
            for run in hitches
            if run["peak_ms"] >= max(budget_ms * 2.5, 40.0)
            or run["excess_ms"] >= max(budget_ms * 2.0, 25.0)
            or run["frames"] >= 3
        ]
        if severe_hitches:
            worst_run = severe_hitches[0]
            severity = (
                "critical"
                if worst_run["peak_ms"] >= max(budget_ms * 5.0, 100.0) or worst_run["excess_ms"] >= budget_ms * 6.0
                else "high"
                if worst_run["peak_ms"] >= max(budget_ms * 3.0, 50.0) or worst_run["frames"] >= 4
                else "medium"
            )
            anomalies.append(
                make_anomaly(
                    "frame_pacing.hitch_runs",
                    "frame_pacing",
                    severity,
                    "Sustained frame hitch burst detected",
                    f"{diagnostics['runs']} over-budget run(s); worst burst spanned {worst_run['frames']} frame(s) starting at {worst_run['at_ms']:.1f} ms (peak {worst_run['peak_ms']:.2f} ms, excess {worst_run['excess_ms']:.2f} ms).",
                    {
                        "total_runs": diagnostics["runs"],
                        "over_budget_frames": over_budget,
                        "worst_runs": severe_hitches[:top],
                        "persistent_spikes": base_digest.get("persistent_spikes", [])[:5],
                    },
                    f"Open tools/trace_timeline.py --from-ms {max(0.0, worst_run['at_ms'] - 10.0):.1f} --to-ms {worst_run['at_ms'] + worst_run['peak_ms'] * max(1, worst_run['frames']) + 20.0:.1f} to inspect the stall window.",
                    magnitude_ratio=worst_run["excess_ms"] / max(budget_ms * 6.0, 1.0),
                    limitations=[note for note in (incomplete_note,) if note],
                    source=source_label,
                )
            )

    longest_waits = base_digest.get("longest_waits", [])
    wait_threshold = max(8.0, budget_ms * 0.5)
    significant_waits = [
        wait
        for wait in longest_waits
        if wait["ms"] >= wait_threshold and (is_cross_queue_wait(wait["name"]) or wait["ms"] >= max(budget_ms * 1.5, 25.0))
    ]
    if significant_waits:
        top_wait = significant_waits[0]
        severity = (
            "critical"
            if top_wait["ms"] >= max(budget_ms * 4.0, 80.0)
            else "high"
            if top_wait["ms"] >= max(budget_ms * 1.5, 25.0)
            else "medium"
        )
        wait_context_rows = diagnostics.get("waits", [])[:top] if diagnostics else []
        anomalies.append(
            make_anomaly(
                "queue_stall.long_wait",
                "queue_stall",
                severity,
                "Long cross-queue or synchronization wait",
                f"Longest wait was {top_wait['name']} on {top_wait['thread']} for {top_wait['ms']:.2f} ms at {top_wait['at_ms']:.1f} ms (present {top_wait['present']}); {len(significant_waits)} wait slice(s) exceeded {wait_threshold:.1f} ms.",
                {
                    "threshold_ms": _round(wait_threshold),
                    "long_waits": significant_waits[:top],
                    "wait_context": wait_context_rows,
                },
                "Check concurrent GPU vs CPU activity in wait_context; enable APS5_TRACE_CAPSYNC or APS5_TRACE_GPU_BATCH_DETAIL to isolate the blocking submission.",
                magnitude_ratio=top_wait["ms"] / max(budget_ms * 4.0, 1.0),
                limitations=[
                    "Overlap between a wait slice and GPU/CPU activity does not prove which operation woke the thread.",
                    *([] if not incomplete_note else [incomplete_note]),
                ],
                source=source_label,
            )
        )

    if diagnostics is not None:
        wait_rows = diagnostics.get("waits", [])
        stall_waits = [
            row
            for row in wait_rows
            if is_cross_queue_wait(row["name"])
            and row["ms"] >= max(budget_ms * 1.5, 20.0)
            and (row["neither_ms"] + row["other_cpu_only_ms"]) >= row["ms"] * 0.4
        ]
        if stall_waits:
            top_ctx = stall_waits[0]
            non_gpu_ms = top_ctx["other_cpu_only_ms"] + top_ctx["neither_ms"]
            anomalies.append(
                make_anomaly(
                    "queue_stall.non_gpu_wait_stall",
                    "queue_stall",
                    "high" if non_gpu_ms >= max(budget_ms * 3.0, 50.0) else "medium",
                    "Cross-queue wait stalling without overlapping GPU work",
                    f"{top_ctx['name']} on {top_ctx['thread']} accumulated {top_ctx['ms']:.2f} ms total, with {non_gpu_ms:.2f} ms outside recorded GPU activity ({top_ctx['other_cpu_only_ms']:.2f} ms CPU-only, {top_ctx['neither_ms']:.2f} ms neither).",
                    {
                        "waits": stall_waits[:top],
                    },
                    "Inspect producer/consumer thread handoffs and label/semaphore ordering in tools/trace_timeline.py (include --thread gpu when filtering).",
                    magnitude_ratio=non_gpu_ms / max(budget_ms * 5.0, 1.0),
                    limitations=[
                        "Missing GPU timestamps or uninstrumented host work can appear under neither_ms.",
                        *([] if not incomplete_note else [incomplete_note]),
                    ],
                    source=source_label,
                )
            )

        batches = diagnostics.get("batches", {})
        positive_gaps = [
            row
            for row in batches.get("gaps", [])
            if row["gap_ms"] >= max(5.0, budget_ms * 0.5) or (row.get("frame_shift") is not None and row["frame_shift"] >= 1)
        ]
        if positive_gaps:
            worst_gap = positive_gaps[0]
            severity = (
                "high"
                if worst_gap["gap_ms"] >= max(budget_ms * 1.5, 25.0)
                or (worst_gap.get("frame_shift") is not None and worst_gap["frame_shift"] >= 2)
                else "medium"
            )
            anomalies.append(
                make_anomaly(
                    "queue_stall.cpu_gpu_batch_gap",
                    "queue_stall",
                    severity,
                    "Delayed GPU start after CPU batch recording",
                    f"Largest CPU-to-GPU batch gap was {worst_gap['gap_ms']:.2f} ms (batch {worst_gap['batch']}, frame shift {worst_gap['frame_shift']}, recorded by {worst_gap['name']} on {worst_gap['thread']}).",
                    {
                        "matched": batches.get("matched", 0),
                        "ambiguous": batches.get("ambiguous", 0),
                        "negative": batches.get("negative", 0),
                        "top_gaps": positive_gaps[:top],
                    },
                    "Capture with APS5_TRACE_GPU_BATCH_DETAIL to verify whether the delay occurred before vkQueueSubmit or inside the Vulkan queue.",
                    magnitude_ratio=worst_gap["gap_ms"] / max(budget_ms * 3.0, 1.0),
                    limitations=[
                        "CPU batch tags are thread-local and can persist across scopes; CPU slice ends are a proxy for submission time.",
                        *([] if not incomplete_note else [incomplete_note]),
                    ],
                    source=source_label,
                )
            )

    shader_spans_all = []
    shader_by_phase = collections.defaultdict(list)
    frame_shader_spans = collections.defaultdict(list)
    frame_shader_counts = collections.Counter()
    starts = [frame[1] for frame in positive_frames]
    shader_event_count = 0

    memory_slice_totals = collections.Counter()
    memory_slice_max = {}
    memory_slow_overlap = collections.Counter()

    for tid, slices in trace.slices.items():
        thread_name = trace.name(tid)
        is_gpu = thread_name == "gpu"
        for ts, dur, name, *_ in slices:
            finish = ts + dur
            if not is_gpu:
                phase = shader_phase(name)
                if phase is not None:
                    shader_event_count += 1
                    shader_spans_all.append((ts, finish))
                    shader_by_phase[phase].append((ts, finish))
                    if positive_frames:
                        idx = max(0, bisect.bisect_right(starts, ts) - 1)
                        while idx < len(positive_frames):
                            _, left, right, _ = positive_frames[idx]
                            if left >= finish:
                                break
                            begin = max(ts, left)
                            end = min(finish, right)
                            if end > begin:
                                frame_shader_spans[idx].append((begin, end))
                                frame_shader_counts[idx] += 1
                            idx += 1

            if is_memory_pressure_slice(name):
                begin = max(ts, positive_frames[0][1]) if positive_frames else ts
                end = min(finish, positive_frames[-1][2]) if positive_frames else finish
                overlap = max(0.0, end - begin)
                if overlap > 0.0:
                    memory_slice_totals[name] += overlap
                    prev = memory_slice_max.get(name)
                    if prev is None or dur > prev[0]:
                        memory_slice_max[name] = (dur, thread_name, ts)
                if positive_frames:
                    idx = max(0, bisect.bisect_right(starts, ts) - 1)
                    while idx < len(positive_frames):
                        _, left, right, _ = positive_frames[idx]
                        if left >= finish:
                            break
                        if durations_ms[idx] > budget_ms:
                            ov = min(finish, right) - max(ts, left)
                            if ov > 0.0:
                                memory_slow_overlap[name] += ov
                        idx += 1

    shader_total_wall_ms = union_ms(shader_spans_all)
    shader_phase_ms = {phase: _round(union_ms(spans)) for phase, spans in sorted(shader_by_phase.items())}
    shader_burst_frames = []
    slow_shader_overlap_ms = 0.0
    slow_frames_with_shader = 0
    for idx, spans in sorted(frame_shader_spans.items()):
        overlap = union_ms(spans)
        is_slow = durations_ms[idx] > budget_ms
        if is_slow:
            slow_shader_overlap_ms += overlap
            slow_frames_with_shader += 1
        if overlap >= max(4.0, budget_ms * 0.25) or frame_shader_counts[idx] >= 3:
            shader_burst_frames.append(
                {
                    "present": positive_frames[idx][3],
                    "at_ms": _round(positive_frames[idx][1] / 1000.0),
                    "frame_ms": _round(durations_ms[idx]),
                    "over_budget": is_slow,
                    "shader_wall_ms": _round(overlap),
                    "shader_events": frame_shader_counts[idx],
                }
            )
    shader_burst_frames.sort(key=lambda row: (-row["shader_wall_ms"], -row["shader_events"], row["at_ms"]))

    if shader_burst_frames or shader_total_wall_ms >= max(budget_ms, 20.0):
        peak_frame_ms = shader_burst_frames[0]["shader_wall_ms"] if shader_burst_frames else shader_total_wall_ms
        severity = (
            "critical"
            if peak_frame_ms >= max(budget_ms * 3.0, 50.0) or slow_shader_overlap_ms >= max(budget_ms * 6.0, 100.0)
            else "high"
            if peak_frame_ms >= max(budget_ms, 16.0) or slow_frames_with_shader >= 2
            else "medium"
        )
        anomalies.append(
            make_anomaly(
                "shader_burst.trace_compile_burst",
                "shader_burst",
                severity,
                "Shader compilation or pipeline creation burst",
                f"Recorded {shader_event_count} shader/pipeline slice(s) totaling {shader_total_wall_ms:.2f} ms wall time; {len(shader_burst_frames)} burst frame(s) (peak {peak_frame_ms:.2f} ms in one frame, {slow_frames_with_shader} over-budget frame(s) overlapped).",
                {
                    "shader_events": shader_event_count,
                    "total_wall_ms": _round(shader_total_wall_ms),
                    "by_phase_ms": shader_phase_ms,
                    "slow_frames_with_shader": slow_frames_with_shader,
                    "slow_frame_overlap_ms": _round(slow_shader_overlap_ms),
                    "burst_frames": shader_burst_frames[:top],
                },
                "Compare cold vs warm runs with tools/shader_stutter.py and evaluate async pipeline thresholds (APS5_ASYNC_PIPELINE_WORDS) or pipeline prebuild coverage.",
                magnitude_ratio=max(peak_frame_ms / max(budget_ms * 3.0, 1.0), slow_shader_overlap_ms / max(budget_ms * 8.0, 1.0)),
                limitations=[
                    "Standard traces do not carry individual shader identities; overlap measures wall time rather than causality.",
                    *([] if not incomplete_note else [incomplete_note]),
                ],
                source=source_label,
            )
        )

    frame_divisor = max(len(positive_frames), 1)
    memory_total_ms_per_frame = sum(memory_slice_totals.values()) / 1000.0 / frame_divisor
    memory_peak_ms = max((entry[0] / 1000.0 for entry in memory_slice_max.values()), default=0.0)
    if memory_total_ms_per_frame >= max(3.0, budget_ms * 0.2) or memory_peak_ms >= max(10.0, budget_ms * 0.75):
        all_mem_slices = [
            {
                "name": name,
                "ms_per_frame": _round(us / 1000.0 / frame_divisor),
                "max_ms": _round(memory_slice_max[name][0] / 1000.0),
                "thread": memory_slice_max[name][1],
                "slow_frame_overlap_ms": _round(memory_slow_overlap.get(name, 0.0) / 1000.0),
            }
            for name, us in sorted(memory_slice_totals.items(), key=lambda item: (-item[1], item[0]))
        ]
        lead_slice = all_mem_slices[0]["name"] if all_mem_slices else "unknown"
        severity = (
            "high"
            if memory_total_ms_per_frame >= max(budget_ms * 0.5, 8.0) or memory_peak_ms >= max(budget_ms * 2.0, 35.0)
            else "medium"
        )
        anomalies.append(
            make_anomaly(
                "memory_pressure.trace_storage_memory_slices",
                "memory_pressure",
                severity,
                "Storage-cache or memory transfer slices consuming frame time",
                f"Storage/memory slices averaged {memory_total_ms_per_frame:.2f} ms/frame (peak single slice {memory_peak_ms:.2f} ms in {lead_slice}).",
                {
                    "total_ms_per_frame": _round(memory_total_ms_per_frame),
                    "peak_slice_ms": _round(memory_peak_ms),
                    "top_slices": all_mem_slices[:top],
                },
                "Enable APS5_TRACE_FLUSH, APS5_TRACE_UPLOAD, or APS5_TRACE_STAGING to identify repeated storage-image writebacks, readbacks, or eviction thrash.",
                magnitude_ratio=max(memory_total_ms_per_frame / max(budget_ms, 1.0), memory_peak_ms / max(budget_ms * 2.5, 1.0)),
                limitations=[note for note in (incomplete_note,) if note],
                source=source_label,
            )
        )

    if summary:
        sum_anomalies, sum_warnings = _analyze_summary_record(summary, budget_ms, source_label + " (summary)")
        anomalies.extend(sum_anomalies)
        warnings.extend(sum_warnings)

    metrics = {
        "source": source_label,
        "frames": len(positive_frames),
        "window_ms": _round(base_digest.get("window_ms")),
        "trace_incomplete": incomplete,
        "frame_stats": stats,
        "over_budget_frames": diagnostics["over_budget"] if diagnostics else 0,
        "hitch_runs": diagnostics["runs"] if diagnostics else 0,
        "shader_summary": {
            "events": shader_event_count,
            "total_wall_ms": _round(shader_total_wall_ms),
            "by_phase_ms": shader_phase_ms,
            "burst_frames": len(shader_burst_frames),
            "slow_frames_with_shader": slow_frames_with_shader,
            "slow_frame_overlap_ms": _round(slow_shader_overlap_ms),
        },
        "memory_slice_ms_per_frame": _round(memory_total_ms_per_frame),
        "threads": base_digest.get("threads", []),
        "summary_present": summary is not None,
    }
    return metrics, anomalies, warnings


def _analyze_summary_record(record, budget_ms, source_label, include_frame_pacing=False):
    anomalies = []
    warnings = []

    if include_frame_pacing:
        frame_ms = record.get("frame_ms") or {}
        p50 = float(frame_ms.get("p50", 0.0))
        p90 = float(frame_ms.get("p90", 0.0))
        p99 = float(frame_ms.get("p99", 0.0))
        max_ms = float(frame_ms.get("max", 0.0))
        if p99 > budget_ms * 1.5 or max_ms >= max(budget_ms * 3.0, 50.0):
            severity = "critical" if p99 >= max(budget_ms * 3.0, 50.0) else "high" if p99 >= budget_ms * 2.0 else "medium"
            anomalies.append(
                make_anomaly(
                    "frame_pacing.summary_p99_spike",
                    "frame_pacing",
                    severity,
                    "Summary window frame-time tail spike",
                    f"Summary reports p50 {p50:.2f} / p90 {p90:.2f} / p99 {p99:.2f} / max {max_ms:.2f} ms vs {budget_ms:g} ms budget across {record.get('presents', 0)} presents.",
                    {
                        "budget_ms": budget_ms,
                        "presents": record.get("presents", 0),
                        "frame_ms": frame_ms,
                        "gpu_busy_ms_per_present": record.get("gpu_busy_ms_per_present"),
                    },
                    "Inspect the matching event trace with tools/trace_digest.py --budget-ms to attribute tail spikes to specific scopes.",
                    magnitude_ratio=(p99 - budget_ms) / max(budget_ms * 3.0, 1.0),
                    source=source_label,
                )
            )

    waits = trace_digest.gpu_write_waits_per_present(record)
    if waits is not None and (waits["ms"] >= 2.0 or waits["count"] >= 4.0):
        severity = "high" if waits["ms"] >= max(6.0, budget_ms * 0.4) or waits["count"] >= 12.0 else "medium"
        anomalies.append(
            make_anomaly(
                "queue_stall.gpu_write_waits",
                "queue_stall",
                severity,
                "CPU stalls waiting on GPU writes (CAPSYNC)",
                f"GPU-write waits averaged {waits['count']:.2f} waits/present and {waits['ms']:.2f} ms/present.",
                {"gpu_write_waits_per_present": waits},
                "Enable APS5_TRACE_CAPSYNC to inspect which guest memory ranges trigger CPU waits on in-flight GPU writes.",
                magnitude_ratio=max(waits["ms"] / max(budget_ms, 1.0), waits["count"] / 20.0),
                source=source_label,
            )
        )

    submits = trace_digest.submits_per_present(record)
    if submits is not None:
        total_submits = submits["total"]
        guest_wait = submits.get("guest_wait", 0.0)
        label_deadline = submits.get("label_deadline", 0.0)
        batch_cap = submits.get("batch_cap", 0.0)
        if total_submits >= 16.0 or guest_wait >= 2.0 or label_deadline >= 2.0 or batch_cap >= 4.0:
            severity = "high" if total_submits >= 40.0 or guest_wait >= 8.0 or label_deadline >= 8.0 else "medium"
            anomalies.append(
                make_anomaly(
                    "queue_stall.submit_fragmentation",
                    "queue_stall",
                    severity,
                    "Excessive GPU queue submissions per present",
                    f"Averaged {total_submits:.2f} submits/present (guest_wait {guest_wait:.2f}, label_deadline {label_deadline:.2f}, batch_cap {batch_cap:.2f}).",
                    {"submits_per_present": submits},
                    "Capture with APS5_TRACE_GPU_BATCH_DETAIL and check guest wait/label synchronization points fragmenting command batches.",
                    magnitude_ratio=max(total_submits / 60.0, (guest_wait + label_deadline) / 16.0),
                    source=source_label,
                )
            )

    transfers = trace_digest.transfer_mib_per_present(record)
    if transfers is not None and transfers["total"] >= 32.0:
        writeback_mib = sum(transfers.get(reason, 0.0) for reason in WRITEBACK_TRANSFER_REASONS)
        top_reasons = [
            {"reason": name, "mib_per_present": _round(value, 2)}
            for name, value in sorted(
                ((k, v) for k, v in transfers.items() if k != "total" and v > 0.0),
                key=lambda item: (-item[1], item[0]),
            )[:5]
        ]
        severity = "high" if transfers["total"] >= 128.0 or writeback_mib >= 48.0 else "medium"
        top_detail = f"; top: {top_reasons[0]['reason']} {top_reasons[0]['mib_per_present']:.2f} MiB" if top_reasons else ""
        anomalies.append(
            make_anomaly(
                "memory_pressure.transfer_bandwidth",
                "memory_pressure",
                severity,
                "High host/device memory transfer bandwidth per present",
                f"Moved {transfers['total']:.2f} MiB/present ({writeback_mib:.2f} MiB/present from writebacks/readbacks/detiling{top_detail}).",
                {
                    "total_mib_per_present": _round(transfers["total"], 2),
                    "writeback_readback_mib_per_present": _round(writeback_mib, 2),
                    "top_reasons": top_reasons,
                },
                "Check APS5_TRACE_FLUSH, APS5_TRACE_UPLOAD, and APS5_TRACE_BIGBUF for redundant host/device mirrors or storage-image evictions.",
                magnitude_ratio=transfers["total"] / 256.0,
                source=source_label,
            )
        )

    alloc_per_present = record.get("device_allocations_per_present")
    alloc_totals = record.get("device_allocations")
    if alloc_per_present:
        total_allocs_pp = sum(float(pool["allocations"]) for pool in alloc_per_present.values())
        total_alloc_mib_pp = sum(float(pool["allocated_bytes"]) for pool in alloc_per_present.values()) / MIB
        if total_allocs_pp >= 10.0 or total_alloc_mib_pp >= 16.0:
            severity = "high" if total_allocs_pp >= 50.0 or total_alloc_mib_pp >= 64.0 else "medium"
            anomalies.append(
                make_anomaly(
                    "memory_pressure.device_allocation_churn",
                    "memory_pressure",
                    severity,
                    "High Vulkan device allocation churn per present",
                    f"Device pools averaged {total_allocs_pp:.2f} allocations/present ({total_alloc_mib_pp:.2f} MiB/present).",
                    {
                        "allocations_per_present": _round(total_allocs_pp, 2),
                        "allocated_mib_per_present": _round(total_alloc_mib_pp, 2),
                        "pools": alloc_per_present,
                    },
                    "Inspect buffer_pool, reference_storage, and staging_shadow reuse policies to reduce per-frame allocation churn.",
                    magnitude_ratio=max(total_allocs_pp / 100.0, total_alloc_mib_pp / 128.0),
                    source=source_label,
                )
            )
    if alloc_totals:
        net_bytes = sum(int(pool["allocated_bytes"]) - int(pool["freed_bytes"]) for pool in alloc_totals.values())
        total_allocs = sum(int(pool["allocations"]) for pool in alloc_totals.values())
        total_frees = sum(int(pool["frees"]) for pool in alloc_totals.values())
        if net_bytes >= 64 * MIB and total_allocs > total_frees:
            net_mib = net_bytes / MIB
            anomalies.append(
                make_anomaly(
                    "memory_pressure.net_device_allocation_growth",
                    "memory_pressure",
                    "high" if net_mib >= 256.0 else "medium",
                    "Net device memory growth across capture window",
                    f"Net device allocations grew by {net_mib:.1f} MiB ({total_allocs} allocations vs {total_frees} frees across {len(alloc_totals)} pool(s)).",
                    {
                        "net_mib": _round(net_mib, 2),
                        "allocations": total_allocs,
                        "frees": total_frees,
                        "pools": alloc_totals,
                    },
                    "Capture periodic APS5_TRACE_SUMMARY_EVERY intervals to determine whether memory growth stabilizes after scene warmup or leaks continuously.",
                    magnitude_ratio=net_mib / 512.0,
                    limitations=["Short capture windows can include one-time warmup allocations."],
                    source=source_label,
                )
            )

    graphics_track = record.get("graphics_track")
    presents = record.get("presents", 0)
    if graphics_track and presents > 0:
        copy_mib_pp = graphics_track.get("Graphics.Copy.bytes", 0) / (presents * MIB)
        barriers_pp = sum(v for k, v in graphics_track.items() if k.startswith("Graphics.Barrier.")) / presents
        merged_pp = sum(v for k, v in graphics_track.items() if k.startswith("Graphics.BarrierMerged.")) / presents
        closes_pp = sum(v for k, v in graphics_track.items() if k.startswith("Graphics.RenderPass.Close.")) / presents
        if copy_mib_pp >= 32.0 or barriers_pp >= 80.0 or closes_pp >= 40.0:
            severity = "high" if copy_mib_pp >= 128.0 or barriers_pp >= 200.0 else "medium"
            anomalies.append(
                make_anomaly(
                    "memory_pressure.graphics_track_churn",
                    "memory_pressure",
                    severity,
                    "High render-pass close, barrier, or copy pressure",
                    f"Graphics track averaged {copy_mib_pp:.2f} copy MiB/present, {barriers_pp:.1f} barriers/present ({merged_pp:.1f} merged), and {closes_pp:.1f} render-pass closes/present.",
                    {
                        "copy_mib_per_present": _round(copy_mib_pp, 2),
                        "barriers_per_present": _round(barriers_pp, 2),
                        "merged_barriers_per_present": _round(merged_pp, 2),
                        "render_pass_closes_per_present": _round(closes_pp, 2),
                    },
                    "Inspect top render-pass close reasons in tools/trace_digest.py and review barrier merging with APS5_TRACE_BARRIERS.",
                    magnitude_ratio=max(copy_mib_pp / 200.0, barriers_pp / 300.0, closes_pp / 100.0),
                    source=source_label,
                )
            )

    return anomalies, warnings


def _analyze_intervals(interval_records, budget_ms, source_label):
    anomalies = []
    warnings = []
    digested = trace_digest.digest_intervals(interval_records)
    rows = digested["intervals"]
    if not rows:
        warnings.append(f"{source_label}: no interval records found.")
        return {"source": source_label, "interval_count": 0}, anomalies, warnings

    p99_values = [row["frame_ms"]["p99"] for row in rows]
    max_values = [row["frame_ms"]["max"] for row in rows]
    p50_values = [row["frame_ms"]["p50"] for row in rows]
    dropped_indices = [idx + 1 for idx, row in enumerate(rows) if row["trace_dropped"]]
    if dropped_indices:
        warnings.append(f"{source_label}: trace_dropped=true in interval(s) {', '.join(map(str, dropped_indices))}.")
        anomalies.append(
            make_anomaly(
                "data_quality.interval_trace_dropped",
                "data_quality",
                "medium",
                "Dropped trace events across periodic summary intervals",
                f"{len(dropped_indices)} of {len(rows)} interval(s) reported trace_dropped=true.",
                {"dropped_intervals": dropped_indices},
                "Reduce capture contention or increase APS5_TRACE_EVENTS when recording periodic intervals.",
                magnitude_ratio=len(dropped_indices) / len(rows),
                source=source_label,
            )
        )

    if digested["identity_changed_at"]:
        changed = [idx + 1 for idx in digested["identity_changed_at"]]
        warnings.append(f"{source_label}: capture identity changed at interval(s) {', '.join(map(str, changed))}.")
        anomalies.append(
            make_anomaly(
                "data_quality.interval_identity_changed",
                "data_quality",
                "low",
                "Capture identity or environment changed mid-file",
                f"Build, GPU, driver, resolution, or environment metadata changed at interval(s) {', '.join(map(str, changed))}.",
                {"identity_changed_at": changed},
                "Separate distinct runs into individual summary files before trend comparison.",
                magnitude_ratio=0.3,
                source=source_label,
            )
        )

    over_intervals = [
        {
            "interval": idx + 1,
            "start_s": row["start_s"],
            "end_s": row["end_s"],
            "p50_ms": row["frame_ms"]["p50"],
            "p99_ms": row["frame_ms"]["p99"],
            "max_ms": row["frame_ms"]["max"],
            "top_phase": row["top_phase"],
        }
        for idx, row in enumerate(rows)
        if row["frame_ms"]["p99"] > budget_ms * 1.5 or row["frame_ms"]["max"] >= max(budget_ms * 3.0, 50.0)
    ]
    if over_intervals:
        worst = max(over_intervals, key=lambda item: (item["p99_ms"], item["max_ms"]))
        severity = (
            "critical"
            if worst["p99_ms"] >= max(budget_ms * 3.0, 50.0)
            else "high"
            if worst["p99_ms"] >= budget_ms * 2.0 or len(over_intervals) >= max(2, len(rows) // 2)
            else "medium"
        )
        anomalies.append(
            make_anomaly(
                "frame_pacing.interval_p99_spikes",
                "frame_pacing",
                severity,
                "Periodic summary intervals show p99 frame-time spikes",
                f"{len(over_intervals)} of {len(rows)} interval(s) exceeded pacing thresholds; worst interval #{worst['interval']} ({worst['start_s']:.1f}-{worst['end_s']:.1f} s) hit p99 {worst['p99_ms']:.2f} ms, max {worst['max_ms']:.2f} ms.",
                {
                    "budget_ms": budget_ms,
                    "affected_intervals": len(over_intervals),
                    "total_intervals": len(rows),
                    "worst_intervals": sorted(over_intervals, key=lambda item: (-item["p99_ms"], -item["max_ms"], item["interval"]))[:5],
                },
                "Capture a focused APS5_TRACE_SECONDS window around the worst interval timestamps for slice-level attribution.",
                magnitude_ratio=(worst["p99_ms"] - budget_ms) / max(budget_ms * 3.0, 1.0),
                source=source_label,
            )
        )

    gpu_wait_ms = [row["gpu_write_waits_per_present"]["ms"] for row in rows if row.get("gpu_write_waits_per_present")]
    gpu_wait_cnt = [row["gpu_write_waits_per_present"]["count"] for row in rows if row.get("gpu_write_waits_per_present")]
    if gpu_wait_ms and (max(gpu_wait_ms) >= 2.0 or max(gpu_wait_cnt) >= 4.0):
        peak_ms = max(gpu_wait_ms)
        peak_cnt = max(gpu_wait_cnt)
        anomalies.append(
            make_anomaly(
                "queue_stall.interval_gpu_write_waits",
                "queue_stall",
                "high" if peak_ms >= max(6.0, budget_ms * 0.4) or peak_cnt >= 12.0 else "medium",
                "Sustained GPU-write waits across summary intervals",
                f"GPU-write waits peaked at {peak_ms:.2f} ms/present ({peak_cnt:.2f} waits/present) across {len(gpu_wait_ms)} reporting interval(s).",
                {
                    "peak_ms_per_present": _round(peak_ms),
                    "mean_ms_per_present": _round(sum(gpu_wait_ms) / len(gpu_wait_ms)),
                    "peak_count_per_present": _round(peak_cnt),
                },
                "Capture with APS5_TRACE_CAPSYNC during the spiking interval to isolate CPU readbacks stalling on GPU writes.",
                magnitude_ratio=max(peak_ms / max(budget_ms, 1.0), peak_cnt / 20.0),
                source=source_label,
            )
        )

    transfer_totals = [row["transfer_mib_per_present"]["total"] for row in rows if row.get("transfer_mib_per_present")]
    if transfer_totals and max(transfer_totals) >= 32.0:
        peak_mib = max(transfer_totals)
        mean_mib = sum(transfer_totals) / len(transfer_totals)
        anomalies.append(
            make_anomaly(
                "memory_pressure.interval_transfer_spikes",
                "memory_pressure",
                "high" if peak_mib >= 128.0 else "medium",
                "High transfer bandwidth across summary intervals",
                f"Memory transfers peaked at {peak_mib:.2f} MiB/present (mean {mean_mib:.2f} MiB/present).",
                {
                    "peak_mib_per_present": _round(peak_mib, 2),
                    "mean_mib_per_present": _round(mean_mib, 2),
                },
                "Export per-reason transfer columns with tools/trace_intervals_csv.py to identify which transfer path spikes.",
                magnitude_ratio=peak_mib / 256.0,
                source=source_label,
            )
        )

    alloc_growth_series = []
    for idx, row in enumerate(rows, 1):
        allocs = row.get("device_allocations")
        if allocs:
            net_mib = sum(int(p["allocated_bytes"]) - int(p["freed_bytes"]) for p in allocs.values()) / MIB
            alloc_growth_series.append((idx, net_mib))
    if len(alloc_growth_series) >= 3:
        positive_intervals = sum(1 for _, net_mib in alloc_growth_series if net_mib > 4.0)
        cumulative_net_mib = sum(net_mib for _, net_mib in alloc_growth_series)
        if positive_intervals >= 3 and cumulative_net_mib >= 64.0:
            anomalies.append(
                make_anomaly(
                    "memory_pressure.interval_allocation_drift",
                    "memory_pressure",
                    "high" if cumulative_net_mib >= 256.0 else "medium",
                    "Sustained net device allocation growth across intervals",
                    f"{positive_intervals} of {len(alloc_growth_series)} intervals grew by >4 MiB, accumulating {cumulative_net_mib:.1f} MiB net device allocations.",
                    {
                        "growing_intervals": positive_intervals,
                        "total_reporting_intervals": len(alloc_growth_series),
                        "cumulative_net_mib": _round(cumulative_net_mib, 2),
                    },
                    "Inspect pool-by-pool allocations/frees via tools/trace_digest.py on the summary JSONL for unreleased resources.",
                    magnitude_ratio=cumulative_net_mib / 512.0,
                    source=source_label,
                )
            )

    metrics = {
        "source": source_label,
        "interval_count": len(rows),
        "total_presents": sum(row["presents"] for row in rows),
        "span_s": _round(rows[-1]["end_s"] - rows[0]["start_s"]),
        "median_p50_ms": _round(nearest_rank_percentile(sorted(p50_values), 50.0)),
        "peak_p99_ms": _round(max(p99_values)),
        "peak_max_ms": _round(max(max_values)),
        "dropped_intervals": len(dropped_indices),
        "identity_changed": bool(digested["identity_changed_at"]),
    }
    return metrics, anomalies, warnings


def _analyze_run_report(report, budget_ms, source_label):
    run_report_summary.validate_report(report)
    anomalies = []
    warnings = []

    run = report["run"]
    coverage = report["coverage"]
    shaders = report["shaders"]
    stop = report["stop"]
    truncated = report["truncated"]
    game = report["game"]

    if run.get("recovered") or run.get("incomplete"):
        warnings.append(
            f"{source_label}: run report is {'recovered' if run.get('recovered') else 'incomplete'}; observations may be missing."
        )
        anomalies.append(
            make_anomaly(
                "data_quality.incomplete_run_report",
                "data_quality",
                "medium",
                "Run report marked incomplete or recovered",
                f"recovered={run.get('recovered')}, incomplete={run.get('incomplete')}.",
                {"recovered": run.get("recovered"), "incomplete": run.get("incomplete")},
                "Treat absent findings as incomplete coverage rather than proof of clean execution.",
                magnitude_ratio=0.5,
                source=source_label,
            )
        )

    truncated_nonzero = {k: v for k, v in truncated.items() if isinstance(v, int) and not isinstance(v, bool) and v > 0}
    if truncated_nonzero:
        warnings.append(f"{source_label}: truncated lists {truncated_nonzero}.")

    if stop.get("kind") != "none" or run.get("exit") != "clean":
        severity = "critical" if run.get("exit") in ("crash", "abort", "killed") else "high"
        anomalies.append(
            make_anomaly(
                "frame_pacing.abnormal_run_stop",
                "frame_pacing",
                severity,
                f"Run terminated abnormally ({stop.get('kind')})",
                f"Exit={run.get('exit')} at stage={run.get('stage')} after {run.get('seconds')} s ({run.get('framesPresented')} frames): {stop.get('message')}",
                {
                    "exit": run.get("exit"),
                    "exit_code": run.get("exitCode"),
                    "stage": run.get("stage"),
                    "frames_presented": run.get("framesPresented"),
                    "stop": stop,
                },
                "Triage the recorded stop reason and missing functions/unsupported shaders before tuning steady-state frame pacing.",
                magnitude_ratio=0.9 if severity == "critical" else 0.6,
                source=source_label,
            )
        )

    frame_ms = run.get("frameMs")
    longest = run.get("longestFrameMs")
    if isinstance(frame_ms, dict):
        p50 = frame_ms.get("p50")
        p90 = frame_ms.get("p90")
        p99 = frame_ms.get("p99")
        if run_report_summary.is_finite_number(p99) and p99 > budget_ms * 1.5:
            p50_str = f"{p50:.2f}" if run_report_summary.is_finite_number(p50) else "?"
            p90_str = f"{p90:.2f}" if run_report_summary.is_finite_number(p90) else "?"
            severity = "critical" if p99 >= max(budget_ms * 3.0, 50.0) else "high" if p99 >= budget_ms * 2.0 else "medium"
            anomalies.append(
                make_anomaly(
                    "frame_pacing.report_p99_spike",
                    "frame_pacing",
                    severity,
                    "Run report p99 frame time exceeds budget",
                    f"Run report recorded p50 {p50_str} / p90 {p90_str} / p99 {p99:.2f} ms"
                    + (f" (longest {longest:.2f} ms)" if run_report_summary.is_finite_number(longest) else "")
                    + f" vs {budget_ms:g} ms budget.",
                    {
                        "budget_ms": budget_ms,
                        "frame_ms": frame_ms,
                        "longest_frame_ms": longest,
                        "average_fps": run.get("averageFps"),
                        "frames_presented": run.get("framesPresented"),
                    },
                    "Capture an APS5_TRACE_FRAMES / APS5_TRACE_SECONDS trace to locate the scopes driving tail frame times.",
                    magnitude_ratio=(p99 - budget_ms) / max(budget_ms * 3.0, 1.0),
                    source=source_label,
                )
            )
    if run_report_summary.is_finite_number(longest) and longest >= max(budget_ms * 4.0, 80.0):
        anomalies.append(
            make_anomaly(
                "frame_pacing.report_longest_frame_stall",
                "frame_pacing",
                "high" if longest >= max(budget_ms * 6.0, 150.0) else "medium",
                "Extreme single-frame stall recorded in run report",
                f"Longest frame reached {longest:.2f} ms ({longest / budget_ms:.1f}x the {budget_ms:g} ms budget).",
                {
                    "longest_frame_ms": longest,
                    "budget_ms": budget_ms,
                    "average_fps": run.get("averageFps"),
                },
                "Correlate with shader compilation counts (slowCompiles) or capture an event trace over the hitch scene.",
                magnitude_ratio=longest / max(budget_ms * 10.0, 1.0),
                source=source_label,
            )
        )

    shader_metrics = None
    if coverage.get("shaders"):
        compiled = shaders.get("compiled", 0)
        failed = shaders.get("failed", 0)
        cache_hits = shaders.get("cacheHits")
        compile_ms = shaders.get("compileMs")
        slow_compiles = shaders.get("slowCompiles")
        hit_rate = None
        if isinstance(compiled, int) and isinstance(cache_hits, int) and compiled + cache_hits > 0:
            hit_rate = cache_hits / (compiled + cache_hits)
        shader_metrics = {
            "compiled": compiled,
            "failed": failed,
            "cache_hits": cache_hits,
            "cache_hit_rate": _round(hit_rate, 4),
            "compile_ms": _round(compile_ms),
            "slow_compiles": slow_compiles,
            "unsupported_count": len(shaders.get("unsupported", [])),
        }

        if failed > 0:
            anomalies.append(
                make_anomaly(
                    "shader_burst.report_shader_failures",
                    "shader_burst",
                    "high",
                    "Shader compilation failures recorded",
                    f"{failed} shader(s) failed to compile ({compiled} compiled).",
                    shader_metrics,
                    "Inspect unsupported shader instructions in the run report or enable APS5_TRACE_SKIPS.",
                    magnitude_ratio=min(1.0, failed / 10.0),
                    source=source_label,
                )
            )

        if (isinstance(slow_compiles, int) and slow_compiles > 0) or (
            run_report_summary.is_finite_number(compile_ms) and compile_ms >= 1000.0
        ):
            avg_compile = (compile_ms / compiled) if (run_report_summary.is_finite_number(compile_ms) and compiled > 0) else None
            severity = (
                "high"
                if (isinstance(slow_compiles, int) and slow_compiles >= 10)
                or (run_report_summary.is_finite_number(compile_ms) and compile_ms >= 5000.0)
                else "medium"
            )
            parts = []
            if isinstance(slow_compiles, int) and slow_compiles > 0:
                parts.append(f"{slow_compiles} slow compile(s)")
            if run_report_summary.is_finite_number(compile_ms):
                parts.append(f"{compile_ms:.1f} ms total compile time")
            if avg_compile is not None:
                parts.append(f"{avg_compile:.2f} ms/shader average")
            anomalies.append(
                make_anomaly(
                    "shader_burst.report_slow_compiles",
                    "shader_burst",
                    severity,
                    "Heavy shader compilation overhead in run report",
                    f"Run report recorded {', '.join(parts)} across {compiled} compiled shaders.",
                    {**shader_metrics, "avg_compile_ms": _round(avg_compile)},
                    "Verify shader disk cache warm hits across runs and evaluate APS5_ASYNC_PIPELINE_WORDS for large shaders.",
                    magnitude_ratio=max(
                        (slow_compiles or 0) / 20.0,
                        (compile_ms or 0.0) / 10000.0,
                    ),
                    source=source_label,
                )
            )

        if hit_rate is not None and compiled >= 20 and hit_rate < 0.5:
            anomalies.append(
                make_anomaly(
                    "shader_burst.low_shader_cache_hit_rate",
                    "shader_burst",
                    "medium",
                    "Low shader cache hit rate",
                    f"Shader cache hit rate was {hit_rate * 100.0:.1f}% ({cache_hits} hits vs {compiled} compiled).",
                    shader_metrics,
                    "Re-run on a warm cache and compare with tools/shader_stutter.py to separate cold-start compiles from cache key churn.",
                    magnitude_ratio=1.0 - hit_rate,
                    limitations=["First run with an empty shader cache naturally exhibits a low cache hit rate."],
                    source=source_label,
                )
            )

    metrics = {
        "source": source_label,
        "title_id": game.get("titleId"),
        "game_name": game.get("name"),
        "exit": run.get("exit"),
        "stage": run.get("stage"),
        "seconds": run.get("seconds"),
        "frames_presented": run.get("framesPresented"),
        "average_fps": run.get("averageFps"),
        "frame_ms": frame_ms,
        "longest_frame_ms": longest,
        "stop_kind": stop.get("kind"),
        "shaders": shader_metrics,
        "incomplete": bool(run.get("incomplete") or run.get("recovered")),
    }
    return metrics, anomalies, warnings


def _analyze_frame_timing(parsed, budget_ms, top, source_label):
    anomalies = []
    warnings = []

    if parsed["skipped_unterminated"]:
        warnings.append(
            f"{source_label}: skipped {parsed['skipped_unterminated']} unterminated [FrameTiming] line(s)."
        )
    if parsed["non_monotonic_flips"]:
        warnings.append(
            f"{source_label}: ignored {parsed['non_monotonic_flips']} non-monotonic flip timestamp delta(s)."
        )

    intervals = parsed["intervals"]
    durations_ms = [delta for _, _, delta in intervals]
    stats = frame_stats(durations_ms)
    stages = parsed["stages"]

    if parsed["frames"] == 0:
        warnings.append(f"{source_label}: no complete [FrameTiming] records found.")
    elif durations_ms:
        p50 = stats["p50_ms"] or 0.0
        p95 = stats["p95_ms"] or 0.0
        p99 = stats["p99_ms"] or 0.0
        max_ms = stats["max_ms"] or 0.0
        over_count = sum(1 for value in durations_ms if value > budget_ms)
        if p99 > budget_ms * 1.5 or p95 > budget_ms * 1.25:
            severity = "critical" if p99 >= max(budget_ms * 3.0, 50.0) else "high" if p99 >= budget_ms * 2.0 else "medium"
            anomalies.append(
                make_anomaly(
                    "frame_pacing.timing_log_flip_spikes",
                    "frame_pacing",
                    severity,
                    "Frame-timing log flip intervals spike above budget",
                    f"Flip intervals hit p50 {p50:.2f} / p95 {p95:.2f} / p99 {p99:.2f} / max {max_ms:.2f} ms vs {budget_ms:g} ms budget ({over_count}/{len(durations_ms)} intervals over budget).",
                    {
                        "budget_ms": budget_ms,
                        "frame_stats": stats,
                        "over_budget_intervals": over_count,
                        "top_stages": stages[:5],
                    },
                    "Rank stages over the spiking window using tools/frame_timing_report.py --from / --to.",
                    magnitude_ratio=(p99 - budget_ms) / max(budget_ms * 3.0, 1.0),
                    source=source_label,
                )
            )

    wait_stages = [
        row
        for row in stages
        if any(token in row["stage"].lower() for token in WAIT_TIMING_TOKENS)
        and ((row["ms_per_frame"] or 0.0) >= max(3.0, budget_ms * 0.2) or (row["max_ms"] or 0.0) >= max(budget_ms, 15.0))
    ]
    if wait_stages:
        worst = max(wait_stages, key=lambda row: (row["max_ms"] or 0.0, row["ms_per_frame"] or 0.0))
        severity = "high" if (worst["max_ms"] or 0.0) >= max(budget_ms * 2.0, 35.0) or (worst["ms_per_frame"] or 0.0) >= budget_ms * 0.5 else "medium"
        anomalies.append(
            make_anomaly(
                "queue_stall.timing_log_wait_stage",
                "queue_stall",
                severity,
                "Wait/sync stage spikes in frame-timing log",
                f"Stage {worst['stage']} averaged {worst['ms_per_frame']:.2f} ms/frame with peak call {worst['max_ms']:.2f} ms (line {worst['peak_line']}).",
                {"wait_stages": wait_stages[:top]},
                "Correlate this wait stage with GPU submissions and cross-queue dependencies in an event trace.",
                magnitude_ratio=max((worst["max_ms"] or 0.0) / max(budget_ms * 3.0, 1.0), (worst["ms_per_frame"] or 0.0) / max(budget_ms, 1.0)),
                source=source_label,
            )
        )

    shader_stages = [
        row
        for row in stages
        if any(token in row["stage"].lower() for token in SHADER_TIMING_TOKENS)
        and ((row["max_ms"] or 0.0) >= max(8.0, budget_ms * 0.5) or (row["ms_per_frame"] or 0.0) >= 2.0)
    ]
    if shader_stages:
        worst = max(shader_stages, key=lambda row: (row["max_ms"] or 0.0, row["ms_per_frame"] or 0.0))
        severity = "high" if (worst["max_ms"] or 0.0) >= max(budget_ms * 2.0, 35.0) else "medium"
        anomalies.append(
            make_anomaly(
                "shader_burst.timing_log_shader_stage",
                "shader_burst",
                severity,
                "Shader/pipeline stage spikes in frame-timing log",
                f"Stage {worst['stage']} peaked at {worst['max_ms']:.2f} ms (average {worst['ms_per_frame']:.2f} ms/frame, line {worst['peak_line']}).",
                {"shader_stages": shader_stages[:top]},
                "Compare cold and warm runs with tools/shader_stutter.py to check whether shader cache misses drive the spike.",
                magnitude_ratio=(worst["max_ms"] or 0.0) / max(budget_ms * 3.0, 1.0),
                source=source_label,
            )
        )

    total_bytes_per_frame = sum(row["bytes_per_frame"] or 0.0 for row in stages)
    total_mib_per_frame = total_bytes_per_frame / MIB
    mem_stages = [
        row
        for row in stages
        if (row["bytes_per_frame"] or 0.0) >= 8.0 * MIB
        or (
            is_memory_pressure_slice(row["stage"])
            and ((row["ms_per_frame"] or 0.0) >= 2.0 or (row["max_ms"] or 0.0) >= max(10.0, budget_ms * 0.6))
        )
    ]
    if total_mib_per_frame >= 32.0 or mem_stages:
        severity = "high" if total_mib_per_frame >= 128.0 else "medium"
        anomalies.append(
            make_anomaly(
                "memory_pressure.timing_log_transfer_stages",
                "memory_pressure",
                severity,
                "High data volume or storage/memory stage cost in frame-timing log",
                f"Logged stages moved {total_mib_per_frame:.2f} MiB/frame across {len(mem_stages)} flagged memory/transfer stage(s).",
                {
                    "total_mib_per_frame": _round(total_mib_per_frame, 2),
                    "memory_stages": mem_stages[:top],
                },
                "Inspect byte-heavy stages with tools/frame_timing_report.py --json and check APS5_TRACE_BIGBUF / APS5_TRACE_FLUSH.",
                magnitude_ratio=max(total_mib_per_frame / 256.0, 0.35),
                source=source_label,
            )
        )

    metrics = {
        "source": source_label,
        "frames": parsed["frames"],
        "flip_intervals": len(durations_ms),
        "frame_stats": stats,
        "stage_count": len(stages),
        "total_mib_per_frame": _round(total_mib_per_frame, 2),
        "top_stages": stages[:top],
    }
    return metrics, anomalies, warnings


def _analyze_memory_trace(events, top, source_label):
    anomalies = []
    warnings = []
    op_counts = collections.Counter()
    mapped_bytes = 0
    unmapped_bytes = 0
    reserved_bytes = 0
    churn_ops = 0
    region_ops = collections.Counter()

    for event in events:
        op_counts[event.operation] += 1
        if event.operation in MEMORY_MAP_OPS:
            mapped_bytes += event.size
        elif event.operation in MEMORY_UNMAP_OPS:
            unmapped_bytes += event.size
        elif event.operation.startswith("reserve"):
            reserved_bytes += event.size
        if event.operation in MEMORY_CHURN_OPS:
            churn_ops += 1
        bucket = event.address >> 21
        region_ops[bucket] += 1

    net_mapped_mib = (mapped_bytes - unmapped_bytes) / MIB
    mapped_mib = mapped_bytes / MIB
    all_hot_regions = [
        {"region_base": f"0x{(bucket << 21):x}", "events": count}
        for bucket, count in sorted(region_ops.items(), key=lambda item: (-item[1], item[0]))
    ]
    hottest = all_hot_regions[:top]

    if not events:
        warnings.append(f"{source_label}: no [memory] mapping events found.")
    else:
        lead_region = all_hot_regions[0]
        max_region_events = lead_region["events"]
        if len(events) >= 500 or churn_ops >= 200 or max_region_events >= 16:
            severity = "high" if churn_ops >= 1000 or max_region_events >= 64 else "medium"
            anomalies.append(
                make_anomaly(
                    "memory_pressure.mapping_churn",
                    "memory_pressure",
                    severity,
                    "High guest virtual-memory mapping churn",
                    f"Recorded {len(events)} mapping event(s) ({churn_ops} remap/protect/unmap ops; hottest 2 MiB region {lead_region['region_base']} had {max_region_events} ops).",
                    {
                        "total_events": len(events),
                        "churn_ops": churn_ops,
                        "operations": dict(sorted(op_counts.items())),
                        "hot_regions": hottest[:5],
                    },
                    f"Query the hottest guest range with tools/memory_trace_address.py {source_label} --address {lead_region['region_base']} --length 0x200000.",
                    magnitude_ratio=max(churn_ops / 1500.0, max_region_events / 100.0),
                    limitations=["Trace records attempted mapping operations; they do not confirm whether each operation succeeded."],
                    source=source_label,
                )
            )
        if net_mapped_mib >= 512.0:
            anomalies.append(
                make_anomaly(
                    "memory_pressure.net_guest_mapping_growth",
                    "memory_pressure",
                    "high" if net_mapped_mib >= 2048.0 else "medium",
                    "Large net active guest memory mappings",
                    f"Mapped {mapped_mib:.1f} MiB vs {unmapped_bytes / MIB:.1f} MiB unmapped (net +{net_mapped_mib:.1f} MiB; reservations tracked separately: {reserved_bytes / MIB:.1f} MiB).",
                    {
                        "mapped_mib": _round(mapped_mib, 2),
                        "unmapped_mib": _round(unmapped_bytes / MIB, 2),
                        "net_mapped_mib": _round(net_mapped_mib, 2),
                        "reserved_mib": _round(reserved_bytes / MIB, 2),
                    },
                    "Inspect persistent mappings with tools/memory_trace_address.py and compare against device allocation pools.",
                    magnitude_ratio=net_mapped_mib / 4096.0,
                    limitations=["Trace records attempted mapping operations; overlaps can count remapped ranges more than once."],
                    source=source_label,
                )
            )

    metrics = {
        "source": source_label,
        "total_events": len(events),
        "churn_ops": churn_ops,
        "mapped_mib": _round(mapped_mib, 2),
        "unmapped_mib": _round(unmapped_bytes / MIB, 2),
        "net_mapped_mib": _round(net_mapped_mib, 2),
        "reserved_mib": _round(reserved_bytes / MIB, 2),
        "operations": dict(sorted(op_counts.items())),
        "hot_regions": hottest[:5],
    }
    return metrics, anomalies, warnings


def _compute_health(anomalies, budget_ms, incomplete_evidence):
    counts = {level: 0 for level in ("critical", "high", "medium", "low")}
    raw_penalties = {category: 0 for category in CATEGORIES}
    for anomaly in anomalies:
        severity = anomaly["severity"]
        category = anomaly["category"]
        counts[severity] += 1
        raw_penalties[category] = raw_penalties.get(category, 0) + SEVERITY_PENALTY[severity]

    total_penalty = 0
    category_scores = {}
    for category in CATEGORIES:
        cap = CATEGORY_CAPS[category]
        capped = min(raw_penalties[category], cap)
        total_penalty += capped
        category_scores[category] = max(0, int(round(100.0 * (1.0 - capped / cap))))

    score = max(0, min(100, 100 - total_penalty))
    if score < 55 or counts["critical"] > 0:
        status = "critical"
    elif score < 85 or counts["high"] > 0 or counts["medium"] > 0:
        status = "degraded"
    else:
        status = "healthy"

    return {
        "score": score,
        "status": status,
        "budget_ms": budget_ms,
        "anomaly_counts": counts,
        "category_scores": category_scores,
        "incomplete_evidence": incomplete_evidence,
    }


def analyze_artifacts(
    *,
    trace=None,
    trace_label="trace",
    summary=None,
    intervals=None,
    intervals_label="intervals",
    window_summaries=None,
    window_summaries_label="summary",
    report=None,
    report_label="run_report",
    frame_timing=None,
    frame_timing_label="frame_timing",
    memory_events=None,
    memory_label="memory_trace",
    budget_ms=DEFAULT_BUDGET_MS,
    top=10,
    inputs=None,
):
    if not isinstance(budget_ms, (int, float)) or isinstance(budget_ms, bool) or not math.isfinite(budget_ms) or budget_ms <= 0:
        raise ValueError("budget_ms must be a positive finite number")
    if isinstance(top, bool) or not isinstance(top, int) or top < 0:
        raise ValueError("top must be a non-negative integer")

    anomalies = []
    warnings = []
    metrics = {}
    incomplete_evidence = False

    if trace is not None:
        trace_metrics, trace_anomalies, trace_warnings = _analyze_trace(trace, summary, budget_ms, top, trace_label)
        metrics["trace"] = trace_metrics
        anomalies.extend(trace_anomalies)
        warnings.extend(trace_warnings)
        if trace_metrics["trace_incomplete"]:
            incomplete_evidence = True

    if intervals:
        interval_metrics, interval_anomalies, interval_warnings = _analyze_intervals(intervals, budget_ms, intervals_label)
        metrics["intervals"] = interval_metrics
        anomalies.extend(interval_anomalies)
        warnings.extend(interval_warnings)
        if interval_metrics.get("dropped_intervals", 0) > 0:
            incomplete_evidence = True

    if window_summaries and trace is None:
        latest = window_summaries[-1]
        sum_anomalies, sum_warnings = _analyze_summary_record(
            latest,
            budget_ms,
            window_summaries_label,
            include_frame_pacing=True,
        )
        anomalies.extend(sum_anomalies)
        warnings.extend(sum_warnings)
        if latest.get("trace_dropped"):
            incomplete_evidence = True
            warnings.append(f"{window_summaries_label}: summary reports trace_dropped=true.")
        metrics["window_summary"] = {
            "source": window_summaries_label,
            "records": len(window_summaries),
            "presents": latest.get("presents"),
            "frame_ms": latest.get("frame_ms"),
            "gpu_busy_ms_per_present": latest.get("gpu_busy_ms_per_present"),
            "trace_dropped": bool(latest.get("trace_dropped")),
        }

    if report is not None:
        report_metrics, report_anomalies, report_warnings = _analyze_run_report(report, budget_ms, report_label)
        metrics["run_report"] = report_metrics
        anomalies.extend(report_anomalies)
        warnings.extend(report_warnings)
        if report_metrics["incomplete"]:
            incomplete_evidence = True

    if frame_timing is not None:
        ft_metrics, ft_anomalies, ft_warnings = _analyze_frame_timing(frame_timing, budget_ms, top, frame_timing_label)
        metrics["frame_timing"] = ft_metrics
        anomalies.extend(ft_anomalies)
        warnings.extend(ft_warnings)

    if memory_events is not None:
        mem_metrics, mem_anomalies, mem_warnings = _analyze_memory_trace(memory_events, top, memory_label)
        metrics["memory_trace"] = mem_metrics
        anomalies.extend(mem_anomalies)
        warnings.extend(mem_warnings)

    anomalies.sort(
        key=lambda item: (
            -item["impact_score"],
            -SEVERITY_RANK[item["severity"]],
            item["category"],
            item["id"],
            item["title"],
        )
    )

    top_bottlenecks = []
    for rank, item in enumerate(anomalies[:top], 1):
        ranked = {"rank": rank}
        ranked.update(item)
        top_bottlenecks.append(ranked)

    health = _compute_health(anomalies, budget_ms, incomplete_evidence)
    return {
        "schema_version": SCHEMA_VERSION,
        "format": REPORT_FORMAT,
        "health": health,
        "inputs": inputs or [],
        "metrics": metrics,
        "top_bottlenecks": top_bottlenecks,
        "bottlenecks_omitted": max(0, len(anomalies) - len(top_bottlenecks)),
        "anomalies": anomalies,
        "warnings": warnings,
    }


def render_markdown(result):
    health = result["health"]
    counts = health["anomaly_counts"]
    lines = [
        "# AnyPS5 Trace & Frame Health Report",
        "",
        f"- **Health status**: `{health['status'].upper()}` (score **{health['score']}/100**, target frame budget **{health['budget_ms']:g} ms**)",
        f"- **Anomalies**: {counts['critical']} critical, {counts['high']} high, {counts['medium']} medium, {counts['low']} low",
        f"- **Evidence completeness**: {'incomplete (check warnings)' if health['incomplete_evidence'] else 'complete'}",
    ]
    if result["inputs"]:
        input_parts = [f"{trace_digest.markdown_text(item['kind'])}: `{trace_digest.markdown_text(item['path'])}`" for item in result["inputs"]]
        lines.append("- **Inputs**: " + ", ".join(input_parts))

    lines.extend(
        [
            "",
            "## Category Health",
            "",
            "| Category | Score |",
            "|---|---|",
        ]
    )
    for category in CATEGORIES:
        lines.append(f"| {trace_digest.table_cell(category)} | {health['category_scores'][category]}/100 |")

    if result["warnings"]:
        lines.extend(["", "## Warnings & Caveats", ""])
        for warning in result["warnings"]:
            lines.append(f"- {trace_digest.markdown_text(warning)}")

    lines.extend(["", "## Top Ranked Bottlenecks", ""])
    bottlenecks = result["top_bottlenecks"]
    if not bottlenecks:
        lines.append("No anomalies exceeded health thresholds for the provided artifacts.")
    else:
        lines.extend(
            [
                "| Rank | Severity | Impact | Category | Bottleneck | Summary |",
                "|---|---|---|---|---|---|",
            ]
        )
        for item in bottlenecks:
            lines.append(
                f"| {item['rank']} | {trace_digest.table_cell(item['severity'].upper())} "
                f"| {item['impact_score']:.2f} | {trace_digest.table_cell(item['category'])} "
                f"| {trace_digest.table_cell(item['title'])} | {trace_digest.table_cell(item['summary'])} |"
            )
        if result["bottlenecks_omitted"]:
            lines.append("")
            lines.append(f"_{result['bottlenecks_omitted']} additional lower-ranked anomaly(ies) omitted by `--top`._")

        lines.extend(["", "### Recommended Next Steps", ""])
        for item in bottlenecks:
            lines.append(
                f"{item['rank']}. **{trace_digest.markdown_text(item['title'])}** (`{trace_digest.markdown_text(item['id'])}`): "
                f"{trace_digest.markdown_text(item['recommendation'])}"
            )
            for limitation in item.get("limitations", []):
                lines.append(f"   - _Caveat_: {trace_digest.markdown_text(limitation)}")

    metrics = result["metrics"]
    if "trace" in metrics:
        trace_m = metrics["trace"]
        fs = trace_m["frame_stats"]
        lines.extend(["", "## Event Trace Metrics", ""])
        lines.append(
            f"- **Frames**: {trace_m['frames']} positive intervals over {trace_m['window_ms']} ms"
            + (f" ({trace_m['over_budget_frames']} over budget in {trace_m['hitch_runs']} run(s))" if trace_m["frames"] else "")
        )
        if fs["p50_ms"] is not None:
            lines.append(
                f"- **Frame pacing**: p50 {fs['p50_ms']:.2f} ms, p90 {fs['p90_ms']:.2f} ms, "
                f"p95 {fs['p95_ms']:.2f} ms, p99 {fs['p99_ms']:.2f} ms, max {fs['max_ms']:.2f} ms "
                f"(avg {fs['average_fps']:.2f} FPS)"
            )
        sh = trace_m["shader_summary"]
        lines.append(
            f"- **Shader/pipeline activity**: {sh['events']} slice(s), {sh['total_wall_ms']:.2f} ms wall time, "
            f"{sh['burst_frames']} burst frame(s), {sh['slow_frame_overlap_ms']:.2f} ms overlapping over-budget frames"
        )
        lines.append(f"- **Storage/memory slices**: {trace_m['memory_slice_ms_per_frame']:.2f} ms/frame")

    if "intervals" in metrics:
        iv = metrics["intervals"]
        lines.extend(["", "## Periodic Summary Intervals", ""])
        if iv["interval_count"] > 0:
            lines.append(
                f"- **Intervals**: {iv['interval_count']} over {iv['span_s']} s ({iv['total_presents']} presents), "
                f"median p50 {iv['median_p50_ms']:.2f} ms, peak p99 {iv['peak_p99_ms']:.2f} ms, peak max {iv['peak_max_ms']:.2f} ms"
            )
        else:
            lines.append("- **Intervals**: 0")

    if "run_report" in metrics:
        rr = metrics["run_report"]
        lines.extend(["", "## Run Report Summary", ""])
        title = rr["game_name"] or "unknown"
        if rr["title_id"]:
            title = f"{title} ({rr['title_id']})"
        lines.append(
            f"- **Title**: {trace_digest.markdown_text(title)} | exit `{trace_digest.markdown_text(rr['exit'])}` "
            f"| stage `{trace_digest.markdown_text(rr['stage'])}` | frames {rr['frames_presented']}"
            + (f" | avg FPS {rr['average_fps']}" if rr["average_fps"] is not None else "")
        )
        if rr.get("shaders"):
            sh = rr["shaders"]
            rate_str = f", hit rate {sh['cache_hit_rate'] * 100.0:.1f}%" if sh["cache_hit_rate"] is not None else ""
            lines.append(
                f"- **Shaders**: {sh['compiled']} compiled, {sh['failed']} failed"
                + (f", {sh['cache_hits']} cache hits{rate_str}" if sh["cache_hits"] is not None else "")
                + (f", {sh['slow_compiles']} slow compiles" if sh["slow_compiles"] is not None else "")
            )

    if "frame_timing" in metrics:
        ft = metrics["frame_timing"]
        fs = ft["frame_stats"]
        lines.extend(["", "## Frame Timing Log", ""])
        lines.append(
            f"- **Logged flips**: {ft['frames']} ({ft['flip_intervals']} positive flip intervals), "
            f"logged stage data {ft['total_mib_per_frame']:.2f} MiB/frame"
        )
        if fs["p50_ms"] is not None:
            lines.append(
                f"- **Flip cadence**: p50 {fs['p50_ms']:.2f} ms, p95 {fs['p95_ms']:.2f} ms, "
                f"p99 {fs['p99_ms']:.2f} ms, max {fs['max_ms']:.2f} ms"
            )

    if "memory_trace" in metrics:
        mt = metrics["memory_trace"]
        lines.extend(["", "## Memory Trace Summary", ""])
        lines.append(
            f"- **Mapping events**: {mt['total_events']} total ({mt['churn_ops']} remap/protect/unmap), "
            f"mapped {mt['mapped_mib']:.1f} MiB, unmapped {mt['unmapped_mib']:.1f} MiB, "
            f"net {mt['net_mapped_mib']:.1f} MiB, reserved {mt['reserved_mib']:.1f} MiB"
        )

    return "\n".join(lines) + "\n"


def _write_stdout(text):
    if sys.stdout is None:
        return
    try:
        sys.stdout.write(text)
        sys.stdout.flush()
    except OSError as error:
        if not (isinstance(error, BrokenPipeError) or (sys.platform == "win32" and error.errno == errno.EINVAL)):
            raise
        redirected = False
        try:
            devnull = os.open(os.devnull, os.O_WRONLY)
        except OSError:
            devnull = None
        if devnull is not None:
            try:
                os.dup2(devnull, sys.stdout.fileno())
                redirected = True
            except (AttributeError, OSError, ValueError):
                pass
            finally:
                os.close(devnull)
        if not redirected:
            sys.stdout = io.StringIO()


def _positive_budget(value):
    try:
        budget = float(value)
    except ValueError:
        raise argparse.ArgumentTypeError("frame budget must be positive and finite below 1e300") from None
    if not math.isfinite(budget) or not 0.0 < budget < 1e300:
        raise argparse.ArgumentTypeError("frame budget must be positive and finite below 1e300")
    return budget


def _nonnegative_int(value):
    try:
        number = int(value)
    except ValueError:
        raise argparse.ArgumentTypeError("must be a non-negative integer") from None
    if number < 0:
        raise argparse.ArgumentTypeError("must be a non-negative integer")
    return number


def _same_path(first, second):
    try:
        if first.absolute() == second.absolute():
            return True
        if first.exists() and second.exists() and first.samefile(second):
            return True
    except OSError:
        return False
    return False


def main(argv=None):
    for stream in (sys.stdout, sys.stderr):
        if hasattr(stream, "reconfigure"):
            stream.reconfigure(encoding="utf-8", errors="backslashreplace")

    parser = argparse.ArgumentParser(
        description=(
            "Analyze AnyPS5 event traces, summary JSONL intervals, version-1 run reports, "
            "frame-timing logs, and memory traces for pacing, queue-stall, shader-burst, "
            "and memory-pressure anomalies."
        )
    )
    parser.add_argument(
        "inputs",
        nargs="*",
        type=Path,
        help="artifact file(s) or a capture directory (auto-detected by format)",
    )
    parser.add_argument("--trace", type=Path, help="event trace file (aps5-trace-*.json.gz or .json)")
    parser.add_argument("--summary", type=Path, help="summary JSONL matching --trace (default: sibling aps5-summary.jsonl)")
    parser.add_argument("--intervals", type=Path, help="periodic summary JSONL from APS5_TRACE_SUMMARY_EVERY")
    parser.add_argument("--report", type=Path, help="AnyPS5 version-1 run report (anyps5-report.json)")
    parser.add_argument("--frame-timing", type=Path, help="frame-timing.log from APS5_ENABLE_TIMING_LOG")
    parser.add_argument("--memory-log", type=Path, help="APS5_TRACE_MEMORY log file")
    parser.add_argument(
        "--thread",
        action="append",
        default=[],
        metavar="NAME",
        help="filter event trace tracks to this exact thread name (repeatable)",
    )
    parser.add_argument(
        "--budget-ms",
        type=_positive_budget,
        default=DEFAULT_BUDGET_MS,
        help=f"target frame budget in milliseconds (default: {DEFAULT_BUDGET_MS})",
    )
    parser.add_argument(
        "--top",
        type=_nonnegative_int,
        default=10,
        help="maximum ranked bottlenecks and detail rows to report (default: 10)",
    )
    parser.add_argument(
        "--format",
        choices=("markdown", "json"),
        default="markdown",
        help="output format (default: markdown)",
    )
    parser.add_argument("--json", action="store_true", help="shorthand for --format json")
    parser.add_argument("-o", "--output", type=Path, help="write report to file instead of stdout")
    parser.add_argument(
        "--fail-on",
        choices=("none", "low", "medium", "high", "critical"),
        default="none",
        help="exit with code 1 when any detected anomaly meets or exceeds this severity",
    )

    options = parser.parse_args(argv)
    output_format = "json" if options.json else options.format

    trace_path = options.trace
    summary_path = options.summary
    intervals_path = options.intervals
    report_path = options.report
    frame_timing_path = options.frame_timing
    memory_log_path = options.memory_log

    expanded_inputs = []
    try:
        for item in options.inputs:
            if item.is_dir():
                expanded_inputs.extend(discover_directory_artifacts(item))
            else:
                expanded_inputs.append(item)

        if not any((expanded_inputs, trace_path, summary_path, intervals_path, report_path, frame_timing_path, memory_log_path)):
            parser.error("provide at least one input artifact or capture directory")

        for item in expanded_inputs:
            if not item.exists():
                raise FileNotFoundError(f"input not found: {item}")
            kind = _peek_json_kind(item)
            if kind == "trace":
                if trace_path is not None:
                    raise ValueError(f"multiple event traces provided ({trace_path} and {item})")
                trace_path = item
            elif kind == "jsonl":
                if intervals_path is None:
                    intervals_path = item
                elif summary_path is None:
                    summary_path = item
                else:
                    raise ValueError(f"multiple JSONL summary files provided ({intervals_path} and {item})")
            elif kind == "report":
                if report_path is not None:
                    raise ValueError(f"multiple run reports provided ({report_path} and {item})")
                report_path = item
            elif kind == "frame_timing":
                if frame_timing_path is not None:
                    raise ValueError(f"multiple frame-timing logs provided ({frame_timing_path} and {item})")
                frame_timing_path = item
            elif kind == "memory_log":
                if memory_log_path is not None:
                    raise ValueError(f"multiple memory trace logs provided ({memory_log_path} and {item})")
                memory_log_path = item

        if options.thread and trace_path is None:
            raise ValueError("--thread requires an event trace input")
        if summary_path is not None and trace_path is None:
            if intervals_path is not None:
                raise ValueError("--summary requires --trace when --intervals is also given")
            intervals_path = summary_path

        input_paths = [
            path
            for path in (trace_path, summary_path, intervals_path, report_path, frame_timing_path, memory_log_path)
            if path is not None
        ]
        if options.output is not None:
            for source_path in input_paths:
                if _same_path(options.output, source_path):
                    raise ValueError(f"output path must not overwrite input artifact: {source_path}")

        recorded_inputs = []
        trace_obj = None
        summary_obj = None
        if trace_path is not None:
            try:
                trace_obj = trace_digest.load_trace(trace_path)
            except zlib.error as error:
                raise ValueError(f"{trace_path}: invalid gzip data: {error}") from error
            if options.thread:
                trace_obj.select_threads(options.thread)
            recorded_inputs.append({"kind": "trace", "path": trace_path.name})

            explicit_summary = summary_path
            if explicit_summary is not None:
                resolved_summary = trace_digest.resolve_summary_path(explicit_summary)
                if not resolved_summary.is_file():
                    raise ValueError(f"summary file not found: {explicit_summary}")
                summary_obj = trace_digest.load_summary(explicit_summary, trace_path)
                if summary_obj is None:
                    raise ValueError(f"{explicit_summary}: no summary record for {trace_path.name}")
                recorded_inputs.append({"kind": "summary", "path": explicit_summary.name})
            else:
                summary_obj = trace_digest.load_summary(None, trace_path)
                if summary_obj is None and intervals_path is not None:
                    summary_obj = trace_digest.load_summary(intervals_path, trace_path)
                if summary_obj is not None:
                    sibling = trace_path.with_name("aps5-summary.jsonl")
                    source_name = sibling.name if sibling.exists() else (intervals_path.name if intervals_path else "aps5-summary.jsonl")
                    recorded_inputs.append({"kind": "summary", "path": source_name})

        interval_records = None
        window_records = None
        if intervals_path is not None:
            interval_records, window_records = load_jsonl_records(intervals_path)
            if interval_records:
                recorded_inputs.append({"kind": "intervals", "path": intervals_path.name})
            elif window_records and trace_obj is None:
                recorded_inputs.append({"kind": "window_summary", "path": intervals_path.name})
            elif not interval_records and not window_records:
                recorded_inputs.append({"kind": "intervals", "path": intervals_path.name})

        report_obj = None
        if report_path is not None:
            report_obj = run_report_summary.read_named_report(report_path)
            run_report_summary.validate_report(report_obj)
            recorded_inputs.append({"kind": "run_report", "path": report_path.name})

        frame_timing_obj = None
        if frame_timing_path is not None:
            frame_timing_obj = load_frame_timing_log(frame_timing_path)
            recorded_inputs.append({"kind": "frame_timing", "path": frame_timing_path.name})

        memory_events_obj = None
        if memory_log_path is not None:
            memory_events_obj = load_memory_trace_log(memory_log_path)
            recorded_inputs.append({"kind": "memory_trace", "path": memory_log_path.name})

        result = analyze_artifacts(
            trace=trace_obj,
            trace_label=trace_path.name if trace_path else "trace",
            summary=summary_obj,
            intervals=interval_records,
            intervals_label=intervals_path.name if intervals_path else "intervals",
            window_summaries=window_records,
            window_summaries_label=intervals_path.name if intervals_path else "summary",
            report=report_obj,
            report_label=report_path.name if report_path else "run_report",
            frame_timing=frame_timing_obj,
            frame_timing_label=frame_timing_path.name if frame_timing_path else "frame_timing",
            memory_events=memory_events_obj,
            memory_label=memory_log_path.name if memory_log_path else "memory_trace",
            budget_ms=options.budget_ms,
            top=options.top,
            inputs=recorded_inputs,
        )

        rendered = (
            json.dumps(result, indent=2, ensure_ascii=False) + "\n"
            if output_format == "json"
            else render_markdown(result)
        )
        if options.output is not None:
            options.output.parent.mkdir(parents=True, exist_ok=True)
            options.output.write_text(rendered, encoding="utf-8", errors="backslashreplace")
        else:
            _write_stdout(rendered)
    except (
        EOFError,
        OSError,
        ValueError,
        KeyError,
        TypeError,
        RecursionError,
        zlib.error,
        gzip.BadGzipFile,
    ) as error:
        print(f"FAIL: {error}", file=sys.stderr)
        return 2

    if options.fail_on != "none":
        threshold = SEVERITY_RANK[options.fail_on]
        if any(SEVERITY_RANK[item["severity"]] >= threshold for item in result["anomalies"]):
            return 1
    return 0


if __name__ == "__main__":
    sys.exit(main())
