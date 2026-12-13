import json
import os
import queue
import shutil
import subprocess
import threading
import tempfile
import unittest
from pathlib import Path

WORKFLOW = Path(__file__).resolve().parents[2] / ".github/workflows/build.yml"

HARNESS = r"""
console.error("eligibility: harness-start", process.pid, process.version);
const fs = require('fs');
const readline = require('readline');
const script = fs.readFileSync(process.argv[2], 'utf8');
const AsyncFunction = Object.getPrototypeOf(async () => {}).constructor;
const input = readline.createInterface({ input: process.stdin, crlfDelay: Infinity });

async function run(scenario) {
  const calls = [];
  const outputs = {};
  const warnings = [];
  let summary = '';
  const github = {
    rest: {
      pulls: {
        get: async () => ({ data: { state: 'open', base: { ref: 'main' }, head: { sha: 'head' }, mergeable: true, user: { login: 'author' } } }),
        listFiles: async () => ({ data: [] })
      },
      repos: {
        listCommits: async (params) => {
          calls.push(['listCommits', params.sha, params.author]);
          return { data: scenario.commits };
        },
        getBranch: async () => ({ data: { commit: { sha: 'main' } } }),
        getCollaboratorPermissionLevel: async () => ({ data: { permission: 'write' } }),
        getContent: async () => ({ data: { content: Buffer.from(scenario.workflow ?? '').toString('base64') } })
      },
      search: {
        issuesAndPullRequests: async (params) => {
          calls.push(['search', params.q]);
          if (scenario.search === null) {
            throw Object.assign(new Error('API rate limit exceeded'), { status: 403 });
          }
          return { data: scenario.search };
        }
      }
    },
    paginate: async () => scenario.files.map((file) => typeof file === 'string' ? { filename: file } : file)
  };
  const context = {
    eventName: scenario.manual ? 'workflow_dispatch' : 'pull_request',
    actor: 'maintainer',
    repo: { owner: 'owner', repo: 'project' },
    payload: { pull_request: { number: 7, head: { sha: 'head' }, user: { login: 'author' } } }
  };
  const core = {
    setOutput: (name, value) => { outputs[name] = value; },
    info: () => {},
    warning: (message) => { warnings.push(String(message)); },
    summary: { addRaw: (text) => { summary += text; return { write: async () => {} }; } }
  };
  try {
    await new AsyncFunction('github', 'context', 'core', script)(github, context, core);
    return { outputs, warnings, calls, summary };
  } catch (error) {
    return { error: String(error), outputs, warnings, calls, summary };
  }
}

input.on('line', (line) => {
  run(JSON.parse(line)).then((result) => process.stdout.write(JSON.stringify(result) + '\n'));
});
"""


def gate_script():
    lines = WORKFLOW.read_text(encoding="utf-8").splitlines()
    start = next(index for index, line in enumerate(lines) if line.strip() == "id: gate")
    start = next(index for index in range(start, len(lines)) if lines[index].strip() == "script: |") + 1
    indent = len(lines[start]) - len(lines[start].lstrip())
    script = []
    for line in lines[start:]:
        if line.strip() and len(line) - len(line.lstrip()) < indent:
            break
        script.append(line[indent:])
    return "\n".join(script)


