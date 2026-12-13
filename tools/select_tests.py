import argparse
import collections
import errno
import functools
import importlib.util
import json
import os
import re
import shutil
import subprocess
import sys
import tempfile
from contextlib import contextmanager
from pathlib import Path

REGISTRATION_SPEC = importlib.util.spec_from_file_location("check_test_registration", Path(__file__).with_name("check_test_registration.py"))
REGISTRATION = importlib.util.module_from_spec(REGISTRATION_SPEC)
REGISTRATION_SPEC.loader.exec_module(REGISTRATION)

FULL = re.compile(r"^CMakeLists\.txt$|^core/libs/(?:.+/)?CMakeLists\.txt$|^core/libs/.+\.cmake$"
                  r"|^\.github/workflows/build\.yml$|^3rdparty/|^cmake/|^\.gitmodules$|^tools/select_tests\.py$")
LOCAL = re.compile(r"(^|/)CMakeLists\.txt$|\.cmake$")
PR_BROAD_CHANGES = {
    "CMakeLists.txt",
    ".github/workflows/build.yml",
    "tools/build_mingw_host_only_tests.py",
    "tools/build_changed_guest_tests.py",
}
CORE_LIBS_HEADER_SUFFIXES = (".h", ".hpp", ".hh", ".inl")
PREFIX_TESTS = (
    ("core/libs/prx/", re.compile(r"^patched_libraries$")),
    ("core/libs/nid/", re.compile(r"^nid_")),
)
BATCH = 20000
CTEST_INDEX_PREFIX = "0,0,0,"


def read_cmake_cache(path):
    cache = {}
    for line in (Path(path) / "CMakeCache.txt").read_text(encoding="utf-8-sig").splitlines():
        name, _, value = line.partition("=")
        cache[name.partition(":")[0]] = value
    return cache


def ctest_program(cache):
    configured = cache.get("CMAKE_CTEST_COMMAND")
    return (shutil.which(configured) if configured else None) or "ctest"


