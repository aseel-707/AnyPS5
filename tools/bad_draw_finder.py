import argparse
import contextlib
import datetime
import json
import math
import os
import shutil
import subprocess
import sys
import tempfile
import time
from pathlib import Path


MUTEX_NAME = r"Global\AnyPS5AgentBuild"
MIN_COMMIT_HEAD_MIB = 1024
MAX_SKIP_SHADERS = 256
STAGE_NAMES = {
    0: "CS",
    1: "PS",
    2: "VS",
    3: "GS",
    4: "HS",
    5: "DS",
    6: "MS",
}
DEFAULT_REPLAY_ENV = {
    "APS5_OUTPUT_RESOLUTION": "1280x720",
    "APS5_BINDLESS_BUDGET_MIB": "512",
    "APS5_STAGING_POOL_MIB": "128",
    "APS5_UNIT_SHADOW_MIB": "128",
    "APS5_HOST_IMPORT_MIB": "8192",
    "APS5_HOST_IMPORT_WINDOW_MIB": "64",
    "ANYPS5_PERFORMANCE_MODE": "performance",
    "APS5_DEVICE_LOCAL_BUDGET_MIB": "4608",
    "APS5_PIPELINE_CACHE_NO_SAVE": "1",
    "APS5_SHADER_CACHE_NO_PRUNE": "1",
}


if os.name == "nt":
    import ctypes
    from ctypes import wintypes

    class MemoryStatusEx(ctypes.Structure):
        _fields_ = [
            ("dwLength", wintypes.DWORD),
            ("dwMemoryLoad", wintypes.DWORD),
            ("ullTotalPhys", ctypes.c_uint64),
            ("ullAvailPhys", ctypes.c_uint64),
            ("ullTotalPageFile", ctypes.c_uint64),
            ("ullAvailPageFile", ctypes.c_uint64),
            ("ullTotalVirtual", ctypes.c_uint64),
            ("ullAvailVirtual", ctypes.c_uint64),
            ("ullAvailExtendedVirtual", ctypes.c_uint64),
        ]

    class ProcessMemoryCountersEx(ctypes.Structure):
        _fields_ = [
            ("cb", wintypes.DWORD),
            ("PageFaultCount", wintypes.DWORD),
            ("PeakWorkingSetSize", ctypes.c_size_t),
            ("WorkingSetSize", ctypes.c_size_t),
            ("QuotaPeakPagedPoolUsage", ctypes.c_size_t),
            ("QuotaPagedPoolUsage", ctypes.c_size_t),
            ("QuotaPeakNonPagedPoolUsage", ctypes.c_size_t),
            ("QuotaNonPagedPoolUsage", ctypes.c_size_t),
            ("PagefileUsage", ctypes.c_size_t),
            ("PeakPagefileUsage", ctypes.c_size_t),
            ("PrivateUsage", ctypes.c_size_t),
        ]

    KERNEL32 = ctypes.WinDLL("kernel32", use_last_error=True)
    PSAPI = ctypes.WinDLL("psapi", use_last_error=True)
    KERNEL32.CreateMutexW.argtypes = [wintypes.LPVOID, wintypes.BOOL, wintypes.LPCWSTR]
    KERNEL32.CreateMutexW.restype = wintypes.HANDLE
    KERNEL32.WaitForSingleObject.argtypes = [wintypes.HANDLE, wintypes.DWORD]
    KERNEL32.WaitForSingleObject.restype = wintypes.DWORD
    KERNEL32.ReleaseMutex.argtypes = [wintypes.HANDLE]
    KERNEL32.ReleaseMutex.restype = wintypes.BOOL
    KERNEL32.CloseHandle.argtypes = [wintypes.HANDLE]
    KERNEL32.CloseHandle.restype = wintypes.BOOL
    KERNEL32.OpenProcess.argtypes = [wintypes.DWORD, wintypes.BOOL, wintypes.DWORD]
    KERNEL32.OpenProcess.restype = wintypes.HANDLE
    KERNEL32.GlobalMemoryStatusEx.argtypes = [ctypes.POINTER(MemoryStatusEx)]
    KERNEL32.GlobalMemoryStatusEx.restype = wintypes.BOOL
    PSAPI.GetProcessMemoryInfo.argtypes = [wintypes.HANDLE, ctypes.POINTER(ProcessMemoryCountersEx), wintypes.DWORD]
    PSAPI.GetProcessMemoryInfo.restype = wintypes.BOOL


