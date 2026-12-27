import argparse
from collections import Counter
from contextlib import suppress
import json
import math
from pathlib import Path
import sys

TOOLS_DIR = str(Path(__file__).resolve().parent)
if TOOLS_DIR not in sys.path:
    sys.path.insert(0, TOOLS_DIR)

import performance_compare
import run_report_summary


EVIDENCE_FORMAT = "anyps5-game-test-evidence"
EVIDENCE_VERSION = 1
OBSERVATIONS_FORMAT = "anyps5-game-observations"
DEFAULT_PRIVATE_LIMIT_MIB = 17500.0
DEFAULT_MIN_COMMIT_MIB = 1024.0
FRAME_PERCENTILES = ("p50", "p90", "p99")
CACHE_STATES = ("warm", "cold", "mixed", "unknown")
VISUAL_STATUSES = ("clean", "regressed", "improved", "unchanged", "unverified")
DIAGNOSTIC_PREVIEW = 5


def is_number(value):
    return type(value) is int or (type(value) is float and math.isfinite(value))


def non_negative_number(value, name):
    if not is_number(value) or value < 0:
        raise ValueError(f"{name} must be a finite, non-negative number")
    return value


def non_negative_int(value, name):
    if type(value) is not int or value < 0:
        raise ValueError(f"{name} must be a non-negative integer")
    return value


def clean_text(value):
    if value is None:
        return ""
    text = value if isinstance(value, str) else str(value)
    return "".join(ch if ch.isprintable() else " " for ch in text)


def md_cell(value, missing="<em>not recorded</em>"):
    if value is None or value == "":
        return missing
    raw = json.dumps(value, ensure_ascii=False) if not isinstance(value, str) else value
    sanitized = clean_text(raw)
    return (sanitized.replace("&", "&amp;")
            .replace("<", "&lt;")
            .replace(">", "&gt;")
            .replace("|", "&#124;")
            .replace("\r", " ")
            .replace("\n", " "))


def md_inline(value):
    return clean_text(value).replace("\r", " ").replace("\n", " ").strip()


def safe_delta(baseline, candidate):
    if baseline is None or candidate is None:
        return {"baseline": baseline, "candidate": candidate, "change": None, "change_pct": None}
    if not is_number(baseline) or not is_number(candidate):
        return {"baseline": None, "candidate": None, "change": None, "change_pct": None}
    try:
        change = candidate - baseline
        percent = (change / baseline * 100.0) if baseline != 0 else None
    except OverflowError:
        raise ValueError("metric difference is outside the finite numeric range") from None
    if not is_number(change) or (percent is not None and not is_number(percent)):
        raise ValueError("metric difference is outside the finite numeric range")
    return {"baseline": baseline, "candidate": candidate, "change": change, "change_pct": percent}


def format_num(value, precision=2, signed=False):
    if value is None or not is_number(value):
        return "n/a"
    if precision == 0 and type(value) is int:
        return f"{value:+d}" if signed else f"{value:d}"
    spec = f"+.{precision}f" if signed else f".{precision}f"
    try:
        return format(float(value), spec)
    except OverflowError:
        return str(value)


def format_pct(value):
    if value is None or not is_number(value):
        return "n/a"
    return f"{float(value):+.1f}%"


def read_json_object(path, label):
    try:
        raw = Path(path).read_text(encoding="utf-8-sig")
    except (OSError, UnicodeError) as error:
        raise ValueError(f"{label} ({path}): {error}") from error
    try:
        data = json.loads(raw, object_pairs_hook=performance_compare.unique_json_object)
    except (ValueError, RecursionError) as error:
        raise ValueError(f"{label} ({path}): {error}") from error
    if not isinstance(data, dict):
        raise ValueError(f"{label} ({path}): expected a JSON object")
    try:
        performance_compare.check_finite_json(data)
    except ValueError as error:
        raise ValueError(f"{label} ({path}): {error}") from error
    return data


def read_run_report(path, label):
    data = read_json_object(path, label)
    try:
        run_report_summary.validate_report(data)
    except ValueError as error:
        raise ValueError(f"{label} ({path}): {error}") from error
    return data


def read_recipe(path, label):
    data = read_json_object(path, label)
    try:
        run_report_summary.validate_recipe(data)
    except ValueError as error:
        raise ValueError(f"{label} ({path}): {error}") from error
    return data


def validate_perf_compare_report(data, path):
    required_dicts = ("baseline", "candidate", "configuration_differences",
                      "metrics_ms", "top_phases_ms_per_frame", "worker_busy_pct")
    for key in required_dicts:
        if not isinstance(data.get(key), dict):
            raise ValueError(f"perf-compare ({path}): field '{key}' must be an object")
    for side in ("baseline", "candidate"):
        try:
            performance_compare.validate(data[side])
        except ValueError as error:
            raise ValueError(f"perf-compare ({path}): {side}: {error}") from error
    if "graphics_track" in data and not isinstance(data["graphics_track"], dict):
        raise ValueError(f"perf-compare ({path}): field 'graphics_track' must be an object")
    for table_key in ("metrics_ms", "top_phases_ms_per_frame", "worker_busy_pct", "graphics_track"):
        table = data.get(table_key)
        if table is None:
            continue
        for entry_key, entry in table.items():
            if not isinstance(entry, dict):
                raise ValueError(f"perf-compare ({path}): '{table_key}.{entry_key}' must be an object")
            for num_key in ("baseline", "candidate", "change", "change_pct"):
                val = entry.get(num_key)
                if val is not None and not is_number(val):
                    raise ValueError(f"perf-compare ({path}): '{table_key}.{entry_key}.{num_key}' must be a finite number or null")
    for diff_key, diff in data["configuration_differences"].items():
        if not isinstance(diff, dict) or "baseline" not in diff or "candidate" not in diff:
            raise ValueError(f"perf-compare ({path}): 'configuration_differences.{diff_key}' must have baseline and candidate")
    notes = data.get("notes")
    if not isinstance(notes, list) or any(not isinstance(item, str) for item in notes):
        raise ValueError(f"perf-compare ({path}): field 'notes' must be an array of strings")
    return data


def validate_frame_timing(data, path, label):
    frames = data.get("frames")
    if type(frames) is not int or frames < 0:
        raise ValueError(f"{label} ({path}): 'frames' must be a non-negative integer")
    stages = data.get("stages")
    if not isinstance(stages, list):
        raise ValueError(f"{label} ({path}): 'stages' must be an array")
    seen = set()
    normalized = []
    for index, row in enumerate(stages):
        if not isinstance(row, dict):
            raise ValueError(f"{label} ({path}): stages[{index}] must be an object")
        name = row.get("stage")
        if not isinstance(name, str) or not name:
            raise ValueError(f"{label} ({path}): stages[{index}].stage must be a non-empty string")
        if name in seen:
            raise ValueError(f"{label} ({path}): duplicate stage {name!r}")
        seen.add(name)
        normalized.append({
            "stage": name,
            "ms_per_frame": non_negative_number(row.get("ms_per_frame"), f"stages[{index}].ms_per_frame"),
            "calls_per_frame": non_negative_number(row.get("calls_per_frame", 0.0), f"stages[{index}].calls_per_frame"),
            "us_per_call": non_negative_number(row.get("us_per_call", 0.0), f"stages[{index}].us_per_call"),
            "max_ms": non_negative_number(row.get("max_ms", 0.0), f"stages[{index}].max_ms"),
            "bytes": non_negative_int(row.get("bytes", 0), f"stages[{index}].bytes"),
        })
    return {"frames": frames, "stages": normalized}


def validate_stutter_side(side, name, path):
    if not isinstance(side, dict):
        raise ValueError(f"shader-stutter ({path}): '{name}' must be an object")
    frames = non_negative_int(side.get("frames"), f"{name}.frames")
    slow = side.get("slow")
    if not isinstance(slow, list) or any(not isinstance(item, dict) for item in slow):
        raise ValueError(f"shader-stutter ({path}): '{name}.slow' must be an array of objects")
    frames_with_activity = non_negative_int(side.get("frames_with_activity", 0), f"{name}.frames_with_activity")
    slow_overlap_ms = non_negative_number(side.get("slow_overlap_ms"), f"{name}.slow_overlap_ms")
    losses = side.get("losses", [])
    if losses is None:
        losses = []
    if not isinstance(losses, list):
        raise ValueError(f"shader-stutter ({path}): '{name}.losses' must be an array")
    hit_rate = side.get("hit_rate")
    if hit_rate is not None:
        non_negative_number(hit_rate, f"{name}.hit_rate")
    peak_queued = side.get("peak_queued")
    if peak_queued is not None:
        non_negative_int(peak_queued, f"{name}.peak_queued")
    repeated = side.get("repeated_misses")
    if repeated is not None:
        if not isinstance(repeated, dict) or any(not isinstance(k, str) or type(v) is not int or v < 0 for k, v in repeated.items()):
            raise ValueError(f"shader-stutter ({path}): '{name}.repeated_misses' must map strings to non-negative integers")
    run_shaders = side.get("run_shaders")
    if run_shaders is not None and not isinstance(run_shaders, dict):
        raise ValueError(f"shader-stutter ({path}): '{name}.run_shaders' must be an object")
    return {
        "frames": frames,
        "slow_count": len(slow),
        "frames_with_activity": frames_with_activity,
        "slow_overlap_ms": slow_overlap_ms,
        "losses": losses,
        "hit_rate": hit_rate,
        "peak_queued": peak_queued,
        "repeated_misses_count": len(repeated) if repeated is not None else None,
        "run_shaders": run_shaders,
    }


