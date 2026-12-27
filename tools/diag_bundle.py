"""Collect and redact AnyPS5 diagnostic artifacts into a verifiable bundle with manifest and GitHub summary."""

import argparse
import codecs
from collections import Counter
from contextlib import suppress
from datetime import datetime, timezone
import errno
import gzip
import hashlib
import io
from io import BytesIO, TextIOWrapper
import json
import math
import os
from pathlib import Path, PurePosixPath
import re
import shutil
import stat
import sys
import zipfile

TOOLS_DIR = Path(__file__).resolve().parent
if str(TOOLS_DIR) not in sys.path:
    sys.path.insert(0, str(TOOLS_DIR))

import bug_report
from performance_compare import unique_json_object


SCHEMA_VERSION = 1
BUNDLE_FORMAT = "anyps5-diagnostic-bundle"
MAX_TEXT_BYTES = 64 * 1024 * 1024
MAX_TRACE_BYTES = 256 * 1024 * 1024
FILE_ATTRIBUTE_REPARSE_POINT = 0x400

SAFE_ENV_PREFIXES = ("ANYPS5_", "APS5_", "VK_", "RADV_", "MESA_")
SAFE_ENV_EXACT = frozenset(("SDL_AUDIODRIVER", "SDL_VIDEODRIVER", "DXVK_HUD", "AMD_VULKAN_ICD"))
SENSITIVE_ENV_NAME = re.compile(
    r"(?:TOKEN|PASSWORD|PASSWD|SECRET|API[_-]?KEY|ACCESS[_-]?KEY|PRIVATE[_-]?KEY"
    r"|AUTH(?:ORIZATION)?|COOKIE|CREDENTIAL|SESSION|BEARER|WEBHOOK|CERT|PEM)",
    re.I,
)

GUEST_LIBRARY = r"libSce[A-Z]\w{0,63}(?:\.guest)?(?:\.s?prx)?"
GUEST_FUNCTION = r"(?:_{0,2}sce[A-Z]|_{1,2}Z)\w{0,255}"
GUEST_SYMBOL_RE = re.compile(rf"(?:(?:lib\w{{1,64}}|\?)!)?{GUEST_FUNCTION}|{GUEST_LIBRARY}", re.ASCII)

GENERIC_WIN_HOME = re.compile(r"(?i)(?<!\w)[A-Za-z]:(?:\\|/)+Users(?:\\|/)+(?:[\w~-]+(?:\.[\w~-]+)*)")
GENERIC_POSIX_HOME = re.compile(r"(?<![\w.-])/(?:home|Users)/(?:[\w-]+(?:\.[\w-]+)*)")
PEM_PRIVATE_KEY = re.compile(
    r"-----BEGIN [A-Z0-9 ]*PRIVATE KEY-----[\s\S]*?-----END [A-Z0-9 ]*PRIVATE KEY-----"
)
URL_AUTH = re.compile(r"(?i)(\b[a-z][a-z0-9+.-]*://)([^/\s:@\"']+:[^/\s@\"']+)@")
AUTH_SCHEME = re.compile(r"(?i)\b(Bearer|Basic)\s+[A-Za-z0-9._~+/=-]{4,}")
KNOWN_TOKENS = re.compile(
    r"\b(?:gh[pousr]_[A-Za-z0-9]{16,}"
    r"|github_pat_[A-Za-z0-9_]{20,}"
    r"|sk-(?:proj-|live-|test-)?[A-Za-z0-9_-]{16,}"
    r"|(?:AKIA|ASIA)[0-9A-Z]{16}"
    r"|xox[baprs]-[A-Za-z0-9-]{10,}"
    r"|eyJ[A-Za-z0-9_-]{8,}\.eyJ[A-Za-z0-9_-]{8,}\.[A-Za-z0-9_-]{8,})\b"
)
KV_SECRET = re.compile(
    r"(?i)(?<![\w-])([A-Za-z0-9_.-]*(?:token|password|passwd|secret|api[_-]?key|access[_-]?key"
    r"|private[_-]?key|authorization|cookie|credential)[A-Za-z0-9_.-]*)"
    r"([ \t]*[:=][ \t]*)(\"[^\"]*\"|'[^']*'|[^\s,;&\"'<>]+)"
)
EMAIL_RE = re.compile(r"(?<![\w.+-])[A-Za-z0-9._%+-]+@[A-Za-z0-9.-]+\.[A-Za-z]{2,}\b")

VULKAN_DIAGNOSTIC = re.compile(r"\b(VUID-[A-Za-z0-9_-]+|SYNC-HAZARD-[A-Za-z0-9_-]+)")
VULKAN_VALIDATION_ID = re.compile(
    r"Validation (?:Error|(?:Performance )?Warning):\s*\[\s*([^]\r\n]+?)\s*\]"
    rf"|{VULKAN_DIAGNOSTIC.pattern}\s*\((?:ERROR|WARNING)\s*/"
)
VULKAN_INSERTED_LAYER = 'Insert instance layer "VK_LAYER_KHRONOS_validation"'
VULKAN_MISSING_LAYER = "was not found but was requested by env var VK_INSTANCE_LAYERS"

REDACTION_CATEGORIES = ("home_paths", "usernames", "hostnames", "ipv4", "emails", "secrets")
REDACTION_NOTICE = (
    "Automated redaction strips home paths, usernames, hostnames, IPv4 addresses, emails, "
    "and common token/secret patterns. Review files before sharing publicly."
)


class BundleError(ValueError):
    pass


def write_stdout(text):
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


def is_link_or_reparse(path):
    try:
        info = Path(path).lstat()
    except OSError:
        return False
    return bool(
        stat.S_ISLNK(info.st_mode)
        or (getattr(info, "st_file_attributes", 0) & FILE_ATTRIBUTE_REPARSE_POINT)
    )


def ensure_regular_file(path, label):
    candidate = Path(path)
    if is_link_or_reparse(candidate):
        raise BundleError(f"{label}: symlinks and reparse points are not allowed")
    if not candidate.is_file():
        raise BundleError(f"{label}: expected an existing regular file")
    return candidate


def ensure_safe_output_path(path):
    target = Path(path).absolute()
    for part in (target, *target.parents):
        if is_link_or_reparse(part):
            raise BundleError("output path cannot contain symlinks or reparse points")
    return target


def reject_json_constant(token):
    raise ValueError(f"non-finite JSON constant: {token}")


