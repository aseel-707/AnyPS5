import argparse
import bisect
import collections
import gzip
import json
import math
import os
import re
import statistics
import subprocess
import sys
import zlib
from pathlib import Path

TOOLS_DIR = Path(__file__).resolve().parent
if str(TOOLS_DIR) not in sys.path:
    sys.path.insert(0, str(TOOLS_DIR))

import experiment_runner
import trace_diff
import trace_digest

DEFAULT_SWITCHES_PATH = TOOLS_DIR / "cause_switches.json"
DEFAULT_RUNNER_PATH = TOOLS_DIR / "experiment_runner.py"
DEFAULT_TOP = 3
DEFAULT_TOP_OVERALL = 3
DEFAULT_MIN_WAIT_MS = 5.0
DEFAULT_MIN_SAVING_MS = 5.0
DEFAULT_MIN_SAVING_PCT = 2.0
DEFAULT_REPEATS = 2
DEFAULT_METRIC_WINDOW = "305:420"
DEFAULT_METRIC = "305_420"
VALID_METRICS = ("180_200", "200_240", "240_300")
WAIT_OR_FINISH_TIMERS = frozenset({"Recorder.FinishUpTo", "Recorder.Sync"})
FORBIDDEN_TIMED_ENV_PREFIXES = ("APS5_TRACE", "ANYPS5_TRACE", "APS5_CAPTURE_TRACE", "APS5_SAMPLE_")
WAIT_REASON_PREFIXES = (
    "Recorder.SyncThrough.wait.",
    "GpuMutex.wait.",
    "Recorder.Batch.wait.",
    "Driver.WorkerWait.",
    "Driver.MemoryWait.blocked.",
    "Driver.MemoryWait.entry.",
    "Driver.LandingWait.blocked.",
    "Driver.LandingWait.entry.",
    "DrawPipeline.Drain.",
)
TIMER_SOURCE_FILES = {
    "Recorder.SyncThrough.wait": "core/libs/prx/libSceAgcDriver/Graphics/src/Recorder.cpp",
    "Recorder.SyncThrough": "core/libs/prx/libSceAgcDriver/Graphics/src/Recorder.cpp",
    "Recorder.FinishUpTo": "core/libs/prx/libSceAgcDriver/Graphics/src/Recorder.cpp",
    "Recorder.WaitSerial": "core/libs/prx/libSceAgcDriver/Graphics/src/Recorder.cpp",
    "Recorder.WaitSerialFor": "core/libs/prx/libSceAgcDriver/Graphics/src/Recorder.cpp",
    "Recorder.Sync": "core/libs/prx/libSceAgcDriver/Graphics/src/Recorder.cpp",
    "Recorder.Batch.wait": "core/libs/prx/libSceAgcDriver/Graphics/src/Recorder.cpp",
    "Graphics.Draw.index_wait": "core/libs/prx/libSceAgcDriver/Graphics/src/Recorder.cpp",
    "Graphics.Wait": "core/libs/prx/libSceAgcDriver/Graphics/src/Resources.cpp",
    "GpuMutex.wait": "core/libs/prx/libSceAgcDriver/Execution/src/GuestMemory.cpp",
    "Vulkan.CheckColdIndirectArguments": "core/libs/prx/libSceAgcDriver/Execution/src/VulkanDevice.cpp",
    "Vulkan.BindlessPresentWait": "core/libs/prx/libSceAgcDriver/Execution/src/VulkanDevice.cpp",
    "GuestBuffer.UploadGpuWait": "core/libs/prx/libSceAgcDriver/Graphics/src/GuestBufferMemory.cpp",
    "Driver.FinisherDrain": "core/libs/prx/libSceAgcDriver/Execution/src/Driver/Packets/PacketExecution.cpp",
    "Driver.MemoryWait.blocked": "core/libs/prx/libSceAgcDriver/Execution/src/Driver/Synchronization/WaitMemory.cpp",
    "Driver.MemoryWait.entry": "core/libs/prx/libSceAgcDriver/Execution/src/Driver/Synchronization/WaitMemory.cpp",
    "Driver.LandingWait.blocked": "core/libs/prx/libSceAgcDriver/Execution/src/Driver/Synchronization/WaitMemory.cpp",
    "Driver.LandingWait.entry": "core/libs/prx/libSceAgcDriver/Execution/src/Driver/Synchronization/WaitMemory.cpp",
    "DrawPipeline.Drain": "core/libs/prx/libSceAgcDriver/Execution/src/Driver/Draw/DrawPipeline.cpp",
    "VideoOut.Readiness": "core/libs/prx/libSceVideoOut/src/VideoOutDriver.cpp",
}
REQUIRED_SWITCH_KEYS = (
    "timer",
    "reason",
    "environment",
    "value_a",
    "value_b",
    "source_file",
    "changes_pipelines",
    "safe_for_play",
    "description",
)


class TraceAnalysisError(ValueError):
    pass


def split_timer_and_reason(name):
    for prefix in WAIT_REASON_PREFIXES:
        if name.startswith(prefix):
            return prefix[:-1], name[len(prefix):]
    return name, None


def _is_tracked_wait(name):
    if trace_diff.is_worker_wait(name):
        return False
    return trace_digest.is_wait(name) or name in WAIT_OR_FINISH_TIMERS


def _frames_overlapping(frame_starts, frame_ends, begin, end):
    if end <= begin or not frame_starts:
        return ()
    first = bisect.bisect_right(frame_ends, begin)
    last = bisect.bisect_left(frame_starts, end)
    if first >= last:
        return ()
    return range(first, last)


def _switch_contexts_by_timer(switches):
    mapping = collections.defaultdict(set)
    for entry in switches or ():
        context = entry.get("context")
        if context:
            mapping[(entry["timer"], entry.get("reason"))].add(context)
    return mapping


