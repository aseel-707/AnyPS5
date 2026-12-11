import re
import unittest
from pathlib import Path

REPOSITORY = Path(__file__).resolve().parents[2]
WORKFLOWS_DIR = REPOSITORY / ".github/workflows"
PAGES_WORKFLOW = WORKFLOWS_DIR / "pages.yml"
KEY = re.compile(r"^( *)([A-Za-z0-9_-]+):(?:\s+(.*))?$")
STEP_ITEM = re.compile(r"^( *)-\s*(.*)$")
BLOCK_SCALAR = re.compile(r"^[|>][+-]?\d*$")
FLOW_PAIR = re.compile(r"([A-Za-z0-9_-]+)\s*:\s*([^,\s}]+)")


class Node:
    def __init__(self, value=""):
        self.value = value
        self.children = {}


def strip_comment(value):
    return re.sub(r"(?:^|\s)#.*$", "", value).strip()


def parse_mapping(text):
    root = Node()
    stack = [(-1, root)]
    block_indent = None
    for line in text.splitlines():
        stripped = line.strip()
        if not stripped or stripped.startswith("#"):
            continue
        indent = len(line) - len(line.lstrip(" "))
        if block_indent is not None:
            if indent > block_indent:
                continue
            block_indent = None
        if stripped.startswith("-"):
            continue
        match = KEY.match(line)
        if match is None:
            continue
        indent = len(match.group(1))
        while stack[-1][0] >= indent:
            stack.pop()
        value = strip_comment(match.group(3) or "")
        node = Node(value)
        stack[-1][1].children[match.group(2)] = node
        stack.append((indent, node))
        if BLOCK_SCALAR.match(value):
            block_indent = indent
    return root


def permission_map(node):
    if node is None:
        return {}
    found = {}
    value = node.value.strip()
    if value == "write-all":
        found["*"] = "write"
    elif value.startswith("{") and value.endswith("}"):
        for key, perm in FLOW_PAIR.findall(value[1:-1]):
            found[key] = perm.strip("'\"")
    for key, child in node.children.items():
        found[key] = child.value.strip("'\"")
    return found


def parse_job_steps(text):
    jobs = {}
    in_jobs = False
    job = None
    in_steps = False
    steps_indent = -1
    step_indent = -1
    current = None
    in_with = False
    with_indent = -1
    block_indent = None

    def flush_step():
        nonlocal current
        if job is not None and current is not None:
            jobs.setdefault(job, []).append(current)
            current = None

    for raw in text.splitlines():
        stripped = raw.strip()
        if not stripped or stripped.startswith("#"):
            continue
        indent = len(raw) - len(raw.lstrip(" "))
        if block_indent is not None:
            if indent > block_indent:
                continue
            block_indent = None
        if indent == 0:
            flush_step()
            in_jobs = stripped == "jobs:"
            job = None
            in_steps = False
            in_with = False
            continue
        if not in_jobs:
            continue
        if indent == 2 and not stripped.startswith("-"):
            match = KEY.match(raw)
            if match:
                flush_step()
                job = match.group(2)
                jobs.setdefault(job, [])
                in_steps = False
                in_with = False
                continue
        if job is None:
            continue
        if indent == 4 and stripped == "steps:":
            flush_step()
            in_steps = True
            steps_indent = indent
            step_indent = -1
            in_with = False
            continue
        if not in_steps:
            continue
        if indent <= steps_indent:
            flush_step()
            in_steps = False
            in_with = False
            continue
        item = STEP_ITEM.match(raw)
        if item and (step_indent == -1 or indent == step_indent):
            flush_step()
            step_indent = indent
            current = {"with": {}}
            in_with = False
            rest = item.group(2)
            key_match = KEY.match(rest)
            if key_match:
                key = key_match.group(2)
                value = strip_comment(key_match.group(3) or "")
                current[key] = value
                if key == "with":
                    if value.startswith("{") and value.endswith("}"):
                        for wkey, wval in FLOW_PAIR.findall(value[1:-1]):
                            current["with"][wkey] = wval.strip("'\"")
                    elif not value:
                        in_with = True
                        with_indent = indent + 2
                elif BLOCK_SCALAR.match(value):
                    block_indent = indent + 2
            continue
        if current is None:
            continue
        key_match = KEY.match(raw)
        if key_match is None:
            continue
        key = key_match.group(2)
        value = strip_comment(key_match.group(3) or "")
        if in_with and indent > with_indent:
            current["with"][key] = value.strip("'\"")
            continue
        if in_with and indent <= with_indent:
            in_with = False
        if key == "with":
            if value.startswith("{") and value.endswith("}"):
                for wkey, wval in FLOW_PAIR.findall(value[1:-1]):
                    current["with"][wkey] = wval.strip("'\"")
            elif not value:
                in_with = True
                with_indent = indent
        else:
            current[key] = value
            if BLOCK_SCALAR.match(value):
                block_indent = indent
    flush_step()
    return jobs


def is_checkout_step(step):
    uses = step.get("uses", "").strip("'\"")
    return uses == "actions/checkout" or uses.startswith("actions/checkout@")


def top_level_write_problems(text):
    root = parse_mapping(text)
    perms = permission_map(root.children.get("permissions"))
    return [
        f"top-level permission {scope}: {level}"
        for scope, level in sorted(perms.items())
        if level == "write"
    ]


def checkout_problems(text):
    found = []
    for job_name, steps in parse_job_steps(text).items():
        for index, step in enumerate(steps, 1):
            if not is_checkout_step(step):
                continue
            persist = step["with"].get("persist-credentials", "").strip("'\"").lower()
            if persist != "false":
                found.append(f"job {job_name} step {index} omits persist-credentials: false")
    return found