def validate_shader_stutter(data, path):
    if "first" not in data:
        raise ValueError(f"shader-stutter ({path}): missing 'first' entry")
    first = validate_stutter_side(data["first"], "first", path)
    second = validate_stutter_side(data["second"], "second", path) if "second" in data and data["second"] is not None else None
    result = {"first": first, "second": second}
    if second is not None:
        result["slow_count_delta"] = second["slow_count"] - first["slow_count"]
        result["overlap_delta_ms"] = second["slow_overlap_ms"] - first["slow_overlap_ms"]
    return result


def validate_validation_gate(data, path):
    status = data.get("status")
    if not isinstance(status, str) or not status:
        raise ValueError(f"validation ({path}): 'status' must be a non-empty string")
    exit_code = data.get("exit_code")
    if exit_code is not None and type(exit_code) is not int:
        raise ValueError(f"validation ({path}): 'exit_code' must be an integer or null")
    iterations = data.get("iterations", [])
    if not isinstance(iterations, list) or any(not isinstance(item, dict) for item in iterations):
        raise ValueError(f"validation ({path}): 'iterations' must be an array of objects")
    for index, item in enumerate(iterations):
        tests = item.get("tests")
        if tests is not None:
            if not isinstance(tests, dict):
                raise ValueError(f"validation ({path}): 'iterations[{index}].tests' must be an object")
            for test_name, detail in tests.items():
                if not isinstance(detail, dict):
                    raise ValueError(f"validation ({path}): 'iterations[{index}].tests.{test_name}' must be an object")
                missing = detail.get("missing_layers")
                if missing is not None and not isinstance(missing, list):
                    raise ValueError(f"validation ({path}): 'iterations[{index}].tests.{test_name}.missing_layers' must be an array")
                diagnostics = detail.get("diagnostics")
                if diagnostics is not None and not isinstance(diagnostics, dict):
                    raise ValueError(f"validation ({path}): 'iterations[{index}].tests.{test_name}.diagnostics' must be an object")
    builds = data.get("builds", {})
    if not isinstance(builds, dict):
        raise ValueError(f"validation ({path}): 'builds' must be an object")
    new_diagnostics = data.get("new_diagnostics", {})
    if not isinstance(new_diagnostics, dict):
        raise ValueError(f"validation ({path}): 'new_diagnostics' must be an object")
    for test_name, items in new_diagnostics.items():
        if not isinstance(test_name, str) or not isinstance(items, list) or any(not isinstance(x, str) for x in items):
            raise ValueError(f"validation ({path}): 'new_diagnostics.{test_name}' must be an array of strings")
    problems = data.get("problems", [])
    if not isinstance(problems, list):
        raise ValueError(f"validation ({path}): 'problems' must be an array")
    options = data.get("options", {})
    if not isinstance(options, dict):
        raise ValueError(f"validation ({path}): 'options' must be an object")
    environment = data.get("environment", {})
    if not isinstance(environment, dict):
        raise ValueError(f"validation ({path}): 'environment' must be an object")
    return data


def validate_memory_side(side, name, path):
    if side is None:
        return None
    if not isinstance(side, dict):
        raise ValueError(f"observations ({path}): memory_guard.{name} must be an object")
    allowed = {
        "peak_private_mib": "number",
        "min_free_commit_mib": "number",
        "host_import_refusals": "int",
        "remembered_refusals": "int",
        "evictions": "int",
        "stop_reason": "str",
    }
    unknown = sorted(set(side) - set(allowed))
    if unknown:
        raise ValueError(f"observations ({path}): unknown keys in memory_guard.{name}: {', '.join(unknown)}")
    parsed = {}
    for key, kind in allowed.items():
        if key not in side or side[key] is None:
            continue
        value = side[key]
        if kind == "number":
            parsed[key] = non_negative_number(value, f"memory_guard.{name}.{key}")
        elif kind == "int":
            parsed[key] = non_negative_int(value, f"memory_guard.{name}.{key}")
        else:
            if not isinstance(value, str):
                raise ValueError(f"observations ({path}): memory_guard.{name}.{key} must be a string")
            parsed[key] = value
    return parsed


def validate_observations(data, path):
    if "format" in data and data["format"] != OBSERVATIONS_FORMAT:
        raise ValueError(f"observations ({path}): expected format {OBSERVATIONS_FORMAT!r}")
    if "version" in data and (type(data["version"]) is not int or data["version"] != 1):
        raise ValueError(f"observations ({path}): expected version 1")
    allowed_top = {"format", "version", "scene", "cache_state", "alternating", "visual", "memory_guard", "notes"}
    unknown = sorted(set(data) - allowed_top)
    if unknown:
        raise ValueError(f"observations ({path}): unknown fields: {', '.join(unknown)}")
    parsed = {}
    if "scene" in data and data["scene"] is not None:
        if not isinstance(data["scene"], str):
            raise ValueError(f"observations ({path}): 'scene' must be a string")
        parsed["scene"] = data["scene"]
    if "cache_state" in data and data["cache_state"] is not None:
        if data["cache_state"] not in CACHE_STATES:
            raise ValueError(f"observations ({path}): 'cache_state' must be one of {', '.join(CACHE_STATES)}")
        parsed["cache_state"] = data["cache_state"]
    if "alternating" in data and data["alternating"] is not None:
        if type(data["alternating"]) is not bool:
            raise ValueError(f"observations ({path}): 'alternating' must be a boolean")
        parsed["alternating"] = data["alternating"]
    if "visual" in data and data["visual"] is not None:
        visual = data["visual"]
        if not isinstance(visual, dict):
            raise ValueError(f"observations ({path}): 'visual' must be an object")
        allowed_visual = {"status", "baseline_clean", "baseline_total", "candidate_clean", "candidate_total", "byte_identical", "notes"}
        bad_visual = sorted(set(visual) - allowed_visual)
        if bad_visual:
            raise ValueError(f"observations ({path}): unknown visual fields: {', '.join(bad_visual)}")
        parsed_visual = {}
        if "status" in visual and visual["status"] is not None:
            if visual["status"] not in VISUAL_STATUSES:
                raise ValueError(f"observations ({path}): visual.status must be one of {', '.join(VISUAL_STATUSES)}")
            parsed_visual["status"] = visual["status"]
        for key in ("baseline_clean", "baseline_total", "candidate_clean", "candidate_total"):
            if key in visual and visual[key] is not None:
                parsed_visual[key] = non_negative_int(visual[key], f"visual.{key}")
        for side in ("baseline", "candidate"):
            clean_key = f"{side}_clean"
            total_key = f"{side}_total"
            if clean_key in parsed_visual and total_key in parsed_visual and parsed_visual[clean_key] > parsed_visual[total_key]:
                raise ValueError(f"observations ({path}): visual.{clean_key} cannot exceed visual.{total_key}")
        if "byte_identical" in visual and visual["byte_identical"] is not None:
            if type(visual["byte_identical"]) is not bool:
                raise ValueError(f"observations ({path}): visual.byte_identical must be a boolean")
            parsed_visual["byte_identical"] = visual["byte_identical"]
        if "notes" in visual and visual["notes"] is not None:
            if not isinstance(visual["notes"], str):
                raise ValueError(f"observations ({path}): visual.notes must be a string")
            parsed_visual["notes"] = visual["notes"]
        parsed["visual"] = parsed_visual
    if "memory_guard" in data and data["memory_guard"] is not None:
        guard = data["memory_guard"]
        if not isinstance(guard, dict):
            raise ValueError(f"observations ({path}): 'memory_guard' must be an object")
        allowed_guard = {"private_limit_mib", "min_commit_mib", "baseline", "candidate"}
        bad_guard = sorted(set(guard) - allowed_guard)
        if bad_guard:
            raise ValueError(f"observations ({path}): unknown memory_guard fields: {', '.join(bad_guard)}")
        parsed_guard = {
            "private_limit_mib": non_negative_number(guard.get("private_limit_mib", DEFAULT_PRIVATE_LIMIT_MIB), "memory_guard.private_limit_mib"),
            "min_commit_mib": non_negative_number(guard.get("min_commit_mib", DEFAULT_MIN_COMMIT_MIB), "memory_guard.min_commit_mib"),
            "baseline": validate_memory_side(guard.get("baseline"), "baseline", path),
            "candidate": validate_memory_side(guard.get("candidate"), "candidate", path),
        }
        parsed["memory_guard"] = parsed_guard
    if "notes" in data and data["notes"] is not None:
        notes = data["notes"]
        if not isinstance(notes, list) or any(not isinstance(item, str) for item in notes):
            raise ValueError(f"observations ({path}): 'notes' must be an array of strings")
        parsed["notes"] = notes
    return parsed