def rank_trace_waits(trace_path, *, frame_window=None, top=DEFAULT_TOP, switches=None):
    if switches is None:
        switches = load_cause_switches() if DEFAULT_SWITCHES_PATH.is_file() else ()
    switch_contexts = _switch_contexts_by_timer(switches)
    path = Path(trace_path)
    try:
        trace = trace_digest.load_trace(path, include_batches=False)
    except (OSError, EOFError, gzip.BadGzipFile, zlib.error, ValueError) as error:
        raise TraceAnalysisError(f"{path}: {error}") from error

    if trace.losses:
        total_lost = sum(lost for _, _, lost in trace.losses)
        threads_text = ", ".join(sorted({trace.name(tid) for tid, _, _ in trace.losses}))
        raise TraceAnalysisError(
            f"{path}: trace lost {total_lost} event(s) on {threads_text}; cannot rank waits reliably"
        )

    selected = None
    if frame_window is not None:
        try:
            selected = trace_diff.select_scene_presents(trace, path, frame_window)
        except trace_diff.FrameWindowError as error:
            raise TraceAnalysisError(str(error)) from error

    frames = [frame for frame in trace.frames(None) if frame[2] > frame[1]]
    if not frames:
        raise TraceAnalysisError(f"{path}: no complete frames in the selected window")

    diag = trace_diff.capture_diagnostics(trace, frames)
    frame_ms = diag["frame_ms"]
    active_covered_ms = diag["active_covered_ms"]
    unexplained_ms = max(0.0, frame_ms - active_covered_ms)

    win_start = frames[0][1]
    win_end = frames[-1][2]
    frame_count = len(frames)
    frame_starts = [frame[1] for frame in frames]
    frame_ends = [frame[2] for frame in frames]

    groups = {}
    threads_wait = {}

    def finalize(thread_name, entry):
        _, c_begin, c_end, name, is_wait_slice, child_wait_intervals, outer_contexts = entry
        if not is_wait_slice or c_end <= c_begin:
            return
        child_us = trace_diff.interval_union_us(child_wait_intervals)
        self_us = max((c_end - c_begin) - child_us, 0.0)
        if self_us <= 0.0:
            return
        timer, reason = split_timer_and_reason(name)
        candidate_contexts = set(switch_contexts.get((timer, reason), ()))
        if reason is not None:
            candidate_contexts.update(switch_contexts.get((timer, None), ()))
        matched_context = None
        if candidate_contexts:
            for ctx in reversed(outer_contexts):
                if ctx in candidate_contexts:
                    matched_context = ctx
                    break
        key = (thread_name, timer, reason, matched_context)
        acc = groups.get(key)
        if acc is None:
            acc = {
                "total_us": 0.0,
                "count": 0,
                "max_single_us": 0.0,
                "context_us": collections.defaultdict(float),
                "frames": set(),
            }
            groups[key] = acc
        acc["total_us"] += self_us
        acc["count"] += 1
        if self_us > acc["max_single_us"]:
            acc["max_single_us"] = self_us
        for ctx in set(outer_contexts):
            acc["context_us"][ctx] += self_us
        for idx in _frames_overlapping(frame_starts, frame_ends, c_begin, c_end):
            acc["frames"].add(idx)

    for tid, slices in trace.slices.items():
        thread_name = trace.name(tid)
        if thread_name == "gpu":
            continue
        stack = []
        thread_wait_intervals = []
        for ts, dur, name, _, _ in slices:
            start_ns_key = round(ts * 1000)
            while stack and start_ns_key >= stack[-1][0]:
                finalize(thread_name, stack.pop())
            c_begin = max(ts, win_start)
            c_end = min(ts + dur, win_end)
            tracked_wait = _is_tracked_wait(name)
            if tracked_wait and c_end > c_begin:
                thread_wait_intervals.append((c_begin, c_end))
                for ancestor in reversed(stack):
                    if ancestor[4]:
                        p_begin = max(c_begin, ancestor[1])
                        p_end = min(c_end, ancestor[2])
                        if p_end > p_begin:
                            ancestor[5].append((p_begin, p_end))
                        break
            outer_contexts = [item[3] for item in stack if not trace_diff.is_worker_wait(item[3])]
            end_ns_key = start_ns_key + round(dur * 1000)
            stack.append([end_ns_key, c_begin, c_end, name, tracked_wait, [], outer_contexts])
        while stack:
            finalize(thread_name, stack.pop())
        wait_ms = trace_diff.interval_union_us(thread_wait_intervals) / 1000.0 / frame_count
        threads_wait[thread_name] = round(wait_ms, 3)

    suspects = []
    for (thread_name, timer, reason, matched_context), acc in groups.items():
        ms_per_frame = acc["total_us"] / 1000.0 / frame_count
        contexts = [
            ctx
            for ctx, _ in sorted(acc["context_us"].items(), key=lambda item: (-item[1], item[0]))
        ]
        suspects.append(
            {
                "thread": thread_name,
                "timer": timer,
                "reason": reason,
                "matched_context": matched_context,
                "contexts": contexts,
                "ms_per_frame": round(ms_per_frame, 3),
                "count": acc["count"],
                "frames_hit": len(acc["frames"]),
                "max_single_ms": round(acc["max_single_us"] / 1000.0, 3),
                "source_file": TIMER_SOURCE_FILES.get(timer, "unknown"),
                "kind": "wait or finish work" if timer in WAIT_OR_FINISH_TIMERS else "wait",
            }
        )

    suspects.sort(
        key=lambda item: (
            -item["ms_per_frame"],
            item["thread"],
            item["timer"],
            item["reason"] or "",
            item["matched_context"] or "",
        )
    )
    for rank, item in enumerate(suspects, 1):
        item["rank"] = rank
    if top is not None and top >= 0:
        suspects = suspects[:top]

    sorted_threads = [
        {"thread": name, "wait_ms_per_frame": value}
        for name, value in sorted(threads_wait.items(), key=lambda item: (-item[1], item[0]))
    ]

    return {
        "trace": str(path),
        "frame_window": selected,
        "frame_count": frame_count,
        "frame_ms": round(frame_ms, 3),
        "active_covered_ms": round(active_covered_ms, 3),
        "unexplained_ms": round(unexplained_ms, 3),
        "threads": sorted_threads,
        "suspects": suspects,
    }


