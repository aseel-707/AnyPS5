"""Explain why an AnyPS5 run stopped, aborted, or crashed from a run report and optional log."""

from __future__ import annotations

import argparse
import codecs
from collections import OrderedDict
import errno
import hashlib
import io
import json
import math
import os
from pathlib import Path
import re
import sys
from base64 import b64encode
from typing import Any


TOOLS_DIR = Path(__file__).resolve().parent
REPO_ROOT = TOOLS_DIR.parent
DEFAULT_PRX_ROOT = REPO_ROOT / "core" / "libs" / "prx"

if str(TOOLS_DIR) not in sys.path:
    sys.path.insert(0, str(TOOLS_DIR))

try:
    import nid_names as _nid_names
except Exception:
    _nid_names = None

try:
    import sce_error as _sce_error
except Exception:
    _sce_error = None

try:
    import run_report_summary as _run_report_summary
except Exception:
    _run_report_summary = None

try:
    import performance_compare as _performance_compare
except Exception:
    _performance_compare = None


FORMAT_NAME = "anyps5-crash-explanation"
SCHEMA_VERSION = 1
DEFAULT_MAX_EVIDENCE = 10
MAX_LOG_LINE_PREVIEW = 240

NID_SUFFIX = bytes([
    0x51, 0x8D, 0x64, 0xA6, 0x35, 0xDE, 0xD8, 0xC1,
    0xE6, 0xB0, 0x39, 0xB1, 0xC3, 0xE5, 0x52, 0x30,
])
NID_VALUE_RE = re.compile(r"[A-Za-z0-9+\-]{11}")
UNKNOWN_NID_RE = re.compile(r"\b(?:sce)?[Uu]nknown_([A-Za-z0-9+\-]{11})(?![A-Za-z0-9+\-])")
LABELED_NID_RE = re.compile(r"\bNID\s*[:=#]?\s*([A-Za-z0-9+\-]{11})(?![A-Za-z0-9+\-])", re.IGNORECASE)
ENCODED_NID_RE = re.compile(r"(?<![A-Za-z0-9+\-])([A-Za-z0-9+\-]{11})#[A-Za-z0-9+\-]{1,4}#[A-Za-z0-9+\-]{1,4}")
EXPORT_MACRO_NID_RE = re.compile(r'\bAPS5_EXPORT\s*\(\s*"([A-Za-z0-9+\-]{11})"')
DISAMBIG_SUFFIX_RE = re.compile(r"_nid_disambig[0-9]+$")

MISSING_CALL_RE = re.compile(
    r"Called\s+(?P<lib>libSce[A-Za-z0-9_.-]+|libc|libkernel)\s+(?P<fn>[A-Za-z0-9_.$]+),?\s+which is not implemented",
    re.IGNORECASE,
)
MISSING_SYMBOL_RE = re.compile(
    r"(?:NotImplemented(?:_nid_no_patch)?|not implemented|unresolved (?:symbol|export)|missing (?:export|function|prx|symbol))"
    r"[^\n]{0,80}?\b(?P<sym>(?:lib[A-Za-z0-9_.-]+(?:!|::))?(?:_{0,2}sce[A-Za-z0-9_]+|Unknown_[A-Za-z0-9+\-]{11}|_{1,2}Z[A-Za-z0-9_]+))",
    re.IGNORECASE,
)

SCE_HEX_RE = re.compile(r"\b0[xX](8[0-9A-Fa-f]{7})\b")
SCE_SIGNED_CONTEXT_RE = re.compile(
    r"(?:\berr(?:or)?|\brc|\bret(?:urn(?:ed)?)?|\bstatus|\bresult|\bcode|->|=)\s*[:=]?\s*(?P<num>-21[0-9]{8}|-20[0-9]{8}|-19[0-9]{8}|-18[0-9]{8})\b",
    re.IGNORECASE,
)
SCE_NAME_RE = re.compile(r"\bSCE_[A-Z0-9_]*ERROR[A-Z0-9_]*\b")

VUID_RE = re.compile(r"\b(VUID-[A-Za-z0-9_.:-]+|UNASSIGNED-[A-Za-z0-9_.:-]+)\b")
VK_ERROR_RE = re.compile(r"\b(VK_ERROR_[A-Z0-9_]+)\b")
VULKAN_VALIDATION_RE = re.compile(
    r"\b(?:VUID-|UNASSIGNED-|Validation Error:|VK_LAYER_KHRONOS_validation)\b",
    re.IGNORECASE,
)
VULKAN_OOM_RE = re.compile(
    r"\b(?:VK_ERROR_OUT_OF_DEVICE_MEMORY|VK_ERROR_OUT_OF_HOST_MEMORY)\b|out of (?:device|host|video) memory",
    re.IGNORECASE,
)
VULKAN_DEVICE_LOST_RE = re.compile(
    r"\bVK_ERROR_DEVICE_LOST\b|vulkan device lost|gpu (?:hang|reset|tdr)",
    re.IGNORECASE,
)
VULKAN_INIT_RE = re.compile(
    r"\b(?:VK_ERROR_INCOMPATIBLE_DRIVER|VK_ERROR_INITIALIZATION_FAILED|VK_ERROR_EXTENSION_NOT_PRESENT|"
    r"VK_ERROR_FEATURE_NOT_PRESENT|VK_ERROR_SURFACE_LOST_KHR|VK_ERROR_OUT_OF_DATE_KHR)\b|"
    r"vkCreate(?:Instance|Device|SwapchainKHR)\s+failed|no suitable vulkan",
    re.IGNORECASE,
)

AGC_BINDLESS_RE = re.compile(
    r"\bBindlessKeyRefusal\b|BindlessResolvers\.cpp|bindless (?:heap|key|entry|image mode|descriptor)|"
    r"border color table|T# matches no runtime mode|VK_EXT_image_view_min_lod|"
    r"opaque (?:white|black) border|sampler table entry",
    re.IGNORECASE,
)
AGC_BUDGET_RE = re.compile(
    r"overBudget|storage (?:budget|allocation limit)|host[- ]import budget|refused imports|"
    r"heap[- ]mirror budget|RequestStorageReclaim|APS5_DEVICE_LOCAL_BUDGET_MIB|APS5_HOST_IMPORT_MIB|"
    r"private memory guard|COMMIT_HEAD|budget exceeded",
    re.IGNORECASE,
)
AGC_FORMAT_RE = re.compile(
    r"not supported for (?:storage|sampled|color|depth|transfer) image|unsupported (?:image |texture |surface )?format|"
    r"ResolveTextureFormat|TextureFormat\.cpp|Format[0-9A-Za-z_]+ is not supported",
    re.IGNORECASE,
)
AGC_GENERAL_RE = re.compile(
    r"\bAGC graphics:|libSceAgcDriver",
    re.IGNORECASE,
)

SHADER_UNSUPPORTED_RE = re.compile(
    r"unsupported\s+(?:[A-Z0-9_]+\s+)?(?:instruction|opcode|shader)|shader recompiler|"
    r"core/shader/recompiler/|Translator/src/|"
    r"\b(?:VOP[123C]|SOP[12CKP]|SMEM|MUBUF|MTBUF|MIMG|FLAT|EXP|DS)\b[^\n]{0,60}\b(?:unsupported|unimplemented|unknown)\b|"
    r"SPIR-?V\s+(?:validation|compilation|translation)\s+(?:failed|error)",
    re.IGNORECASE,
)

WINDOWS_TLS_IMPORT_RE = re.compile(
    r"\b(?:TlsAlloc|TlsGetValue|TlsSetValue|_tls_index|_tls_array|LoadLibrary[AW]?|GetProcAddress|"
    r"STATUS_DLL_NOT_FOUND|STATUS_ENTRYPOINT_NOT_FOUND|STATUS_DLL_INIT_FAILED|STATUS_ORDINAL_NOT_FOUND|"
    r"STATUS_INVALID_IMAGE_FORMAT)\b|"
    r"\b0[xX](?:C0000135|C0000138|C0000139|C0000142|C000007B)\b|"
    r"(?:static\s+)?TLS\s+(?:slot|callback|index|exhausted|failed|mismatch)|"
    r"entry bridge|eager import|unresolved import|failed to load [^\n]{0,80}\.dll|loader lock",
    re.IGNORECASE,
)

ASSERT_OR_FAULT_RE = re.compile(
    r"\bGuestFault(?:_nid_no_patch)?\b|runtime assertion failed|assertion\s+.{0,80}\bfailed\b|"
    r"guest memory range is not mapped|GuestArenaStoreGuarded|std::terminate",
    re.IGNORECASE,
)

NATIVE_CRASH_RE = re.compile(
    r"\b(?:SIGSEGV|SIGBUS|SIGILL|SIGFPE|STATUS_ACCESS_VIOLATION|STATUS_STACK_OVERFLOW|"
    r"STATUS_ILLEGAL_INSTRUCTION|STATUS_STACK_BUFFER_OVERRUN)\b|"
    r"\b0[xX](?:C0000005|C00000FD|C000001D|C0000409|C0000094)\b|"
    r"access violation|segmentation fault|stack overflow",
    re.IGNORECASE,
)

WINDOWS_NTSTATUS = {
    0xC0000005: ("STATUS_ACCESS_VIOLATION", "native_crash", "Unhandled memory access violation"),
    0xC000001D: ("STATUS_ILLEGAL_INSTRUCTION", "native_crash", "Illegal CPU instruction executed"),
    0xC000007B: ("STATUS_INVALID_IMAGE_FORMAT", "windows_tls_import", "Invalid PE/DLL image format or architecture mismatch"),
    0xC0000094: ("STATUS_INTEGER_DIVIDE_BY_ZERO", "native_crash", "Integer division by zero"),
    0xC00000FD: ("STATUS_STACK_OVERFLOW", "native_crash", "Thread stack overflow"),
    0xC0000135: ("STATUS_DLL_NOT_FOUND", "windows_tls_import", "Required DLL could not be found by the Windows loader"),
    0xC0000138: ("STATUS_ORDINAL_NOT_FOUND", "windows_tls_import", "Required DLL ordinal was not found"),
    0xC0000139: ("STATUS_ENTRYPOINT_NOT_FOUND", "windows_tls_import", "Required DLL import/entry point was not found"),
    0xC0000142: ("STATUS_DLL_INIT_FAILED", "windows_tls_import", "DLL initialization (DllMain/TLS) failed"),
    0xC0000409: ("STATUS_STACK_BUFFER_OVERRUN", "native_crash", "Fast-fail / stack buffer overrun or abort"),
    0x80000003: ("STATUS_BREAKPOINT", "native_crash", "Unhandled breakpoint trap"),
    0x80000004: ("STATUS_SINGLE_STEP", "native_crash", "Unhandled single-step trap"),
}

