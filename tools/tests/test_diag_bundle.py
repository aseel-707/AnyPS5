import codecs
from collections import Counter
import contextlib
import gzip
import io
import json
from pathlib import Path
import sys
import tempfile
import unittest
from unittest.mock import patch
import zipfile

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
import bug_report
import diag_bundle


SAMPLE_REPORT = {
    "format": "anyps5-report",
    "version": 1,
    "generated": "2026-10-29T12:00:00Z",
    "anyps5": {
        "commit": "40f2a9c3d1b7e5864a0c9d2e7f13b5a8c6d49e01",
        "release": "v0.1.3",
        "modified": False,
    },
    "game": {
        "titleId": "PPSA12345",
        "contentId": "UP9000-PPSA12345_00-EXAMPLE00000000A",
        "contentVersion": "01.002.000",
        "name": "Example | Game",
    },
    "system": {
        "os": "windows",
        "osVersion": "Windows 11",
        "cpu": "AMD Ryzen 7 5800X",
        "ramGiB": 32,
        "gpu": {
            "vendor": "AMD",
            "name": "Radeon RX 6800",
            "driver": "24.9.1",
            "vulkan": "1.3.289",
        },
    },
    "run": {
        "id": "a7c41e9b05d2438f8e1b6a90c3d5f712",
        "seconds": 48.9,
        "exit": "abort",
        "exitCode": 134,
        "stage": "first-draw",
        "milestones": {
            "loaded": 1.1,
            "started": 1.3,
            "firstDraw": 21.7,
        },
        "framesPresented": 120,
        "averageFps": 58.4,
        "fpsWindowSeconds": 2.0,
        "frameMs": {"p50": 16.5, "p90": 18.2, "p99": 24.7},
        "longestFrameMs": 31.2,
        "recovered": False,
        "incomplete": False,
    },
    "coverage": {
        "milestones": True,
        "missing": True,
        "shaders": True,
        "unsupported": True,
        "imageFormats": True,
        "descriptors": True,
    },
    "truncated": {
        "functions": 0,
        "unsupported": 0,
        "imageFormats": 0,
        "descriptors": 0,
    },
    "missing": {
        "functions": [
            {
                "library": "libSceNpTrophy",
                "name": "sceNpTrophyCreateContext",
                "calls": 3,
            }
        ]
    },
    "shaders": {
        "compiled": 200,
        "failed": 2,
        "cacheHits": 800,
        "unsupported": [
            {
                "encoding": "VOP3",
                "opcode": "V_PERM_B32",
                "opcodeValue": 123,
                "modifiers": [],
                "count": 4,
            }
        ],
        "imageFormats": [],
        "descriptors": [],
    },
    "stop": {
        "kind": "missing-function",
        "reason": "runtime-stop",
        "message": "Called libSceNpTrophy sceNpTrophyCreateContext at C:\\Users\\ana\\games\\title.elf",
        "source": "core/libs/prx/libc/src/General.cpp:1015",
    },
}

SAMPLE_TRACE = {
    "traceEvents": [
        {"name": "present", "ph": "i", "ts": 1000, "tid": 1, "args": {"present": 0}},
        {"name": "present", "ph": "i", "ts": 17667, "tid": 1, "args": {"present": 1}},
        {
            "name": "load",
            "ph": "X",
            "ts": 1200,
            "dur": 500,
            "tid": 1,
            "args": {"path": "/home/ana/games/eboot.bin", "token": "secret123"},
        },
        {"name": "trace buffer full", "ph": "i", "ts": 18000, "tid": 1, "args": {"events_lost": 5}},
    ]
}

SAMPLE_SUMMARY_ROW = {
    "commit": "40f2a9c3d1b7e5864a0c9d2e7f13b5a8c6d49e01",
    "trace": "aps5-trace-001.json.gz",
    "gpu": "Radeon RX 6800",
    "driver": "24.9.1",
    "os": "windows",
    "resolution": "1920x1080",
    "trace_dropped": False,
    "dirty": False,
    "env": {"APS5_TRACE_DIR": "C:\\Users\\ana\\captures"},
    "window": {"spec": "0:30", "ms": 30000.0, "first_present": 10},
    "presents": 1800,
    "frame_ms": {"p50": 16.5, "p90": 17.9, "p99": 22.1, "max": 28.4},
    "gpu_busy_ms_per_present": 11.3,
    "worker_busy_pct": {"main": 45.2},
    "top_phases_ms_per_frame": {"Driver.Draw": 4.2},
}