def load_cause_switches(path=DEFAULT_SWITCHES_PATH):
    switches_path = Path(path)
    entries = json.loads(switches_path.read_text(encoding="utf-8"))
    if not isinstance(entries, list):
        raise ValueError(f"{switches_path}: expected a JSON array")
    validated = []
    for index, entry in enumerate(entries):
        if not isinstance(entry, dict):
            raise ValueError(f"{switches_path}: entry {index} must be an object")
        for key in REQUIRED_SWITCH_KEYS:
            if key not in entry:
                raise ValueError(f"{switches_path}: entry {index} missing required key {key!r}")
        if not isinstance(entry["timer"], str) or not entry["timer"]:
            raise ValueError(f"{switches_path}: entry {index} timer must be a non-empty string")
        if entry["reason"] is not None and not isinstance(entry["reason"], str):
            raise ValueError(f"{switches_path}: entry {index} reason must be a string or null")
        if entry.get("context") is not None and not isinstance(entry.get("context"), str):
            raise ValueError(f"{switches_path}: entry {index} context must be a string or null")
        if not isinstance(entry["environment"], str) or not entry["environment"]:
            raise ValueError(f"{switches_path}: entry {index} environment must be a non-empty string")
        if entry["value_a"] is not None and not isinstance(entry["value_a"], str):
            raise ValueError(f"{switches_path}: entry {index} value_a must be a string or null")
        if entry["value_b"] is not None and not isinstance(entry["value_b"], str):
            raise ValueError(f"{switches_path}: entry {index} value_b must be a string or null")
        if not isinstance(entry["source_file"], str) or not entry["source_file"]:
            raise ValueError(f"{switches_path}: entry {index} source_file must be a non-empty string")
        if not isinstance(entry["changes_pipelines"], bool):
            raise ValueError(f"{switches_path}: entry {index} changes_pipelines must be a boolean")
        if not isinstance(entry["safe_for_play"], bool):
            raise ValueError(f"{switches_path}: entry {index} safe_for_play must be a boolean")
        if not isinstance(entry["description"], str) or not entry["description"]:
            raise ValueError(f"{switches_path}: entry {index} description must be a non-empty string")
        validated.append(dict(entry))
    return validated


def match_switch(suspect, switches):
    exact_matches = []
    context_fallback = []
    contexts = suspect.get("contexts") or []
    for entry in switches:
        entry_reason = entry["reason"]
        entry_context = entry.get("context")
        if suspect["timer"] == entry["timer"]:
            if entry_reason is not None and suspect["reason"] != entry_reason:
                continue
            if entry_context is not None:
                if "matched_context" in suspect:
                    if suspect["matched_context"] != entry_context:
                        continue
                elif entry_context not in contexts:
                    continue
            score = 2 if entry_context is not None else 1
            reason_score = 1 if entry_reason is not None else 0
            exact_matches.append((score, reason_score, entry))
        elif entry_context is not None and suspect["timer"] == entry_context:
            if entry_reason is None or suspect["reason"] in (None, entry_reason):
                context_fallback.append(entry)
    if exact_matches:
        exact_matches.sort(key=lambda item: (-item[0], -item[1]))
        return exact_matches[0][2]
    if context_fallback:
        return context_fallback[0]
    return None


def switch_experiment_key(switch):
    return (switch["environment"], switch["value_a"], switch["value_b"])


def select_suspects(ranked_suspects, switches, *, top=DEFAULT_TOP, top_overall=DEFAULT_TOP_OVERALL, min_wait_ms=DEFAULT_MIN_WAIT_MS):
    matched = []
    for suspect in ranked_suspects:
        sw = match_switch(suspect, switches)
        eligible = sw is not None and suspect["ms_per_frame"] >= min_wait_ms
        below_min_wait = sw is not None and suspect["ms_per_frame"] < min_wait_ms
        matched.append({"suspect": suspect, "switch": sw, "eligible": eligible, "below_min_wait": below_min_wait})

    overall_indices = set(range(min(max(0, int(top_overall)), len(matched))))
    switched_eligible = [idx for idx, item in enumerate(matched) if item["eligible"]]
    selected_switched = set(switched_eligible[:max(0, int(top))])
    omitted_switched_count = max(0, len(switched_eligible) - len(selected_switched))
    selected_indices = sorted(overall_indices | selected_switched)

    selected = []
    for idx in selected_indices:
        item = matched[idx]
        selected.append(
            {
                "suspect": item["suspect"],
                "switch": item["switch"],
                "run_experiment": idx in selected_switched,
                "below_min_wait": item["below_min_wait"],
            }
        )
    return {
        "selected": selected,
        "omitted_switched_count": omitted_switched_count,
    }


def planned_game_starts(repeats):
    return 2 + 2 * int(repeats)


def _validate_env_common(env_common):
    parsed = experiment_runner.parse_kv_list(env_common)
    for key in parsed:
        if key.startswith(FORBIDDEN_TIMED_ENV_PREFIXES):
            raise ValueError(f"tracing/sampling variable {key} is forbidden on timed runs")
    return parsed


