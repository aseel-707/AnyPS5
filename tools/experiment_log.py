import argparse
import csv
import datetime
import json
import math
import re
import subprocess
import sys
from pathlib import Path


SHADER_CACHE_TOTALS_RE = re.compile(r"\(totals:\s*(\d+)\s+hits,\s*(\d+)\s+misses")
STOP_RE = re.compile(r"stopped by ([^,\r\n]+)")
EXIT_DURATION_RE = re.compile(r"exit\s+(-?\d+),\s*(\d+(?:\.\d+)?)\s*s")
LIMIT_MIB_RE = re.compile(r"(?:limit|guard)\s*=\s*(\d+)\s*MiB", re.IGNORECASE)
LOCAL_PATH_RE = re.compile(r"(?:[A-Za-z]:\\[^\s|,;)\]]+|/(?:Users|home)/[^\s|,;)\]]+)")
IMAGE_SUFFIXES = (".png", ".bmp", ".jpg", ".jpeg")


def parse_optional_float(value, name):
    if value is None:
        return None
    parsed = float(value)
    if not math.isfinite(parsed) or parsed < 0:
        raise ValueError(f"{name} must be a finite non-negative number")
    return round(parsed, 2)


def parse_optional_int(value, name):
    if value is None:
        return None
    parsed = int(value)
    if parsed < 0:
        raise ValueError(f"{name} must be a non-negative integer")
    return parsed


def parse_prs(raw):
    if not raw:
        return []
    text = raw.strip()
    if not text or text.lower() == "none":
        return []
    items = []
    for part in text.split(","):
        token = part.strip().lstrip("#")
        if not token:
            continue
        items.append(f"#{token}" if token.isdigit() else token)
    return list(dict.fromkeys(items))


def infer_cache_state(cache_state, hits, misses):
    if cache_state in ("cold", "warm", "unknown"):
        return cache_state
    if hits is not None and misses is not None:
        if hits == 0 and misses > 0:
            return "cold"
        if hits > 0 and hits >= misses:
            return "warm"
        if misses > hits:
            return "cold"
    return "unknown"


def detect_git_commit(repo_path):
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


def parse_metric_pairs(pairs):
    metrics = {}
    for item in pairs or []:
        if "=" not in item:
            raise ValueError(f"metric must be key=value, got {item!r}")
        key, raw_value = item.split("=", 1)
        key = key.strip()
        if not key:
            raise ValueError("metric key must not be empty")
        raw_value = raw_value.strip()
        try:
            numeric = float(raw_value)
        except ValueError:
            metrics[key] = raw_value
            continue
        if not math.isfinite(numeric):
            raise ValueError(f"metric {key!r} must be finite")
        metrics[key] = int(numeric) if raw_value.lstrip("+-").isdigit() else round(numeric, 4)
    return metrics