class RelinkerEligibilityTests(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.node = shutil.which("node")
        if not cls.node:
            raise unittest.SkipTest("the eligibility script runs in node")
        cls.temp = tempfile.TemporaryDirectory()
        cls.root = Path(cls.temp.name)
        (cls.root / "harness.js").write_text(HARNESS, encoding="utf-8")
        (cls.root / "gate.js").write_text(gate_script(), encoding="utf-8")
        environment = dict(os.environ, PR_NUMBER="7", GITHUB_TRIGGERING_ACTOR="maintainer")
        cls.process = subprocess.Popen(
            [cls.node, "harness.js", "gate.js"], cwd=cls.root, stdin=subprocess.PIPE,
            stdout=subprocess.PIPE, stderr=subprocess.PIPE, text=True, encoding="utf-8", bufsize=1,
            env=environment,
        )

    @classmethod
    def tearDownClass(cls):
        if cls.process.poll() is None:
            cls.process.stdin.close()
            try:
                cls.process.wait(timeout=5)
            except subprocess.TimeoutExpired:
                cls.process.kill()
                cls.process.wait()
        for stream in (cls.process.stdin, cls.process.stdout, cls.process.stderr):
            stream.close()
        cls.temp.cleanup()

    def run_gate(self, commits, search, files=("core/relinker/main.cpp",), manual=False, workflow=None):
        self.process.stdin.write(json.dumps({
            "commits": commits, "search": search, "files": list(files), "manual": manual, "workflow": workflow,
        }) + "\n")
        self.process.stdin.flush()
        response = queue.Queue(maxsize=1)
        threading.Thread(target=lambda: response.put(self.process.stdout.readline()), daemon=True).start()
        try:
            line = response.get(timeout=90)
        except queue.Empty:
            self.process.kill()
            self.process.wait()
            stderr = self.process.stderr.read()
            self.fail(f"{self.node}: stderr:\n{stderr}\n" + "eligibility harness did not answer within 90 seconds")
        if not line:
            stderr = self.process.stderr.read() if self.process.poll() is not None else ""
            self.fail(f"eligibility harness exited with status {self.process.poll()}: {stderr}")
        result = json.loads(line)
        self.assertNotIn("error", result, result.get("error"))
        return result

    def test_author_with_a_commit_in_main_runs_the_relinker(self):
        result = self.run_gate([{"sha": "a"}], None)
        self.assertIs(result["outputs"]["relinker"], True)
        self.assertEqual(result["calls"], [["listCommits", "main", "author"]])

    def test_pull_requests_run_one_macos_architecture_and_manual_runs_both(self):
        macos = lambda result: [host.get("architectures", "native") for host in json.loads(result["outputs"]["relinker-hosts"]) if host["os"].startswith("macos")]
        self.assertEqual(macos(self.run_gate([{"sha": "a"}], None)), ["native"])
        self.assertEqual(macos(self.run_gate([{"sha": "a"}], None, manual=True)), ["native", "x86_64"])

    def test_author_with_only_merged_pull_requests_runs_the_relinker(self):
        result = self.run_gate([], {"total_count": 12, "incomplete_results": False, "items": []})
        self.assertIs(result["outputs"]["relinker"], True)
        self.assertEqual(result["calls"], [["listCommits", "main", "author"],
                                           ["search", "repo:owner/project is:pr is:merged base:main author:author"]])
        self.assertEqual(result["warnings"], [])

    def test_author_without_merged_pull_requests_skips_the_relinker(self):
        result = self.run_gate([], {"total_count": 0, "incomplete_results": False, "items": []})
        self.assertIs(result["outputs"]["relinker"], False)
        self.assertEqual(result["warnings"], [])
        self.assertIn("no commit or merged pull request in main was found for the author", result["summary"])

    def test_failed_search_skips_the_relinker_with_a_warning(self):
        result = self.run_gate([], None)
        self.assertIs(result["outputs"]["relinker"], False)
        self.assertEqual(result["outputs"]["sha"], "main")
        self.assertEqual(len(result["warnings"]), 1)
        self.assertIn("API rate limit exceeded", result["warnings"][0])

    def test_incomplete_search_skips_the_relinker_with_a_warning(self):
        result = self.run_gate([], {"total_count": 3, "incomplete_results": True, "items": []})
        self.assertIs(result["outputs"]["relinker"], False)
        self.assertEqual(len(result["warnings"]), 1)
        self.assertIn("incomplete", result["warnings"][0])

    def test_pull_request_without_relinker_files_checks_no_author(self):
        result = self.run_gate([], None, files=("core/libs/tests/write_watch/a.cpp",))
        self.assertIs(result["outputs"]["relinker"], False)
        self.assertIs(result["outputs"]["write-watch"], True)
        self.assertEqual(result["calls"], [])

    def test_input_mapper_files_only_run_the_relinker_with_other_build_inputs(self):
        mapper = "tools/input-mapper/app.js"
        helper = "tools/select_tests.py"
        for files, expected in (
            ((mapper, "tools/input-mapper/tests/app.test.js"), False),
            ((mapper, "docs/user/INPUT_MAPPING.md"), False),
            ((mapper, helper), True),
            (({"filename": mapper, "previous_filename": helper},), True),
        ):
            with self.subTest(files=files):
                result = self.run_gate([{"sha": "a"}], None, files=files)
                self.assertIs(result["outputs"]["relinker"], expected)

    def test_write_watch_backing_test_runs_the_write_watch_job(self):
        for path in ("core/libs/tests/WriteWatchBacking.cpp", "core/libs/tests/WriteWatch.cpp"):
            with self.subTest(path=path):
                self.assertIs(self.run_gate([], None, files=(path,))["outputs"]["write-watch"], True)

    def test_relinker_build_inputs_outside_the_relinker_run_the_relinker(self):
        for path in ("core/libs/nid/src/NidCompute.cpp", "core/libs/nid/src/Sha1.cpp",
                     "core/libs/nid/include/nid/NidCompute.hpp", "core/libs/nid/include/nid/Sha1.hpp",
                     "core/libs/prx/libkernel/KernelErrors.hpp", "core/libs/prx/libkernel/DirectMemory/DirectMemory.hpp",
                     "core/libs/prx/libScePad/tests/InputCommandFile.cpp", "core/libs/prx/libScePad/include/InputCommandFile.hpp",
                     "core/shader/recompiler/IntermediateRepresentation/src/IrValue.cpp",
                     "core/shader/recompiler/ShaderCacheVersion.cmake", ".github/pull_request_template.md",
                     ".github/workflows/pr-overlap.yml"):
            with self.subTest(path=path):
                self.assertIs(self.run_gate([{"sha": "a"}], None, files=(path,))["outputs"]["relinker"], True)

    def test_files_beside_relinker_build_inputs_skip_the_relinker(self):
        for path in ("core/libs/nid/src/ElfNidPatcher.cpp", "core/libs/prx/libkernel/DirectMemory/DirectMemory.cpp",
                     "core/libs/prx/libScePad/include/Pad.hpp", ".github/workflows/labels.yml"):
            with self.subTest(path=path):
                result = self.run_gate([{"sha": "a"}], None, files=(path,))
                self.assertIs(result["outputs"]["relinker"], False)
                self.assertEqual(result["calls"], [])

    def test_workflow_edit_runs_only_the_jobs_it_touches(self):
        text = WORKFLOW.read_text(encoding="utf-8")
        lines = text.splitlines()
        for job, relinker, register_context in (("relinker-asan", True, False), ("register-context", False, True)):
            with self.subTest(job=job):
                line = next(index for index in range(lines.index(f"  {job}:"), len(lines))
                            if lines[index].strip().startswith("timeout-minutes:")) + 1
                patch = f"@@ -{line},1 +{line},1 @@\n-{lines[line - 1]}\n+{lines[line - 1]}"
                result = self.run_gate([{"sha": "a"}], None, workflow=text,
                                       files=({"filename": ".github/workflows/build.yml", "patch": patch},))
                self.assertIs(result["outputs"]["relinker"], relinker)
                self.assertIs(result["outputs"]["register-context"], register_context)
                self.assertIs(result["outputs"]["write-watch"], False)
                self.assertEqual(result["warnings"], [])

    def test_manual_run_checks_no_author(self):
        result = self.run_gate([], None, manual=True)
        self.assertIs(result["outputs"]["relinker"], True)
        self.assertEqual(result["calls"], [])
        self.assertIs(self.run_gate([], None, files=("README.md",), manual=True)["outputs"]["relinker"], False)

    def test_broad_windows_pull_requests_enable_windows_sharded(self):
        for path in (
            "CMakeLists.txt",
            "cmake/CompilerFlags.cmake",
            "3rdparty/zstd",
            ".gitmodules",
            "core/libs/CMakeLists.txt",
            "tools/select_tests.py",
            "tools/build_changed_guest_tests.py",
            "tools/build_mingw_host_only_tests.py",
            "tools/configure_seed.py",
        ):
            with self.subTest(path=path):
                result = self.run_gate([], None, files=(path,))
                self.assertIs(result["outputs"]["mingw-host-tests"], True)
                self.assertIs(result["outputs"]["windows-sharded"], True)

    def test_windows_workflow_job_edits_enable_windows_sharded(self):
        text = WORKFLOW.read_text(encoding="utf-8")
        lines = text.splitlines()
        for job in ("eligibility", "windows", "windows-build", "windows-test", "windows-pr"):
            with self.subTest(job=job):
                line = next(index for index in range(lines.index(f"  {job}:"), len(lines))
                            if lines[index].strip().startswith("timeout-minutes:")) + 1
                patch = f"@@ -{line},1 +{line},1 @@\n-{lines[line - 1]}\n+{lines[line - 1]}"
                result = self.run_gate([], None, workflow=text,
                                       files=({"filename": ".github/workflows/build.yml", "patch": patch},))
                self.assertIs(result["outputs"]["mingw-host-tests"], True)
                self.assertIs(result["outputs"]["windows-sharded"], True)

    def test_narrow_windows_pull_requests_stay_on_windows_pr(self):
        for path in (
            "core/libs/prx/libkernel/DirectMemory/DirectMemory.cpp",
            "core/libs/tests/WriteWatch.cpp",
            "tools/tests/test_build_changed_guest_tests.py",
            "tools/tests/test_mingw_host_only_test_targets.py",
        ):
            with self.subTest(path=path):
                result = self.run_gate([], None, files=(path,))
                self.assertIs(result["outputs"]["mingw-host-tests"], True)
                self.assertIs(result["outputs"]["windows-sharded"], False)

    def test_non_windows_and_manual_runs_disable_windows_sharded(self):
        for files, manual in (
            (("README.md",), False),
            (("core/relinker/main.cpp",), False),
            (("CMakeLists.txt",), True),
            (("tools/select_tests.py",), True),
        ):
            with self.subTest(files=files, manual=manual):
                result = self.run_gate([], None, files=files, manual=manual)
                self.assertIs(result["outputs"]["mingw-host-tests"], False)
                self.assertIs(result["outputs"]["windows-sharded"], False)


class WindowsRoutingTests(unittest.TestCase):
    def job_block(self, job):
        lines = WORKFLOW.read_text(encoding="utf-8").splitlines()
        start = lines.index(f"  {job}:")
        end = next((index for index in range(start + 1, len(lines))
                    if lines[index].startswith("  ") and not lines[index].startswith("   ") and lines[index].rstrip().endswith(":")),
                   len(lines))
        return lines[start:end]

    def job_condition(self, job, event_name, full=False, mingw_host_tests=False, windows_sharded=False):
        block = self.job_block(job)
        condition = next(line.split("if:", 1)[1].strip() for line in block[1:] if line.startswith("    if:"))
        if condition.startswith("${{") and condition.endswith("}}"):
            condition = condition[3:-2].strip()
        expression = (
            condition
            .replace("always()", "True")
            .replace("!cancelled()", "True")
            .replace("github.event_name", repr(event_name))
            .replace("needs.eligibility.outputs.full", repr("true" if full else "false"))
            .replace("needs.eligibility.outputs.mingw-host-tests", repr("true" if mingw_host_tests else "false"))
            .replace("needs.eligibility.outputs.windows-sharded", repr("true" if windows_sharded else "false"))
            .replace("||", " or ")
            .replace("&&", " and ")
        )
        return eval(expression, {})

    def verify_windows_script(self):
        block = self.job_block("windows")
        start = next(index for index, line in enumerate(block)
                     if line.strip() == "- name: Verify Windows jobs succeeded")
        start = next(index for index in range(start, len(block)) if block[index].strip() == "run: |") + 1
        indent = len(block[start]) - len(block[start].lstrip())
        script = []
        for line in block[start:]:
            if line.strip() and len(line) - len(line.lstrip()) < indent:
                break
            script.append(line[indent:])
        return "\n".join(script)

    def test_windows_job_routing_for_broad_narrow_and_push_events(self):
        cases = (
            ("pull_request", False, True, False, False, False, True, True),
            ("pull_request", False, True, True, True, True, False, True),
            ("pull_request", False, False, False, False, False, False, False),
            ("push", True, False, False, True, True, False, True),
            ("workflow_dispatch", True, False, False, True, True, False, True),
            ("workflow_dispatch", False, False, False, False, False, False, False),
        )
        for event_name, full, mingw, sharded, build_runs, test_runs, pr_runs, agg_runs in cases:
            with self.subTest(event_name=event_name, full=full, mingw=mingw, sharded=sharded):
                self.assertEqual(self.job_condition("windows-build", event_name, full, mingw, sharded), build_runs)
                self.assertEqual(self.job_condition("windows-test", event_name, full, mingw, sharded), test_runs)
                self.assertEqual(self.job_condition("windows-pr", event_name, full, mingw, sharded), pr_runs)
                self.assertEqual(self.job_condition("windows", event_name, full, mingw, sharded), agg_runs)

    def test_windows_job_timeouts(self):
        for job, expected in (("windows-build", "90"), ("windows-test", "90"), ("windows-pr", "150")):
            with self.subTest(job=job):
                block = self.job_block(job)
                timeout = next(line.split(":", 1)[1].strip() for line in block[1:]
                               if line.startswith("    timeout-minutes:"))
                self.assertEqual(timeout, expected)

    def test_windows_aggregator_checks_sharded_or_pr_results(self):
        bash = shutil.which("bash")
        if not bash:
            raise unittest.SkipTest("bash is required to run the aggregator verification step")
        script = self.verify_windows_script()
        cases = (
            ("pull_request", "false", "skipped", "skipped", "success", 0),
            ("pull_request", "false", "skipped", "skipped", "failure", 1),
            ("pull_request", "true", "success", "success", "skipped", 0),
            ("pull_request", "true", "failure", "skipped", "skipped", 1),
            ("pull_request", "true", "success", "failure", "skipped", 1),
            ("push", "false", "success", "success", "skipped", 0),
            ("push", "false", "success", "cancelled", "skipped", 1),
            ("workflow_dispatch", "false", "success", "success", "skipped", 0),
        )
        for event_name, sharded, build_result, test_result, pr_result, expected_code in cases:
            with self.subTest(event_name=event_name, sharded=sharded, build_result=build_result,
                              test_result=test_result, pr_result=pr_result):
                env = dict(
                    os.environ,
                    EVENT_NAME=event_name,
                    WINDOWS_SHARDED=sharded,
                    BUILD_RESULT=build_result,
                    TEST_RESULT=test_result,
                    PR_RESULT=pr_result,
                )
                completed = subprocess.run([bash, "-euo", "pipefail", "-c", script], env=env,
                                           capture_output=True, text=True)
                self.assertEqual(completed.returncode, expected_code, completed.stdout + completed.stderr)


class EligibilityJobConditionTests(unittest.TestCase):
    def eligibility_runs(self, event_name, ref):
        lines = WORKFLOW.read_text(encoding="utf-8").splitlines()
        job = lines.index("  eligibility:")
        condition = next(line.split("if:", 1)[1].strip() for line in lines[job + 1:] if line.strip().startswith("if:"))
        expression = condition.replace("github.event_name", repr(event_name)).replace("github.ref", repr(ref))
        return eval(expression.replace("||", " or ").replace("&&", " and "), {})

    def test_manual_run_from_a_branch_runs_eligibility(self):
        self.assertTrue(self.eligibility_runs("workflow_dispatch", "refs/heads/fix/some-branch"))

    def test_pull_request_and_main_push_still_run_eligibility(self):
        self.assertTrue(self.eligibility_runs("pull_request", "refs/pull/7/merge"))
        self.assertTrue(self.eligibility_runs("push", "refs/heads/main"))

    def test_push_from_a_branch_skips_eligibility(self):
        self.assertFalse(self.eligibility_runs("push", "refs/heads/fix/some-branch"))


class ConcurrencyGroupTests(unittest.TestCase):
    def workflow_line(self, prefix):
        lines = WORKFLOW.read_text(encoding="utf-8").splitlines()
        return next(line.strip() for line in lines if line.strip().startswith(prefix))

    def test_each_push_to_main_has_its_own_concurrency_group(self):
        group = self.workflow_line("group: build-${{ github.event_name }}-")
        self.assertIn("(github.event_name == 'push' && github.sha)", group)

    def test_pushes_are_never_cancelled_by_a_later_push(self):
        self.assertEqual(self.workflow_line("cancel-in-progress:"), "cancel-in-progress: ${{ github.event_name != 'push' }}")


class TestGraphCacheTests(unittest.TestCase):
    def test_both_selectors_diff_from_the_matched_cache_key(self):
        workflow = WORKFLOW.read_text(encoding="utf-8")
        sections = workflow.split("      - name: Select the tests the change reaches\n")
        self.assertEqual(len(sections), 3)
        for index, (preceding, following) in enumerate(zip(sections, sections[1:])):
            restore = preceding.rsplit("      - if: ${{ inputs.select", 1)[1]
            select = following.split("\n      - ", 1)[0]
            self.assertIn("id: test-graph-cache", restore)
            self.assertIn("GRAPH_KEY: ${{ steps.test-graph-cache.outputs.cache-matched-key }}", select)
            self.assertIn('git diff --name-only --no-renames -z "$graph_base" HEAD', select)
            if index == 1:
                self.assertIn("selected: ${{ steps.select-tests.outputs.selected }}", preceding)
                self.assertIn("id: select-tests", select)
                self.assertIn("python tools/select_tests.py select --fallback-on-invalid-graph build test-graph.json changed.txt", select)
                upload = following.split("      - name: Upload the selected test plan\n", 1)[1].split("\n      - ", 1)[0]
                self.assertIn("if: ${{ steps.select-tests.outputs.selected == 'true' }}", upload)
                self.assertIn("name: windows-selected-tests", upload)
                self.assertIn("path: build/select.tests", upload)
                self.assertIn("retention-days: 1", upload)
                self.assertNotIn("continue-on-error:", upload)

    def test_windows_test_shards_download_single_selected_plan_artifact(self):
        workflow = WORKFLOW.read_text(encoding="utf-8")
        windows_test = workflow.split("\n  windows-test:\n", 1)[1].split("\n  windows-pr:\n", 1)[0]
        self.assertNotIn("id: test-graph-cache", windows_test)
        self.assertNotIn("select_tests.py select", windows_test)
        download = windows_test.split("      - name: Download the selected test plan\n", 1)[1].split("\n      - ", 1)[0]
        self.assertIn("if: ${{ needs.windows-build.outputs.selected == 'true' }}", download)
        self.assertIn("uses: actions/download-artifact@", download)
        self.assertIn("name: windows-selected-tests", download)
        self.assertIn("path: build", download)
        self.assertNotIn("continue-on-error:", download)
        self.assertIn("python tools/select_tests.py shard build ${{ matrix.shard }} 6", windows_test)

    def test_windows_sharded_ccache_saves_on_pull_requests_and_matches_shard_count(self):
        workflow = WORKFLOW.read_text(encoding="utf-8")
        windows_build = workflow.split("\n  windows-build:\n", 1)[1].split("\n  windows-test:\n", 1)[0]
        windows_test = workflow.split("\n  windows-test:\n", 1)[1].split("\n  windows-pr:\n", 1)[0]
        windows_agg = workflow.split("\n  windows:\n", 1)[1].split("\n  pipe-write:\n", 1)[0]

        def eval_ccache_save(job_text, event_name, ref, select_input=False):
            ccache_step = job_text.split("uses: hendrikmuhs/ccache-action@", 1)[1].split("\n      - ", 1)[0]
            save_line = next(line.split("save:", 1)[1].strip() for line in ccache_step.splitlines()
                             if line.strip().startswith("save:"))
            self.assertTrue(save_line.startswith("${{") and save_line.endswith("}}"), save_line)
            expression = (
                save_line[3:-2].strip()
                .replace("github.event_name", repr(event_name))
                .replace("github.ref", repr(ref))
                .replace("!inputs.select", repr(not select_input))
                .replace("||", " or ")
                .replace("&&", " and ")
            )
            return eval(expression, {})

        self.assertTrue(eval_ccache_save(windows_build, "pull_request", "refs/pull/174/merge"))
        self.assertTrue(eval_ccache_save(windows_build, "push", "refs/heads/main"))
        self.assertFalse(eval_ccache_save(windows_build, "push", "refs/heads/other"))
        self.assertTrue(eval_ccache_save(windows_test, "pull_request", "refs/pull/174/merge"))
        self.assertTrue(eval_ccache_save(windows_test, "push", "refs/heads/main"))
        self.assertFalse(eval_ccache_save(windows_test, "workflow_dispatch", "refs/heads/main", select_input=True))
        self.assertFalse(eval_ccache_save(windows_test, "push", "refs/heads/other"))

        self.assertIn("max-size: 2G", windows_build)
        self.assertIn("max-size: 2G", windows_test)
        self.assertIn("shard: [0, 1, 2, 3, 4, 5]", windows_test)
        self.assertIn('if [ "${#graphs[@]}" -eq 6 ]; then', windows_agg)


if __name__ == "__main__":
    unittest.main()