class Build:
    def __init__(self, path):
        cache = read_cmake_cache(path)
        self.path = os.path.normpath(cache["CMAKE_CACHEFILE_DIR"])
        self.source = os.path.normpath(cache["CMAKE_HOME_DIRECTORY"])
        try:
            same_directory = os.path.samefile(path, self.path)
        except FileNotFoundError:
            same_directory = False
        if not same_directory:
            raise ValueError(f"CMake cache belongs to {self.path}; configure this directory first")
        self.program = cache.get("CMAKE_MAKE_PROGRAM") or "ninja"
        self.ctest = ctest_program(cache)
        self.encoding = "utf-8"
        if sys.platform == "win32":
            try:
                codepage = self.run("-t", "wincodepage", errors="replace").strip()
            except subprocess.CalledProcessError as error:
                detail = (error.stderr or "").strip() or error
                raise ValueError(f"{self.program} -t wincodepage failed; select_tests needs a build directory generated for Ninja 1.11 or newer: {detail}") from error
            self.encoding = {"Build file encoding: UTF-8": "utf-8", "Build file encoding: ANSI": "mbcs"}[codepage]

    def run(self, *args, errors="strict"):
        return subprocess.run([self.program, "-C", self.path, *args], capture_output=True, text=True,
                              encoding=self.encoding, errors=errors, check=True).stdout

    def absolute(self, path):
        absolute = os.path.normpath(path if os.path.isabs(path) else os.path.join(self.path, path))
        for root in sorted((self.path, self.source), key=len, reverse=True):
            if inside(absolute, root):
                return real_path(root).rstrip(os.sep) + absolute[len(root.rstrip(os.sep)):]
        return absolute

    def key(self, path):
        return os.path.normcase(self.absolute(path))

    def repo(self, path):
        absolute = self.absolute(path)
        source, build = real_path(self.source), real_path(self.path)
        if not inside(absolute, source):
            return None
        if inside(build, source) and inside(absolute, build):
            return None
        return relative(absolute, source)

    def query(self, targets):
        found = {}
        for batch in chunks(targets):
            current, section = None, None
            for line in self.run("-t", "query", *batch).splitlines():
                if not line.startswith(" "):
                    current = line.rstrip(":")
                    found[current] = {"inputs": [], "phony": False}
                elif line.startswith("  input: "):
                    section = "inputs"
                    found[current]["phony"] = line.strip() == "input: phony"
                elif line.startswith("  outputs:"):
                    section = None
                elif section and line.startswith("    "):
                    found[current]["inputs"].append(line.strip().removeprefix("|| ").removeprefix("| "))
        return found

    def walk(self, roots):
        built = {line.rpartition(": ")[0] for line in self.run("-t", "targets", "all").splitlines()}
        nodes, todo = {}, list(roots)
        while todo:
            batch = sorted({t for t in todo if t not in nodes and t in built})
            if not batch:
                break
            nodes.update(self.query(batch))
            todo = [i for t in batch for i in nodes.get(t, {"inputs": []})["inputs"]]
        return nodes

    def leaves(self):
        leaves, todo, seen = set(), ["all"], set()
        while todo:
            batch = sorted(set(todo) - seen)
            seen.update(batch)
            nodes = self.query(batch) if batch else {}
            todo = [i for t in batch if nodes.get(t, {}).get("phony") for i in nodes[t]["inputs"]]
            leaves.update(t for t in batch if t in nodes and not nodes[t]["phony"])
        return sorted(leaves)

    def outputs(self, paths):
        built = {line.rpartition(": ")[0] for line in self.run("-t", "targets", "all").splitlines()}
        return [path for path in paths if path in built]

    def tests(self, *arguments):
        listing = ctest_listing([self.ctest, "--test-dir", self.path], *arguments)
        missing = {test["name"] for test in listing["tests"] if not test.get("command")}
        if missing:
            commands = self.test_commands(missing)
            for test in listing["tests"]:
                candidates = commands.get(test["name"], set())
                if test["name"] in missing and len(candidates) == 1:
                    command = next(iter(candidates))
                    if command and os.path.isabs(command[0]):
                        test["command"] = list(command)
        return listing, listing["tests"]

    def test_commands(self, names):
        found, visited, pending = collections.defaultdict(set), set(), [Path(self.path)]
        while pending:
            try:
                directory = pending.pop().resolve()
            except RuntimeError:
                continue
            file = directory / "CTestTestfile.cmake"
            if directory in visited or not file.is_file():
                continue
            visited.add(directory)
            try:
                commands = list(REGISTRATION.commands(file.read_text(encoding="utf-8-sig")))
            except (OSError, UnicodeError, ValueError):
                continue
            for command, arguments in commands:
                if command == "subdirs":
                    pending.extend(directory / argument for argument in arguments)
                elif command == "add_test" and arguments and arguments[0] in names:
                    found[arguments[0]].add(tuple(arguments[1:]))
        return found

    def output(self, path):
        absolute = self.absolute(path)
        build = real_path(self.path)
        if not inside(absolute, build):
            return None
        return relative(absolute, build)

    def target(self, test):
        command = test.get("command") or []
        if not command:
            return None
        if command[1:3] != ["-E", "env"] or Path(command[0]).stem.casefold() != "cmake":
            return self.output(command[0])
        arguments = iter(command[3:])
        for part in arguments:
            if part == "--":
                executable = next(arguments, "")
                break
            if part == "--modify":
                next(arguments, None)
            elif part.startswith("--unset="):
                continue
            elif part.startswith("-"):
                return None
            elif "=" not in part:
                executable = part
                break
        else:
            return None
        if not os.path.isabs(executable):
            if not os.path.dirname(executable) or os.path.splitdrive(executable)[0]:
                return None
            directory = next((prop["value"] for prop in test.get("properties", ())
                              if prop["name"] == "WORKING_DIRECTORY"), self.path)
            executable = os.path.join(directory, executable)
        return self.output(executable)


@functools.lru_cache(maxsize=None)
def real_path(path):
    return os.path.realpath(path)


def inside(path, root):
    prefix = os.path.normcase(root).rstrip(os.sep) + os.sep
    return os.path.normcase(path).startswith(prefix)


def relative(path, root):
    root_len = len(root.rstrip(os.sep))
    return path[root_len + 1:].replace(os.sep, "/")


def paths(arguments):
    for argument in arguments:
        value = argument.partition("=")[2] if argument.startswith("-D") else argument
        if os.path.isabs(value):
            yield value


def changed_paths(path):
    data = Path(path).read_bytes()
    if b"\0" in data:
        return [name for name in data.decode("utf-8").split("\0") if name]
    text = data.decode("utf-8-sig")
    return [line for line in re.split(r"\r\n?|\n", text) if line]


def dependency_path(data, base):
    try:
        text = data.decode("utf-8")
    except UnicodeDecodeError:
        if sys.platform != "win32":
            raise
        return data.decode("mbcs")
    if sys.platform != "win32":
        return text
    try:
        ansi = data.decode("mbcs")
    except UnicodeDecodeError:
        return text
    if ansi != text and os.path.exists(os.path.join(base, ansi)) and not os.path.exists(os.path.join(base, text)):
        return ansi
    return text


def chunks(names):
    batch, size = [], 0
    for name in names:
        length = len(name) + 1
        if sys.platform == "win32":
            length = len(subprocess.list2cmdline([name]).encode("utf-16-le", "surrogatepass")) // 2 + 1
        if batch and size + length > BATCH:
            yield batch
            batch, size = [], 0
        batch.append(name)
        size += length
    if batch:
        yield batch


