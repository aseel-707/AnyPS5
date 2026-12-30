import re
import unittest
from pathlib import Path

WORKFLOW = Path(__file__).resolve().parents[2] / ".github/workflows/release.yml"
KEY = re.compile(r"^( *)([A-Za-z0-9_-]+):(?:\s+(.*))?$")
STEP_ITEM = re.compile(r"^( *)-\s*(.*)$")


def workflow_text():
    return WORKFLOW.read_text(encoding="utf-8")


def job_block(name):
    text = workflow_text()
    marker = f"\n  {name}:\n"
    after = text.split(marker, 1)[1]
    match = re.search(r"\n  [A-Za-z0-9_-]+:\n", after)
    return after[:match.start()] if match else after


def publish_job():
    return job_block("publish")


def checkout_steps(text):
    found = []
    job = None
    in_steps = False
    steps_indent = -1
    step_indent = -1
    current = None
    in_with = False
    with_indent = -1
    block_indent = None
    for raw in text.splitlines():
        stripped = raw.strip()
        if not stripped or stripped.startswith("#"):
            continue
        indent = len(raw) - len(raw.lstrip(" "))
        if block_indent is not None:
            if indent > block_indent:
                continue
            block_indent = None
        if indent == 2 and not stripped.startswith("-"):
            match = KEY.match(raw)
            if match:
                if current is not None:
                    found.append((job, current))
                    current = None
                job = match.group(2)
                in_steps = False
                in_with = False
                continue
        if job is None:
            continue
        if indent == 4 and stripped == "steps:":
            in_steps = True
            steps_indent = indent
            step_indent = -1
            in_with = False
            continue
        if not in_steps:
            continue
        if indent <= steps_indent:
            if current is not None:
                found.append((job, current))
                current = None
            in_steps = False
            in_with = False
            continue
        item = STEP_ITEM.match(raw)
        if item and (step_indent == -1 or indent == step_indent):
            if current is not None:
                found.append((job, current))
            step_indent = indent
            current = {"with": {}}
            in_with = False
            rest = item.group(2)
            key_match = KEY.match(rest)
            if key_match:
                key, value = key_match.group(2), (key_match.group(3) or "").strip()
                current[key] = value
                if key == "with" and not value:
                    in_with = True
                    with_indent = indent + 2
                elif re.fullmatch(r"[|>][+-]?\d*", value):
                    block_indent = indent + 2
            continue
        if current is None:
            continue
        key_match = KEY.match(raw)
        if not key_match:
            continue
        key = key_match.group(2)
        value = (key_match.group(3) or "").strip()
        if in_with and indent > with_indent:
            current["with"][key] = value
            continue
        if in_with and indent <= with_indent:
            in_with = False
        if key == "with" and not value:
            in_with = True
            with_indent = indent
        else:
            current[key] = value
            if re.fullmatch(r"[|>][+-]?\d*", value):
                block_indent = indent
    if current is not None:
        found.append((job, current))
    return [
        (job_name, step)
        for job_name, step in found
        if step.get("uses", "").split("@", 1)[0] == "actions/checkout"
    ]


class ReleaseWorkflowTests(unittest.TestCase):
    def test_release_jobs_do_not_use_caches(self):
        workflow = WORKFLOW.read_text(encoding="utf-8")
        self.assertIn("cache-mode: none", workflow.splitlines())
        self.assertEqual(workflow.count("cache-mode:"), 1)
        self.assertNotIn("ccache", workflow.lower())
        self.assertNotIn("actions/cache", workflow.lower())


class PublishJobTests(unittest.TestCase):
    def test_top_level_permissions_are_read_only(self):
        header = workflow_text().split("\njobs:\n", 1)[0]
        permissions = header.split("\npermissions:\n", 1)[1].split("\n\n", 1)[0]
        self.assertEqual(permissions.strip(), "contents: read")
        self.assertNotIn("write", permissions)

    def test_build_and_web_jobs_have_no_write_permissions(self):
        for name in ("build", "web"):
            with self.subTest(job=name):
                block = job_block(name)
                self.assertNotIn("permissions:", block)
                self.assertNotIn(": write", block)

    def test_publish_job_grants_release_and_attestation_permissions(self):
        permissions = publish_job().split("    permissions:\n", 1)[1].split("    env:\n", 1)[0]
        lines = {line.strip() for line in permissions.splitlines() if line.strip()}
        self.assertEqual(lines, {"contents: write", "attestations: write", "id-token: write"})

    def test_checkout_keeps_no_credentials(self):
        steps = checkout_steps(WORKFLOW.read_text(encoding="utf-8"))
        jobs = [job_name for job_name, _ in steps]
        self.assertEqual(jobs, ["build", "web", "publish"])
        for job_name, step in steps:
            with self.subTest(job=job_name):
                self.assertEqual(step["with"].get("persist-credentials"), "false")

    def test_write_token_is_not_in_the_job_environment(self):
        job_environment = publish_job().split("    env:\n", 1)[1].split("    steps:", 1)[0]
        self.assertNotIn("GH_TOKEN", job_environment)

    def test_checksums_are_generated_before_draft_upload(self):
        job = publish_job()
        notes_index = job.index("      - name: Prepare release notes")
        checksum_cmd_index = job.index("python tools/package_release.py --checksums --output dist")
        checksum_verify_index = job.index("test -s dist/SHA256SUMS")
        upload_index = job.index("      - name: Create or refresh draft and upload files")
        self.assertLess(notes_index, checksum_cmd_index)
        self.assertLess(checksum_cmd_index, checksum_verify_index)
        self.assertLess(checksum_verify_index, upload_index)

    def test_build_provenance_attestations_run_before_publish(self):
        job = publish_job()
        diff_index = job.index('if ! diff -u "$RUNNER_TEMP/expected-release-assets" "$RUNNER_TEMP/actual-release-assets"; then')
        attest_match = re.search(r"uses:\s+actions/attest-build-provenance@\S+", job)
        self.assertIsNotNone(attest_match)
        attest_index = attest_match.start()
        subject_index = job.index("subject-path: dist/*")
        publish_index = job.index('gh release edit "$RELEASE_TAG" --draft=false')
        self.assertLess(diff_index, attest_index)
        self.assertLess(attest_index, subject_index)
        self.assertLess(subject_index, publish_index)


if __name__ == "__main__":
    unittest.main()