def get_free_commit_mib():
    if os.name != "nt":
        return 100000
    status = MemoryStatusEx()
    status.dwLength = ctypes.sizeof(MemoryStatusEx)
    if not KERNEL32.GlobalMemoryStatusEx(ctypes.byref(status)):
        return 100000
    return int(round(status.ullAvailPageFile / (1024 * 1024)))


def get_process_private_mib(pid):
    if os.name != "nt":
        return 0
    handle = KERNEL32.OpenProcess(0x0400 | 0x0010, False, pid)
    if not handle:
        return 0
    try:
        counters = ProcessMemoryCountersEx()
        counters.cb = ctypes.sizeof(ProcessMemoryCountersEx)
        if not PSAPI.GetProcessMemoryInfo(handle, ctypes.byref(counters), counters.cb):
            return 0
        return int(round(counters.PrivateUsage / (1024 * 1024)))
    finally:
        KERNEL32.CloseHandle(handle)


@contextlib.contextmanager
def replay_lock(lock_file, description, wait_minutes=5, enabled=True):
    if not enabled or os.name != "nt":
        yield
        return
    mutex = KERNEL32.CreateMutexW(None, False, MUTEX_NAME)
    if not mutex:
        raise OSError(ctypes.get_last_error(), "CreateMutexW failed")
    owned = False
    try:
        wait_ms = max(1, int(wait_minutes * 60 * 1000))
        code = KERNEL32.WaitForSingleObject(mutex, wait_ms)
        if code not in (0, 0x80):
            holder = Path(lock_file).read_text(encoding="utf-8", errors="replace").strip() if lock_file and Path(lock_file).exists() else "unknown"
            raise RuntimeError(f"could not acquire {MUTEX_NAME} lock (holder: {holder})")
        owned = True
        if lock_file:
            Path(lock_file).parent.mkdir(parents=True, exist_ok=True)
            Path(lock_file).write_text(
                f"{description} since {datetime.datetime.now().strftime('%Y-%m-%d %H:%M')}\n",
                encoding="utf-8",
            )
        yield
    finally:
        if owned:
            if lock_file:
                Path(lock_file).unlink(missing_ok=True)
            KERNEL32.ReleaseMutex(mutex)
        KERNEL32.CloseHandle(mutex)


def parse_kv_list(items):
    parsed = {}
    for entry in items or []:
        if "=" not in entry:
            raise ValueError(f"expected KEY=VALUE, got {entry!r}")
        key, val = entry.split("=", 1)
        key = key.strip()
        if not key:
            raise ValueError("environment variable name must not be empty")
        parsed[key] = val.strip()
    return parsed


def build_replay_env(libs_dir, cache_dir, extra_env, skip_shader_file=None):
    env = {k: v for k, v in os.environ.items() if not (k.startswith("APS5_") or k.startswith("ANYPS5_"))}
    env.update(DEFAULT_REPLAY_ENV)
    if cache_dir:
        env["ANYPS5_SHADER_CACHE_DIR"] = str(cache_dir)
    if extra_env:
        env.update(extra_env)
    if skip_shader_file:
        env["APS5_SKIP_SHADER_FILE"] = str(skip_shader_file)
    if libs_dir:
        sep = ";" if os.name == "nt" else ":"
        key = "PATH" if os.name == "nt" else "LD_LIBRARY_PATH"
        existing = env.get(key, "")
        env[key] = f"{libs_dir}{sep}{existing}" if existing else str(libs_dir)
    return env


def parse_shaders_output(stdout_text):
    by_code = {}
    for raw in stdout_text.splitlines():
        line = raw.strip()
        if not line.startswith("{"):
            continue
        try:
            entry = json.loads(line)
        except json.JSONDecodeError:
            continue
        if not isinstance(entry, dict) or "code" not in entry:
            continue
        code = int(entry["code"])
        hex_addr = f"0x{code:x}"
        stage_id = entry.get("type")
        info = {
            "id": hex_addr,
            "code": code,
            "hex": f"{code:x}",
            "type": stage_id,
            "stage": STAGE_NAMES.get(stage_id, str(stage_id)),
            "bytes": entry.get("bytes"),
            "hash": entry.get("hash"),
            "ordinal": entry.get("ordinal"),
            "in_window": bool(entry.get("in_window", False)),
        }
        if hex_addr not in by_code or (info["in_window"] and not by_code[hex_addr]["in_window"]):
            by_code[hex_addr] = info
    return list(by_code.values())