def _unique_json_object(pairs):
    result = {}
    for key, value in pairs:
        if key in result:
            raise ValueError(f"duplicate test graph JSON key {key!r}")
        result[key] = value
    return result


class GraphError(ValueError):
    pass


def load_graph(path):
    try:
        text = Path(path).read_text(encoding="utf-8-sig")
    except (OSError, UnicodeError) as error:
        raise GraphError(f"{path}: {error}") from error
    try:
        graph = json.loads(text, object_pairs_hook=_unique_json_object)
    except RecursionError as error:
        raise GraphError(f"{path}: test graph is nested too deeply") from error
    except ValueError as error:
        raise GraphError(f"{path}: {error}") from error
    if not isinstance(graph, dict) or not isinstance(graph.get("tests"), dict) or not isinstance(graph.get("closures"), dict):
        raise GraphError(f"{path}: invalid test graph (expected tests and closures objects)")
    fields = ("registered", "arguments", "sets", "requires", "depends")
    for name, test in graph["tests"].items():
        if (not isinstance(name, str) or not isinstance(test, dict) or "target" not in test
                or not (test["target"] is None or isinstance(test["target"], str))
                or any(not isinstance(test.get(field), list)
                       or any(not isinstance(item, str) for item in test[field]) for field in fields)):
            raise GraphError(f"{path}: invalid test graph entry {name!r}")
    for name, paths in graph["closures"].items():
        if not isinstance(name, str) or not isinstance(paths, list) or any(not isinstance(path, str) for path in paths):
            raise GraphError(f"{path}: invalid test graph closure {name!r}")
    for name, test in graph["tests"].items():
        if test["target"] is not None and test["target"] not in graph["closures"]:
            raise GraphError(f"{path}: invalid test graph entry {name!r}: missing closure for {test['target']!r}")
    return graph


def dump(build, out):
    repo, key = functools.lru_cache(maxsize=None)(build.repo), functools.lru_cache(maxsize=None)(build.key)
    deps = collections.defaultdict(set)
    current = None
    recorded = subprocess.run([build.program, "-C", build.path, "-t", "deps"], capture_output=True, check=True).stdout
    for line in recorded.splitlines():
        if not line.startswith(b" ") and b": #deps" in line:
            current = key(line.split(b": #deps")[0].decode(build.encoding))
        elif line.strip() and current:
            path = repo(dependency_path(line.strip(), build.path))
            if path:
                deps[current].add(path)
    listing, listed = build.tests()
    graph = listing["backtraceGraph"]
    arguments = {test["name"]: {build.output(path) for path in paths((test.get("command") or [])[1:])} - {None}
                 for test in listed}
    outputs = set(build.outputs(sorted(set().union(*arguments.values()))))
    targets = ({build.target(t) for t in listed} - {None}) | outputs
    nodes = build.walk(sorted(targets))
    closures = {}
    for target in sorted(targets):
        files, seen, todo = set(), set(), [target]
        while todo:
            name = todo.pop()
            if name in seen:
                continue
            seen.add(name)
            path = repo(name)
            if path:
                files.add(path)
            files |= deps.get(key(name), set())
            todo.extend(nodes.get(name, {"inputs": []})["inputs"])
        closures[target] = sorted(files)
    tests = {}
    for test in listed:
        registered, node = set(), test.get("backtrace")
        while node is not None:
            registered.add(repo(graph["files"][graph["nodes"][node]["file"]]))
            node = graph["nodes"][node].get("parent")
        props = {p["name"]: p["value"] for p in test.get("properties", [])}
        inputs = {repo(a) for a in paths((test.get("command") or [])[1:])} - {None}
        inputs.update(path for target in arguments[test["name"]] & outputs for path in closures[target])
        tests[test["name"]] = {"registered": sorted(registered - {None}), "arguments": sorted(inputs),
                               "requires": props.get("FIXTURES_REQUIRED", []), "sets": props.get("FIXTURES_SETUP", []),
                               "depends": props.get("DEPENDS", []), "target": build.target(test)}
    with open(out, "w", encoding="utf-8") as file:
        json.dump({"tests": tests, "closures": closures}, file)
    print(f"{len(tests)} tests, {len(closures)} build targets, {len(deps)} objects with header deps")


def broad_pr_changes(changed):
    broad = []
    for raw in changed:
        path = Path(raw).as_posix()
        if (FULL.search(path)
                or path in PR_BROAD_CHANGES
                or (path.startswith("core/libs/") and path.endswith(CORE_LIBS_HEADER_SUFFIXES))):
            broad.append(path)
    return broad


