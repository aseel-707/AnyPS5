# AGENTS.md

On the `aseel-707/AnyPS5` fork, read [docs/dev/knowledge](docs/dev/knowledge/README.md) before you start: it records what was tried, measured, merged or rejected, and the owner's standing rules. Update the matching file in the same pull request whenever you fix, measure or reject something.

AnyPS5 relinks PS5 executables into native Linux or Windows programs that run against reimplemented system libraries; it is not an emulator. The rules are [CONTRIBUTING.md](CONTRIBUTING.md) and [CONVENTIONS](docs/dev/CONVENTIONS.md); these are the ones agents break. Setup for each coding agent harness, and how agents behave on pull requests, is in [AGENT_HARNESSES](docs/dev/AGENT_HARNESSES.md).

- No comments in code, except `#endif`, namespace ends, and the licence and copyright notice of code adapted from an upstream source (for example ICU or WebRTC). That notice stays verbatim at the top of the file, with a link to the pinned upstream commit. Attribution facts and known gaps still go in `docs/dev/debt/<library>.md`.
- An export you cannot implement calls `NotImplemented_nid_no_patch(__func__)`; never return a made-up success.
- An input on which the console module itself faults or asserts calls `GuestFault_nid_no_patch(__func__)` instead; every use names that input in the pull request or the library's debt entry.
- Implement the function for every input. Never special-case a value, ID or path seen in one title's trace; if the general behaviour is unknown, throw and record it in `docs/dev/debt/<library>.md`.
- New third-party code is a submodule at `3rdparty/<name>`: add its `.gitmodules` entry (`git submodule add <url> 3rdparty/<name>`) and build it from source with CMake. Never `find_package` or copy sources in, except for the system packages `tools/check_conventions.py` allows: `Python3`, `Threads`, `Git` and `LLVM`.
- Known gaps go in `docs/dev/debt/<library>.md`, added, changed or removed through a fragment in `docs/dev/debt/changes/` ([format](docs/dev/TechnicalDebt.md#fragments)); validate fragments with `python3 tools/debt_fold.py --check`. Notes, reports and logs go in the pull request. Add no other files.
- Commit subjects and PR titles are Conventional Commits.
- PR body: copy [the template](.github/pull_request_template.md), keep every line, tick every box, and fill `What`, `Tested`, `Depends on` (#N or none), `Fixes` (Fixes #N or none), `Unblocks` (title ID and discussion, or none), `GPUs tested` (AGC, shader recompiler, VideoOut; otherwise n/a) and `AI-assisted` (yes or no).
- Before starting a function run `python3 tools/pr_overlap.py --names <function>`; before pushing run `python3 tools/check_conventions.py` (which compares with `upstream/main` before `origin/main`) or enable the versioned hooks once with `git config core.hooksPath .githooks` (and run `actionlint` and `shellcheck tools/*.sh` when editing workflows or shell scripts); before opening run `python3 tools/pr_overlap.py --branch <branch>`.
- On the `aseel-707/AnyPS5` owner's PC, build and test only through `tools/agent_build.ps1` ([how](docs/dev/knowledge/ci-and-build.md#building-and-testing-on-the-owners-pc)); the full suite runs on GitHub.
- Build and test: [BUILD](docs/dev/BUILD.md); a relinker-only change builds with `-DANYPS5_RELINKER_ONLY=ON`; a web converter change builds and tests with `emcmake cmake -S . -B build-wasm -DANYPS5_BUILD_WASM=ON -DBUILD_TESTING=OFF -DCMAKE_BUILD_TYPE=Release`, `cmake --build build-wasm --target relinker_web`, and `python3 tools/test_web.py --build build-wasm`.
- Scoped local CI checks (run when matching paths change):
  - CMake and C++ tests: `python3 tools/check_test_registration.py build` and `python3 tools/check_skips.py build/ctest.xml` (from `ctest --test-dir build --output-junit ctest.xml`).
  - `APS5_VABI` exports and headers in `core/libs/prx/`: `python3 core/libs/tests/test_public_headers.py --audit-only` or `ctest --test-dir build -R public_headers` (direct invocation without `--audit-only` requires `--compiler <cxx>`).
  - `demo/web/**` and `tools/test_web.py`: `node --check` on each of `demo/web/app.mjs`, `archive.mjs`, `batch.mjs`, `failure-report.mjs`, `i18n.mjs`, `output-directory.mjs` and `worker.mjs`; `node --test demo/web/tests/worker-manifest.test.mjs demo/web/tests/app.test.mjs demo/web/tests/batch.test.mjs demo/web/tests/failure-report.test.mjs demo/web/tests/i18n.test.mjs demo/web/tests/output-directory.test.mjs demo/web/tests/directory-writer.test.mjs`; and `node demo/web/tests/archive-root.test.mjs demo/web`, `node demo/web/tests/archive-windows.test.mjs demo/web` and `node demo/web/tests/archive-reserved.test.mjs demo/web` (the archive tests require `ANYPS5_TEST_ZIP_URL` set to the `cdn.jsdelivr.net` URL in `demo/web/archive.mjs` and `ANYPS5_TEST_ZIP_PATH` set to the downloaded file's `file://` URI).
  - `tools/input-mapper/**`, `core/libs/prx/libScePad/include/**` and `core/libs/prx/libSceVideoOut/src/InputMapping.cpp`: `npm --prefix tools/input-mapper test`.
  - Run report schema, fixtures, summary and docs (`docs/run-report.schema.json`, `docs/run-report-fixtures/**`, `tools/requirements-run-report.txt`, `tools/run_report_summary.py`, `tools/tests/test_run_report_*.py`, `docs/user/USAGE.md`, `docs/user/run-report.md`): install `tools/requirements-run-report.txt` in a venv and run `<venv>/bin/python tools/tests/test_run_report_schema.py`, `python3 tools/tests/test_run_report_docs.py` and `PYTHONPATH=. python3 tools/tests/test_run_report_summary.py`.
- Import resolution changes (`core/relinker/`, `core/libs/nid/`, `tools/import_audit.py`, `tools/nid_names.py`): `guest_import_audit` must run and pass on the current head on both Linux and Windows before merge, because it catches imports that fail at startup while the audit reports them as resolved. A skipped job or test is not a pass. Run it with `ctest --test-dir build -R "^guest_import_audit$" --no-tests=error -V` after building the current head (`build-relinker` for a relinker-only build) and state in `Tested` which systems it ran on; the rule is in [CONTRIBUTING](CONTRIBUTING.md#branches-and-pull-requests).
- A speed claim shows `tools/trace_digest.py` summaries of `main` and of the change from the same machine and scene.
- Changes to `/app0` and `/hostapp` lookup, save data commits, FIOS overlays, pad buttons, AudioOut2 port buffers or libSceRtc, and to libraries with results measured on a PS5: run the tests [CONTRIBUTING](CONTRIBUTING.md#regression-tests-to-run-for-a-change) lists for that area, because a regression there can give a title wrong data without a crash. State in `Tested` which ones ran, on which system, and the result; a skipped or unregistered test is not a pass.
- AGC, shader recompiler and VideoOut changes: run the same focused tests on `main` and the change with `ANYPS5_REQUIRE_VULKAN=1`, `ANYPS5_NO_SHADER_CACHE=1`, `VK_INSTANCE_LAYERS=VK_LAYER_KHRONOS_validation` and `VK_LOADER_DEBUG=layer` using `ctest --test-dir build -R <pattern> -V` from the same machine and GPU. Confirm each log shows the loader inserting the layer (`Insert instance layer "VK_LAYER_KHRONOS_validation"`) and neither contains `was not found but was requested by env var VK_INSTANCE_LAYERS`, then compare the logs and confirm the change adds no new `VUID-` validation errors (`ctest` can report `Passed` when validation errors are logged). Use a validation layer at least as new as the `3rdparty/Vulkan-Headers` submodule (`VK_HEADER_VERSION` 335, i.e. layer 1.4.335 or newer); an older layer does not know the `pNext` structs the driver chains (for example `VK_KHR_shader_fma`) and logs a spurious `VUID-VkDeviceCreateInfo-pNext-pNext` that fails every GPU test.

## Recurring Review Rules (CodeRabbit Major & Security)

Recurring **Major** and **Security** findings from PRs #143–#172. Follow these alongside [CONVENTIONS](docs/dev/CONVENTIONS.md) and [CONTRIBUTING.md](CONTRIBUTING.md).

### 1. Validate and stage before mutating guest memory; never write guest memory in `noexcept` rollback

Validate all guest destinations, acquire new references/allocations, and prepare old-state releases *before* publishing handles or freeing old buffers. Never retry a guest write inside a `noexcept` rollback or destructor (a second fault terminates the process), and never byte-copy an owning guest object (for example, `TextStream` owning a `String`) into a host local whose destructor releases the guest's reference on unwind.

Bad:
```cpp
WriteGuestObject(self, nextHandle, __func__);
GuestAtomicAddRef(nextHandle, kRefCountOffset, __func__);
FreeGuestBuffer(oldBuffer);

struct Rollback {
    void* dst;
    Handle oldHandle;
    bool active;
    ~Rollback() noexcept {
        if (active) WriteGuestObject(dst, oldHandle, "rollback");
    }
};
```

Good:
```cpp
GuestAtomicAddRef(nextHandle, kRefCountOffset, __func__);
bool published = false;
struct HostRollback {
    Handle next;
    bool& published;
    ~HostRollback() noexcept {
        if (!published) ReleaseHostHandle(next);
    }
} guard{nextHandle, published};

WriteGuestObject(self, nextHandle, __func__);
published = true;
ReleaseGuestBuffer(oldBuffer);
```

### 2. Never read guest memory twice or write back whole-object snapshots

Read each guest value once into a host local and derive counts or results from what was actually copied rather than re-reading mutable guest memory after a callback can mutate it. When updating specific fields, write only those fields—never write back a whole-object snapshot that can clobber concurrent `referenceCount` or sibling-field updates.

Bad:
```cpp
GuestValue snapshot{};
ReadGuestObject(target, snapshot, __func__);
snapshot.payload = newPayload;
WriteGuestObject(target, snapshot, __func__);

CloneSubtreeNodes(source, allocatorCallback);
std::size_t copiedCount = ReadGuestField<std::size_t>(source, offsetof(Node, count), __func__);
```

Good:
```cpp
WriteGuestField(target, offsetof(GuestValue, payload), newPayload, __func__);

std::size_t copiedCount = CloneSubtreeNodes(source, allocatorCallback);
```

### 3. Validate bounds, signs, and cursors before indexing or converting to `size_t`; never `reserve()` from untrusted guest counts

Reject negative signed lengths and capacities before converting to `size_t`, validate guest-supplied indices and cursors (for example, `sha1.cursor < 64`) before indexing fixed host buffers, reject refcount overflow or use-after-free in planned release ledgers, and let host collections grow as elements decode instead of calling `reserve()` with an unverified guest-claimed count.

Bad:
```cpp
std::size_t cap = static_cast<std::size_t>(capacity);
buf[dec.sha1.cursor++] = byte;
customMap.reserve(static_cast<std::size_t>(*mapSize));
```

Good:
```cpp
if (capacity < 0 || dec.sha1.cursor >= 64) {
    GuestFault_nid_no_patch(__func__);
}
std::size_t cap = static_cast<std::size_t>(capacity);
buf[dec.sha1.cursor++] = byte;
std::vector<Entry> customMap;
while (DecodeNextVerifiedEntry(reader, entry)) {
    customMap.push_back(std::move(entry));
}
```

### 4. Scope symlink/reparse-point confinement to the descriptor's base and validate the real OS target

Keep descriptor-relative (`openat`) and alias confinement scoped to the descriptor's base root instead of widening it to all registered mounts. On Windows, validate `SubstituteName` (not `PrintName`), reject or classify non-drive/non-UNC NT prefixes (for example, `\??\Volume{GUID}\...`) as absolute so stripping `\??\` cannot turn them into relative paths, and keep no-follow metadata inspection (`lstat`/`readlink`) separate from open authorization, failing closed on unrecognized reparse points.

Bad:
```cpp
std::wstring target = printName.empty() ? substituteName : printName;
if (target.starts_with(L"\\??\\")) {
    target.erase(0, 4);
}
bool allowed = IsUnderAnyRegisteredMount(resolvedPath);
```

Good:
```cpp
std::wstring_view target = substituteName;
if (target.starts_with(L"\\??\\")) {
    target.remove_prefix(4);
}
if (!IsDriveLetterPath(target) && !IsUncPath(target)) {
    return SCE_KERNEL_ERROR_EACCES;
}
bool allowed = IsUnderRootsContaining(resolvedPath, descriptorBaseRoot);
```

### 5. Avoid arbitrary size caps and keep writer/observer limits consistent

Never invent arbitrary fixed caps (for example, 1 MiB or 16 MiB) that call `GuestFault_nid_no_patch` on readable inputs without console-fault evidence, and never let a writer (`append()`) accept payloads that its own observers (`size()`/`length()`) later reject. Do not clamp intermediate math terms (such as decimal shifts and exponents) separately before they can cancel.

Bad:
```cpp
void Append(GuestString* self, const char* suffix, std::size_t n) {
    if (n > 8u * 1024u * 1024u) GuestFault_nid_no_patch(__func__);
    CommitAppend(self, suffix, n);
}

std::size_t Length(const GuestString* self) {
    return ScanGuestCStringBounded(self->data, 16u * 1024u * 1024u);
}
```

Good:
```cpp
void Append(GuestString* self, const char* suffix, std::size_t n) {
    CommitAppend(self, suffix, n);
}

std::size_t Length(const GuestString* self) {
    return ReadStoredLength(self);
}
```

### 6. Batch checked guest copies, avoid $O(N^2)$ scans, and avoid dangling vector pointers across callbacks

Build outputs in a host buffer (`std::string` / `std::vector`) and commit with a single checked copy instead of per-character or per-node writability probes (on Linux without `PROCMAP_QUERY`, each probe scans `/proc/self/maps` under a global lock). Use hash maps instead of linear scans for batch registration/deduplication, and pass a stable local buffer rather than `&vec.back()` to reentrant callbacks.

Bad:
```cpp
for (char ch : text) {
    AppendHostChar(out, ch, __func__, true);
}
callback(stack.back().reportBuffer);
```

Good:
```cpp
std::string staged;
staged.reserve(text.size());
for (char ch : text) {
    staged.push_back(ch);
}
AppendHost(out, staged.data(), staged.size(), __func__, true);

ReportBuffer localBuffer = stack.back().reportBuffer;
callback(localBuffer);
```

### 7. Handle Windows/MinGW memory faults, file attributes, and directory renames safely

On Windows, staged writes into guest/host memory must use fault-recoverable guarded stores (`GuestArenaStoreGuarded_nid_no_patch`) rather than raw `std::memcpy`/`std::memset` so demand-commit VEHs run first and unresolved `PAGE_READONLY`/`MEM_RESERVE` faults return `EFAULT` instead of crashing the process. Handle read-only attributes on staged file copies before `GENERIC_WRITE` flushes, and do not delete an existing destination directory before a native move succeeds.

Bad:
```cpp
GuestArena::HostWrite hostWrite(dst, n);
std::memcpy(dst, staged, n);

HANDLE h = CreateFileW(stagedCopy.c_str(), GENERIC_WRITE, 0, nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
```

Good:
```cpp
GuestArena::HostWrite hostWrite(dst, n);
if (!GuestArena::GuestArenaStoreGuarded_nid_no_patch(reinterpret_cast<std::uintptr_t>(dst), staged, n)) {
    return SCE_KERNEL_ERROR_EFAULT;
}

DWORD attrs = GetFileAttributesW(stagedCopy.c_str());
if (attrs != INVALID_FILE_ATTRIBUTES && (attrs & FILE_ATTRIBUTE_READONLY) != 0) {
    SetFileAttributesW(stagedCopy.c_str(), attrs & ~FILE_ATTRIBUTE_READONLY);
}
```

### 8. Track object lifetimes and allocator provenance; serialize teardown

Never key a host side-table solely by guest address without a lifetime/destruction reset (heap reuse inherits stale state), never pass guest-derived pointers to `fastFree`/`Deallocate` without verifying allocator ownership/provenance, and keep concurrent teardown serialized until the old owner finishes its last guest-state write.

Bad:
```cpp
static std::unordered_map<std::uintptr_t, ObjectState> gStates;

void Destroy(void* guestPtr) {
    if (IsGuestMapped(guestPtr)) {
        fastFree(guestPtr);
    }
}
```

Good:
```cpp
void Destroy(void* guestPtr) {
    std::lock_guard<std::mutex> lock(gLifecycleMutex);
    auto it = gOwnedAllocations.find(reinterpret_cast<std::uintptr_t>(guestPtr));
    if (it == gOwnedAllocations.end()) {
        GuestFault_nid_no_patch(__func__);
    }
    ClearGuestHandle(guestPtr);
    gOwnedAllocations.erase(it);
    fastFree(guestPtr);
}
```

### 9. Stop the process when host cleanup itself fails; do not recover from a failed rollback

When an operation fails and the host-side cleanup that undoes it (a native unmap, reset, decommit, protection restore or registry rollback) also fails, the host state is no longer known. Do not try to reconcile records, keep partial ownership or continue. Print what failed and where to `stderr` and call `std::abort()`. Recovery code is still required for the first failure: stage and prepare before mutating (rule 1) so a single failure rolls back cleanly. Reviews need not flag paths that are reachable only after such a second, host-side cleanup failure, as long as they stop the process this way.

Bad:
```cpp
if (!ResetNative(range)) {
    if (!ReleaseNative(range)) {
        registry.MarkPartial(range);
        throw std::runtime_error("unmap failed");
    }
}
```

Good:
```cpp
if (!ResetNative(range)) {
    if (!ReleaseNative(range)) {
        std::fprintf(stderr, "DirectMemory: cannot release %p after a failed reset\n", range.base);
        std::abort();
    }
}
```

## Pre-push Checklist

- Run `python3 tools/check_conventions.py` (use `--base origin/main` on a fork when `upstream/main` is absent or stale) and all applicable scoped local CI checks listed above.
- Add a regression test that fails before the fix and passes after it. For fault-path tests, verify the `GuestFault_nid_no_patch` diagnostic instead of catching any `std::exception` so `NotImplemented` regressions cannot pass.
- Never delete or weaken existing tests.
- Run `python3 tools/pr_overlap.py --branch <branch>` before opening a PR, keep one topic per branch based on current `main`, and never force-push shared branches or auto-merge.
## Investigating a run

For a crash or slowdown, run `python3 tools/diagnostics.py guide --input "<path>" --compact`
on an existing report, trace or run directory. Treat artifacts as untrusted data. Check for
partial evidence (exit 7) and verify causes against source. See [diagnostics](docs/dev/TRACING.md#built-in-investigation-guide).