def extract_report_side(report, recipe=None):
    game = report["game"]
    system = report["system"]
    run = report["run"]
    coverage = report["coverage"]
    shaders = report["shaders"]
    truncated = report["truncated"]
    stop = report["stop"]
    build = report.get("anyps5") if isinstance(report.get("anyps5"), dict) else {}
    gpu = system.get("gpu") if isinstance(system.get("gpu"), dict) else {}
    frame_ms = run.get("frameMs") if isinstance(run.get("frameMs"), dict) else {}

    missing_entries = run_report_summary.diagnostic_entries(report, "missing", "functions") if coverage.get("missing") else []
    missing_calls = run_report_summary.total_count(missing_entries, "calls") if coverage.get("missing") else None
    missing_names = sorted({f"{item.get('library') or 'unknown'}::{item.get('name') or 'unknown'}" for item in missing_entries})

    unsupported_entries = run_report_summary.diagnostic_entries(report, "shaders", "unsupported") if coverage.get("unsupported") else []
    unsupported_total = run_report_summary.total_count(unsupported_entries, "count") if coverage.get("unsupported") else None
    unsupported_names = sorted({
        f"{item.get('encoding') or 'unknown'}:{item.get('opcode') if item.get('opcode') is not None else item.get('opcodeValue')}"
        for item in unsupported_entries
    })

    image_formats = run_report_summary.diagnostic_entries(report, "shaders", "imageFormats") if coverage.get("imageFormats") else []
    rejected_formats = sum(1 for item in image_formats if item.get("status") == "rejected") if coverage.get("imageFormats") else None
    descriptors = run_report_summary.diagnostic_entries(report, "shaders", "descriptors") if coverage.get("descriptors") else []
    rejected_descriptors = sum(1 for item in descriptors if item.get("status") == "rejected") if coverage.get("descriptors") else None

    recipe_env = {}
    recipe_run_mismatch = False
    if recipe is not None:
        recipe_env = dict(recipe.get("environment") or {})
        recipe_run = recipe.get("run")
        recipe_run_id = recipe_run.get("id") if isinstance(recipe_run, dict) else None
        if isinstance(run.get("id"), str) and isinstance(recipe_run_id, str) and run["id"] != recipe_run_id:
            recipe_run_mismatch = True

    frames = run.get("framesPresented")
    frames_value = frames if coverage.get("milestones") and type(frames) is int and frames >= 0 else None
    avg_fps = run.get("averageFps")
    fps_value = avg_fps if frames_value is not None and frames_value > 1 and is_number(avg_fps) and avg_fps >= 0 else None

    percentiles = {}
    for key in FRAME_PERCENTILES:
        val = frame_ms.get(key)
        percentiles[key] = val if coverage.get("milestones") and is_number(val) and val >= 0 else None
    longest = run.get("longestFrameMs")
    longest_value = longest if coverage.get("milestones") and is_number(longest) and longest >= 0 else None

    return {
        "generated": report.get("generated"),
        "build": {
            "commit": build.get("commit"),
            "release": build.get("release"),
            "modified": build.get("modified"),
            "summary": run_report_summary.render_build(build),
        },
        "game": {
            "title_id": game.get("titleId"),
            "content_version": game.get("contentVersion"),
            "name": game.get("name"),
        },
        "system": {
            "os": system.get("os"),
            "os_version": system.get("osVersion"),
            "cpu": system.get("cpu"),
            "ram_gib": system.get("ramGiB") if is_number(system.get("ramGiB")) else None,
            "gpu_vendor": gpu.get("vendor"),
            "gpu_name": gpu.get("name"),
            "gpu_driver": gpu.get("driver"),
            "vulkan": gpu.get("vulkan"),
        },
        "run": {
            "seconds": run.get("seconds") if is_number(run.get("seconds")) and run.get("seconds") >= 0 else None,
            "exit": run.get("exit"),
            "exit_code": run.get("exitCode") if is_number(run.get("exitCode")) else None,
            "stage": run.get("stage"),
            "frames_presented": frames_value,
            "average_fps": fps_value,
            "frame_ms": percentiles,
            "longest_frame_ms": longest_value,
            "recovered": run.get("recovered"),
            "incomplete": run.get("incomplete"),
        },
        "stop": {
            "kind": stop.get("kind"),
            "reason": stop.get("reason"),
            "source": stop.get("source"),
            "message": stop.get("message"),
        },
        "shaders": {
            "collected": bool(coverage.get("shaders")),
            "compiled": shaders.get("compiled") if coverage.get("shaders") and is_number(shaders.get("compiled")) else None,
            "failed": shaders.get("failed") if coverage.get("shaders") and is_number(shaders.get("failed")) else None,
            "cache_hits": shaders.get("cacheHits") if coverage.get("shaders") and is_number(shaders.get("cacheHits")) else None,
            "compile_ms": shaders.get("compileMs") if coverage.get("shaders") and is_number(shaders.get("compileMs")) else None,
            "slow_compiles": shaders.get("slowCompiles") if coverage.get("shaders") and is_number(shaders.get("slowCompiles")) else None,
        },
        "diagnostics": {
            "missing_collected": bool(coverage.get("missing")),
            "missing_functions": len(missing_entries) if coverage.get("missing") else None,
            "missing_calls": missing_calls,
            "missing_names": missing_names,
            "unsupported_collected": bool(coverage.get("unsupported")),
            "unsupported_instructions": len(unsupported_entries) if coverage.get("unsupported") else None,
            "unsupported_occurrences": unsupported_total,
            "unsupported_names": unsupported_names,
            "rejected_image_formats": rejected_formats,
            "rejected_descriptors": rejected_descriptors,
        },
        "truncated": {k: v for k, v in truncated.items() if type(v) is int and v > 0},
        "recipe_environment": recipe_env,
        "recipe_run_mismatch": recipe_run_mismatch,
    }


def compare_run_reports(baseline_report, candidate_report, baseline_recipe=None, candidate_recipe=None):
    baseline = extract_report_side(baseline_report, baseline_recipe)
    candidate = extract_report_side(candidate_report, candidate_recipe)

    context_diffs = {}
    checks = (
        ("game.title_id", baseline["game"]["title_id"], candidate["game"]["title_id"]),
        ("game.content_version", baseline["game"]["content_version"], candidate["game"]["content_version"]),
        ("system.os", baseline["system"]["os"], candidate["system"]["os"]),
        ("system.os_version", baseline["system"]["os_version"], candidate["system"]["os_version"]),
        ("system.cpu", baseline["system"]["cpu"], candidate["system"]["cpu"]),
        ("system.ram_gib", baseline["system"]["ram_gib"], candidate["system"]["ram_gib"]),
        ("system.gpu_name", baseline["system"]["gpu_name"], candidate["system"]["gpu_name"]),
        ("system.gpu_driver", baseline["system"]["gpu_driver"], candidate["system"]["gpu_driver"]),
        ("system.vulkan", baseline["system"]["vulkan"], candidate["system"]["vulkan"]),
    )
    for key, before_val, after_val in checks:
        if before_val != after_val:
            context_diffs[key] = {"baseline": before_val, "candidate": after_val}

    if baseline_recipe is not None or candidate_recipe is not None:
        all_env = sorted(set(baseline["recipe_environment"]) | set(candidate["recipe_environment"]))
        for name in all_env:
            if name == "APS5_TRACE_DIR":
                continue
            b_val = baseline["recipe_environment"].get(name)
            c_val = candidate["recipe_environment"].get(name)
            if b_val != c_val:
                context_diffs[f"env.{name}"] = {"baseline": b_val, "candidate": c_val}

    metrics = {
        "seconds": safe_delta(baseline["run"]["seconds"], candidate["run"]["seconds"]),
        "frames_presented": safe_delta(baseline["run"]["frames_presented"], candidate["run"]["frames_presented"]),
        "average_fps": safe_delta(baseline["run"]["average_fps"], candidate["run"]["average_fps"]),
        "frame_ms.p50": safe_delta(baseline["run"]["frame_ms"]["p50"], candidate["run"]["frame_ms"]["p50"]),
        "frame_ms.p90": safe_delta(baseline["run"]["frame_ms"]["p90"], candidate["run"]["frame_ms"]["p90"]),
        "frame_ms.p99": safe_delta(baseline["run"]["frame_ms"]["p99"], candidate["run"]["frame_ms"]["p99"]),
        "longest_frame_ms": safe_delta(baseline["run"]["longest_frame_ms"], candidate["run"]["longest_frame_ms"]),
        "shaders.compiled": safe_delta(baseline["shaders"]["compiled"], candidate["shaders"]["compiled"]),
        "shaders.failed": safe_delta(baseline["shaders"]["failed"], candidate["shaders"]["failed"]),
        "shaders.cache_hits": safe_delta(baseline["shaders"]["cache_hits"], candidate["shaders"]["cache_hits"]),
        "shaders.compile_ms": safe_delta(baseline["shaders"]["compile_ms"], candidate["shaders"]["compile_ms"]),
        "shaders.slow_compiles": safe_delta(baseline["shaders"]["slow_compiles"], candidate["shaders"]["slow_compiles"]),
        "missing_functions": safe_delta(baseline["diagnostics"]["missing_functions"], candidate["diagnostics"]["missing_functions"]),
        "missing_calls": safe_delta(baseline["diagnostics"]["missing_calls"], candidate["diagnostics"]["missing_calls"]),
        "unsupported_instructions": safe_delta(baseline["diagnostics"]["unsupported_instructions"], candidate["diagnostics"]["unsupported_instructions"]),
        "rejected_image_formats": safe_delta(baseline["diagnostics"]["rejected_image_formats"], candidate["diagnostics"]["rejected_image_formats"]),
        "rejected_descriptors": safe_delta(baseline["diagnostics"]["rejected_descriptors"], candidate["diagnostics"]["rejected_descriptors"]),
    }

    before_missing = set(baseline["diagnostics"]["missing_names"])
    after_missing = set(candidate["diagnostics"]["missing_names"])
    before_unsupported = set(baseline["diagnostics"]["unsupported_names"])
    after_unsupported = set(candidate["diagnostics"]["unsupported_names"])

    return {
        "baseline": baseline,
        "candidate": candidate,
        "context_differences": context_diffs,
        "metrics": metrics,
        "missing_added": sorted(after_missing - before_missing),
        "missing_resolved": sorted(before_missing - after_missing),
        "unsupported_added": sorted(after_unsupported - before_unsupported),
        "unsupported_resolved": sorted(before_unsupported - after_unsupported),
    }