def load_strict_json(text, label):
    try:
        return json.loads(text, object_pairs_hook=unique_json_object, parse_constant=reject_json_constant)
    except (ValueError, RecursionError) as error:
        raise BundleError(f"{label}: invalid JSON ({error})") from error


def read_bounded_bytes(path, limit, label, *, gzipped=False):
    opener = gzip.open if gzipped else open
    raw = bytearray()
    try:
        with opener(path, "rb") as stream:
            while chunk := stream.read(64 * 1024):
                if len(raw) + len(chunk) > limit:
                    raise BundleError(f"{label}: expanded content exceeds {limit} bytes")
                raw.extend(chunk)
    except BundleError:
        raise
    except (OSError, EOFError, gzip.BadGzipFile) as error:
        raise BundleError(f"{label}: could not read file ({error})") from error
    return bytes(raw)


def read_text_log(path, label, limit=MAX_TEXT_BYTES):
    raw_bytes = read_bounded_bytes(path, limit, label, gzipped=False)
    bom = raw_bytes[:4]
    if bom in (codecs.BOM_UTF32_LE, codecs.BOM_UTF32_BE):
        encoding = "utf-32"
    elif bom[:2] in (codecs.BOM_UTF16_LE, codecs.BOM_UTF16_BE):
        encoding = "utf-16"
    else:
        encoding = "utf-8-sig"
    if encoding != "utf-8-sig" and bug_report.APPEND_MARKER.search(raw_bytes):
        raise bug_report.AmbiguousLogEncoding(
            "log has ambiguous encoding; capture a fresh log using a single encoding"
        )
    with TextIOWrapper(BytesIO(raw_bytes), encoding=encoding, errors="replace") as stream:
        return stream.read()


def sha256_hex(data):
    return hashlib.sha256(data).hexdigest()


def empty_redaction_counts():
    return {category: 0 for category in REDACTION_CATEGORIES}


def redact_text(text, *, home="", user="", host="", stats=None):
    counts = stats if stats is not None else Counter()

    def apply_regex(pattern, replacement, value, category):
        updated, count = pattern.subn(replacement, value)
        if count:
            counts[category] += count
        return updated

    windows_home = re.match(r"^(?:[a-zA-Z]:[\\/]|\\\\)", home or "") is not None
    if home and len(home) >= 3:
        if windows_home:
            for candidate in dict.fromkeys((home, bug_report.short_path(home))):
                parts = re.split(r"[\\/]", candidate.rstrip("\\/"))
                pattern = re.compile(
                    r"[\\/]".join(re.escape(part) for part in parts) + r"(?![\w-]|\.+[\w-])",
                    re.IGNORECASE,
                )
                text = apply_regex(pattern, "~", text, "home_paths")
        elif home.rstrip("/"):
            pattern = re.compile(re.escape(home.rstrip("/")) + r"(?![\w-]|\.+[\w-])")
            text = apply_regex(pattern, "~", text, "home_paths")

    text = apply_regex(GENERIC_WIN_HOME, "~", text, "home_paths")
    text = apply_regex(GENERIC_POSIX_HOME, "~", text, "home_paths")

    text = apply_regex(PEM_PRIVATE_KEY, "<redacted-private-key>", text, "secrets")
    text = apply_regex(URL_AUTH, r"\1<redacted-auth>@", text, "secrets")
    text = apply_regex(AUTH_SCHEME, r"\1 <redacted-token>", text, "secrets")
    text = apply_regex(KNOWN_TOKENS, "<redacted-token>", text, "secrets")

    def replace_kv_secret(match):
        key, sep, val = match.group(1), match.group(2), match.group(3)
        if GUEST_SYMBOL_RE.fullmatch(key):
            return match.group(0)
        if val.startswith("<redacted") or val in ('""', "''"):
            return match.group(0)
        if val.lower() in ("bearer", "basic") and match.string[match.end():].lstrip().startswith("<redacted"):
            return match.group(0)
        counts["secrets"] += 1
        return f"{key}{sep}<redacted-secret>"

    text = KV_SECRET.sub(replace_kv_secret, text)
    text = apply_regex(EMAIL_RE, "<email>", text, "emails")

    if user and len(user) >= 2:
        user_pattern = re.compile(
            r"(?<![\w-])" + re.escape(user) + r"(?![\w-])",
            re.IGNORECASE if windows_home else 0,
        )
        text = apply_regex(user_pattern, "<user>", text, "usernames")

    clean_host = (host or "").rstrip(".")
    for name in dict.fromkeys((clean_host, clean_host.split(".")[0])):
        if len(name) >= 2:
            host_pattern = re.compile(r"(?<![\w-])" + re.escape(name) + r"(?![\w-])", re.IGNORECASE)
            text = apply_regex(host_pattern, "<host>", text, "hostnames")

    text = apply_regex(bug_report.IPV4, "<ip>", text, "ipv4")
    return text


def redact_json(value, identity, stats=None):
    counts = stats if stats is not None else Counter()
    if isinstance(value, str):
        if GUEST_SYMBOL_RE.fullmatch(value):
            return value
        return redact_text(value, **identity, stats=counts)
    if isinstance(value, list):
        return [redact_json(item, identity, counts) for item in value]
    if isinstance(value, dict):
        result = {}
        for key, item in value.items():
            redacted_key = redact_json(key, identity, counts)
            if redacted_key in result:
                raise BundleError("duplicate JSON object keys after redaction")
            if (
                isinstance(key, str)
                and SENSITIVE_ENV_NAME.search(key)
                and not GUEST_SYMBOL_RE.fullmatch(key)
                and isinstance(item, str)
                and item
            ):
                counts["secrets"] += 1
                result[redacted_key] = "<redacted-secret>"
            else:
                result[redacted_key] = redact_json(item, identity, counts)
        return result
    return value


def format_environment(environ, identity, stats):
    included = []
    excluded = 0
    for name, value in sorted(environ.items()):
        if not (name.startswith(SAFE_ENV_PREFIXES) or name in SAFE_ENV_EXACT):
            excluded += 1
            continue
        if SENSITIVE_ENV_NAME.search(name):
            stats["secrets"] += 1
            included.append(f"{name}=<redacted-secret>")
        else:
            included.append(f"{name}={redact_text(value, **identity, stats=stats)}")
    if not included:
        text = "No allowlisted AnyPS5/Vulkan/SDL environment variables were set.\n"
    else:
        text = "\n".join(included) + "\n"
    if excluded:
        text += f"\n# excluded_non_allowlisted_vars={excluded}\n"
    return text, excluded