POSIX_SIGNALS = {
    4: ("SIGILL", "native_crash", "Illegal instruction"),
    5: ("SIGTRAP", "native_crash", "Breakpoint or trace trap"),
    6: ("SIGABRT", "runtime_abort", "Process aborted (SIGABRT)"),
    7: ("SIGBUS", "native_crash", "Bus error (invalid/unaligned memory access)"),
    8: ("SIGFPE", "native_crash", "Arithmetic exception (SIGFPE)"),
    9: ("SIGKILL", "killed_or_recovered", "Process forcefully killed (SIGKILL / OOM killer)"),
    11: ("SIGSEGV", "native_crash", "Segmentation fault (invalid memory access)"),
    15: ("SIGTERM", "killed_or_recovered", "Termination signal received (SIGTERM)"),
}

FALLBACK_SCE_ERRORS = {
    0x80020001: ("SCE_KERNEL_ERROR_EPERM", "libkernel"),
    0x80020002: ("SCE_KERNEL_ERROR_ENOENT", "libkernel"),
    0x80020003: ("SCE_KERNEL_ERROR_ESRCH", "libkernel"),
    0x80020004: ("SCE_KERNEL_ERROR_EINTR", "libkernel"),
    0x80020005: ("SCE_KERNEL_ERROR_EIO", "libkernel"),
    0x80020009: ("SCE_KERNEL_ERROR_EBADF", "libkernel"),
    0x8002000B: ("SCE_KERNEL_ERROR_EDEADLK", "libkernel"),
    0x8002000C: ("SCE_KERNEL_ERROR_ENOMEM", "libkernel"),
    0x8002000D: ("SCE_KERNEL_ERROR_EACCES", "libkernel"),
    0x8002000E: ("SCE_KERNEL_ERROR_EFAULT", "libkernel"),
    0x80020010: ("SCE_KERNEL_ERROR_EBUSY", "libkernel"),
    0x80020011: ("SCE_KERNEL_ERROR_EEXIST", "libkernel"),
    0x80020016: ("SCE_KERNEL_ERROR_EINVAL", "libkernel"),
    0x8002001C: ("SCE_KERNEL_ERROR_ENOSPC", "libkernel"),
    0x80020023: ("SCE_KERNEL_ERROR_EAGAIN", "libkernel"),
    0x8002003C: ("SCE_KERNEL_ERROR_ETIMEDOUT", "libkernel"),
    0x8002004E: ("SCE_KERNEL_ERROR_ENOSYS", "libkernel"),
}

FALLBACK_FACILITIES = {
    0x002: ["libkernel"],
    0x029: ["libSceVideoOut"],
    0x026: ["libSceAudioOut"],
    0x055: ["libSceNpTrophy"],
    0x092: ["libScePad"],
    0x096: ["libSceUserService"],
    0x09F: ["libSceSaveData"],
    0x0B0: ["libSceFios2"],
}

CATEGORY_PRIORITY = {
    "missing_export": 100,
    "shader_unsupported_opcode": 95,
    "agc_refusal": 92,
    "vulkan_error": 90,
    "windows_tls_import": 88,
    "sce_error": 80,
    "runtime_assert": 75,
    "native_crash": 60,
    "killed_or_recovered": 50,
    "early_startup_failure": 45,
    "unclassified_failure": 40,
    "zero_present_clean_exit": 20,
    "clean_exit": 10,
}

CATEGORY_LABELS = {
    "missing_export": "Missing PRX / NID Export",
    "shader_unsupported_opcode": "Unsupported Shader Opcode / Recompiler Failure",
    "agc_refusal": "AGC Graphics Refusal / Format / Budget",
    "vulkan_error": "Vulkan Validation, OOM, or Device Failure",
    "windows_tls_import": "Windows Loader, TLS, or Import Resolution Issue",
    "sce_error": "SCE Error Code Failure",
    "runtime_assert": "Runtime Assertion or Guest Fault",
    "native_crash": "Unhandled Native Crash / Signal",
    "killed_or_recovered": "Process Killed or Recovered Checkpoint",
    "early_startup_failure": "Early Startup Failure (Before Metadata/GPU)",
    "unclassified_failure": "Unclassified Abort or Failure",
    "zero_present_clean_exit": "Clean Exit Without Presenting a Frame",
    "clean_exit": "Clean Exit",
}


def write_stdout(text: str) -> None:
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


def sanitize_inline(value: Any, *, fallback: str = "unknown") -> str:
    if not isinstance(value, str) or not value:
        return fallback
    cleaned = "".join(ch if ch.isprintable() and ch not in "\r\n\t" else " " for ch in value)
    return cleaned.strip() or fallback


def is_finite_number(value: Any) -> bool:
    if _run_report_summary is not None and hasattr(_run_report_summary, "is_finite_number"):
        return _run_report_summary.is_finite_number(value)
    return type(value) is int or (type(value) is float and math.isfinite(value))


def unique_json_object(pairs: list[tuple[str, Any]]) -> dict[str, Any]:
    if _performance_compare is not None and hasattr(_performance_compare, "unique_json_object"):
        return _performance_compare.unique_json_object(pairs)
    result: dict[str, Any] = {}
    for name, value in pairs:
        if name in result:
            raise ValueError(f"duplicate JSON field: {name!r}")
        result[name] = value
    return result


def validate_report(report: Any) -> None:
    if _run_report_summary is not None and hasattr(_run_report_summary, "validate_report"):
        _run_report_summary.validate_report(report)
    else:
        if (
            not isinstance(report, dict)
            or report.get("format") != "anyps5-report"
            or type(report.get("version")) is not int
            or report["version"] != 1
        ):
            raise ValueError("expected an AnyPS5 run report, version 1")
        for key in ("game", "system", "run", "coverage", "missing", "shaders", "truncated", "stop"):
            if not isinstance(report.get(key), dict):
                raise ValueError(f"report field {key!r} must be an object")
        for key in ("milestones", "missing", "shaders", "unsupported"):
            if type(report["coverage"].get(key)) is not bool:
                raise ValueError(f"report field 'coverage.{key}' must be a boolean")
        for key in ("recovered", "incomplete"):
            if type(report["run"].get(key)) is not bool:
                raise ValueError(f"report field 'run.{key}' must be a boolean")
    for section, key in (
        ("missing", "functions"),
        ("shaders", "unsupported"),
        ("shaders", "imageFormats"),
        ("shaders", "descriptors"),
    ):
        entries = report[section].get(key, [])
        if not isinstance(entries, list) or any(not isinstance(entry, dict) for entry in entries):
            raise ValueError(f"report field '{section}.{key}' must be an array of objects")


def load_report(path: Path) -> dict[str, Any]:
    try:
        raw = path.read_text(encoding="utf-8-sig")
    except (OSError, UnicodeError) as error:
        raise ValueError(f"{path}: could not read UTF-8 report: {error}") from error
    try:
        data = json.loads(raw, object_pairs_hook=unique_json_object)
    except (ValueError, RecursionError) as error:
        raise ValueError(f"{path}: invalid JSON: {error}") from error
    validate_report(data)
    return data


def load_log_lines(path: Path) -> list[str]:
    try:
        with path.open("rb") as raw:
            bom = raw.peek(4)[:4]
            if bom in (codecs.BOM_UTF32_LE, codecs.BOM_UTF32_BE):
                encoding = "utf-32"
            elif bom[:2] in (codecs.BOM_UTF16_LE, codecs.BOM_UTF16_BE):
                encoding = "utf-16"
            else:
                encoding = "utf-8-sig"
            with io.TextIOWrapper(raw, encoding=encoding, errors="replace") as stream:
                return [line.rstrip("\r\n") for line in stream]
    except OSError as error:
        raise ValueError(f"{path}: could not read log file: {error}") from error


def compute_nid(symbol: str) -> str:
    if _nid_names is not None and hasattr(_nid_names, "compute_nid"):
        return _nid_names.compute_nid(symbol)
    digest = hashlib.sha1(symbol.encode("utf-8") + NID_SUFFIX).digest()
    return b64encode(digest[:8][::-1], altchars=b"+-").decode("ascii").rstrip("=")


def strip_nid_postfix(name: str) -> str:
    if _nid_names is not None and hasattr(_nid_names, "strip_nid_postfix"):
        return _nid_names.strip_nid_postfix(name)
    return DISAMBIG_SUFFIX_RE.sub("", name.removesuffix("_nid_postfix"))


def read_nid_db(path: Path) -> dict[str, str]:
    if not path.is_file():
        return {}
    if _nid_names is not None and hasattr(_nid_names, "read_db"):
        try:
            return _nid_names.read_db(path)
        except OSError:
            return {}
    db: dict[str, str] = {}
    try:
        with path.open(encoding="utf-8-sig", errors="replace") as handle:
            for line in handle:
                parts = line.strip().split()
                if len(parts) >= 2 and not parts[0].startswith("#"):
                    nid, name = (part.split("#", 1)[0] for part in parts[:2])
                    if nid and name:
                        previous = db.setdefault(nid, name)
                        if previous != name and compute_nid(name) == nid and compute_nid(previous) != nid:
                            db[nid] = name
    except OSError:
        return {}
    return db