def build_experiment_command(
    switch,
    *,
    runner_path=DEFAULT_RUNNER_PATH,
    name="find-cause",
    game_dir="GAME_DIR",
    libs_backup="LIBS_BACKUP",
    base_libs="BASE_LIBS",
    driver_a="DRIVER_A",
    cache_dir_a="CACHE_DIR_A",
    out_root="OUT_ROOT",
    log_path="EXPERIMENT_LOG",
    json_out="EXPERIMENT_JSON",
    repeats=DEFAULT_REPEATS,
    runtime_dir=None,
    cache_dir_b=None,
    cache_start_a=None,
    cache_start_b=None,
    lock_file=None,
    lock_wait_minutes=30.0,
    guard_mib=24576,
    min_free_disk_mib=1024,
    target_flip=305,
    metric_window=None,
    seconds=600,
    shot_flips="190,210,230,260,290",
    commit=None,
    prs="none",
    log_tool=None,
    env_common=(),
):
    if int(repeats) < 2:
        raise ValueError("--repeats must be >= 2")
    _validate_env_common(env_common)
    effective_target_flip = int(target_flip)
    if metric_window is not None:
        mw_start, mw_end = metric_window
        effective_target_flip = max(effective_target_flip, mw_end + 5)
    cmd = [
        sys.executable,
        str(runner_path),
        "--mode",
        "ab",
        "--skip-build",
        "--name",
        str(name),
        "--game-dir",
        str(game_dir),
        "--libs-backup",
        str(libs_backup),
        "--base-libs",
        str(base_libs),
        "--driver-a",
        str(driver_a),
        "--cache-dir-a",
        str(cache_dir_a),
        "--out-root",
        str(out_root),
        "--log",
        str(log_path),
        "--guard-mib",
        str(guard_mib),
        "--min-free-disk-mib",
        str(min_free_disk_mib),
        "--lock-wait-minutes",
        str(lock_wait_minutes),
        "--target-flip",
        str(effective_target_flip),
        "--seconds",
        str(seconds),
        "--shot-flips",
        str(shot_flips),
        "--repeats",
        str(int(repeats)),
        "--prs",
        str(prs),
        "--tested-setting",
        switch["environment"],
        "--json-out",
        str(json_out),
    ]
    if switch["changes_pipelines"]:
        cmd.append("--separate-warmup")
    if metric_window is not None:
        mw_start, mw_end = metric_window
        cmd.extend(["--metric-window", f"{mw_start}:{mw_end}"])
    if switch["value_a"] is not None:
        cmd.extend(["--env-a", f"{switch['environment']}={switch['value_a']}"])
    if switch["value_b"] is not None:
        cmd.extend(["--env-b", f"{switch['environment']}={switch['value_b']}"])
    optional_pairs = (
        ("--runtime-dir", runtime_dir),
        ("--cache-dir-b", cache_dir_b),
        ("--cache-start-a", cache_start_a),
        ("--cache-start-b", cache_start_b),
        ("--lock-file", lock_file),
        ("--commit", commit),
        ("--log-tool", log_tool),
    )
    for flag, value in optional_pairs:
        if value is not None:
            cmd.extend([flag, str(value)])
    for item in env_common:
        cmd.extend(["--env-common", str(item)])
    return cmd


def _sanitized_child_env():
    return {
        key: value
        for key, value in os.environ.items()
        if not key.startswith(FORBIDDEN_TIMED_ENV_PREFIXES)
    }


def run_experiment(cmd, json_out):
    proc = subprocess.run(
        cmd,
        capture_output=True,
        text=True,
        encoding="utf-8",
        errors="replace",
        env=_sanitized_child_env(),
        check=False,
    )
    return {
        "returncode": proc.returncode,
        "stdout": proc.stdout,
        "stderr": proc.stderr,
        "json_out": str(json_out),
    }


def _is_failed_stop(stop_text):
    if stop_text is None:
        return True
    lowered = str(stop_text).strip().lower()
    if not lowered or lowered == "exited":
        return True
    if lowered.startswith(("pm guard", "commit_head", "pre-guard", "timeout")):
        return True
    if "crash" in lowered or "fail" in lowered or "error" in lowered:
        return True
    return False