def parse_vulkan_validation(text):
    diagnostics = Counter()
    inserted = False
    missing_layer = False
    error_lines = 0
    warning_lines = 0
    for line in text.splitlines():
        if VULKAN_INSERTED_LAYER in line:
            inserted = True
        if VULKAN_MISSING_LAYER in line:
            missing_layer = True
        match = VULKAN_VALIDATION_ID.search(line)
        if match:
            code = (match.group(1) or match.group(2)).strip()
            if code:
                diagnostics[code] += 1
            if "Warning:" in line or "(WARNING" in line:
                warning_lines += 1
            else:
                error_lines += 1
        else:
            for found in VULKAN_DIAGNOSTIC.findall(line):
                diagnostics[found] += 1
                error_lines += 1
    return {
        "layer_inserted": inserted,
        "missing_layer": missing_layer,
        "error_lines": error_lines,
        "warning_lines": warning_lines,
        "diagnostics": dict(sorted(diagnostics.items(), key=lambda pair: (-pair[1], pair[0]))),
    }


def summarize_trace(trace_data):
    events = trace_data.get("traceEvents") if isinstance(trace_data, dict) else trace_data
    if not isinstance(events, list):
        return {"events": 0, "presents": 0, "events_lost": 0}
    presents = 0
    events_lost = 0
    for event in events:
        if not isinstance(event, dict):
            continue
        name = event.get("name")
        if name == "present" and event.get("ph") == "i":
            presents += 1
        elif name == "trace buffer full":
            args = event.get("args")
            lost = args.get("events_lost", 0) if isinstance(args, dict) else 0
            if type(lost) is int and lost > 0:
                events_lost += lost
    return {"events": len(events), "presents": presents, "events_lost": events_lost}


def discover_run_dir(run_dir):
    folder = Path(run_dir)
    if is_link_or_reparse(folder):
        raise BundleError("run-dir: symlinks and reparse points are not allowed")
    if not folder.is_dir():
        raise BundleError("run-dir: expected an existing directory")
    discovered = {}
    warnings = []
    fixed = {
        "anyps5-report.json": "report",
        "anyps5-recipe.json": "recipe",
        "aps5-summary.jsonl": "summary",
        "anyps5-input.ini": "input_config",
        "anyps5.log": "log",
        "stderr.log": "stderr",
        "vulkan-validation.log": "vulkan_log",
        "diagnostics-launch.json": "launch",
    }
    traces = []
    for entry in sorted(folder.iterdir(), key=lambda item: item.name):
        if is_link_or_reparse(entry) or not entry.is_file():
            continue
        key = fixed.get(entry.name)
        if key is not None:
            discovered[key] = entry
        elif entry.name.startswith("aps5-trace-") and entry.name.endswith((".json.gz", ".json")):
            traces.append(entry)
    if traces:
        discovered["trace"] = traces[-1]
        if len(traces) > 1:
            warnings.append(
                f"Multiple trace files found in run-dir ({len(traces)}); selected {traces[-1].name}"
            )
    return discovered, warnings


def safe_extra_name(path, used_names):
    raw_name = Path(path).name
    cleaned = re.sub(r"[^A-Za-z0-9._-]+", "_", raw_name).strip(".")
    if not cleaned:
        cleaned = "extra.txt"
    stem = Path(cleaned).stem or "extra"
    suffix = Path(cleaned).suffix
    candidate = cleaned
    index = 2
    while candidate in used_names:
        candidate = f"{stem}-{index}{suffix}"
        index += 1
    used_names.add(candidate)
    return candidate


def md_cell(value):
    text = str(value) if value is not None else "n/a"
    return text.replace("\r", " ").replace("\n", " ").replace("|", "\\|").strip() or "n/a"


def is_finite_number(value):
    return type(value) is int or (type(value) is float and math.isfinite(value))


