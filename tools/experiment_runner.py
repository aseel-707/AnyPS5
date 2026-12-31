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
import stat
import statistics
import struct
import subprocess
import sys
import tempfile
import time
from pathlib import Path


SHADER_CACHE_TOTALS_RE = re.compile(r"\(totals:\s*(\d+)\s+hits,\s*(\d+)\s+misses")
SHADER_CACHE_INFO_RE = re.compile(r"\[shader-disk-cache\]\s+(.+?)\s+\(source version\s+([0-9a-fA-F]+)(?:,\s*format\s+(\d+))?\)")
PIPELINE_JOURNAL_LOADED_RE = re.compile(r"\[pipeline-journal\]\s+loaded\s+(\d+)\s+pipelines\s+and\s+(\d+)\s+modules\b")
AUTO_PATH_ENV_KEYS = frozenset({"ANYPS5_SHADER_CACHE_DIR", "APS5_VIDEOOUT_TELEMETRY_DIR", "ANYPS5_SCREENSHOTS", "APS5_SCREENSHOT_TRIGGER"})
DEFAULT_GPU_CLOCK_WARN_MHZ = 45.0
DEFAULT_GPU_TEMP_WARN_C = 8.0
DEFAULT_MIN_FREE_DISK_MIB = 1024
DEFAULT_SAMPLE_WINDOW_START = 180
DEFAULT_SAMPLE_WINDOW_END = 300
DEFAULT_SAMPLE_FLAG_MS = 5.0
SAMPLE_FLUSH_GRACE_SECONDS = 25.0
GPU_POLL_INTERVAL_SECONDS = 5.0
SAMPLED_THREADS = ("worker", "committer")
PIPELINE_JOURNAL_MAGIC = 0x4C4A5041
PIPELINE_JOURNAL_HEADER_BYTES = 32
PIPELINE_JOURNAL_RECORD_HEADER_BYTES = 24
PIPELINE_JOURNAL_MODULE_RECORD = 1
PIPELINE_JOURNAL_GRAPHICS_RECORD = 2
PIPELINE_JOURNAL_COMPUTE_RECORD = 3
PIPELINE_JOURNAL_MODULE_MIN_PAYLOAD_BYTES = 24


class InsufficientDiskSpaceError(RuntimeError):
    pass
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


def parse_metric_window(raw):
    text = str(raw).strip()
    parts = text.split(":")
    if len(parts) != 2:
        raise ValueError(f"--metric-window must be START:END with 0 <= START < END, got {raw!r}")
    try:
        start = int(parts[0].strip())
        end = int(parts[1].strip())
    except ValueError:
        raise ValueError(f"--metric-window must be START:END with 0 <= START < END, got {raw!r}") from None
    if start < 0 or end <= start:
        raise ValueError(f"--metric-window must be START:END with 0 <= START < END, got {raw!r}")
    return start, end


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


def parse_shader_cache_info(err_log_path):
    info = {"logged_dir": None, "key": None, "format": None}
    if not Path(err_log_path).is_file():
        return info
    with Path(err_log_path).open("r", encoding="utf-8", errors="replace") as handle:
        for line in handle:
            match = SHADER_CACHE_INFO_RE.search(line)
            if match:
                info = {
                    "logged_dir": match.group(1).strip(),
                    "key": match.group(2),
                    "format": int(match.group(3)) if match.group(3) else None,
                }
    return info


def parse_pipeline_journal(err_log_path):
    counts = {"pipelines": None, "modules": None}
    if not Path(err_log_path).is_file():
        return counts
    with Path(err_log_path).open("r", encoding="utf-8", errors="replace") as handle:
        for line in handle:
            match = PIPELINE_JOURNAL_LOADED_RE.search(line)
            if match:
                counts = {"pipelines": int(match.group(1)), "modules": int(match.group(2))}
    return counts


def query_gpu_telemetry():
    exe = shutil.which("nvidia-smi")
    if not exe:
        return None
    try:
        proc = subprocess.run(
            [exe, "--query-gpu=clocks.current.graphics,temperature.gpu", "--format=csv,noheader,nounits"],
            capture_output=True,
            text=True,
            encoding="utf-8",
            errors="replace",
            timeout=5,
            check=False,
        )
    except (OSError, subprocess.SubprocessError):
        return None
    if proc.returncode != 0:
        return None
    for line in proc.stdout.splitlines():
        parts = [part.strip() for part in line.split(",")]
        if len(parts) < 2:
            continue
        try:
            clock_mhz = float(parts[0])
            temp_c = float(parts[1])
        except ValueError:
            continue
        if math.isfinite(clock_mhz) and math.isfinite(temp_c):
            return {"clock_mhz": clock_mhz, "temp_c": temp_c}
    return None


def summarize_gpu_samples(gpu_rows, window_start=DEFAULT_SAMPLE_WINDOW_START):
    if not gpu_rows:
        return None, None
    windowed = [row for row in gpu_rows if row.get("flip", 0) >= window_start]
    chosen = windowed if windowed else gpu_rows
    clocks = [row["clock_mhz"] for row in chosen if row.get("clock_mhz") is not None]
    temps = [row["temp_c"] for row in chosen if row.get("temp_c") is not None]
    mean_clock = round(statistics.mean(clocks), 1) if clocks else None
    mean_temp = round(statistics.mean(temps), 1) if temps else None
    return mean_clock, mean_temp


def directory_size_bytes(path):
    target = Path(path)
    if not target.exists():
        return 0
    if target.is_file():
        try:
            return target.stat().st_size
        except OSError:
            return 0
    total = 0
    for root_dir, _dirnames, filenames in os.walk(target, followlinks=False):
        for filename in filenames:
            entry = os.path.join(root_dir, filename)
            try:
                info = os.lstat(entry)
            except OSError:
                continue
            if stat.S_ISREG(info.st_mode):
                total += info.st_size
    return total


def _find_existing_ancestor(path):
    resolved = Path(path).resolve()
    for candidate in (resolved, *resolved.parents):
        if candidate.exists():
            return candidate
    return resolved


def check_free_disk_space(dest_path, required_bytes, *, min_free_bytes=DEFAULT_MIN_FREE_DISK_MIB * 1024 * 1024, label="cache copy"):
    probe = _find_existing_ancestor(dest_path)
    usage = shutil.disk_usage(probe)
    req = max(0, int(required_bytes))
    reserve = max(0, int(min_free_bytes))
    needed = req + reserve
    if usage.free < needed:
        avail_mib = usage.free / (1024.0 * 1024.0)
        need_mib = needed / (1024.0 * 1024.0)
        req_mib = req / (1024.0 * 1024.0)
        reserve_mib = reserve / (1024.0 * 1024.0)
        raise InsufficientDiskSpaceError(
            f"insufficient free disk space on {probe} for {label}: {avail_mib:.1f} MiB free, need {need_mib:.1f} MiB ({req_mib:.1f} MiB copy + {reserve_mib:.1f} MiB safety reserve)"
        )


def _handle_remove_readonly(func, path, _exc):
    os.chmod(path, stat.S_IWRITE)
    func(path)


def remove_tool_cache_dir(target, work_root, protected_originals=()):
    if target is None or work_root is None:
        return
    target_path = Path(target)
    if not target_path.exists():
        return
    resolved_target = target_path.resolve()
    resolved_work = Path(work_root).resolve()
    if resolved_target != resolved_work and resolved_work not in resolved_target.parents:
        raise RuntimeError(f"refusing to delete non-tool cache path: {resolved_target}")
    for orig in protected_originals:
        if not orig:
            continue
        resolved_orig = Path(orig).resolve()
        if resolved_target == resolved_orig or resolved_target in resolved_orig.parents:
            raise RuntimeError(f"refusing to delete original cache path: {resolved_target}")
    if sys.version_info >= (3, 12):
        shutil.rmtree(resolved_target, onexc=_handle_remove_readonly)
    else:
        shutil.rmtree(resolved_target, onerror=_handle_remove_readonly)


def create_tool_cache_work_root(out_root, name, protected_originals):
    safe_name = re.sub(r"[^A-Za-z0-9._-]+", "_", str(name)).strip("_") or "exp"
    resolved_out = Path(out_root).resolve()
    disjoint = True
    for orig in protected_originals:
        if not orig:
            continue
        resolved_orig = Path(orig).resolve()
        if resolved_out == resolved_orig or resolved_orig in resolved_out.parents:
            disjoint = False
            break
    if disjoint:
        Path(out_root).mkdir(parents=True, exist_ok=True)
        return Path(tempfile.mkdtemp(prefix=f".cache-work-{safe_name}-", dir=str(out_root)))
    return Path(tempfile.mkdtemp(prefix=f"anyps5-cache-work-{safe_name}-"))


def copy_cache_tree(src, dst, *, min_free_bytes=DEFAULT_MIN_FREE_DISK_MIB * 1024 * 1024, label="cache copy"):
    src_path = Path(src) if src else None
    dst_path = Path(dst)
    if src_path is not None and src_path.exists():
        resolved_src = src_path.resolve()
        resolved_dst = dst_path.resolve()
        if resolved_dst == resolved_src or resolved_src in resolved_dst.parents:
            raise RuntimeError(f"refusing to copy cache into itself: {resolved_dst}")
    copy_bytes = directory_size_bytes(src_path) if src_path is not None and src_path.exists() else 0
    check_free_disk_space(dst_path, copy_bytes, min_free_bytes=min_free_bytes, label=label)
    if src_path is not None and src_path.is_dir():
        shutil.copytree(src_path, dst_path, symlinks=False, ignore=shutil.ignore_patterns("*.lock"))
    else:
        dst_path.mkdir(parents=True, exist_ok=True)
    return dst_path


