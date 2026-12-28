# Shared knowledge for agents

This folder is the lasting memory of the `aseel-707/AnyPS5` fork. Every agent that works on the fork (Claude sessions, Gemini, GPT, Sonnet, Opus, Stitch / Google Loop) reads it before starting, so nobody repeats a rejected idea, breaks a fix that was hard to find, or re-measures something already measured.

It holds what stays true across sessions: what was tried, what it measured, what was merged or rejected and why, and the owner's standing rules. Live status (who is running what right now, on which machine) does not belong here; it lives in `HANDS-OFF.md` on the owner's PC.

## Files

| File | What goes in it |
|---|---|
| [performance.md](performance.md) | Frame time, CPU and GPU costs, speed fixes and rejected speedups |
| [graphics.md](graphics.md) | Picture faults (spots, glow, smoke, stripes, distorted backgrounds), their causes and fixes |
| [memory.md](memory.md) | RAM and VRAM use, the memory guard, caches, budgets and host imports |
| [ci-and-build.md](ci-and-build.md) | Known CI failures and their fixes, build and test timing |
| [decisions.md](decisions.md) | The owner's standing rules, and what agents must not touch |
| [tools.md](tools.md) | The diagnosis tools for game tests, with one example each |
| [audio.md](audio.md) | Sound output, decoders and audio timing, their faults and fixes |

## The rule

Whoever fixes, measures or rejects something updates the matching file **in the same pull request**. A pull request that changes behaviour described here and leaves the entry stale is not finished.

- Add new entries at the top of their section, newest first.
- Never delete an entry. If it is no longer true, set its status to `superseded` and say by what.
- Copy numbers from a log, a trace digest or a comment. Never estimate one. Anything not checked at its source is marked **unverified**.
- Name the source of every claim: a PR number, an issue comment id, a workflow run id or a commit.
- Keep personal data, paths on the owner's PC, tokens and game files out of this folder.

Reports go in the topic issue for their area, not in this folder: see "one topic issue per area" in [decisions.md](decisions.md).

## Entry format

```text
### YYYY-MM-DD: short title
- Problem: what was seen, in which title and scene.
- Cause: what was proven, or "unknown".
- Fix: what changed, or "none yet".
- PRs: #N (state), #M (state).
- Numbers: measured values, with the run, machine and source comment.
- Status: merged / draft / rejected (why) / superseded (by what) / open.
- Do not change: what a later change must keep, and why.
```

## Sources used for the first version

Issue 176 comments up to 2026-12-26, PR bodies and reviews of PRs 103 to 345, and the owner's working rules. The PC session's `HANDS-OFF.md` was not readable from the cloud, so its section 0a is not in here yet.

- TODO (PC session): merge section 0a of `HANDS-OFF.md` into the matching files and remove this line.
