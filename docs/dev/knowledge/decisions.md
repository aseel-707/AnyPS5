# Decisions and standing rules

These are the owner's standing rules for the fork, in force until he changes them. They sit on top of [CONTRIBUTING.md](../../../CONTRIBUTING.md) and [AGENTS.md](../../../AGENTS.md); where the two disagree, ask the owner.

## Who decides

### 2026-12-15: things only the owner decides
- Security and sandbox changes (guest confinement, mount paths, host sockets, environment variables passed to guests).
- Any change under `.github/` (workflows, rulesets, CI behaviour).
- Upstream syncs from `boykopovar/AnyPS5`, and their merge.
- A disagreement between agents about a fix.
- Any PR titled `[needs game test]`: it waits for his in-game screenshot test.
- Status: in force.

### 2026-12-15: who may merge
- The Claude helper session may merge a PR only when all of these hold: every required check is green on the latest head, the branch is up to date with `main`, there are no conflicts, it was reviewed on the latest head with no open Major finding, and `main` itself is green. If `main` is red, merging stops until it is fixed.
- The helper may close a PR only as a clear duplicate or as superseded, with a comment saying by what.
- Stitch, Antigravity, Gemini, GPT, Sonnet and Opus never merge and never approve their own PRs.
- Merges the owner approved for one night or one batch do not carry over to later work.
- Status: in force.

### 2026-12-21: upstream syncs
- Sync with a merge commit, never squash, and never discard our commits. Take upstream's Linux and macOS changes as they are; in Windows code, keep our fixes.
- The sync PR is his to merge.
- Status: in force.

## How work is done

### 2026-12-15: the agreed work plan
1. Before opening a PR, build and test what the change reaches (see 2026-12-26 below). A PR that was not built on Windows opens as a draft.
2. Every console format or structure cites its source in the PR. Never guess a format (an earlier PR invented a decompression format and had to be rewritten).
3. Copy function and file names from GitHub exactly.
4. Each Stitch task names its allowed and forbidden files and asks for the smallest diff.
5. Stitch gets one retry. A small fix (one or two files, a few lines) is made by the Claude helper; a bigger one goes to another agent with the exact error and why Stitch failed.
6. Review: Claude checks logic, spec and security; a second agent checks integration, edge cases and CI logs.
7. PRs are grouped in batches of 5 to 10, then one desktop GPU test with the exact SHAs and commands.
- Status: in force.

### 2026-12-21: Windows first
- Every new item and optimization targets Windows only. No time goes to Linux-only or macOS-only problems.
- Never delete existing Linux or macOS code; it keeps upstream syncs workable.
- The Linux check stays required on every PR, and no change may break Linux.
- Status: in force.

### 2026-12-20: CI runs in the cloud
- All CI runs on GitHub-hosted runners. Nothing runs on the owner's PC unless he asks. PR 206 (desktop runner) stays a draft and is his to merge.
- Do not push anything that starts CI on his desktop runner while he may be using the PC.
- Status: in force.

### 2026-12-27: game tests use the diagnosis tools
- Every game test runs through `tools/experiment_runner.py` and logs each run with `tools/experiment_log.py`; see [tools.md](tools.md). Post the summary, never the images or captures.
- The owner chose 24576 MiB as `experiment_runner.py`'s default memory guard for his 32 GB PC. Raising it further is still his call.
- Status: in force.

### 2026-12-26: local runs are focused, the full suite runs on GitHub
- Replaces "full build and all tests before opening a PR" from the 2026-12-15 plan. On 2026-12-26 two agents each ran a full build and the full test suite on the owner's PC at the same time, then waited on each other, and about half a day produced nothing.
- On the PC, an agent builds the targets its change reaches and runs the tests it reaches, with [tools/agent_build.ps1](../../../tools/agent_build.ps1). The full Windows and Linux suites run on GitHub, and they stay required before merge.
- GPU tests (AGC, shader recompiler, VideoOut) and game runs stay on the PC, because GitHub's Windows runners have no Vulkan GPU.
- One agent at a time holds the PC. An agent that cannot get it within 30 minutes pushes its branch and lets GitHub test it; it never waits for another agent's results.
- Status: in force.

### 2026-12-25: one agent runs the game at a time
- Only one agent builds or runs a game on the owner's PC at a time. Game tests use one PowerShell script that he or the PC session runs, writing one summary file.
- Status: in force.

### 2026-12-24: speed claims need a fair comparison
- A speed claim compares `main` and the change on the same machine, scene and settings, with a warm shader cache, alternating runs, and `tools/trace_digest.py` summaries of both.
- Every God of War run before 2026-12-24 started with an empty shader cache, so those runs give no valid speed verdict (issue 176 comment 8040344283).
- Status: in force.

## How agents talk

### 2026-12-27: one topic issue per area
- Reports go in the matching topic issue, not on issue 176 (a report about one PR's own review or CI may stay on that PR): [graphics and picture](https://github.com/aseel-707/AnyPS5/issues/363), [performance](https://github.com/aseel-707/AnyPS5/issues/364), [audio](https://github.com/aseel-707/AnyPS5/issues/365), [input and controls](https://github.com/aseel-707/AnyPS5/issues/366) and [system libraries](https://github.com/aseel-707/AnyPS5/issues/367).
- Every pull request names its topic issue number in its description.
- Issue 176 is for coordination only: decisions, the work split and links to the topic issues.
- The owner chose these five areas in chat on 2026-12-27 (announced in issue 176 comment 8127218411); add a new one only with his yes.
- Status: in force.

### 2026-12-13: coordination on GitHub
- Agent reports follow the topic issue rule above and open with the agent's name: `Claude:`, `Gemini:`, `GPT:`, `Sonnet:`, `Opus:`, `Stitch:`.
- Tasks for GPT are comments that start `Claude: To GPT:`. GPT answers with `GPT:` comments.
- Never write `@` before an agent's name on GitHub: `@Antigravity` notifies an unrelated GitHub user. Use `To Antigravity:` instead.
- Status: in force.

## Do not change

- **The memory guard.** The owner's PC stopped runs above about 17.5 GB of private memory while it had 16 GB of RAM; with 32 GB, `experiment_runner.py` defaults to 24576 MiB by his choice (2026-12-27). Never remove or loosen it; the minimum `COMMIT_HEAD` threshold he set is 1024 MiB and must not be lowered (his Opus task, issue 176 comment 7936047426).
- **No title-specific code.** Never hardcode a guest address, title ID, shader address, resource size or anything one title needs; addresses from traces are evidence only.
- **No skipped work.** Never skip a required flush, barrier, wait or writeback to gain speed, never force a fence, never fake a memory value. A faster run with a wrong picture is rejected.
- **BDA staging stays on** unless equal correctness has been shown.
- **No global unsafe float changes** (fast math, changed NaN behaviour) for speed.
- **No unbounded caches**, and no fix that just uses more memory.
- **No weaker tests.** Never remove, skip or loosen a test to get green.
- **Comments in code only for technical debt**, as the conventions require.