def _scan_pipeline_journal(journal_path):
    path = Path(journal_path)
    if not path.is_file():
        return None
    try:
        size = path.stat().st_size
        if size < PIPELINE_JOURNAL_HEADER_BYTES:
            return None
        with path.open("rb") as handle:
            header = handle.read(PIPELINE_JOURNAL_HEADER_BYTES)
            if len(header) != PIPELINE_JOURNAL_HEADER_BYTES:
                return None
            magic = struct.unpack("<IIIIQQ", header)[0]
            if magic != PIPELINE_JOURNAL_MAGIC:
                return None
            modules = set()
            pipelines = set()
            cursor = PIPELINE_JOURNAL_HEADER_BYTES
            while cursor + PIPELINE_JOURNAL_RECORD_HEADER_BYTES <= size:
                handle.seek(cursor)
                raw_record = handle.read(PIPELINE_JOURNAL_RECORD_HEADER_BYTES)
                if len(raw_record) != PIPELINE_JOURNAL_RECORD_HEADER_BYTES:
                    break
                kind, _reserved, payload_bytes, payload_hash = struct.unpack("<IIQQ", raw_record)
                payload_offset = cursor + PIPELINE_JOURNAL_RECORD_HEADER_BYTES
                if payload_bytes > size - payload_offset:
                    break
                end = (payload_offset + payload_bytes + 7) & ~7
                if end > size:
                    break
                if kind == PIPELINE_JOURNAL_MODULE_RECORD:
                    if payload_bytes < PIPELINE_JOURNAL_MODULE_MIN_PAYLOAD_BYTES:
                        break
                    raw_id = handle.read(16)
                    if len(raw_id) != 16:
                        break
                    modules.add(struct.unpack("<QQ", raw_id))
                elif kind in (PIPELINE_JOURNAL_GRAPHICS_RECORD, PIPELINE_JOURNAL_COMPUTE_RECORD):
                    pipelines.add(payload_hash)
                else:
                    break
                cursor = end
        return pipelines, modules
    except OSError:
        return None


def read_pipeline_journal_counts(journal_path):
    scanned = _scan_pipeline_journal(journal_path)
    if scanned is None:
        return {"pipelines": None, "modules": None}
    pipelines, modules = scanned
    return {"pipelines": len(pipelines), "modules": len(modules)}


def _run_pipelines_built(run):
    if run.get("pipelines_built") is not None:
        return max(0, int(run["pipelines_built"]))
    after = run.get("pipeline_journal_after")
    before = run.get("pipeline_journal")
    if isinstance(after, dict) and isinstance(before, dict):
        after_p = after.get("pipelines")
        before_p = before.get("pipelines")
        if after_p is not None and before_p is not None:
            return max(0, int(after_p) - int(before_p))
    return None


def inspect_cache_key_start(cache_dir, cache_key):
    if cache_key in (None, "", "unknown") or not cache_dir:
        return {"key": "unknown", "state": "unknown", "pipelines": None, "modules": None}
    key_str = str(cache_key)
    key_dir = Path(cache_dir) / key_str
    try:
        if not key_dir.exists():
            return {"key": key_str, "state": "absent", "pipelines": 0, "modules": 0}
        if key_dir.is_dir() and not any(key_dir.iterdir()):
            return {"key": key_str, "state": "absent", "pipelines": 0, "modules": 0}
        counts = read_pipeline_journal_counts(key_dir / "pipelines.journal")
        return {
            "key": key_str,
            "state": "existing",
            "pipelines": counts["pipelines"],
            "modules": counts["modules"],
        }
    except OSError:
        return {"key": key_str, "state": "unknown", "pipelines": None, "modules": None}


def _scan_cache_root_keys(path):
    if not path.exists():
        return {}, True
    if not path.is_dir():
        return {}, False
    keys = {}
    try:
        for child in path.iterdir():
            if child.name.startswith(".") or not child.is_dir():
                continue
            if not any(child.iterdir()):
                continue
            counts = read_pipeline_journal_counts(child / "pipelines.journal")
            keys[child.name] = {
                "key": child.name,
                "state": "existing",
                "pipelines": counts["pipelines"],
                "modules": counts["modules"],
            }
    except OSError:
        return {}, False
    return keys, True


def inspect_cache_start(cache_dir, explicit_start=None):
    path = Path(cache_dir)
    keys, inspected = _scan_cache_root_keys(path)
    if not path.exists():
        disk_state = "empty"
    else:
        try:
            disk_state = "empty" if (path.is_dir() and not any(path.iterdir())) else "existing"
        except OSError:
            disk_state = "unknown"
    if explicit_start is not None and str(explicit_start).strip():
        token = str(explicit_start).strip()
        lowered = token.lower()
        if lowered == "unknown":
            return {
                "starting": "unknown",
                "starting_folder": None,
                "explicit_preparation": None,
                "keys_inspected": False,
                "keys": {},
                "key_start": None,
            }
        if lowered == "empty":
            return {
                "starting": "empty",
                "starting_folder": str(cache_dir),
                "explicit_preparation": "empty",
                "keys_inspected": True,
                "keys": {},
                "key_start": None,
            }
        if lowered == "existing":
            return {
                "starting": "existing",
                "starting_folder": str(cache_dir),
                "explicit_preparation": None,
                "keys_inspected": inspected,
                "keys": keys,
                "key_start": None,
            }
        return {
            "starting": "existing",
            "starting_folder": token,
            "explicit_preparation": token,
            "keys_inspected": inspected,
            "keys": keys,
            "key_start": None,
        }
    return {
        "starting": disk_state,
        "starting_folder": str(path),
        "explicit_preparation": None,
        "keys_inspected": inspected,
        "keys": keys,
        "key_start": None,
    }


def record_arm_key_start(prep_arm, cache_key, loaded_pj=None):
    existing = prep_arm.get("key_start")
    key_str = "unknown" if cache_key in (None, "", "unknown") else str(cache_key)
    if isinstance(existing, dict) and existing.get("state") in ("absent", "existing"):
        if existing.get("key") == key_str:
            return existing
    loaded_p = loaded_pj.get("pipelines") if isinstance(loaded_pj, dict) else None
    loaded_m = loaded_pj.get("modules") if isinstance(loaded_pj, dict) else None
    if key_str == "unknown":
        if prep_arm.get("starting") == "empty":
            entry = {"key": "unknown", "state": "absent", "pipelines": 0, "modules": 0}
        else:
            entry = {"key": "unknown", "state": "unknown", "pipelines": None, "modules": None}
    elif key_str in (prep_arm.get("keys") or {}):
        entry = dict(prep_arm["keys"][key_str])
        entry["key"] = key_str
        if entry.get("state") == "existing":
            if entry.get("pipelines") is None and loaded_p is not None:
                entry["pipelines"] = int(loaded_p)
            if entry.get("modules") is None and loaded_m is not None:
                entry["modules"] = int(loaded_m)
    elif prep_arm.get("starting") == "empty" or prep_arm.get("keys_inspected"):
        entry = {"key": key_str, "state": "absent", "pipelines": 0, "modules": 0}
    elif prep_arm.get("starting") == "existing":
        entry = {
            "key": key_str,
            "state": "existing",
            "pipelines": int(loaded_p) if loaded_p is not None else None,
            "modules": int(loaded_m) if loaded_m is not None else None,
        }
    else:
        entry = {"key": key_str, "state": "unknown", "pipelines": None, "modules": None}
    prep_arm["key_start"] = entry
    if key_str != "unknown":
        prep_arm.setdefault("keys", {})[key_str] = dict(entry)
    return entry


def filter_comparable_env(env_settings, tested_settings=()):
    if env_settings is None:
        return None
    excluded = set(AUTO_PATH_ENV_KEYS) | set(tested_settings or ())
    return {
        k: str(v)
        for k, v in env_settings.items()
        if k.startswith(("APS5_", "ANYPS5_")) and k not in excluded
    }


def fmt_unknown(value, suffix=""):
    if value is None or value == "" or str(value).lower() == "unknown":
        return "unknown"
    return f"{value}{suffix}"


def _format_pj_set(pairs):
    if not pairs:
        return "unknown"
    return ", ".join(f"{p}/{m}" for p, m in sorted(pairs))


def _normalize_explicit_prep(value):
    if value is None:
        return None
    token = str(value).strip()
    if not token or token.lower() in ("unknown", "existing"):
        return None
    return os.path.normcase(os.path.normpath(token))


def _format_key_start(key_start):
    if not key_start or key_start.get("state") in (None, "", "unknown"):
        return "unknown"
    state = key_start["state"]
    if state == "absent":
        return "absent"
    if state == "existing":
        return f"existing ({fmt_unknown(key_start.get('pipelines'))}/{fmt_unknown(key_start.get('modules'))})"
    return str(state)


def _resolve_key_start(prep_arm, arm_key, arm_runs):
    if not prep_arm or prep_arm.get("starting") in (None, "", "unknown"):
        return {"key": arm_key, "state": "unknown", "pipelines": None, "modules": None}
    fallback_pj = None
    warmups = prep_arm.get("warmups")
    if isinstance(warmups, list) and warmups:
        fallback_pj = warmups[0].get("pipeline_journal")
    elif isinstance(warmups, list) and not warmups and arm_runs:
        fallback_pj = arm_runs[0].get("pipeline_journal")
    fallback_p = fallback_pj.get("pipelines") if isinstance(fallback_pj, dict) else None
    fallback_m = fallback_pj.get("modules") if isinstance(fallback_pj, dict) else None
    direct = prep_arm.get("key_start")
    if isinstance(direct, dict) and direct.get("state") in ("absent", "existing", "unknown"):
        direct_key = direct.get("key")
        if direct_key in (None, "", "unknown", arm_key) or arm_key == "unknown":
            resolved = dict(direct)
            resolved["key"] = arm_key if arm_key != "unknown" else (direct_key or "unknown")
            if resolved.get("state") == "existing":
                if resolved.get("pipelines") is None and fallback_p is not None:
                    resolved["pipelines"] = int(fallback_p)
                if resolved.get("modules") is None and fallback_m is not None:
                    resolved["modules"] = int(fallback_m)
            return resolved
    keys_map = prep_arm.get("keys")
    if arm_key != "unknown" and isinstance(keys_map, dict) and arm_key in keys_map:
        resolved = dict(keys_map[arm_key])
        resolved["key"] = arm_key
        if resolved.get("state") == "existing":
            if resolved.get("pipelines") is None and fallback_p is not None:
                resolved["pipelines"] = int(fallback_p)
            if resolved.get("modules") is None and fallback_m is not None:
                resolved["modules"] = int(fallback_m)
        return resolved
    if prep_arm.get("starting") == "empty":
        return {"key": arm_key, "state": "absent", "pipelines": 0, "modules": 0}
    if prep_arm.get("keys_inspected"):
        if arm_key == "unknown":
            return {"key": "unknown", "state": "unknown", "pipelines": None, "modules": None}
        return {"key": arm_key, "state": "absent", "pipelines": 0, "modules": 0}
    if prep_arm.get("starting") == "existing":
        return {
            "key": arm_key,
            "state": "existing",
            "pipelines": int(fallback_p) if fallback_p is not None else None,
            "modules": int(fallback_m) if fallback_m is not None else None,
        }
    return {"key": arm_key, "state": "unknown", "pipelines": None, "modules": None}