def select(graph, changed, reasons=None):
    full = [f for f in changed if FULL.search(f)]
    if full:
        return None, full
    tests, closures = graph["tests"], {t: set(f) for t, f in graph["closures"].items()}
    files = set(changed)
    unknown = {path for path in files if "/" in path and not LOCAL.search(path)}
    for scope in closures.values():
        if not unknown:
            break
        unknown.difference_update(unknown & scope)
    for test in tests.values():
        if not unknown:
            break
        unknown.difference_update(test["arguments"])
    dirs = tuple(f.rpartition("/")[0] + "/" for f in changed if "/" in f and (LOCAL.search(f) or f in unknown))
    affected = {target for target, scope in closures.items()
                if not files.isdisjoint(scope) or (dirs and any(path.startswith(dirs) for path in scope))}
    picked = set()
    for name, test in tests.items():
        arguments, registered = set(test["arguments"]), set(test["registered"])
        if (test["target"] is None or test["target"] in affected
                or not files.isdisjoint(registered) or not files.isdisjoint(arguments)
                or (dirs and any(path.startswith(dirs) for path in arguments | registered))):
            picked.add(name)
            if reasons is not None:
                scope = closures.get(test["target"], set()) | arguments
                reasons[name] = (["no build executable"] if test["target"] is None else [])
                reasons[name] += ["input: " + path for path in sorted(files & scope)]
                reasons[name] += ["registration: " + path for path in sorted(files & set(test["registered"]))]
                reasons[name] += ["directory: " + directory for directory in dirs
                                  if any(path.startswith(directory) for path in scope | set(test["registered"]))]
    normalized = [Path(path).as_posix() for path in changed]
    for prefix, pattern in PREFIX_TESTS:
        if any(path.startswith(prefix) for path in normalized):
            for name in tests:
                if pattern.match(name):
                    picked.add(name)
                    if reasons is not None:
                        reasons.setdefault(name, []).append("prefix: " + prefix)
    setups, consumers = collections.defaultdict(set), collections.defaultdict(set)
    for name, test in tests.items():
        for fixture in test["sets"]:
            setups[fixture].add(name)
        for fixture in test["requires"]:
            consumers[fixture].add(name)
    todo = list(picked)
    while todo:
        name = todo.pop()
        test = tests[name]
        for extra in set(test["depends"]).union(*(setups[f] for f in test["requires"]),
                                               *(consumers[f] for f in test["sets"])):
            if extra not in tests:
                continue
            if reasons is not None:
                if set(test["requires"]) & set(tests[extra]["sets"]):
                    kind = "fixture setup for: "
                elif set(test["sets"]) & set(tests[extra]["requires"]):
                    kind = "fixture consumer of: "
                else:
                    kind = "dependency of: "
                reasons.setdefault(extra, []).append(kind + name)
            if extra not in picked:
                picked.add(extra)
                todo.append(extra)
    return picked, []


def selection_details(graph, changed, picked):
    if picked is None:
        return {"executable_outputs": None, "paths_without_exact_match": None}
    unmatched = set(changed)
    outputs = set()
    for name in picked:
        test = graph["tests"][name]
        unmatched.difference_update(test["arguments"])
        unmatched.difference_update(test["registered"])
        if test["target"] is not None:
            outputs.add(test["target"])
    for target in outputs:
        unmatched.difference_update(graph["closures"][target])
    return {"executable_outputs": sorted(outputs), "paths_without_exact_match": sorted(unmatched)}


def ctest_listing(command, *arguments):
    return json.loads(subprocess.run([*command, "--show-only=json-v1", *arguments],
                                     capture_output=True, text=True, encoding="utf-8", check=True).stdout)


@contextmanager
def ctest_index_file(indices):
    with tempfile.TemporaryDirectory() as directory:
        path = Path(directory) / "indices.txt"
        path.write_text(indices + "\n", encoding="utf-8")
        yield str(path)


def disabled(test):
    return any(p.get("name") == "DISABLED" and p.get("value") is True for p in test.get("properties") or [])


def ctest_regex_escape(text):
    return re.sub(r"([.^$*+?{}\[\]\\|()])", r"\\\1", text)


def resolve_enabled_fixtures(listed, indices):
    enabled = {i: t for i, t in enumerate(listed, 1) if not disabled(t)}
    setups = collections.defaultdict(set)
    cleanups = collections.defaultdict(set)
    for i, test in enabled.items():
        props = {p["name"]: p["value"] for p in test.get("properties") or []}
        for fixture in props.get("FIXTURES_SETUP") or []:
            setups[fixture].add(i)
        for fixture in props.get("FIXTURES_CLEANUP") or []:
            cleanups[fixture].add(i)
    resolved = {i for i in indices if i in enabled}
    todo = list(resolved)
    while todo:
        props = {p["name"]: p["value"] for p in enabled[todo.pop()].get("properties") or []}
        extra = set()
        for fixture in props.get("FIXTURES_REQUIRED") or []:
            extra.update(setups[fixture])
            extra.update(cleanups[fixture])
        for fixture in props.get("FIXTURES_SETUP") or []:
            extra.update(cleanups[fixture])
        for member in extra - resolved:
            resolved.add(member)
            todo.append(member)
    return sorted(resolved)