def scan_nid_locations(nids: set[str], prx_root: Path | None) -> dict[str, list[dict[str, str]]]:
    grouped: dict[str, list[dict[str, str]]] = {}
    if not nids or prx_root is None or not prx_root.is_dir():
        return grouped
    if _nid_names is not None:
        try:
            default_prx = getattr(_nid_names, "PRX", None)
            if default_prx is not None and prx_root.resolve() == Path(default_prx).resolve():
                rows = _nid_names.source_locations(nids)
                for row in rows:
                    grouped.setdefault(row["nid"], []).append({
                        "name": row["name"],
                        "path": row["path"],
                    })
                return grouped
            base_root = REPO_ROOT if prx_root.resolve() == DEFAULT_PRX_ROOT.resolve() else prx_root
            for path in _nid_names.source_files(prx_root):
                try:
                    text = path.read_text(encoding="utf-8", errors="replace")
                except OSError:
                    continue
                exports = set(_nid_names.source_aliases(text))
                names = [m.group(1) for m in _nid_names.source_definitions(text)]
                names.extend(_nid_names.source_assembly_definitions(text))
                names.extend(_nid_names.source_data_definitions(text))
                for name in names:
                    canonical = strip_nid_postfix(name)
                    if not canonical.endswith(("_nid_no_patch", "_nid_no_patch_cut")):
                        exports.add((compute_nid(canonical), name))
                try:
                    rel = path.relative_to(base_root).as_posix()
                except ValueError:
                    rel = path.as_posix()
                for nid, name in sorted(exports):
                    if nid in nids:
                        grouped.setdefault(nid, []).append({"name": name, "path": rel})
            return grouped
        except (OSError, ValueError):
            return grouped
    export_re = re.compile(r'\bAPS5_EXPORT\s*\(\s*"([A-Za-z0-9+\-]{11})"\s*,\s*([A-Za-z_][A-Za-z0-9_]*)\s*\)')
    vabi_re = re.compile(r"\bAPS5_VABI\s+([A-Za-z_][A-Za-z0-9_]*)\s*\(")
    for dirpath, dirnames, filenames in os.walk(prx_root):
        dirnames[:] = sorted(d for d in dirnames if d.lower() not in {"test", "tests"})
        for filename in sorted(filenames):
            if not filename.endswith(".cpp"):
                continue
            path = Path(dirpath) / filename
            try:
                text = path.read_text(encoding="utf-8", errors="replace")
            except OSError:
                continue
            try:
                rel = path.relative_to(prx_root).as_posix()
            except ValueError:
                rel = path.as_posix()
            for nid, name in export_re.findall(text):
                if nid in nids:
                    grouped.setdefault(nid, []).append({"name": name, "path": rel})
            for name in vabi_re.findall(text):
                canonical = strip_nid_postfix(name)
                if not canonical.endswith(("_nid_no_patch", "_nid_no_patch_cut")):
                    nid = compute_nid(canonical)
                    if nid in nids:
                        grouped.setdefault(nid, []).append({"name": name, "path": rel})
    return grouped


def to_signed_int32(value: int) -> int:
    if _sce_error is not None and hasattr(_sce_error, "to_signed_int32"):
        return _sce_error.to_signed_int32(value)
    unsigned = value & 0xFFFFFFFF
    return unsigned - 0x100000000 if unsigned & 0x80000000 else unsigned


def decode_sce_code(code: int) -> dict[str, Any]:
    if _sce_error is not None and hasattr(_sce_error, "decode_code"):
        return _sce_error.decode_code(code)
    unsigned = code & 0xFFFFFFFF
    return {
        "code": f"0x{unsigned:08X}",
        "unsigned": unsigned,
        "signed": to_signed_int32(unsigned),
        "is_error": bool(unsigned & 0x80000000),
        "category": (unsigned >> 28) & 0x7,
        "facility": f"0x{(unsigned >> 16) & 0x0FFF:03X}",
        "facility_prefix": f"0x{(unsigned >> 16) & 0xFFFF:04X}",
        "subcode": f"0x{unsigned & 0xFFFF:04X}",
    }


def resolve_sce_errors(
    codes: list[int],
    names: list[str],
    *,
    prx_root: Path | None = None,
    scan_repo: bool = True,
) -> list[dict[str, Any]]:
    unique_codes = list(OrderedDict.fromkeys(code & 0xFFFFFFFF for code in codes))
    unique_names = list(OrderedDict.fromkeys(names))
    if not unique_codes and not unique_names:
        return []

    definitions = None
    if scan_repo and _sce_error is not None and prx_root is not None and prx_root.is_dir():
        repo_root = REPO_ROOT if prx_root.resolve() == DEFAULT_PRX_ROOT.resolve() else prx_root
        try:
            definitions = _sce_error.scan_definitions(prx_root, repo_root)
        except OSError:
            definitions = None

    resolved: list[dict[str, Any]] = []
    seen_codes: set[int] = set()

    for code in unique_codes:
        seen_codes.add(code)
        decoded = decode_sce_code(code)
        matches: list[dict[str, Any]] = []
        facility_libraries: list[str] = []
        if definitions is not None:
            result = _sce_error.query_code(definitions, code)
            matches = result["matches"]
            facility_libraries = result["facility_libraries"]
        else:
            fallback = FALLBACK_SCE_ERRORS.get(code)
            if fallback is not None:
                matches = [{"name": fallback[0], "library": fallback[1], "path": None, "line": None}]
            facility_int = (code >> 16) & 0x0FFF
            facility_libraries = list(FALLBACK_FACILITIES.get(facility_int, []))
        resolved.append({
            "code": decoded["code"],
            "signed": decoded["signed"],
            "facility": decoded["facility"],
            "subcode": decoded["subcode"],
            "names": list(OrderedDict.fromkeys(item["name"] for item in matches)),
            "facility_libraries": facility_libraries,
            "matches": [
                {
                    "name": item["name"],
                    "library": item["library"],
                    "path": item.get("path"),
                    "line": item.get("line"),
                }
                for item in matches[:5]
            ],
        })

    for name in unique_names:
        if any(name in entry["names"] for entry in resolved):
            continue
        matches = []
        if definitions is not None:
            result = _sce_error.query_name(definitions, name)
            exact = [item for item in result["matches"] if item["name"] == name]
            matches = exact or result["matches"][:3]
        else:
            for code, (fb_name, fb_lib) in FALLBACK_SCE_ERRORS.items():
                if fb_name == name:
                    matches = [{"code": f"0x{code:08X}", "signed": to_signed_int32(code), "name": fb_name, "library": fb_lib}]
                    break
        if matches:
            first = matches[0]
            code_val = int(first["code"], 16)
            if code_val in seen_codes:
                continue
            seen_codes.add(code_val)
            decoded = decode_sce_code(code_val)
            resolved.append({
                "code": decoded["code"],
                "signed": decoded["signed"],
                "facility": decoded["facility"],
                "subcode": decoded["subcode"],
                "names": list(OrderedDict.fromkeys(item["name"] for item in matches)),
                "facility_libraries": sorted({item["library"] for item in matches if item.get("library")}),
                "matches": [
                    {
                        "name": item["name"],
                        "library": item["library"],
                        "path": item.get("path"),
                        "line": item.get("line"),
                    }
                    for item in matches[:5]
                ],
            })
        else:
            resolved.append({
                "code": None,
                "signed": None,
                "facility": None,
                "subcode": None,
                "names": [name],
                "facility_libraries": [],
                "matches": [],
            })

    return resolved


def resolve_nids(
    items: list[dict[str, Any]],
    *,
    prx_root: Path | None = None,
    nid_db: Path | None = None,
    scan_repo: bool = True,
) -> list[dict[str, Any]]:
    if not items:
        return []
    normalized: list[dict[str, Any]] = []
    by_nid: dict[str, dict[str, Any]] = {}
    seen_without_nid: set[tuple[str | None, str | None]] = set()
    nids_to_lookup: set[str] = set()

    for item in items:
        raw_nid = item.get("nid")
        symbol = item.get("symbol")
        library = item.get("library")
        nid = raw_nid
        if nid is None and isinstance(symbol, str) and symbol:
            unknown_match = UNKNOWN_NID_RE.search(symbol)
            if unknown_match:
                nid = unknown_match.group(1)
            else:
                canonical = strip_nid_postfix(symbol)
                if canonical and not canonical.endswith(("_nid_no_patch", "_nid_no_patch_cut")):
                    nid = compute_nid(canonical)
        if isinstance(nid, str) and NID_VALUE_RE.fullmatch(nid):
            nids_to_lookup.add(nid)
            existing = by_nid.get(nid)
            if existing is not None:
                if existing["library"] is None and library is not None:
                    existing["library"] = library
                if (
                    (existing["symbol"] is None or str(existing["symbol"]).lower().startswith("unknown_"))
                    and symbol
                    and not str(symbol).lower().startswith("unknown_")
                ):
                    existing["symbol"] = symbol
                if existing["calls"] is None and item.get("calls") is not None:
                    existing["calls"] = item.get("calls")
                if not existing["callers"] and item.get("callers"):
                    existing["callers"] = item.get("callers")
                continue
            entry = {
                "library": library,
                "symbol": symbol,
                "nid": nid,
                "calls": item.get("calls"),
                "callers": item.get("callers") or [],
            }
            by_nid[nid] = entry
            normalized.append(entry)
        else:
            key = (library, symbol)
            if key in seen_without_nid:
                continue
            seen_without_nid.add(key)
            normalized.append({
                "library": library,
                "symbol": symbol,
                "nid": None,
                "calls": item.get("calls"),
                "callers": item.get("callers") or [],
            })

    db_path = nid_db
    if db_path is None and _nid_names is not None:
        env_db = os.environ.get("ANYPS5_NID_DB")
        if env_db:
            db_path = Path(env_db)
        else:
            cache_path = getattr(_nid_names, "DEFAULT_CACHE", None)
            if cache_path is not None and Path(cache_path).is_file():
                db_path = Path(cache_path)
    db = read_nid_db(db_path) if db_path is not None else {}
    locations = scan_nid_locations(nids_to_lookup, prx_root) if scan_repo else {}

    resolved: list[dict[str, Any]] = []
    for entry in normalized:
        nid = entry["nid"]
        db_name = db.get(nid) if nid else None
        repo_locs = locations.get(nid, []) if nid else []
        resolved.append({
            "library": entry["library"],
            "symbol": entry["symbol"],
            "nid": nid,
            "db_name": db_name,
            "repo_locations": repo_locs[:5],
            "calls": entry["calls"],
            "callers": entry["callers"],
        })
    return resolved


def decode_exit_code(exit_code: Any, os_name: str | None) -> dict[str, Any] | None:
    if type(exit_code) is not int:
        return None
    if exit_code == 0:
        return {"code": 0, "hex": "0x00000000", "kind": "clean", "name": "EXIT_SUCCESS", "detail": "Normal zero exit"}
    unsigned = exit_code & 0xFFFFFFFF
    if (exit_code < 0 or exit_code >= 0x80000000) and unsigned in WINDOWS_NTSTATUS:
        name, category, detail = WINDOWS_NTSTATUS[unsigned]
        return {
            "code": exit_code,
            "unsigned": unsigned,
            "hex": f"0x{unsigned:08X}",
            "kind": "ntstatus",
            "name": name,
            "category_hint": category,
            "detail": detail,
        }
    if os_name != "windows":
        sig = None
        if 129 <= exit_code <= 192:
            sig = exit_code - 128
        elif -64 <= exit_code <= -1:
            sig = -exit_code
        if sig in POSIX_SIGNALS:
            name, category, detail = POSIX_SIGNALS[sig]
            return {
                "code": exit_code,
                "signal": sig,
                "kind": "signal",
                "name": name,
                "category_hint": category,
                "detail": detail,
            }
    if os_name == "windows" and exit_code == 3:
        return {
            "code": 3,
            "hex": "0x00000003",
            "kind": "crt_abort",
            "name": "STATUS_CRT_ABORT",
            "category_hint": "runtime_abort",
            "detail": "Windows CRT abort() exit code (3)",
        }
    return {
        "code": exit_code,
        "hex": f"0x{unsigned:08X}",
        "kind": "numeric",
        "name": f"EXIT_{exit_code}",
        "category_hint": None,
        "detail": f"Non-zero exit code {exit_code}",
    }