def load_shader_list_file(path):
    shaders = []
    seen = set()
    for raw in Path(path).read_text(encoding="utf-8-sig").splitlines():
        line = raw.split("#", 1)[0].strip()
        if not line:
            continue
        for token in line.split():
            cleaned = token.lower().removeprefix("0x")
            try:
                code = int(cleaned, 16)
            except ValueError as error:
                raise ValueError(f"invalid hex shader address {token!r} in {path}") from error
            hex_addr = f"0x{code:x}"
            if hex_addr not in seen:
                seen.add(hex_addr)
                shaders.append(
                    {
                        "id": hex_addr,
                        "code": code,
                        "hex": f"{code:x}",
                        "type": None,
                        "stage": "unknown",
                        "bytes": None,
                        "hash": None,
                        "ordinal": None,
                        "in_window": True,
                    }
                )
    return shaders


def discover_shaders(replay_exe, capture_dir, libs_dir, *, in_window_only=False, stages=None):
    env = build_replay_env(libs_dir, None, None)
    proc = subprocess.run(
        [str(replay_exe), str(capture_dir), "--shaders"],
        env=env,
        capture_output=True,
        text=True,
        encoding="utf-8",
        errors="replace",
        check=False,
    )
    if proc.returncode != 0:
        raise RuntimeError(f"agc_frame_replay --shaders failed ({proc.returncode}): {proc.stderr.strip()}")
    shaders = parse_shaders_output(proc.stdout)
    if in_window_only:
        shaders = [s for s in shaders if s["in_window"]]
    if stages:
        allowed = {st.strip().upper() for st in stages}
        shaders = [s for s in shaders if s["stage"].upper() in allowed or str(s["type"]) in allowed]
    return shaders


def write_filter_plan(plan_path, drop_call_indices):
    tools_dir = str(Path(__file__).resolve().parent)
    if tools_dir not in sys.path:
        sys.path.insert(0, tools_dir)
    try:
        from frame_capture_minimize import Minimizer
        Minimizer.write_plan(Path(plan_path), drop_call_indices, ())
        return
    except ImportError:
        pass
    lines = ["aps5-frame-filter 1"]
    lines.extend(f"call {int(idx)}" for idx in sorted(set(int(i) for i in drop_call_indices)))
    Path(plan_path).write_text("\n".join(lines) + "\n", encoding="ascii")


def discover_calls(filter_exe, capture_dir, libs_dir, call_kinds=("submit",)):
    env = build_replay_env(libs_dir, None, None)
    proc = subprocess.run(
        [str(filter_exe), "inspect", str(capture_dir)],
        env=env,
        capture_output=True,
        text=True,
        encoding="utf-8",
        errors="replace",
        check=False,
    )
    if proc.returncode != 0:
        raise RuntimeError(f"agc_frame_capture_filter inspect failed ({proc.returncode}): {proc.stderr.strip()}")
    desc = json.loads(proc.stdout)
    raw_calls = desc.get("calls")
    if not isinstance(raw_calls, list):
        raise RuntimeError("agc_frame_capture_filter inspect output is missing calls list")
    tools_dir = str(Path(__file__).resolve().parent)
    if tools_dir not in sys.path:
        sys.path.insert(0, tools_dir)
    try:
        from frame_capture_minimize import Minimizer
        Minimizer.validate_entries(raw_calls, "calls")
    except ImportError:
        pass
    allowed = {k.strip().lower() for k in (call_kinds or ()) if k and k.strip()}
    include_all = not allowed or "all" in allowed
    calls = []
    for entry in raw_calls:
        kind = entry.get("kind")
        if kind in ("frame-start", "end"):
            continue
        if not include_all and str(kind).lower() not in allowed:
            continue
        idx = int(entry["index"])
        calls.append({"id": f"call:{idx}", "index": idx, "kind": kind, "entry": entry})
    return calls


def materialize_filtered_capture(filter_exe, capture_dir, drop_call_indices, out_dir, libs_dir):
    plan_path = Path(out_dir).with_suffix(".plan")
    write_filter_plan(plan_path, drop_call_indices)
    env = build_replay_env(libs_dir, None, None)
    try:
        proc = subprocess.run(
            [str(filter_exe), "apply", str(capture_dir), str(plan_path), str(out_dir)],
            env=env,
            capture_output=True,
            text=True,
            encoding="utf-8",
            errors="replace",
            check=False,
        )
        if proc.returncode != 0:
            raise RuntimeError(f"agc_frame_capture_filter apply failed ({proc.returncode}): {proc.stderr.strip()}")
    finally:
        plan_path.unlink(missing_ok=True)