def disabled_fixture_exclude_args(tests):
    setups, cleanups = set(), set()
    for test in tests:
        if not disabled(test):
            continue
        props = {p["name"]: p["value"] for p in test.get("properties") or []}
        setups.update(props.get("FIXTURES_SETUP") or [])
        cleanups.update(props.get("FIXTURES_CLEANUP") or [])
    args = []
    if setups:
        args.extend(["-FS", "^(" + "|".join(ctest_regex_escape(name) for name in sorted(setups)) + ")$"])
    if cleanups:
        args.extend(["-FC", "^(" + "|".join(ctest_regex_escape(name) for name in sorted(cleanups)) + ")$"])
    return args


def plan_for_indices(build, listed, indices):
    resolved = resolve_enabled_fixtures(listed, indices)
    if not resolved:
        skip = {build.target(t) for t in listed} - {None}
        return {}, [t for t in build.leaves() if t not in skip], len(listed)
    resolved_set = set(resolved)
    with ctest_index_file(CTEST_INDEX_PREFIX + ",".join(map(str, resolved))) as index_file:
        _, selected = build.tests("-FA", ".*", "-I", index_file)
    names = {t["name"] for t in selected if not disabled(t)}
    run = {i: t["name"] for i, t in enumerate(listed, 1) if i in resolved_set and not disabled(t) and t["name"] in names}
    if any(not t.get("command") for i, t in enumerate(listed, 1) if i in run):
        return run, build.leaves(), len(listed)
    kept_tests = [t for i, t in enumerate(listed, 1) if i in run]
    keep = {build.target(t) for t in kept_tests}
    keep.update(build.output(a) for t in kept_tests for a in paths(t.get("command") or []))
    skip = {build.target(t) for i, t in enumerate(listed, 1) if i not in run} - keep - {None}
    targets = [t for t in build.leaves() if t not in skip]
    return run, targets + build.outputs(sorted(keep - set(targets) - {None})), len(listed)


def plan(build, graph, picked):
    _, listed = build.tests()
    indices = [i for i, t in enumerate(listed, 1)
               if not disabled(t) and (t["name"] in picked or t["name"] not in graph["tests"])]
    return plan_for_indices(build, listed, indices)


def partition_tests(pool, shard_count, target_of=None):
    if shard_count < 1:
        raise ValueError("shard count must be at least 1")
    if not pool:
        return [[] for _ in range(shard_count)]
    parent = list(range(len(pool)))

    def find(node):
        while parent[node] != node:
            parent[node] = parent[parent[node]]
            node = parent[node]
        return node

    def union(left, right):
        a, b = find(left), find(right)
        if a != b:
            parent[b] = a

    by_name = {test["name"]: pos for pos, (_, test) in enumerate(pool)}
    fixtures = {}
    targets = {}
    for pos, (_, test) in enumerate(pool):
        props = {p["name"]: p["value"] for p in test.get("properties") or []}
        for key in ("FIXTURES_SETUP", "FIXTURES_REQUIRED", "FIXTURES_CLEANUP"):
            for fixture in props.get(key) or []:
                first = fixtures.setdefault(fixture, pos)
                union(first, pos)
        for dependency in props.get("DEPENDS") or []:
            if dependency in by_name:
                union(pos, by_name[dependency])
        if target_of is not None:
            target = target_of(test)
            if target is not None:
                first = targets.setdefault(target, pos)
                union(first, pos)

    groups = collections.defaultdict(list)
    for pos in range(len(pool)):
        groups[find(pos)].append(pos)

    def component_target_count(members):
        if target_of is None:
            return 0
        return len({target for m in members if (target := target_of(pool[m][1])) is not None})

    components = sorted(
        groups.values(),
        key=lambda members: (-component_target_count(members), -len(members), min(pool[m][1]["name"] for m in members)),
    )
    shards = [[] for _ in range(shard_count)]
    target_loads = [0] * shard_count
    test_loads = [0] * shard_count
    for members in components:
        bucket = min(range(shard_count), key=lambda idx: (target_loads[idx], test_loads[idx], idx))
        shards[bucket].extend(pool[m][0] for m in members)
        target_loads[bucket] += component_target_count(members)
        test_loads[bucket] += len(members)
    return [sorted(indices) for indices in shards]