def render_summary_markdown(
    *,
    bundle_id,
    created_utc,
    title,
    report_data,
    trace_stats,
    summary_rows,
    vulkan_stats,
    redaction_totals,
    artifacts_meta,
    warnings,
    missing_optional,
):
    lines = ["# AnyPS5 Diagnostic Bundle", ""]
    if title:
        lines.append(f"**Context:** {md_cell(title)}")
    lines.append(f"- **Bundle ID:** `{bundle_id}`")
    lines.append(f"- **Created (UTC):** `{created_utc}`")
    lines.append(f"- **Artifacts collected:** {len(artifacts_meta)}")
    lines.append("")

    if warnings:
        lines.append("## Warnings")
        lines.append("")
        for item in warnings:
            lines.append(f"- {md_cell(item)}")
        lines.append("")

    if isinstance(report_data, dict) and report_data.get("format") == "anyps5-report":
        game = report_data.get("game") or {}
        anyps5 = report_data.get("anyps5") or {}
        system = report_data.get("system") or {}
        gpu = system.get("gpu") if isinstance(system.get("gpu"), dict) else {}
        run = report_data.get("run") or {}
        stop = report_data.get("stop") or {}
        coverage = report_data.get("coverage") or {}
        shaders = report_data.get("shaders") or {}
        missing = report_data.get("missing") or {}
        truncated = report_data.get("truncated") or {}

        title_label = game.get("name") or "unknown"
        if game.get("titleId"):
            title_label = f"{title_label} (`{game['titleId']}`)"
        if game.get("contentVersion"):
            title_label += f" v{game['contentVersion']}"

        build_parts = []
        if anyps5.get("release"):
            build_parts.append(str(anyps5["release"]))
        if anyps5.get("commit"):
            build_parts.append(f"`{str(anyps5['commit'])[:12]}`")
        if type(anyps5.get("modified")) is bool:
            build_parts.append("modified" if anyps5["modified"] else "clean")

        gpu_parts = [part for part in (gpu.get("name"), gpu.get("driver")) if part]
        if gpu.get("vulkan"):
            gpu_parts.append(f"Vulkan {gpu['vulkan']}")

        outcome = str(run.get("exit") or "unknown")
        if run.get("exitCode") is not None:
            outcome += f" (exit {run['exitCode']})"

        perf_parts = []
        if coverage.get("milestones") and run.get("framesPresented") is not None:
            perf_parts.append(f"{run['framesPresented']} frames")
        if is_finite_number(run.get("averageFps")):
            perf_parts.append(f"{run['averageFps']:.2f} avg FPS")
        frame_ms = run.get("frameMs")
        if isinstance(frame_ms, dict):
            pcts = [
                f"{label}={frame_ms[label]:.2f}ms"
                for label in ("p50", "p90", "p99")
                if is_finite_number(frame_ms.get(label))
            ]
            if pcts:
                perf_parts.append(", ".join(pcts))

        stop_text = str(stop.get("kind") or "unknown")
        if stop.get("reason"):
            stop_text += f" ({stop['reason']})"
        if stop.get("source"):
            stop_text += f" at `{stop['source']}`"
        if stop.get("message"):
            stop_text += f": {stop['message']}"

        lines.append("## Run Overview")
        lines.append("")
        lines.append("| Field | Value |")
        lines.append("| --- | --- |")
        lines.append(f"| Game | {md_cell(title_label)} |")
        lines.append(f"| Build | {md_cell(', '.join(build_parts) or 'unknown')} |")
        lines.append(
            f"| System | {md_cell(system.get('os'))} / {md_cell(system.get('osVersion'))} / "
            f"{md_cell(system.get('cpu'))} / {md_cell(system.get('ramGiB'))} GiB |"
        )
        lines.append(f"| GPU | {md_cell(' — '.join(gpu_parts) or 'unknown')} |")
        lines.append(
            f"| Outcome | {md_cell(outcome)} at stage `{md_cell(run.get('stage'))}` "
            f"after {md_cell(run.get('seconds'))}s |"
        )
        lines.append(f"| Performance | {md_cell('; '.join(perf_parts) or 'not recorded')} |")
        lines.append(f"| Stop | {md_cell(stop_text)} |")
        lines.append("")

        functions = missing.get("functions") if isinstance(missing.get("functions"), list) else []
        if coverage.get("missing") and functions:
            lines.append("## Missing Functions")
            lines.append("")
            for entry in functions[:10]:
                lib = entry.get("library") or "?"
                name = entry.get("name") or "?"
                calls = entry.get("calls", 0)
                lines.append(f"- `{md_cell(lib)}!{md_cell(name)}` ({calls} calls)")
            if len(functions) > 10:
                lines.append(f"- ... and {len(functions) - 10} more in `artifacts/anyps5-report.json`")
            if truncated.get("functions"):
                lines.append(f"- Truncated at capture time: {truncated['functions']} omitted")
            lines.append("")

        if coverage.get("shaders") or coverage.get("unsupported"):
            lines.append("## Shader Summary")
            lines.append("")
            if coverage.get("shaders"):
                compiled = shaders.get("compiled", 0)
                failed = shaders.get("failed", 0)
                cache_hits = shaders.get("cacheHits")
                stat_line = f"- Compiled: {compiled}, Failed: {failed}"
                if type(cache_hits) is int and cache_hits >= 0:
                    total = compiled + cache_hits if type(compiled) is int and compiled >= 0 else 0
                    rate = f" ({100.0 * cache_hits / total:.1f}% hit rate)" if total > 0 else ""
                    stat_line += f", Cache hits: {cache_hits}{rate}"
                lines.append(stat_line)
            unsupported = shaders.get("unsupported") if isinstance(shaders.get("unsupported"), list) else []
            if coverage.get("unsupported") and unsupported:
                lines.append(f"- Unsupported instructions: {len(unsupported)} distinct")
                for entry in unsupported[:10]:
                    enc = entry.get("encoding") or "?"
                    op = entry.get("opcode") or entry.get("opcodeValue") or "?"
                    cnt = entry.get("count", 0)
                    lines.append(f"  - `{md_cell(enc)}` `{md_cell(op)}` ({cnt})")
            lines.append("")

    if trace_stats or summary_rows:
        lines.append("## Trace & Summary Metrics")
        lines.append("")
        if trace_stats:
            lines.append(
                f"- Trace events: {trace_stats['events']}, Presents: {trace_stats['presents']}, "
                f"Recorded lost events: {trace_stats['events_lost']}"
            )
        if summary_rows:
            last = summary_rows[-1]
            frame_ms = last.get("frame_ms") if isinstance(last.get("frame_ms"), dict) else {}
            parts = [f"rows={len(summary_rows)}"]
            if "presents" in last:
                parts.append(f"presents={last['presents']}")
            for key in ("p50", "p90", "p99", "max"):
                if is_finite_number(frame_ms.get(key)):
                    parts.append(f"{key}={frame_ms[key]:.2f}ms")
            if is_finite_number(last.get("gpu_busy_ms_per_present")):
                parts.append(f"gpu_busy={last['gpu_busy_ms_per_present']:.2f}ms/present")
            if "trace_dropped" in last:
                parts.append(f"trace_dropped={last['trace_dropped']}")
            lines.append("- Summary JSONL: " + ", ".join(parts))
        lines.append("")

    if vulkan_stats:
        lines.append("## Vulkan Validation Summary")
        lines.append("")
        layer_state = (
            "inserted"
            if vulkan_stats["layer_inserted"]
            else ("missing (requested but not found)" if vulkan_stats["missing_layer"] else "not observed in log")
        )
        lines.append(f"- Validation layer (`VK_LAYER_KHRONOS_validation`): **{layer_state}**")
        lines.append(
            f"- Validation messages: {vulkan_stats['error_lines']} error(s), "
            f"{vulkan_stats['warning_lines']} warning(s), "
            f"{len(vulkan_stats['diagnostics'])} distinct ID(s)"
        )
        for diag_id, count in list(vulkan_stats["diagnostics"].items())[:15]:
            lines.append(f"  - `{md_cell(diag_id)}` ({count})")
        lines.append("")

    total_redactions = sum(redaction_totals.values())
    lines.append("## Privacy Redaction Audit")
    lines.append("")
    lines.append(f"- Total automated replacements: **{total_redactions}**")
    breakdown = ", ".join(f"{cat}={redaction_totals[cat]}" for cat in REDACTION_CATEGORIES)
    lines.append(f"- Breakdown: `{breakdown}`")
    lines.append(f"- Notice: {REDACTION_NOTICE}")
    if missing_optional:
        lines.append(f"- Optional artifacts not provided: `{', '.join(missing_optional)}`")
    lines.append("")

    lines.append("<details>")
    lines.append("<summary>Bundle Manifest & SHA-256 Checksums</summary>")
    lines.append("")
    lines.append("| Artifact | Kind | Size (bytes) | Redactions | SHA-256 |")
    lines.append("| --- | --- | ---: | ---: | --- |")
    for item in artifacts_meta:
        lines.append(
            f"| `{md_cell(item['path'])}` | {md_cell(item['kind'])} | {item['size_bytes']} | "
            f"{item['redactions']} | `{item['sha256']}` |"
        )
    lines.append("")
    lines.append("</details>")
    lines.append("")
    return "\n".join(lines)