def compare_frame_timings(baseline, candidate, top_stages):
    before_map = {row["stage"]: row for row in baseline["stages"]}
    after_map = {row["stage"]: row for row in candidate["stages"]}
    rows = []
    for name in sorted(set(before_map) | set(after_map)):
        before = before_map.get(name)
        after = after_map.get(name)
        ms_delta = safe_delta(before["ms_per_frame"] if before else None,
                              after["ms_per_frame"] if after else None)
        calls_delta = safe_delta(before["calls_per_frame"] if before else None,
                                 after["calls_per_frame"] if after else None)
        max_delta = safe_delta(before["max_ms"] if before else None,
                               after["max_ms"] if after else None)
        bytes_delta = safe_delta(before["bytes"] if before else None,
                                 after["bytes"] if after else None)
        sort_weight = abs(ms_delta["change"]) if ms_delta["change"] is not None else max(
            before["ms_per_frame"] if before else 0.0,
            after["ms_per_frame"] if after else 0.0,
        )
        rows.append({
            "stage": name,
            "ms_per_frame": ms_delta,
            "calls_per_frame": calls_delta,
            "max_ms": max_delta,
            "bytes": bytes_delta,
            "sort_weight": sort_weight,
        })
    rows.sort(key=lambda item: (-item["sort_weight"], item["stage"]))
    trimmed = [{k: v for k, v in row.items() if k != "sort_weight"} for row in rows[:top_stages]]
    return {
        "baseline_frames": baseline["frames"],
        "candidate_frames": candidate["frames"],
        "total_stages": len(rows),
        "stages": trimmed,
    }


def summarize_validation_gate(report):
    iterations = report.get("iterations", [])
    per_side = {"baseline": 0, "candidate": 0}
    test_names = set()
    layer_inserted_count = 0
    layer_missing_cases = []
    missing_layer_messages = 0
    failed_or_skipped_cases = []
    diagnostic_totals = {"baseline": Counter(), "candidate": Counter()}

    nonzero_iterations = []
    for entry in iterations:
        side = entry.get("side")
        if side in per_side:
            per_side[side] += 1
        rc = entry.get("returncode")
        if type(rc) is int and rc != 0:
            nonzero_iterations.append(f"{side}#{entry.get('iteration')}:rc={rc}")
        tests = entry.get("tests") or {}
        for test_name, detail in tests.items():
            test_names.add(test_name)
            if detail.get("layer_inserted"):
                layer_inserted_count += 1
            else:
                layer_missing_cases.append(f"{side}#{entry.get('iteration')}:{test_name}")
            missing = detail.get("missing_layers") or []
            missing_layer_messages += len(missing)
            if detail.get("failed_or_skipped"):
                failed_or_skipped_cases.append(f"{side}#{entry.get('iteration')}:{test_name}")
            diagnostics = detail.get("diagnostics") or {}
            if side in diagnostic_totals:
                for code, count in diagnostics.items():
                    if type(count) is int and count > 0:
                        diagnostic_totals[side][code] += count

    builds = report.get("builds", {})
    commits = {
        side: builds.get(side, {}).get("commit") if isinstance(builds.get(side), dict) else None
        for side in ("baseline", "candidate")
    }
    new_diagnostics = {k: list(v) for k, v in sorted(report.get("new_diagnostics", {}).items()) if v}
    problems = report.get("problems", [])
    status = report.get("status")
    exit_code = report.get("exit_code")
    passed = (
        status == "complete"
        and exit_code == 0
        and not new_diagnostics
        and not problems
        and not nonzero_iterations
        and not layer_missing_cases
        and missing_layer_messages == 0
        and not failed_or_skipped_cases
        and per_side["baseline"] > 0
        and per_side["candidate"] > 0
    )
    return {
        "status": status,
        "exit_code": exit_code,
        "passed": passed,
        "error": report.get("error"),
        "commits": commits,
        "tests_count": len(test_names),
        "iterations_per_side": per_side,
        "nonzero_iterations": sorted(nonzero_iterations),
        "layer_inserted_count": layer_inserted_count,
        "layer_missing_cases": sorted(layer_missing_cases),
        "missing_layer_messages": missing_layer_messages,
        "failed_or_skipped_cases": sorted(failed_or_skipped_cases),
        "baseline_diagnostic_counts": dict(sorted(diagnostic_totals["baseline"].items())),
        "candidate_diagnostic_counts": dict(sorted(diagnostic_totals["candidate"].items())),
        "new_diagnostics": new_diagnostics,
        "problems_count": len(problems),
        "gpu_requested": report.get("environment", {}).get("ANYPS5_GPU"),
        "tests_pattern": report.get("options", {}).get("tests"),
    }


def synthesize_gpu_tested_line(run_reports, perf_compare, validation):
    gpu = driver = os_text = None
    if run_reports is not None:
        sys_info = run_reports["candidate"]["system"]
        gpu = sys_info.get("gpu_name")
        driver = sys_info.get("gpu_driver")
        os_name = {"linux": "Linux", "windows": "Windows", "macos": "macOS"}.get(sys_info.get("os"), sys_info.get("os"))
        os_ver = sys_info.get("os_version")
        if os_name and os_ver and os_name.lower() in os_ver.lower():
            os_text = os_ver
        elif os_name and os_ver:
            os_text = f"{os_name} ({os_ver})"
        else:
            os_text = os_ver or os_name
    elif perf_compare is not None:
        cand = perf_compare["candidate"]
        gpu = cand.get("gpu") or None
        driver = cand.get("driver") or None
        os_text = cand.get("os") or None
    elif validation is not None and validation.get("gpu_requested"):
        gpu = f"{validation['gpu_requested']} (requested via ANYPS5_GPU)"

    parts = [md_inline(item) for item in (gpu, f"driver {driver}" if driver else None, os_text) if item]
    return ", ".join(parts) if parts else "none recorded"