def write_selection(build, run, targets):
    target_list = " ".join(escape(t) for t in targets)
    phony = f"build selected: phony {target_list}\n" if target_list else "build selected: phony\n"
    Path(build.path, "select.ninja").write_text("include build.ninja\n" + phony, encoding=build.encoding)
    Path(build.path, "select.tests").write_text(json.dumps(run) + "\n", encoding="utf-8")


def shard_build(build, shard_index, shard_count):
    if shard_count < 1:
        raise ValueError("shard count must be at least 1")
    if not 0 <= shard_index < shard_count:
        raise ValueError(f"shard index {shard_index} out of range for {shard_count} shards")
    selected_path = Path(build.path, "select.tests")
    try:
        existing = read_test_selection(selected_path)
    except FileNotFoundError:
        existing = None
    if existing is not None and not existing:
        write_selection(build, {}, [])
        return 0, 0, 0
    _, listed = build.tests()
    if existing is not None:
        pool = [(i, t) for i, t in enumerate(listed, 1) if not disabled(t) and existing.get(str(i)) == t["name"]]
        if len(pool) != len(existing):
            raise ValueError(f"{selected_path}: CTest registration changed. Run select again before sharding")
    else:
        pool = [(i, t) for i, t in enumerate(listed, 1) if not disabled(t)]
    shards = partition_tests(pool, shard_count, target_of=build.target)
    indices = shards[shard_index]
    if not indices:
        write_selection(build, {}, [])
        return 0, len(pool), 0
    run, targets, _ = plan_for_indices(build, listed, indices)
    write_selection(build, run, targets)
    return len(run), len(pool), len(targets)


def merge_graphs(out, graph_paths):
    if not graph_paths:
        raise ValueError("at least one test graph is required")
    merged_tests = {}
    merged_closures = collections.defaultdict(set)
    fields = ("registered", "arguments", "requires", "sets", "depends")
    for path in graph_paths:
        graph = load_graph(path)
        for target, files in graph["closures"].items():
            merged_closures[target].update(files)
        for name, test in graph["tests"].items():
            if name not in merged_tests:
                merged_tests[name] = {
                    "target": test["target"],
                    **{field: set(test[field]) for field in fields},
                }
            else:
                if merged_tests[name]["target"] != test["target"]:
                    raise ValueError(f"{path}: conflicting target for test {name!r}")
                for field in fields:
                    merged_tests[name][field].update(test[field])
    tests_out = {
        name: {"target": entry["target"], **{field: sorted(entry[field]) for field in fields}}
        for name, entry in sorted(merged_tests.items())
    }
    closures_out = {target: sorted(files) for target, files in sorted(merged_closures.items())}
    with open(out, "w", encoding="utf-8") as file:
        json.dump({"tests": tests_out, "closures": closures_out}, file)
    return len(tests_out), len(closures_out)


def read_test_selection(path):
    text = path.read_text(encoding="utf-8-sig")
    if text.strip() == CTEST_INDEX_PREFIX:
        return {}
    selection = json.loads(text)
    if not isinstance(selection, dict) or any(
            not re.fullmatch("[1-9][0-9]*", index) or not isinstance(name, str)
            for index, name in selection.items()):
        raise ValueError("invalid test selection")
    return selection


def escape(name):
    return name.replace("$", "$$").replace(":", "$:").replace(" ", "$ ")


def ctest_failed_indices(command):
    listing = subprocess.run(
        [*command, "--show-only=human", "--rerun-failed", "-FA", ".*"],
        capture_output=True, text=True, encoding="utf-8", check=True).stdout
    indices = re.findall(r"^  Test +# *([1-9][0-9]*): ", listing, re.MULTILINE)
    total = re.search(r"^Total Tests: *([0-9]+)\s*\Z", listing, re.MULTILINE)
    if total is None or len(indices) != int(total[1]) or len(set(indices)) != len(indices):
        raise ValueError("could not read test indices from the CTest rerun listing")
    return set(indices)