def build_bundle_contents(
    *,
    identity,
    run_dir=None,
    report=None,
    recipe=None,
    trace=None,
    summary=None,
    input_config=None,
    log=None,
    stderr=None,
    vulkan_log=None,
    extras=(),
    environ=None,
    include_host=True,
    title=None,
    created_utc=None,
):
    warnings = []
    discovered = {}
    if run_dir is not None:
        discovered, dir_warnings = discover_run_dir(run_dir)
        warnings.extend(dir_warnings)

    report_path = Path(report) if report else discovered.get("report")
    recipe_path = Path(recipe) if recipe else discovered.get("recipe")
    trace_path = Path(trace) if trace else discovered.get("trace")
    summary_path = Path(summary) if summary else discovered.get("summary")
    input_path = Path(input_config) if input_config else discovered.get("input_config")
    log_path = Path(log) if log else discovered.get("log")
    stderr_path = Path(stderr) if stderr else discovered.get("stderr")
    vulkan_path = Path(vulkan_log) if vulkan_log else discovered.get("vulkan_log")
    launch_path = discovered.get("launch")

    if trace_path and not summary_path:
        companion = trace_path.with_name("aps5-summary.jsonl")
        if not is_link_or_reparse(companion) and companion.is_file():
            summary_path = companion

    has_primary = any(
        (report_path, recipe_path, trace_path, summary_path, input_path, log_path, stderr_path, vulkan_path, extras)
    )
    if not has_primary:
        raise BundleError(
            "no diagnostic artifacts specified or discovered; pass --run-dir or at least one artifact flag"
        )

    files = {}
    artifacts_meta = []
    redaction_totals = empty_redaction_counts()
    missing_optional = []

    def record_artifact(rel_path, kind, payload_bytes, local_counts, *, compressed=False):
        for category in REDACTION_CATEGORIES:
            redaction_totals[category] += local_counts.get(category, 0)
        files[rel_path] = payload_bytes
        artifacts_meta.append(
            {
                "path": rel_path,
                "kind": kind,
                "sha256": sha256_hex(payload_bytes),
                "size_bytes": len(payload_bytes),
                "redactions": sum(local_counts.values()),
                "compressed": compressed,
            }
        )

    report_data = None
    if report_path is not None:
        source = ensure_regular_file(report_path, "report")
        raw_text = read_bounded_bytes(source, MAX_TEXT_BYTES, "report").decode("utf-8-sig")
        parsed = load_strict_json(raw_text, "report")
        if not isinstance(parsed, dict):
            raise BundleError("report: must be a JSON object")
        local_counts = Counter()
        redacted = redact_json(parsed, identity, local_counts)
        report_data = redacted
        if redacted.get("format") != "anyps5-report" or redacted.get("version") != 1:
            warnings.append("Report JSON is not a standard anyps5-report v1 document")
        else:
            run_section = redacted.get("run") if isinstance(redacted.get("run"), dict) else {}
            trunc_section = redacted.get("truncated") if isinstance(redacted.get("truncated"), dict) else {}
            if run_section.get("recovered"):
                warnings.append("Run report was recovered after an unclean exit")
            if run_section.get("incomplete"):
                warnings.append("Run report is marked incomplete")
            if any(isinstance(v, int) and not isinstance(v, bool) and v > 0 for v in trunc_section.values()):
                warnings.append("One or more diagnostic lists in the run report were truncated")
        encoded = (json.dumps(redacted, indent=2, allow_nan=False) + "\n").encode(
            "utf-8", errors="backslashreplace"
        )
        record_artifact("artifacts/anyps5-report.json", "report", encoded, local_counts)
    else:
        missing_optional.append("report")

    if recipe_path is not None:
        source = ensure_regular_file(recipe_path, "recipe")
        raw_text = read_bounded_bytes(source, MAX_TEXT_BYTES, "recipe").decode("utf-8-sig")
        parsed = load_strict_json(raw_text, "recipe")
        if not isinstance(parsed, dict):
            raise BundleError("recipe: must be a JSON object")
        local_counts = Counter()
        redacted = redact_json(parsed, identity, local_counts)
        encoded = (json.dumps(redacted, indent=2, allow_nan=False) + "\n").encode(
            "utf-8", errors="backslashreplace"
        )
        record_artifact("artifacts/anyps5-recipe.json", "recipe", encoded, local_counts)

    trace_stats = None
    if trace_path is not None:
        source = ensure_regular_file(trace_path, "trace")
        is_gz = source.suffix.lower() == ".gz"
        raw_text = read_bounded_bytes(source, MAX_TRACE_BYTES, "trace", gzipped=is_gz).decode("utf-8-sig")
        parsed = load_strict_json(raw_text, "trace")
        if not isinstance(parsed, (list, dict)):
            raise BundleError("trace: expected a JSON array or object")
        local_counts = Counter()
        redacted = redact_json(parsed, identity, local_counts)
        trace_stats = summarize_trace(redacted)
        if trace_stats["events_lost"] > 0:
            warnings.append(f"Trace recorded {trace_stats['events_lost']} dropped event(s)")
        serialized = json.dumps(redacted, allow_nan=False, separators=(",", ":")).encode(
            "utf-8", errors="backslashreplace"
        )
        if is_gz:
            payload = gzip.compress(serialized, compresslevel=6, mtime=0)
            rel_name = "artifacts/anyps5-trace.json.gz"
        else:
            payload = serialized + b"\n"
            rel_name = "artifacts/anyps5-trace.json"
        record_artifact(rel_name, "trace", payload, local_counts, compressed=is_gz)
    else:
        missing_optional.append("trace")

    summary_rows = []
    if summary_path is not None:
        source = ensure_regular_file(summary_path, "summary")
        raw_text = read_bounded_bytes(source, MAX_TEXT_BYTES, "summary").decode("utf-8-sig")
        local_counts = Counter()
        output_lines = []
        for index, raw_line in enumerate(raw_text.splitlines(), 1):
            stripped = raw_line.strip()
            if not stripped:
                continue
            row = load_strict_json(stripped, f"summary line {index}")
            if not isinstance(row, dict):
                raise BundleError(f"summary line {index}: expected a JSON object")
            redacted_row = redact_json(row, identity, local_counts)
            summary_rows.append(redacted_row)
            output_lines.append(json.dumps(redacted_row, allow_nan=False, separators=(",", ":")))
        if any(row.get("trace_dropped") for row in summary_rows):
            warnings.append("aps5-summary.jsonl reports dropped trace events")
        encoded = ("\n".join(output_lines) + ("\n" if output_lines else "")).encode(
            "utf-8", errors="backslashreplace"
        )
        record_artifact("artifacts/aps5-summary.jsonl", "summary", encoded, local_counts)

    if input_path is not None:
        source = ensure_regular_file(input_path, "input-config")
        local_counts = Counter()
        redacted_text = redact_text(read_text_log(source, "input-config"), **identity, stats=local_counts)
        record_artifact(
            "artifacts/anyps5-input.ini",
            "input-config",
            redacted_text.encode("utf-8", errors="backslashreplace"),
            local_counts,
        )
        profile_anchor = source
    else:
        missing_optional.append("input_config")
        profile_anchor = (Path(run_dir) / "anyps5-input.ini") if run_dir is not None else None

    profile = bug_report.input_profile_path(report_data, profile_anchor) if (report_data and profile_anchor) else None
    if profile is not None and not is_link_or_reparse(profile) and profile.is_file():
        profile_counts = Counter()
        redacted_profile = redact_text(
            read_text_log(profile, "input-profile"), **identity, stats=profile_counts
        )
        record_artifact(
            "artifacts/anyps5-input-profile.ini",
            "input-profile",
            redacted_profile.encode("utf-8", errors="backslashreplace"),
            profile_counts,
        )

    vulkan_sources = []
    if log_path is not None:
        source = ensure_regular_file(log_path, "log")
        local_counts = Counter()
        redacted_text = redact_text(read_text_log(source, "log"), **identity, stats=local_counts)
        record_artifact(
            "artifacts/anyps5.log",
            "log",
            redacted_text.encode("utf-8", errors="backslashreplace"),
            local_counts,
        )
    else:
        missing_optional.append("log")

    if stderr_path is not None:
        source = ensure_regular_file(stderr_path, "stderr")
        local_counts = Counter()
        redacted_text = redact_text(read_text_log(source, "stderr"), **identity, stats=local_counts)
        vulkan_sources.append(redacted_text)
        record_artifact(
            "artifacts/stderr.log",
            "stderr",
            redacted_text.encode("utf-8", errors="backslashreplace"),
            local_counts,
        )
    else:
        missing_optional.append("stderr")

    if vulkan_path is not None:
        source = ensure_regular_file(vulkan_path, "vulkan-log")
        local_counts = Counter()
        redacted_text = redact_text(read_text_log(source, "vulkan-log"), **identity, stats=local_counts)
        vulkan_sources.append(redacted_text)
        record_artifact(
            "artifacts/vulkan-validation.log",
            "vulkan-validation",
            redacted_text.encode("utf-8", errors="backslashreplace"),
            local_counts,
        )
    else:
        missing_optional.append("vulkan_log")

    if launch_path is not None:
        source = ensure_regular_file(launch_path, "diagnostics-launch")
        raw_text = read_bounded_bytes(source, MAX_TEXT_BYTES, "diagnostics-launch").decode("utf-8-sig")
        parsed = load_strict_json(raw_text, "diagnostics-launch")
        if isinstance(parsed, dict):
            local_counts = Counter()
            redacted = redact_json(parsed, identity, local_counts)
            encoded = (json.dumps(redacted, indent=2, allow_nan=False) + "\n").encode(
                "utf-8", errors="backslashreplace"
            )
            record_artifact("artifacts/diagnostics-launch.json", "launch", encoded, local_counts)

    used_extra_names = set()
    for extra_item in extras:
        source = ensure_regular_file(extra_item, "extra")
        safe_name = safe_extra_name(source, used_extra_names)
        local_counts = Counter()
        if source.suffix.lower() == ".json":
            raw_text = read_bounded_bytes(source, MAX_TEXT_BYTES, "extra").decode("utf-8-sig")
            parsed = load_strict_json(raw_text, "extra")
            redacted = redact_json(parsed, identity, local_counts)
            encoded = (json.dumps(redacted, indent=2, allow_nan=False) + "\n").encode(
                "utf-8", errors="backslashreplace"
            )
        else:
            redacted_text = redact_text(read_text_log(source, "extra"), **identity, stats=local_counts)
            encoded = redacted_text.encode("utf-8", errors="backslashreplace")
        record_artifact(f"artifacts/extra/{safe_name}", "extra", encoded, local_counts)

    if environ is not None:
        env_counts = Counter()
        env_text, _ = format_environment(environ, identity, env_counts)
        record_artifact(
            "artifacts/environment.txt",
            "environment",
            env_text.encode("utf-8", errors="backslashreplace"),
            env_counts,
        )

    if include_host:
        host_counts = Counter()
        host_data = redact_text(bug_report.host_text(), **identity, stats=host_counts)
        record_artifact(
            "artifacts/host.txt",
            "host",
            host_data.encode("utf-8", errors="backslashreplace"),
            host_counts,
        )

    vulkan_stats = None
    if vulkan_path is not None or vulkan_sources:
        combined = "\n".join(vulkan_sources)
        parsed_vk = parse_vulkan_validation(combined)
        if vulkan_path is not None or parsed_vk["diagnostics"] or parsed_vk["layer_inserted"] or parsed_vk["missing_layer"]:
            vulkan_stats = parsed_vk
            if parsed_vk["missing_layer"]:
                warnings.append("VK_LAYER_KHRONOS_validation was requested but not found by the Vulkan loader")

    artifacts_meta.sort(key=lambda item: item["path"])
    timestamp = created_utc or datetime.now(timezone.utc).strftime("%Y-%m-%dT%H:%M:%SZ")
    bundle_digest_input = "\n".join(f"{item['path']}:{item['sha256']}" for item in artifacts_meta).encode("utf-8")
    bundle_id = sha256_hex(bundle_digest_input)[:16]

    redacted_title = None
    if title:
        title_counts = Counter()
        redacted_title = redact_text(title, **identity, stats=title_counts)
        for category in REDACTION_CATEGORIES:
            redaction_totals[category] += title_counts.get(category, 0)

    summary_md = render_summary_markdown(
        bundle_id=bundle_id,
        created_utc=timestamp,
        title=redacted_title,
        report_data=report_data,
        trace_stats=trace_stats,
        summary_rows=summary_rows,
        vulkan_stats=vulkan_stats,
        redaction_totals=redaction_totals,
        artifacts_meta=artifacts_meta,
        warnings=warnings,
        missing_optional=missing_optional,
    )
    summary_bytes = summary_md.encode("utf-8", errors="backslashreplace")
    files["summary.md"] = summary_bytes

    manifest = {
        "format": BUNDLE_FORMAT,
        "schema_version": SCHEMA_VERSION,
        "bundle_id": bundle_id,
        "created_utc": timestamp,
        "redaction": {
            "enabled": True,
            "categories": redaction_totals,
            "total_replacements": sum(redaction_totals.values()),
            "notice": REDACTION_NOTICE,
        },
        "missing_optional": missing_optional,
        "warnings": warnings,
        "artifacts": artifacts_meta,
        "summary": {
            "path": "summary.md",
            "sha256": sha256_hex(summary_bytes),
            "size_bytes": len(summary_bytes),
        },
    }
    if vulkan_stats is not None:
        manifest["vulkan_validation"] = vulkan_stats
    if trace_stats is not None:
        manifest["trace_summary"] = trace_stats

    manifest_bytes = (json.dumps(manifest, indent=2, sort_keys=True, allow_nan=False) + "\n").encode("utf-8")
    files["manifest.json"] = manifest_bytes
    return manifest, files