def evaluate_verdict(
    payload,
    *,
    repeats=DEFAULT_REPEATS,
    metric=DEFAULT_METRIC,
    returncode=0,
    switch=None,
    min_saving_ms=DEFAULT_MIN_SAVING_MS,
    min_saving_pct=DEFAULT_MIN_SAVING_PCT,
):
    if switch is None:
        return {
            "verdict": "SUSPECT ONLY",
            "reason": "no matching switch in cause_switches.json",
            "fairness_status": None,
            "fairness_warnings": [],
            "safe_for_play": None,
            "diagnostic_only": False,
        }
    safe_for_play = bool(switch.get("safe_for_play", False))
    base = {
        "fairness_status": None,
        "fairness_warnings": [],
        "safe_for_play": safe_for_play,
        "diagnostic_only": not safe_for_play,
        "metric": metric,
        "a_range": None,
        "b_range": None,
        "median_a": None,
        "median_b": None,
        "saved_ms": None,
        "spread_a": None,
        "spread_b": None,
    }
    if returncode != 0:
        return {**base, "verdict": "UNCERTAIN", "reason": f"experiment_runner exited with code {returncode}"}
    if not isinstance(payload, dict) or not isinstance(payload.get("runs"), list) or not isinstance(payload.get("fairness"), dict):
        return {**base, "verdict": "UNCERTAIN", "reason": "unreadable experiment JSON result"}

    fairness = payload["fairness"]
    fairness_status = fairness.get("status")
    fairness_warnings = list(fairness.get("warnings") or [])
    base["fairness_status"] = fairness_status
    base["fairness_warnings"] = fairness_warnings

    if fairness_status == "INVALID":
        invalid_reasons = list(fairness.get("invalid_reasons") or [])
        reason = "; ".join(invalid_reasons) if invalid_reasons else "fairness check returned INVALID"
        return {**base, "verdict": "UNCERTAIN", "reason": f"INVALID fairness: {reason}"}
    if fairness_status not in ("VALID", "WARN"):
        return {**base, "verdict": "UNCERTAIN", "reason": f"unexpected fairness status: {fairness_status}"}

    runs = payload["runs"]
    runs_a = [run for run in runs if isinstance(run, dict) and run.get("arm") == "A"]
    runs_b = [run for run in runs if isinstance(run, dict) and run.get("arm") == "B"]
    if len(runs_a) < repeats or len(runs_b) < repeats:
        return {
            **base,
            "verdict": "UNCERTAIN",
            "reason": f"missing run(s): expected at least {repeats} per arm, got A={len(runs_a)}, B={len(runs_b)}",
        }

    for run in runs_a + runs_b:
        if _is_failed_stop(run.get("stop")):
            return {
                **base,
                "verdict": "UNCERTAIN",
                "reason": f"crashed or failed run {run.get('run', 'unknown')}: {run.get('stop', 'unknown')}",
            }

    def extract_values(arm_runs):
        values = []
        for run in arm_runs:
            ms_map = run.get("ms_per_flip")
            raw = ms_map.get(metric) if isinstance(ms_map, dict) else None
            if raw is None or isinstance(raw, bool) or not isinstance(raw, (int, float)) or not math.isfinite(float(raw)):
                return None, f"missing or unreadable {metric} timing window in run {run.get('run', 'unknown')}"
            values.append(float(raw))
        return values, None

    a_vals, a_err = extract_values(runs_a)
    if a_err is not None:
        return {**base, "verdict": "UNCERTAIN", "reason": a_err}
    b_vals, b_err = extract_values(runs_b)
    if b_err is not None:
        return {**base, "verdict": "UNCERTAIN", "reason": b_err}

    med_a = statistics.median(a_vals)
    med_b = statistics.median(b_vals)
    saved_ms = med_a - med_b
    spread_a = max(a_vals) - min(a_vals)
    spread_b = max(b_vals) - min(b_vals)
    max_spread = max(spread_a, spread_b)
    every_b_faster = max(b_vals) < min(a_vals)
    every_a_faster = max(a_vals) < min(b_vals)
    min_saving = max(float(min_saving_ms), (float(min_saving_pct) / 100.0) * med_a)
    quiet_spread = max(5.0, 0.05 * med_a)
    arms_quiet = max_spread <= quiet_spread

    stats = {
        **base,
        "a_range": [round(min(a_vals), 3), round(max(a_vals), 3)],
        "b_range": [round(min(b_vals), 3), round(max(b_vals), 3)],
        "median_a": round(med_a, 3),
        "median_b": round(med_b, 3),
        "saved_ms": round(saved_ms, 3),
        "spread_a": round(spread_a, 3),
        "spread_b": round(spread_b, 3),
        "min_saving_ms": round(min_saving, 3),
    }

    if every_b_faster and saved_ms >= min_saving and saved_ms > spread_a and saved_ms > spread_b:
        return {
            **stats,
            "verdict": "CONFIRMED",
            "reason": f"saved {saved_ms:.1f} ms/frame (A {min(a_vals):.1f}..{max(a_vals):.1f}, B {min(b_vals):.1f}..{max(b_vals):.1f})",
        }
    if every_a_faster:
        return {
            **stats,
            "verdict": "NOT THE CAUSE",
            "reason": f"arm B is slower than arm A (A {min(a_vals):.1f}..{max(a_vals):.1f}, B {min(b_vals):.1f}..{max(b_vals):.1f})",
        }
    if saved_ms < min_saving:
        if arms_quiet:
            if saved_ms <= 0.0:
                reason = f"no improvement (A {min(a_vals):.1f}..{max(a_vals):.1f}, B {min(b_vals):.1f}..{max(b_vals):.1f})"
            else:
                reason = (
                    f"saved {saved_ms:.1f} ms/frame is below minimum saving {min_saving:.1f} ms/frame "
                    f"(A {min(a_vals):.1f}..{max(a_vals):.1f}, B {min(b_vals):.1f}..{max(b_vals):.1f})"
                )
            return {**stats, "verdict": "NOT THE CAUSE", "reason": reason}
        return {
            **stats,
            "verdict": "UNCERTAIN",
            "reason": (
                f"saved {saved_ms:.1f} ms/frame is below minimum saving {min_saving:.1f} ms/frame "
                f"with noisy spread (A spread {spread_a:.1f}, B spread {spread_b:.1f})"
            ),
        }
    if not every_b_faster:
        reason = f"arms overlap noisily (A {min(a_vals):.1f}..{max(a_vals):.1f}, B {min(b_vals):.1f}..{max(b_vals):.1f})"
    else:
        reason = (
            f"median difference {saved_ms:.1f} ms/frame does not exceed arm spread "
            f"(A spread {spread_a:.1f}, B spread {spread_b:.1f})"
        )
    return {**stats, "verdict": "UNCERTAIN", "reason": reason}


def _md_cell(value):
    return str(value).replace("\r\n", " ").replace("\r", " ").replace("\n", " ").replace("|", "/")


def _format_cmd(cmd):
    if os.name == "nt":
        return subprocess.list2cmdline(cmd)
    import shlex
    return shlex.join(cmd)