def ctest_rerun_arguments(arguments):
    selectors = argparse.ArgumentParser(prog="select_tests.py ctest", add_help=False, allow_abbrev=False)
    selectors.add_argument("--rerun-failed", action="store_true")
    value_options = (
        ("-L", "--label-regex"),
        ("-LE", "--label-exclude"),
        ("-R", "--tests-regex"),
        ("-E", "--exclude-regex"),
        ("-I", "--tests-information"),
        ("--tests-from-file",),
        ("--exclude-from-file",),
    )
    for names in value_options:
        selectors.add_argument(*names)
    selectors.add_argument("-U", "--union", nargs="?")
    value_flags = {name for names in value_options for name in names}
    tokens = iter(arguments)
    normalized = []
    for argument in tokens:
        if argument in value_flags:
            value = next(tokens, None)
            if value is not None:
                argument = f"{argument}={value}"
        normalized.append(argument)
    selectors.add_argument("--preset", action="append", default=[])
    selectors.add_argument("-C", "--build-config", action="append", default=[])
    settings, remaining = selectors.parse_known_args(normalized)
    preset_args = [f"--preset={name}" for name in settings.preset]
    config_args = [arg for config in settings.build_config for arg in ("-C", config)]
    index_only_selection = ["-U", "1", "-R", ".*", "-E", ".*"] if preset_args else []
    registry_args = [*preset_args, *config_args, *index_only_selection]
    return [*remaining, *registry_args], registry_args


def write_output(text):
    try:
        sys.stdout.write(text)
        sys.stdout.flush()
    except OSError as error:
        if not (isinstance(error, BrokenPipeError) or (sys.platform == "win32" and error.errno == errno.EINVAL)):
            raise
        devnull = os.open(os.devnull, os.O_WRONLY)
        try:
            os.dup2(devnull, sys.stdout.fileno())
        except (AttributeError, OSError, ValueError):
            pass
        finally:
            os.close(devnull)