def extract_nids_and_symbols_from_text(text: str) -> tuple[list[dict[str, Any]], bool]:
    items: list[dict[str, Any]] = []
    missing_cue = False

    for match in MISSING_CALL_RE.finditer(text):
        missing_cue = True
        items.append({"library": match.group("lib"), "symbol": match.group("fn")})

    for match in MISSING_SYMBOL_RE.finditer(text):
        missing_cue = True
        raw = match.group("sym")
        if "!" in raw:
            lib, fn = raw.split("!", 1)
        elif "::" in raw:
            lib, fn = raw.split("::", 1)
        else:
            lib, fn = None, raw
        items.append({"library": lib, "symbol": fn})

    for match in UNKNOWN_NID_RE.finditer(text):
        items.append({"library": None, "symbol": match.group(0), "nid": match.group(1)})
    for match in LABELED_NID_RE.finditer(text):
        items.append({"library": None, "symbol": None, "nid": match.group(1)})
    for match in ENCODED_NID_RE.finditer(text):
        items.append({"library": None, "symbol": None, "nid": match.group(1)})
    for match in EXPORT_MACRO_NID_RE.finditer(text):
        items.append({"library": None, "symbol": None, "nid": match.group(1)})

    return items, missing_cue


def extract_sce_errors_from_text(text: str) -> tuple[list[int], list[str]]:
    codes: list[int] = []
    names: list[str] = []
    for match in SCE_HEX_RE.finditer(text):
        value = int(match.group(1), 16)
        if 0x80000000 < value <= 0x8FFFFFFF and value not in (0x80000003, 0x80000004):
            codes.append(value)
    for match in SCE_SIGNED_CONTEXT_RE.finditer(text):
        raw_int = int(match.group("num"), 10)
        unsigned = raw_int & 0xFFFFFFFF
        if 0x80000000 < unsigned <= 0x8FFFFFFF and unsigned not in (0x80000003, 0x80000004):
            codes.append(unsigned)
    for match in SCE_NAME_RE.finditer(text):
        names.append(match.group(0))
    return codes, names


def classify_text_signal(text: str) -> list[tuple[str, str | None, str, str]]:
    hits: list[tuple[str, str | None, str, str]] = []

    if MISSING_CALL_RE.search(text) or MISSING_SYMBOL_RE.search(text):
        hits.append(("missing_export", "unimplemented_prx_export", "high", "Unimplemented PRX/NID function call detected"))

    if VULKAN_OOM_RE.search(text):
        hits.append(("vulkan_error", "vulkan_oom", "high", "Vulkan out-of-memory error detected"))
    if VULKAN_DEVICE_LOST_RE.search(text):
        hits.append(("vulkan_error", "vulkan_device_lost", "high", "Vulkan device lost / GPU hang detected"))
    if VULKAN_VALIDATION_RE.search(text):
        hits.append(("vulkan_error", "vulkan_validation", "high", "Vulkan validation layer error detected"))
    if VULKAN_INIT_RE.search(text):
        hits.append(("vulkan_error", "vulkan_init_or_driver", "high", "Vulkan driver, extension, or device initialization error detected"))

    if AGC_BINDLESS_RE.search(text):
        hits.append(("agc_refusal", "agc_bindless", "high", "AGC bindless descriptor/sampler refusal detected"))
    if AGC_BUDGET_RE.search(text):
        hits.append(("agc_refusal", "agc_budget", "high", "AGC storage/host-import/memory budget pressure or refusal detected"))
    if AGC_FORMAT_RE.search(text):
        hits.append(("agc_refusal", "agc_unsupported_format", "high", "AGC unsupported image/surface format refusal detected"))
    if AGC_GENERAL_RE.search(text) and not any(cat == "agc_refusal" for cat, *_ in hits):
        hits.append(("agc_refusal", "agc_general", "medium", "AGC graphics driver error detected"))

    if SHADER_UNSUPPORTED_RE.search(text):
        hits.append(("shader_unsupported_opcode", "unsupported_instruction", "high", "Shader recompiler unsupported opcode or translation failure detected"))

    if WINDOWS_TLS_IMPORT_RE.search(text):
        hits.append(("windows_tls_import", "windows_loader_or_tls", "high", "Windows DLL loader, import resolution, or TLS failure detected"))

    if ASSERT_OR_FAULT_RE.search(text):
        hits.append(("runtime_assert", "assert_or_guest_fault", "high", "Runtime assertion or GuestFault detected"))

    if NATIVE_CRASH_RE.search(text):
        hits.append(("native_crash", "signal_or_exception", "high", "Native crash / unhandled exception detected"))

    sce_codes, sce_names = extract_sce_errors_from_text(text)
    if sce_codes or sce_names:
        hits.append(("sce_error", "sce_error_code", "medium", "PlayStation SCE error code reported"))

    return hits


def build_next_steps(
    verdict: dict[str, Any],
    context: dict[str, Any],
    resolved_nids: list[dict[str, Any]],
    resolved_sce: list[dict[str, Any]],
    evidence: dict[str, Any],
    warnings: list[str],
) -> list[str]:
    category = verdict["category"]
    subcategory = verdict.get("subcategory")
    steps: list[str] = []

    if category == "missing_export":
        first = resolved_nids[0] if resolved_nids else None
        if first and first.get("symbol") and not str(first["symbol"]).lower().startswith("unknown_"):
            steps.append(f"Check open PRs for overlap before implementing: python3 tools/pr_overlap.py --names {first['symbol']}")
        if first and first.get("nid"):
            steps.append(f"Resolve or locate the NID export locally: python3 tools/nid_names.py --where --nid {first['nid']}")
            if not first.get("db_name") and (not first.get("symbol") or str(first["symbol"]).lower().startswith("unknown_")):
                steps.append(f"Look up the NID in a local aerolib CSV: python3 tools/nid_names.py --nid {first['nid']} --offline")
        lib = first.get("library") if first else None
        if lib:
            steps.append(f"Inspect {lib} under core/libs/prx/{lib}/ and check docs/dev/debt/{lib}.md for known gaps.")
        else:
            steps.append("Inspect the calling PRX library under core/libs/prx/ and docs/dev/debt/ for existing stub notes.")
        if context.get("stop") and context["stop"].get("source"):
            steps.append(f"Verify the stop site at {context['stop']['source']} on the current revision.")

    elif category == "shader_unsupported_opcode":
        unsupported = evidence.get("unsupported_shaders") or []
        if unsupported:
            top = unsupported[0]
            enc = top.get("encoding") or "shader"
            op = top.get("opcode") or top.get("opcodeValue") or "unknown"
            steps.append(f"Inspect translator coverage for {enc} opcode {op} under core/shader/recompiler/Translator/src/.")
        else:
            steps.append("Inspect core/shader/recompiler/Translator/src/ for the failing instruction or SPIR-V lowering path.")
        steps.append(
            "Reproduce with ANYPS5_NO_SHADER_CACHE=1, ANYPS5_REQUIRE_VULKAN=1, and VK_INSTANCE_LAYERS=VK_LAYER_KHRONOS_validation."
        )

    elif category == "agc_refusal":
        if subcategory == "agc_unsupported_format":
            steps.append("Inspect core/libs/prx/libSceAgcDriver/Graphics/src/TextureFormat.cpp and verify Vulkan format feature support on the target GPU/driver.")
            steps.append("Check rejected imageFormats/descriptors in the run report against host GPU Vulkan capabilities.")
        elif subcategory == "agc_bindless":
            steps.append("Inspect core/libs/prx/libSceAgcDriver/Graphics/src/BindlessResolvers.cpp for the refusal condition (sampler border table, min LOD, storage/MSAA bindless).")
            steps.append("Verify whether the host GPU/driver exposes VK_EXT_image_view_min_lod and required bindless descriptor indexing features.")
        elif subcategory == "agc_budget":
            steps.append("Review VRAM/RAM budget settings (APS5_DEVICE_LOCAL_BUDGET_MIB, APS5_HOST_IMPORT_MIB) and docs/dev/knowledge/memory.md.")
            steps.append("Check host private commit against the 17.5 GB memory guard and inspect storage-cache evictions with tools/trace_digest.py.")
        else:
            steps.append("Inspect the AGC driver stop site under core/libs/prx/libSceAgcDriver/Graphics/src/ and reproduce with Vulkan validation enabled.")
        steps.append("Compare GPU validation logs with ANYPS5_REQUIRE_VULKAN=1 and VK_INSTANCE_LAYERS=VK_LAYER_KHRONOS_validation.")

    elif category == "vulkan_error":
        vuids = evidence.get("vulkan_vuids") or []
        if any("VkDeviceCreateInfo-pNext-pNext" in v for v in vuids):
            steps.append("Upgrade the Vulkan validation layer to 1.4.335+ (matching 3rdparty/Vulkan-Headers VK_HEADER_VERSION) to eliminate spurious pNext validation errors.")
        if subcategory == "vulkan_oom":
            steps.append("Lower VRAM/host-import pressure (check APS5_DEVICE_LOCAL_BUDGET_MIB and APS5_HOST_IMPORT_MIB) and inspect device_allocations in aps5-summary.jsonl.")
        elif subcategory == "vulkan_device_lost":
            steps.append("Capture a minimal repro with VK_INSTANCE_LAYERS=VK_LAYER_KHRONOS_validation and VK_LOADER_DEBUG=layer to check for synchronization or invalid descriptor hazards before device loss.")
        elif subcategory == "vulkan_validation":
            steps.append("Fix the earliest VUID validation error first; later VUIDs and crashes are often cascading effects.")
        else:
            steps.append("Update the GPU Vulkan driver and verify device creation with ANYPS5_REQUIRE_VULKAN=1 and VK_LOADER_DEBUG=layer.")

    elif category == "windows_tls_import":
        steps.append("Run the Windows/Linux import audit check: ctest --test-dir build -R '^guest_import_audit$' --no-tests=error -V (and python3 tools/import_audit.py).")
        steps.append("Verify all required PRX runtime DLLs are next to the relinked executable and built from the same commit/relinker.")
        steps.append("If failing during DllMain or TLS setup, check Windows static TLS slot usage and entry-bridge eager import resolution.")

    elif category == "sce_error":
        if resolved_sce:
            first_code = resolved_sce[0].get("code") or (resolved_sce[0].get("names") or [""])[0]
            if first_code:
                steps.append(f"Inspect definitions and owning PRX libraries: python3 tools/sce_error.py {first_code}")
            libs = resolved_sce[0].get("facility_libraries") or []
            if libs:
                steps.append(f"Check {', '.join(libs)} implementation under core/libs/prx/ and docs/dev/debt/ for console-verified error behaviour.")
        else:
            steps.append("Decode the SCE error code with python3 tools/sce_error.py <code>.")
        steps.append("Correlate the SCE error with surrounding stderr lines to determine whether the guest aborted directly on this return value.")

    elif category == "runtime_assert":
        stop = context.get("stop") or {}
        if stop.get("source"):
            steps.append(f"Inspect the assertion/fault site at {stop['source']} on the reported commit.")
        steps.append("Capture a memory mapping log and inspect faulting addresses with python3 tools/memory_trace_address.py.")
        steps.append("Run python3 tools/diagnostics.py guide --input <artifact> --compact for structured follow-up checks.")

    elif category == "native_crash":
        steps.append("Capture stderr with ANYPS5_LOG_FILE and a native stack trace (debugger/minidump/core dump) to locate the faulting instruction.")
        steps.append("If a guest memory access faulted, inspect mappings with python3 tools/memory_trace_address.py.")
        steps.append("Re-run with tools/diagnostics.py guide --input <artifact> --compact to combine report, trace, and log evidence.")

    elif category == "killed_or_recovered":
        steps.append("Check whether the OS OOM killer, the 17.5 GB Windows private memory guard, or a timeout terminated the process.")
        steps.append("Re-run with ANYPS5_LOG_FILE set so stderr output leading up to termination is preserved.")

    elif category == "early_startup_failure":
        steps.append("Re-run with ANYPS5_LOG_FILE set to capture early loader/Vulkan initialization errors before metadata setup.")
        steps.append("Verify relinked binary dependencies and GPU Vulkan availability (ANYPS5_REQUIRE_VULKAN=1).")

    elif category == "zero_present_clean_exit":
        steps.append("Confirm whether the user/harness closed the window early (quit-requested) or the title exited on an early check.")
        steps.append("Re-run with ANYPS5_LOG_FILE enabled to check for non-fatal SCE errors or missing assets logged before exit.")

    elif category == "clean_exit":
        steps.append("No crash or abort was recorded; review any warnings or secondary observations if visual/audio issues occurred.")

    else:
        steps.append("Re-run with ANYPS5_LOG_FILE set and pass both anyps5-report.json and the log to crash_explainer.py.")
        steps.append("Run python3 tools/diagnostics.py guide --input <artifact> --compact for a guided checklist.")

    if warnings:
        steps.append("Note the report completeness warnings above before ruling out additional unrecorded causes.")

    return list(OrderedDict.fromkeys(steps))