def pages_isolation_problems(text):
    found = []
    root = parse_mapping(text)
    jobs = root.children.get("jobs", Node()).children
    build = jobs.get("build")
    deploy = jobs.get("deploy")
    if build is None:
        found.append("missing build job")
    else:
        build_perms = permission_map(build.children.get("permissions"))
        for forbidden in ("*", "pages", "id-token"):
            if build_perms.get(forbidden) == "write":
                found.append(f"build job grants {forbidden}: write")
    if deploy is None:
        found.append("missing deploy job")
    else:
        deploy_perms = permission_map(deploy.children.get("permissions"))
        for required in ("pages", "id-token"):
            if deploy_perms.get(required) != "write":
                found.append(f"deploy job does not grant {required}: write")
        steps = parse_job_steps(text).get("deploy", [])
        if any(is_checkout_step(step) for step in steps):
            found.append("deploy job runs actions/checkout")
    return found


class WorkflowSecurityTests(unittest.TestCase):
    def test_no_workflow_grants_top_level_write_permissions(self):
        found = []
        paths = sorted(WORKFLOWS_DIR.glob("*.yml"))
        self.assertTrue(paths)
        for path in paths:
            for problem in top_level_write_problems(path.read_text(encoding="utf-8")):
                found.append(f"{path.name}: {problem}")
        self.assertEqual(found, [])

    def test_every_checkout_disables_persisted_credentials(self):
        found = []
        checkout_count = 0
        for path in sorted(WORKFLOWS_DIR.glob("*.yml")):
            text = path.read_text(encoding="utf-8")
            for steps in parse_job_steps(text).values():
                checkout_count += sum(1 for step in steps if is_checkout_step(step))
            for problem in checkout_problems(text):
                found.append(f"{path.name}: {problem}")
        self.assertGreater(checkout_count, 0)
        self.assertEqual(found, [])

    def test_pages_workflow_isolates_build_and_deploy(self):
        text = PAGES_WORKFLOW.read_text(encoding="utf-8")
        self.assertEqual(pages_isolation_problems(text), [])

    def test_top_level_write_permission_fails(self):
        block_write = "permissions:\n  contents: read\n  pages: write\njobs:\n  build:\n    runs-on: ubuntu-latest\n"
        flow_write = "permissions: { pull-requests: write }\njobs:\n  build:\n    runs-on: ubuntu-latest\n"
        all_write = "permissions: write-all\njobs:\n  build:\n    runs-on: ubuntu-latest\n"
        self.assertEqual(top_level_write_problems(block_write), ["top-level permission pages: write"])
        self.assertEqual(top_level_write_problems(flow_write), ["top-level permission pull-requests: write"])
        self.assertEqual(top_level_write_problems(all_write), ["top-level permission *: write"])

    def test_checkout_without_persist_credentials_fails(self):
        inline_checkout = (
            "jobs:\n"
            "  build:\n"
            "    runs-on: ubuntu-latest\n"
            "    steps:\n"
            "      - uses: actions/checkout@v7\n"
        )
        multiline_checkout = (
            "jobs:\n"
            "  build:\n"
            "    runs-on: ubuntu-latest\n"
            "    steps:\n"
            "      - id: checkout\n"
            "        uses: actions/checkout@v7\n"
            "        with:\n"
            "          fetch-depth: 0\n"
        )
        self.assertEqual(checkout_problems(inline_checkout), ["job build step 1 omits persist-credentials: false"])
        self.assertEqual(checkout_problems(multiline_checkout), ["job build step 1 omits persist-credentials: false"])

    def test_checkout_text_inside_run_block_is_ignored(self):
        workflow = (
            "jobs:\n"
            "  build:\n"
            "    runs-on: ubuntu-latest\n"
            "    steps:\n"
            "      - name: Print example\n"
            "        run: |\n"
            "          - uses: actions/checkout@v7\n"
            "      - uses: actions/checkout@v7\n"
            "        with:\n"
            "          persist-credentials: false\n"
        )
        self.assertEqual(checkout_problems(workflow), [])

    def test_pages_build_with_write_permissions_fails(self):
        workflow = (
            "permissions: {}\n"
            "jobs:\n"
            "  build:\n"
            "    permissions:\n"
            "      contents: read\n"
            "      pages: write\n"
            "      id-token: write\n"
            "    steps:\n"
            "      - uses: actions/checkout@v7\n"
            "        with:\n"
            "          persist-credentials: false\n"
            "  deploy:\n"
            "    permissions:\n"
            "      pages: write\n"
            "      id-token: write\n"
            "    steps:\n"
            "      - uses: actions/deploy-pages@v5\n"
        )
        self.assertEqual(
            pages_isolation_problems(workflow),
            ["build job grants pages: write", "build job grants id-token: write"],
        )

    def test_pages_deploy_with_checkout_fails(self):
        workflow = (
            "permissions: {}\n"
            "jobs:\n"
            "  build:\n"
            "    permissions:\n"
            "      contents: read\n"
            "    steps:\n"
            "      - uses: actions/checkout@v7\n"
            "        with:\n"
            "          persist-credentials: false\n"
            "  deploy:\n"
            "    permissions:\n"
            "      pages: write\n"
            "      id-token: write\n"
            "    steps:\n"
            "      - uses: actions/checkout@v7\n"
            "        with:\n"
            "          persist-credentials: false\n"
            "      - uses: actions/deploy-pages@v5\n"
        )
        self.assertEqual(pages_isolation_problems(workflow), ["deploy job runs actions/checkout"])


if __name__ == "__main__":
    unittest.main()