def format_markdown_report(report):
    ranking = report["ranking"]
    entries = report["results"]
    dry_run = report["dry_run"]
    confirmed = [item for item in entries if item.get("verdict") == "CONFIRMED"]
    if dry_run:
        headline = "No confirmed cause (dry run — pass --run to execute experiments)."
    elif confirmed:
        top_hit = confirmed[0]
        label = top_hit["timer"] + (f"/{top_hit['reason_key']}" if top_hit.get("reason_key") else "")
        a_lo, a_hi = top_hit["a_range"]
        b_lo, b_hi = top_hit["b_range"]
        note = "; diagnosis only, not a fix" if top_hit.get("diagnostic_only") else ""
        headline = (
            f"Confirmed cause: {label} via {top_hit['switch']['environment']} "
            f"({top_hit['saved_ms']:.1f} ms/frame saved; A {a_lo:.1f}..{a_hi:.1f} ms/f, "
            f"B {b_lo:.1f}..{b_hi:.1f} ms/f){note}"
        )
    else:
        headline = "No confirmed cause."

    lines = [
        headline,
        "",
        f"Trace: `{ranking['trace']}` ({ranking['frame_count']} complete frames, "
        f"{ranking['frame_ms']:.1f} ms/frame, unexplained {ranking['unexplained_ms']:.1f} ms/frame)",
    ]
    if report.get("metric_window"):
        lines.append(
            f"Timing window: {report['metric_window']} (target flip >= {report.get('target_flip')})"
        )
    if ranking["threads"]:
        thread_parts = [f"{item['thread']} {item['wait_ms_per_frame']:.1f} ms/f" for item in ranking["threads"]]
        lines.append(
            "Wait time per thread (overlapping, do not sum as time saved): " + ", ".join(thread_parts)
        )
    lines.append("")
    lines.append("| # | Thread | Timer | Reason | Outer context | Wait ms/f | Switch | Verdict | Details |")
    lines.append("|---:|---|---|---|---|---:|---|---|---|")
    for idx, item in enumerate(entries, 1):
        sw = item.get("switch")
        sw_text = sw["environment"] if sw else "-"
        ctx_text = ", ".join(item.get("contexts") or []) or "-"
        verdict = item.get("verdict") or "DRY RUN"
        if item.get("fairness_status"):
            verdict = f"{verdict} ({item['fairness_status']})"
        detail_parts = []
        if item.get("kind") == "wait or finish work":
            detail_parts.append("wait or finish work")
        if item.get("verdict_reason"):
            detail_parts.append(item["verdict_reason"])
        if item.get("verdict") == "SUSPECT ONLY":
            detail_parts.append(f"source: {item['source_file']}")
        if item.get("diagnostic_only"):
            detail_parts.append("diagnosis only, not a fix")
        if item.get("fairness_warnings"):
            detail_parts.append("warnings: " + "; ".join(item["fairness_warnings"]))
        if dry_run and sw:
            if item.get("shared_with_rank") is not None:
                detail_parts.append(f"reuses experiment from rank #{item['shared_with_rank']}")
            elif item.get("planned_game_starts"):
                detail_parts.append(
                    f"dry run ({item['planned_game_starts']} game starts; separate_warmup={sw['changes_pipelines']})"
                )
        elif not dry_run and item.get("shared_with_rank") is not None:
            detail_parts.append(f"shared verdict with rank #{item['shared_with_rank']}")
        lines.append(
            f"| {item.get('rank', idx)} | {_md_cell(item['thread'])} | {_md_cell(item['timer'])} | "
            f"{_md_cell(item.get('reason_key') or '-')} | {_md_cell(ctx_text)} | "
            f"{item['ms_per_frame']:.1f} | {_md_cell(sw_text)} | {_md_cell(verdict)} | "
            f"{_md_cell('; '.join(detail_parts) or '-')} |"
        )

    omitted = report.get("omitted_switched_count", 0)
    if omitted > 0:
        min_wait = report.get("min_wait_ms", DEFAULT_MIN_WAIT_MS)
        lines.append("")
        lines.append(
            f"Omitted {omitted} additional suspect(s) with a switch (>= {min_wait:g} ms/f) due to --top limit."
        )

    lines.append("")
    lines.append("### Commands")
    if dry_run:
        lines.append(f"Planned game starts: {report['planned_game_starts']} (0 executed)")
    experiments = report.get("experiments")
    if isinstance(experiments, list):
        cmds = [item for item in experiments if item.get("command")]
    else:
        seen_cmds = set()
        cmds = []
        for item in entries:
            if not item.get("command"):
                continue
            key = tuple(item["command"])
            if key in seen_cmds:
                continue
            seen_cmds.add(key)
            cmds.append(item)
    if cmds:
        for item in cmds:
            lines.append(f"- `{item['switch']['environment']}`: `{_format_cmd(item['command'])}`")
    else:
        lines.append("- None")
    return "\n".join(lines) + "\n"


def _slugify(text):
    return re.sub(r"[^A-Za-z0-9._-]+", "-", str(text)).strip("-").lower() or "suspect"


def _load_json_if_present(path):
    target = Path(path)
    if not target.is_file():
        return None
    try:
        return json.loads(target.read_text(encoding="utf-8"))
    except (OSError, json.JSONDecodeError):
        return None


