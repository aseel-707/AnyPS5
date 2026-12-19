"""Compare the graph-based test selection with the tests a pull request run actually ran.

compare: read main's test graph, the paths a pull request changes and that run's ctest log, and report
         the failed tests the selection would have left out ("missed by selection").
replay:  run the same check over recorded pull requests (changed paths and failed tests per pull request).
Neither changes what the job runs or whether it passes.
"""

import argparse
import collections
import json
import os
import re
import sys
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
from select_tests import changed_paths, load_graph, select

RESULT = re.compile(r"Test +#\d+: (\S+) \.+")
ATTEMPT_FAILED = re.compile(r"Test +#\d+: (\S+) \.+\*\*\*(?:Failed|Timeout|Exception)")
DURATION = re.compile(r"Test +#\d+: (\S+) \.+.*?([0-9.]+) sec")
TOTAL = re.compile(r"Total Test time \(real\) = +([0-9.]+) sec")
FAILED_START = "The following tests FAILED:"
NOT_EXECUTED = "***Not Run"
SKIPPED = "***Skipped"
FAILED_LINE = re.compile(r"^\s+\d+ - (\S+) \(")


def ctest_results(text):
    ran, failed, listing = set(), set(), False
    for line in text.splitlines():
        line = line.rstrip("\r")
        match = RESULT.search(line)
        if match and NOT_EXECUTED not in line and SKIPPED not in line:
            ran.add(match.group(1))
        attempt = ATTEMPT_FAILED.search(line)
        if attempt:
            failed.add(attempt.group(1))
        if line.startswith(FAILED_START):
            listing = True
            continue
        if listing:
            match = FAILED_LINE.match(line)
            if match:
                failed.add(match.group(1))
            else:
                listing = False
    return ran, failed


def ctest_seconds(text):
    seconds = collections.Counter()
    for line in text.splitlines():
        match = DURATION.search(line)
        if match:
            seconds[match.group(1)] += float(match.group(2))
    total = TOTAL.search(text)
    return seconds, float(total.group(1)) if total else None


def compare(graph, changed, ran, failed, seconds=None):
    picked, full = select(graph, changed)
    known = set(graph["tests"])
    seconds = seconds or {}
    if picked is None:
        return {"mode": "full", "full_run_paths": full, "ran": len(ran), "failed": sorted(failed),
                "selected": None, "missed": [], "unknown": sorted(failed - known),
                "test_seconds": round(sum(seconds.values()), 1), "selected_test_seconds": None}
    return {"mode": "selected", "full_run_paths": [], "ran": len(ran), "failed": sorted(failed),
            "selected": len(picked), "selected_that_ran": len(picked & ran),
            "missed": sorted((failed & known) - picked), "unknown": sorted(failed - known),
            "omitted": len(known - picked), "omitted_that_ran": len((known - picked) & ran),
            "test_seconds": round(sum(seconds.values()), 1),
            "selected_test_seconds": round(sum(seconds[name] for name in picked & set(seconds)), 1)}


def summary(lines):
    path = os.environ.get("GITHUB_STEP_SUMMARY")
    if path:
        with open(path, "a", encoding="utf-8") as file:
            file.write("\n".join(lines) + "\n")


def run_compare(args):
    graph = load_graph(args.graph)
    changed = changed_paths(args.changed)
    if not Path(args.log).is_file():
        line = f"Shadow selection skipped: {args.log} was not written, so CTest did not run"
        print(line)
        summary(["### Shadow test selection", "", line])
        return 0
    text = Path(args.log).read_text(encoding="utf-8", errors="replace")
    ran, failed = ctest_results(text)
    seconds, wall = ctest_seconds(text)
    report = compare(graph, changed, ran, failed, seconds)
    report["wall_seconds"] = wall
    if report["mode"] == "full":
        line = f"Shadow selection: full run ({', '.join(report['full_run_paths'][:5])}); {report['ran']} tests ran"
    else:
        line = (f"Shadow selection: {report['selected']} of {len(graph['tests'])} graph tests selected; "
                f"{report['ran']} tests ran; {len(report['failed'])} failed; {len(report['missed'])} missed by selection; "
                f"{report['omitted_that_ran']} of the {report['omitted']} tests it would leave out ran in this job")
    timing = f"Test time: {wall if wall is not None else '?'} s wall; {report['test_seconds']} s summed over tests"
    if report["selected_test_seconds"] is not None:
        timing += f", {report['selected_test_seconds']} s of it in the selected tests"
    print(line)
    print(timing)
    for name in report["missed"]:
        print(f"::warning title=Missed by selection::{name} failed but the graph selection would not have run it")
    for name in report["unknown"]:
        print(f"::notice title=Not in the test graph::{name} failed and is not in main's test graph")
    summary(["### Shadow test selection", "", line, "", timing, *[f"- missed: `{name}`" for name in report["missed"]]])
    if args.json:
        Path(args.json).write_text(json.dumps(report, indent=1, sort_keys=True) + "\n", encoding="utf-8")
    return 0


def run_replay(args):
    graph = load_graph(args.graph)
    records = json.loads(Path(args.records).read_text(encoding="utf-8"))
    seen = collections.Counter(name for record in records for name in set(record["failed"]))
    widespread = {name for name, count in seen.items() if count >= args.widespread}
    lines, total_missed = [], 0
    for record in records:
        failed = set(record["failed"])
        report = compare(graph, record["changed"], set(), failed)
        own_missed = sorted(set(report["missed"]) - widespread)
        total_missed += len(own_missed)
        selected = "full" if report["mode"] == "full" else f"{report['selected']} selected"
        lines.append(f"PR {record['pr']}: {len(record['changed'])} paths, {selected}, {len(failed)} failed "
                     f"({len(failed & widespread)} failed across {args.widespread}+ PRs), "
                     f"missed: {', '.join(own_missed) if own_missed else 'none'}")
        for name in own_missed:
            print(f"::warning title=Missed by selection::PR {record['pr']}: {name}")
    lines.append(f"Replay: {len(records)} pull requests, {total_missed} failed tests missed by selection "
                 f"(not counting {len(widespread)} tests that failed across {args.widespread}+ pull requests)")
    print("\n".join(lines))
    summary(["### Selection replay", "", *[f"- {line}" for line in lines]])
    return 0


def main(argv=None):
    parser = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    sub = parser.add_subparsers(dest="command", required=True)
    c = sub.add_parser("compare")
    c.add_argument("graph")
    c.add_argument("changed")
    c.add_argument("log")
    c.add_argument("--json")
    r = sub.add_parser("replay")
    r.add_argument("graph")
    r.add_argument("records")
    r.add_argument("--widespread", type=int, default=3)
    args = parser.parse_args(argv)
    return run_compare(args) if args.command == "compare" else run_replay(args)


if __name__ == "__main__":
    sys.exit(main())
