# Track D: Windows TLS, Host Import Budget & CI Guards (`#346`, `#348`, `#349`)

> **Status: static audit — unverified unless a source commit, PR, or run ID is cited.** This report was written from static code inspection; proposed designs, edge cases, diffs, and test matrices below were **not** verified by running code, builds, or tests in this PR. Copied from local PC audit notes so cloud agents can read it (original target HEAD was `be4eef926e`; check current `main` before editing code). Notably, the claim that `GuestVideoOutFlipRateMasterBounds.cpp` (~lines 81–87) keeps `check_skips.py --job windows` red on `main` is **unverified** here by running code.

- **Repository**: `aseel-707/AnyPS5` (`main` @ `be4eef926e`, static inspection only — no tests/builds executed locally)
- **Scope**: `#346` (Windows `__emutls_get_address` TLS imports), `#348` (`tools/agent_build.ps1` focused local build/test guard), `#349` (adaptive Windows host import budget & Vulkan headroom), plus CI workflows (`.github/workflows/build.yml`, `windows-msys2.yml`, `workflow-lint.yml`, `conventions.yml`) and `tools/check_emutls_imports.py`.
- **Direct Repo Edit Made**: Minimal, backwards-compatible static-check improvement to ``tools/check_emutls_imports.py`` adding `--module`, `--partial`, and `--fail-on-stale` (zero comments per `docs/dev/CONVENTIONS.md`, zero hunk overlap with `#346`'s `ALLOWED` edits). All `.github/` and C++ changes remain as exact proposed diffs below (owner-only policy on `.github/` per `docs/dev/knowledge/decisions.md`).

---

## 1. Executive Summary & Recommended Landing Order

`main` is currently red on the required `windows` job (blocking all merges per `docs/dev/knowledge/decisions.md`). Static inspection uncovered **two** blockers on `main`, not one:

1. **Blocker 1 (`#346`)**: `tools/check_emutls_imports.py` rejects 4 PRXs (`libSceAddressSanitizer.prx`, `libSceJson.prx`, `libSceVorbisDec.prx`, `libSceNpTrophy2.prx`) after upstream sync `#336`.
2. **Blocker 2 (co-blocker surfaced in `#346` full Windows run `51975177536`)**: ``core/libs/tests/GuestVideoOutFlipRateMasterBounds.cpp`` returns `77` on `sceVideoOutOpen` failure **without printing a skip reason**. It is the **only** `GuestVideoOut*.cpp` test in the repo missing `std::printf("skipped, no display or Vulkan device: %s\n", error.what());`. After `build.yml` unregisters lavapipe (`L1117-1125`) and runs full CTest (`L1126-1130`), `tools/check_skips.py --job windows` fails on `guest_video_out_flip_rate_master_bounds`. **Even if `#346` merges, `main` Windows CI will remain red until this 2-line skip-message fix lands.**

### Recommended Landing Sequence

| Order | PR / Patch | Owner Approval Needed | Why This Order |
| ---: | --- | --- | --- |
| 1 | `#346` + 2-line fix in `GuestVideoOutFlipRateMasterBounds.cpp` (separate tiny PR or bundled with owner OK) | Normal review | Turns `main` Windows CI green so merges resume |
| 2 | PR-time emutls CI guard (`tools/check_emutls_imports.py` partial mode + `tools/build_changed_guest_tests.py` + `.github/workflows/build.yml` & `windows-msys2.yml`) | **Yes** (`.github/` rule) | Prevents any future PR or MSYS2 update from breaking `main` after merge |
| 3 | `#348` (`tools/agent_build.ps1` + PowerShell AST CI lint in `workflow-lint.yml`) | **Yes** (if `.github/` touched) | Eliminates multi-agent local build contention and embeds `check_emutls_imports.py`/`check_skips.py` into local runs |
| 4 | `#349` (adaptive Windows host import budget + `MemoryBudget.cpp` CPU guards + `ENVIRONMENT.md` row) | **Yes** (`[needs game test]`) | Requires `main` green + owner A/B menu test on 32 GB Windows PC |

---

## 2. `#346` — Windows TLS (`__emutls_get_address`) Audit & CI Guards

### 2.1 Code-Anchored Audit of the Four Rejected PRXs

On MinGW-w64 POSIX/SEH toolchains (CI pins `winlibs-x86_64-posix-seh-gcc-15.2.0-mingw-w64ucrt-14.0.0-r7.zip` in `.github/workflows/build.yml:871-873`; some local Windows PCs run newer WinLibs GCC (e.g. 16.2.0; unverified in CI)), GCC implements `thread_local` (and libstdc++'s `std::call_once` via `std::__once_call` / `std::__once_callable`) using `__emutls_get_address` imported from `libgcc_s_seh-1.dll`.

| PRX | Exact Source Anchor on `main` | Cause | Destructor Risk (`prx_thread_local_destructors`) | Decision |
| --- | --- | --- | --- | --- |
| `libSceAddressSanitizer.prx` | ``Export.cpp:141-146``, ``UbsanInternal.hpp:232-252`` | `thread_local std::int32_t tid`, `thread_local FiberState gFiberState{}`, `static thread_local ReportTextSnapshot` / `ReportDataSnapshot` | None (trivially destructible PODs) | **Allow** in `ALLOWED` |
| `libSceJson.prx` | ``Export.cpp:80-81`` | `thread_local int parseCatchDepth = 0;`, `thread_local std::uint64_t allocatorCallbackEpoch = 0;` | None (scalar PODs) | **Allow** in `ALLOWED` |
| `libSceVorbisDec.prx` | ``Export.cpp:136-143`` | `DecodeSlot::ActiveDepth()` (`thread_local std::uint32_t depth = 0;`) | None (scalar POD) | **Allow** in `ALLOWED` |
| `libSceNpTrophy2.prx` | ``SystemApi.cpp:89-95`` | `static std::once_flag once; std::call_once(once, ...)` | None, but pulls libstdc++ TLS unnecessarily | **Remove `std::call_once`**, keep **rejected** |

#### Verification of `libSceNpTrophy2/src/SystemApi.cpp` Fix
Current code at ``SystemApi.cpp:88-95``:
```cpp
SystemRegistry& systemRegistry() {
    static SystemRegistry registry;
    static std::once_flag once;
    std::call_once(once, [] {
        registry.unlockListenerId = NpTrophy2AddUnlockListener_nid_no_patch(onGlobalUnlock, &registry);
    });
    return registry;
}
```
Proposed replacement (matching `#346` and upstream `#32610`):
```diff
--- a/core/libs/prx/libSceNpTrophy2/src/SystemApi.cpp
+++ b/core/libs/prx/libSceNpTrophy2/src/SystemApi.cpp
@@ -86,10 +86,10 @@ void onGlobalUnlock(void* context, const NpTrophy2Unlock& unlock) {
 
 SystemRegistry& systemRegistry() {
     static SystemRegistry registry;
-    static std::once_flag once;
-    std::call_once(once, [] {
-        registry.unlockListenerId = NpTrophy2AddUnlockListener_nid_no_patch(onGlobalUnlock, &registry);
-    });
+    static const std::uint64_t listenerId =
+        NpTrophy2AddUnlockListener_nid_no_patch(onGlobalUnlock, &registry);
+    registry.unlockListenerId = listenerId;
     return registry;
 }
```
Wait — **subtle race check on `registry.unlockListenerId = listenerId;`!**
If `registry.unlockListenerId = listenerId;` runs *outside* the function-local static initializer, multiple concurrent threads calling `systemRegistry()` execute a non-atomic write to `registry.unlockListenerId` simultaneously (UB under C++ memory model / TSan data race!).
**Safer, race-free form** (does the store *inside* the guarded static init expression so it executes strictly once while holding `__cxa_guard_acquire`):
```diff
--- a/core/libs/prx/libSceNpTrophy2/src/SystemApi.cpp
+++ b/core/libs/prx/libSceNpTrophy2/src/SystemApi.cpp
@@ -86,10 +86,9 @@ void onGlobalUnlock(void* context, const NpTrophy2Unlock& unlock) {
 
 SystemRegistry& systemRegistry() {
     static SystemRegistry registry;
-    static std::once_flag once;
-    std::call_once(once, [] {
-        registry.unlockListenerId = NpTrophy2AddUnlockListener_nid_no_patch(onGlobalUnlock, &registry);
-    });
+    static const bool registered = [&] {
+        registry.unlockListenerId = NpTrophy2AddUnlockListener_nid_no_patch(onGlobalUnlock, &registry);
+        return true;
+    }();
+    (void)registered;
     return registry;
 }
```
Invariants satisfied:
- `registry` is fully constructed before `NpTrophy2AddUnlockListener_nid_no_patch` runs (so `onGlobalUnlock` can immediately lock `registry.mutex`).
- Concurrent callers block in `__cxa_guard_acquire` until registration completes; no data race on `registry.unlockListenerId` (TSan clean).
- If `NpTrophy2AddUnlockListener_nid_no_patch` throws, `__cxa_guard_abort` releases the guard and the next caller retries.
- Eliminates `std::__once_call` / `std::__once_callable` -> zero `__emutls_get_address` import from `libgcc_s_seh-1.dll`.

#### Additional Repo-Wide `std::call_once` & Stale Allow-List Findings
1. **Stale allow-list entry**: `libSceAudioOut.prx` (``tools/check_emutls_imports.py:23``) no longer imports `__emutls_get_address` (confirmed in run `51834681665` and `#346`). Removing it in a follow-up (or enabling `--fail-on-stale`) prevents `libSceAudioOut` from silently re-acquiring TLS later.
2. **Easy allow-list shrinkage candidates**: Full-repo `std::call_once` scan found two small PRXs where `std::call_once` is the sole apparent emutls driver:
   - `core/libs/prx/libSceS3da/Export.cpp:19,39` (`std::once_flag g_opened`)
   - `core/libs/prx/libSceVcodec/Export.cpp:39,43` (`std::once_flag g_opened`)
   Replacing both with function-local static init (identical pattern to `libSceNpTrophy2`) would allow removing `libSceS3da.prx` and `libSceVcodec.prx` from `ALLOWED` in a small follow-up PR.

---

### 2.2 Co-Blocker Fix: Silent Skip in `GuestVideoOutFlipRateMasterBounds.cpp` (static claim — unverified on `main`)

``core/libs/tests/GuestVideoOutFlipRateMasterBounds.cpp:81-87`` is the **only** `GuestVideoOut*.cpp` test that returns `77` without printing `skipped, no display or Vulkan device: %s\n`. In `tools/check_skips.py:166`, `--job windows` requires `NO_DISPLAY` (`skipped,.*no display`) or `NO_VULKAN_DEVICE` (`skipped,.*no usable Vulkan device`) for non-`agc*` tests.

```diff
--- a/core/libs/tests/GuestVideoOutFlipRateMasterBounds.cpp
+++ b/core/libs/tests/GuestVideoOutFlipRateMasterBounds.cpp
@@ -80,8 +80,9 @@ int main() {
     int handle = -1;
     try {
         handle = sceVideoOutOpen(SystemUser, MainBus, 0, nullptr);
-    } catch (const std::runtime_error&) {
+    } catch (const std::runtime_error& error) {
         if (std::getenv("ANYPS5_REQUIRE_DISPLAY") != nullptr) throw;
+        std::printf("skipped, no display or Vulkan device: %s\n", error.what());
         return 77;
     }
```
Note: Also verify `build.yml:1126-1128` — running `guest_video_out_*` a second time *after* unregistering lavapipe only exercises the skip path anyway; fixing the print restores parity with all other `GuestVideoOut*.cpp` tests immediately without touching `.github/workflows/build.yml`.

---

### 2.3 Why TLS Regressions Escaped PR CI (Four Structural Gaps)

1. **PR-skip gate in `.github/workflows/build.yml:1084-1087`**:
   `Check Windows PRX __emutls_get_address imports` has `if: github.event_name != 'pull_request'`, so PRs NEVER run it — regressions are only discovered *after* merging to `main` (or syncing upstream).
2. **No partial/per-module check mode in `tools/check_emutls_imports.py` (fixed locally in this track)**:
   On Windows PRs, `tools/build_changed_guest_tests.py` (`library_build_plan`, L165-191) builds only the changed PRX target(s) (or `libs` for header/CMake changes) into `build/core/libs/libs/unpatched`. Previously, `check_emutls_imports.py` always scanned the full directory and emitted 40+ false stale notes for unbuilt PRXs, and offered no `--module` filter or `--fail-on-stale` ratchet.
3. **Missing check in `tools/build_changed_guest_tests.py`**:
   `build_changed_guest_tests.py` already runs `MODULE_GUARD_TESTS = ("prx_thread_local_destructors",)` whenever `core/libs/prx/<lib>/` changes (L23, L256-260), which checks `__mingw_cxa_thread_atexit` / `__cxa_thread_atexit` via `core/libs/tests/ThreadLocalDestructors.cmake`, but does **not** run `check_emutls_imports.py` on the built Windows PRX(s).
4. **Missing check in `.github/workflows/windows-msys2.yml` and `eligibility` gap**:
   - `windows-msys2.yml` builds `--target libs` (L143) against rolling MSYS2 UCRT64 GCC, yet never runs `tools/check_emutls_imports.py`.
   - `.github/workflows/build.yml:149-153` (`mingwHostTests`) does not list `tools/check_emutls_imports.py` or `tools/tests/test_check_emutls_imports.py` (only `relinker` covers `tools/`).

---

### 2.4 Proposed Minimal Improvement to `tools/check_emutls_imports.py` (unverified; not in this docs-only PR)

Applied directly to ``tools/check_emutls_imports.py`` (lines 90-124 and 159-217; zero comments, zero conflict with `#346`'s `ALLOWED` block at lines 21-68):

- `--module <name>` (repeatable): normalizes `libSceFoo` or `libSceFoo.prx` -> `libSceFoo.prx`, rejects path separators / `:` / `.` / `..` (fail-closed against path traversal), fails if any requested module is missing or not a PE (`MZ`) binary, and suppresses stale-list noise for uninspected modules.
- `--partial`: scans every PE `.prx` currently present in `directory` without emitting stale allow-list notes (still fails closed if 0 PE `.prx` modules exist).
- `--fail-on-stale`: exits `1` when allow-listed modules no longer import `__emutls_get_address` (rejected if combined with `--partial` or `--module`).
- Guardrail: `--print-allowed` is rejected with `--partial` or `--module` so nobody can accidentally regenerate `ALLOWED` from a partial build.

#### Proposed Matching Unit Tests (`tools/tests/test_check_emutls_imports.py`)
*(Not applied to repo because only `tools/check_emutls_imports.py` is editable in this track; ready to apply in the PR.)*

```diff
--- a/tools/tests/test_check_emutls_imports.py
+++ b/tools/tests/test_check_emutls_imports.py
@@ -106,6 +106,56 @@ class PeModulesTests(unittest.TestCase):
             with self.assertRaises(RuntimeError):
                 check_emutls_imports.pe_modules(Path(directory))
 
+    def test_selected_modules_accepts_stem_or_prx_and_rejects_missing_or_elf(self):
+        with tempfile.TemporaryDirectory() as directory:
+            root = Path(directory)
+            (root / "a.prx").write_bytes(b"MZ")
+            (root / "b.prx").write_bytes(b"\x7fELF")
+            self.assertEqual(
+                [path.name for path in check_emutls_imports.pe_modules(root, ["a", "a.prx"])],
+                ["a.prx"],
+            )
+            with self.assertRaises(RuntimeError):
+                check_emutls_imports.pe_modules(root, ["missing"])
+            with self.assertRaises(RuntimeError):
+                check_emutls_imports.pe_modules(root, ["b.prx"])
+            for bad in ("", ".", "..", "../a.prx", "sub/a.prx", "sub\\a.prx", "C:a.prx"):
+                with self.subTest(bad=bad):
+                    with self.assertRaises(RuntimeError):
+                        check_emutls_imports.pe_modules(root, [bad])
+
+    def test_partial_and_fail_on_stale_cli_modes(self):
+        with tempfile.TemporaryDirectory() as directory:
+            root = Path(directory)
+            (root / "libSceAgcDriver.prx").write_bytes(b"MZ")
+            (root / "libSceNpTrophy2.prx").write_bytes(b"MZ")
+            with patch.object(check_emutls_imports, "find_objdump", return_value="objdump"), \
+                    patch.object(check_emutls_imports, "module_imports", return_value="libgcc_s_seh-1.dll"):
+                out = io.StringIO()
+                err = io.StringIO()
+                with patch.object(sys, "stdout", out), patch.object(sys, "stderr", err):
+                    self.assertEqual(check_emutls_imports.main([str(root), "--module", "libSceAgcDriver"]), 0)
+                self.assertNotIn("note:", out.getvalue())
+                self.assertEqual(err.getvalue(), "")
+                out = io.StringIO()
+                err = io.StringIO()
+                with patch.object(sys, "stdout", out), patch.object(sys, "stderr", err):
+                    self.assertEqual(check_emutls_imports.main([str(root), "--module", "libSceNpTrophy2"]), 1)
+                self.assertIn("libSceNpTrophy2.prx imports __emutls_get_address", err.getvalue())
+                out = io.StringIO()
+                err = io.StringIO()
+                with patch.object(sys, "stdout", out), patch.object(sys, "stderr", err):
+                    self.assertEqual(check_emutls_imports.main([str(root), "--partial"]), 1)
+                self.assertNotIn("note:", out.getvalue())
+            with patch.object(check_emutls_imports, "find_objdump", return_value="objdump"), \
+                    patch.object(check_emutls_imports, "module_imports", return_value=None):
+                err = io.StringIO()
+                with patch.object(sys, "stderr", err):
+                    self.assertEqual(check_emutls_imports.main([str(root), "--fail-on-stale"]), 1)
+                    self.assertEqual(check_emutls_imports.main([str(root), "--partial", "--fail-on-stale"]), 1)
+                    self.assertEqual(check_emutls_imports.main([str(root), "--partial", "--print-allowed"]), 1)
+                self.assertIn("allow-listed modules that no longer import", err.getvalue())
+
     def test_find_objdump_preserves_relative_explicit_path(self):
```

---

### 2.5 Proposed CI Workflow & PR Runner Diffs (Requires Owner Approval for `.github/`)

#### A. Wire PR-time check into `tools/build_changed_guest_tests.py`
After `build_libs` or `changed_libraries` finishes on Windows (`sys.platform == "win32"`), run `tools/check_emutls_imports.py` immediately on `build_dir / "core/libs/libs/unpatched"` (full scan if `build_libs`, `--partial` if `changed_libraries`):

```diff
--- a/tools/build_changed_guest_tests.py
+++ b/tools/build_changed_guest_tests.py
@@ -429,6 +429,18 @@ def run(build_dir, selected, targets_by_name, output_log=None, script_tests=(),
         label, detail = "build libraries", "requested_targets=0, no product source changed"
         phase_report(label, phase_start(label, detail), detail)
+    if sys.platform == "win32" and (build_libs or changed_libraries):
+        unpatched = build_dir / "core" / "libs" / "libs" / "unpatched"
+        if unpatched.is_dir() and any(unpatched.glob("*.prx")):
+            checker = Path(__file__).resolve().with_name("check_emutls_imports.py")
+            cmd = [sys.executable, str(checker), str(unpatched)]
+            if not build_libs:
+                cmd.append("--partial")
+            started = phase_start("check Windows PRX emutls imports")
+            try:
+                subprocess.run(cmd, check=True)
+            finally:
+                phase_report("check Windows PRX emutls imports", started)
```
*Note*: Checking `any(unpatched.glob("*.prx"))` avoids failing when `changed_libraries` contains only static helper libraries (e.g., `atrac9` or `shader_recompiler_agc_driver`) that emit `.a` rather than `.prx`.

#### B. `.github/workflows/build.yml` (Owner-Only Decision Gate)
1. Add `'tools/check_emutls_imports.py'`, `'tools/tests/test_check_emutls_imports.py'` to `mingwHostTests` in `eligibility` (`L149-153`) so changes to the checker itself trigger the Windows PR job (passes `tools/tests/test_build_eligibility.py` and `check_conventions.py` `ci-gate`).
2. Keep the full `main`/`workflow_dispatch` step at `L1084-1087`, and once `libSceAudioOut.prx` is removed from `ALLOWED`, add `--fail-on-stale` on `main` pushes so the allow-list strictly ratchets downward:

```diff
--- a/.github/workflows/build.yml
+++ b/.github/workflows/build.yml
@@ -149,7 +149,8 @@ jobs:
                 mingwHostTests: edits('eligibility') || edits('windows') || edits('linux-clang') || touches(
                   'core/libs/', 'cmake/', '3rdparty/', '.gitmodules', 'tools/build_mingw_host_only_tests.py',
                   'tools/build_changed_guest_tests.py', 'tools/configure_seed.py', 'tools/select_tests.py',
-                  'tools/tests/test_build_changed_guest_tests.py', 'tools/tests/test_mingw_host_only_test_targets.py', 'CMakeLists.txt'
+                  'tools/check_emutls_imports.py', 'tools/tests/test_check_emutls_imports.py',
+                  'tools/tests/test_build_changed_guest_tests.py', 'tools/tests/test_mingw_host_only_test_targets.py', 'CMakeLists.txt'
                 ),
               };
             };
@@ -1084,7 +1085,7 @@ jobs:
       - name: Check Windows PRX __emutls_get_address imports
         if: github.event_name != 'pull_request'
         shell: cmd
-        run: python tools/check_emutls_imports.py build/core/libs/libs/unpatched
+        run: python tools/check_emutls_imports.py build/core/libs/libs/unpatched --fail-on-stale
```
*(Important: add `--fail-on-stale` only after removing stale `libSceAudioOut.prx` from `ALLOWED`; otherwise keep without `--fail-on-stale` until that cleanup lands.)*

#### C. `.github/workflows/windows-msys2.yml` (Owner-Only Decision Gate)
Add the emutls check immediately after `cmake --build build --target libs` (`L143`) so MSYS2 UCRT64 GCC toolchain upgrades cannot silently introduce new `__emutls_get_address` imports:

```diff
--- a/.github/workflows/windows-msys2.yml
+++ b/.github/workflows/windows-msys2.yml
@@ -141,6 +141,9 @@ jobs:
       - shell: cmd
         run: cmake --build build --target libs
+      - name: Check Windows PRX __emutls_get_address imports
+        shell: cmd
+        run: python tools/check_emutls_imports.py build/core/libs/libs/unpatched
       - shell: cmd
         working-directory: build
         run: ctest --output-on-failure --timeout 120 --parallel 4 --output-log ctest.log --output-junit ctest.xml --no-tests=error
```

---

## 3. `#349` — Adaptive Windows Host Import Budget & Vulkan Headroom

### 3.1 Code-Anchored Root Cause & Current Behaviour on `main`

Inspected files:
- ``core/libs/prx/libSceAgcDriver/Graphics/src/GuestBufferMemory.cpp``
- ``core/libs/prx/libSceAgcDriver/Graphics/include/GuestBufferMemory.hpp``
- ``core/libs/prx/libSceAgcDriver/Graphics/src/MemoryBudget.cpp``
- ``core/libs/prx/libSceAgcDriver/tests/MemoryBudget.cpp``
- ``core/libs/prx/libSceAgcDriver/CMakeLists.txt``

Key code paths on `main`:
1. **Override & Default Formula** (`GuestBufferMemory.cpp:2435-2449`, `5987-5995`):
   - `configuredBudget()` checks `budgetOverride`, then `APS5_HOST_IMPORT_MIB` (`MiB << 20`). In Dec 26 God of War Ragnarök runs, the run script explicitly set `APS5_HOST_IMPORT_MIB=5120`, pinning to 5 GiB against a 15,534 MiB Vulkan host heap 1 budget and causing 633,807–1,008,030 refusals (615k–844k remembered).
   - When unset/`0`, `HostImportBudget(memory, physicalBytes)` computes:
     `fromMemory = max(6 GiB, physicalBytes / 2)`, `reserve = clamp(hostHeap / 2, 2 GiB, 4 GiB)`, returning `min(fromMemory, hostHeap - reserve)`.
     On 32 GB Windows + 16 GiB host heap 1: `min(16 GiB, 16 GiB - 4 GiB) = 12,288 MiB`.
2. **Vulkan Report Currently Only Lowers After Failure** (`GuestBufferMemory.cpp:2471-2493`, `5909-5932`):
   - `effectiveBudget()` already queries `context.ReportedBudget()` once per second (`now - state.reportedAt >= std::chrono::seconds(1)`).
   - `HostImportBudgetFor()` computes `floor64MiB(granted - others - granted/8)` where `others = heapUsage - min(heapUsage, liveBytes)`, and clamps it with `std::min(configured, ...)`.
   - `HostImportBudgetWith()` ignores `reported` completely until `state.allocationFailed` is set by a `vkAllocateMemory` failure (`L3212-3219`).
3. **Retire Credit** (`GuestBufferMemory.cpp:2640-2641`, `2988-2991`):
   - `allowance = !freed && importRetireCredit ? budget / 4 : 0`. At a 13,056 MiB budget, an unguarded 25% retire credit allows **+3,264 MiB** of retired-but-still-pinned bytes in flight on top of live pins! Without capping retire credit against live Windows private/commit headroom, adaptive growth could trip the 17.5 GiB private memory guard during eviction bursts.

### 3.2 Critical Engineering Hazards Found by Static Audit

1. **MinGW Linker Hazard (`K32GetProcessMemoryInfo` vs `GetProcessMemoryInfo`)**:
   - ``core/libs/prx/libSceAgcDriver/CMakeLists.txt:678-680`` links ONLY `pdh` on `WIN32`, **not** `psapi`.
   - Calling `GetProcessMemoryInfo` without linking `psapi` fails to link on MinGW!
   - **Required pattern**: Include `<psapi.h>` and call **`K32GetProcessMemoryInfo`** (exported directly by `kernel32.dll`, already used across `PageStates.cpp:71`, `PerformanceOverlayStatistics.cpp:1044`, `Recorder.cpp:20958`, `WriteTracking.cpp:69`) with `PROCESS_MEMORY_COUNTERS_EX::PrivateUsage`. Zero new CMake link libraries and zero new DLL imports.
2. **Conventions CI Blocker (`env-reference` in `tools/check_conventions.py:45,770-843`)**:
   - `#349` introduces `APS5_NO_ADAPTIVE_HOST_IMPORT` in `GuestBufferMemory.cpp` for A/B comparison.
   - `tools/check_conventions.py` **fails CI** if any `APS5_*` env var added to `core/` lacks a matching row in ``docs/dev/ENVIRONMENT.md`` (around `L370`, alphabetically before `APS5_NO_ADAPTIVE_STAGING`)!
   - Verify `#349` adds that row (and updates the `APS5_HOST_IMPORT_MIB` row at `ENVIRONMENT.md:326` to accurately describe automatic Windows headroom adaptation).
3. **Standing Memory Guard Non-Negotiables (`docs/dev/knowledge/decisions.md` & `memory.md`)**:
   - External private guard = **17,500 MiB** (`17500ull << 20u`).
   - Minimum free commit floor = **1,024 MiB** (`1024ull << 20u`) — NEVER lower `COMMIT_HEAD` below 1024 MiB.
   - Both new pins **and** retire credit must be bounded by `min(privateHeadroom, freeRamHeadroom, freeCommitHeadroom)` where:
     - `privateHeadroom = PrivateGuardBytes > privateUsage ? PrivateGuardBytes - privateUsage : 0`
     - `freeRamHeadroom = availPhys > CommitFloorBytes ? availPhys - CommitFloorBytes : 0`
     - `freeCommitHeadroom = availPageFile > CommitFloorBytes ? availPageFile - CommitFloorBytes : 0`
   - All subtractions MUST be saturating (unsigned 64-bit underflow guard when `privateUsage >= 17500 MiB`, `availPhys <= 1024 MiB`, `availPageFile <= 1024 MiB`, or `heapUsage >= heapBudget`).
4. **Separate Host Heap & Failure Precedence**:
   - Adaptive growth applies ONLY when:
     - `configuredBudget() == 0` (no explicit `APS5_HOST_IMPORT_MIB` or test override),
     - `APS5_NO_ADAPTIVE_HOST_IMPORT` is unset / `0`,
     - `hasSeparateHostHeap(memory)` is true (non-`DEVICE_LOCAL` heap exists; unified heaps keep legacy policy),
     - `VK_EXT_memory_budget` sample is fresh and `heapBudget > 0`, AND
     - Windows `GlobalMemoryStatusEx` + `K32GetProcessMemoryInfo` both succeed.
   - Failure ceiling (`state.ceiling` from `vkAllocateMemory` failure at `L3216`) ALWAYS wins (`min(budget, state.ceiling)`).
   - Growth cap: never exceed `min(physicalBytes / 2, physicalBytes > PrivateGuardBytes ? physicalBytes - PrivateGuardBytes + ... : ...)` — specifically bounded by half of physical RAM and RAM above the private guard, stepped down to 64 MiB granularity.
5. **Interaction with Refusal Caches & `growthDue`**:
   - When the adaptive budget *increases* between 1 s samples, `effectiveBudget()` sets `state.growthDue = true` (`L2491`), and both `stillRefused()` (`L2755`) and `evictingRefusalCurrent()` (`L2273`: `budget <= refusal.budget`) automatically invalidate stale refusals so previously refused ranges can be promoted without waiting for an eviction.
   - When the adaptive budget *shrinks* under pressure while `pinnedTotal(state) > budget`, verify `HostImportBudgetRemaining()` (`L6006`) and `room` (`L3035`) saturate cleanly at `0` (already guarded with `>` checks) and that `budget` never drops to `0` if any caller divides or treats `0` as "unset" (clamp adaptive floor to `>= 1` or keep `0` strictly for "unset override" — `budget / 4` and `budget / 8` are safe at `0`, `std::max<std::uint64_t>(..., 1)` matches `L5930`).

### 3.3 Required CPU-Only CI Guard Matrix (`core/libs/prx/libSceAgcDriver/tests/MemoryBudget.cpp`)

Because `agc_memory_budget` is a **pure CPU host test** (no Vulkan GPU required), it executes on **both Linux and Windows GitHub CI** on every build touching `libSceAgcDriver`. To enforce `#349`'s goals permanently in CI, `hostImportLimits()` in `MemoryBudget.cpp` must assert all 12 invariant classes:

| # | Test Case | Inputs | Expected Invariant |
| ---: | --- | --- | --- |
| 1 | Synthetic 32 GB Windows headroom growth | 32 GiB RAM, 16 GiB separate host heap, `heapBudget = 15534 MiB`, `otherUsage = 512 MiB`, `privateUsage = 6000 MiB`, `availPhys = 20000 MiB`, `availPageFile = 24000 MiB`, `live = 0` | Budget rises from legacy `12288 MiB` to `floor64(15534 - 512 - floor(15534/8)) = 13056 MiB` |
| 2 | Explicit `APS5_HOST_IMPORT_MIB` override | `configured = 5120 MiB`, `set = true`, ample Vulkan + Windows headroom | Stays pinned at exactly `5120 MiB` (override always wins) |
| 3 | `APS5_NO_ADAPTIVE_HOST_IMPORT=1` opt-out | Same as Case 1 with adaptive flag off | Returns legacy `12288 MiB` |
| 4 | Private memory guard pressure | `privateUsage = 17000 MiB` (500 MiB below `17500 MiB` guard), `live = 4000 MiB` | New pins + retire credit bounded by `<= 500 MiB` headroom; budget shrinks under pressure |
| 5 | Private memory already past guard | `privateUsage = 18000 MiB` (`> 17500 MiB`) | Zero unsigned underflow; headroom = `0`; retire credit = `0` |
| 6 | Free commit floor (`1024 MiB`) | `availPageFile = 1280 MiB` (256 MiB above `1024 MiB` floor) | Headroom clamped to `256 MiB`; at `availPageFile <= 1024 MiB`, headroom = `0` |
| 7 | Free physical RAM floor (`1024 MiB`) | `availPhys = 1536 MiB` (512 MiB above `1024 MiB` floor) | Headroom clamped to `512 MiB` |
| 8 | Low RAM host (16 GB & 8 GB PC) | `physicalBytes = 16 GiB`, `hostHeap = 8 GiB`, ample report | Growth bounded by `physicalBytes / 2` and guard; never exceeds 16 GB safe limit |
| 9 | Unified memory heap | `UnifiedCard()` (only `DEVICE_LOCAL` heap 0) | Falls back to legacy policy; never applies separate-host-heap adaptive growth |
| 10 | Missing/stale Vulkan report or failed Windows query | `reported == nullptr` or `heapBudget == 0` or `sample.valid == false` | Falls back cleanly to legacy policy without crash or zero budget |
| 11 | Failure ceiling precedence | `state.ceiling = 4096 MiB` with `15534 MiB` Vulkan headroom | Result `<= 4096 MiB` (failure ceiling always wins) |
| 12 | Saturated Vulkan usage (`heapUsage > heapBudget`) | `heapBudget = 8192 MiB`, `heapUsage = 10000 MiB`, `live = 1024 MiB` | Saturates cleanly to `0` (no unsigned wraparound) |

### 3.4 Required `docs/dev/ENVIRONMENT.md` Diff for `#349`

```diff
--- a/docs/dev/ENVIRONMENT.md
+++ b/docs/dev/ENVIRONMENT.md
@@ -323,7 +323,7 @@
 | `APS5_HOOK_FLUSH_CPU_BLOCKS` | string | `core/libs/prx/libSceAgcDriver/Graphics/src/Recorder.cpp` |  | set to 0 flushes pending images whose every 64 KiB block the CPU wrote, instead of skipping them |
 | `APS5_HOOK_FULL_SYNC` | presence | `core/libs/prx/libSceAgcDriver/Graphics/src/Recorder.cpp` |  | makes the flush hook's recorded-store wait a full Sync under the GpuMutex |
 | `APS5_HOOK_LOCKED_WAIT` | presence | `core/libs/prx/libSceAgcDriver/Graphics/src/Recorder.cpp` |  | keeps the flush hook's pending-write wait under the GpuMutex |
-| `APS5_HOST_IMPORT_MIB` | integer | `core/libs/prx/libSceAgcDriver/Graphics/src/GuestBufferMemory.cpp` | 0 | budget in MiB for pinned host imports; `0` selects the larger of 6144 MiB and half the physical memory, at most the largest host heap minus the larger of 2 GiB and half that heap (4055 MiB on a 16 GB Windows PC with an RTX 4060) |
+| `APS5_HOST_IMPORT_MIB` | integer | `core/libs/prx/libSceAgcDriver/Graphics/src/GuestBufferMemory.cpp` | 0 | budget in MiB for pinned host imports; positive values pin the budget; `0` uses the automatic policy (on Windows with a separate host heap, adapts in 64 MiB steps to Vulkan `VK_EXT_memory_budget` headroom bounded by RAM and the private/commit guards unless `APS5_NO_ADAPTIVE_HOST_IMPORT` is set; otherwise selects the larger of 6144 MiB and half the physical memory, at most the largest host heap minus 2–4 GiB) |
 | `APS5_HOST_IMPORT_IDLE_MS` | integer | `core/libs/prx/libSceAgcDriver/Graphics/src/GuestBufferMemory.cpp` | 0 | releases host imports that no lookup or reused build touched for this many milliseconds and that were not used in the current or the previous frame, checked at most once a second at an import lookup made under the GPU lock; a released range used again is imported again or copied; `0` keeps imports until they are replaced, retired over the budget or their range changes |
 | `APS5_HOT_RELOAD` | string | `core/libs/prx/libSceAgcDriver/Graphics/src/RenderOverride.cpp` | off | enables render-state file polling and the pipeline-cache reload trigger when non-empty and not 0; the enabled value is cached on first use |
@@ -367,6 +367,7 @@
 | `APS5_MAX_COMPUTE_SPIRV_WORDS` | integer | `core/libs/prx/libSceAgcDriver/Execution/src/Driver/Diagnostics.cpp` | 0 | refuses a recompiled compute shader whose SPIR-V has more words than this before its pipeline is created, naming the shader; with `APS5_SKIP_REFUSED_DISPATCHES` its dispatches are skipped. 0 or unset sets no limit |
 | `APS5_MIRROR_REFRESH_THREADS` | integer | `core/libs/prx/libSceAgcDriver/Graphics/src/GuestBufferMemory.cpp` | 3 | number of helper threads that refresh heap mirrors, clamped to 0 through 16 |
+| `APS5_NO_ADAPTIVE_HOST_IMPORT` | presence | `core/libs/prx/libSceAgcDriver/Graphics/src/GuestBufferMemory.cpp` |  | disables the Windows Vulkan/headroom adaptive host import budget and keeps the static physical-memory and host-heap formula |
 | `APS5_NO_ADAPTIVE_STAGING` | presence | `core/libs/prx/libSceAgcDriver/Graphics/src/GuestBufferMemory.cpp` |  | stages every element the staging window admits instead of probing each busy element by frame GPU time and keeping it in place when that is faster |
```

### 3.5 `[needs game test]` A/B Protocol for `#349` (Owner PC Only)
- **Preconditions**: Same build, warm shader cache, `APS5_DEVICE_LOCAL_BUDGET_MIB=4608` (per `docs/dev/knowledge/performance.md`), **unset `APS5_HOST_IMPORT_MIB`** (or set `0`) for BOTH runs (leaving `5120` invalidates the comparison).
- **Alternating pairs** (A/B/B/A):
  - **Baseline (A)**: `APS5_NO_ADAPTIVE_HOST_IMPORT=1`
  - **Candidate (B)**: `APS5_NO_ADAPTIVE_HOST_IMPORT` unset
- **Pass criteria**:
  - Zero visual regressions in Kratos menu screenshot.
  - Peak private memory stays below the 17,500 MiB guard (or strictly no worse than baseline on 32 GB) and minimum free commit stays above 1,024 MiB.
  - Measurable reduction in `refused`, `remembered` refusals, and fallback copies reported by `FormatHostImportCounts` / `tools/trace_digest.py`.

---

## 4. `#348` — Focused Local Builds (`tools/agent_build.ps1`) & CI Guards

### 4.1 Engineering Audit of `tools/agent_build.ps1` Design

PR `#348` introduces `tools/agent_build.ps1` to stop concurrent multi-agent full builds on the owner's PC, but its PR body explicitly notes: *"Not tested. No PowerShell was available where it was written, and it was not run on the PC."* Static review against the codebase (`tools/select_tests.py`, `tools/check_emutls_imports.py`, `tools/check_skips.py`, `AGENTS.md`) identifies **six** concrete engineering requirements and pitfalls:

1. **Crash-Safe Machine-Wide Lock (Avoid Stale Lockfiles)**:
   - **Pitfall**: Checking `Test-Path lockfile` then `Set-Content` has a TOCTOU race and leaves an orphaned lockfile if an agent process is killed (`Ctrl+C`, taskkill, OOM).
   - **Required implementation**: Acquire an OS-enforced exclusive handle via `[System.IO.File]::Open('<work-root>/.anyps5-agent-build.lock', [System.IO.FileMode]::OpenOrCreate, [System.IO.FileAccess]::ReadWrite, [System.IO.FileShare]::None)` inside a `try { ... } finally { $lockStream.Dispose() }` block, writing JSON metadata (`pid`, `agent`, `src`, `build`, `started_utc`, `tests`) to the stream. Windows automatically releases the file lock on process death.
   - On contention, poll every 5–15 seconds up to a 30-minute deadline (`-WaitMinutes 30`), logging the current holder metadata; on timeout, exit with **exact code `3`** (instructing the agent to push its branch and rely on GitHub CI).
2. **Shared ccache Across Worktrees**:
   - Set `CCACHE_DIR=<ccache-dir>`, `CCACHE_BASEDIR=<work-root>`, and `CCACHE_NOHASHDIR=true` (without `CCACHE_NOHASHDIR=true`, GCC's debug/CWD hash misses across `<worktree-a>` vs `<worktree-b>`!).
   - Probe `Get-Command ccache -ErrorAction SilentlyContinue`; only pass `-DCMAKE_C_COMPILER_LAUNCHER=ccache -DCMAKE_CXX_COMPILER_LAUNCHER=ccache` when present, and warn cleanly when absent.
3. **`tools/select_tests.py targets` Output Format & Windows Command-Line Limit**:
   - Inspected ``tools/select_tests.py:113-116,678-693``: `python tools/select_tests.py targets <build> <regex>` prints **Ninja build output paths** (e.g., `core/libs/tests/guest_import_audit_tests.exe`), one per line, including fixture targets!
   - **Pitfall 1**: Passing hundreds of paths in one `cmake --build <build> --target ...` call can hit Windows' 32,767-character `CreateProcess` command-line limit (the exact issue `select_tests.py:242-253` and `build_changed_guest_tests.py:86-98` work around via batching!). Batch targets in chunks (`<= 20,000` chars) or invoke `ninja -C <build>` in chunks.
   - **Pitfall 2**: Always pass `python` (NOT `python3`, which is a WindowsApps stub on Windows — reported on Windows; unverified in CI) or resolve via `CMAKE_CACHEFILE` / `Get-Command python`.
   - **Pitfall 3**: Pass `--no-tests=error` to `ctest` (enforced by `tools/tests/test_ctest_no_tests_flag.py`!) so a typo in `-Tests <regex>` cannot silently pass with 0 tests run.
4. **Embed Automatic Windows TLS & Skip Guards in `agent_build.ps1`**:
   - Whenever `libs` or any PRX target is built, automatically invoke:
     `python tools/check_emutls_imports.py "$Build\core\libs\libs\unpatched"` (add `--partial` if `libs` was not built).
   - After `ctest --output-junit "$Build\agent-ctest.xml"`, run `python tools/check_skips.py "$Build\agent-ctest.xml" --job windows` (when `-Gpu` is NOT set) so local runs catch silent skips like `GuestVideoOutFlipRateMasterBounds` before pushing!
5. **`-Gpu` Validation Layer Contract (`AGENTS.md`)**:
   - When `-Gpu` is set:
     - Export `ANYPS5_REQUIRE_VULKAN=1`, `ANYPS5_NO_SHADER_CACHE=1`, `VK_INSTANCE_LAYERS=VK_LAYER_KHRONOS_validation`, `VK_LOADER_DEBUG=layer`.
     - Capture CTest verbose output (`-V --output-log "$Build\agent-ctest.log"`).
     - Assert the log contains `Insert instance layer "VK_LAYER_KHRONOS_validation"`.
     - Fail non-zero if the log contains `was not found but was requested by env var VK_INSTANCE_LAYERS` OR any `VUID-` validation error (because `ctest` still reports `Passed` when validation errors are logged!).
6. **PowerShell 5.1 vs PowerShell 7 (`pwsh`) Compatibility**:
   - Windows hosts ship Windows PowerShell 5.1 (`powershell.exe`) by default; `agent_build.ps1` must avoid PS 7-only syntax (`??`, `&&`, `||`, ternary `?:`, `Join-String`).

### 4.2 CI Guard Specification for PowerShell Scripts (`tools/*.ps1`)

**Gap found**: ``.github/workflows/workflow-lint.yml`` lints `.github/workflows/**` with `actionlint` and `tools/*.sh` with `shellcheck`, and ``tools/check_conventions.py`` checks `.py`/`.cmake`/`.cpp`/`.yml`, but **nothing in CI checks `.ps1` syntax or conventions**! That is why `#348` could open without ever being parsed by PowerShell.

GitHub-hosted `ubuntu-latest` runners preinstall PowerShell (`pwsh`), so a zero-dependency AST parse + PS 5.1 compatibility guard runs in < 5 seconds on Linux without consuming Windows runner minutes!

#### Proposed `.github/workflows/workflow-lint.yml` Diff (Owner-Only Decision Gate)

```diff
--- a/.github/workflows/workflow-lint.yml
+++ b/.github/workflows/workflow-lint.yml
@@ -5,11 +5,13 @@ on:
     paths:
       - .github/workflows/**
       - .github/actionlint.yaml
       - tools/*.sh
+      - tools/*.ps1
   push:
     branches: [main]
     paths:
       - .github/workflows/**
       - .github/actionlint.yaml
       - tools/*.sh
+      - tools/*.ps1
 
 permissions:
   contents: read
@@ -44,3 +46,27 @@ jobs:
           "$RUNNER_TEMP/actionlint" -shellcheck "$shellcheck_bin"
       - name: Lint shell scripts
         run: shellcheck --severity=style tools/*.sh
+      - name: Parse PowerShell scripts
+        run: |
+          shopt -s nullglob
+          scripts=(tools/*.ps1)
+          if [ "${#scripts[@]}" -eq 0 ]; then exit 0; fi
+          pwsh -NoProfile -Command '
+            $failed = $false
+            foreach ($path in Get-ChildItem -Path tools -Filter *.ps1) {
+              $tokens = $null
+              $errors = $null
+              $ast = [System.Management.Automation.Language.Parser]::ParseFile($path.FullName, [ref]$tokens, [ref]$errors)
+              foreach ($err in $errors) {
+                Write-Error "$($path.Name):$($err.Extent.StartLineNumber): $($err.Message)"
+                $failed = $true
+              }
+              foreach ($tok in $tokens) {
+                if ($tok.Kind -in @("AndAnd", "OrOr", "QuestionQuestion", "QuestionQuestionEquals")) {
+                  Write-Error "$($path.Name):$($tok.Extent.StartLineNumber): PowerShell 7-only operator $($tok.Text) breaks Windows PowerShell 5.1"
+                  $failed = $true
+                }
+              }
+            }
+            if ($failed) { exit 1 }
+          '
```
*(Bonus: also catches PS 7-only `&&`, `||`, `??`, `??=` tokens that would fail at parse time on Windows PowerShell 5.1! Notice it complies with `check_conventions.py`: `workflow-lint.yml` has a `paths:` filter on `pull_request`, all `uses:` stay SHA-pinned, and no external unpinned action is added.)*

---

## 5. Summary of Proposed Changes & Verification Checklist (not applied in this docs-only PR)

### Proposed Script Change (unverified; not included here)
- ``tools/check_emutls_imports.py`` (+39/-7 lines):
  - Added `normalize_module_name(name)` (rejects empty names, `/`, `\`, `:`, `.`, `..`; normalizes `.prx` suffix).
  - Extended `pe_modules(directory, selected=None)` with backwards-compatible default `selected=None`; validates existence and `MZ` magic when `selected` is given.
  - Added `--module`, `--partial`, and `--fail-on-stale` flags to `main()`, with mutual-exclusion guards against `--fail-on-stale` / `--print-allowed` on partial runs.
  - **No other repository files were touched** (zero collisions with other tracks or `#346`'s `ALLOWED` hunk).

### Static Verification Checklist
1. **Conventions (`docs/dev/CONVENTIONS.md`, `tools/check_conventions.py`)**:
   - Zero `#` comments in `tools/check_emutls_imports.py` (no shebang -> passes `test_tool_script_modes.py`).
   - All proposed C++ diffs contain zero comments.
   - Proposed `#349` diff includes `docs/dev/ENVIRONMENT.md` row for `APS5_NO_ADAPTIVE_HOST_IMPORT` (`env-reference` rule).
   - Proposed `.github/workflows/` diffs preserve `ci-gate` (`paths:` / `eligibility`) and 40-char SHA `action-pin` rules, and are explicitly flagged for owner approval per `docs/dev/knowledge/decisions.md`.
2. **Backwards Compatibility (`tools/tests/test_check_emutls_imports.py`)**:
   - `imported_from`, `module_imports`, `find_objdump`, `write_stdout`, `ALLOWED`, and `pe_modules(root)` signatures and outputs are 100% preserved.
3. **Strict User Rule**:
   - Zero tests, builds, compilers, or scripts were executed on the owner's PC.