def _format_cache_prep_cell(prep, key_start=None):
    if not prep or prep.get("starting") in (None, "", "unknown"):
        return "unknown"
    start = prep["starting"]
    if prep.get("explicit_preparation"):
        start_text = f"prep ({prep['explicit_preparation']})"
    elif start == "existing" and prep.get("starting_folder"):
        start_text = f"existing ({prep['starting_folder']})"
    else:
        start_text = start
    ks_text = _format_key_start(key_start if key_start is not None else prep.get("key_start"))
    if ks_text != "unknown" or start == "existing":
        start_text = f"{start_text}, key={ks_text}"
    warmups = prep.get("warmups")
    if warmups is None:
        return f"{start_text}; warmups=unknown"
    if not warmups:
        return f"{start_text}; warmups=0"
    parts = [f"flip={w.get('target_flip', 'unknown')}" for w in warmups]
    return f"{start_text}; warmups={len(warmups)} ({', '.join(parts)})"


def evaluate_fairness(
    results,
    *,
    tested_settings=(),
    cache_prep=None,
    separate_warmup=None,
    gpu_clock_warn_mhz=DEFAULT_GPU_CLOCK_WARN_MHZ,
    gpu_temp_warn_c=DEFAULT_GPU_TEMP_WARN_C,
):
    timed_a = [r for r in results if r.get("arm") == "A"]
    timed_b = [r for r in results if r.get("arm") == "B"]
    tested_set = set(tested_settings or ())
    invalid_reasons = []
    warnings = []
    checks = {}

    keys_a = {r.get("cache_key") for r in timed_a if r.get("cache_key") not in (None, "", "unknown")}
    keys_b = {r.get("cache_key") for r in timed_b if r.get("cache_key") not in (None, "", "unknown")}
    key_missing_a = any(r.get("cache_key") in (None, "", "unknown") for r in timed_a) or not keys_a
    key_missing_b = any(r.get("cache_key") in (None, "", "unknown") for r in timed_b) or not keys_b
    key_invalid_reason = None
    if key_missing_a or key_missing_b:
        cache_key_check = "unknown"
        warnings.append("shader cache key is unknown for one or both arms (missing [shader-disk-cache] line)")
    elif len(keys_a) > 1 or len(keys_b) > 1:
        cache_key_check = "invalid"
        key_invalid_reason = "shader cache key changed across runs within the same arm"
    elif keys_a == keys_b:
        cache_key_check = "same"
    else:
        cache_key_check = "different"

    arm_key_a = next(iter(keys_a)) if (not key_missing_a and len(keys_a) == 1) else "unknown"
    arm_key_b = next(iter(keys_b)) if (not key_missing_b and len(keys_b) == 1) else "unknown"
    prep_a = cache_prep.get("A") if isinstance(cache_prep, dict) else None
    prep_b = cache_prep.get("B") if isinstance(cache_prep, dict) else None
    mode_a = prep_a.get("warmup_mode") if isinstance(prep_a, dict) else None
    mode_b = prep_b.get("warmup_mode") if isinstance(prep_b, dict) else None
    if separate_warmup is not None:
        warmup_mode = "separate" if separate_warmup else "shared"
    elif mode_a == "separate" or mode_b == "separate":
        warmup_mode = "separate"
    else:
        warmup_mode = "shared"
    key_start_a = _resolve_key_start(prep_a, arm_key_a, timed_a)
    key_start_b = _resolve_key_start(prep_b, arm_key_b, timed_b)

    prep_failed = False
    prep_unknown = False
    if mode_a is not None and mode_b is not None and mode_a != mode_b:
        prep_failed = True
        invalid_reasons.append(f"arms used different warmup modes (A: {mode_a}, B: {mode_b})")
    if not prep_a or not prep_b or prep_a.get("starting") in (None, "", "unknown") or prep_b.get("starting") in (None, "", "unknown"):
        checks["cache_preparation"] = "unknown"
        invalid_reasons.append("cache preparation is unknown for one or both arms")
    else:
        exp_a = _normalize_explicit_prep(prep_a.get("explicit_preparation"))
        exp_b = _normalize_explicit_prep(prep_b.get("explicit_preparation"))
        has_matching_explicit_prep = exp_a is not None and exp_b is not None and exp_a == exp_b
        if exp_a is not None and exp_b is not None and exp_a != exp_b:
            prep_failed = True
            invalid_reasons.append(
                f"explicit cache preparations differ (A: {prep_a.get('explicit_preparation')}, B: {prep_b.get('explicit_preparation')})"
            )

        warmups_a = prep_a.get("warmups")
        warmups_b = prep_b.get("warmups")
        warmups_match = True
        if warmups_a is None or warmups_b is None:
            warmups_match = False
            prep_failed = True
            invalid_reasons.append("warmup preparation history is unknown")
        elif len(warmups_a) != len(warmups_b):
            warmups_match = False
            prep_failed = True
            invalid_reasons.append(f"different number of warmup runs (A: {len(warmups_a)}, B: {len(warmups_b)})")
        elif warmup_mode == "separate" and len(warmups_a) == 0:
            warmups_match = False
            prep_failed = True
            invalid_reasons.append("separate warmup mode requires at least one warmup run per arm")
        else:
            for idx, (wa, wb) in enumerate(zip(warmups_a, warmups_b), 1):
                if wa.get("target_flip") != wb.get("target_flip"):
                    warmups_match = False
                    prep_failed = True
                    invalid_reasons.append(
                        f"warmup {idx} target flip differs (A: {fmt_unknown(wa.get('target_flip'))}, B: {fmt_unknown(wb.get('target_flip'))})"
                    )
                env_wa = filter_comparable_env(wa.get("settings"), tested_set)
                env_wb = filter_comparable_env(wb.get("settings"), tested_set)
                if env_wa is None or env_wb is None:
                    warmups_match = False
                    prep_failed = True
                    invalid_reasons.append(f"warmup {idx} settings are unknown")
                elif env_wa != env_wb:
                    warmups_match = False
                    diff_keys = sorted(k for k in (env_wa.keys() | env_wb.keys()) if env_wa.get(k) != env_wb.get(k))
                    details = ", ".join(f"{k} (A={env_wa.get(k, '<unset>')}, B={env_wb.get(k, '<unset>')})" for k in diff_keys)
                    prep_failed = True
                    invalid_reasons.append(f"warmup {idx} settings differ: {details}")

        if warmup_mode == "separate" and warmups_match and isinstance(warmups_a, list) and isinstance(warmups_b, list):
            for arm_label, arm_warmups, arm_runs in (("A", warmups_a, timed_a), ("B", warmups_b, timed_b)):
                if not arm_runs or not isinstance(arm_runs[0].get("env_settings"), dict):
                    continue
                timed_env = filter_comparable_env(arm_runs[0]["env_settings"], ())
                for idx, warm in enumerate(arm_warmups, 1):
                    warm_env = filter_comparable_env(warm.get("settings"), ())
                    if warm_env is None:
                        continue
                    if warm_env != timed_env:
                        diff_keys = sorted(k for k in (warm_env.keys() | timed_env.keys()) if warm_env.get(k) != timed_env.get(k))
                        details = ", ".join(
                            f"{k} (warmup={warm_env.get(k, '<unset>')}, timed={timed_env.get(k, '<unset>')})"
                            for k in diff_keys
                        )
                        prep_failed = True
                        invalid_reasons.append(
                            f"arm {arm_label} warmup {idx} settings do not match arm {arm_label} timed settings: {details}"
                        )

        if cache_key_check == "different":
            both_absent_same_warmup = (
                key_start_a["state"] == "absent"
                and key_start_b["state"] == "absent"
                and warmups_match
                and isinstance(warmups_a, list)
                and len(warmups_a) >= 1
            )
            explicit_same_prep = has_matching_explicit_prep and warmups_match
            if not (both_absent_same_warmup or explicit_same_prep):
                if key_start_a["state"] == "existing" or key_start_b["state"] == "existing":
                    prep_failed = True
                    invalid_reasons.append(
                        f"different cache keys with pre-existing cache history cannot be compared without matching --cache-start-a and --cache-start-b (A key {arm_key_a}: {_format_key_start(key_start_a)}, B key {arm_key_b}: {_format_key_start(key_start_b)})"
                    )
                elif key_start_a["state"] == "unknown" or key_start_b["state"] == "unknown":
                    prep_unknown = True
                    invalid_reasons.append(
                        f"per-key starting cache state is unknown for different cache keys (A: {_format_key_start(key_start_a)}, B: {_format_key_start(key_start_b)})"
                    )
                elif key_start_a["state"] == "absent" and key_start_b["state"] == "absent" and warmups_match and isinstance(warmups_a, list) and len(warmups_a) == 0:
                    prep_failed = True
                    invalid_reasons.append("different cache keys started absent without matching warmup runs")
        elif cache_key_check == "same":
            if not has_matching_explicit_prep:
                if key_start_a["state"] == "unknown" or key_start_b["state"] == "unknown":
                    prep_unknown = True
                    invalid_reasons.append("per-key starting cache state is unknown")
                elif prep_a["starting"] != prep_b["starting"] or key_start_a["state"] != key_start_b["state"]:
                    prep_failed = True
                    invalid_reasons.append(f"arms' caches started differently (A: {prep_a['starting']}, B: {prep_b['starting']})")
                elif key_start_a["state"] == "existing":
                    folder_a = os.path.normcase(os.path.normpath(str(prep_a.get("starting_folder") or "")))
                    folder_b = os.path.normcase(os.path.normpath(str(prep_b.get("starting_folder") or "")))
                    if not folder_a or not folder_b or folder_a != folder_b:
                        prep_failed = True
                        invalid_reasons.append(
                            f"arms' caches started from different existing folders (A: {fmt_unknown(prep_a.get('starting_folder'))}, B: {fmt_unknown(prep_b.get('starting_folder'))})"
                        )
            if warmup_mode == "separate":
                for arm_label, arm_runs in (("A", timed_a), ("B", timed_b)):
                    snap_ids = {r.get("cache_snapshot_id") for r in arm_runs if r.get("cache_snapshot_id") is not None}
                    if len(snap_ids) > 1:
                        prep_failed = True
                        invalid_reasons.append(
                            f"arm {arm_label} runs did not all start from the same snapshot ({', '.join(sorted(str(s) for s in snap_ids))})"
                        )
            else:
                snap_a = prep_a.get("snapshot_id")
                snap_b = prep_b.get("snapshot_id")
                if (snap_a is not None or snap_b is not None) and snap_a != snap_b:
                    prep_failed = True
                    invalid_reasons.append(
                        f"arms with the same cache key did not start from the same snapshot (A: {fmt_unknown(snap_a)}, B: {fmt_unknown(snap_b)})"
                    )
        else:
            if not has_matching_explicit_prep:
                if prep_a["starting"] != prep_b["starting"]:
                    prep_failed = True
                    invalid_reasons.append(f"arms' caches started differently (A: {prep_a['starting']}, B: {prep_b['starting']})")
                elif prep_a["starting"] == "existing":
                    folder_a = os.path.normcase(os.path.normpath(str(prep_a.get("starting_folder") or "")))
                    folder_b = os.path.normcase(os.path.normpath(str(prep_b.get("starting_folder") or "")))
                    if not folder_a or not folder_b or folder_a != folder_b:
                        prep_failed = True
                        invalid_reasons.append(
                            f"arms' caches started from different existing folders (A: {fmt_unknown(prep_a.get('starting_folder'))}, B: {fmt_unknown(prep_b.get('starting_folder'))})"
                        )
                    if cache_key_check == "unknown":
                        prep_unknown = True
                        invalid_reasons.append("cache key is unknown for an existing cache folder; cannot verify per-key starting state")

        checks["cache_preparation"] = "unknown" if prep_unknown else ("invalid" if prep_failed else "pass")

    warmth_status = "pass"
    for arm_label, arm_runs in (("A", timed_a), ("B", timed_b)):
        if not arm_runs:
            warmth_status = "unknown"
            invalid_reasons.append(f"arm {arm_label} has no timed runs")
            continue
        for run in arm_runs:
            hits = run.get("cache_hits")
            misses = run.get("cache_misses")
            state = run.get("cache_state")
            if hits is None or misses is None or state in (None, "", "unknown"):
                warmth_status = "unknown"
                invalid_reasons.append(f"arm {arm_label} run {run.get('run', 'unknown')} has unknown shader cache hits/misses")
            elif state == "cold" or infer_cache_state(hits, misses) == "cold":
                if warmth_status == "pass":
                    warmth_status = "invalid"
                invalid_reasons.append(f"arm {arm_label} run {run.get('run', 'unknown')} is cold ({hits} hits, {misses} misses)")
    checks["cache_warmth"] = warmth_status

    settings_status = "pass"
    env_missing = False
    for arm_label, arm_runs in (("A", timed_a), ("B", timed_b)):
        for run in arm_runs:
            raw_env = run.get("env_settings")
            if not isinstance(raw_env, dict):
                env_missing = True
                settings_status = "unknown"
                invalid_reasons.append(f"arm {arm_label} run {run.get('run', 'unknown')} has unknown APS5_*/ANYPS5_* settings")
    if not env_missing and timed_a and timed_b:
        for arm_label, arm_runs in (("A", timed_a), ("B", timed_b)):
            ref = filter_comparable_env(arm_runs[0]["env_settings"], ())
            for run in arm_runs[1:]:
                cur = filter_comparable_env(run["env_settings"], ())
                if cur != ref:
                    diff_keys = sorted(k for k in (ref.keys() | cur.keys()) if ref.get(k) != cur.get(k))
                    settings_status = "invalid"
                    invalid_reasons.append(f"arm {arm_label} settings changed between runs: {', '.join(diff_keys)}")
        comp_a = filter_comparable_env(timed_a[0]["env_settings"], tested_set)
        comp_b = filter_comparable_env(timed_b[0]["env_settings"], tested_set)
        if comp_a != comp_b:
            diff_keys = sorted(k for k in (comp_a.keys() | comp_b.keys()) if comp_a.get(k) != comp_b.get(k))
            settings_status = "invalid"
            for key in diff_keys:
                invalid_reasons.append(
                    f"non-tested setting differs between arms: {key} (A={comp_a.get(key, '<unset>')}, B={comp_b.get(key, '<unset>')})"
                )
    elif not timed_a or not timed_b:
        settings_status = "unknown"
    checks["settings"] = settings_status

    checks["cache_key"] = cache_key_check
    if key_invalid_reason is not None:
        invalid_reasons.append(key_invalid_reason)

    def pj_pairs(runs):
        missing = False
        pairs = set()
        for r in runs:
            pj = r.get("pipeline_journal") or {}
            p = pj.get("pipelines")
            m = pj.get("modules")
            if p is None or m is None:
                missing = True
            else:
                pairs.add((int(p), int(m)))
        return pairs, missing

    pj_a, pj_missing_a = pj_pairs(timed_a)
    pj_b, pj_missing_b = pj_pairs(timed_b)
    if pj_missing_a or pj_missing_b or not pj_a or not pj_b:
        checks["pipeline_journal"] = "unknown"
        warnings.append("pipeline journal counts are unknown for one or both arms (missing [pipeline-journal] loaded line)")
    elif pj_a == pj_b and len(pj_a) == 1:
        checks["pipeline_journal"] = "pass"
    elif checks["cache_key"] == "different":
        if warmup_mode == "separate" and (len(pj_a) > 1 or len(pj_b) > 1):
            checks["pipeline_journal"] = "invalid"
            invalid_reasons.append(
                f"pipeline journal counts differ between runs of the same arm (A: {_format_pj_set(pj_a)}, B: {_format_pj_set(pj_b)})"
            )
        else:
            checks["pipeline_journal"] = "warn"
            warnings.append(
                f"pipeline journal counts differ across different cache keys (A: {_format_pj_set(pj_a)}, B: {_format_pj_set(pj_b)}); normal for different builds when cache preparation matches"
            )
    elif checks["cache_key"] == "same":
        if warmup_mode == "separate":
            if len(pj_a) > 1 or len(pj_b) > 1:
                checks["pipeline_journal"] = "invalid"
                invalid_reasons.append(
                    f"pipeline journal counts differ between runs of the same arm under cache key {next(iter(keys_a))} (A: {_format_pj_set(pj_a)}, B: {_format_pj_set(pj_b)})"
                )
            else:
                checks["pipeline_journal"] = "warn"
                warnings.append(
                    f"pipeline journal counts differ between arms under separate warmup for cache key {next(iter(keys_a))} (A: {_format_pj_set(pj_a)}, B: {_format_pj_set(pj_b)})"
                )
        else:
            checks["pipeline_journal"] = "invalid"
            invalid_reasons.append(
                f"pipeline journal counts differ under the same cache key {next(iter(keys_a))} (A: {_format_pj_set(pj_a)}, B: {_format_pj_set(pj_b)})"
            )
    else:
        checks["pipeline_journal"] = "warn"
        warnings.append(
            f"pipeline journal counts differ with unknown cache key (A: {_format_pj_set(pj_a)}, B: {_format_pj_set(pj_b)})"
        )

    if warmup_mode == "shared" and checks["cache_key"] == "same" and timed_a and timed_b:
        env_a_0 = timed_a[0].get("env_settings")
        env_b_0 = timed_b[0].get("env_settings")
        if isinstance(env_a_0, dict) and isinstance(env_b_0, dict):
            tested_diff_keys = sorted(k for k in tested_set if env_a_0.get(k) != env_b_0.get(k))
            if tested_diff_keys:
                evidence = None
                hashes_a = set()
                hashes_b = set()
                has_hash_b = False
                for r in timed_a:
                    if isinstance(r.get("built_pipeline_hashes"), (list, set, tuple)):
                        hashes_a.update(r["built_pipeline_hashes"])
                for r in timed_b:
                    if isinstance(r.get("built_pipeline_hashes"), (list, set, tuple)):
                        has_hash_b = True
                        hashes_b.update(r["built_pipeline_hashes"])
                if has_hash_b and (hashes_b - hashes_a):
                    evidence = f"{len(hashes_b - hashes_a)} pipeline(s) built by arm B not in arm A's snapshot"
                else:
                    a_built = [v for v in (_run_pipelines_built(r) for r in timed_a) if v is not None]
                    b_built = [v for v in (_run_pipelines_built(r) for r in timed_b) if v is not None]
                    if b_built and max(b_built) > 0 and (not a_built or max(b_built) > max(a_built)):
                        evidence = f"arm B built up to {max(b_built)} pipeline(s) per run vs arm A {max(a_built) if a_built else 0}"
                    else:
                        a_misses = [int(r["cache_misses"]) for r in timed_a if r.get("cache_misses") is not None]
                        b_misses = [int(r["cache_misses"]) for r in timed_b if r.get("cache_misses") is not None]
                        if b_misses and max(b_misses) > 0 and (not a_misses or max(b_misses) > max(a_misses)):
                            evidence = f"arm B had up to {max(b_misses)} shader cache miss(es) per run vs arm A {max(a_misses) if a_misses else 0}"
                if evidence is not None:
                    checks["shared_snapshot_builds"] = "warn"
                    warnings.append(
                        f"arm B built pipelines lacking from arm A's shared snapshot while tested setting(s) {', '.join(tested_diff_keys)} differed ({evidence}); arm B timing may include pipeline build time — re-run with --separate-warmup"
                    )

    clocks_a = [float(r["gpu_clock_mhz"]) for r in timed_a if r.get("gpu_clock_mhz") is not None]
    clocks_b = [float(r["gpu_clock_mhz"]) for r in timed_b if r.get("gpu_clock_mhz") is not None]
    temps_a = [float(r["gpu_temp_c"]) for r in timed_a if r.get("gpu_temp_c") is not None]
    temps_b = [float(r["gpu_temp_c"]) for r in timed_b if r.get("gpu_temp_c") is not None]
    gpu_missing = (
        len(clocks_a) != len(timed_a) or len(clocks_b) != len(timed_b)
        or len(temps_a) != len(timed_a) or len(temps_b) != len(timed_b)
        or not clocks_a or not clocks_b or not temps_a or not temps_b
    )
    mean_clock_a = round(statistics.mean(clocks_a), 1) if clocks_a else None
    mean_clock_b = round(statistics.mean(clocks_b), 1) if clocks_b else None
    mean_temp_a = round(statistics.mean(temps_a), 1) if temps_a else None
    mean_temp_b = round(statistics.mean(temps_b), 1) if temps_b else None
    if gpu_missing:
        checks["gpu_telemetry"] = "unknown"
        warnings.append("GPU clock/temperature is unknown for one or both arms (nvidia-smi unavailable); clock and thermal parity not verified")
    else:
        clock_diff = abs(mean_clock_b - mean_clock_a)
        temp_diff = abs(mean_temp_b - mean_temp_a)
        gpu_warned = False
        if clock_diff >= gpu_clock_warn_mhz:
            gpu_warned = True
            warnings.append(
                f"GPU clock differs between arms: A {mean_clock_a:.1f} MHz vs B {mean_clock_b:.1f} MHz (diff {clock_diff:.1f} MHz >= {gpu_clock_warn_mhz:g} MHz limit)"
            )
        if temp_diff >= gpu_temp_warn_c:
            gpu_warned = True
            warnings.append(
                f"GPU temperature differs between arms: A {mean_temp_a:.1f} C vs B {mean_temp_b:.1f} C (diff {temp_diff:.1f} C >= {gpu_temp_warn_c:g} C limit)"
            )
        checks["gpu_telemetry"] = "warn" if gpu_warned else "pass"

    def arm_commits(runs):
        found = sorted({str(r["commit"]) for r in runs if r.get("commit") not in (None, "", "unknown")})
        return found if found else ["unknown"]

    commits_a = arm_commits(timed_a)
    commits_b = arm_commits(timed_b)
    if "unknown" in commits_a or "unknown" in commits_b:
        warnings.append("commit SHA is unknown for one or both arms")

    if invalid_reasons:
        status = "INVALID"
    elif warnings or any(value in ("warn", "unknown") for value in checks.values()):
        status = "WARN"
    else:
        status = "VALID"

    def summarize_arm(runs, prep, key_start, commits, pj_pairs_set, pj_missing, mean_clock, mean_temp):
        cache_dirs = sorted({str(r["cache_dir"]) for r in runs if r.get("cache_dir") not in (None, "", "unknown")})
        known_keys = sorted({str(r["cache_key"]) for r in runs if r.get("cache_key") not in (None, "", "unknown")})
        any_key_missing = any(r.get("cache_key") in (None, "", "unknown") for r in runs)
        return {
            "commits": commits,
            "cache_dirs": cache_dirs if cache_dirs else ["unknown"],
            "cache_keys": known_keys if (known_keys and not any_key_missing) else (known_keys + ["unknown"] if known_keys else ["unknown"]),
            "cache_prep": prep,
            "key_start": key_start,
            "hits_misses": [
                {
                    "run": r.get("run"),
                    "hits": r.get("cache_hits"),
                    "misses": r.get("cache_misses"),
                    "state": r.get("cache_state") or "unknown",
                }
                for r in runs
            ],
            "pipeline_journal": "unknown" if pj_missing else _format_pj_set(pj_pairs_set),
            "gpu_clock_mhz": mean_clock,
            "gpu_temp_c": mean_temp,
        }

    return {
        "status": status,
        "invalid_reasons": invalid_reasons,
        "warnings": warnings,
        "checks": checks,
        "warmup_mode": warmup_mode,
        "tested_settings": sorted(tested_set),
        "gpu_clock_warn_mhz": gpu_clock_warn_mhz,
        "gpu_temp_warn_c": gpu_temp_warn_c,
        "arms": {
            "A": summarize_arm(timed_a, prep_a, key_start_a, commits_a, pj_a, pj_missing_a, mean_clock_a, mean_temp_a),
            "B": summarize_arm(timed_b, prep_b, key_start_b, commits_b, pj_b, pj_missing_b, mean_clock_b, mean_temp_b),
        },
    }