class RedactionTests(unittest.TestCase):
    def test_explicit_and_generic_home_paths_are_redacted(self):
        stats = Counter()
        text = (
            "local C:\\Users\\ana\\games\\a.elf, "
            "other C:\\Users\\bob.smith\\AppData\\Local\\Temp\\b.log., "
            "unix /home/charlie/run.log, mac /Users/dana/app.bin, "
            "safe /opt/app/home/public"
        )
        out = diag_bundle.redact_text(text, home="C:\\Users\\ana", user="ana", host="devbox", stats=stats)
        self.assertEqual(
            out,
            "local ~\\games\\a.elf, "
            "other ~\\AppData\\Local\\Temp\\b.log., "
            "unix ~/run.log, mac ~/app.bin, "
            "safe /opt/app/home/public",
        )
        self.assertEqual(stats["home_paths"], 4)

    def test_tokens_secrets_emails_and_urls_are_redacted(self):
        stats = Counter()
        text = (
            "Authorization: Bearer eyJhbGciOiJIUzI1NiJ9.eyJzdWIiOiIxMjM0NTY3OCJ9.sig12345678\n"
            "ghp_1234567890abcdef1234567890abcdef1234\n"
            "github_pat_1234567890_abcdef1234567890abcdef\n"
            "sk-proj-abcdef1234567890abcdef\n"
            "AKIA1234567890ABCDEF\n"
            "https://alice:hunter2@proxy.example.com:8080/api\n"
            "contact alice.dev@example.org\n"
            "api_key=mysecretvalue password=\"topsecret\" empty_password=\"\"\n"
            "-----BEGIN RSA PRIVATE KEY-----\nMIIEowIBAAKCAQEA\n-----END RSA PRIVATE KEY-----\n"
        )
        out = diag_bundle.redact_text(text, home="", user="", host="", stats=stats)
        for leaked in (
            "eyJhbGciOiJIUzI1NiJ9",
            "ghp_1234567890",
            "github_pat_1234567890",
            "sk-proj-abcdef",
            "AKIA1234567890ABCDEF",
            "alice:hunter2",
            "alice.dev@example.org",
            "mysecretvalue",
            "topsecret",
            "MIIEowIBAAKCAQEA",
        ):
            self.assertNotIn(leaked, out)
        self.assertIn("Authorization: Bearer <redacted-token>", out)
        self.assertIn("https://<redacted-auth>@proxy.example.com:8080/api", out)
        self.assertIn("contact <email>", out)
        self.assertIn("api_key=<redacted-secret>", out)
        self.assertIn("password=<redacted-secret>", out)
        self.assertIn('empty_password=""', out)
        self.assertIn("<redacted-private-key>", out)
        self.assertEqual(stats["emails"], 1)
        self.assertGreaterEqual(stats["secrets"], 9)

    def test_guest_symbols_and_driver_versions_are_preserved(self):
        stats = Counter()
        text = (
            "libSceHttp2!sceHttp2SetCookieBox=0 "
            "sceNpAuthGetIdTokenV3=1 "
            "sceUserServiceInitialize "
            "driver_version: 621.14.0.0 "
            "peer 192.168.1.42"
        )
        out = diag_bundle.redact_text(text, home="/home/ana", user="ana", host="box01", stats=stats)
        self.assertIn("libSceHttp2!sceHttp2SetCookieBox=0", out)
        self.assertIn("sceNpAuthGetIdTokenV3=1", out)
        self.assertIn("sceUserServiceInitialize", out)
        self.assertIn("driver_version: 621.14.0.0", out)
        self.assertIn("peer <ip>", out)
        self.assertEqual(stats["ipv4"], 1)
        self.assertEqual(stats["secrets"], 0)

    def test_redact_json_handles_sensitive_keys_and_key_collisions(self):
        identity = {"home": "/home/ana", "user": "ana", "host": "box01"}
        stats = Counter()
        payload = {
            "path": "/home/ana/game.elf",
            "api_token": "plain-secret",
            "sceNpAuthGetIdTokenV3": "kept-value",
            "nested": [{"host": "box01", "ip": "10.0.0.5"}],
        }
        redacted = diag_bundle.redact_json(payload, identity, stats)
        self.assertEqual(redacted["path"], "~/game.elf")
        self.assertEqual(redacted["api_token"], "<redacted-secret>")
        self.assertEqual(redacted["sceNpAuthGetIdTokenV3"], "kept-value")
        self.assertEqual(redacted["nested"], [{"host": "<host>", "ip": "<ip>"}])
        self.assertEqual(payload["path"], "/home/ana/game.elf")

        with self.assertRaisesRegex(diag_bundle.BundleError, "duplicate JSON object keys"):
            diag_bundle.redact_json({"192.0.2.1": 1, "192.0.2.2": 2}, identity)