def run_replay_trial(
    *,
    replay_exe,
    capture_dir,
    frames_dir,
    libs_dir,
    cache_dir,
    extra_env,
    replay_args,
    skip_shader_file,
    limit_mib,
    timeout_s,
    frame_index,
):
    Path(frames_dir).mkdir(parents=True, exist_ok=True)
    env = build_replay_env(libs_dir, cache_dir, extra_env, skip_shader_file=skip_shader_file)
    cmd = [str(replay_exe), str(capture_dir), "--frames", str(frames_dir)] + list(replay_args or [])
    err_path = Path(frames_dir).parent / "err.log"
    out_path = Path(frames_dir).parent / "out.log"
    peak_mib = 0
    stop_reason = "exited"
    start_t = time.monotonic()
    with err_path.open("w", encoding="utf-8") as err_h, out_path.open("w", encoding="utf-8") as out_h:
        proc = subprocess.Popen(cmd, cwd=str(Path(frames_dir).parent), env=env, stdout=out_h, stderr=err_h)
        try:
            while proc.poll() is None:
                pm = get_process_private_mib(proc.pid)
                head = get_free_commit_mib()
                if pm > peak_mib:
                    peak_mib = pm
                if pm > limit_mib:
                    stop_reason = f"PM guard ({limit_mib} MiB)"
                    break
                if head < MIN_COMMIT_HEAD_MIB:
                    stop_reason = f"COMMIT_HEAD guard ({MIN_COMMIT_HEAD_MIB} MiB)"
                    break
                if time.monotonic() - start_t > timeout_s:
                    stop_reason = f"timeout {timeout_s} s"
                    break
                time.sleep(0.2)
            if proc.poll() is None:
                proc.kill()
                proc.wait(timeout=15)
        finally:
            if proc.poll() is None:
                proc.kill()
                proc.wait(timeout=15)
    elapsed_s = round(time.monotonic() - start_t, 2)
    frame_path = Path(frames_dir) / f"replay-{frame_index}.bmp"
    ref_frame_path = Path(frames_dir) / f"reference-{frame_index}.bmp"
    err_tail = ""
    if err_path.is_file():
        tail_lines = [line.strip() for line in err_path.read_text(encoding="utf-8", errors="replace").splitlines() if line.strip()][-3:]
        err_tail = " | ".join(tail_lines)
    return {
        "frame_path": frame_path if frame_path.is_file() else None,
        "ref_frame_path": ref_frame_path if ref_frame_path.is_file() else None,
        "exit_code": proc.returncode,
        "seconds": elapsed_s,
        "peak_mib": peak_mib,
        "stop": stop_reason,
        "err_tail": err_tail,
    }


def score_frame_with_tool3(checker_tool, frame_path, ref_path, regions_path, metric_name, checker_extra_args=None):
    tool = Path(checker_tool) if checker_tool else Path(__file__).resolve().with_name("screenshot_metrics.py")
    if not tool.is_file():
        raise FileNotFoundError(f"Tool 3 (screenshot_metrics.py) not found at {tool}")
    cmd = [
        sys.executable,
        str(tool),
        "--candidate",
        str(frame_path),
        "--json",
    ]
    if ref_path:
        cmd.extend(["--ref", str(ref_path)])
    if regions_path:
        cmd.extend(["--regions", str(regions_path)])
    if checker_extra_args:
        cmd.extend(checker_extra_args)
    proc = subprocess.run(cmd, capture_output=True, text=True, encoding="utf-8", errors="replace", check=False)
    if proc.returncode != 0:
        raise RuntimeError(f"screenshot_metrics.py failed ({proc.returncode}): {proc.stderr.strip()}")
    rows = json.loads(proc.stdout)
    if not rows:
        raise RuntimeError("screenshot_metrics.py returned no rows")
    row = rows[0]
    if metric_name not in row or row[metric_name] is None:
        raise ValueError(f"metric {metric_name!r} is missing or null in Tool 3 output (keys: {sorted(row.keys())})")
    return float(row[metric_name]), row


def is_artifact_removed(trial_value, baseline_value, *, target_value=None, drop_fraction=0.5):
    if target_value is not None:
        return trial_value <= target_value
    if baseline_value <= 0:
        return False
    return trial_value <= baseline_value * (1.0 - drop_fraction)