def common_non_leaf_ancestors(collapsed_path):
    common = None
    with Path(collapsed_path).open("r", encoding="utf-8-sig") as handle:
        for line in handle:
            if line.startswith("#") or not line.strip():
                continue
            frames_text, _, _ = line.rpartition(" ")
            if not frames_text:
                continue
            frames = frames_text.split(";")
            if frames[0] == "[truncated]":
                continue
            ancestors = set(frames[:-1])
            common = ancestors if common is None else (common & ancestors)
    return common or set()


def symbolize_window_samples(symbolize_tool, after_path, before_path, libs_dirs, out_path):
    if not after_path or not before_path:
        return None
    after = Path(after_path)
    before = Path(before_path)
    if not after.is_file() or not before.is_file():
        return None
    tool = Path(symbolize_tool) if symbolize_tool else Path(__file__).resolve().with_name("symbolize_samples.py")
    if not tool.is_file():
        return {"error": f"symbolize_samples.py not found: {tool}"}
    cmd = [
        sys.executable,
        str(tool),
        str(after),
        "--since",
        str(before),
        "--require-matching-window",
        "--json",
        "--top",
        "200",
        "--out",
        str(out_path),
    ]
    seen_libs = set()
    for lib_dir in libs_dirs:
        if not lib_dir:
            continue
        lib_path = Path(lib_dir)
        norm = os.path.normcase(os.path.normpath(str(lib_path)))
        if norm not in seen_libs and lib_path.is_dir():
            seen_libs.add(norm)
            cmd.extend(["--libs", str(lib_path)])
    if not seen_libs:
        return {"error": "no valid --libs directories provided for symbolization"}
    proc = subprocess.run(cmd, capture_output=True, text=True, encoding="utf-8", errors="replace", check=False)
    if proc.returncode != 0:
        return {"error": proc.stderr.strip() or f"symbolize_samples.py exited {proc.returncode}"}
    try:
        payload = json.loads(proc.stdout)
    except json.JSONDecodeError as error:
        return {"error": f"invalid JSON from symbolize_samples.py: {error}"}
    common = common_non_leaf_ancestors(out_path) if Path(out_path).is_file() else set()
    inclusive_counts = {
        row["symbol"]: row["count"]
        for row in payload.get("inclusive", [])
        if row["symbol"] not in common
    }
    self_counts = {row["symbol"]: row["count"] for row in payload.get("self", [])}
    return {
        "samples": int(payload.get("samples", 0)),
        "inclusive": inclusive_counts,
        "self": self_counts,
        "common_ancestors": sorted(common),
    }