def build_record(
    *,
    run,
    commit,
    prs=None,
    arm=None,
    cache_state="auto",
    cache_hits=None,
    cache_misses=None,
    cap_mib=None,
    import_limit_mib=None,
    vram_budget_mib=None,
    ms_180_200=None,
    ms_200_240=None,
    ms_240_300=None,
    peak_100=None,
    peak_150=None,
    peak_200=None,
    peak_300=None,
    peak_menu=None,
    peak_overall=None,
    min_commit_head_mib=None,
    last_flip=None,
    seconds=None,
    shots=None,
    stop=None,
    note=None,
    metrics=None,
    timestamp=None,
):
    if not run or not str(run).strip():
        raise ValueError("run name must not be empty")
    if not commit or not str(commit).strip():
        raise ValueError("commit SHA must not be empty")
    hits = parse_optional_int(cache_hits, "cache_hits")
    misses = parse_optional_int(cache_misses, "cache_misses")
    cap = parse_optional_int(cap_mib, "cap_mib")
    p100 = parse_optional_int(peak_100, "peak_100")
    p150 = parse_optional_int(peak_150, "peak_150")
    p200 = parse_optional_int(peak_200, "peak_200")
    p300 = parse_optional_int(peak_300, "peak_300")
    pmenu = parse_optional_int(peak_menu, "peak_menu")
    peak_all = parse_optional_int(peak_overall, "peak_overall")
    if peak_all is None:
        present_peaks = [p for p in (p100, p150, p200, p300, pmenu) if p is not None]
        if present_peaks:
            peak_all = max(present_peaks)
    headroom = cap - peak_all if cap is not None and peak_all is not None else None
    ts = timestamp or datetime.datetime.now(datetime.timezone.utc).strftime("%Y-%m-%dT%H:%M:%SZ")
    record = {
        "ts": ts,
        "run": str(run).strip(),
        "arm": str(arm).strip() if arm else None,
        "commit": str(commit).strip(),
        "prs": list(prs or []),
        "cache_state": infer_cache_state(cache_state, hits, misses),
        "cache_hits": hits,
        "cache_misses": misses,
        "cap_mib": cap,
        "import_limit_mib": parse_optional_int(import_limit_mib, "import_limit_mib"),
        "vram_budget_mib": parse_optional_int(vram_budget_mib, "vram_budget_mib"),
        "ms_per_flip": {
            "180_200": parse_optional_float(ms_180_200, "ms_180_200"),
            "200_240": parse_optional_float(ms_200_240, "ms_200_240"),
            "240_300": parse_optional_float(ms_240_300, "ms_240_300"),
        },
        "peak_mib": {
            "100": p100,
            "150": p150,
            "200": p200,
            "300": p300,
            "menu": pmenu,
            "overall": peak_all,
        },
        "headroom_mib": headroom,
        "min_commit_head_mib": parse_optional_int(min_commit_head_mib, "min_commit_head_mib"),
        "last_flip": parse_optional_int(last_flip, "last_flip"),
        "seconds": parse_optional_float(seconds, "seconds"),
        "shots": parse_optional_int(shots, "shots"),
        "stop": str(stop).strip() if stop else None,
        "note": str(note).strip() if note else None,
    }
    if metrics:
        record["metrics"] = dict(metrics)
    return record


def append_record(log_path, record):
    target = Path(log_path)
    target.parent.mkdir(parents=True, exist_ok=True)
    line = json.dumps(record, separators=(",", ":"), ensure_ascii=True) + "\n"
    with target.open("a", encoding="utf-8", newline="\n") as handle:
        handle.write(line)
        handle.flush()
    return record


def read_records(log_path):
    target = Path(log_path)
    if not target.exists():
        return []
    records = []
    with target.open("r", encoding="utf-8-sig") as handle:
        for line_number, raw in enumerate(handle, 1):
            stripped = raw.strip()
            if not stripped:
                continue
            try:
                entry = json.loads(stripped)
            except json.JSONDecodeError as error:
                raise ValueError(f"{target}:{line_number}: invalid JSON ({error})") from error
            if not isinstance(entry, dict):
                raise ValueError(f"{target}:{line_number}: expected a JSON object")
            records.append(entry)
    return records


def parse_videoout_flips(videoout_path):
    flips = {}
    if not videoout_path.is_file():
        return flips
    with videoout_path.open("r", encoding="utf-8", errors="replace") as handle:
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


def parse_memory_csv(memory_path):
    rows = []
    if not memory_path.is_file():
        return rows
    with memory_path.open("r", encoding="utf-8-sig", errors="replace", newline="") as handle:
        reader = csv.DictReader(handle)
        for row in reader:
            try:
                rows.append(
                    {
                        "seconds": float(row["Seconds"]),
                        "flip": int(row["Flip"]),
                        "private_mib": int(round(float(row["PrivateMiB"]))),
                        "commit_head": int(round(float(row["CommitHead"]))),
                    }
                )
            except (KeyError, TypeError, ValueError):
                continue
    return rows


def peak_up_to_flip(rows, target_flip):
    if not rows:
        return None
    if not any(row["flip"] >= target_flip for row in rows):
        return None
    candidates = [row["private_mib"] for row in rows if row["flip"] <= target_flip]
    if not candidates:
        candidates = [row["private_mib"] for row in rows if row["flip"] >= target_flip][:1]
    return max(candidates) if candidates else None


