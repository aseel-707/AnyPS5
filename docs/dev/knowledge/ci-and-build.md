# CI and build

Known CI failures on the fork, their causes and fixes, and what the CI timing is. Required checks on `main` are `windows` and `linux`; `linux-clang` runs on every PR. A PR must be up to date with `main` before it merges.

## Open

### 2026-12-25: `main` Windows job fails the emutls import check after the Dec 25 sync
- Problem: on `main` `f4c4aef40f4` (sync #336), the `windows` job built everything, then `tools/check_emutls_imports.py` failed: `libSceAddressSanitizer.prx`, `libSceJson.prx`, `libSceNpTrophy2.prx` and `libSceVorbisDec.prx` import `__emutls_get_address` from `libgcc_s_seh-1.dll` and are not allow-listed. It also noted that the allow-listed `libSceAudioOut.prx` no longer imports it (run 51834681665).
- Fix: none merged yet.
- Status: open. While `main` is red, nothing is merged.

### 2026-12-26: nightly Sanitizers workflow fails on `main`
- The scheduled `Sanitizers` run on `main` fails in `address-undefined`. Earlier, `main` had two Linux readlink timeouts and one known failure (`guest_ampr_markers` is listed as a known AddressSanitizer failure since #225).
- Triaged on 2026-12-30 from run 52738519036 (job 163225584329): 9,869 tests, 15 failed, 1 of them known. Ten scheduled runs from Dec 19 on were compared to find when each failure began.
- The fork's normal Build does not run the Linux tests (the `linux` job is skipped on forks and `linux-clang` only builds `libs`), so this nightly run is the only Linux test run. Most of the failures are Linux defects, not sanitizer findings.
- Defects, fixed on the triage branch:
  - `guest_file_timestamps` (since run 51935736274, sync #336): `sceKernelUnlink` followed the last link in its containment check and refused to remove a link that points outside.
  - `guest_kernel_sys`, `guest_kernel_app_archive_archive` (same run): `openat` and `fstatat` on Linux skipped the guest path resolver that Windows uses, so mounts, letter case and `Missing/..` behaved differently. They now resolve first and keep the descriptor walk for paths below the directory.
  - `patched_self_imports` (since run 52512894293, sync #360): libSceLibcInternal called its own `localeconv`, `strtod` and `strtof` exports through their NIDs.
  - `guest_fault_copy`, `nkwebkit_jsc_clear_array_memset_full_range` (same run): libc initialised its own `cout` and `cerr` locales through the checked guest copy while the library was loading.
  - `guest_direct_mapping_oom`, `guest_map_direct_memory2_oom` (same run): on Linux the write watch allocated while it committed a discard, so a failed allocation aborted the process. The nodes are now set aside before anything changes.
  - `guest_np_common_pointer_faults` (intermittent): the test unmapped one page and expected it to stay unmapped while a new thread mapped memory. It now uses an address `mmap` does not hand out.
- Sanitizer limits: `guest_siginfo_fault` needs `handle_sigbus=0`, because AddressSanitizer caught the SIGBUS that has to end the child. `guest_thread_stack_guard` is in `.github/sanitizer-known-failures.txt`: only 16 KiB of its stack is usable, and one frame grows from 336 to 5,600 bytes.
- Time limits, raised only for sanitizer builds: `agc_pipeline_input_codec` 20 to 120 s (8.8 s on Windows CI without sanitizers); `guest_kernel_sys_paths_readlink_remounts` and `_patched` 60 to 300 s (20,000 calls through 31 links, never finished in a run that was checked). That 300 s is enough is an estimate, not a measurement.
- Status: open until a Sanitizers run on Linux confirms the fixes. Only Windows compile checks and a comparison of the old and new write watch range code ran locally.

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

## Things to know

- **GitHub's Windows runners have no Vulkan GPU.** GPU tests skip there (2,255 of 7,673 tests skipped on #248), so a green Windows check does not cover AGC or shader changes on a real GPU. Run those on the owner's PC with the validation layer set as [AGENTS.md](../../../AGENTS.md) says.
- **macOS runs once a week**, not per PR, unless the PR changes macOS code. A new macOS runner label never got a machine in December (#103).
- **CodeRabbit skips draft PRs and Stitch PRs.** On those, the Claude helper's own review counts, as the owner decided on 2026-12-15.
- **Run `tools/check_conventions.py --base origin/main` on the committed head before pushing.** It checks the commit, not the working tree. Code comments are allowed only for technical debt, and new Markdown files are only allowed under `docs/dev/`, `docs/user/`, `docs/translations/`, `.github/`, or as the root `README.md`, `CONTRIBUTING.md` or `AGENTS.md`. That is why this folder is `docs/dev/knowledge/`.
- **The owner's PC:** Windows Defender excludes his `build-main` and `build-pr` folders. PR 206 (Windows CI on his desktop runner) stays a draft; see [decisions.md](decisions.md).