def compare_sampled_runs(
    sample_a,
    sample_b,
    *,
    symbolize_tool=None,
    libs_a=(),
    libs_b=(),
    flag_growth_ms=DEFAULT_SAMPLE_FLAG_MS,
    top=5,
):
    threads_report = {}
    for thread_name in SAMPLED_THREADS:
        win_a = (sample_a.get("sample_window") or {}).get(thread_name) if sample_a else None
        win_b = (sample_b.get("sample_window") or {}).get(thread_name) if sample_b else None
        parsed = {}
        error_reason = None
        for side, win, libs in (("a", win_a, libs_a), ("b", win_b, libs_b)):
            if not win:
                error_reason = f"missing {side.upper()} sampled flip window"
                break
            frames = win.get("window_frames")
            window_ms = win.get("window_ms")
            if not frames or frames <= 0 or window_ms is None or window_ms <= 0:
                error_reason = f"invalid {side.upper()} flip window bounds"
                break
            after_path = win.get("after")
            before_path = win.get("before")
            out_path = Path(after_path).with_name(f"{thread_name}.window.symbolized.collapsed.txt") if after_path else None
            res = symbolize_window_samples(symbolize_tool, after_path, before_path, libs, out_path)
            if res is None:
                error_reason = f"missing {side.upper()} before/after snapshot files"
                break
            if "error" in res:
                error_reason = f"{side.upper()}: {res['error']}"
                break
            if res["samples"] <= 0:
                error_reason = f"{side.upper()} window recorded 0 samples"
                break
            frame_ms = float(window_ms) / float(frames)
            ms_map = {
                symbol: (float(count) / float(res["samples"])) * frame_ms
                for symbol, count in res["inclusive"].items()
            }
            parsed[side] = {
                "samples": res["samples"],
                "before_flip": win.get("before_flip"),
                "after_flip": win.get("after_flip"),
                "frame_ms": round(frame_ms, 2),
                "ms_map": ms_map,
            }
        if error_reason is not None:
            threads_report[thread_name] = {"status": "unknown", "reason": error_reason}
            continue
        all_symbols = parsed["a"]["ms_map"].keys() | parsed["b"]["ms_map"].keys()
        all_rows = []
        for symbol in all_symbols:
            a_ms = parsed["a"]["ms_map"].get(symbol, 0.0)
            b_ms = parsed["b"]["ms_map"].get(symbol, 0.0)
            delta_ms = b_ms - a_ms
            all_rows.append({
                "symbol": symbol,
                "a_ms_per_frame": round(a_ms, 2),
                "b_ms_per_frame": round(b_ms, 2),
                "delta_ms_per_frame": round(delta_ms, 2),
                "flagged": delta_ms >= flag_growth_ms,
            })
        top_rows = sorted(
            all_rows,
            key=lambda row: (-max(row["a_ms_per_frame"], row["b_ms_per_frame"]), -abs(row["delta_ms_per_frame"]), row["symbol"]),
        )[:top]
        flagged_rows = sorted(
            [row for row in all_rows if row["flagged"]],
            key=lambda row: (-row["delta_ms_per_frame"], row["symbol"]),
        )
        threads_report[thread_name] = {
            "status": "ok",
            "a_samples": parsed["a"]["samples"],
            "b_samples": parsed["b"]["samples"],
            "a_window_flips": [parsed["a"]["before_flip"], parsed["a"]["after_flip"]],
            "b_window_flips": [parsed["b"]["before_flip"], parsed["b"]["after_flip"]],
            "a_frame_ms": parsed["a"]["frame_ms"],
            "b_frame_ms": parsed["b"]["frame_ms"],
            "top": top_rows,
            "flagged": flagged_rows,
        }
    return {
        "flag_growth_ms": flag_growth_ms,
        "note": "Sample counts include both running and waiting time over the measured flip window (excluding loading); sampled runs are excluded from timing results.",
        "threads": threads_report,
    }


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