def bisect_candidates(
    items,
    evaluate_subset,
    *,
    baseline_value,
    target_value=None,
    drop_fraction=0.5,
    max_trials=40,
    max_subset_size=None,
):
    candidates = list(items)
    history = []
    trials = 0
    if not candidates:
        return [], history, False
    if (target_value is not None and baseline_value <= target_value) or (
        target_value is None and baseline_value <= 0
    ):
        return [], history, True
    if max_trials <= 0:
        return [], history, False
    if max_subset_size is not None and max_subset_size < 1:
        raise ValueError("max_subset_size must be >= 1")

    seen_subsets = {}

    def subset_key(subset):
        return frozenset(x["id"] for x in subset)

    def run_subset(subset, label):
        nonlocal trials
        key = subset_key(subset)
        if key in seen_subsets:
            return seen_subsets[key], None
        trials += 1
        outcome = evaluate_subset(subset, trials, label)
        value = outcome.get("metric")
        removed = (
            value is not None
            and math.isfinite(value)
            and is_artifact_removed(value, baseline_value, target_value=target_value, drop_fraction=drop_fraction)
        )
        seen_subsets[key] = removed
        record = {
            "trial": trials,
            "label": label,
            "skipped_count": len(subset),
            "metric": value,
            "removed": removed,
            "seconds": outcome.get("seconds"),
            "stop": outcome.get("stop"),
            "sample_ids": [x["id"] for x in subset[:4]],
        }
        history.append(record)
        return removed, record

    if len(candidates) == 1:
        removed, _ = run_subset(candidates, "single")
        return (candidates if removed else []), history, True

    granularity = 2
    completed = True
    ever_removed = False
    last_confirmed_key = None

    while len(candidates) > 1:
        n = len(candidates)
        min_gran = 2
        if max_subset_size is not None and n > max_subset_size:
            min_gran = max(2, math.ceil(n / max_subset_size))
        granularity = min(n, max(granularity, min_gran))

        chunks = []
        base_size = n // granularity
        rem = n % granularity
        start = 0
        for idx in range(granularity):
            size = base_size + (1 if idx < rem else 0)
            chunks.append(candidates[start:start + size])
            start += size

        narrowed = False
        for idx, chunk in enumerate(chunks):
            key = subset_key(chunk)
            if key not in seen_subsets and trials >= max_trials:
                completed = False
                break
            removed, _ = run_subset(chunk, f"g{granularity}-c{idx + 1}")
            if removed:
                candidates = chunk
                granularity = 2
                narrowed = True
                ever_removed = True
                last_confirmed_key = key
                break
        if not completed:
            break
        if narrowed:
            continue

        if granularity > 2:
            for idx, chunk in enumerate(chunks):
                chunk_ids = {x["id"] for x in chunk}
                comp = [x for x in candidates if x["id"] not in chunk_ids]
                if not comp or (max_subset_size is not None and len(comp) > max_subset_size):
                    continue
                comp_key = subset_key(comp)
                if comp_key not in seen_subsets and trials >= max_trials:
                    completed = False
                    break
                removed, _ = run_subset(comp, f"g{granularity}-drop{idx + 1}")
                if removed:
                    candidates = comp
                    granularity = max(2, granularity - 1)
                    narrowed = True
                    ever_removed = True
                    last_confirmed_key = comp_key
                    break
        if not completed:
            break
        if narrowed:
            continue

        if granularity < n:
            granularity = min(n, granularity * 2)
        else:
            if not ever_removed:
                full_key = subset_key(candidates)
                if max_subset_size is None or n <= max_subset_size:
                    if full_key not in seen_subsets:
                        if trials < max_trials:
                            removed, _ = run_subset(candidates, "full")
                            if removed:
                                ever_removed = True
                                last_confirmed_key = full_key
                        else:
                            completed = False
                    elif seen_subsets[full_key]:
                        ever_removed = True
                        last_confirmed_key = full_key
                if not ever_removed:
                    candidates = []
            break

    if not ever_removed:
        candidates = []
    elif completed and len(candidates) == 1 and subset_key(candidates) != last_confirmed_key:
        if trials < max_trials:
            removed, _ = run_subset(candidates, "confirm-single")
            if not removed:
                candidates = []
        else:
            completed = False
    return candidates, history, completed