def parse_shader_cache_totals(err_log_path):
    if not err_log_path.is_file():
        return None, None
    hits = None
    misses = None
    with err_log_path.open("r", encoding="utf-8", errors="replace") as handle:
        for line in handle:
            match = SHADER_CACHE_TOTALS_RE.search(line)
            if match:
                hits = int(match.group(1))
                misses = int(match.group(2))
    return hits, misses


def read_text_auto(path):
    raw = path.read_bytes()
    if raw.startswith((b"\xff\xfe", b"\xfe\xff")):
        return raw.decode("utf-16", errors="replace")
    return raw.decode("utf-8-sig", errors="replace")


def parse_settings(settings_path):
    values = {}
    if not settings_path.is_file():
        return values
    for raw in read_text_auto(settings_path).splitlines():
        line = raw.strip()
        if "=" not in line:
            continue
        key, val = line.split("=", 1)
        values[key.strip()] = val.strip()
    return values


def parse_result_metadata(result_path):
    stop = None
    seconds = None
    cap_mib = None
    if not result_path.is_file():
        return stop, seconds, cap_mib
    text = read_text_auto(result_path)
    stop_match = STOP_RE.search(text)
    if stop_match:
        stop = stop_match.group(1).strip()
    dur_match = EXIT_DURATION_RE.search(text)
    if dur_match:
        seconds = float(dur_match.group(2))
    cap_match = LIMIT_MIB_RE.search(text)
    if cap_match:
        cap_mib = int(cap_match.group(1))
    return stop, seconds, cap_mib


def parse_run_directory(run_dir, *, run_name=None, commit="unknown", prs=None, arm=None, cache_state="auto", note=None):
    folder = Path(run_dir)
    if not folder.is_dir():
        raise ValueError(f"run directory does not exist: {folder}")
    flips = parse_videoout_flips(folder / "videoout.jsonl")
    mem_rows = parse_memory_csv(folder / "memory.csv")
    hits, misses = parse_shader_cache_totals(folder / "err.log")
    settings = parse_settings(folder / "settings.txt")
    stop, seconds, result_cap = parse_result_metadata(folder / "result.txt")
    if seconds is None and mem_rows:
        seconds = mem_rows[-1]["seconds"]
    shots_dir = folder / "shots"
    shots = (
        sum(1 for item in shots_dir.iterdir() if item.is_file() and item.suffix.lower() in IMAGE_SUFFIXES)
        if shots_dir.is_dir()
        else 0
    )
    menu_rows = [row["private_mib"] for row in mem_rows if row["flip"] >= 180]
    last_flip = max(flips.keys()) if flips else (max((row["flip"] for row in mem_rows), default=None))
    cap_raw = settings.get("limit_mib")
    cap_mib = int(cap_raw) if cap_raw and cap_raw.isdigit() else result_cap
    import_raw = settings.get("APS5_HOST_IMPORT_MIB")
    vram_raw = settings.get("APS5_DEVICE_LOCAL_BUDGET_MIB")
    return build_record(
        run=run_name or folder.name,
        arm=arm,
        commit=commit,
        prs=prs,
        cache_state=cache_state,
        cache_hits=hits,
        cache_misses=misses,
        cap_mib=cap_mib,
        import_limit_mib=int(import_raw) if import_raw and import_raw.isdigit() else None,
        vram_budget_mib=int(vram_raw) if vram_raw and vram_raw.isdigit() else None,
        ms_180_200=span_ms_per_flip(flips, 180, 200),
        ms_200_240=span_ms_per_flip(flips, 200, 240),
        ms_240_300=span_ms_per_flip(flips, 240, 300),
        peak_100=peak_up_to_flip(mem_rows, 100),
        peak_150=peak_up_to_flip(mem_rows, 150),
        peak_200=peak_up_to_flip(mem_rows, 200),
        peak_300=peak_up_to_flip(mem_rows, 300),
        peak_menu=max(menu_rows) if menu_rows else None,
        peak_overall=max((row["private_mib"] for row in mem_rows), default=None),
        min_commit_head_mib=min((row["commit_head"] for row in mem_rows), default=None),
        last_flip=last_flip,
        seconds=seconds,
        shots=shots,
        stop=stop,
        note=note,
    )