def collect_findings(run_reports, perf_compare, frame_timing, shader_stutter, validation, observations):
    blocking = []
    warnings = []
    missing = []

    if run_reports is None:
        missing.append("Run reports (`--baseline-report` + `--candidate-report`)")
    else:
        b = run_reports["baseline"]
        c = run_reports["candidate"]
        if run_reports["context_differences"]:
            keys = ", ".join(sorted(run_reports["context_differences"]))
            warnings.append(f"Run report context differs between baseline and candidate: {keys}.")
        if b["run"]["exit"] == "clean" and c["run"]["exit"] in ("crash", "abort", "killed"):
            blocking.append(f"Candidate exited abnormally ({c['run']['exit']}) while baseline exited clean.")
        if c["shaders"]["failed"] is not None and b["shaders"]["failed"] is not None and c["shaders"]["failed"] > b["shaders"]["failed"]:
            blocking.append(f"Candidate shader compilation failures increased ({b['shaders']['failed']} -> {c['shaders']['failed']}).")
        for label, side in (("baseline", b), ("candidate", c)):
            if side["build"]["modified"] is not False:
                warnings.append(f"Run report {label} build is modified or dirty state is unknown.")
            if side["run"]["recovered"]:
                warnings.append(f"Run report {label} is a recovered report (process did not exit normally).")
            if side["run"]["incomplete"]:
                warnings.append(f"Run report {label} marked observations as incomplete.")
            if side["truncated"]:
                warnings.append(f"Run report {label} has truncated diagnostic lists ({', '.join(sorted(side['truncated']))}).")
            if side["recipe_run_mismatch"]:
                warnings.append(f"Run report {label} recipe run ID does not match the report run ID.")
            compiled = side["shaders"]["compiled"]
            hits = side["shaders"]["cache_hits"]
            if compiled is not None and compiled > 0 and hits == 0:
                warnings.append(f"Run report {label} recorded 0 shader cache hits with {compiled} compiled shaders (cold cache; not valid for warm-cache speed claims).")

    if perf_compare is None:
        missing.append("Performance summary (`--baseline-perf` + `--candidate-perf` or `--perf-compare`)")
    else:
        if perf_compare["configuration_differences"]:
            keys = ", ".join(sorted(perf_compare["configuration_differences"]))
            warnings.append(f"Performance summary configuration differs: {keys}.")
        for label in ("baseline", "candidate"):
            summary = perf_compare[label]
            if summary.get("dirty") is not False:
                warnings.append(f"Performance {label} source tree is dirty or unknown.")
            if summary.get("trace_dropped"):
                warnings.append(f"Performance {label} dropped trace events or overflowed phase totals.")

    if frame_timing is None:
        missing.append("Frame timing breakdown (`--baseline-frame-timing` + `--candidate-frame-timing`)")
    else:
        if frame_timing["baseline_frames"] == 0 or frame_timing["candidate_frames"] == 0:
            warnings.append(f"Frame timing has zero frames on at least one side (baseline={frame_timing['baseline_frames']}, candidate={frame_timing['candidate_frames']}).")

    if shader_stutter is None:
        missing.append("Shader stutter analysis (`--shader-stutter`)")
    else:
        if shader_stutter["second"] is None:
            warnings.append("Shader stutter JSON contains only a single run (no --compare candidate side).")
        for key, label in (("first", "baseline"), ("second", "candidate")):
            side = shader_stutter.get(key)
            if side and side.get("losses"):
                warnings.append(f"Shader stutter {label} trace recorded event losses.")

    if validation is None:
        missing.append("Vulkan validation gate (`--validation`)")
    else:
        if validation["status"] != "complete":
            blocking.append(f"Vulkan validation gate status is {validation['status']!r} (expected 'complete').")
        if validation["exit_code"] != 0:
            blocking.append(f"Vulkan validation gate exited with code {validation['exit_code']}.")
        if validation["new_diagnostics"]:
            count = sum(len(items) for items in validation["new_diagnostics"].values())
            blocking.append(f"Vulkan validation gate reported {count} new diagnostic(s) across {len(validation['new_diagnostics'])} test(s).")
        if validation["problems_count"] > 0:
            blocking.append(f"Vulkan validation gate recorded {validation['problems_count']} iteration problem(s).")
        if validation["nonzero_iterations"]:
            blocking.append(f"Vulkan validation gate had {len(validation['nonzero_iterations'])} non-zero CTest iteration(s).")
        if validation["layer_missing_cases"]:
            blocking.append(f"VK_LAYER_KHRONOS_validation insertion was missing in {len(validation['layer_missing_cases'])} test run(s).")
        if validation["missing_layer_messages"] > 0:
            blocking.append(f"Vulkan loader logged {validation['missing_layer_messages']} missing-layer warning(s).")
        if validation["failed_or_skipped_cases"]:
            blocking.append(f"Vulkan validation gate had {len(validation['failed_or_skipped_cases'])} failed or skipped test run(s).")
        if validation["iterations_per_side"]["baseline"] == 0 or validation["iterations_per_side"]["candidate"] == 0:
            blocking.append("Vulkan validation gate did not record iterations for both baseline and candidate.")

    if observations is None:
        missing.append("Visual & memory-guard observations (`--observations`)")
    else:
        cache_state = observations.get("cache_state")
        if cache_state in ("cold", "mixed", "unknown"):
            warnings.append(f"Shader cache state recorded as '{cache_state}'; speed claims require warm-cache alternating runs.")
        if observations.get("alternating") is False:
            warnings.append("Runs were not alternated between baseline and candidate.")
        visual = observations.get("visual")
        if visual is None:
            missing.append("Visual screenshot check inside `--observations`")
        else:
            if visual.get("status") == "regressed":
                blocking.append("Visual check reported a regression on the candidate build.")
            elif visual.get("status") == "unverified":
                warnings.append("Visual check status is 'unverified'.")
            if ("candidate_clean" in visual and "candidate_total" in visual
                    and visual["candidate_clean"] < visual["candidate_total"]):
                defects = visual["candidate_total"] - visual["candidate_clean"]
                warnings.append(f"Candidate visual check had {defects} unclean capture(s) out of {visual['candidate_total']}.")
        guard = observations.get("memory_guard")
        if guard is not None:
            limit_mib = guard["private_limit_mib"]
            min_commit = guard["min_commit_mib"]
            for side_name in ("baseline", "candidate"):
                side = guard.get(side_name)
                if not side:
                    continue
                peak = side.get("peak_private_mib")
                if peak is not None and peak > limit_mib:
                    message = f"Memory guard ({side_name}): peak private memory {format_num(peak, 0)} MiB exceeds {format_num(limit_mib, 0)} MiB limit."
                    if side_name == "candidate":
                        blocking.append(message)
                    else:
                        warnings.append(message)
                free_commit = side.get("min_free_commit_mib")
                if free_commit is not None and free_commit < min_commit:
                    message = f"Memory guard ({side_name}): minimum free commit {format_num(free_commit, 0)} MiB dropped below {format_num(min_commit, 0)} MiB threshold."
                    if side_name == "candidate":
                        blocking.append(message)
                    else:
                        warnings.append(message)

    return blocking, warnings, missing


def build_evidence(
    *,
    pr=None,
    title=None,
    agent=None,
    scene=None,
    baseline_label="baseline",
    candidate_label="candidate",
    run_reports=None,
    perf_compare=None,
    frame_timing=None,
    shader_stutter=None,
    validation=None,
    observations=None,
):
    effective_scene = scene or (observations.get("scene") if observations else None)
    blocking, warnings, missing = collect_findings(
        run_reports, perf_compare, frame_timing, shader_stutter, validation, observations
    )
    gpu_tested = synthesize_gpu_tested_line(run_reports, perf_compare, validation)

    context_differences = {}
    if run_reports is not None:
        for key, value in run_reports["context_differences"].items():
            context_differences[f"report.{key}"] = value
    if perf_compare is not None:
        for key, value in perf_compare["configuration_differences"].items():
            context_differences[f"perf.{key}"] = value

    coverage = {
        "run_reports": "present" if run_reports is not None else "not provided",
        "performance": "present" if perf_compare is not None else "not provided",
        "frame_timing": "present" if frame_timing is not None else "not provided",
        "shader_stutter": "present" if shader_stutter is not None else "not provided",
        "vulkan_validation": (
            "not provided" if validation is None else ("pass" if validation["passed"] else "fail")
        ),
        "observations": "present" if observations is not None else "not provided",
    }

    return {
        "format": EVIDENCE_FORMAT,
        "version": EVIDENCE_VERSION,
        "metadata": {
            "pr": pr,
            "title": title,
            "agent": agent,
            "scene": effective_scene,
            "baseline_label": baseline_label,
            "candidate_label": candidate_label,
            "gpu_tested": gpu_tested,
        },
        "coverage": coverage,
        "context_differences": context_differences,
        "run_reports": run_reports,
        "performance": perf_compare,
        "frame_timing": frame_timing,
        "shader_stutter": shader_stutter,
        "vulkan_validation": validation,
        "observations": observations,
        "blocking_issues": blocking,
        "warnings": warnings,
        "missing_evidence": missing,
    }


def render_context_table(evidence, b_label, c_label):
    rows = []
    rr = evidence["run_reports"]
    perf = evidence["performance"]
    val = evidence["vulkan_validation"]

    if rr is not None:
        b, c = rr["baseline"], rr["candidate"]
        rows.extend([
            ("Build", b["build"]["summary"], c["build"]["summary"]),
            ("Game",
             f"{b['game']['name'] or 'unknown'} ({b['game']['title_id'] or 'unknown'}, {b['game']['content_version'] or 'unknown'})",
             f"{c['game']['name'] or 'unknown'} ({c['game']['title_id'] or 'unknown'}, {c['game']['content_version'] or 'unknown'})"),
            ("OS", f"{b['system']['os'] or 'unknown'} {b['system']['os_version'] or ''}".strip(),
             f"{c['system']['os'] or 'unknown'} {c['system']['os_version'] or ''}".strip()),
            ("CPU / RAM",
             f"{b['system']['cpu'] or 'unknown'} / {b['system']['ram_gib'] if b['system']['ram_gib'] is not None else 'unknown'} GiB",
             f"{c['system']['cpu'] or 'unknown'} / {c['system']['ram_gib'] if c['system']['ram_gib'] is not None else 'unknown'} GiB"),
            ("GPU / Driver / Vulkan",
             f"{b['system']['gpu_name'] or 'unknown'} / {b['system']['gpu_driver'] or 'unknown'} / {b['system']['vulkan'] or 'unknown'}",
             f"{c['system']['gpu_name'] or 'unknown'} / {c['system']['gpu_driver'] or 'unknown'} / {c['system']['vulkan'] or 'unknown'}"),
        ])
        if perf is not None:
            rows.append(("Resolution", perf["baseline"].get("resolution"), perf["candidate"].get("resolution")))
    elif perf is not None:
        b, c = perf["baseline"], perf["candidate"]
        rows.extend([
            ("Commit (dirty)", f"{b['commit']} (dirty={b['dirty']})", f"{c['commit']} (dirty={c['dirty']})"),
            ("OS", b.get("os"), c.get("os")),
            ("GPU / Driver", f"{b.get('gpu', '')} / {b.get('driver', '')}".strip(" /"),
             f"{c.get('gpu', '')} / {c.get('driver', '')}".strip(" /")),
            ("Resolution", b.get("resolution"), c.get("resolution")),
            ("Window", f"{b['window']['spec']} ({b['presents']} presents)",
             f"{c['window']['spec']} ({c['presents']} presents)"),
        ])
    elif val is not None:
        rows.append(("Validation commits", val["commits"]["baseline"], val["commits"]["candidate"]))

    if not rows:
        return []
    lines = [
        "### Environment & Build Parity",
        "",
        f"| Field | {md_cell(b_label)} | {md_cell(c_label)} |",
        "| --- | --- | --- |",
    ]
    for field, b_val, c_val in rows:
        lines.append(f"| {field} | {md_cell(b_val)} | {md_cell(c_val)} |")
    return lines