def write_directory_bundle(destination, files):
    target = ensure_safe_output_path(destination)
    if target.exists():
        raise FileExistsError(f"{target} already exists")
    target.mkdir(parents=True, exist_ok=False)
    try:
        for rel_path, content in sorted(files.items()):
            file_path = target.joinpath(*PurePosixPath(rel_path).parts)
            file_path.parent.mkdir(parents=True, exist_ok=True)
            with file_path.open("xb") as stream:
                stream.write(content)
    except BaseException:
        shutil.rmtree(target, ignore_errors=True)
        raise
    return target


def write_zip_bundle(destination, files):
    target = ensure_safe_output_path(destination)
    if target.exists():
        raise FileExistsError(f"{target} already exists")
    target.parent.mkdir(parents=True, exist_ok=True)
    handle = target.open("xb")
    try:
        with handle, zipfile.ZipFile(handle, "w", compression=zipfile.ZIP_DEFLATED) as archive:
            for rel_path, content in sorted(files.items()):
                info = zipfile.ZipInfo(rel_path, date_time=(1980, 1, 1, 0, 0, 0))
                info.compress_type = zipfile.ZIP_DEFLATED
                archive.writestr(info, content)
    except BaseException:
        with suppress(OSError):
            target.unlink()
        raise
    return target