def explain_run(
    report: dict[str, Any] | None = None,
    *,
    log_lines: list[str] | None = None,
    log_text: str | None = None,
    prx_root: Path | None = DEFAULT_PRX_ROOT,
    nid_db: Path | None = None,
    scan_repo: bool = True,
    max_evidence: int = DEFAULT_MAX_EVIDENCE,
) -> dict[str, Any]:
    if report is None and log_lines is None and log_text is None:
        raise ValueError("provide a run report, a log, or both")
    if type(max_evidence) is not int or max_evidence <= 0:
        raise ValueError("max_evidence must be a positive integer")
    if report is not None:
        validate_report(report)
    if log_lines is None and log_text is not None:
        log_lines = log_text.splitlines()

    sources: list[str] = []
    if report is not None:
        sources.append("report")
    if log_lines is not None:
        sources.append("log")

    warnings: list[str] = []
    findings: list[dict[str, Any]] = []
    nid_candidates: list[dict[str, Any]] = []
    sce_code_candidates: list[int] = []
    sce_name_candidates: list[str] = []
    vulkan_vuids: list[str] = []
    vulkan_errors: list[str] = []
    log_matches: list[dict[str, Any]] = []
    missing_functions_evidence: list[dict[str, Any]] = []
    unsupported_shaders_evidence: list[dict[str, Any]] = []
    rejected_formats_evidence: list[dict[str, Any]] = []
    rejected_descriptors_evidence: list[dict[str, Any]] = []
    omitted: dict[str, int] = {}

    context: dict[str, Any] = {
        "sources": sources,
        "generated": None,
        "build": None,
        "game": None,
        "system": None,
        "run": None,
        "stop": None,
    }

    os_name: str | None = None
    exit_code_info: dict[str, Any] | None = None

    if report is not None:
        anyps5 = report.get("anyps5") if isinstance(report.get("anyps5"), dict) else {}
        game = report["game"]
        system = report["system"]
        run = report["run"]
        coverage = report["coverage"]
        truncated = report["truncated"]
        shaders = report["shaders"]
        stop = report["stop"]
        os_name = system.get("os") if isinstance(system.get("os"), str) else None
        exit_code_info = decode_exit_code(run.get("exitCode"), os_name)

        gpu = system.get("gpu") if isinstance(system.get("gpu"), dict) else None
        frames_presented = run.get("framesPresented") if type(run.get("framesPresented")) is int else None
        context.update({
            "generated": sanitize_inline(report.get("generated")) if report.get("generated") is not None else None,
            "build": {
                "release": sanitize_inline(anyps5.get("release")) if anyps5.get("release") is not None else None,
                "commit": sanitize_inline(anyps5.get("commit")) if anyps5.get("commit") is not None else None,
                "modified": anyps5.get("modified") if type(anyps5.get("modified")) is bool else None,
            } if anyps5 else None,
            "game": {
                "name": sanitize_inline(game.get("name")) if game.get("name") is not None else None,
                "title_id": sanitize_inline(game.get("titleId")) if game.get("titleId") is not None else None,
                "content_version": sanitize_inline(game.get("contentVersion")) if game.get("contentVersion") is not None else None,
            },
            "system": {
                "os": os_name,
                "os_version": sanitize_inline(system.get("osVersion")) if system.get("osVersion") is not None else None,
                "cpu": sanitize_inline(system.get("cpu")) if system.get("cpu") is not None else None,
                "ram_gib": system.get("ramGiB") if is_finite_number(system.get("ramGiB")) else None,
                "gpu": {
                    "vendor": sanitize_inline(gpu.get("vendor")) if gpu.get("vendor") is not None else None,
                    "name": sanitize_inline(gpu.get("name")) if gpu.get("name") is not None else None,
                    "driver": sanitize_inline(gpu.get("driver")) if gpu.get("driver") is not None else None,
                    "vulkan": sanitize_inline(gpu.get("vulkan")) if gpu.get("vulkan") is not None else None,
                } if gpu is not None else None,
            },
            "run": {
                "exit": sanitize_inline(run.get("exit")),
                "exit_code": run.get("exitCode") if is_finite_number(run.get("exitCode")) else None,
                "exit_code_info": exit_code_info,
                "stage": sanitize_inline(run.get("stage")),
                "seconds": run.get("seconds") if is_finite_number(run.get("seconds")) else None,
                "frames_presented": frames_presented,
                "average_fps": run.get("averageFps") if is_finite_number(run.get("averageFps")) else None,
                "recovered": run["recovered"],
                "incomplete": run["incomplete"],
            },
            "stop": {
                "kind": sanitize_inline(stop.get("kind")),
                "reason": sanitize_inline(stop.get("reason")),
                "message": sanitize_inline(stop.get("message")),
                "source": sanitize_inline(stop.get("source")) if stop.get("source") is not None else None,
            },
        })

        if run["recovered"]:
            warnings.append("Recovered checkpoint report: the process terminated before writing its normal report.")
        if run["incomplete"]:
            warnings.append("Report is marked incomplete: one or more runtime observations were dropped.")
        for cov_key in ("milestones", "missing", "shaders", "unsupported", "imageFormats", "descriptors"):
            if coverage.get(cov_key) is False:
                warnings.append(f"Coverage flag '{cov_key}' is off; empty data in that section does not prove absence.")
        for trunc_key, trunc_val in truncated.items():
            if type(trunc_val) is int and trunc_val > 0:
                omitted[f"report_truncated_{trunc_key}"] = trunc_val
                warnings.append(f"Report list '{trunc_key}' was truncated ({trunc_val} entries omitted by runtime).")

        missing_entries = report["missing"].get("functions", [])
        for entry in missing_entries[:max_evidence]:
            rec = {
                "library": sanitize_inline(entry.get("library")) if entry.get("library") is not None else None,
                "name": sanitize_inline(entry.get("name")),
                "calls": entry.get("calls") if type(entry.get("calls")) is int else None,
                "callers": [sanitize_inline(c) for c in entry.get("callers", []) if isinstance(c, str)][:8],
            }
            missing_functions_evidence.append(rec)
            nid_candidates.append({
                "library": rec["library"],
                "symbol": rec["name"],
                "calls": rec["calls"],
                "callers": rec["callers"],
            })
        if len(missing_entries) > max_evidence:
            omitted["missing_functions"] = len(missing_entries) - max_evidence

        unsupported_entries = shaders.get("unsupported", [])
        for entry in unsupported_entries[:max_evidence]:
            unsupported_shaders_evidence.append({
                "encoding": sanitize_inline(entry.get("encoding")) if entry.get("encoding") is not None else None,
                "opcode": sanitize_inline(entry.get("opcode")) if entry.get("opcode") is not None else None,
                "opcodeValue": entry.get("opcodeValue") if type(entry.get("opcodeValue")) is int else None,
                "modifiers": [sanitize_inline(m) for m in entry.get("modifiers", [])] if isinstance(entry.get("modifiers"), list) else None,
                "count": entry.get("count") if type(entry.get("count")) is int else None,
            })
        if len(unsupported_entries) > max_evidence:
            omitted["unsupported_shaders"] = len(unsupported_entries) - max_evidence

        rejected_formats = [item for item in shaders.get("imageFormats", []) if item.get("status") == "rejected"]
        for entry in rejected_formats[:max_evidence]:
            rejected_formats_evidence.append({
                "format": entry.get("format") if type(entry.get("format")) is int else None,
                "name": sanitize_inline(entry.get("name")) if entry.get("name") is not None else None,
                "usage": sanitize_inline(entry.get("usage")),
                "count": entry.get("count") if type(entry.get("count")) is int else None,
            })
        if len(rejected_formats) > max_evidence:
            omitted["rejected_formats"] = len(rejected_formats) - max_evidence

        rejected_descriptors = [item for item in shaders.get("descriptors", []) if item.get("status") == "rejected"]
        for entry in rejected_descriptors[:max_evidence]:
            rejected_descriptors_evidence.append({
                "type": sanitize_inline(entry.get("type")),
                "usage": sanitize_inline(entry.get("usage")),
                "count": entry.get("count") if type(entry.get("count")) is int else None,
            })
        if len(rejected_descriptors) > max_evidence:
            omitted["rejected_descriptors"] = len(rejected_descriptors) - max_evidence

        stop_kind = stop.get("kind")
        stop_reason = stop.get("reason")
        stop_message = stop.get("message") or ""
        stop_source = stop.get("source") or ""
        stop_combined = f"{stop_source} {stop_message}".strip()

        msg_nids, _ = extract_nids_and_symbols_from_text(stop_combined)
        nid_candidates.extend(msg_nids)
        msg_codes, msg_names = extract_sce_errors_from_text(stop_combined)
        sce_code_candidates.extend(msg_codes)
        sce_name_candidates.extend(msg_names)
        vulkan_vuids.extend(VUID_RE.findall(stop_combined))
        vulkan_errors.extend(VK_ERROR_RE.findall(stop_combined))

        if stop_kind == "missing-function":
            findings.append({
                "category": "missing_export",
                "subcategory": "unimplemented_prx_export",
                "severity": "high",
                "confidence": "high",
                "source": "report.stop",
                "summary": sanitize_inline(stop_message),
                "details": {"stop_source": sanitize_inline(stop_source) if stop_source else None},
            })
        elif stop_kind == "unsupported-shader":
            findings.append({
                "category": "shader_unsupported_opcode",
                "subcategory": "unsupported_instruction",
                "severity": "high",
                "confidence": "high",
                "source": "report.stop",
                "summary": sanitize_inline(stop_message),
                "details": {"stop_source": sanitize_inline(stop_source) if stop_source else None},
            })
        elif stop_kind == "unsupported-format":
            findings.append({
                "category": "agc_refusal",
                "subcategory": "agc_unsupported_format",
                "severity": "high",
                "confidence": "high",
                "source": "report.stop",
                "summary": sanitize_inline(stop_message),
                "details": {"stop_source": sanitize_inline(stop_source) if stop_source else None},
            })
        elif stop_kind == "assert":
            findings.append({
                "category": "runtime_assert",
                "subcategory": "assert_or_guest_fault",
                "severity": "high",
                "confidence": "high",
                "source": "report.stop",
                "summary": sanitize_inline(stop_message),
                "details": {"stop_source": sanitize_inline(stop_source) if stop_source else None},
            })
        elif stop_kind == "crash":
            if exit_code_info and exit_code_info.get("category_hint") == "windows_tls_import":
                findings.append({
                    "category": "windows_tls_import",
                    "subcategory": exit_code_info["name"].lower(),
                    "severity": "critical",
                    "confidence": "high",
                    "source": "report.run.exitCode",
                    "summary": f"{exit_code_info['name']} ({exit_code_info['hex']}): {exit_code_info['detail']}",
                    "details": exit_code_info,
                })
            else:
                findings.append({
                    "category": "native_crash",
                    "subcategory": exit_code_info["name"].lower() if exit_code_info and exit_code_info.get("kind") in ("ntstatus", "signal") else "unhandled_crash",
                    "severity": "critical",
                    "confidence": "high",
                    "source": "report.stop",
                    "summary": sanitize_inline(stop_message),
                    "details": {"exit_code_info": exit_code_info, "stop_source": sanitize_inline(stop_source) if stop_source else None},
                })
        elif stop_kind == "none":
            if coverage.get("milestones") and frames_presented == 0:
                findings.append({
                    "category": "zero_present_clean_exit",
                    "subcategory": sanitize_inline(stop_reason),
                    "severity": "info",
                    "confidence": "medium",
                    "source": "report.run",
                    "summary": f"Clean exit ({sanitize_inline(stop_reason)}) at stage '{sanitize_inline(run.get('stage'))}' with 0 frames presented.",
                    "details": {"stage": sanitize_inline(run.get("stage")), "reason": sanitize_inline(stop_reason)},
                })
            else:
                findings.append({
                    "category": "clean_exit",
                    "subcategory": sanitize_inline(stop_reason),
                    "severity": "none",
                    "confidence": "high",
                    "source": "report.stop",
                    "summary": sanitize_inline(stop_message),
                    "details": {"frames_presented": frames_presented},
                })

        for cat, subcat, conf, summary in classify_text_signal(stop_combined):
            if not any(f["category"] == cat and f["source"] == "report.stop" for f in findings):
                findings.append({
                    "category": cat,
                    "subcategory": subcat,
                    "severity": "high" if conf == "high" else "medium",
                    "confidence": conf,
                    "source": "report.stop.message",
                    "summary": f"{summary}: {sanitize_inline(stop_message)}",
                    "details": {"stop_source": sanitize_inline(stop_source) if stop_source else None},
                })

        if exit_code_info and exit_code_info.get("category_hint") == "windows_tls_import":
            if not any(f["category"] == "windows_tls_import" for f in findings):
                findings.append({
                    "category": "windows_tls_import",
                    "subcategory": exit_code_info["name"].lower(),
                    "severity": "high",
                    "confidence": "high",
                    "source": "report.run.exitCode",
                    "summary": f"{exit_code_info['name']} ({exit_code_info['hex']}): {exit_code_info['detail']}",
                    "details": exit_code_info,
                })
        elif exit_code_info and exit_code_info.get("category_hint") == "native_crash":
            if not any(f["category"] == "native_crash" for f in findings):
                findings.append({
                    "category": "native_crash",
                    "subcategory": exit_code_info["name"].lower(),
                    "severity": "high",
                    "confidence": "high",
                    "source": "report.run.exitCode",
                    "summary": f"{exit_code_info['name']}: {exit_code_info['detail']}",
                    "details": exit_code_info,
                })

        if run["recovered"] or run.get("exit") == "killed" or stop_reason == "unclean-unknown":
            findings.append({
                "category": "killed_or_recovered",
                "subcategory": "recovered_checkpoint" if run["recovered"] else "killed",
                "severity": "high",
                "confidence": "high",
                "source": "report.run",
                "summary": sanitize_inline(stop_message),
                "details": {"recovered": run["recovered"], "exit": sanitize_inline(run.get("exit"))},
            })

        if missing_entries and not any(f["category"] == "missing_export" for f in findings):
            first = missing_entries[0]
            lib = first.get("library") or "?"
            findings.append({
                "category": "missing_export",
                "subcategory": "observed_missing_calls",
                "severity": "medium",
                "confidence": "medium",
                "source": "report.missing.functions",
                "summary": f"Observed calls to unimplemented export {lib}::{sanitize_inline(first.get('name'))} ({len(missing_entries)} total functions).",
                "details": {"function_count": len(missing_entries)},
            })

        if unsupported_entries and not any(f["category"] == "shader_unsupported_opcode" for f in findings):
            first = unsupported_entries[0]
            op_label = first.get("opcode") or first.get("opcodeValue") or "unknown"
            findings.append({
                "category": "shader_unsupported_opcode",
                "subcategory": "observed_unsupported_shader",
                "severity": "medium",
                "confidence": "medium",
                "source": "report.shaders.unsupported",
                "summary": f"Observed unsupported shader instruction {sanitize_inline(first.get('encoding'))}:{op_label} ({len(unsupported_entries)} total).",
                "details": {
                    "unsupported_count": len(unsupported_entries),
                    "shaders_failed": shaders.get("failed") if type(shaders.get("failed")) is int else None,
                },
            })

        if (rejected_formats or rejected_descriptors) and not any(f["category"] == "agc_refusal" for f in findings):
            findings.append({
                "category": "agc_refusal",
                "subcategory": "agc_unsupported_format",
                "severity": "medium",
                "confidence": "medium",
                "source": "report.shaders",
                "summary": f"Rejected GPU image formats ({len(rejected_formats)}) or descriptors ({len(rejected_descriptors)}) observed.",
                "details": {
                    "rejected_formats": len(rejected_formats),
                    "rejected_descriptors": len(rejected_descriptors),
                },
            })

        if run.get("exit") in ("abort", "crash", "killed") and not findings:
            if run.get("stage") in ("unknown", "loads") and gpu is None:
                findings.append({
                    "category": "early_startup_failure",
                    "subcategory": "pre_gpu_or_metadata",
                    "severity": "high",
                    "confidence": "medium",
                    "source": "report.run",
                    "summary": sanitize_inline(stop_message),
                    "details": {"stage": sanitize_inline(run.get("stage")), "gpu": None},
                })
            else:
                findings.append({
                    "category": "unclassified_failure",
                    "subcategory": sanitize_inline(stop_reason),
                    "severity": "high",
                    "confidence": "low",
                    "source": "report.stop",
                    "summary": sanitize_inline(stop_message),
                    "details": {"stage": sanitize_inline(run.get("stage")), "exit": sanitize_inline(run.get("exit"))},
                })

    if log_lines is not None:
        log_category_hits: dict[tuple[str, str | None], dict[str, Any]] = {}
        total_log_matches = 0
        for line_no, raw_line in enumerate(log_lines, 1):
            if not raw_line.strip():
                continue
            line_nids, _ = extract_nids_and_symbols_from_text(raw_line)
            nid_candidates.extend(line_nids)
            line_codes, line_names = extract_sce_errors_from_text(raw_line)
            sce_code_candidates.extend(line_codes)
            sce_name_candidates.extend(line_names)
            vulkan_vuids.extend(VUID_RE.findall(raw_line))
            vulkan_errors.extend(VK_ERROR_RE.findall(raw_line))

            hits = classify_text_signal(raw_line)
            if not hits:
                continue
            preview = sanitize_inline(raw_line)[:MAX_LOG_LINE_PREVIEW]
            for cat, subcat, conf, summary in hits:
                total_log_matches += 1
                if len(log_matches) < max_evidence:
                    log_matches.append({
                        "line": line_no,
                        "category": cat,
                        "subcategory": subcat,
                        "text": preview,
                    })
                key = (cat, subcat)
                if key not in log_category_hits:
                    log_category_hits[key] = {
                        "category": cat,
                        "subcategory": subcat,
                        "severity": "high" if conf == "high" else "medium",
                        "confidence": conf,
                        "source": "log",
                        "summary": f"{summary} (line {line_no}: {preview})",
                        "details": {"first_line": line_no, "occurrences": 1, "example": preview},
                    }
                else:
                    log_category_hits[key]["details"]["occurrences"] += 1

        if total_log_matches > len(log_matches):
            omitted["log_matches"] = total_log_matches - len(log_matches)
        findings.extend(log_category_hits.values())

        if report is None:
            warnings.append("Log-only analysis: no anyps5-report.json was supplied, so exit code, milestones, and coverage flags are unknown.")

    resolved_nids = resolve_nids(
        nid_candidates[: max_evidence * 3],
        prx_root=prx_root,
        nid_db=nid_db,
        scan_repo=scan_repo,
    )
    resolved_sce = resolve_sce_errors(
        sce_code_candidates,
        sce_name_candidates,
        prx_root=prx_root,
        scan_repo=scan_repo,
    )

    dedup_vuids = list(OrderedDict.fromkeys(vulkan_vuids))
    dedup_vk_errors = list(OrderedDict.fromkeys(vulkan_errors))
    if len(dedup_vuids) > max_evidence:
        omitted["vulkan_vuids"] = len(dedup_vuids) - max_evidence
        dedup_vuids = dedup_vuids[:max_evidence]
    if len(dedup_vk_errors) > max_evidence:
        omitted["vulkan_errors"] = len(dedup_vk_errors) - max_evidence
        dedup_vk_errors = dedup_vk_errors[:max_evidence]

    verdict = select_primary_verdict(report, findings, resolved_nids, resolved_sce, exit_code_info)

    findings.sort(
        key=lambda item: (
            0 if item["category"] == verdict["category"] and item.get("subcategory") == verdict.get("subcategory") else 1,
            -CATEGORY_PRIORITY.get(item["category"], 0),
            0 if item["confidence"] == "high" else 1 if item["confidence"] == "medium" else 2,
            item["source"],
        )
    )

    evidence = {
        "missing_functions": missing_functions_evidence,
        "unsupported_shaders": unsupported_shaders_evidence,
        "rejected_formats": rejected_formats_evidence,
        "rejected_descriptors": rejected_descriptors_evidence,
        "vulkan_vuids": dedup_vuids,
        "vulkan_errors": dedup_vk_errors,
        "log_matches": log_matches,
        "omitted": omitted,
    }

    next_steps = build_next_steps(verdict, context, resolved_nids, resolved_sce, evidence, warnings)

    return {
        "format": FORMAT_NAME,
        "version": SCHEMA_VERSION,
        "verdict": verdict,
        "context": context,
        "findings": findings[:max_evidence],
        "resolved_nids": resolved_nids[:max_evidence],
        "resolved_sce_errors": resolved_sce[:max_evidence],
        "evidence": evidence,
        "warnings": list(OrderedDict.fromkeys(warnings)),
        "next_steps": next_steps,
        "helpers_used": {
            "nid_names": _nid_names is not None,
            "sce_error": _sce_error is not None,
            "run_report_summary": _run_report_summary is not None,
            "performance_compare": _performance_compare is not None,
        },
    }