def build_parser():
    parser = argparse.ArgumentParser(
        description="Rank per-frame waits in an APS5 trace and verify matching switches with fair experiment_runner.py A/B runs."
    )
    parser.add_argument("trace", type=Path, help="Existing trace file (aps5-trace-*.json.gz or .json)")
    parser.add_argument("--frames", type=trace_diff.frame_window, metavar="START:COUNT", help="Frame window to analyze")
    parser.add_argument("--top", type=int, default=DEFAULT_TOP, help="Maximum number of suspects with a switch to test (default 3)")
    parser.add_argument("--min-wait-ms", type=float, default=DEFAULT_MIN_WAIT_MS, help="Minimum wait ms/frame required for a switched suspect to start an experiment (default 5)")
    parser.add_argument("--min-saving-ms", type=float, default=DEFAULT_MIN_SAVING_MS, help="Minimum absolute ms/frame saving required for CONFIRMED (default 5)")
    parser.add_argument("--min-saving-pct", type=float, default=DEFAULT_MIN_SAVING_PCT, help="Minimum percent of arm A median required for CONFIRMED (default 2)")
    parser.add_argument("--repeats", type=int, default=DEFAULT_REPEATS, help="Timed runs per arm (default 2, minimum 2)")
    parser.add_argument("--metric-window", default=DEFAULT_METRIC_WINDOW, help="Flip timing window START:END used for verdicts and passed to experiment_runner.py (default 305:420)")
    parser.add_argument("--metric", choices=VALID_METRICS, default=None, help="Optional legacy timing window key override (180_200, 200_240, 240_300)")
    parser.add_argument("--switches", type=Path, default=DEFAULT_SWITCHES_PATH, help="Path to cause_switches.json")
    parser.add_argument("--runner", type=Path, default=DEFAULT_RUNNER_PATH, help="Path to tools/experiment_runner.py")
    parser.add_argument("--run", action="store_true", help="Execute experiments via experiment_runner.py (default is dry run)")
    parser.add_argument("--name", default="find-cause", help="Experiment name prefix")
    parser.add_argument("--game-dir", help="Title folder containing game.exe and libs/")
    parser.add_argument("--libs-backup", help="Backup folder of clean game libs")
    parser.add_argument("--base-libs", help="Folder of base *.prx / *.dll libraries")
    parser.add_argument("--runtime-dir", help="Optional folder of runtime lib*.dll dependencies")
    parser.add_argument("--driver-a", help="Path to libSceAgcDriver.prx")
    parser.add_argument("--cache-dir-a", help="Shader cache directory for arm A")
    parser.add_argument("--cache-dir-b", help="Optional shader cache directory for arm B")
    parser.add_argument("--cache-start-a", help="Explicit cache start state for arm A")
    parser.add_argument("--cache-start-b", help="Explicit cache start state for arm B")
    parser.add_argument("--out-root", help="Directory for per-run output folders")
    parser.add_argument("--log", help="Path to experiment JSONL log file")
    parser.add_argument("--log-tool", help="Optional path to tools/experiment_log.py")
    parser.add_argument("--lock-file", help="Path to build/run lock info file")
    parser.add_argument("--lock-wait-minutes", type=float, default=30.0, help="Minutes to wait for build/run lock (default 30)")
    parser.add_argument("--guard-mib", type=int, default=24576, help="Memory guard limit in MiB (default 24576)")
    parser.add_argument("--min-free-disk-mib", type=int, default=1024, help="Minimum free disk space safety reserve in MiB (default 1024)")
    parser.add_argument("--target-flip", type=int, default=305, help="Target flip number (default 305)")
    parser.add_argument("--seconds", type=int, default=600, help="Per-run timeout in seconds (default 600)")
    parser.add_argument("--shot-flips", default="190,210,230,260,290", help="Fixed screenshot flip numbers")
    parser.add_argument("--commit", help="Commit SHA recorded in experiment log")
    parser.add_argument("--prs", default="none", help="Comma-separated PR numbers or none")
    parser.add_argument("--env-common", action="append", default=[], help="KEY=VALUE applied to all timed runs")
    parser.add_argument("--json-out", type=Path, help="Optional path to write full JSON report")
    return parser


