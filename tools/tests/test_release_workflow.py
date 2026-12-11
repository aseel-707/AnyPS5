import re
import unittest
from pathlib import Path

WORKFLOW = Path(__file__).resolve().parents[2] / ".github/workflows/release.yml"
KEY = re.compile(r"^( *)([A-Za-z0-9_-]+):(?:\s+(.*))?$")
STEP_ITEM = re.compile(r"^( *)-\s*(.*)$")


def publish_job():
    return WORKFLOW.read_text(encoding="utf-8").split("\n  publish:\n", 1)[1]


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


class PublishJobTests(unittest.TestCase):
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


if __name__ == "__main__":
    unittest.main()