def format_opt(value, suffix=""):
    if value is None:
        return "-"
    return f"{value}{suffix}"


def sanitize_markdown_cell(value):
    text = LOCAL_PATH_RE.sub("<local-path>", str(value))
    text = text.replace("\r\n", " ").replace("\r", " ").replace("\n", " ")
    return text.replace("|", "/")


def format_markdown_summary(records):
    headers = [
        "Run",
        "Commit",
        "PRs",
        "Cache",
        "Cap/Imp MiB",
        "180-200",
        "200-240",
        "240-300",
        "Peak MiB (100/150/200/300/menu)",
        "Headroom",
        "Shots",
        "Stop",
    ]
    lines = [
        "| " + " | ".join(headers) + " |",
        "|---|---|---|---|---|---:|---:|---:|---|---:|---:|---|",
    ]
    for rec in records:
        run_label = rec.get("run", "-")
        if rec.get("arm"):
            run_label = f"{run_label} ({rec['arm']})"
        prs = ", ".join(rec.get("prs") or []) or "none"
        state = rec.get("cache_state", "unknown")
        hits = rec.get("cache_hits")
        misses = rec.get("cache_misses")
        cache_col = f"{state} ({hits}/{misses})" if hits is not None and misses is not None else state
        cap_imp = f"{format_opt(rec.get('cap_mib'))}/{format_opt(rec.get('import_limit_mib'))}"
        ms = rec.get("ms_per_flip") or {}
        peak = rec.get("peak_mib") or {}
        peak_str = "/".join(format_opt(peak.get(k)) for k in ("100", "150", "200", "300", "menu"))
        headroom = format_opt(rec.get("headroom_mib"), " MiB")
        row = [
            run_label,
            f"`{rec.get('commit', '-')}`",
            prs,
            cache_col,
            cap_imp,
            format_opt(ms.get("180_200")),
            format_opt(ms.get("200_240")),
            format_opt(ms.get("240_300")),
            peak_str,
            headroom,
            format_opt(rec.get("shots")),
            rec.get("stop") or "-",
        ]
        lines.append("| " + " | ".join(sanitize_markdown_cell(cell) for cell in row) + " |")
    return "\n".join(lines)


def build_parser():
    parser = argparse.ArgumentParser(description="Append and summarize local AnyPS5 experiment runs.")
    sub = parser.add_subparsers(dest="command", required=True)

    ap = sub.add_parser("append", help="Append one experiment record line to a local JSONL file.")
    ap.add_argument("--log", required=True, help="Path to local JSONL log file")
    ap.add_argument("--run", required=True, help="Run label")
    ap.add_argument("--arm", help="Arm label (e.g. A, B, warmup)")
    ap.add_argument("--commit", help="Commit SHA (or detect from --repo)")
    ap.add_argument("--repo", help="Git repo path used to detect HEAD SHA if --commit is omitted")
    ap.add_argument("--prs", default="none", help="Comma-separated PR numbers included, or none")
    ap.add_argument("--cache-state", choices=("auto", "cold", "warm", "unknown"), default="auto")
    ap.add_argument("--cache-hits", type=int)
    ap.add_argument("--cache-misses", type=int)
    ap.add_argument("--cap-mib", type=int)
    ap.add_argument("--import-limit-mib", type=int)
    ap.add_argument("--vram-budget-mib", type=int)
    ap.add_argument("--ms-180-200", type=float)
    ap.add_argument("--ms-200-240", type=float)
    ap.add_argument("--ms-240-300", type=float)
    ap.add_argument("--peak-100", type=int)
    ap.add_argument("--peak-150", type=int)
    ap.add_argument("--peak-200", type=int)
    ap.add_argument("--peak-300", type=int)
    ap.add_argument("--peak-menu", type=int)
    ap.add_argument("--peak-overall", type=int)
    ap.add_argument("--min-commit-head-mib", type=int)
    ap.add_argument("--last-flip", type=int)
    ap.add_argument("--seconds", type=float)
    ap.add_argument("--shots", type=int)
    ap.add_argument("--stop")
    ap.add_argument("--note")
    ap.add_argument("--metric", action="append", default=[], help="Extra key=value metric")
    ap.add_argument("--timestamp")

    imp = sub.add_parser("import-run", help="Parse an existing run folder and append one line.")
    imp.add_argument("--log", required=True, help="Path to local JSONL log file")
    imp.add_argument("--run-dir", required=True, help="Run directory containing videoout.jsonl / memory.csv / err.log")
    imp.add_argument("--run", help="Override run label (default: directory name)")
    imp.add_argument("--arm", help="Arm label")
    imp.add_argument("--commit", help="Commit SHA (or detect from --repo)")
    imp.add_argument("--repo", help="Git repo path used to detect HEAD SHA if --commit is omitted")
    imp.add_argument("--prs", default="none", help="Comma-separated PR numbers included, or none")
    imp.add_argument("--cache-state", choices=("auto", "cold", "warm", "unknown"), default="auto")
    imp.add_argument("--note")

    sm = sub.add_parser("summary", help="Format experiment log entries for a topic issue.")
    sm.add_argument("--log", required=True, help="Path to local JSONL log file")
    sm.add_argument("--last", type=int, help="Show only the last N entries")
    sm.add_argument("--commit", help="Filter by commit SHA prefix")
    sm.add_argument("--run-filter", help="Filter by substring in run name")
    sm.add_argument("--json", action="store_true", help="Output JSON array instead of Markdown")
    return parser