def main(argv=None):
    parser = build_parser()
    args = parser.parse_args(argv)
    try:
        if args.top < 1:
            raise ValueError("--top must be >= 1")
        if args.min_wait_ms < 0:
            raise ValueError("--min-wait-ms must be >= 0")
        if args.min_saving_ms < 0:
            raise ValueError("--min-saving-ms must be >= 0")
        if args.min_saving_pct < 0:
            raise ValueError("--min-saving-pct must be >= 0")
        if args.repeats < 2:
            raise ValueError("--repeats must be >= 2")
        if args.metric is not None:
            m_start, m_end = (int(part) for part in args.metric.split("_"))
            metric_window = (m_start, m_end)
        else:
            metric_window = experiment_runner.parse_metric_window(args.metric_window)
        mw_start, mw_end = metric_window
        metric_key = f"{mw_start}_{mw_end}"
        metric_window_text = f"{mw_start}:{mw_end}"
        effective_target_flip = max(int(args.target_flip), mw_end + 5)
        _validate_env_common(args.env_common)
        switches = load_cause_switches(args.switches)
        ranking = rank_trace_waits(args.trace, frame_window=args.frames, top=None, switches=switches)
    except (TraceAnalysisError, ValueError, OSError, json.JSONDecodeError) as error:
        print(f"error: {error}", file=sys.stderr)
        return 2

    if args.run:
        required_for_run = (
            ("--game-dir", args.game_dir),
            ("--libs-backup", args.libs_backup),
            ("--base-libs", args.base_libs),
            ("--driver-a", args.driver_a),
            ("--cache-dir-a", args.cache_dir_a),
            ("--out-root", args.out_root),
            ("--log", args.log),
        )
        missing = [flag for flag, val in required_for_run if not val]
        if missing:
            print(f"error: --run requires {', '.join(missing)}", file=sys.stderr)
            return 2

    selection = select_suspects(
        ranking["suspects"],
        switches,
        top=args.top,
        top_overall=DEFAULT_TOP_OVERALL,
        min_wait_ms=args.min_wait_ms,
    )
    out_root_base = Path(args.out_root) if args.out_root else Path("OUT_ROOT")
    total_game_starts = 0
    experiments_by_key = {}
    unique_experiments = []
    results = []
    for selected_item in selection["selected"]:
        suspect = selected_item["suspect"]
        sw = selected_item["switch"]
        entry = {
            "rank": suspect["rank"],
            "thread": suspect["thread"],
            "timer": suspect["timer"],
            "reason_key": suspect["reason"],
            "matched_context": suspect.get("matched_context"),
            "contexts": suspect["contexts"],
            "ms_per_frame": suspect["ms_per_frame"],
            "count": suspect["count"],
            "frames_hit": suspect["frames_hit"],
            "max_single_ms": suspect["max_single_ms"],
            "source_file": suspect["source_file"],
            "kind": suspect.get("kind", "wait"),
            "switch": sw,
            "command": None,
            "planned_game_starts": 0,
            "shared_with_rank": None,
            "verdict": None,
            "verdict_reason": None,
            "fairness_status": None,
            "fairness_warnings": [],
            "diagnostic_only": False,
            "a_range": None,
            "b_range": None,
            "median_a": None,
            "median_b": None,
            "saved_ms": None,
        }
        if sw is None:
            verdict_info = evaluate_verdict(None, repeats=args.repeats, metric=metric_key, switch=None)
            entry["verdict"] = verdict_info["verdict"]
            entry["verdict_reason"] = verdict_info["reason"]
            results.append(entry)
            continue

        if selected_item["below_min_wait"]:
            entry["verdict"] = "SUSPECT ONLY"
            entry["verdict_reason"] = (
                f"wait {suspect['ms_per_frame']:.1f} ms/f is below --min-wait-ms ({args.min_wait_ms:g} ms/f); experiment skipped"
            )
            results.append(entry)
            continue

        if not selected_item["run_experiment"]:
            entry["verdict"] = "SUSPECT ONLY"
            entry["verdict_reason"] = "omitted from experiments due to --top limit"
            results.append(entry)
            continue

        exp_key = switch_experiment_key(sw)
        exp = experiments_by_key.get(exp_key)
        is_first = exp is None
        if is_first:
            exp_name = f"{args.name}-{len(unique_experiments) + 1}-{_slugify(sw['environment'])}"
            json_out = out_root_base / f"{exp_name}.json"
            cmd = build_experiment_command(
                sw,
                runner_path=args.runner,
                name=exp_name,
                game_dir=args.game_dir or "GAME_DIR",
                libs_backup=args.libs_backup or "LIBS_BACKUP",
                base_libs=args.base_libs or "BASE_LIBS",
                driver_a=args.driver_a or "DRIVER_A",
                cache_dir_a=args.cache_dir_a or "CACHE_DIR_A",
                out_root=str(out_root_base),
                log_path=args.log or "EXPERIMENT_LOG",
                json_out=str(json_out),
                repeats=args.repeats,
                runtime_dir=args.runtime_dir,
                cache_dir_b=args.cache_dir_b,
                cache_start_a=args.cache_start_a,
                cache_start_b=args.cache_start_b,
                lock_file=args.lock_file,
                lock_wait_minutes=args.lock_wait_minutes,
                guard_mib=args.guard_mib,
                min_free_disk_mib=args.min_free_disk_mib,
                target_flip=effective_target_flip,
                metric_window=metric_window,
                seconds=args.seconds,
                shot_flips=args.shot_flips,
                commit=args.commit,
                prs=args.prs,
                log_tool=args.log_tool,
                env_common=args.env_common,
            )
            starts = planned_game_starts(args.repeats)
            total_game_starts += starts
            exp = {
                "switch": sw,
                "command": cmd,
                "planned_game_starts": starts,
                "covered_ranks": [],
                "verdict": "DRY RUN",
                "verdict_reason": "not executed",
                "fairness_status": None,
                "fairness_warnings": [],
                "diagnostic_only": not bool(sw["safe_for_play"]),
                "a_range": None,
                "b_range": None,
                "median_a": None,
                "median_b": None,
                "saved_ms": None,
                "returncode": None,
            }
            if args.run:
                run_info = run_experiment(cmd, json_out)
                payload = _load_json_if_present(json_out)
                verdict_info = evaluate_verdict(
                    payload,
                    repeats=args.repeats,
                    metric=metric_key,
                    returncode=run_info["returncode"],
                    switch=sw,
                    min_saving_ms=args.min_saving_ms,
                    min_saving_pct=args.min_saving_pct,
                )
                exp["verdict"] = verdict_info["verdict"]
                exp["verdict_reason"] = verdict_info["reason"]
                exp["fairness_status"] = verdict_info["fairness_status"]
                exp["fairness_warnings"] = verdict_info["fairness_warnings"]
                exp["diagnostic_only"] = verdict_info["diagnostic_only"]
                exp["a_range"] = verdict_info.get("a_range")
                exp["b_range"] = verdict_info.get("b_range")
                exp["median_a"] = verdict_info.get("median_a")
                exp["median_b"] = verdict_info.get("median_b")
                exp["saved_ms"] = verdict_info.get("saved_ms")
                exp["returncode"] = run_info["returncode"]
            experiments_by_key[exp_key] = exp
            unique_experiments.append(exp)

        exp["covered_ranks"].append(suspect["rank"])
        entry["command"] = exp["command"]
        entry["planned_game_starts"] = exp["planned_game_starts"] if is_first else 0
        if not is_first:
            entry["shared_with_rank"] = exp["covered_ranks"][0]
        entry["verdict"] = exp["verdict"]
        entry["verdict_reason"] = exp["verdict_reason"]
        entry["fairness_status"] = exp["fairness_status"]
        entry["fairness_warnings"] = exp["fairness_warnings"]
        entry["diagnostic_only"] = exp["diagnostic_only"]
        entry["a_range"] = exp["a_range"]
        entry["b_range"] = exp["b_range"]
        entry["median_a"] = exp["median_a"]
        entry["median_b"] = exp["median_b"]
        entry["saved_ms"] = exp["saved_ms"]
        if exp["returncode"] is not None:
            entry["returncode"] = exp["returncode"]
        results.append(entry)

    report = {
        "dry_run": not args.run,
        "planned_game_starts": total_game_starts,
        "metric_window": metric_window_text,
        "metric_key": metric_key,
        "target_flip": effective_target_flip,
        "min_wait_ms": args.min_wait_ms,
        "omitted_switched_count": selection["omitted_switched_count"],
        "ranking": ranking,
        "experiments": unique_experiments,
        "results": results,
    }
    sys.stdout.write(format_markdown_report(report))
    if args.json_out:
        args.json_out.parent.mkdir(parents=True, exist_ok=True)
        args.json_out.write_text(json.dumps(report, indent=2, ensure_ascii=True) + "\n", encoding="utf-8")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