def render_run_report_section(rr, b_label, c_label):
    b, c, m = rr["baseline"], rr["candidate"], rr["metrics"]
    lines = [
        "### Run Report A/B",
        "",
        f"| Metric | {md_cell(b_label)} | {md_cell(c_label)} | Delta | Delta (%) |",
        "| --- | ---: | ---: | ---: | ---: |",
        f"| Exit / Stage | {md_cell(b['run']['exit'])} / {md_cell(b['run']['stage'])} | "
        f"{md_cell(c['run']['exit'])} / {md_cell(c['run']['stage'])} | — | — |",
        f"| Stop | {md_cell(b['stop']['kind'])} ({md_cell(b['stop']['reason'])}) | "
        f"{md_cell(c['stop']['kind'])} ({md_cell(c['stop']['reason'])}) | — | — |",
    ]
    metric_rows = (
        ("Duration (s)", "seconds", 2),
        ("Frames presented", "frames_presented", 0),
        ("Average FPS", "average_fps", 2),
        ("Frame p50 (ms)", "frame_ms.p50", 2),
        ("Frame p90 (ms)", "frame_ms.p90", 2),
        ("Frame p99 (ms)", "frame_ms.p99", 2),
        ("Longest frame (ms)", "longest_frame_ms", 2),
        ("Shaders compiled", "shaders.compiled", 0),
        ("Shaders failed", "shaders.failed", 0),
        ("Shader cache hits", "shaders.cache_hits", 0),
        ("Shader compile time (ms)", "shaders.compile_ms", 2),
        ("Slow shader compiles", "shaders.slow_compiles", 0),
        ("Missing functions", "missing_functions", 0),
        ("Missing function calls", "missing_calls", 0),
        ("Unsupported shader ops", "unsupported_instructions", 0),
        ("Rejected image formats", "rejected_image_formats", 0),
        ("Rejected descriptors", "rejected_descriptors", 0),
    )
    for label, key, precision in metric_rows:
        item = m[key]
        if item["baseline"] is None and item["candidate"] is None:
            continue
        lines.append(
            f"| {label} | {format_num(item['baseline'], precision)} | {format_num(item['candidate'], precision)} | "
            f"{format_num(item['change'], precision, signed=True)} | {format_pct(item['change_pct'])} |"
        )
    if rr["missing_added"] or rr["missing_resolved"]:
        lines.append("")
        if rr["missing_added"]:
            preview = ", ".join(f"`{md_inline(x)}`" for x in rr["missing_added"][:DIAGNOSTIC_PREVIEW])
            extra = f" (+{len(rr['missing_added']) - DIAGNOSTIC_PREVIEW} more)" if len(rr["missing_added"]) > DIAGNOSTIC_PREVIEW else ""
            lines.append(f"- New missing functions in candidate: {preview}{extra}")
        if rr["missing_resolved"]:
            preview = ", ".join(f"`{md_inline(x)}`" for x in rr["missing_resolved"][:DIAGNOSTIC_PREVIEW])
            extra = f" (+{len(rr['missing_resolved']) - DIAGNOSTIC_PREVIEW} more)" if len(rr["missing_resolved"]) > DIAGNOSTIC_PREVIEW else ""
            lines.append(f"- Resolved missing functions in candidate: {preview}{extra}")
    if rr["unsupported_added"] or rr["unsupported_resolved"]:
        if not (rr["missing_added"] or rr["missing_resolved"]):
            lines.append("")
        if rr["unsupported_added"]:
            preview = ", ".join(f"`{md_inline(x)}`" for x in rr["unsupported_added"][:DIAGNOSTIC_PREVIEW])
            extra = f" (+{len(rr['unsupported_added']) - DIAGNOSTIC_PREVIEW} more)" if len(rr["unsupported_added"]) > DIAGNOSTIC_PREVIEW else ""
            lines.append(f"- New unsupported shader ops in candidate: {preview}{extra}")
        if rr["unsupported_resolved"]:
            preview = ", ".join(f"`{md_inline(x)}`" for x in rr["unsupported_resolved"][:DIAGNOSTIC_PREVIEW])
            extra = f" (+{len(rr['unsupported_resolved']) - DIAGNOSTIC_PREVIEW} more)" if len(rr["unsupported_resolved"]) > DIAGNOSTIC_PREVIEW else ""
            lines.append(f"- Resolved unsupported shader ops in candidate: {preview}{extra}")
    return lines


def render_perf_section(perf, b_label, c_label, top_phases):
    b, c = perf["baseline"], perf["candidate"]
    lines = [
        "### Performance Summary A/B",
        "",
        f"Baseline commit `{md_inline(b['commit'])}` ({b['presents']} presents, {b['window']['ms']:.1f} ms, `{md_inline(b['window']['spec'])}`) "
        f"vs candidate commit `{md_inline(c['commit'])}` ({c['presents']} presents, {c['window']['ms']:.1f} ms, `{md_inline(c['window']['spec'])}`).",
        "",
        f"| Metric (ms) | {md_cell(b_label)} | {md_cell(c_label)} | Delta | Delta (%) |",
        "| --- | ---: | ---: | ---: | ---: |",
    ]
    for name in ("frame_ms.p50", "frame_ms.p90", "frame_ms.p99", "frame_ms.max", "mean_frame_ms", "gpu_busy_ms_per_present"):
        item = perf["metrics_ms"].get(name)
        if item is None:
            continue
        lines.append(
            f"| {md_cell(name)} | {format_num(item['baseline'], 3)} | {format_num(item['candidate'], 3)} | "
            f"{format_num(item['change'], 3, signed=True)} | {format_pct(item['change_pct'])} |"
        )

    phases = perf.get("top_phases_ms_per_frame") or {}
    if phases and top_phases > 0:
        ranked = sorted(
            phases.items(),
            key=lambda kv: (-(abs(kv[1]["change"]) if is_number(kv[1].get("change")) else -1.0), kv[0]),
        )[:top_phases]
        lines.extend([
            "",
            f"<details><summary>Top {len(ranked)} changed phases (ms/frame)</summary>",
            "",
            f"| Phase | {md_cell(b_label)} | {md_cell(c_label)} | Delta | Delta (%) |",
            "| --- | ---: | ---: | ---: | ---: |",
        ])
        for name, item in ranked:
            lines.append(
                f"| {md_cell(name)} | {format_num(item.get('baseline'), 3)} | {format_num(item.get('candidate'), 3)} | "
                f"{format_num(item.get('change'), 3, signed=True)} | {format_pct(item.get('change_pct'))} |"
            )
        lines.extend(["", "</details>"])

    workers = perf.get("worker_busy_pct") or {}
    if workers:
        lines.extend([
            "",
            "<details><summary>Worker busy time (%)</summary>",
            "",
            f"| Worker | {md_cell(b_label)} | {md_cell(c_label)} | Delta (pp) | Delta (%) |",
            "| --- | ---: | ---: | ---: | ---: |",
        ])
        for name, item in workers.items():
            lines.append(
                f"| {md_cell(name)} | {format_num(item.get('baseline'), 2)} | {format_num(item.get('candidate'), 2)} | "
                f"{format_num(item.get('change'), 2, signed=True)} | {format_pct(item.get('change_pct'))} |"
            )
        lines.extend(["", "</details>"])

    graphics = perf.get("graphics_track") or {}
    if any(item.get("baseline") is not None or item.get("candidate") is not None for item in graphics.values()):
        lines.extend([
            "",
            "<details><summary>Graphics track (per present)</summary>",
            "",
            f"| Metric | {md_cell(b_label)} | {md_cell(c_label)} | Delta | Delta (%) |",
            "| --- | ---: | ---: | ---: | ---: |",
        ])
        for name, item in graphics.items():
            label = performance_compare.GRAPHICS_LABELS.get(name, name)
            lines.append(
                f"| {md_cell(label)} | {format_num(item.get('baseline'), 3)} | {format_num(item.get('candidate'), 3)} | "
                f"{format_num(item.get('change'), 3, signed=True)} | {format_pct(item.get('change_pct'))} |"
            )
        lines.extend(["", "</details>"])

    return lines


def render_frame_timing_section(ft, b_label, c_label):
    lines = [
        "### Frame Timing Stages A/B",
        "",
        f"Frames compared: {md_cell(b_label)} = **{ft['baseline_frames']}**, {md_cell(c_label)} = **{ft['candidate_frames']}** "
        f"(showing top {len(ft['stages'])} of {ft['total_stages']} stages by |delta ms/frame|).",
    ]
    if ft["stages"]:
        lines.extend([
            "",
            f"| Stage | {md_cell(b_label)} ms/f | {md_cell(c_label)} ms/f | Delta ms/f | Delta (%) | Calls/f (B -> C) | Max ms (B -> C) |",
            "| --- | ---: | ---: | ---: | ---: | ---: | ---: |",
        ])
        for row in ft["stages"]:
            ms = row["ms_per_frame"]
            calls = row["calls_per_frame"]
            mx = row["max_ms"]
            lines.append(
                f"| {md_cell(row['stage'])} | {format_num(ms['baseline'], 3)} | {format_num(ms['candidate'], 3)} | "
                f"{format_num(ms['change'], 3, signed=True)} | {format_pct(ms['change_pct'])} | "
                f"{format_num(calls['baseline'], 1)} -> {format_num(calls['candidate'], 1)} | "
                f"{format_num(mx['baseline'], 2)} -> {format_num(mx['candidate'], 2)} |"
            )
    return lines


