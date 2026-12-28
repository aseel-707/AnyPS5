import argparse
import contextlib
import csv
import datetime
import hashlib
import json
import math
import os
import re
import shutil
import statistics
import subprocess
import sys
import time
from pathlib import Path


SHADER_CACHE_TOTALS_RE = re.compile(r"\(totals:\s*(\d+)\s+hits,\s*(\d+)\s+misses")
MUTEX_NAME = r"Global\AnyPS5AgentBuild"
DEFAULT_SHOT_FLIPS = (190, 210, 230, 260, 290)
DEFAULT_IMPORT_LIMITS_GB = (5, 6, 8)
MIN_COMMIT_HEAD_MIB = 1024
IMAGE_SUFFIXES = (".png", ".bmp", ".jpg", ".jpeg")
DEFAULT_ENV = {
    "APS5_OUTPUT_RESOLUTION": "1920x1080",
    "ANYPS5_PRESENT_MODE": "mailbox",
    "ANYPS5_PERFORMANCE_MODE": "performance",
    "APS5_BINDLESS_BUDGET_MIB": "512",
    "APS5_STAGING_POOL_MIB": "128",
    "APS5_UNIT_SHADOW_MIB": "128",
    "APS5_HOST_IMPORT_MIB": "8192",
    "APS5_HOST_IMPORT_WINDOW_MIB": "64",
    "APS5_DEVICE_LOCAL_BUDGET_MIB": "4608",
    "APS5_DISPATCH_CACHE_BYTES": "268435456",
    "APS5_SHADER_CACHE_NO_PRUNE": "1",
    "APS5_VIDEOOUT_FLIP_TIMING": "1:2000",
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
    USER32 = ctypes.WinDLL("user32", use_last_error=True)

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
    USER32.IsIconic.argtypes = [wintypes.HWND]
    USER32.IsIconic.restype = wintypes.BOOL
    USER32.ShowWindow.argtypes = [wintypes.HWND, ctypes.c_int]
    USER32.ShowWindow.restype = wintypes.BOOL
    USER32.GetWindowThreadProcessId.argtypes = [wintypes.HWND, ctypes.POINTER(wintypes.DWORD)]
    USER32.GetWindowThreadProcessId.restype = wintypes.DWORD
    USER32.IsWindowVisible.argtypes = [wintypes.HWND]
    USER32.IsWindowVisible.restype = wintypes.BOOL
    ENUM_WINDOWS_PROC = ctypes.WINFUNCTYPE(wintypes.BOOL, wintypes.HWND, wintypes.LPARAM)
    USER32.EnumWindows.argtypes = [ENUM_WINDOWS_PROC, wintypes.LPARAM]
    USER32.EnumWindows.restype = wintypes.BOOL


def get_free_commit_mib():
    if os.name != "nt":
        return 0
    status = MemoryStatusEx()
    status.dwLength = ctypes.sizeof(MemoryStatusEx)
    if not KERNEL32.GlobalMemoryStatusEx(ctypes.byref(status)):
        raise OSError(ctypes.get_last_error(), "GlobalMemoryStatusEx failed")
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


def restore_minimized_window(pid):
    if os.name != "nt":
        return False
    restored = [False]

    def callback(hwnd, _lparam):
        owner = wintypes.DWORD()
        USER32.GetWindowThreadProcessId(hwnd, ctypes.byref(owner))
        if owner.value == pid and USER32.IsWindowVisible(hwnd) and USER32.IsIconic(hwnd):
            USER32.ShowWindow(hwnd, 4)
            restored[0] = True
            return False
        return True

    USER32.EnumWindows(ENUM_WINDOWS_PROC(callback), 0)
    return restored[0]


def check_busy_processes():
    if os.name != "nt":
        return []
    result = subprocess.run(
        ["tasklist", "/FO", "CSV", "/NH"],
        capture_output=True,
        text=True,
        encoding="utf-8",
        errors="replace",
        check=False,
    )
    if result.returncode != 0:
        return []
    watched = {"game.exe", "agc_frame_replay.exe", "ninja.exe", "cc1plus.exe", "ctest.exe"}
    busy = []
    for row in csv.reader(result.stdout.splitlines()):
        if row and row[0].strip().lower() in watched:
            busy.append(row[0].strip())
    return sorted(set(busy))


@contextlib.contextmanager
def build_lock(lock_file, description, wait_minutes=5):
    if os.name != "nt":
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


def sha256_file(path):
    digest = hashlib.sha256()
    with Path(path).open("rb") as handle:
        for chunk in iter(lambda: handle.read(1024 * 1024), b""):
            digest.update(chunk)
    return digest.hexdigest()


def verify_libs(libs_dir, backup_dir):
    libs = Path(libs_dir)
    backup = Path(backup_dir)
    differing = []
    for src in sorted(backup.rglob("*")):
        if not src.is_file():
            continue
        rel = src.relative_to(backup)
        dst = libs / rel
        if not dst.is_file() or sha256_file(dst) != sha256_file(src):
            differing.append(str(rel))
    extra = []
    if libs.is_dir():
        for dst in sorted(libs.rglob("*")):
            if not dst.is_file():
                continue
            rel = dst.relative_to(libs)
            if not (backup / rel).is_file():
                extra.append(str(rel))
    return differing, extra


def restore_libs(libs_dir, backup_dir):
    libs = Path(libs_dir)
    backup = Path(backup_dir)
    libs.mkdir(parents=True, exist_ok=True)
    for src in backup.rglob("*"):
        if not src.is_file():
            continue
        rel = src.relative_to(backup)
        dst = libs / rel
        dst.parent.mkdir(parents=True, exist_ok=True)
        shutil.copy2(src, dst)
    _, extra = verify_libs(libs, backup)
    for rel in extra:
        (libs / rel).unlink(missing_ok=True)
    return verify_libs(libs, backup)


def stage_libs(libs_dir, base_libs_dir, driver_path, runtime_dir=None):
    libs = Path(libs_dir)
    base = Path(base_libs_dir)
    driver = Path(driver_path)
    for pattern in ("*.prx", "*.dll"):
        for item in base.glob(pattern):
            if item.is_file():
                shutil.copy2(item, libs / item.name)
    dst_driver = libs / "libSceAgcDriver.prx"
    shutil.copy2(driver, dst_driver)
    if runtime_dir:
        for item in Path(runtime_dir).glob("lib*.dll"):
            if item.is_file():
                shutil.copy2(item, libs / item.name)
    if sha256_file(driver) != sha256_file(dst_driver):
        raise RuntimeError("driver SHA-256 mismatch after staging")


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


def parse_int_csv(raw, name, minimum=1):
    values = []
    for part in str(raw).split(","):
        token = part.strip()
        if not token:
            continue
        num = int(token)
        if num < minimum:
            raise ValueError(f"{name} values must be >= {minimum}, got {num}")
        values.append(num)
    if not values:
        raise ValueError(f"{name} must contain at least one integer")
    return values


def detect_git_commit(repo_path):
    if not repo_path:
        return "unknown"
    result = subprocess.run(
        ["git", "-C", str(repo_path), "rev-parse", "--short=11", "HEAD"],
        capture_output=True,
        text=True,
        encoding="utf-8",
        errors="replace",
        check=False,
    )
    if result.returncode != 0:
        return "unknown"
    return result.stdout.strip() or "unknown"


def build_via_agent_build(agent_build_script, src, build_dir, agent, tests, jobs, base="origin/main"):
    cmd = [
        "powershell",
        "-NoProfile",
        "-ExecutionPolicy",
        "Bypass",
        "-File",
        str(agent_build_script),
        "-Src",
        str(src),
        "-Build",
        str(build_dir),
        "-Agent",
        str(agent),
        "-Base",
        str(base),
        "-Jobs",
        str(jobs),
    ]
    if tests:
        cmd.extend(["-Tests", str(tests)])
    print(f"[build] Running agent_build.ps1 for {src} -> {build_dir}", flush=True)
    result = subprocess.run(cmd, check=False)
    if result.returncode != 0:
        raise RuntimeError(f"agent_build.ps1 failed with exit code {result.returncode}")


def parse_videoout_flips(videoout_path):
    flips = {}
    if not Path(videoout_path).is_file():
        return flips
    with Path(videoout_path).open("r", encoding="utf-8", errors="replace") as handle:
        for raw in handle:
            stripped = raw.strip()
            if not stripped:
                continue
            try:
                event = json.loads(stripped)
            except json.JSONDecodeError:
                continue
            if event.get("ev") == "flip_complete":
                n = event.get("n")
                process_us = event.get("process_us")
                if type(n) is int and type(process_us) is int:
                    flips[n] = process_us
    return flips


def span_ms_per_flip(flips, start_flip, end_flip):
    if start_flip in flips and end_flip in flips and end_flip > start_flip:
        delta_us = flips[end_flip] - flips[start_flip]
        if delta_us >= 0:
            return round(delta_us / 1000.0 / (end_flip - start_flip), 1)
    return None


def parse_shader_cache_totals(err_log_path):
    hits = None
    misses = None
    if not Path(err_log_path).is_file():
        return hits, misses
    with Path(err_log_path).open("r", encoding="utf-8", errors="replace") as handle:
        for line in handle:
            match = SHADER_CACHE_TOTALS_RE.search(line)
            if match:
                hits = int(match.group(1))
                misses = int(match.group(2))
    return hits, misses


def peak_up_to_flip(mem_rows, target_flip):
    if not mem_rows or not any(row["flip"] >= target_flip for row in mem_rows):
        return None
    sub = [row["private_mib"] for row in mem_rows if row["flip"] <= target_flip]
    if not sub:
        sub = [row["private_mib"] for row in mem_rows if row["flip"] >= target_flip][:1]
    return max(sub) if sub else None


def evaluate_stop_condition(private_mib, commit_head_mib, flip, elapsed_s, *, guard_mib, soft_limit_mib, target_flip, pending_shots, max_seconds):
    if private_mib > guard_mib:
        return f"PM guard ({guard_mib} MiB)"
    if soft_limit_mib is not None and private_mib >= soft_limit_mib and soft_limit_mib < guard_mib:
        headroom = guard_mib - private_mib
        return f"pre-guard stop ({private_mib} MiB, headroom {headroom} MiB to {guard_mib} MiB guard)"
    if commit_head_mib < MIN_COMMIT_HEAD_MIB:
        return f"COMMIT_HEAD guard ({MIN_COMMIT_HEAD_MIB} MiB)"
    if target_flip > 0 and flip >= target_flip and not pending_shots:
        return f"target flip {target_flip}"
    if elapsed_s > max_seconds:
        return f"timeout {max_seconds} s"
    return None


def build_schedule(mode, repeats, only_a=False, import_limits_gb=DEFAULT_IMPORT_LIMITS_GB):
    if mode == "import-sweep":
        return [{"arm": f"import-{gb}gb", "variant": "A", "import_mib": gb * 1024, "index": idx}
                for idx, gb in enumerate(import_limits_gb, 1)]
    schedule = []
    for pair in range(1, repeats + 1):
        schedule.append({"arm": "A", "variant": "A", "import_mib": None, "index": pair})
        if not only_a:
            schedule.append({"arm": "B", "variant": "B", "import_mib": None, "index": pair})
    return schedule


def infer_cache_state(hits, misses, is_warmup=False):
    if is_warmup:
        return "cold" if (hits is None or hits == 0 or (misses is not None and misses > hits)) else "warm"
    if hits is not None and misses is not None:
        if hits == 0 and misses > 0:
            return "cold"
        if hits > 0 and hits >= misses:
            return "warm"
        return "cold"
    return "unknown"


def log_run_via_tool1(log_tool_path, log_path, result):
    if not log_path:
        return
    tool = Path(log_tool_path) if log_tool_path else Path(__file__).resolve().with_name("experiment_log.py")
    if tool.is_file():
        cache_arg = result["cache_state"] if result.get("cache_state") in ("cold", "warm") else "auto"
        cmd = [
            sys.executable,
            str(tool),
            "append",
            f"--log={log_path}",
            f"--run={result['run']}",
            f"--commit={result['commit']}",
            f"--prs={','.join(result.get('prs') or []) or 'none'}",
            f"--cache-state={cache_arg}",
        ]
        optional_flags = [
            ("--arm", result.get("arm")),
            ("--cache-hits", result.get("cache_hits")),
            ("--cache-misses", result.get("cache_misses")),
            ("--cap-mib", result.get("cap_mib")),
            ("--import-limit-mib", result.get("import_limit_mib")),
            ("--vram-budget-mib", result.get("vram_budget_mib")),
            ("--ms-180-200", result["ms_per_flip"].get("180_200")),
            ("--ms-200-240", result["ms_per_flip"].get("200_240")),
            ("--ms-240-300", result["ms_per_flip"].get("240_300")),
            ("--peak-100", result["peak_mib"].get("100")),
            ("--peak-150", result["peak_mib"].get("150")),
            ("--peak-200", result["peak_mib"].get("200")),
            ("--peak-300", result["peak_mib"].get("300")),
            ("--peak-menu", result["peak_mib"].get("menu")),
            ("--peak-overall", result["peak_mib"].get("overall")),
            ("--min-commit-head-mib", result.get("min_commit_head_mib")),
            ("--last-flip", result.get("last_flip")),
            ("--seconds", result.get("seconds")),
            ("--shots", result.get("shots")),
            ("--stop", result.get("stop")),
            ("--note", result.get("note")),
        ]
        for flag, value in optional_flags:
            if value is not None:
                cmd.append(f"{flag}={value}")
        proc = subprocess.run(cmd, capture_output=True, text=True, encoding="utf-8", errors="replace", check=False)
        if proc.returncode != 0:
            raise RuntimeError(f"experiment_log.py failed ({proc.returncode}): {proc.stderr.strip()}")
        return
    record = dict(result)
    record.setdefault("ts", datetime.datetime.now(datetime.timezone.utc).strftime("%Y-%m-%dT%H:%M:%SZ"))
    target = Path(log_path)
    target.parent.mkdir(parents=True, exist_ok=True)
    with target.open("a", encoding="utf-8", newline="\n") as handle:
        handle.write(json.dumps(record, separators=(",", ":"), ensure_ascii=True) + "\n")
        handle.flush()


def mean_and_spread(values):
    clean = [float(v) for v in values if v is not None and math.isfinite(float(v))]
    if not clean:
        return "-"
    avg = statistics.mean(clean)
    if len(clean) == 1:
        return f"{avg:.1f} (spread 0.0)"
    spread = max(clean) - min(clean)
    return f"{avg:.1f} (spread {spread:.1f}, {min(clean):.1f}..{max(clean):.1f})"


def fmt_int(value):
    return "-" if value is None else str(int(value))


def md_cell(value):
    return str(value).replace("\r\n", " ").replace("\r", " ").replace("\n", " ").replace("|", "/")


def is_image_complete(path):
    try:
        size = path.stat().st_size
    except OSError:
        return False
    if size == 0:
        return False
    suffix = path.suffix.lower()
    if suffix == ".png":
        if size < 24:
            return False
        try:
            with path.open("rb") as handle:
                handle.seek(-12, os.SEEK_END)
                tail = handle.read(12)
            return tail[4:8] == b"IEND"
        except OSError:
            return False
    if suffix == ".bmp":
        return size >= 54
    return True


def format_fixed_table(results, mode):
    lines = []
    if mode == "import-sweep":
        lines.append("### Import-Limit Sweep (headroom to guard)")
        lines.append("| Run | Import MiB | Guard MiB | Peak MiB (100/150/200/300/menu) | Peak Overall | Headroom | Min CommitHead | Cache (H/M) | 180-200 | 200-240 | 240-300 | Shots | Stop |")
        lines.append("|---|---:|---:|---|---:|---:|---:|---|---:|---:|---:|---:|---|")
        for r in results:
            ms = r["ms_per_flip"]
            pk = r["peak_mib"]
            pk_str = "/".join(fmt_int(pk.get(k)) for k in ("100", "150", "200", "300", "menu"))
            cache_str = f"{r['cache_state']} ({fmt_int(r['cache_hits'])}/{fmt_int(r['cache_misses'])})"
            lines.append(
                f"| {md_cell(r['run'])} | {fmt_int(r['import_limit_mib'])} | {fmt_int(r['cap_mib'])} | {pk_str} | "
                f"{fmt_int(pk.get('overall'))} | {fmt_int(r.get('headroom_mib'))} MiB | {fmt_int(r.get('min_commit_head_mib'))} MiB | "
                f"{md_cell(cache_str)} | {ms.get('180_200') if ms.get('180_200') is not None else '-'} | "
                f"{ms.get('200_240') if ms.get('200_240') is not None else '-'} | "
                f"{ms.get('240_300') if ms.get('240_300') is not None else '-'} | "
                f"{fmt_int(r.get('shots'))} | {md_cell(r.get('stop') or '-')} |"
            )
        return "\n".join(lines)

    lines.append("### Fixed Experiment Table (mean and spread)")
    lines.append("| Arm | Runs | 180-200 ms/f | 200-240 ms/f | 240-300 ms/f | Peak MiB max (100/150/200/300/menu) | Cache hits/misses | Shots (flips) |")
    lines.append("|---|---:|---|---|---|---|---|---|")
    by_arm = {}
    for r in results:
        arm = r.get("arm") or "A"
        if arm == "warmup":
            continue
        by_arm.setdefault(arm, []).append(r)
    for arm, items in by_arm.items():
        peak_max = []
        for k in ("100", "150", "200", "300", "menu"):
            vals = [x["peak_mib"].get(k) for x in items if x["peak_mib"].get(k) is not None]
            peak_max.append(str(max(vals)) if vals else "-")
        cache_runs = ", ".join(
            f"{fmt_int(x.get('cache_hits'))}/{fmt_int(x.get('cache_misses'))} ({x.get('cache_state')})"
            for x in items
        )
        last = items[-1]
        shot_flips = ",".join(str(f) for f in sorted(last.get("shot_flips_captured") or [])) or "-"
        lines.append(
            f"| {md_cell(arm)} | {len(items)} | "
            f"{mean_and_spread([x['ms_per_flip'].get('180_200') for x in items])} | "
            f"{mean_and_spread([x['ms_per_flip'].get('200_240') for x in items])} | "
            f"{mean_and_spread([x['ms_per_flip'].get('240_300') for x in items])} | "
            f"{'/'.join(peak_max)} | {md_cell(cache_runs)} | {fmt_int(last.get('shots'))} ({shot_flips}) |"
        )
    lines.append("")
    lines.append("### Per-Run Breakdown")
    lines.append("| Run | Arm | Cache | 180-200 | 200-240 | 240-300 | Peak MiB (100/150/200/300/menu) | Headroom | Shots | Stop |")
    lines.append("|---|---|---|---:|---:|---:|---|---:|---:|---|")
    for r in results:
        ms = r["ms_per_flip"]
        pk = r["peak_mib"]
        pk_str = "/".join(fmt_int(pk.get(k)) for k in ("100", "150", "200", "300", "menu"))
        cache_str = f"{r['cache_state']} ({fmt_int(r['cache_hits'])}/{fmt_int(r['cache_misses'])})"
        lines.append(
            f"| {md_cell(r['run'])} | {md_cell(r.get('arm') or '-')} | {md_cell(cache_str)} | "
            f"{ms.get('180_200') if ms.get('180_200') is not None else '-'} | "
            f"{ms.get('200_240') if ms.get('200_240') is not None else '-'} | "
            f"{ms.get('240_300') if ms.get('240_300') is not None else '-'} | "
            f"{pk_str} | {fmt_int(r.get('headroom_mib'))} MiB | {fmt_int(r.get('shots'))} | {md_cell(r.get('stop') or '-')} |"
        )
    return "\n".join(lines)


def execute_single_run(
    *,
    run_name,
    arm,
    commit,
    prs,
    game_dir,
    libs_backup,
    base_libs,
    driver_path,
    runtime_dir,
    cache_dir,
    out_root,
    lock_file,
    guard_mib,
    soft_limit_mib,
    target_flip,
    max_seconds,
    shot_flips,
    extra_env,
    lock_wait_minutes=30.0,
    is_warmup=False,
    note=None,
):
    game = Path(game_dir)
    game_exe = game / "game.exe"
    libs_dir = game / "libs"
    if not game_exe.is_file():
        raise FileNotFoundError(f"game executable not found: {game_exe}")
    if not Path(driver_path).is_file():
        raise FileNotFoundError(f"driver not found: {driver_path}")
    if not Path(base_libs).is_dir():
        raise FileNotFoundError(f"base libs directory not found: {base_libs}")
    if not Path(libs_backup).is_dir():
        raise FileNotFoundError(f"libs backup directory not found: {libs_backup}")

    stamp = datetime.datetime.now().strftime("%m%d-%H%M%S")
    run_dir = Path(out_root) / f"{run_name}-{stamp}"
    shots_dir = run_dir / "shots"
    shots_dir.mkdir(parents=True, exist_ok=True)
    Path(cache_dir).mkdir(parents=True, exist_ok=True)

    settings = dict(DEFAULT_ENV)
    settings.update(extra_env or {})
    settings["ANYPS5_SHADER_CACHE_DIR"] = str(cache_dir)
    settings["APS5_VIDEOOUT_TELEMETRY_DIR"] = str(run_dir)
    settings["ANYPS5_SCREENSHOTS"] = str(shots_dir)
    trigger_path = run_dir / "shot.trigger"
    settings["APS5_SCREENSHOT_TRIGGER"] = str(trigger_path)

    driver_hash = sha256_file(driver_path)
    settings_lines = [f"{k}={v}" for k, v in settings.items()]
    settings_lines.append(f"limit_mib={guard_mib}")
    if soft_limit_mib is not None:
        settings_lines.append(f"soft_limit_mib={soft_limit_mib}")
    settings_lines.append(f"driver={driver_hash} {driver_path}")
    (run_dir / "settings.txt").write_text("\n".join(settings_lines) + "\n", encoding="utf-8")

    env = {k: v for k, v in os.environ.items() if not (k.startswith("APS5_") or k.startswith("ANYPS5_"))}
    env.update(settings)

    mem_rows = []
    captured_flips = {}
    pending_flips = sorted(int(f) for f in (shot_flips or ()))
    known_shots = set()
    active_shot_flip = None
    active_shot_deadline = 0.0
    iconic_restores = 0
    stop_reason = "exited"
    last_flip = 0
    exit_code = None
    elapsed_s = 0.0
    free_before = get_free_commit_mib()

    with build_lock(lock_file, f"experiment_runner ({run_name}, {arm})", wait_minutes=lock_wait_minutes):
        busy = check_busy_processes()
        if busy:
            raise RuntimeError(f"cannot start run while busy processes are active: {', '.join(busy)}")
        free_before = get_free_commit_mib()
        bad_pre, extra_pre = verify_libs(libs_dir, libs_backup)
        if bad_pre or extra_pre:
            raise RuntimeError(f"game libs differ from backup before run: {len(bad_pre)} differing, {len(extra_pre)} extra")
        proc = None
        videoout_file = None
        err_handle = None
        out_handle = None
        try:
            stage_libs(libs_dir, base_libs, driver_path, runtime_dir)
            err_handle = (run_dir / "err.log").open("w", encoding="utf-8")
            out_handle = (run_dir / "out.log").open("w", encoding="utf-8")
            start_t = time.monotonic()
            proc = subprocess.Popen(
                [str(game_exe)],
                cwd=str(game),
                env=env,
                stdout=out_handle,
                stderr=err_handle,
            )
            videoout_path = run_dir / "videoout.jsonl"
            remainder = ""
            while proc.poll() is None:
                if videoout_file is None and videoout_path.is_file():
                    videoout_file = videoout_path.open("r", encoding="utf-8", errors="replace")
                if videoout_file is not None:
                    chunk = videoout_file.read()
                    if chunk:
                        parts = (remainder + chunk).split("\n")
                        remainder = parts[-1]
                        for line in parts[:-1]:
                            if '"flip_complete"' in line:
                                try:
                                    ev = json.loads(line)
                                    n = ev.get("n")
                                    if type(n) is int and n > last_flip:
                                        last_flip = n
                                except json.JSONDecodeError:
                                    pass

                current_files = sorted(
                    item.name
                    for item in shots_dir.iterdir()
                    if item.is_file() and item.suffix.lower() in IMAGE_SUFFIXES
                )
                new_files = [name for name in current_files if name not in known_shots and is_image_complete(shots_dir / name)]
                if new_files:
                    for name in new_files:
                        known_shots.add(name)
                        if active_shot_flip is not None and str(active_shot_flip) not in captured_flips:
                            captured_flips[str(active_shot_flip)] = name
                            active_shot_flip = None

                if active_shot_flip is not None and time.monotonic() >= active_shot_deadline:
                    trigger_path.unlink(missing_ok=True)
                    active_shot_flip = None

                if active_shot_flip is None and pending_flips and last_flip >= pending_flips[0]:
                    target_shot_flip = pending_flips.pop(0)
                    if restore_minimized_window(proc.pid):
                        iconic_restores += 1
                        time.sleep(1.0)
                    trigger_path.write_text(f"flip={target_shot_flip}\n", encoding="utf-8")
                    active_shot_flip = target_shot_flip
                    active_shot_deadline = time.monotonic() + 8.0

                elapsed_s = time.monotonic() - start_t
                pm = get_process_private_mib(proc.pid)
                head = get_free_commit_mib()
                mem_rows.append(
                    {
                        "seconds": round(elapsed_s, 1),
                        "flip": last_flip,
                        "private_mib": pm,
                        "commit_head": head,
                    }
                )
                stop = evaluate_stop_condition(
                    pm,
                    head,
                    last_flip,
                    elapsed_s,
                    guard_mib=guard_mib,
                    soft_limit_mib=soft_limit_mib,
                    target_flip=target_flip,
                    pending_shots=pending_flips or ([active_shot_flip] if active_shot_flip is not None else []),
                    max_seconds=max_seconds,
                )
                if stop is not None:
                    stop_reason = stop
                    break
                time.sleep(0.5)
            elapsed_s = time.monotonic() - start_t
            if proc.poll() is None:
                proc.kill()
                proc.wait(timeout=15)
            exit_code = proc.returncode
        finally:
            if proc is not None and proc.poll() is None:
                proc.kill()
                proc.wait(timeout=15)
            if videoout_file is not None:
                videoout_file.close()
            if err_handle is not None:
                err_handle.close()
            if out_handle is not None:
                out_handle.close()
            time.sleep(1.0)
            bad_post, extra_post = restore_libs(libs_dir, libs_backup)
            if bad_post or extra_post:
                raise RuntimeError(f"failed to restore game libs: {len(bad_post)} differing, {len(extra_post)} extra")

    with (run_dir / "memory.csv").open("w", encoding="utf-8", newline="") as handle:
        writer = csv.writer(handle)
        writer.writerow(["Seconds", "Flip", "PrivateMiB", "CommitHead"])
        for row in mem_rows:
            writer.writerow([row["seconds"], row["flip"], row["private_mib"], row["commit_head"]])

    (run_dir / "shots.json").write_text(
        json.dumps(
            {
                "requested_flips": list(shot_flips or ()),
                "flips": captured_flips,
                "minimized_restores": iconic_restores,
            },
            indent=2,
            sort_keys=True,
        )
        + "\n",
        encoding="utf-8",
    )

    flips_map = parse_videoout_flips(run_dir / "videoout.jsonl")
    hits, misses = parse_shader_cache_totals(run_dir / "err.log")
    menu_vals = [row["private_mib"] for row in mem_rows if row["flip"] >= 180]
    overall_peak = max((row["private_mib"] for row in mem_rows), default=None)
    min_head = min((row["commit_head"] for row in mem_rows), default=None)
    shot_count = sum(
        1 for item in shots_dir.iterdir() if item.is_file() and item.suffix.lower() in IMAGE_SUFFIXES
    )
    import_mib = int(settings["APS5_HOST_IMPORT_MIB"]) if settings.get("APS5_HOST_IMPORT_MIB", "").isdigit() else None
    vram_mib = int(settings["APS5_DEVICE_LOCAL_BUDGET_MIB"]) if settings.get("APS5_DEVICE_LOCAL_BUDGET_MIB", "").isdigit() else None

    result = {
        "run": run_dir.name,
        "arm": arm,
        "commit": commit,
        "prs": list(prs or []),
        "cache_state": infer_cache_state(hits, misses, is_warmup=is_warmup),
        "cache_hits": hits,
        "cache_misses": misses,
        "cap_mib": guard_mib,
        "import_limit_mib": import_mib,
        "vram_budget_mib": vram_mib,
        "ms_per_flip": {
            "180_200": span_ms_per_flip(flips_map, 180, 200),
            "200_240": span_ms_per_flip(flips_map, 200, 240),
            "240_300": span_ms_per_flip(flips_map, 240, 300),
        },
        "peak_mib": {
            "100": peak_up_to_flip(mem_rows, 100),
            "150": peak_up_to_flip(mem_rows, 150),
            "200": peak_up_to_flip(mem_rows, 200),
            "300": peak_up_to_flip(mem_rows, 300),
            "menu": max(menu_vals) if menu_vals else None,
            "overall": overall_peak,
        },
        "headroom_mib": guard_mib - overall_peak if overall_peak is not None else None,
        "min_commit_head_mib": min_head,
        "last_flip": max(flips_map.keys()) if flips_map else last_flip,
        "seconds": round(elapsed_s, 1),
        "shots": shot_count,
        "shot_flips_captured": sorted(int(k) for k in captured_flips.keys()),
        "stop": stop_reason,
        "note": note,
    }

    summary_lines = [
        "restored: 0 differing, 0 extra",
        f"== {run_name}  arm={arm}  guard={guard_mib} MiB  import={import_mib} MiB  cache={result['cache_state']} ({hits}/{misses})",
        f"screenshots: {shot_count} (flips {result['shot_flips_captured']}, minimized {iconic_restores})",
        f"free commit before {free_before} MiB, peak private {overall_peak} MiB, headroom {result['headroom_mib']} MiB, lowest COMMIT_HEAD {min_head} MiB",
        f"last flip {result['last_flip']}, stopped by {stop_reason}, exit {exit_code}, {round(elapsed_s)} s",
        f"ms per flip: 180-200 {result['ms_per_flip']['180_200']}, 200-240 {result['ms_per_flip']['200_240']}, 240-300 {result['ms_per_flip']['240_300']}",
    ]
    (run_dir / "result.txt").write_text("\n".join(summary_lines) + "\n", encoding="utf-8")
    return result


def build_parser():
    parser = argparse.ArgumentParser(description="Build via agent_build.ps1, warm cache, and run fair alternating A/B or import-limit sweep experiments.")
    parser.add_argument("--mode", choices=("ab", "import-sweep"), default="ab")
    parser.add_argument("--name", required=True, help="Experiment prefix name")
    parser.add_argument("--game-dir", required=True, help="Title folder containing game.exe and libs/")
    parser.add_argument("--libs-backup", required=True, help="Backup folder of clean game libs for verification and restore")
    parser.add_argument("--base-libs", required=True, help="Folder of base *.prx / *.dll libraries")
    parser.add_argument("--runtime-dir", help="Optional folder of runtime lib*.dll dependencies")
    parser.add_argument("--driver-a", required=True, help="Path to arm A libSceAgcDriver.prx")
    parser.add_argument("--driver-b", help="Path to arm B libSceAgcDriver.prx (defaults to --driver-a for single-build env-switch A/B)")
    parser.add_argument("--cache-dir-a", required=True, help="Shader cache directory for arm A")
    parser.add_argument("--cache-dir-b", help="Shader cache directory for arm B (defaults to --cache-dir-a)")
    parser.add_argument("--out-root", required=True, help="Directory for per-run output folders")
    parser.add_argument("--log", required=True, help="Path to local experiment JSONL log file (Tool 1)")
    parser.add_argument("--log-tool", help="Path to tools/experiment_log.py")
    parser.add_argument("--lock-file", help="Path to build/run lock info file")
    parser.add_argument("--lock-wait-minutes", type=float, default=30.0, help="Minutes to wait for Global\\AnyPS5AgentBuild mutex (default 30)")
    parser.add_argument("--agent-build", help="Path to agent_build.ps1")
    parser.add_argument("--src-a", help="Source worktree for arm A")
    parser.add_argument("--build-a", help="Build directory for arm A")
    parser.add_argument("--src-b", help="Optional source worktree for arm B")
    parser.add_argument("--build-b", help="Optional build directory for arm B")
    parser.add_argument("--agent", default="Gemini", help="Agent name passed to agent_build.ps1")
    parser.add_argument("--build-base", default="origin/main", help="Base ref passed to agent_build.ps1 -Base")
    parser.add_argument("--build-tests", default="", help="Optional -Tests regex passed to agent_build.ps1")
    parser.add_argument("--jobs", type=int, default=12, help="Parallel build jobs for agent_build.ps1")
    parser.add_argument("--skip-build", action="store_true", help="Skip calling agent_build.ps1 and reuse built drivers")
    parser.add_argument("--commit", help="Commit SHA recorded in log (auto-detected from --src-a if omitted)")
    parser.add_argument("--prs", default="none", help="Comma-separated PR numbers included, or none")
    parser.add_argument("--repeats", type=int, default=2, help="Number of alternating A/B pairs (default 2)")
    parser.add_argument("--only-a", action="store_true", help="Run arm A only (useful for single-build smoke tests)")
    parser.add_argument("--no-warmup", action="store_true", help="Skip automatic shader cache warmup pass")
    parser.add_argument("--guard-mib", type=int, default=24576, help="Memory guard limit in MiB (default 24576 = 24 GB)")
    parser.add_argument("--stop-before-guard-mib", type=int, default=1024, help="Headroom MiB before guard to stop cleanly in import-sweep mode (default 1024)")
    parser.add_argument("--import-limits-gb", default="5,6,8", help="Comma-separated host-import limits in GB for import-sweep mode (default 5,6,8)")
    parser.add_argument("--target-flip", type=int, default=305, help="Target flip number to stop at (default 305)")
    parser.add_argument("--seconds", type=int, default=600, help="Per-run timeout in seconds (default 600)")
    parser.add_argument("--shot-flips", default="190,210,230,260,290", help="Fixed flip numbers at which to capture screenshots")
    parser.add_argument("--env-common", action="append", default=[], help="KEY=VALUE applied to all runs")
    parser.add_argument("--env-a", action="append", default=[], help="KEY=VALUE applied to arm A runs")
    parser.add_argument("--env-b", action="append", default=[], help="KEY=VALUE applied to arm B runs")
    parser.add_argument("--json-out", help="Optional path to write full JSON summary")
    return parser


def main(argv=None):
    parser = build_parser()
    args = parser.parse_args(argv)
    try:
        if args.repeats < 1:
            raise ValueError("--repeats must be >= 1")
        if args.seconds < 1:
            raise ValueError("--seconds must be >= 1")
        if args.lock_wait_minutes <= 0:
            raise ValueError("--lock-wait-minutes must be > 0")
        if args.guard_mib < 1024:
            raise ValueError("--guard-mib must be >= 1024")
        if args.stop_before_guard_mib < 0 or args.stop_before_guard_mib >= args.guard_mib:
            raise ValueError("--stop-before-guard-mib must be in [0, guard_mib)")
        shot_flips = parse_int_csv(args.shot_flips, "--shot-flips", minimum=1)
        if args.target_flip > 0 and max(shot_flips) > args.target_flip:
            raise ValueError(f"--shot-flips max ({max(shot_flips)}) exceeds --target-flip ({args.target_flip})")
        import_limits_gb = parse_int_csv(args.import_limits_gb, "--import-limits-gb", minimum=1)
        env_common = parse_kv_list(args.env_common)
        env_a = parse_kv_list(args.env_a)
        env_b = parse_kv_list(args.env_b)
    except ValueError as error:
        print(f"error: {error}", file=sys.stderr)
        return 2

    driver_b = args.driver_b or args.driver_a
    cache_b = args.cache_dir_b or args.cache_dir_a
    prs = [p.strip() for p in args.prs.split(",") if p.strip() and p.strip().lower() != "none"]

    if not args.skip_build:
        if not args.agent_build or not args.src_a or not args.build_a:
            print("error: --agent-build, --src-a, and --build-a are required unless --skip-build is set", file=sys.stderr)
            return 2
        build_via_agent_build(args.agent_build, args.src_a, args.build_a, args.agent, args.build_tests, args.jobs, base=args.build_base)
        if args.mode == "ab" and not args.only_a and args.src_b and args.build_b:
            build_via_agent_build(args.agent_build, args.src_b, args.build_b, args.agent, args.build_tests, args.jobs, base=args.build_base)

    commit = args.commit or detect_git_commit(args.src_a)
    soft_limit = args.guard_mib - args.stop_before_guard_mib if args.mode == "import-sweep" and args.stop_before_guard_mib > 0 else None
    results = []

    if not args.no_warmup:
        warmup_targets = [("A", args.driver_a, args.cache_dir_a, {**env_common, **env_a})]
        if args.mode == "ab" and not args.only_a and (
            Path(driver_b) != Path(args.driver_a)
            or Path(cache_b) != Path(args.cache_dir_a)
            or env_a != env_b
        ):
            warmup_targets.append(("B", driver_b, cache_b, {**env_common, **env_b}))
        for label, drv, cdir, wenv in warmup_targets:
            print(f"[warmup] Warming shader cache for arm {label} in {cdir} before timed runs...", flush=True)
            warm_res = execute_single_run(
                run_name=f"{args.name}-warmup-{label.lower()}",
                arm="warmup",
                commit=commit,
                prs=prs,
                game_dir=args.game_dir,
                libs_backup=args.libs_backup,
                base_libs=args.base_libs,
                driver_path=drv,
                runtime_dir=args.runtime_dir,
                cache_dir=cdir,
                out_root=args.out_root,
                lock_file=args.lock_file,
                guard_mib=args.guard_mib,
                soft_limit_mib=soft_limit,
                target_flip=args.target_flip,
                max_seconds=args.seconds,
                shot_flips=(),
                extra_env=wenv,
                lock_wait_minutes=args.lock_wait_minutes,
                is_warmup=True,
                note=f"shader cache warmup ({label})",
            )
            log_run_via_tool1(args.log_tool, args.log, warm_res)
            print(f"[warmup] Done arm {label}: cache={warm_res['cache_state']} ({warm_res['cache_hits']}/{warm_res['cache_misses']}), last_flip={warm_res['last_flip']}", flush=True)

    schedule = build_schedule(args.mode, args.repeats, only_a=args.only_a, import_limits_gb=import_limits_gb)
    for step in schedule:
        variant = step["variant"]
        arm = step["arm"]
        drv = args.driver_a if variant == "A" else driver_b
        cdir = args.cache_dir_a if variant == "A" else cache_b
        run_env = {**env_common, **(env_a if variant == "A" else env_b)}
        if step["import_mib"] is not None:
            run_env["APS5_HOST_IMPORT_MIB"] = str(step["import_mib"])
        run_label = f"{args.name}-{arm.lower()}-{step['index']}"
        print(f"[run] Starting {run_label} (arm={arm}, target_flip={args.target_flip}, shot_flips={shot_flips})...", flush=True)
        res = execute_single_run(
            run_name=run_label,
            arm=arm,
            commit=commit,
            prs=prs,
            game_dir=args.game_dir,
            libs_backup=args.libs_backup,
            base_libs=args.base_libs,
            driver_path=drv,
            runtime_dir=args.runtime_dir,
            cache_dir=cdir,
            out_root=args.out_root,
            lock_file=args.lock_file,
            guard_mib=args.guard_mib,
            soft_limit_mib=soft_limit,
            target_flip=args.target_flip,
            max_seconds=args.seconds,
            shot_flips=shot_flips,
            extra_env=run_env,
            lock_wait_minutes=args.lock_wait_minutes,
            is_warmup=False,
        )
        log_run_via_tool1(args.log_tool, args.log, res)
        results.append(res)

    table = format_fixed_table(results, args.mode)
    print("\n" + table)
    if args.json_out:
        Path(args.json_out).write_text(json.dumps(results, indent=2, ensure_ascii=True) + "\n", encoding="utf-8")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