def select_primary_verdict(
    report: dict[str, Any] | None,
    findings: list[dict[str, Any]],
    resolved_nids: list[dict[str, Any]],
    resolved_sce: list[dict[str, Any]],
    exit_code_info: dict[str, Any] | None,
) -> dict[str, Any]:
    if not findings:
        return {
            "category": "unclassified_failure",
            "subcategory": "no_diagnostic_signal",
            "severity": "info",
            "confidence": "low",
            "headline": "No recognizable crash or abort signature found.",
            "explanation": "Neither the supplied report nor log contained a recognized failure signature.",
        }

    if report is not None and report["run"].get("exit") == "clean" and report["stop"].get("kind") == "none":
        clean_finding = next(
            (f for f in findings if f["category"] in ("zero_present_clean_exit", "clean_exit")),
            None,
        )
        if clean_finding is not None:
            cat = clean_finding["category"]
            return {
                "category": cat,
                "subcategory": clean_finding.get("subcategory"),
                "severity": clean_finding["severity"],
                "confidence": clean_finding["confidence"],
                "headline": CATEGORY_LABELS[cat],
                "explanation": clean_finding["summary"],
            }

    stop_kind = report["stop"].get("kind") if report is not None else None
    authoritative_stop_map = {
        "missing-function": "missing_export",
        "unsupported-shader": "shader_unsupported_opcode",
        "unsupported-format": "agc_refusal",
    }
    if stop_kind in authoritative_stop_map:
        target_cat = authoritative_stop_map[stop_kind]
        primary = next((f for f in findings if f["category"] == target_cat and f["source"] == "report.stop"), findings[0])
    else:
        def score(item: dict[str, Any]) -> tuple[int, int, int]:
            conf_rank = {"high": 3, "medium": 2, "low": 1}.get(item["confidence"], 0)
            source_rank = 3 if item["source"] == "report.stop" else 2 if item["source"] in ("report.stop.message", "report.run.exitCode", "log") else 1
            return (conf_rank, CATEGORY_PRIORITY.get(item["category"], 0), source_rank)

        primary = max(findings, key=score)

    cat = primary["category"]
    subcat = primary.get("subcategory")
    label = CATEGORY_LABELS.get(cat, cat)
    explanation = primary["summary"]

    if cat == "missing_export" and resolved_nids:
        top = resolved_nids[0]
        sym = top.get("db_name") or top.get("symbol") or top.get("nid") or "unknown symbol"
        lib = top.get("library")
        headline = f"{label}: {lib}::{sym}" if lib else f"{label}: {sym}"
    elif cat == "sce_error" and resolved_sce:
        top_sce = resolved_sce[0]
        code_text = top_sce.get("code") or ""
        name_text = top_sce["names"][0] if top_sce.get("names") else ""
        if code_text and name_text:
            headline = f"{label}: {name_text} ({code_text})"
        else:
            headline = f"{label}: {name_text or code_text}"
    elif cat == "native_crash" and exit_code_info and exit_code_info.get("kind") in ("ntstatus", "signal"):
        headline = f"{label}: {exit_code_info['name']}"
    else:
        headline = label

    return {
        "category": cat,
        "subcategory": subcat,
        "severity": primary["severity"],
        "confidence": primary["confidence"],
        "headline": headline,
        "explanation": explanation,
    }


