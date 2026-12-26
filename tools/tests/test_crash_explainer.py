import io
import json
import sys
import tempfile
import unittest
from contextlib import redirect_stderr, redirect_stdout
from pathlib import Path
from unittest.mock import patch

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
import crash_explainer


ROOT = Path(__file__).resolve().parents[2]
FIXTURES = ROOT / "docs" / "run-report-fixtures"


class FixtureClassificationTests(unittest.TestCase):
    def load_fixture(self, name):
        return json.loads((FIXTURES / name).read_text(encoding="utf-8"))

    def test_all_official_run_report_fixtures_classify_expected_verdicts(self):
        cases = (
            ("stop-none.json", "clean_exit", "guest-exit"),
            ("stop-missing-function.json", "missing_export", "unimplemented_prx_export"),
            ("stop-unsupported-shader.json", "shader_unsupported_opcode", "unsupported_instruction"),
            ("stop-unsupported-format.json", "agc_refusal", "agc_unsupported_format"),
            ("stop-crash.json", "native_crash", "status_access_violation"),
            ("stop-assert.json", "runtime_assert", "assert_or_guest_fault"),
            ("stop-other.json", "unclassified_failure", "other"),
            ("killed-recovered.json", "killed_or_recovered", "recovered_checkpoint"),
            ("zero-present.json", "zero_present_clean_exit", "quit-requested"),
            ("missing-metadata-gpu.json", "early_startup_failure", "pre_gpu_or_metadata"),
        )
        for fixture_name, expected_category, expected_subcategory in cases:
            with self.subTest(fixture=fixture_name):
                report = self.load_fixture(fixture_name)
                card = crash_explainer.explain_run(report, scan_repo=False)
                self.assertEqual(card["format"], "anyps5-crash-explanation")
                self.assertEqual(card["version"], 1)
                self.assertEqual(card["verdict"]["category"], expected_category)
                self.assertEqual(card["verdict"]["subcategory"], expected_subcategory)
                self.assertTrue(card["next_steps"])
                json_text = crash_explainer.render_json(card)
                self.assertEqual(json.loads(json_text)["verdict"]["category"], expected_category)
                self.assertIn(card["verdict"]["headline"], crash_explainer.render_text(card))
                self.assertIn(expected_category, crash_explainer.render_markdown(card))

    def test_missing_function_fixture_computes_nid_and_extracts_export(self):
        report = self.load_fixture("stop-missing-function.json")
        card = crash_explainer.explain_run(report, scan_repo=False)
        self.assertEqual(len(card["resolved_nids"]), 1)
        entry = card["resolved_nids"][0]
        self.assertEqual(entry["library"], "libSceNpTrophy")
        self.assertEqual(entry["symbol"], "sceNpTrophyCreateContext")
        self.assertEqual(entry["calls"], 1)
        self.assertEqual(entry["nid"], crash_explainer.compute_nid("sceNpTrophyCreateContext"))
        self.assertIn("libSceNpTrophy::sceNpTrophyCreateContext", card["verdict"]["headline"])

    def test_unsupported_format_fixture_collects_rejected_formats_and_descriptors(self):
        report = self.load_fixture("stop-unsupported-format.json")
        card = crash_explainer.explain_run(report, scan_repo=False)
        self.assertEqual(len(card["evidence"]["rejected_formats"]), 1)
        self.assertEqual(card["evidence"]["rejected_formats"][0]["name"], "Format8_8_8_8Srgb")
        self.assertEqual(card["evidence"]["rejected_formats"][0]["usage"], "storage")
        self.assertEqual(len(card["evidence"]["rejected_descriptors"]), 1)
        self.assertEqual(card["evidence"]["rejected_descriptors"][0]["type"], "StorageImage")

    def test_windows_access_violation_exit_code_is_decoded(self):
        report = self.load_fixture("stop-crash.json")
        card = crash_explainer.explain_run(report, scan_repo=False)
        info = card["context"]["run"]["exit_code_info"]
        self.assertIsNotNone(info)
        self.assertEqual(info["name"], "STATUS_ACCESS_VIOLATION")
        self.assertEqual(info["hex"], "0xC0000005")
        self.assertIn("STATUS_ACCESS_VIOLATION", card["verdict"]["headline"])

    def test_recovered_and_truncated_warnings_are_surfaced(self):
        report = self.load_fixture("killed-recovered.json")
        report["truncated"]["functions"] = 4
        report["coverage"]["shaders"] = False
        report["shaders"]["compiled"] = 0
        report["shaders"]["failed"] = 0
        card = crash_explainer.explain_run(report, scan_repo=False)
        joined = "\n".join(card["warnings"])
        self.assertIn("Recovered checkpoint report", joined)
        self.assertIn("marked incomplete", joined)
        self.assertIn("Coverage flag 'shaders' is off", joined)
        self.assertIn("truncated (4 entries omitted", joined)
        self.assertEqual(card["evidence"]["omitted"]["report_truncated_functions"], 4)