def resolve_format(output_path, explicit_format):
    if explicit_format in ("dir", "zip"):
        return explicit_format
    return "zip" if Path(output_path).suffix.lower() == ".zip" else "dir"


def is_safe_bundle_member(rel_path):
    if not isinstance(rel_path, str) or not rel_path or "\\" in rel_path or rel_path.startswith("/"):
        return False
    parts = PurePosixPath(rel_path).parts
    return bool(parts) and all(part not in ("", ".", "..") for part in parts)


def verify_bundle(bundle_path):
    target = Path(bundle_path)
    if is_link_or_reparse(target):
        raise BundleError("bundle path cannot be a symlink or reparse point")
    errors = []
    unexpected = []
    if target.is_dir():
        actual_files = {}
        for base, dirs, filenames in os.walk(target):
            dirs.sort()
            for name in list(dirs):
                if is_link_or_reparse(Path(base) / name):
                    errors.append(f"unexpected symlink directory: {name}")
                    dirs.remove(name)
            for name in sorted(filenames):
                full = Path(base) / name
                rel = full.relative_to(target).as_posix()
                if is_link_or_reparse(full):
                    errors.append(f"unexpected symlink file: {rel}")
                    continue
                actual_files[rel] = full
        if "manifest.json" not in actual_files:
            raise BundleError("bundle is missing manifest.json")
        try:
            manifest_text = actual_files["manifest.json"].read_text(encoding="utf-8")
        except UnicodeDecodeError as error:
            raise BundleError(f"manifest.json: invalid UTF-8 ({error})") from error
        manifest = load_strict_json(manifest_text, "manifest.json")
        reader = lambda rel: actual_files[rel].read_bytes()
        present_names = set(actual_files)
    elif target.is_file() and zipfile.is_zipfile(target):
        with zipfile.ZipFile(target, "r") as archive:
            names = archive.namelist()
            file_names = [name for name in names if not name.endswith("/")]
            if len(file_names) != len(set(file_names)):
                errors.append("archive contains duplicate member paths")
            for name in file_names:
                if not is_safe_bundle_member(name):
                    errors.append(f"unsafe archive member path: {name}")
            if "manifest.json" not in file_names:
                raise BundleError("archive is missing manifest.json")
            try:
                manifest_text = archive.read("manifest.json").decode("utf-8")
            except UnicodeDecodeError as error:
                raise BundleError(f"manifest.json: invalid UTF-8 ({error})") from error
            manifest = load_strict_json(manifest_text, "manifest.json")
            raw_map = {name: archive.read(name) for name in file_names if is_safe_bundle_member(name)}
        reader = lambda rel: raw_map[rel]
        present_names = set(raw_map)
    else:
        raise BundleError("expected a diagnostic bundle directory or .zip archive")

    if (
        not isinstance(manifest, dict)
        or manifest.get("format") != BUNDLE_FORMAT
        or manifest.get("schema_version") != SCHEMA_VERSION
    ):
        raise BundleError("manifest.json is not a valid anyps5-diagnostic-bundle v1 manifest")

    expected_entries = []
    artifacts = manifest.get("artifacts")
    if not isinstance(artifacts, list):
        raise BundleError("manifest.json missing artifacts list")
    expected_entries.extend(artifacts)
    summary_entry = manifest.get("summary")
    if isinstance(summary_entry, dict):
        expected_entries.append(summary_entry)
    else:
        errors.append("manifest.json missing summary entry")

    expected_paths = {"manifest.json"}
    checked = 0
    for entry in expected_entries:
        rel = entry.get("path") if isinstance(entry, dict) else None
        if not is_safe_bundle_member(rel):
            errors.append(f"invalid manifest member path: {rel!r}")
            continue
        if rel in expected_paths:
            errors.append(f"duplicate manifest member: {rel}")
            continue
        expected_paths.add(rel)
        if rel not in present_names:
            errors.append(f"missing member: {rel}")
            continue
        content = reader(rel)
        checked += 1
        expected_size = entry.get("size_bytes")
        if type(expected_size) is not int or len(content) != expected_size:
            errors.append(f"size mismatch for {rel}: expected {expected_size}, got {len(content)}")
        expected_sha = entry.get("sha256")
        digest = sha256_hex(content)
        if not isinstance(expected_sha, str) or digest != expected_sha:
            errors.append(f"sha256 mismatch for {rel}")

    unexpected = sorted(present_names - expected_paths)
    for extra in unexpected:
        errors.append(f"unexpected file not listed in manifest: {extra}")

    return {
        "valid": not errors,
        "bundle_id": manifest.get("bundle_id"),
        "checked": checked,
        "errors": errors,
        "unexpected": unexpected,
    }