class EnvironmentAndVulkanTests(unittest.TestCase):
    def test_format_environment_filters_and_redacts(self):
        identity = {"home": "/home/ana", "user": "ana", "host": "box01"}
        stats = Counter()
        environ = {
            "APS5_TRACE_DIR": "/home/ana/captures",
            "ANYPS5_API_TOKEN": "should-not-leak",
            "VK_INSTANCE_LAYERS": "VK_LAYER_KHRONOS_validation",
            "SDL_AUDIODRIVER": "dummy",
            "GITHUB_TOKEN": "ghp_secret",
            "PATH": "/usr/bin",
        }
        text, excluded = diag_bundle.format_environment(environ, identity, stats)
        self.assertEqual(excluded, 2)
        self.assertIn("ANYPS5_API_TOKEN=<redacted-secret>", text)
        self.assertIn("APS5_TRACE_DIR=~/captures", text)
        self.assertIn("VK_INSTANCE_LAYERS=VK_LAYER_KHRONOS_validation", text)
        self.assertIn("SDL_AUDIODRIVER=dummy", text)
        self.assertNotIn("GITHUB_TOKEN", text)
        self.assertNotIn("ghp_secret", text)
        self.assertNotIn("should-not-leak", text)
        self.assertEqual(stats["secrets"], 1)
        self.assertEqual(stats["home_paths"], 1)

    def test_parse_vulkan_validation_extracts_layer_and_vuids(self):
        log = (
            'LAYER: Insert instance layer "VK_LAYER_KHRONOS_validation"\n'
            "Validation Error: [ VUID-VkDeviceCreateInfo-pNext-pNext ] | MessageID = 0x1\n"
            "Validation Error: [ VUID-VkDeviceCreateInfo-pNext-pNext ] | MessageID = 0x1\n"
            "Validation Performance Warning: [ UNASSIGNED-BestPractices-vkAllocateMemory ] msg\n"
            "SYNC-HAZARD-WRITE-AFTER-READ(ERROR / SPEC): hazard\n"
            "extra bare VUID-vkCmdDraw-None-02699 note\n"
        )
        parsed = diag_bundle.parse_vulkan_validation(log)
        self.assertTrue(parsed["layer_inserted"])
        self.assertFalse(parsed["missing_layer"])
        self.assertEqual(parsed["error_lines"], 4)
        self.assertEqual(parsed["warning_lines"], 1)
        self.assertEqual(
            parsed["diagnostics"],
            {
                "VUID-VkDeviceCreateInfo-pNext-pNext": 2,
                "SYNC-HAZARD-WRITE-AFTER-READ": 1,
                "UNASSIGNED-BestPractices-vkAllocateMemory": 1,
                "VUID-vkCmdDraw-None-02699": 1,
            },
        )