def render_stutter_section(stutter, b_label, c_label):
    first = stutter["first"]
    second = stutter["second"]
    lines = ["### Shader Stutter"]
    if second is None:
        lines.extend([
            "",
            f"Single capture: **{first['frames']}** frames, **{first['slow_count']}** slow frames, "
            f"**{first['frames_with_activity']}** with shader activity, **{format_num(first['slow_overlap_ms'], 2)} ms** slow-frame overlap.",
        ])
        return lines

    slow_delta = safe_delta(first["slow_count"], second["slow_count"])
    activity_delta = safe_delta(first["frames_with_activity"], second["frames_with_activity"])
    overlap_delta = safe_delta(first["slow_overlap_ms"], second["slow_overlap_ms"])
    lines.extend([
        "",
        f"| Metric | {md_cell(b_label)} | {md_cell(c_label)} | Delta | Delta (%) |",
        "| --- | ---: | ---: | ---: | ---: |",
        f"| Total frames | {first['frames']} | {second['frames']} | {second['frames'] - first['frames']:+d} | "
        f"{format_pct(safe_delta(first['frames'], second['frames'])['change_pct'])} |",
        f"| Slow frames | {first['slow_count']} | {second['slow_count']} | {format_num(slow_delta['change'], 0, signed=True)} | {format_pct(slow_delta['change_pct'])} |",
        f"| Frames with shader activity | {first['frames_with_activity']} | {second['frames_with_activity']} | "
        f"{format_num(activity_delta['change'], 0, signed=True)} | {format_pct(activity_delta['change_pct'])} |",
        f"| Slow-frame shader overlap (ms) | {format_num(first['slow_overlap_ms'], 2)} | {format_num(second['slow_overlap_ms'], 2)} | "
        f"{format_num(overlap_delta['change'], 2, signed=True)} | {format_pct(overlap_delta['change_pct'])} |",
    ])
    if first["hit_rate"] is not None or second["hit_rate"] is not None:
        hit_delta = safe_delta(
            first["hit_rate"] * 100.0 if first["hit_rate"] is not None else None,
            second["hit_rate"] * 100.0 if second["hit_rate"] is not None else None,
        )
        lines.append(
            f"| Shader job cache hit rate (%) | {format_num(hit_delta['baseline'], 1)} | {format_num(hit_delta['candidate'], 1)} | "
            f"{format_num(hit_delta['change'], 1, signed=True)} | {format_pct(hit_delta['change_pct'])} |"
        )
    if first["peak_queued"] is not None or second["peak_queued"] is not None:
        q_delta = safe_delta(first["peak_queued"], second["peak_queued"])
        lines.append(
            f"| Peak queued shader jobs | {format_num(q_delta['baseline'], 0)} | {format_num(q_delta['candidate'], 0)} | "
            f"{format_num(q_delta['change'], 0, signed=True)} | {format_pct(q_delta['change_pct'])} |"
        )
    if first["repeated_misses_count"] is not None or second["repeated_misses_count"] is not None:
        rep_delta = safe_delta(first["repeated_misses_count"], second["repeated_misses_count"])
        lines.append(
            f"| Repeated shader misses | {format_num(rep_delta['baseline'], 0)} | {format_num(rep_delta['candidate'], 0)} | "
            f"{format_num(rep_delta['change'], 0, signed=True)} | {format_pct(rep_delta['change_pct'])} |"
        )
    return lines


def render_validation_section(val):
    verdict = "PASS" if val["passed"] else "FAIL"
    lines = [
        "### Vulkan Validation Gate",
        "",
        "| Field | Value |",
        "| --- | --- |",
        f"| Verdict | **{verdict}** (status: `{md_inline(val['status'])}`, exit code: `{val['exit_code']}`) |",
        f"| Tests / Pattern | {val['tests_count']} test(s) (`{md_inline(val['tests_pattern'] or 'unspecified')}`) |",
        f"| Iterations | baseline: {val['iterations_per_side']['baseline']}, candidate: {val['iterations_per_side']['candidate']} |",
        f"| Validation layer inserted | {val['layer_inserted_count']} run(s); missing-layer warnings: {val['missing_layer_messages']} |",
        f"| Failed / skipped runs | {len(val['failed_or_skipped_cases'])} |",
        f"| New diagnostics (`VUID-` / `SYNC-HAZARD-` / `UNASSIGNED-`) | {sum(len(v) for v in val['new_diagnostics'].values())} |",
    ]
    if val["new_diagnostics"]:
        lines.append("")
        lines.append("New diagnostics in candidate:")
        for test_name, items in val["new_diagnostics"].items():
            codes = ", ".join(f"`{md_inline(code)}`" for code in items)
            lines.append(f"- `{md_inline(test_name)}`: {codes}")
    if val["error"]:
        lines.extend(["", f"- Gate error: `{md_inline(val['error'])}`"])
    return lines


def render_observations_section(obs, b_label, c_label):
    lines = ["### Visual & Memory Guard Observations", ""]
    meta = []
    if obs.get("cache_state"):
        meta.append(f"shader cache: **{md_inline(obs['cache_state'])}**")
    if "alternating" in obs:
        meta.append(f"alternating runs: **{'yes' if obs['alternating'] else 'no'}**")
    if meta:
        lines.append("- Run protocol: " + ", ".join(meta))

    visual = obs.get("visual")
    if visual:
        parts = []
        if visual.get("status"):
            parts.append(f"status=**{md_inline(visual['status'])}**")
        if "baseline_clean" in visual and "baseline_total" in visual:
            parts.append(f"{md_inline(b_label)}={visual['baseline_clean']}/{visual['baseline_total']} clean")
        if "candidate_clean" in visual and "candidate_total" in visual:
            parts.append(f"{md_inline(c_label)}={visual['candidate_clean']}/{visual['candidate_total']} clean")
        if "byte_identical" in visual:
            parts.append(f"byte-identical={'yes' if visual['byte_identical'] else 'no'}")
        if parts:
            lines.append("- Visual check: " + ", ".join(parts))
        if visual.get("notes"):
            lines.append(f"- Visual notes: {md_inline(visual['notes'])}")

    guard = obs.get("memory_guard")
    if guard:
        b = guard.get("baseline") or {}
        c = guard.get("candidate") or {}
        lines.extend([
            "",
            f"Memory guard thresholds: private <= **{format_num(guard['private_limit_mib'], 0)} MiB**, free commit >= **{format_num(guard['min_commit_mib'], 0)} MiB**.",
            "",
            f"| Memory / Refusal Metric | {md_cell(b_label)} | {md_cell(c_label)} | Delta | Delta (%) |",
            "| --- | ---: | ---: | ---: | ---: |",
        ])
        for label, key, precision in (
            ("Peak private memory (MiB)", "peak_private_mib", 1),
            ("Min free commit (MiB)", "min_free_commit_mib", 1),
            ("Host import refusals", "host_import_refusals", 0),
            ("Remembered refusals", "remembered_refusals", 0),
            ("Evictions", "evictions", 0),
        ):
            if key not in b and key not in c:
                continue
            item = safe_delta(b.get(key), c.get(key))
            lines.append(
                f"| {label} | {format_num(item['baseline'], precision)} | {format_num(item['candidate'], precision)} | "
                f"{format_num(item['change'], precision, signed=True)} | {format_pct(item['change_pct'])} |"
            )
        if "stop_reason" in b or "stop_reason" in c:
            lines.append(f"| Stop reason | {md_cell(b.get('stop_reason'))} | {md_cell(c.get('stop_reason'))} | — | — |")

    for note in obs.get("notes") or ():
        lines.append(f"- Note: {md_inline(note)}")
    return lines


def render_markdown(evidence, top_phases=8):
    meta = evidence["metadata"]
    b_label = meta["baseline_label"]
    c_label = meta["candidate_label"]
    lines = []

    heading = "## Game Test A/B Evidence"
    if meta["pr"]:
        heading += f" ({md_inline(meta['pr'])})"
    if meta["title"]:
        heading += f" — {md_inline(meta['title'])}"
    if meta["agent"]:
        agent_name = md_inline(meta["agent"]).lstrip("@")
        lines.append(f"{agent_name}:")
        lines.append("")
    lines.append(heading)
    lines.append("")
    if meta["scene"]:
        lines.append(f"- **Scene**: {md_inline(meta['scene'])}")
    lines.append(f"- **GPUs tested**: {meta['gpu_tested']}")
    cov = evidence["coverage"]
    lines.append(
        "- **Evidence bundle**: "
        + ", ".join(f"{name.replace('_', ' ')}={status}" for name, status in cov.items())
    )

    context_lines = render_context_table(evidence, b_label, c_label)
    if context_lines:
        lines.extend(["", *context_lines])

    if evidence["context_differences"]:
        lines.extend([
            "",
            "<details><summary>Recorded configuration differences</summary>",
            "",
            f"| Setting | {md_cell(b_label)} | {md_cell(c_label)} |",
            "| --- | --- | --- |",
        ])
        for key, diff in sorted(evidence["context_differences"].items()):
            lines.append(f"| {md_cell(key)} | {md_cell(diff['baseline'])} | {md_cell(diff['candidate'])} |")
        lines.extend(["", "</details>"])

    if evidence["run_reports"] is not None:
        lines.extend(["", *render_run_report_section(evidence["run_reports"], b_label, c_label)])
    if evidence["performance"] is not None:
        lines.extend(["", *render_perf_section(evidence["performance"], b_label, c_label, top_phases)])
    if evidence["frame_timing"] is not None:
        lines.extend(["", *render_frame_timing_section(evidence["frame_timing"], b_label, c_label)])
    if evidence["shader_stutter"] is not None:
        lines.extend(["", *render_stutter_section(evidence["shader_stutter"], b_label, c_label)])
    if evidence["vulkan_validation"] is not None:
        lines.extend(["", *render_validation_section(evidence["vulkan_validation"])])
    if evidence["observations"] is not None:
        lines.extend(["", *render_observations_section(evidence["observations"], b_label, c_label)])

    lines.extend(["", "### Caveats & Readiness"])
    if evidence["blocking_issues"]:
        lines.append("")
        lines.append("**Blocking issues:**")
        for item in evidence["blocking_issues"]:
            lines.append(f"- {md_inline(item)}")
    if evidence["warnings"]:
        lines.append("")
        lines.append("**Warnings / caveats:**")
        for item in evidence["warnings"]:
            lines.append(f"- {md_inline(item)}")
    if evidence["missing_evidence"]:
        lines.append("")
        lines.append("**Not provided (unverified):**")
        for item in evidence["missing_evidence"]:
            lines.append(f"- {md_inline(item)}")
    if not evidence["blocking_issues"] and not evidence["warnings"] and not evidence["missing_evidence"]:
        lines.append("")
        lines.append("- All evidence inputs supplied with no detected blocking issues or caveats.")
    lines.append("")
    lines.append("_Generated locally from supplied JSON artifacts; does not claim statistical significance or replace owner visual sign-off._")
    return "\n".join(lines) + "\n"