def format_fairness_report(fairness):
    lines = [f"### Comparison Status: {fairness['status']}"]
    if fairness.get("invalid_reasons"):
        for reason in fairness["invalid_reasons"]:
            lines.append(f"- {md_cell(reason)}")
    if fairness.get("warnings"):
        lines.append("Warnings:")
        for warning in fairness["warnings"]:
            lines.append(f"- {md_cell(warning)}")
    lines.append("")
    lines.append("### Fairness Guard")
    if fairness.get("warmup_mode") == "separate":
        lines.append("Warmup mode: separate (--separate-warmup, per-arm snapshots)")
    else:
        lines.append("Warmup mode: shared snapshot (default)")
    lines.append("| Arm | Commit | Cache dir | Cache key | Cache prep | Cache hits/misses | Pipeline journal (pipelines/modules) | GPU clock | GPU temp |")
    lines.append("|---|---|---|---|---|---|---|---|---|")
    for arm_label in ("A", "B"):
        info = fairness["arms"][arm_label]
        commits = ", ".join(info["commits"])
        cdirs = ", ".join(info["cache_dirs"])
        ckeys = ", ".join(info["cache_keys"])
        prep = _format_cache_prep_cell(info.get("cache_prep"), info.get("key_start"))
        hm = ", ".join(
            f"{fmt_unknown(item['hits'])}/{fmt_unknown(item['misses'])} ({item['state']})"
            for item in info["hits_misses"]
        ) or "unknown"
        clock = fmt_unknown(info.get("gpu_clock_mhz"), " MHz")
        temp = fmt_unknown(info.get("gpu_temp_c"), " C")
        lines.append(
            f"| {arm_label} | {md_cell(commits)} | {md_cell(cdirs)} | {md_cell(ckeys)} | {md_cell(prep)} | "
            f"{md_cell(hm)} | {md_cell(info['pipeline_journal'])} | {md_cell(clock)} | {md_cell(temp)} |"
        )
    checks_text = ", ".join(f"{name}={state}" for name, state in fairness["checks"].items())
    lines.append(f"Checks: {checks_text}")
    return "\n".join(lines)


def format_sample_report(sample_report):
    flag_ms = sample_report["flag_growth_ms"]
    lines = [
        "### Sampled Profile (running + waiting time, excluded from timing results)",
        sample_report["note"],
    ]
    for thread_name in SAMPLED_THREADS:
        entry = sample_report["threads"].get(thread_name, {"status": "unknown", "reason": "missing"})
        lines.append("")
        lines.append(f"#### Thread: {thread_name}")
        if entry["status"] != "ok":
            lines.append(f"unknown ({md_cell(entry.get('reason') or 'missing data')})")
            continue
        lines.append(
            f"Window: A flips {entry['a_window_flips'][0]}..{entry['a_window_flips'][1]} "
            f"({entry['a_samples']} samples, {entry['a_frame_ms']:.1f} ms/f); "
            f"B flips {entry['b_window_flips'][0]}..{entry['b_window_flips'][1]} "
            f"({entry['b_samples']} samples, {entry['b_frame_ms']:.1f} ms/f)"
        )
        lines.append("| Function | A running+waiting ms/f | B running+waiting ms/f | Delta ms/f | Flag |")
        lines.append("|---|---:|---:|---:|---|")
        top_symbols = set()
        for row in entry["top"]:
            top_symbols.add(row["symbol"])
            flag = f"FLAG (>= +{flag_ms:.1f} ms)" if row["flagged"] else "-"
            lines.append(
                f"| {md_cell(row['symbol'])} | {row['a_ms_per_frame']:.2f} | {row['b_ms_per_frame']:.2f} | "
                f"{row['delta_ms_per_frame']:+.2f} | {flag} |"
            )
        extra_flagged = [row for row in entry["flagged"] if row["symbol"] not in top_symbols]
        if extra_flagged:
            details = ", ".join(f"{md_cell(row['symbol'])} ({row['delta_ms_per_frame']:+.2f} ms/f)" for row in extra_flagged)
            lines.append(f"Flagged growth outside top {len(entry['top'])} (>= +{flag_ms:.1f} ms/f): {details}")
    return "\n".join(lines)