def main(argv=None):
    parser = build_parser()
    args = parser.parse_args(argv)
    try:
        if args.command == "append":
            commit = args.commit or (detect_git_commit(args.repo) if args.repo else None)
            if not commit:
                raise ValueError("--commit or --repo is required")
            record = build_record(
                run=args.run,
                arm=args.arm,
                commit=commit,
                prs=parse_prs(args.prs),
                cache_state=args.cache_state,
                cache_hits=args.cache_hits,
                cache_misses=args.cache_misses,
                cap_mib=args.cap_mib,
                import_limit_mib=args.import_limit_mib,
                vram_budget_mib=args.vram_budget_mib,
                ms_180_200=args.ms_180_200,
                ms_200_240=args.ms_200_240,
                ms_240_300=args.ms_240_300,
                peak_100=args.peak_100,
                peak_150=args.peak_150,
                peak_200=args.peak_200,
                peak_300=args.peak_300,
                peak_menu=args.peak_menu,
                peak_overall=args.peak_overall,
                min_commit_head_mib=args.min_commit_head_mib,
                last_flip=args.last_flip,
                seconds=args.seconds,
                shots=args.shots,
                stop=args.stop,
                note=args.note,
                metrics=parse_metric_pairs(args.metric),
                timestamp=args.timestamp,
            )
            append_record(args.log, record)
            print(json.dumps(record, separators=(",", ":"), ensure_ascii=True))
            return 0
        if args.command == "import-run":
            commit = args.commit or (detect_git_commit(args.repo) if args.repo else None)
            if not commit:
                raise ValueError("--commit or --repo is required")
            record = parse_run_directory(
                args.run_dir,
                run_name=args.run,
                commit=commit,
                prs=parse_prs(args.prs),
                arm=args.arm,
                cache_state=args.cache_state,
                note=args.note,
            )
            append_record(args.log, record)
            print(json.dumps(record, separators=(",", ":"), ensure_ascii=True))
            return 0
        if args.command == "summary":
            records = read_records(args.log)
            if args.commit:
                records = [r for r in records if str(r.get("commit", "")).startswith(args.commit)]
            if args.run_filter:
                records = [r for r in records if args.run_filter in str(r.get("run", ""))]
            if args.last is not None:
                if args.last <= 0:
                    raise ValueError("--last must be positive")
                records = records[-args.last:]
            if args.json:
                print(json.dumps(records, indent=2, ensure_ascii=True))
            else:
                print(format_markdown_summary(records))
            return 0
    except ValueError as error:
        print(f"error: {error}", file=sys.stderr)
        return 2
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