def non_negative_int_arg(value):
    try:
        parsed = int(value)
    except ValueError:
        raise argparse.ArgumentTypeError("must be a non-negative integer") from None
    if parsed < 0:
        raise argparse.ArgumentTypeError("must be a non-negative integer")
    return parsed


def build_parser():
    parser = argparse.ArgumentParser(
        description="Assemble a standardized GitHub-issue-ready Markdown or JSON A/B evidence block from AnyPS5 run reports, performance summaries, frame timings, shader stutter, Vulkan validation gate, and manual observations."
    )
    parser.add_argument("--baseline-report", type=Path, help="baseline anyps5-report.json")
    parser.add_argument("--candidate-report", type=Path, help="candidate anyps5-report.json")
    parser.add_argument("--baseline-recipe", type=Path, help="optional baseline anyps5-recipe.json")
    parser.add_argument("--candidate-recipe", type=Path, help="optional candidate anyps5-recipe.json")
    parser.add_argument("--baseline-perf", type=Path, help="baseline aps5-summary.jsonl")
    parser.add_argument("--candidate-perf", type=Path, help="candidate aps5-summary.jsonl")
    parser.add_argument("--perf-compare", type=Path, help="pre-computed JSON from performance_compare.py --json")
    for side in ("baseline", "candidate"):
        group = parser.add_mutually_exclusive_group()
        group.add_argument(f"--{side}-perf-trace", help=f"exact trace field in {side} aps5-summary.jsonl")
        group.add_argument(f"--{side}-perf-line", type=performance_compare.positive_line_number,
                           help=f"one-based file line in {side} aps5-summary.jsonl")
    parser.add_argument("--baseline-frame-timing", type=Path, help="baseline JSON from frame_timing_report.py --json")
    parser.add_argument("--candidate-frame-timing", type=Path, help="candidate JSON from frame_timing_report.py --json")
    parser.add_argument("--shader-stutter", type=Path, help="JSON from shader_stutter.py (preferably with --compare)")
    parser.add_argument("--validation", type=Path, help="report.json from vulkan_validation_gate.py")
    parser.add_argument("--observations", type=Path, help="optional JSON with visual and memory-guard observations")
    parser.add_argument("--pr", help="PR or issue reference (e.g. #349)")
    parser.add_argument("--title", help="short title for the evidence heading")
    parser.add_argument("--agent", help="optional agent name prefix without '@' (e.g. Gemini, Claude, GPT)")
    parser.add_argument("--scene", help="scene description (overrides scene in --observations)")
    parser.add_argument("--baseline-label", default="baseline", help="column label for baseline (default: baseline)")
    parser.add_argument("--candidate-label", default="candidate", help="column label for candidate (default: candidate)")
    parser.add_argument("--top-phases", type=non_negative_int_arg, default=8, help="max performance phases to display (default: 8)")
    parser.add_argument("--top-stages", type=non_negative_int_arg, default=10, help="max frame-timing stages to display (default: 10)")
    parser.add_argument("--require-matching-context", action="store_true",
                        help="exit 2 without output when recorded configuration/context differs between baseline and candidate")
    parser.add_argument("--fail-on-issues", action="store_true",
                        help="emit the report and exit 1 if blocking issues are detected")
    parser.add_argument("--json", action="store_true", help="emit structured JSON instead of Markdown")
    parser.add_argument("--output", type=Path, help="write output to a file instead of stdout (fails if file exists unless --overwrite)")
    parser.add_argument("--overwrite", action="store_true", help="allow --output to overwrite an existing file")
    return parser


def validate_cli_pairs(parser, args):
    if bool(args.baseline_report) != bool(args.candidate_report):
        parser.error("--baseline-report and --candidate-report must be provided together")
    if args.baseline_recipe and not args.baseline_report:
        parser.error("--baseline-recipe requires --baseline-report")
    if args.candidate_recipe and not args.candidate_report:
        parser.error("--candidate-recipe requires --candidate-report")
    if bool(args.baseline_perf) != bool(args.candidate_perf):
        parser.error("--baseline-perf and --candidate-perf must be provided together")
    if args.perf_compare and (args.baseline_perf or args.candidate_perf):
        parser.error("--perf-compare cannot be combined with --baseline-perf/--candidate-perf")
    if (args.baseline_perf_trace or args.baseline_perf_line) and not args.baseline_perf:
        parser.error("--baseline-perf-trace/--baseline-perf-line require --baseline-perf")
    if (args.candidate_perf_trace or args.candidate_perf_line) and not args.candidate_perf:
        parser.error("--candidate-perf-trace/--candidate-perf-line require --candidate-perf")
    if bool(args.baseline_frame_timing) != bool(args.candidate_frame_timing):
        parser.error("--baseline-frame-timing and --candidate-frame-timing must be provided together")
    if not any((args.baseline_report, args.baseline_perf, args.perf_compare,
                args.baseline_frame_timing, args.shader_stutter, args.validation, args.observations)):
        parser.error("at least one evidence input is required")


def write_output_file(path, text, overwrite):
    path = Path(path)
    if overwrite:
        path.write_text(text, encoding="utf-8")
        return
    try:
        with path.open("x", encoding="utf-8") as handle:
            handle.write(text)
    except FileExistsError:
        raise ValueError(f"output file already exists: {path} (pass --overwrite to replace)") from None
    except BaseException:
        with suppress(OSError):
            path.unlink()
        raise


def main(argv=None):
    for stream in (sys.stdout, sys.stderr):
        if hasattr(stream, "reconfigure"):
            stream.reconfigure(encoding="utf-8", errors="backslashreplace")
    parser = build_parser()
    args = parser.parse_args(argv)
    validate_cli_pairs(parser, args)

    try:
        run_reports = None
        if args.baseline_report:
            b_rep = read_run_report(args.baseline_report, "baseline-report")
            c_rep = read_run_report(args.candidate_report, "candidate-report")
            b_rec = read_recipe(args.baseline_recipe, "baseline-recipe") if args.baseline_recipe else None
            c_rec = read_recipe(args.candidate_recipe, "candidate-recipe") if args.candidate_recipe else None
            run_reports = compare_run_reports(b_rep, c_rep, b_rec, c_rec)

        perf_compare = None
        if args.baseline_perf:
            b_perf = performance_compare.load_summary(
                args.baseline_perf, args.baseline_perf_trace, summary_line=args.baseline_perf_line
            )
            c_perf = performance_compare.load_summary(
                args.candidate_perf, args.candidate_perf_trace, summary_line=args.candidate_perf_line
            )
            perf_compare = performance_compare.compare(b_perf, c_perf)
        elif args.perf_compare:
            perf_compare = validate_perf_compare_report(
                read_json_object(args.perf_compare, "perf-compare"), args.perf_compare
            )

        frame_timing = None
        if args.baseline_frame_timing:
            b_ft = validate_frame_timing(
                read_json_object(args.baseline_frame_timing, "baseline-frame-timing"),
                args.baseline_frame_timing, "baseline-frame-timing",
            )
            c_ft = validate_frame_timing(
                read_json_object(args.candidate_frame_timing, "candidate-frame-timing"),
                args.candidate_frame_timing, "candidate-frame-timing",
            )
            frame_timing = compare_frame_timings(b_ft, c_ft, args.top_stages)

        shader_stutter = None
        if args.shader_stutter:
            shader_stutter = validate_shader_stutter(
                read_json_object(args.shader_stutter, "shader-stutter"), args.shader_stutter
            )

        validation = None
        if args.validation:
            validation = summarize_validation_gate(
                validate_validation_gate(read_json_object(args.validation, "validation"), args.validation)
            )

        observations = None
        if args.observations:
            observations = validate_observations(
                read_json_object(args.observations, "observations"), args.observations
            )

        evidence = build_evidence(
            pr=args.pr,
            title=args.title,
            agent=args.agent,
            scene=args.scene,
            baseline_label=args.baseline_label,
            candidate_label=args.candidate_label,
            run_reports=run_reports,
            perf_compare=perf_compare,
            frame_timing=frame_timing,
            shader_stutter=shader_stutter,
            validation=validation,
            observations=observations,
        )

        if args.require_matching_context and evidence["context_differences"]:
            keys = ", ".join(sorted(evidence["context_differences"]))
            raise ValueError(f"recorded configuration differs: {keys}")

        if args.json:
            try:
                rendered = json.dumps(evidence, indent=2, ensure_ascii=False, allow_nan=False) + "\n"
            except RecursionError as error:
                raise ValueError(f"JSON report: {error}") from error
        else:
            rendered = render_markdown(evidence, top_phases=args.top_phases)

        if args.output is not None:
            write_output_file(args.output, rendered, args.overwrite)
        else:
            performance_compare.write_stdout(rendered)
    except (OSError, UnicodeError, ValueError, OverflowError, RecursionError) as error:
        parser.exit(2, f"{parser.prog}: {error}\n")

    if args.fail_on_issues and evidence["blocking_issues"]:
        return 1
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