def main(argv=None):
    for stream in (sys.stdout, sys.stderr):
        if hasattr(stream, "reconfigure"):
            stream.reconfigure(encoding="utf-8", errors="backslashreplace")
    parser = argparse.ArgumentParser(description="Select the tests whose build inputs a change touches")
    sub = parser.add_subparsers(dest="command", required=True)
    d = sub.add_parser("dump", help="write the test graph of a built tree")
    d.add_argument("build")
    d.add_argument("graph")
    s = sub.add_parser("select", help="write a ninja file and a ctest selection for a configured tree")
    s.add_argument("build")
    s.add_argument("graph")
    s.add_argument("changed", help="file with newline-separated or Git -z NUL-separated changed paths")
    s.add_argument("--fallback-on-invalid-graph", action="store_true",
                   help="fall back to a full run if the test graph cannot be read or fails validation")
    s.add_argument("--pr-changed", help="file with PR-base changed paths to check against broad-change triggers")
    e = sub.add_parser("explain", help="show selected tests, executable outputs and paths without exact graph matches offline; CTest may add fixtures")
    e.add_argument("graph", type=Path)
    e.add_argument("changed", type=Path, help="file with newline-separated or Git -z NUL-separated changed paths")
    t = sub.add_parser("targets", help="print the build outputs that the tests matching a ctest regular expression, and the fixtures ctest adds to them, run")
    t.add_argument("build")
    t.add_argument("regex", help="ctest -R regular expression")
    c = sub.add_parser("ctest", help="run ctest on a tree, limited to the selected tests if select wrote any")
    c.add_argument("build")
    c.add_argument("arguments", nargs=argparse.REMAINDER, help="ctest arguments")
    sh = sub.add_parser("shard", help="partition selected or all enabled tests into disjoint shards and write ninja/ctest selection for one shard")
    sh.add_argument("build")
    sh.add_argument("index", type=int, help="0-based shard index")
    sh.add_argument("total", type=int, help="total number of shards")
    mg = sub.add_parser("merge-graphs", help="merge per-shard test graphs into a single test graph")
    mg.add_argument("out", type=Path)
    mg.add_argument("graphs", nargs="+", type=Path)
    args = parser.parse_args(argv)
    if args.command == "merge-graphs":
        try:
            test_count, closure_count = merge_graphs(args.out, args.graphs)
        except (OSError, ValueError) as error:
            parser.error(str(error))
        print(f"merged {len(args.graphs)} graphs: {test_count} tests, {closure_count} build targets")
        return 0
    if args.command == "ctest":
        selected = Path(args.build, "select.tests")
        try:
            cache = read_cmake_cache(args.build)
        except (OSError, UnicodeDecodeError):
            cache = {}
        command = [ctest_program(cache), "--test-dir", args.build]
        try:
            selection = read_test_selection(selected)
        except FileNotFoundError:
            selection = None
        except (OSError, ValueError, RecursionError) as error:
            parser.error(f"{selected}: {error}. Run select again to regenerate the test selection")
        if not shutil.which(command[0]):
            parser.error(f"ctest not found: {command[0]}")
        if selection is None:
            return subprocess.run([*command, "--no-tests=error", *args.arguments]).returncode
        arguments = args.arguments
        rerun_failed = "--rerun-failed" in arguments
        registry_args = []
        if rerun_failed:
            arguments, registry_args = ctest_rerun_arguments(arguments)
        indices = CTEST_INDEX_PREFIX + ",".join(selection)
        fixture_exclude_args = []
        with ctest_index_file(indices) as index_file:
            if selection:
                try:
                    listing = ctest_listing(command, "-I", index_file)
                    expanded = listing["tests"]
                    disabled_added = [test for test in expanded if disabled(test) and test["name"] not in set(selection.values())]
                    if disabled_added:
                        fixture_exclude_args = disabled_fixture_exclude_args(disabled_added)
                        listing = ctest_listing(command, "-FA", ".*", "-I", index_file)
                    names = [test["name"] for test in listing["tests"]]
                    if collections.Counter(names) != collections.Counter(selection.values()):
                        parser.error(f"{selected}: CTest registration changed. Run select again and rebuild the selected targets")
                    if registry_args:
                        registry = ctest_listing(command, *registry_args, "-FA", ".*", "-I", index_file)
                        expected = [selection[index] for index in sorted(selection, key=int)]
                        if [test["name"] for test in registry["tests"]] != expected:
                            parser.error(f"{selected}: CTest preset or configuration changes the saved test registration")
                    if rerun_failed:
                        failed_indices = ctest_failed_indices(command)
                        selection = {index: name for index, name in selection.items() if index in failed_indices}
                except subprocess.CalledProcessError as error:
                    parser.error(error.stderr.strip() or str(error))
                except (ValueError, RecursionError) as error:
                    parser.error(f"could not read the CTest test listing: {error}")
            if rerun_failed:
                Path(index_file).write_text(CTEST_INDEX_PREFIX + ",".join(selection) + "\n", encoding="utf-8")
            if selection:
                command.append("--no-tests=error")
            return subprocess.run([*command, *arguments, *fixture_exclude_args, "-I", index_file]).returncode
    if args.command == "explain":
        try:
            graph = load_graph(args.graph)
            changed = changed_paths(args.changed)
            reasons = {}
            picked, full = select(graph, changed, reasons)
        except (OSError, ValueError) as error:
            parser.error(str(error))
        write_output(json.dumps({**selection_details(graph, changed, picked),
                                 "tests": sorted(picked) if picked is not None else None,
                                 "full_run_paths": full, "reasons": {name: sorted(set(why)) for name, why in reasons.items()}},
                                indent=2, sort_keys=True) + "\n")
        return 0
    try:
        build = Build(args.build)
    except (OSError, KeyError, ValueError) as error:
        parser.error(f"{args.build}: not a configured CMake build directory ({error})")
    if args.command == "targets":
        try:
            _, listed = build.tests("-R", args.regex)
        except json.JSONDecodeError as error:
            marker = "RegularExpression::compile():"
            _, found, tail = error.doc.partition(marker)
            diagnostic = marker + tail.partition("\n")[0] if found else str(error)
            parser.error(f"ctest -R {args.regex}: {diagnostic}")
        if not listed:
            parser.error(f"no test matches {args.regex}")
        wanted = {build.target(test) for test in listed}
        wanted.update(build.output(path) for test in listed for path in paths(test.get("command") or []))
        wanted.discard(None)
        for target in build.outputs(sorted(wanted)):
            print(target)
        return 0
    if args.command == "dump":
        dump(build, args.graph)
        return 0
    if args.command == "shard":
        try:
            chosen, total, target_count = shard_build(build, args.index, args.total)
        except (OSError, ValueError) as error:
            parser.error(str(error))
        print(f"shard {args.index + 1}/{args.total}: {chosen}/{total} tests, {target_count} build targets")
        return 0
    for name in ("select.ninja", "select.tests"):
        Path(build.path, name).unlink(missing_ok=True)
    pr_changed = []
    if args.pr_changed:
        try:
            pr_changed = changed_paths(args.pr_changed)
        except (OSError, ValueError) as error:
            parser.error(str(error))
        broad = broad_pr_changes(pr_changed)
        if broad:
            print(f"full run: {', '.join(broad[:5])}")
            return 0
    if not os.path.exists(args.graph):
        print("full run: no test graph")
        return 0
    try:
        graph = load_graph(args.graph)
    except GraphError as error:
        if args.fallback_on_invalid_graph:
            print(f"full run: invalid test graph ({error})")
            return 0
        parser.error(str(error))
    try:
        changed = changed_paths(args.changed)
    except (OSError, ValueError) as error:
        parser.error(str(error))
    if pr_changed:
        changed = list(dict.fromkeys([*changed, *pr_changed]))
    picked, full = select(graph, changed)
    if picked is None:
        print(f"full run: {', '.join(full[:5])}")
        return 0
    run, targets, total = plan(build, graph, picked)
    write_selection(build, run, targets)
    print(f"selected {len(run)}/{total} tests, {len(targets)} build targets")
    return 0


if __name__ == "__main__":
    sys.exit(main())