class DomainClassifierTests(unittest.TestCase):
    def base_other_report(self):
        return json.loads((FIXTURES / "stop-other.json").read_text(encoding="utf-8"))

    def test_agc_bindless_refusal_elevates_over_unclassified_report(self):
        report = self.base_other_report()
        log = [
            "[agc] preparing draw call 412",
            "terminate called after throwing an instance of 'BindlessKeyRefusal'",
            "  what(): AGC graphics: a sampler that reads border color table entry 3 through the bindless heap is not implemented",
        ]
        card = crash_explainer.explain_run(report, log_lines=log, scan_repo=False)
        self.assertEqual(card["verdict"]["category"], "agc_refusal")
        self.assertEqual(card["verdict"]["subcategory"], "agc_bindless")
        self.assertTrue(any("BindlessResolvers.cpp" in step for step in card["next_steps"]))

    def test_agc_budget_pressure_classification(self):
        log = [
            "[agc] storage allocation limit reached; overBudget=1",
            "[memory] APS5_HOST_IMPORT_MIB=5120 saturated with refused imports; private memory guard triggered",
        ]
        card = crash_explainer.explain_run(None, log_lines=log, scan_repo=False)
        self.assertEqual(card["verdict"]["category"], "agc_refusal")
        self.assertEqual(card["verdict"]["subcategory"], "agc_budget")
        self.assertTrue(any("APS5_DEVICE_LOCAL_BUDGET_MIB" in step for step in card["next_steps"]))
        self.assertTrue(any("Log-only analysis" in w for w in card["warnings"]))

    def test_vulkan_oom_and_validation_vuid_extraction(self):
        log = [
            "Validation Error: [ VUID-VkDeviceCreateInfo-pNext-pNext ] Object 0: handle = 0x1, type = VK_OBJECT_TYPE_INSTANCE",
            "Vulkan call vkAllocateMemory failed with VK_ERROR_OUT_OF_DEVICE_MEMORY",
        ]
        card = crash_explainer.explain_run(None, log_lines=log, scan_repo=False)
        self.assertEqual(card["verdict"]["category"], "vulkan_error")
        self.assertIn("VUID-VkDeviceCreateInfo-pNext-pNext", card["evidence"]["vulkan_vuids"])
        self.assertIn("VK_ERROR_OUT_OF_DEVICE_MEMORY", card["evidence"]["vulkan_errors"])
        self.assertTrue(any("1.4.335" in step for step in card["next_steps"]))

    def test_vulkan_device_lost_classification(self):
        log = ["[gpu] vkQueueSubmit returned VK_ERROR_DEVICE_LOST"]
        card = crash_explainer.explain_run(None, log_lines=log, scan_repo=False)
        self.assertEqual(card["verdict"]["category"], "vulkan_error")
        self.assertEqual(card["verdict"]["subcategory"], "vulkan_device_lost")

    def test_windows_ntstatus_loader_and_tls_failures(self):
        for code, expected_name in (
            (3221225781, "STATUS_DLL_NOT_FOUND"),
            (-1073741511, "STATUS_ENTRYPOINT_NOT_FOUND"),
            (3221225794, "STATUS_DLL_INIT_FAILED"),
        ):
            with self.subTest(code=code):
                report = json.loads((FIXTURES / "stop-crash.json").read_text(encoding="utf-8"))
                report["run"]["exitCode"] = code
                card = crash_explainer.explain_run(report, scan_repo=False)
                self.assertEqual(card["verdict"]["category"], "windows_tls_import")
                self.assertEqual(card["context"]["run"]["exit_code_info"]["name"], expected_name)
                self.assertTrue(any("guest_import_audit" in step for step in card["next_steps"]))

        tls_log = ["[windows] entry bridge failed: TlsAlloc exhausted static TLS slots during LoadLibraryW"]
        card = crash_explainer.explain_run(None, log_lines=tls_log, scan_repo=False)
        self.assertEqual(card["verdict"]["category"], "windows_tls_import")

    def test_sce_error_resolution_with_temp_prx_tree(self):
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            lib_dir = root / "libSceAlpha"
            lib_dir.mkdir(parents=True)
            (lib_dir / "Errors.hpp").write_text(
                "constexpr int SCE_ALPHA_ERROR_BAD_STATE = static_cast<int>(0x80AA0007);\n",
                encoding="utf-8",
            )
            log = [
                "libSceAlpha::sceAlphaInit returned -2136342521",
                "failing with 0x80AA0007 (SCE_ALPHA_ERROR_BAD_STATE)",
            ]
            card = crash_explainer.explain_run(None, log_lines=log, prx_root=root, scan_repo=True)
            self.assertEqual(card["verdict"]["category"], "sce_error")
            self.assertEqual(len(card["resolved_sce_errors"]), 1)
            entry = card["resolved_sce_errors"][0]
            self.assertEqual(entry["code"], "0x80AA0007")
            self.assertEqual(entry["signed"], -2136342521)
            self.assertIn("SCE_ALPHA_ERROR_BAD_STATE", entry["names"])
            self.assertIn("libSceAlpha", entry["facility_libraries"])

    def test_nid_resolution_with_offline_db_and_temp_prx_tree(self):
        symbol = "sceDemoResolveMe"
        nid = crash_explainer.compute_nid(symbol)
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            prx = root / "prx"
            lib_dir = prx / "libSceDemo"
            lib_dir.mkdir(parents=True)
            (lib_dir / "Export.cpp").write_text(
                f'APS5_EXPORT("{nid}", Unknown_stub)\n',
                encoding="utf-8",
            )
            db_path = root / "aerolib.csv"
            db_path.write_text(f"{nid} {symbol}\n", encoding="utf-8")
            log = [f"NotImplemented_nid_no_patch: Unknown_{nid}"]
            card = crash_explainer.explain_run(
                None,
                log_lines=log,
                prx_root=prx,
                nid_db=db_path,
                scan_repo=True,
            )
            self.assertEqual(card["verdict"]["category"], "missing_export")
            self.assertEqual(len(card["resolved_nids"]), 1)
            resolved = card["resolved_nids"][0]
            self.assertEqual(resolved["nid"], nid)
            self.assertEqual(resolved["db_name"], symbol)
            self.assertEqual(len(resolved["repo_locations"]), 1)
            self.assertEqual(resolved["repo_locations"][0]["name"], "Unknown_stub")
            self.assertIn(symbol, card["verdict"]["headline"])