def build_parser():
    parser = argparse.ArgumentParser(
        description="Collect and redact AnyPS5 diagnostic artifacts into a verifiable directory or ZIP bundle."
    )
    parser.add_argument("--run-dir", type=Path, help="run or capture directory to auto-discover diagnostic artifacts")
    parser.add_argument("--report", type=Path, help="path to anyps5-report.json")
    parser.add_argument("--recipe", type=Path, help="path to companion anyps5-recipe.json")
    parser.add_argument("--trace", type=Path, help="path to trace capture (.json or .json.gz)")
    parser.add_argument("--summary", type=Path, help="path to aps5-summary.jsonl")
    parser.add_argument("--input-config", type=Path, help="path to anyps5-input.ini")
    parser.add_argument("--log", type=Path, help="path to emulator log (ANYPS5_LOG_FILE)")
    parser.add_argument("--stderr", type=Path, help="path to stderr log")
    parser.add_argument("--vulkan-log", type=Path, help="path to Vulkan validation layer output log")
    parser.add_argument("--extra", type=Path, action="append", default=[], help="extra text or JSON file to include")
    parser.add_argument("-o", "--output", type=Path, help="new output bundle directory or .zip file")
    parser.add_argument(
        "--format",
        choices=("auto", "dir", "zip"),
        default="auto",
        help="bundle output format (default: auto from extension)",
    )
    parser.add_argument("--no-env", action="store_true", help="omit redacted environment variable snapshot")
    parser.add_argument("--no-host", action="store_true", help="omit redacted host system snapshot")
    parser.add_argument("--title", help="optional short context note added to summary.md (redacted)")
    parser.add_argument(
        "--preview",
        action="store_true",
        help="show planned redacted bundle members, sizes, and redaction counts without writing",
    )
    parser.add_argument("--verify", type=Path, help="verify manifest.json and SHA-256 checksums of a bundle")
    parser.add_argument("--json", action="store_true", help="emit JSON output")
    return parser


def main(argv=None):
    for stream in (sys.stdout, sys.stderr):
        if hasattr(stream, "reconfigure"):
            stream.reconfigure(encoding="utf-8", errors="backslashreplace")
    parser = build_parser()
    args = parser.parse_args(argv)

    if args.verify is not None:
        try:
            report = verify_bundle(args.verify)
        except (OSError, BundleError, zipfile.BadZipFile) as error:
            if args.json:
                write_stdout(json.dumps({"valid": False, "errors": [str(error)]}, indent=2) + "\n")
            else:
                print(f"diag_bundle: {error}", file=sys.stderr)
            return 1
        if args.json:
            write_stdout(json.dumps(report, indent=2, sort_keys=True) + "\n")
        elif report["valid"]:
            write_stdout(
                f"verified {args.verify}: {report['checked']} files OK (bundle_id={report['bundle_id']})\n"
            )
        else:
            for item in report["errors"]:
                print(f"diag_bundle: {item}", file=sys.stderr)
        return 0 if report["valid"] else 1

    if not args.preview and args.output is None:
        parser.error("--output is required unless --preview or --verify is specified")

    try:
        identity = bug_report.identities()
        manifest, files = build_bundle_contents(
            identity=identity,
            run_dir=args.run_dir,
            report=args.report,
            recipe=args.recipe,
            trace=args.trace,
            summary=args.summary,
            input_config=args.input_config,
            log=args.log,
            stderr=args.stderr,
            vulkan_log=args.vulkan_log,
            extras=args.extra,
            environ=None if args.no_env else os.environ,
            include_host=not args.no_host,
            title=args.title,
        )
        if args.preview:
            if args.json:
                write_stdout(json.dumps(manifest, indent=2, sort_keys=True) + "\n")
            else:
                for entry in manifest["artifacts"]:
                    write_stdout(
                        f"{entry['path']} ({entry['size_bytes']} bytes, {entry['redactions']} redactions, "
                        f"sha256={entry['sha256'][:12]})\n"
                    )
                summary_info = manifest["summary"]
                write_stdout(
                    f"{summary_info['path']} ({summary_info['size_bytes']} bytes, "
                    f"sha256={summary_info['sha256'][:12]})\n"
                )
                write_stdout(f"manifest.json ({len(files['manifest.json'])} bytes)\n")
            return 0

        chosen_format = resolve_format(args.output, args.format)
        if chosen_format == "zip":
            written = write_zip_bundle(args.output, files)
        else:
            written = write_directory_bundle(args.output, files)
    except (OSError, ValueError, RecursionError) as error:
        message = str(error)
        if args.preview and not isinstance(error, bug_report.AmbiguousLogEncoding):
            message = "could not prepare the preview. Check the input artifacts."
        print(f"diag_bundle: {message}", file=sys.stderr)
        return 1

    if args.json:
        output_doc = {
            "output": str(written),
            "format": chosen_format,
            "bundle_id": manifest["bundle_id"],
            "artifacts": len(manifest["artifacts"]),
            "total_redactions": manifest["redaction"]["total_replacements"],
            "warnings": manifest["warnings"],
        }
        write_stdout(json.dumps(output_doc, indent=2, sort_keys=True) + "\n")
    else:
        write_stdout(
            f"wrote {chosen_format} bundle {written} (bundle_id={manifest['bundle_id']}, "
            f"{len(manifest['artifacts'])} artifacts, {manifest['redaction']['total_replacements']} redactions)\n"
        )
    return 0


if __name__ == "__main__":
    sys.exit(main())