def format_fixed_table(results, mode, *, fairness=None, sample_report=None):
    lines = []
    if fairness is not None:
        lines.append(format_fairness_report(fairness))
        lines.append("")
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
        if sample_report is not None:
            lines.append("")
            lines.append(format_sample_report(sample_report))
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
    if sample_report is not None:
        lines.append("")
        lines.append(format_sample_report(sample_report))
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
    is_sampled=False,
    sample_window_start=DEFAULT_SAMPLE_WINDOW_START,
    sample_window_end=DEFAULT_SAMPLE_WINDOW_END,
    metric_window=None,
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
    if is_sampled:
        settings["APS5_SAMPLE_WORKER"] = str(run_dir / "worker.txt")
        settings["APS5_SAMPLE_COMMITTER"] = str(run_dir / "committer.txt")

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
    gpu_rows = []
    nvidia_smi_available = shutil.which("nvidia-smi") is not None
    next_gpu_poll = 0.0
    sample_state = {
        name: {
            "collapsed": run_dir / f"{name}.collapsed.txt",
            "before": run_dir / f"{name}.before.collapsed.txt",
            "after": run_dir / f"{name}.after.collapsed.txt",
            "before_sig": None,
            "before_flip": None,
            "after_flip": None,
        }
        for name in SAMPLED_THREADS
    }
    sample_end_reached_at = None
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
                if is_sampled:
                    for state in sample_state.values():
                        cpath = state["collapsed"]
                        if state["before_sig"] is None and last_flip >= sample_window_start and cpath.is_file():
                            try:
                                st = cpath.stat()
                                if st.st_size > 0:
                                    shutil.copy2(cpath, state["before"])
                                    state["before_sig"] = (st.st_mtime_ns, st.st_size)
                                    state["before_flip"] = last_flip
                            except OSError:
                                pass
                        if last_flip >= sample_window_end and state["before_sig"] is not None and cpath.is_file():
                            try:
                                st = cpath.stat()
                                if (st.st_mtime_ns, st.st_size) != state["before_sig"]:
                                    shutil.copy2(cpath, state["after"])
                                    state["after_flip"] = last_flip
                            except OSError:
                                pass
                    if last_flip >= sample_window_end and sample_end_reached_at is None:
                        sample_end_reached_at = elapsed_s
                if nvidia_smi_available and elapsed_s >= next_gpu_poll:
                    sample_gpu = query_gpu_telemetry()
                    if sample_gpu is not None:
                        gpu_rows.append(
                            {
                                "seconds": round(elapsed_s, 1),
                                "flip": last_flip,
                                "clock_mhz": sample_gpu["clock_mhz"],
                                "temp_c": sample_gpu["temp_c"],
                            }
                        )
                    else:
                        nvidia_smi_available = False
                    next_gpu_poll = elapsed_s + GPU_POLL_INTERVAL_SECONDS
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
                    if is_sampled and stop.startswith("target flip ") and sample_end_reached_at is not None:
                        waiting_after = any(state["before_sig"] is not None and state["after_flip"] is None for state in sample_state.values())
                        if waiting_after and (elapsed_s - sample_end_reached_at) < SAMPLE_FLUSH_GRACE_SECONDS:
                            time.sleep(0.5)
                            continue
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
    cache_info = parse_shader_cache_info(run_dir / "err.log")
    pipeline_journal = parse_pipeline_journal(run_dir / "err.log")
    if cache_info["key"]:
        pipeline_journal_after = read_pipeline_journal_counts(Path(cache_dir) / cache_info["key"] / "pipelines.journal")
    else:
        pipeline_journal_after = {"pipelines": None, "modules": None}
    if pipeline_journal_after["pipelines"] is not None and pipeline_journal["pipelines"] is not None:
        pipelines_built = max(0, int(pipeline_journal_after["pipelines"]) - int(pipeline_journal["pipelines"]))
    else:
        pipelines_built = None
    if gpu_rows:
        with (run_dir / "gpu.csv").open("w", encoding="utf-8", newline="") as handle:
            writer = csv.writer(handle)
            writer.writerow(["Seconds", "Flip", "ClockMHz", "TempC"])
            for row in gpu_rows:
                writer.writerow([row["seconds"], row["flip"], row["clock_mhz"], row["temp_c"]])
    gpu_clock_mhz, gpu_temp_c = summarize_gpu_samples(gpu_rows, window_start=sample_window_start)
    env_settings = {k: v for k, v in sorted(settings.items()) if k.startswith(("APS5_", "ANYPS5_"))}
    menu_vals = [row["private_mib"] for row in mem_rows if row["flip"] >= 180]
    overall_peak = max((row["private_mib"] for row in mem_rows), default=None)
    min_head = min((row["commit_head"] for row in mem_rows), default=None)
    shot_count = sum(
        1 for item in shots_dir.iterdir() if item.is_file() and item.suffix.lower() in IMAGE_SUFFIXES
    )
    import_mib = int(settings["APS5_HOST_IMPORT_MIB"]) if settings.get("APS5_HOST_IMPORT_MIB", "").isdigit() else None
    vram_mib = int(settings["APS5_DEVICE_LOCAL_BUDGET_MIB"]) if settings.get("APS5_DEVICE_LOCAL_BUDGET_MIB", "").isdigit() else None

    ms_per_flip = {
        "180_200": span_ms_per_flip(flips_map, 180, 200),
        "200_240": span_ms_per_flip(flips_map, 200, 240),
        "240_300": span_ms_per_flip(flips_map, 240, 300),
    }
    extra_metric_text = ""
    if metric_window is not None:
        mw_start, mw_end = metric_window
        mw_key = f"{mw_start}_{mw_end}"
        ms_per_flip[mw_key] = span_ms_per_flip(flips_map, mw_start, mw_end)
        if mw_key not in ("180_200", "200_240", "240_300"):
            extra_metric_text = f", {mw_start}-{mw_end} {ms_per_flip[mw_key]}"
    result = {
        "run": run_dir.name,
        "run_dir": str(run_dir),
        "arm": arm,
        "commit": commit,
        "prs": list(prs or []),
        "cache_dir": str(cache_dir),
        "cache_key": cache_info["key"] or "unknown",
        "cache_format": cache_info["format"],
        "cache_state": infer_cache_state(hits, misses, is_warmup=is_warmup),
        "cache_hits": hits,
        "cache_misses": misses,
        "pipeline_journal": pipeline_journal,
        "pipeline_journal_after": pipeline_journal_after,
        "pipelines_built": pipelines_built,
        "env_settings": env_settings,
        "gpu_clock_mhz": gpu_clock_mhz,
        "gpu_temp_c": gpu_temp_c,
        "cap_mib": guard_mib,
        "import_limit_mib": import_mib,
        "vram_budget_mib": vram_mib,
        "ms_per_flip": ms_per_flip,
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
    if is_sampled:
        sample_window = {}
        for name, state in sample_state.items():
            before_flip = state["before_flip"]
            after_flip = state["after_flip"]
            window_frames = None
            window_ms = None
            if before_flip is not None and after_flip is not None and after_flip > before_flip:
                if before_flip in flips_map and after_flip in flips_map and flips_map[after_flip] > flips_map[before_flip]:
                    window_frames = after_flip - before_flip
                    window_ms = round((flips_map[after_flip] - flips_map[before_flip]) / 1000.0, 2)
            sample_window[name] = {
                "before": str(state["before"]) if state["before"].is_file() else None,
                "after": str(state["after"]) if state["after"].is_file() else None,
                "before_flip": before_flip,
                "after_flip": after_flip,
                "window_frames": window_frames,
                "window_ms": window_ms,
            }
        result["sample_window"] = sample_window

    summary_lines = [
        "restored: 0 differing, 0 extra",
        f"== {run_name}  arm={arm}  guard={guard_mib} MiB  import={import_mib} MiB  cache={result['cache_state']} ({hits}/{misses})",
        f"screenshots: {shot_count} (flips {result['shot_flips_captured']}, minimized {iconic_restores})",
        f"free commit before {free_before} MiB, peak private {overall_peak} MiB, headroom {result['headroom_mib']} MiB, lowest COMMIT_HEAD {min_head} MiB",
        f"last flip {result['last_flip']}, stopped by {stop_reason}, exit {exit_code}, {round(elapsed_s)} s",
        f"ms per flip: 180-200 {result['ms_per_flip']['180_200']}, 200-240 {result['ms_per_flip']['200_240']}, 240-300 {result['ms_per_flip']['240_300']}{extra_metric_text}",
        f"commit: {fmt_unknown(commit)}",
        f"cache dir: {cache_dir}; cache key: {fmt_unknown(result['cache_key'])}",
        f"pipeline journal: pipelines={fmt_unknown(pipeline_journal['pipelines'])}, modules={fmt_unknown(pipeline_journal['modules'])}",
        f"gpu telemetry: clock={fmt_unknown(gpu_clock_mhz, ' MHz')}, temp={fmt_unknown(gpu_temp_c, ' C')}",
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
    parser.add_argument("--commit-b", help="Optional commit SHA for arm B (auto-detected from --src-b if given)")
    parser.add_argument("--tested-setting", action="append", default=[], help="APS5_*/ANYPS5_* setting intentionally varied between arms")
    parser.add_argument("--cache-start-a", help="Explicit cache start state or known preparation name for arm A ('empty', 'unknown', folder path, or matching preparation name)")
    parser.add_argument("--cache-start-b", help="Explicit cache start state or known preparation name for arm B ('empty', 'unknown', folder path, or matching preparation name)")
    parser.add_argument("--min-free-disk-mib", type=int, default=DEFAULT_MIN_FREE_DISK_MIB, help="Minimum free disk space in MiB to keep available beyond cache copy size (default 1024)")
    parser.add_argument("--gpu-clock-warn-mhz", type=float, default=DEFAULT_GPU_CLOCK_WARN_MHZ, help="Warn when mean GPU clock differs between arms by at least this many MHz (default 45)")
    parser.add_argument("--gpu-temp-warn-c", type=float, default=DEFAULT_GPU_TEMP_WARN_C, help="Warn when mean GPU temperature differs between arms by at least this many C (default 8)")
    parser.add_argument("--sample-runs", action="store_true", help="Run one extra sampled run per arm after timed runs (excluded from timing results)")
    parser.add_argument("--sample-window-start", type=int, default=DEFAULT_SAMPLE_WINDOW_START, help="Flip number where the sampled measurement window starts (default 180)")
    parser.add_argument("--sample-window-end", type=int, default=DEFAULT_SAMPLE_WINDOW_END, help="Flip number where the sampled measurement window ends (default 300)")
    parser.add_argument("--sample-flag-ms", type=float, default=DEFAULT_SAMPLE_FLAG_MS, help="Flag sampled functions that grew by at least this many ms/frame (default 5)")
    parser.add_argument("--symbolize-tool", help="Optional path to tools/symbolize_samples.py")
    parser.add_argument("--prs", default="none", help="Comma-separated PR numbers included, or none")
    parser.add_argument("--repeats", type=int, default=2, help="Number of alternating A/B pairs (default 2)")
    parser.add_argument("--only-a", action="store_true", help="Run arm A only (useful for single-build smoke tests)")
    parser.add_argument("--no-warmup", action="store_true", help="Skip automatic shader cache warmup pass")
    parser.add_argument("--separate-warmup", action="store_true", help="Warm each arm in its own copy of the starting cache with its own settings and keep separate per-arm snapshots (default: share one snapshot when both arms have the same cache key)")
    parser.add_argument("--guard-mib", type=int, default=24576, help="Memory guard limit in MiB (default 24576 = 24 GB)")
    parser.add_argument("--stop-before-guard-mib", type=int, default=1024, help="Headroom MiB before guard to stop cleanly in import-sweep mode (default 1024)")
    parser.add_argument("--import-limits-gb", default="5,6,8", help="Comma-separated host-import limits in GB for import-sweep mode (default 5,6,8)")
    parser.add_argument("--target-flip", type=int, default=305, help="Target flip number to stop at (default 305)")
    parser.add_argument("--metric-window", help="Optional extra flip span START:END (e.g. 305:420) added to ms_per_flip")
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
        if args.gpu_clock_warn_mhz <= 0:
            raise ValueError("--gpu-clock-warn-mhz must be > 0")
        if args.gpu_temp_warn_c <= 0:
            raise ValueError("--gpu-temp-warn-c must be > 0")
        if args.min_free_disk_mib < 0:
            raise ValueError("--min-free-disk-mib must be >= 0")
        if args.separate_warmup and args.no_warmup:
            raise ValueError("--separate-warmup cannot be combined with --no-warmup")
        if args.sample_flag_ms <= 0:
            raise ValueError("--sample-flag-ms must be > 0")
        if args.sample_window_start < 0:
            raise ValueError("--sample-window-start must be >= 0")
        if args.sample_window_end <= args.sample_window_start:
            raise ValueError("--sample-window-end must be > --sample-window-start")
        shot_flips = parse_int_csv(args.shot_flips, "--shot-flips", minimum=1)
        if args.target_flip > 0 and max(shot_flips) > args.target_flip:
            raise ValueError(f"--shot-flips max ({max(shot_flips)}) exceeds --target-flip ({args.target_flip})")
        import_limits_gb = parse_int_csv(args.import_limits_gb, "--import-limits-gb", minimum=1)
        env_common = parse_kv_list(args.env_common)
        env_a = parse_kv_list(args.env_a)
        env_b = parse_kv_list(args.env_b)
        metric_window = parse_metric_window(args.metric_window) if args.metric_window else None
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
    if args.commit_b:
        commit_b = args.commit_b
    elif args.src_b:
        commit_b = detect_git_commit(args.src_b)
    elif Path(driver_b) == Path(args.driver_a):
        commit_b = commit
    else:
        commit_b = "unknown"
    soft_limit = args.guard_mib - args.stop_before_guard_mib if args.mode == "import-sweep" and args.stop_before_guard_mib > 0 else None
    results = []

    warmup_mode = "separate" if args.separate_warmup else "shared"
    start_a = inspect_cache_start(args.cache_dir_a, args.cache_start_a)
    start_b = inspect_cache_start(cache_b, args.cache_start_b)
    cache_prep = {
        "A": {**start_a, "warmups": [], "warmup_mode": warmup_mode},
        "B": {**start_b, "warmups": [], "warmup_mode": warmup_mode},
    }

    is_ab = args.mode == "ab" and not args.only_a
    protected_originals = {Path(p).resolve() for p in (args.cache_dir_a, cache_b) if p}
    min_free_bytes = args.min_free_disk_mib * 1024 * 1024
    size_a = directory_size_bytes(args.cache_dir_a)
    size_b = directory_size_bytes(cache_b) if is_ab else 0
    upfront_bytes = (size_a + size_b + max(size_a, size_b)) if is_ab else (size_a * 2)
    work_root = None
    fairness = None
    sample_report = None

    try:
        check_free_disk_space(
            args.out_root,
            upfront_bytes,
            min_free_bytes=min_free_bytes,
            label="cache snapshots and per-run copy",
        )
        work_root = create_tool_cache_work_root(args.out_root, args.name, protected_originals)
        snapshot_for = {}
        snapshot_id_for = {}
        separate_b_warmup = is_ab and (
            args.separate_warmup
            or Path(driver_b) != Path(args.driver_a)
            or Path(cache_b) != Path(args.cache_dir_a)
            or env_a != env_b
        )

        if not args.no_warmup:
            snap_a = copy_cache_tree(
                args.cache_dir_a,
                work_root / "snapshot-a",
                min_free_bytes=min_free_bytes,
                label="arm A warmup snapshot",
            )
            warmup_targets = [("A", args.driver_a, args.cache_dir_a, snap_a, {**env_common, **env_a}, commit)]
            snap_b = None
            if separate_b_warmup:
                snap_b = copy_cache_tree(
                    cache_b,
                    work_root / "snapshot-b",
                    min_free_bytes=min_free_bytes,
                    label="arm B warmup snapshot",
                )
                warmup_targets.append(("B", driver_b, cache_b, snap_b, {**env_common, **env_b}, commit_b))

            warmup_keys = {}
            for label, drv, orig_cdir, snap_dir, wenv, wcommit in warmup_targets:
                print(f"[warmup] Warming shader cache for arm {label} in {orig_cdir} (snapshot copy) before timed runs...", flush=True)
                warm_res = execute_single_run(
                    run_name=f"{args.name}-warmup-{label.lower()}",
                    arm="warmup",
                    commit=wcommit,
                    prs=prs,
                    game_dir=args.game_dir,
                    libs_backup=args.libs_backup,
                    base_libs=args.base_libs,
                    driver_path=drv,
                    runtime_dir=args.runtime_dir,
                    cache_dir=snap_dir,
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
                warm_res["cache_run_dir"] = str(snap_dir)
                warm_res["cache_dir"] = str(orig_cdir)
                warmup_keys[label] = warm_res.get("cache_key")
                warmup_record = {
                    "run": warm_res["run"],
                    "target_flip": args.target_flip,
                    "settings": warm_res.get("env_settings") if isinstance(warm_res.get("env_settings"), dict) else dict(wenv),
                    "cache_hits": warm_res.get("cache_hits"),
                    "cache_misses": warm_res.get("cache_misses"),
                    "cache_key": warm_res.get("cache_key"),
                    "pipeline_journal": warm_res.get("pipeline_journal"),
                }
                cache_prep[label]["warmups"].append(warmup_record)
                record_arm_key_start(cache_prep[label], warm_res.get("cache_key"), warm_res.get("pipeline_journal"))
                if not separate_b_warmup and label == "A" and is_ab:
                    cache_prep["B"]["warmups"].append(warmup_record)
                    record_arm_key_start(cache_prep["B"], warm_res.get("cache_key"), warm_res.get("pipeline_journal"))
                log_run_via_tool1(args.log_tool, args.log, warm_res)
                print(f"[warmup] Done arm {label}: cache={warm_res['cache_state']} ({warm_res['cache_hits']}/{warm_res['cache_misses']}), last_flip={warm_res['last_flip']}", flush=True)

            if separate_b_warmup:
                key_a = warmup_keys.get("A")
                key_b = warmup_keys.get("B")
                if not args.separate_warmup and key_a not in (None, "", "unknown") and key_a == key_b:
                    snapshot_for["A"] = snap_a
                    snapshot_for["B"] = snap_a
                    snapshot_id_for["A"] = "snapshot-shared"
                    snapshot_id_for["B"] = "snapshot-shared"
                    remove_tool_cache_dir(snap_b, work_root, protected_originals)
                else:
                    snapshot_for["A"] = snap_a
                    snapshot_for["B"] = snap_b
                    snapshot_id_for["A"] = "snapshot-a"
                    snapshot_id_for["B"] = "snapshot-b"
            else:
                snapshot_for["A"] = snap_a
                snapshot_id_for["A"] = "snapshot-shared" if is_ab else "snapshot-a"
                if is_ab:
                    snapshot_for["B"] = snap_a
                    snapshot_id_for["B"] = "snapshot-shared"
        else:
            snap_a = copy_cache_tree(
                args.cache_dir_a,
                work_root / "snapshot-a",
                min_free_bytes=min_free_bytes,
                label="arm A cache snapshot",
            )
            if is_ab:
                if Path(cache_b).resolve() == Path(args.cache_dir_a).resolve():
                    snapshot_for["A"] = snap_a
                    snapshot_for["B"] = snap_a
                    snapshot_id_for["A"] = "snapshot-shared"
                    snapshot_id_for["B"] = "snapshot-shared"
                else:
                    snap_b = copy_cache_tree(
                        cache_b,
                        work_root / "snapshot-b",
                        min_free_bytes=min_free_bytes,
                        label="arm B cache snapshot",
                    )
                    snapshot_for["A"] = snap_a
                    snapshot_for["B"] = snap_b
                    snapshot_id_for["A"] = "snapshot-a"
                    snapshot_id_for["B"] = "snapshot-b"
            else:
                snapshot_for["A"] = snap_a
                snapshot_id_for["A"] = "snapshot-a"

        cache_prep["A"]["snapshot_id"] = snapshot_id_for["A"]
        if is_ab:
            cache_prep["B"]["snapshot_id"] = snapshot_id_for["B"]

        schedule = build_schedule(args.mode, args.repeats, only_a=args.only_a, import_limits_gb=import_limits_gb)
        for step in schedule:
            variant = step["variant"]
            arm = step["arm"]
            drv = args.driver_a if variant == "A" else driver_b
            orig_cdir = args.cache_dir_a if variant == "A" else cache_b
            snap_src = snapshot_for[variant]
            run_commit = commit if variant == "A" else commit_b
            run_env = {**env_common, **(env_a if variant == "A" else env_b)}
            if step["import_mib"] is not None:
                run_env["APS5_HOST_IMPORT_MIB"] = str(step["import_mib"])
            run_label = f"{args.name}-{arm.lower()}-{step['index']}"
            safe_run_label = re.sub(r"[^A-Za-z0-9._-]+", "_", run_label).strip("_") or f"run-{step['index']}"
            run_copy_dir = work_root / f"run-{safe_run_label}"
            copy_cache_tree(
                snap_src,
                run_copy_dir,
                min_free_bytes=min_free_bytes,
                label=f"timed run {run_label}",
            )
            print(f"[run] Starting {run_label} (arm={arm}, target_flip={args.target_flip}, shot_flips={shot_flips})...", flush=True)
            try:
                res = execute_single_run(
                    run_name=run_label,
                    arm=arm,
                    commit=run_commit,
                    prs=prs,
                    game_dir=args.game_dir,
                    libs_backup=args.libs_backup,
                    base_libs=args.base_libs,
                    driver_path=drv,
                    runtime_dir=args.runtime_dir,
                    cache_dir=run_copy_dir,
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
                    **({"metric_window": metric_window} if metric_window is not None else {}),
                )
                run_key = res.get("cache_key")
                if run_key not in (None, "", "unknown"):
                    before_scan = _scan_pipeline_journal(snap_src / run_key / "pipelines.journal")
                    after_scan = _scan_pipeline_journal(run_copy_dir / run_key / "pipelines.journal")
                    if after_scan is not None:
                        after_p_hashes, after_m_ids = after_scan
                        res["pipeline_journal_after"] = {
                            "pipelines": len(after_p_hashes),
                            "modules": len(after_m_ids),
                        }
                        if before_scan is not None:
                            new_hashes = sorted(after_p_hashes - before_scan[0])
                            res["pipelines_built"] = len(new_hashes)
                            res["built_pipeline_hashes"] = new_hashes
                        else:
                            loaded_p = (res.get("pipeline_journal") or {}).get("pipelines")
                            if loaded_p is not None:
                                res["pipelines_built"] = max(0, len(after_p_hashes) - int(loaded_p))
            finally:
                remove_tool_cache_dir(run_copy_dir, work_root, protected_originals)
            res["cache_run_dir"] = str(run_copy_dir)
            res["cache_dir"] = str(orig_cdir)
            res["cache_snapshot_id"] = snapshot_id_for[variant]
            if variant in cache_prep and cache_prep[variant].get("key_start") is None:
                record_arm_key_start(cache_prep[variant], res.get("cache_key"), res.get("pipeline_journal"))
            log_run_via_tool1(args.log_tool, args.log, res)
            results.append(res)

        if is_ab:
            if args.separate_warmup:
                tested_settings = set(args.tested_setting)
            elif args.tested_setting:
                tested_settings = set(args.tested_setting)
            elif Path(driver_b) == Path(args.driver_a) and env_a != env_b:
                tested_settings = {k for k in (env_a.keys() | env_b.keys()) if env_a.get(k) != env_b.get(k)}
            else:
                tested_settings = set()
            fairness = evaluate_fairness(
                results,
                tested_settings=tested_settings,
                cache_prep=cache_prep,
                separate_warmup=args.separate_warmup,
                gpu_clock_warn_mhz=args.gpu_clock_warn_mhz,
                gpu_temp_warn_c=args.gpu_temp_warn_c,
            )

        if args.sample_runs:
            sample_target_flip = max(args.target_flip, args.sample_window_end)
            sampled_runs = {}
            sample_arms = [("A", args.driver_a, args.cache_dir_a, {**env_common, **env_a}, commit)]
            if is_ab:
                sample_arms.append(("B", driver_b, cache_b, {**env_common, **env_b}, commit_b))
            for label, drv, orig_cdir, senv, scommit in sample_arms:
                snap_src = snapshot_for[label]
                sample_copy_dir = work_root / f"sample-{label.lower()}"
                copy_cache_tree(
                    snap_src,
                    sample_copy_dir,
                    min_free_bytes=min_free_bytes,
                    label=f"sampled run {label}",
                )
                print(f"[sample] Running sampled profile for arm {label} (excluded from timing results)...", flush=True)
                try:
                    sampled_res = execute_single_run(
                        run_name=f"{args.name}-sample-{label.lower()}",
                        arm=f"sample-{label}",
                        commit=scommit,
                        prs=prs,
                        game_dir=args.game_dir,
                        libs_backup=args.libs_backup,
                        base_libs=args.base_libs,
                        driver_path=drv,
                        runtime_dir=args.runtime_dir,
                        cache_dir=sample_copy_dir,
                        out_root=args.out_root,
                        lock_file=args.lock_file,
                        guard_mib=args.guard_mib,
                        soft_limit_mib=soft_limit,
                        target_flip=sample_target_flip,
                        max_seconds=args.seconds,
                        shot_flips=(),
                        extra_env=senv,
                        lock_wait_minutes=args.lock_wait_minutes,
                        is_warmup=False,
                        is_sampled=True,
                        sample_window_start=args.sample_window_start,
                        sample_window_end=args.sample_window_end,
                        note=f"sampled run ({label}, excluded from timing results)",
                    )
                finally:
                    remove_tool_cache_dir(sample_copy_dir, work_root, protected_originals)
                sampled_res["cache_run_dir"] = str(sample_copy_dir)
                sampled_res["cache_dir"] = str(orig_cdir)
                sampled_res["cache_snapshot_id"] = snapshot_id_for[label]
                sampled_runs[label] = sampled_res
            if "A" in sampled_runs and "B" in sampled_runs:
                libs_a = [args.base_libs, str(Path(args.driver_a).parent), args.runtime_dir]
                libs_b = [args.base_libs, str(Path(driver_b).parent), args.runtime_dir]
                sample_report = compare_sampled_runs(
                    sampled_runs["A"],
                    sampled_runs["B"],
                    symbolize_tool=args.symbolize_tool,
                    libs_a=libs_a,
                    libs_b=libs_b,
                    flag_growth_ms=args.sample_flag_ms,
                )
    except InsufficientDiskSpaceError as error:
        print(f"error: {error}", file=sys.stderr)
        return 1
    finally:
        if work_root is not None:
            remove_tool_cache_dir(work_root, work_root, protected_originals)

    table = format_fixed_table(results, args.mode, fairness=fairness, sample_report=sample_report)
    print("\n" + table)
    if args.json_out:
        payload = (
            {"runs": results, "cache_prep": cache_prep, "fairness": fairness, "sample_report": sample_report}
            if fairness is not None or sample_report is not None
            else results
        )
        Path(args.json_out).write_text(json.dumps(payload, indent=2, ensure_ascii=True) + "\n", encoding="utf-8")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