class FallbackAndSanitizationTests(unittest.TestCase):
    def test_standalone_fallbacks_work_without_repo_helpers(self):
        report = json.loads((FIXTURES / "stop-missing-function.json").read_text(encoding="utf-8"))
        log = ["sceKernelMapDirectMemory error=-2147352554"]
        with patch.object(crash_explainer, "_nid_names", None), \
                patch.object(crash_explainer, "_sce_error", None), \
                patch.object(crash_explainer, "_run_report_summary", None), \
                patch.object(crash_explainer, "_performance_compare", None):
            card = crash_explainer.explain_run(report, log_lines=log, scan_repo=False)
        self.assertEqual(card["helpers_used"], {
            "nid_names": False,
            "sce_error": False,
            "run_report_summary": False,
            "performance_compare": False,
        })
        self.assertEqual(card["verdict"]["category"], "missing_export")
        self.assertEqual(len(card["resolved_nids"][0]["nid"]), 11)
        self.assertEqual(card["resolved_sce_errors"][0]["code"], "0x80020016")
        self.assertIn("SCE_KERNEL_ERROR_EINVAL", card["resolved_sce_errors"][0]["names"])

    def test_control_characters_and_non_finite_numbers_are_sanitized(self):
        report = json.loads((FIXTURES / "stop-other.json").read_text(encoding="utf-8"))
        report["game"]["name"] = "Bad\x1b[31mTitle\nLine2"
        report["stop"]["message"] = "Oops\x1b[2J\tbad"
        report["run"]["seconds"] = float("nan")
        report["shaders"]["failed"] = float("inf")
        card = crash_explainer.explain_run(report, scan_repo=False)
        text = crash_explainer.render_text(card)
        md = crash_explainer.render_markdown(card)
        js = crash_explainer.render_json(card)
        for output in (text, md, js):
            self.assertNotIn("\x1b", output)
        self.assertIsNone(card["context"]["run"]["seconds"])