class BundleCreationAndVerificationTests(unittest.TestCase):
    identity = {"home": "C:\\Users\\ana", "user": "ana", "host": "workstation01"}

    def setUp(self):
        self.directory = tempfile.TemporaryDirectory()
        self.root = Path(self.directory.name)
        self.run_dir = self.root / "capture_run"
        self.run_dir.mkdir()
        (self.run_dir / "anyps5-report.json").write_text(json.dumps(SAMPLE_REPORT), encoding="utf-8")
        (self.run_dir / "aps5-trace-001.json.gz").write_bytes(
            gzip.compress(json.dumps(SAMPLE_TRACE).encode("utf-8"), mtime=0)
        )
        (self.run_dir / "aps5-summary.jsonl").write_text(
            json.dumps(SAMPLE_SUMMARY_ROW) + "\n", encoding="utf-8"
        )
        (self.run_dir / "anyps5-input.ini").write_text(
            "Cross = KEY:F\n# path C:\\Users\\ana\\pad.ini\n", encoding="utf-8"
        )
        (self.run_dir / "anyps5-input.PPSA12345.ini").write_text(
            "Circle = KEY:G\n# workstation01\n", encoding="utf-8"
        )
        (self.run_dir / "anyps5.log").write_text(
            "[log] started by ana on workstation01 from 192.168.1.9\n", encoding="utf-8"
        )
        (self.run_dir / "stderr.log").write_text(
            'Insert instance layer "VK_LAYER_KHRONOS_validation"\n'
            "Validation Error: [ VUID-vkCmdDraw-None-02699 ] failed for C:\\Users\\ana\\shader.spv\n",
            encoding="utf-8",
        )
        (self.run_dir / "vulkan-validation.log").write_text(
            "SYNC-HAZARD-WRITE-AFTER-READ(ERROR / SPEC): hazard at /home/bob/test\n",
            encoding="utf-8",
        )
        (self.run_dir / "diagnostics-launch.json").write_text(
            json.dumps({"executable": "C:\\Users\\ana\\game.exe", "profile": "performance"}),
            encoding="utf-8",
        )

    def tearDown(self):
        self.directory.cleanup()

    def test_directory_bundle_collects_redacts_summarizes_and_verifies(self):
        extra = self.root / "extra notes.txt"
        extra.write_text("Bearer supersecrettoken12345\n", encoding="utf-8")
        manifest, files = diag_bundle.build_bundle_contents(
            identity=self.identity,
            run_dir=self.run_dir,
            extras=[extra],
            environ={"APS5_TRACE_DIR": "C:\\Users\\ana\\cap", "SECRET_KEY": "nope"},
            title="Issue #349 repro by ana",
            created_utc="2026-12-27T00:00:00Z",
        )
        out = diag_bundle.write_directory_bundle(self.root / "bundle_dir", files)
        self.assertTrue((out / "manifest.json").is_file())
        self.assertTrue((out / "summary.md").is_file())
        self.assertTrue((out / "artifacts" / "anyps5-report.json").is_file())
        self.assertTrue((out / "artifacts" / "anyps5-trace.json.gz").is_file())
        self.assertTrue((out / "artifacts" / "anyps5-input-profile.ini").is_file())
        self.assertTrue((out / "artifacts" / "extra" / "extra_notes.txt").is_file())

        summary_md = (out / "summary.md").read_text(encoding="utf-8")
        self.assertIn("# AnyPS5 Diagnostic Bundle", summary_md)
        self.assertIn("Example \\| Game (`PPSA12345`)", summary_md)
        self.assertIn("`libSceNpTrophy!sceNpTrophyCreateContext` (3 calls)", summary_md)
        self.assertIn("80.0% hit rate", summary_md)
        self.assertIn("VUID-vkCmdDraw-None-02699", summary_md)
        self.assertIn("SYNC-HAZARD-WRITE-AFTER-READ", summary_md)
        self.assertIn("Issue #349 repro by <user>", summary_md)
        self.assertIn("<details>", summary_md)

        decompressed_trace = gzip.decompress((out / "artifacts" / "anyps5-trace.json.gz").read_bytes()).decode("utf-8")
        self.assertIn("~/games/eboot.bin", decompressed_trace)
        self.assertIn("<redacted-secret>", decompressed_trace)

        for rel, raw in files.items():
            text = gzip.decompress(raw).decode("utf-8") if rel.endswith(".gz") else raw.decode("utf-8")
            for private in ("C:\\Users\\ana", "workstation01", "192.168.1.9", "supersecrettoken12345", "secret123", "/home/bob"):
                self.assertNotIn(private, text, f"{private} leaked in {rel}")

        verification = diag_bundle.verify_bundle(out)
        self.assertTrue(verification["valid"], verification["errors"])
        self.assertEqual(verification["bundle_id"], manifest["bundle_id"])
        self.assertEqual(verification["checked"], len(manifest["artifacts"]) + 1)

    def test_zip_bundle_and_tamper_detection(self):
        _, files = diag_bundle.build_bundle_contents(
            identity=self.identity,
            run_dir=self.run_dir,
            environ={"APS5_NO_SHADER_CACHE": "1"},
            created_utc="2026-12-27T00:00:00Z",
        )
        archive = diag_bundle.write_zip_bundle(self.root / "bundle.zip", files)
        self.assertTrue(archive.is_file())
        self.assertTrue(diag_bundle.verify_bundle(archive)["valid"])

        tampered = self.root / "tampered.zip"
        with zipfile.ZipFile(archive, "r") as src, zipfile.ZipFile(tampered, "w") as dst:
            for item in src.infolist():
                data = src.read(item.filename)
                if item.filename == "artifacts/anyps5.log":
                    data = data + b"tampered\n"
                dst.writestr(item, data)
        result = diag_bundle.verify_bundle(tampered)
        self.assertFalse(result["valid"])
        self.assertTrue(any("sha256 mismatch" in err for err in result["errors"]))

    def test_directory_tamper_missing_and_unexpected_files_fail_verification(self):
        _, files = diag_bundle.build_bundle_contents(
            identity=self.identity,
            report=self.run_dir / "anyps5-report.json",
            environ={},
        )
        out = diag_bundle.write_directory_bundle(self.root / "dir_check", files)
        (out / "injected.txt").write_text("extra", encoding="utf-8")
        result = diag_bundle.verify_bundle(out)
        self.assertFalse(result["valid"])
        self.assertEqual(result["unexpected"], ["injected.txt"])

        (out / "injected.txt").unlink()
        (out / "summary.md").unlink()
        missing_result = diag_bundle.verify_bundle(out)
        self.assertFalse(missing_result["valid"])
        self.assertTrue(any("missing member: summary.md" in err for err in missing_result["errors"]))

    def test_utf16_log_and_mixed_encoding_rejection(self):
        utf16_log = self.root / "ps.log"
        utf16_log.write_bytes(
            codecs.BOM_UTF16_LE + "opened C:\\Users\\ana\\game.elf\r\n".encode("utf-16-le")
        )
        _, files = diag_bundle.build_bundle_contents(
            identity=self.identity,
            stderr=utf16_log,
            environ={},
            include_host=False,
        )
        self.assertEqual(files["artifacts/stderr.log"].decode("utf-8"), "opened ~\\game.elf\n")

        mixed_log = self.root / "mixed.log"
        mixed_log.write_bytes(
            codecs.BOM_UTF16_LE
            + "line1\r\n".encode("utf-16-le")
            + b"[log] ANYPS5_LOG_FILE: appending to this file, process 99\nutf8\n"
        )
        with self.assertRaises(bug_report.AmbiguousLogEncoding):
            diag_bundle.build_bundle_contents(identity=self.identity, log=mixed_log)

    def test_existing_output_not_overwritten_and_failed_write_rolls_back(self):
        _, files = diag_bundle.build_bundle_contents(
            identity=self.identity,
            report=self.run_dir / "anyps5-report.json",
            environ={},
        )
        existing_zip = self.root / "existing.zip"
        existing_zip.write_bytes(b"keep")
        with self.assertRaises(FileExistsError):
            diag_bundle.write_zip_bundle(existing_zip, files)
        self.assertEqual(existing_zip.read_bytes(), b"keep")

        existing_dir = self.root / "existing_dir"
        existing_dir.mkdir()
        with self.assertRaises(FileExistsError):
            diag_bundle.write_directory_bundle(existing_dir, files)

        failing_zip = self.root / "failing.zip"
        with patch.object(zipfile.ZipFile, "writestr", side_effect=OSError("disk full")):
            with self.assertRaisesRegex(OSError, "disk full"):
                diag_bundle.write_zip_bundle(failing_zip, files)
        self.assertFalse(failing_zip.exists())

    def test_validation_errors_and_limits(self):
        with self.assertRaisesRegex(diag_bundle.BundleError, "no diagnostic artifacts"):
            diag_bundle.build_bundle_contents(identity=self.identity)

        bad_report = self.root / "bad.json"
        bad_report.write_text('{"run": {"averageFps": NaN}}', encoding="utf-8")
        with self.assertRaisesRegex(diag_bundle.BundleError, "non-finite"):
            diag_bundle.build_bundle_contents(identity=self.identity, report=bad_report)

        with patch.object(diag_bundle, "MAX_TRACE_BYTES", 32):
            with self.assertRaisesRegex(diag_bundle.BundleError, "exceeds"):
                diag_bundle.build_bundle_contents(
                    identity=self.identity, trace=self.run_dir / "aps5-trace-001.json.gz"
                )

    def test_profile_discovered_in_run_dir_without_shared_ini(self):
        (self.run_dir / "anyps5-input.ini").unlink()
        _, files = diag_bundle.build_bundle_contents(
            identity=self.identity,
            run_dir=self.run_dir,
            environ={},
        )
        self.assertNotIn("artifacts/anyps5-input.ini", files)
        self.assertIn("artifacts/anyps5-input-profile.ini", files)


