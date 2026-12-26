# CI and build

Known CI failures on the fork, their causes and fixes, and what the CI timing is. Required checks on `main` are `windows` and `linux`; `linux-clang` runs on every PR. A PR must be up to date with `main` before it merges.

## Open

### 2026-12-25: `main` Windows job fails the emutls import check after the Dec 25 sync
- Problem: on `main` `f4c4aef40f4` (sync #336), the `windows` job built everything, then `tools/check_emutls_imports.py` failed: `libSceAddressSanitizer.prx`, `libSceJson.prx`, `libSceNpTrophy2.prx` and `libSceVorbisDec.prx` import `__emutls_get_address` from `libgcc_s_seh-1.dll` and are not allow-listed. It also noted that the allow-listed `libSceAudioOut.prx` no longer imports it (run 51834681665).
- Fix: none merged yet.
- Status: open. While `main` is red, nothing is merged.

### 2026-12-26: nightly Sanitizers workflow fails on `main`
- The scheduled `Sanitizers` run on `main` fails in `address-undefined`. Earlier, `main` had two Linux readlink timeouts and one known failure (`guest_ampr_markers` is listed as a known AddressSanitizer failure since #225).
- Status: open, not yet triaged after the Dec 25 sync.

## Fixed

### 2026-12-21: nine Windows test failures in the upstream sync #242
- Fixes, in commit `c2a978a` on the sync branch: `aprReadCases` in `core/libs/prx/libkernel/CMakeLists.txt` back to `main`'s list; `GuestFreeTypeOtValidation.cpp` uses the `sceFreeTypeOt*_nid_no_patch` names; `GuestLibcxxLocale.cpp` restored to `main`; `sceSrcUtilityTerminateEx` no longer calls `sceAjmModuleUnregister`; `GuestSystemLogger2Game.cpp` expects a fault for a timestamp across a guard page; `GuestUserServiceSettingsSlice1.cpp` calls `sceUserServiceInitialize` first; upstream's 13 alias-wait checks in `GuestMemory.cpp` were turned off because the sync kept our DirectMemory remap path, and #243 turned them back on with the port.
- Numbers: Windows then passed 7,685 tests with 0 failures, and #242 merged as `1a98673`.

### 2026-12-22: combine green PRs to save Windows runs
- The up-to-date rule means PRs merged one after another each need a fresh Windows run of about 1.5 to 2 hours. Green, reviewed PRs were combined into one PR (#213, #247), merged once, and the originals closed with a comment pointing to it.

## Timing

### 2026-12-25: where a Windows run spends its time
- From Gemini's read of the last ten `windows` runs on `main` (comment 8072552006): warm runs take 22 to 45 minutes. `ctest --parallel 4` (about 52%) and `cmake --build build` (about 36%) make up about 88% of a warm run. ccache hits 95.5% to 99.86% on warm runs and uses 0.3 to 0.5 of 2.0 GB, so a bigger cache does not help.
- Runs right after a big sync rebuild most objects (ccache 43% on `a375751`) and hit the 90-minute limit (runs 50919680958 and 50906544254). A `main` "red" from a timeout is not a test failure.
- Tests use the 4 cores at about 97% efficiency. The slowest group is `tools/python/git` tests at about 35% of test time.
- Status: Gemini's speedup plan is analysis only. Any workflow change is the owner's call.

### 2026-12-20 to 2026-12-22: CI changes that merged
- #205 raised the Windows ccache limit to 2 GB. #217 reuses curl's configure results on Windows. #214 logs a shadow test selection on Windows PRs. #215 runs the Gemini review only when asked in a comment.

## Building and testing on the owner's PC

### 2026-12-26: use tools/agent_build.ps1 for every local build and test
- Why: a full local build from an empty tree takes about 85 minutes and the full local suite 54 to 115 minutes (measured 2026-12-21, `-j` 8). GitHub does the full Windows run in about 31 minutes (run 51975177536: build 9 minutes, tests 18) and a PR's Windows check in about 11 (run 51975034198), without using the PC.
- What the script does:
  - Takes one machine-wide lock (`Global\AnyPS5AgentBuild`), so only one agent builds, tests or runs the game at a time. `C:\workspace\anyps5-build-lock.txt` names the holder. An agent that waits more than `-WaitMinutes` (30) gets exit code 3: push the branch and let GitHub test it.
  - Uses one shared ccache folder (`C:\ccache\anyps5`, 25 GB, `CCACHE_BASEDIR=C:\workspace`) for every worktree, so a new tree rebuilds from the cache. A warm rebuild measured 20 to 25 minutes on 2026-12-21.
  - Builds and runs only what the change reaches, with `tools/select_tests.py` and a test graph it dumps after the first full build of the tree. `-Tests <regex>` builds and runs one focused set; `-Gpu` adds the validation-layer settings from AGENTS.md; `-FullTests` runs the whole suite and is for the owner's request only.
- Each agent keeps one fixed worktree and build folder under `C:\workspace` (for example `C:\workspace\wt-sonnet` and `C:\workspace\build-sonnet`) and switches branches inside it, instead of making a new tree per PR.
- A tree configured before ccache was set up does not use it. Configure a new build folder with the script once; the first build there is a full one.
- Needs: `ccache` on `PATH`, `ninja`, `cmake`, `git` and `python`. Without ccache the script still runs, without the shared cache.
- Examples:
  - `.\tools\agent_build.ps1 -Src C:\workspace\wt-sonnet -Build C:\workspace\build-sonnet -Agent Sonnet`
  - `.\tools\agent_build.ps1 -Src C:\workspace\wt-gpt -Build C:\workspace\build-gpt -Agent GPT -Tests '^guest_import_audit$'`
  - `.\tools\agent_build.ps1 -Src C:\workspace\wt-gemini -Build C:\workspace\build-gemini -Agent Gemini -Gpu -Tests 'agc_driver_resident_heap_mirror'`
- Status: not yet run on the PC. The first run reports whether the lock, cache and selection work as described.

## Things to know

- **GitHub's Windows runners have no Vulkan GPU.** GPU tests skip there (2,255 of 7,673 tests skipped on #248), so a green Windows check does not cover AGC or shader changes on a real GPU. Run those on the owner's PC with the validation layer set as [AGENTS.md](../../../AGENTS.md) says.
- **macOS runs once a week**, not per PR, unless the PR changes macOS code. A new macOS runner label never got a machine in December (#103).
- **CodeRabbit skips draft PRs and Stitch PRs.** On those, the Claude helper's own review counts, as the owner decided on 2026-12-15.
- **Run `tools/check_conventions.py --base origin/main` on the committed head before pushing.** It checks the commit, not the working tree. Code comments are allowed only for technical debt, and new Markdown files are only allowed under `docs/dev/`, `docs/user/`, `docs/translations/`, `.github/`, or as the root `README.md`, `CONTRIBUTING.md` or `AGENTS.md`. That is why this folder is `docs/dev/knowledge/`.
- **The owner's PC:** Windows Defender excludes his `build-main` and `build-pr` folders. PR 206 (Windows CI on his desktop runner) stays a draft; see [decisions.md](decisions.md).