class CliAndIoTests(unittest.TestCase):
    def test_cli_json_markdown_text_and_output_file(self):
        report_path = FIXTURES / "stop-missing-function.json"
        with tempfile.TemporaryDirectory() as directory:
            out_md = Path(directory) / "card.md"
            buf = io.StringIO()
            with redirect_stdout(buf):
                rc = crash_explainer.main([str(report_path), "--json", "--compact", "--no-repo-scan"])
            self.assertEqual(rc, 0)
            payload = json.loads(buf.getvalue())
            self.assertEqual(payload["verdict"]["category"], "missing_export")
            self.assertEqual(len(buf.getvalue().strip().splitlines()), 1)

            rc_md = crash_explainer.main([str(report_path), "--format", "markdown", "--no-repo-scan", "--output", str(out_md)])
            self.assertEqual(rc_md, 0)
            md_content = out_md.read_text(encoding="utf-8")
            self.assertIn("## AnyPS5 Diagnostic Card:", md_content)
            self.assertIn("missing_export", md_content)

    def test_cli_log_only_supports_utf16_bom(self):
        with tempfile.TemporaryDirectory() as directory:
            log_path = Path(directory) / "stderr.log"
            log_path.write_bytes(
                "Vulkan failure: VK_ERROR_OUT_OF_HOST_MEMORY\n".encode("utf-16")
            )
            buf = io.StringIO()
            with redirect_stdout(buf):
                rc = crash_explainer.main(["--log", str(log_path), "--json", "--no-repo-scan"])
            self.assertEqual(rc, 0)
            payload = json.loads(buf.getvalue())
            self.assertEqual(payload["verdict"]["category"], "vulkan_error")
            self.assertEqual(payload["verdict"]["subcategory"], "vulkan_oom")

    def test_cli_rejects_bad_arguments_and_duplicate_json_keys(self):
        with tempfile.TemporaryDirectory() as directory:
            dup_path = Path(directory) / "dup.json"
            dup_path.write_text('{"format": "anyps5-report", "version": 1, "version": 1}', encoding="utf-8")
            err = io.StringIO()
            with redirect_stderr(err):
                rc = crash_explainer.main([str(dup_path), "--no-repo-scan"])
            self.assertEqual(rc, 2)
            self.assertIn("duplicate JSON field", err.getvalue())

        for bad_args in (
            [],
            [str(FIXTURES / "stop-none.json"), "--json", "--format", "markdown"],
            [str(FIXTURES / "stop-none.json"), "--compact"],
            [str(FIXTURES / "stop-none.json"), "--max-evidence", "0"],
        ):
            with self.subTest(args=bad_args):
                with redirect_stderr(io.StringIO()), self.assertRaises(SystemExit) as raised:
                    crash_explainer.main(bad_args)
                self.assertEqual(raised.exception.code, 2)

    def test_write_stdout_handles_absent_and_broken_pipe(self):
        class BrokenPipe:
            def write(self, text):
                raise BrokenPipeError(32, "broken pipe")

        original = crash_explainer.sys.stdout
        try:
            crash_explainer.sys.stdout = None
            crash_explainer.write_stdout("ignored")
            broken = BrokenPipe()
            crash_explainer.sys.stdout = broken
            with patch.object(crash_explainer.os, "open", side_effect=OSError(24, "too many open files")):
                crash_explainer.write_stdout("discarded")
            self.assertIsNot(crash_explainer.sys.stdout, broken)
        finally:
            crash_explainer.sys.stdout = original


if __name__ == "__main__":
    unittest.main()