def format_report(mode, metric_name, baseline_value, baseline_seconds, culprits, history, completed):
    lines = [
        f"### Bad-Draw Finder ({mode} mode, metric=`{metric_name}`)",
        f"- Baseline `{metric_name}`: `{baseline_value}` ({baseline_seconds} s)",
        f"- Trials run: `{len(history)}` (search completed: `{completed}`)",
    ]
    if culprits:
        lines.append("- Suspects found:")
        for item in culprits:
            if "stage" in item:
                lines.append(
                    f"  - shader `{item['id']}` (stage=`{item['stage']}`, bytes=`{item.get('bytes')}`, hash=`{item.get('hash')}`, ordinal=`{item.get('ordinal')}`)"
                )
            else:
                lines.append(f"  - `{item['id']}` (kind=`{item.get('kind')}`)")
    else:
        lines.append("- Suspects found: none (artifact did not drop under threshold in tested subsets)")
    lines.append("")
    lines.append("| Trial | Step | Skipped | Metric | Removed | Seconds | Stop | Sample IDs |")
    lines.append("|---:|---|---:|---:|---|---:|---|---|")
    for h in history:
        mval = "-" if h["metric"] is None else str(round(h["metric"], 3))
        lines.append(
            f"| {h['trial']} | {h['label']} | {h['skipped_count']} | {mval} | "
            f"{'yes' if h['removed'] else 'no'} | {h['seconds']} | {h['stop']} | {', '.join(h['sample_ids'])} |"
        )
    return "\n".join(lines)


def build_parser():
    parser = argparse.ArgumentParser(description="Replay a saved AGC menu capture and bisect shaders/calls using Tool 3 numeric metrics.")
    parser.add_argument("--capture", required=True, help="Path to saved AGC frame capture directory")
    parser.add_argument("--replay-exe", required=True, help="Path to agc_frame_replay executable")
    parser.add_argument("--filter-exe", help="Path to agc_frame_capture_filter executable (required for call/both modes)")
    parser.add_argument("--libs-dir", help="Path to directory containing libSceAgcDriver.prx / DLLs for replay")
    parser.add_argument("--cache-dir", help="Shader cache directory for replay")
    parser.add_argument("--ref", help="Known-good reference image passed to Tool 3 (defaults to capture reference-<frame>.bmp if present)")
    parser.add_argument("--regions", help="Local JSON regions file passed to Tool 3")
    parser.add_argument("--checker-tool", help="Path to tools/screenshot_metrics.py")
    parser.add_argument("--metric", default="dark_excess_vs_ref", help="Numeric Tool 3 metric to bisect on (e.g. dark_excess_vs_ref, bg_mae, colored_line_pixels)")
    parser.add_argument("--drop-fraction", type=float, default=0.5, help="Fraction by which metric must drop to count artifact as removed (default 0.5)")
    parser.add_argument("--target-value", type=float, help="Absolute metric ceiling at or below which artifact counts as removed")
    parser.add_argument("--mode", choices=("shader", "call", "both"), default="shader")
    parser.add_argument("--shader-list", help="Optional text file of hex shader addresses to bisect instead of scanning all capture shaders")
    parser.add_argument("--in-window-only", action="store_true", help="Restrict discovered shaders to those registered inside the capture window")
    parser.add_argument("--stage", action="append", default=[], help="Filter discovered shaders by stage name or type id (e.g. VS, PS, CS)")
    parser.add_argument("--max-skip-shaders", type=int, default=MAX_SKIP_SHADERS, help="Maximum shaders skipped per trial to match APS5_SKIP_SHADER_FILE cap (default 256)")
    parser.add_argument("--call-kind", default="submit", help="Comma-separated capture call kinds to bisect in call mode, or 'all' (default submit)")
    parser.add_argument("--frame-index", type=int, default=0, help="Replay frame index to score (default 0 -> replay-0.bmp)")
    parser.add_argument("--replay-arg", action="append", default=[], help="Extra argument forwarded to agc_frame_replay")
    parser.add_argument("--env", action="append", default=[], help="Extra KEY=VALUE for replay environment")
    parser.add_argument("--limit-mib", type=int, default=17500, help="Private memory guard in MiB (default 17500)")
    parser.add_argument("--trial-timeout", type=int, default=180, help="Per-trial replay timeout in seconds (default 180)")
    parser.add_argument("--max-trials", type=int, default=30, help="Maximum bisection replay trials (default 30)")
    parser.add_argument("--work-dir", help="Working directory for temporary trial files (default temp dir)")
    parser.add_argument("--keep-trials", action="store_true", help="Keep temporary trial directories after completion")
    parser.add_argument("--lock-file", help="Path to build/replay lock info file")
    parser.add_argument("--lock-wait-minutes", type=float, default=30.0, help="Minutes to wait for Global\\AnyPS5AgentBuild mutex (default 30)")
    parser.add_argument("--no-lock", action="store_true", help="Do not acquire Global\\AnyPS5AgentBuild mutex")
    parser.add_argument("--json-out", help="Optional path to write full JSON bisection report")
    return parser