class CliMainTests(unittest.TestCase):
    identity = {"home": "/home/ana", "user": "ana", "host": "devhost"}

    def setUp(self):
        self.directory = tempfile.TemporaryDirectory()
        self.root = Path(self.directory.name)
        self.report = self.root / "anyps5-report.json"
        self.report.write_text(json.dumps(SAMPLE_REPORT), encoding="utf-8")
        self.patch = patch.object(bug_report, "identities", return_value=self.identity)
        self.patch.start()

    def tearDown(self):
        self.patch.stop()
        self.directory.cleanup()

    def run_cli(self, argv):
        out, err = io.StringIO(), io.StringIO()
        with contextlib.redirect_stdout(out), contextlib.redirect_stderr(err):
            code = diag_bundle.main(argv)
        return code, out.getvalue(), err.getvalue()

    def test_preview_create_and_verify_cli_json(self):
        target = self.root / "out.zip"
        code, out, err = self.run_cli(["--report", str(self.report), "--preview", "--json"])
        self.assertEqual(code, 0, err)
        self.assertFalse(target.exists())
        preview_doc = json.loads(out)
        self.assertEqual(preview_doc["format"], diag_bundle.BUNDLE_FORMAT)
        self.assertEqual(preview_doc["schema_version"], 1)

        code, out, err = self.run_cli(["--report", str(self.report), "--output", str(target), "--json"])
        self.assertEqual(code, 0, err)
        created = json.loads(out)
        self.assertEqual(created["format"], "zip")
        self.assertTrue(target.is_file())

        code, out, err = self.run_cli(["--verify", str(target), "--json"])
        self.assertEqual(code, 0, err)
        verified = json.loads(out)
        self.assertTrue(verified["valid"])
        self.assertEqual(verified["bundle_id"], created["bundle_id"])

    def test_preview_failure_hides_private_paths(self):
        missing = self.root / "devhost-ana-missing.json"
        code, out, err = self.run_cli(["--report", str(missing), "--preview"])
        self.assertEqual(code, 1)
        self.assertEqual(out, "")
        self.assertIn("could not prepare the preview", err)
        self.assertNotIn("devhost", err)
        self.assertNotIn("ana", err)

    def test_missing_output_raises_parser_error(self):
        with contextlib.redirect_stderr(io.StringIO()):
            with self.assertRaises(SystemExit) as raised:
                diag_bundle.main(["--report", str(self.report)])
        self.assertEqual(raised.exception.code, 2)


if __name__ == "__main__":
    unittest.main()