def _format_system_line(system: dict[str, Any] | None) -> str | None:
    if not system:
        return None
    parts: list[str] = []
    os_map = {"linux": "Linux", "windows": "Windows", "macos": "macOS"}
    if system.get("os"):
        parts.append(os_map.get(system["os"], system["os"]))
    if system.get("os_version"):
        parts.append(system["os_version"])
    if system.get("cpu"):
        parts.append(system["cpu"])
    if system.get("ram_gib") is not None:
        parts.append(f"{system['ram_gib']} GiB RAM")
    gpu = system.get("gpu")
    if isinstance(gpu, dict):
        gpu_parts = [p for p in (gpu.get("name"), gpu.get("driver"), f"Vulkan {gpu['vulkan']}" if gpu.get("vulkan") else None) if p]
        if gpu_parts:
            parts.append(" / ".join(gpu_parts))
    return ", ".join(parts) if parts else None


def render_text(card: dict[str, Any]) -> str:
    verdict = card["verdict"]
    context = card["context"]
    lines = [
        "AnyPS5 Crash & Abort Diagnostic Card",
        f"Verdict: {verdict['headline']}",
        f"Category: {verdict['category']}" + (f" ({verdict['subcategory']})" if verdict.get("subcategory") else ""),
        f"Severity: {verdict['severity']} | Confidence: {verdict['confidence']}",
        f"Why: {verdict['explanation']}",
    ]

    game = context.get("game")
    if game and (game.get("name") or game.get("title_id")):
        title = game.get("name") or "unknown"
        if game.get("title_id"):
            title += f" ({game['title_id']})"
        if game.get("content_version"):
            title += f" v{game['content_version']}"
        lines.append(f"Game: {title}")

    run = context.get("run")
    if run:
        exit_str = run["exit"]
        if run.get("exit_code") is not None:
            info = run.get("exit_code_info") or {}
            extra = f" / {info['name']} ({info['hex']})" if info.get("kind") == "ntstatus" else f" / {info['name']}" if info.get("kind") == "signal" else ""
            exit_str += f" (code {run['exit_code']}{extra})"
        sec_str = f" after {run['seconds']}s" if run.get("seconds") is not None else ""
        frames_str = f", {run['frames_presented']} frames presented" if run.get("frames_presented") is not None else ""
        lines.append(f"Run: {exit_str}; stage={run['stage']}{sec_str}{frames_str}")

    stop = context.get("stop")
    if stop:
        src = f" at {stop['source']}" if stop.get("source") else ""
        lines.append(f"Stop: {stop['kind']} ({stop['reason']}){src}: {stop['message']}")

    sys_line = _format_system_line(context.get("system"))
    if sys_line:
        lines.append(f"System: {sys_line}")

    if card["resolved_nids"]:
        lines.append("Resolved NIDs / Missing Exports:")
        for item in card["resolved_nids"]:
            sym = item.get("symbol") or "unknown"
            lib = f"{item['library']}::" if item.get("library") else ""
            nid_part = f" [NID {item['nid']}]" if item.get("nid") else ""
            db_part = f" -> db:{item['db_name']}" if item.get("db_name") else ""
            calls_part = f" ({item['calls']} call{'s' if item['calls'] != 1 else ''})" if item.get("calls") is not None else ""
            locs = item.get("repo_locations") or []
            loc_part = f" in {locs[0]['path']} ({locs[0]['name']})" if locs else ""
            lines.append(f"  - {lib}{sym}{nid_part}{db_part}{calls_part}{loc_part}")

    if card["resolved_sce_errors"]:
        lines.append("Resolved SCE Error Codes:")
        for item in card["resolved_sce_errors"]:
            code = item.get("code") or "code unknown"
            names = ", ".join(item["names"]) if item.get("names") else "no exact definition"
            fac = f"facility {item['facility']}" if item.get("facility") else ""
            libs = f" [{', '.join(item['facility_libraries'])}]" if item.get("facility_libraries") else ""
            detail = f"{code} -> {names}"
            if fac:
                detail += f" ({fac}{libs})"
            lines.append(f"  - {detail}")

    evidence = card["evidence"]
    if evidence["unsupported_shaders"]:
        lines.append("Unsupported Shader Instructions:")
        for item in evidence["unsupported_shaders"]:
            op = item.get("opcode") or (str(item["opcodeValue"]) if item.get("opcodeValue") is not None else "unknown")
            mods = f" [{', '.join(item['modifiers'])}]" if item.get("modifiers") else ""
            cnt = f" ({item['count']}x)" if item.get("count") is not None else ""
            lines.append(f"  - {item.get('encoding') or 'unknown'}: {op}{mods}{cnt}")

    if evidence["rejected_formats"]:
        lines.append("Rejected Image Formats:")
        for item in evidence["rejected_formats"]:
            name = item.get("name") or f"format {item.get('format')}"
            lines.append(f"  - {name} ({item['usage']}, {item['count']}x)")

    if evidence["rejected_descriptors"]:
        lines.append("Rejected Descriptors:")
        for item in evidence["rejected_descriptors"]:
            lines.append(f"  - {item['type']} ({item['usage']}, {item['count']}x)")

    if evidence["vulkan_errors"] or evidence["vulkan_vuids"]:
        lines.append("Vulkan Signals:")
        if evidence["vulkan_errors"]:
            lines.append("  - Errors: " + ", ".join(evidence["vulkan_errors"]))
        if evidence["vulkan_vuids"]:
            lines.append("  - VUIDs: " + ", ".join(evidence["vulkan_vuids"]))

    if evidence["log_matches"]:
        lines.append("Matching Log Lines:")
        for match in evidence["log_matches"]:
            lines.append(f"  - L{match['line']} [{match['category']}]: {match['text']}")

    if card["warnings"]:
        lines.append("Warnings:")
        for warning in card["warnings"]:
            lines.append(f"  - {warning}")

    if card["next_steps"]:
        lines.append("Next Steps:")
        for index, step in enumerate(card["next_steps"], 1):
            lines.append(f"  {index}. {step}")

    return "\n".join(lines)