def main(argv=None):
    parser = build_parser()
    args = parser.parse_args(argv)
    try:
        if not 0.0 < args.drop_fraction <= 1.0:
            raise ValueError("--drop-fraction must be in (0, 1]")
        if args.max_trials < 0:
            raise ValueError("--max-trials must be >= 0")
        if args.max_skip_shaders < 1:
            raise ValueError("--max-skip-shaders must be >= 1")
        if args.limit_mib < 1024:
            raise ValueError("--limit-mib must be >= 1024")
        if args.trial_timeout < 1:
            raise ValueError("--trial-timeout must be >= 1")
        if args.frame_index < 0:
            raise ValueError("--frame-index must be >= 0")
        extra_env = parse_kv_list(args.env)
    except ValueError as error:
        print(f"error: {error}", file=sys.stderr)
        return 2

    capture_dir = Path(args.capture)
    if not capture_dir.is_dir():
        print(f"error: capture directory does not exist: {capture_dir}", file=sys.stderr)
        return 2
    if args.mode in ("call", "both") and not args.filter_exe:
        print("error: --filter-exe is required for call or both mode", file=sys.stderr)
        return 2

    ref_path = args.ref
    if not ref_path:
        candidate_ref = capture_dir / f"reference-{args.frame_index}.bmp"
        if candidate_ref.is_file():
            ref_path = str(candidate_ref)

    temp_root = Path(args.work_dir) if args.work_dir else Path(tempfile.mkdtemp(prefix="aps5-baddraw-"))
    temp_root.mkdir(parents=True, exist_ok=True)
    created_temp = args.work_dir is None
    call_kinds = [k.strip() for k in args.call_kind.split(",") if k.strip()]

    try:
        with replay_lock(args.lock_file, f"bad_draw_finder ({args.mode})", wait_minutes=args.lock_wait_minutes, enabled=not args.no_lock):
            base_dir = temp_root / "baseline"
            base_run = run_replay_trial(
                replay_exe=args.replay_exe,
                capture_dir=capture_dir,
                frames_dir=base_dir / "frames",
                libs_dir=args.libs_dir,
                cache_dir=args.cache_dir,
                extra_env=extra_env,
                replay_args=args.replay_arg,
                skip_shader_file=None,
                limit_mib=args.limit_mib,
                timeout_s=args.trial_timeout,
                frame_index=args.frame_index,
            )
            if base_run["frame_path"] is None:
                detail = f"; err: {base_run['err_tail']}" if base_run.get("err_tail") else ""
                print(
                    f"error: baseline replay produced no replay-{args.frame_index}.bmp (stop={base_run['stop']}, exit={base_run['exit_code']}, {base_run['seconds']} s{detail})",
                    file=sys.stderr,
                )
                return 1
            if not ref_path and base_run.get("ref_frame_path") is not None:
                preserved_ref = temp_root / f"baseline-reference-{args.frame_index}.bmp"
                shutil.copy2(base_run["ref_frame_path"], preserved_ref)
                ref_path = str(preserved_ref)
            base_val, base_row = score_frame_with_tool3(
                args.checker_tool,
                base_run["frame_path"],
                ref_path,
                args.regions,
                args.metric,
            )
            print(f"[baseline] {args.metric}={base_val} ({base_run['seconds']} s, peak={base_run['peak_mib']} MiB)", flush=True)
            if not args.keep_trials:
                shutil.rmtree(base_dir, ignore_errors=True)

            all_reports = []
            modes_to_run = ["shader", "call"] if args.mode == "both" else [args.mode]
            for active_mode in modes_to_run:
                if active_mode == "shader":
                    if args.shader_list:
                        items = load_shader_list_file(args.shader_list)
                    else:
                        items = discover_shaders(
                            args.replay_exe,
                            capture_dir,
                            args.libs_dir,
                            in_window_only=args.in_window_only,
                            stages=args.stage,
                        )
                    print(f"[bisect:shader] {len(items)} candidate shaders (max_skip={args.max_skip_shaders})", flush=True)

                    def eval_shaders(subset, trial_num, label):
                        tdir = temp_root / f"shader-t{trial_num}-{label}"
                        tdir.mkdir(parents=True, exist_ok=True)
                        skip_file = tdir / "skip.txt"
                        skip_file.write_text("\n".join(s["hex"] for s in subset) + "\n", encoding="ascii")
                        try:
                            res = run_replay_trial(
                                replay_exe=args.replay_exe,
                                capture_dir=capture_dir,
                                frames_dir=tdir / "frames",
                                libs_dir=args.libs_dir,
                                cache_dir=args.cache_dir,
                                extra_env=extra_env,
                                replay_args=args.replay_arg,
                                skip_shader_file=skip_file,
                                limit_mib=args.limit_mib,
                                timeout_s=args.trial_timeout,
                                frame_index=args.frame_index,
                            )
                            metric_val = None
                            if res["frame_path"] is not None:
                                metric_val, _ = score_frame_with_tool3(
                                    args.checker_tool,
                                    res["frame_path"],
                                    ref_path,
                                    args.regions,
                                    args.metric,
                                )
                            print(
                                f"[trial {trial_num}] {label} skip={len(subset)} {args.metric}={metric_val} ({res['seconds']} s, {res['stop']})",
                                flush=True,
                            )
                            return {"metric": metric_val, "seconds": res["seconds"], "stop": res["stop"]}
                        finally:
                            if not args.keep_trials:
                                shutil.rmtree(tdir, ignore_errors=True)

                    culprits, history, completed = bisect_candidates(
                        items,
                        eval_shaders,
                        baseline_value=base_val,
                        target_value=args.target_value,
                        drop_fraction=args.drop_fraction,
                        max_trials=args.max_trials,
                        max_subset_size=args.max_skip_shaders,
                    )
                else:
                    items = discover_calls(args.filter_exe, capture_dir, args.libs_dir, call_kinds=call_kinds)
                    print(f"[bisect:call] {len(items)} candidate calls (kinds={','.join(call_kinds)})", flush=True)

                    def eval_calls(subset, trial_num, label):
                        tdir = temp_root / f"call-t{trial_num}-{label}"
                        tdir.mkdir(parents=True, exist_ok=True)
                        filt_cap = tdir / "capture"
                        try:
                            materialize_filtered_capture(
                                args.filter_exe,
                                capture_dir,
                                [c["index"] for c in subset],
                                filt_cap,
                                args.libs_dir,
                            )
                            res = run_replay_trial(
                                replay_exe=args.replay_exe,
                                capture_dir=filt_cap,
                                frames_dir=tdir / "frames",
                                libs_dir=args.libs_dir,
                                cache_dir=args.cache_dir,
                                extra_env=extra_env,
                                replay_args=args.replay_arg,
                                skip_shader_file=None,
                                limit_mib=args.limit_mib,
                                timeout_s=args.trial_timeout,
                                frame_index=args.frame_index,
                            )
                            metric_val = None
                            if res["frame_path"] is not None:
                                metric_val, _ = score_frame_with_tool3(
                                    args.checker_tool,
                                    res["frame_path"],
                                    ref_path,
                                    args.regions,
                                    args.metric,
                                )
                            print(
                                f"[trial {trial_num}] {label} drop_calls={len(subset)} {args.metric}={metric_val} ({res['seconds']} s, {res['stop']})",
                                flush=True,
                            )
                            return {"metric": metric_val, "seconds": res["seconds"], "stop": res["stop"]}
                        finally:
                            if not args.keep_trials:
                                shutil.rmtree(tdir, ignore_errors=True)

                    culprits, history, completed = bisect_candidates(
                        items,
                        eval_calls,
                        baseline_value=base_val,
                        target_value=args.target_value,
                        drop_fraction=args.drop_fraction,
                        max_trials=args.max_trials,
                    )

                report_text = format_report(active_mode, args.metric, base_val, base_run["seconds"], culprits, history, completed)
                print("\n" + report_text)
                all_reports.append(
                    {
                        "mode": active_mode,
                        "metric": args.metric,
                        "baseline": {"value": base_val, "seconds": base_run["seconds"], "metrics": base_row},
                        "culprits": culprits,
                        "history": history,
                        "completed": completed,
                    }
                )

            if args.json_out:
                Path(args.json_out).write_text(json.dumps(all_reports, indent=2, ensure_ascii=True) + "\n", encoding="utf-8")
            return 0
    except (OSError, ValueError, RuntimeError) as error:
        print(f"error: {error}", file=sys.stderr)
        return 1
    finally:
        if created_temp and not args.keep_trials:
            shutil.rmtree(temp_root, ignore_errors=True)


if __name__ == "__main__":
    raise SystemExit(main())
