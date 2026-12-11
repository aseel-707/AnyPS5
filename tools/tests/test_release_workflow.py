import re
import unittest
from pathlib import Path

WORKFLOW = Path(__file__).resolve().parents[2] / ".github/workflows/release.yml"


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
        job = publish_job()
        checkout = job.split("      - uses: actions/checkout@v7", 1)[1].split("      - uses:", 1)[0]
        self.assertIn("persist-credentials: false", checkout)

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