def _md_escape(text: str) -> str:
    return text.replace("|", "\\|").replace("`", "'")


def render_markdown(card: dict[str, Any]) -> str:
    verdict = card["verdict"]
    context = card["context"]
    lines = [
        f"## AnyPS5 Diagnostic Card: {_md_escape(verdict['headline'])}",
        "",
        "| Field | Value |",
        "| --- | --- |",
        f"| Category | `{verdict['category']}`" + (f" (`{verdict['subcategory']}`)" if verdict.get("subcategory") else "") + " |",
        f"| Severity / Confidence | `{verdict['severity']}` / `{verdict['confidence']}` |",
        f"| Sources | {', '.join(context['sources'])} |",
    ]

    game = context.get("game")
    if game and (game.get("name") or game.get("title_id")):
        title = _md_escape(game.get("name") or "unknown")
        if game.get("title_id"):
            title += f" (`{game['title_id']}`)"
        lines.append(f"| Game | {title} |")

    run = context.get("run")
    if run:
        exit_str = f"`{run['exit']}`"
        if run.get("exit_code") is not None:
            info = run.get("exit_code_info") or {}
            extra = f" / `{info['name']}` (`{info['hex']}`)" if info.get("kind") == "ntstatus" else f" / `{info['name']}`" if info.get("kind") == "signal" else ""
            exit_str += f" (code `{run['exit_code']}`{extra})"
        lines.append(f"| Run | {exit_str}, stage `{run['stage']}`, frames `{run.get('frames_presented')}` |")

    stop = context.get("stop")
    if stop:
        src = f" at `{_md_escape(stop['source'])}`" if stop.get("source") else ""
        lines.append(f"| Stop | `{stop['kind']}` (`{stop['reason']}`){src} |")

    sys_line = _format_system_line(context.get("system"))
    if sys_line:
        lines.append(f"| System | {_md_escape(sys_line)} |")

    lines.extend(["", "### Why It Stopped", "", _md_escape(verdict["explanation"])])

    if card["resolved_nids"]:
        lines.extend(["", "### Resolved NIDs / Missing Exports", ""])
        for item in card["resolved_nids"]:
            sym = _md_escape(item.get("symbol") or "unknown")
            lib = f"`{_md_escape(item['library'])}`::" if item.get("library") else ""
            nid_part = f" (NID `{item['nid']}`)" if item.get("nid") else ""
            db_part = f" -> `{_md_escape(item['db_name'])}`" if item.get("db_name") else ""
            locs = item.get("repo_locations") or []
            loc_part = f" — `{_md_escape(locs[0]['path'])}` (`{_md_escape(locs[0]['name'])}`)" if locs else ""
            lines.append(f"- {lib}`{sym}`{nid_part}{db_part}{loc_part}")

    if card["resolved_sce_errors"]:
        lines.extend(["", "### Resolved SCE Error Codes", ""])
        for item in card["resolved_sce_errors"]:
            code = f"`{item['code']}`" if item.get("code") else "unknown code"
            names = ", ".join(f"`{_md_escape(n)}`" for n in item["names"]) if item.get("names") else "no exact definition"
            fac = f" (facility `{item['facility']}`" + (f": {', '.join(item['facility_libraries'])}" if item.get("facility_libraries") else "") + ")" if item.get("facility") else ""
            lines.append(f"- {code}: {names}{fac}")

    evidence = card["evidence"]
    if evidence["unsupported_shaders"] or evidence["rejected_formats"] or evidence["rejected_descriptors"] or evidence["vulkan_errors"] or evidence["vulkan_vuids"] or evidence["log_matches"]:
        lines.extend(["", "### Evidence", ""])
        for item in evidence["unsupported_shaders"]:
            op = item.get("opcode") or (str(item["opcodeValue"]) if item.get("opcodeValue") is not None else "unknown")
            lines.append(f"- Shader unsupported: `{item.get('encoding') or 'unknown'}` `{_md_escape(str(op))}` ({item.get('count')}x)")
        for item in evidence["rejected_formats"]:
            name = item.get("name") or f"format {item.get('format')}"
            lines.append(f"- Rejected format: `{_md_escape(str(name))}` for `{item['usage']}` ({item['count']}x)")
        for item in evidence["rejected_descriptors"]:
            lines.append(f"- Rejected descriptor: `{item['type']}` for `{item['usage']}` ({item['count']}x)")
        if evidence["vulkan_errors"]:
            lines.append("- Vulkan errors: " + ", ".join(f"`{err}`" for err in evidence["vulkan_errors"]))
        if evidence["vulkan_vuids"]:
            lines.append("- Vulkan VUIDs: " + ", ".join(f"`{vuid}`" for vuid in evidence["vulkan_vuids"]))
        for match in evidence["log_matches"]:
            lines.append(f"- Log L{match['line']} (`{match['category']}`): `{_md_escape(match['text'])}`")

    if card["warnings"]:
        lines.extend(["", "### Warnings", ""])
        for warning in card["warnings"]:
            lines.append(f"- {_md_escape(warning)}")

    if card["next_steps"]:
        lines.extend(["", "### Next Steps", ""])
        for index, step in enumerate(card["next_steps"], 1):
            lines.append(f"{index}. {step}")

    return "\n".join(lines)


def render_json(card: dict[str, Any], *, compact: bool = False) -> str:
    return json.dumps(
        card,
        allow_nan=False,
        ensure_ascii=False,
        indent=None if compact else 2,
        separators=(",", ":") if compact else None,
    )


def build_parser() -> argparse.ArgumentParser:
    parser = argparse.ArgumentParser(
        description="Explain why an AnyPS5 run aborted or crashed from a run report and optional stderr/log file."
    )
    parser.add_argument("report", nargs="?", type=Path, help="path to anyps5-report.json")
    parser.add_argument("--log", type=Path, help="optional stderr/stdout or ANYPS5_LOG_FILE path")
    parser.add_argument(
        "--format",
        choices=("text", "markdown", "json"),
        default=None,
        help="output format (default: text)",
    )
    parser.add_argument("--json", action="store_true", help="shorthand for --format json")
    parser.add_argument("--compact", action="store_true", help="emit compact single-line JSON (with JSON output)")
    parser.add_argument("--output", type=Path, help="write diagnostic card to this UTF-8 file instead of stdout")
    parser.add_argument("--nid-db", type=Path, help="optional offline aerolib.csv NID database path")
    parser.add_argument(
        "--prx-root",
        type=Path,
        default=DEFAULT_PRX_ROOT,
        help="PRX source directory for local NID and SCE error resolution (default: core/libs/prx)",
    )
    parser.add_argument(
        "--no-repo-scan",
        action="store_true",
        help="skip scanning core/libs/prx for SCE error and NID source locations",
    )
    parser.add_argument(
        "--max-evidence",
        type=int,
        default=DEFAULT_MAX_EVIDENCE,
        help=f"maximum evidence items per section (default: {DEFAULT_MAX_EVIDENCE})",
    )
    return parser


def main(argv: list[str] | None = None) -> int:
    for stream in (sys.stdout, sys.stderr):
        if hasattr(stream, "reconfigure"):
            stream.reconfigure(encoding="utf-8", errors="backslashreplace")

    parser = build_parser()
    args = parser.parse_args(argv)

    if args.report is None and args.log is None:
        parser.error("provide a run report path, --log PATH, or both")
    if args.json and args.format not in (None, "json"):
        parser.error("--json cannot be combined with --format " + args.format)
    output_format = "json" if args.json else (args.format or "text")
    if args.compact and output_format != "json":
        parser.error("--compact requires --json or --format json")
    if args.max_evidence <= 0:
        parser.error("--max-evidence must be a positive integer")
    if args.nid_db is not None and not args.nid_db.is_file():
        parser.error(f"NID database is not a file: {args.nid_db}")

    try:
        report_data = load_report(args.report) if args.report is not None else None
        log_data = load_log_lines(args.log) if args.log is not None else None
        card = explain_run(
            report_data,
            log_lines=log_data,
            prx_root=args.prx_root,
            nid_db=args.nid_db,
            scan_repo=not args.no_repo_scan,
            max_evidence=args.max_evidence,
        )
        if output_format == "json":
            rendered = render_json(card, compact=args.compact) + "\n"
        elif output_format == "markdown":
            rendered = render_markdown(card) + "\n"
        else:
            rendered = render_text(card) + "\n"

        if args.output is not None:
            args.output.write_text(rendered, encoding="utf-8")
        else:
            write_stdout(rendered)
    except (OSError, UnicodeError, ValueError, TypeError, KeyError, RecursionError) as error:
        print(f"crash_explainer: {error}", file=sys.stderr)
        return 2
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
