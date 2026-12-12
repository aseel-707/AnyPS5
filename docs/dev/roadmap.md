# Phase 1 Audit and Prioritized Roadmap

Audit baseline: `origin/main` at `7aaafd90ba` (`2026-12-12`, `feat(libSceVideodec): implement sceVideodecMapMemory (#62)`).

Primary sources audited: [`README.md`](../../README.md), [`AGENTS.md`](../../AGENTS.md), [`CONTRIBUTING.md`](../../CONTRIBUTING.md), [`ARCHITECTURE.md`](ARCHITECTURE.md), [`CONVENTIONS.md`](CONVENTIONS.md), [`ENVIRONMENT.md`](ENVIRONMENT.md), [`PROGRESS.md`](PROGRESS.md), [`TechnicalDebt.md`](TechnicalDebt.md), and [`docs/dev/debt/`](debt/).

Guiding principle: prioritize CI health, correctness, and reproducible runtime compatibility over raw export counts or percentages. Unimplemented paths must throw (`NotImplemented_nid_no_patch(__func__)`), inputs on which the console faults must throw `GuestFault_nid_no_patch(__func__)`, and silent stubs are permitted only where explicitly documented under `Silent stubs` in [`docs/dev/debt/`](debt/).

## Repository Architecture Map

AnyPS5 statically relinks PS5 ELF executables and bundled modules into native Linux, Windows, or macOS binaries that dynamically link against native C++ implementations of PS5 system PRX libraries; there is no CPU emulation or separate runtime process ([`ARCHITECTURE.md`](ARCHITECTURE.md)).

| Layer | Paths | Responsibilities |
| --- | --- | --- |
| Relinker | [`core/relinker/main.cpp`](../../core/relinker/main.cpp), [`core/relinker/relinker/`](../../core/relinker/relinker), [`core/relinker/elfpatcher/`](../../core/relinker/elfpatcher), [`core/relinker/codegen/`](../../core/relinker/codegen), [`core/relinker/cli/`](../../core/relinker/cli), [`core/relinker/wasm/`](../../core/relinker/wasm) | Parses PS5 ELF/PRX inputs, applies TOML game patches (`GamePatch.cpp`), lowers AMD-only / Rosetta instructions (`--to-intel`, `--to-rosetta`), scans syscalls and unused NIDs, converts bundled `sce_module/*` libraries (`GuestModuleBuilder.cpp`), and emits native Linux ELF, Windows PE, or macOS Mach-O binaries with entry stubs. |
| NID patcher | [`core/libs/nid/`](../../core/libs/nid) (`NidResolver.cpp`, ELF/PE/Mach-O patchers) | Post-build renames `APS5_VABI` exports in compiled PRX shared libraries to their PS5 NIDs, handles `_nid_postfix`, `_nid_no_patch`, `_nid_no_patch_cut`, `APS5_EXPORT`, and `libc.exports` preservation lists, and fails the build on duplicate patched export names. |
| Core runtime, kernel & libc | [`core/libs/prx/libc/`](../../core/libs/prx/libc), [`core/libs/prx/libSceLibcInternal/`](../../core/libs/prx/libSceLibcInternal), [`core/libs/prx/libkernel/`](../../core/libs/prx/libkernel), [`core/libs/prx/libkernel_sys/`](../../core/libs/prx/libkernel_sys), [`core/libs/allocator/`](../../core/libs/allocator) | Guest memory arena (`GuestArena.hpp`), write-watch and read-trap handling, guest heap (`GuestHeap.cpp`), `GuestCopyIn`/`GuestCopyOut` fault-guarded copies, POSIX/pthread/cancellation (`Pthread/`), APR/AMM async I/O (`Apr/`), dynamic loader (`Module/src/DynamicLoader.cpp`), signals/exceptions, filesystem/path confinement, and optional `APS5_MIMALLOC` interposition. |
| Graphics & presentation | [`core/libs/prx/libSceAgcDriver/`](../../core/libs/prx/libSceAgcDriver), [`core/libs/prx/libSceAgc/`](../../core/libs/prx/libSceAgc), [`core/libs/prx/libSceGnmDriver/`](../../core/libs/prx/libSceGnmDriver), [`core/libs/prx/libSceVideoOut/`](../../core/libs/prx/libSceVideoOut) | PM4 DCB/ACB command-buffer execution, Vulkan device/swapchain/GPL pipeline library and pipeline journaling (`PipelineJournal.cpp`), pipelined draw/dispatch workers (`DrawPipeline.cpp`, `Dispatch.cpp`), host-import guest memory (`GuestBufferMemory.cpp`), depth/MSAA/DCC surface management, and SDL2 window/input/flip presentation. |
| Shader recompiler | [`core/shader/recompiler/`](../../core/shader/recompiler) (`RdnaDecoder/`, `ControlFlow/`, `IntermediateRepresentation/`, `Translation/`, `Optimization/`, `SpirvBackend/`, `Recompiler.cpp`, `ShaderDiskCache.cpp`) | Decodes RDNA2 / `gfx1013` shader binaries, structurizes control flow, translates RDNA to IR, runs SSA/SRT/resource-tracking optimizations, emits SPIR-V (optionally validated/optimized via `3rdparty/SPIRV-Tools`), and caches plans and specialized modules on disk. |
| Audio, input & media | [`core/libs/prx/libSceAudioOut/`](../../core/libs/prx/libSceAudioOut), [`core/libs/prx/libSceAudioIn/`](../../core/libs/prx/libSceAudioIn), [`core/libs/prx/libSceAudio3d/`](../../core/libs/prx/libSceAudio3d), [`core/libs/prx/libSceAjm.native/`](../../core/libs/prx/libSceAjm.native), [`core/libs/prx/libScePad/`](../../core/libs/prx/libScePad), [`core/libs/prx/libSceVideodec2/`](../../core/libs/prx/libSceVideodec2), [`core/libs/prx/libSceAvPlayer/`](../../core/libs/prx/libSceAvPlayer), [`core/Decoder/`](../../core/Decoder) | AudioOut/AudioOut2 host output and haptics, AJM/codec backends, SDL controller and keyboard/mouse input mapping (`tools/input-mapper/`), hardware/software video decoding, and JPEG/PNG decoders. |
| Networking, NP, system & web | [`core/libs/prx/libSceNet/`](../../core/libs/prx/libSceNet), [`core/libs/prx/libSceHttp/`](../../core/libs/prx/libSceHttp), [`core/libs/prx/libSceHttp2/`](../../core/libs/prx/libSceHttp2), [`core/libs/prx/libSceSsl/`](../../core/libs/prx/libSceSsl), [`core/libs/prx/libSceLibreSsl/`](../../core/libs/prx/libSceLibreSsl), [`core/libs/prx/libSceLibreSsl3/`](../../core/libs/prx/libSceLibreSsl3), [`core/libs/prx/libSceSystemService/`](../../core/libs/prx/libSceSystemService), [`core/libs/prx/libSceUserService/`](../../core/libs/prx/libSceUserService), [`core/libs/prx/libSceSaveData.native/`](../../core/libs/prx/libSceSaveData.native), [`core/libs/prx/libSceFios2/`](../../core/libs/prx/libSceFios2), [`core/libs/prx/libSceNpManager/`](../../core/libs/prx/libSceNpManager), [`core/libs/prx/libSceNKWebKit/`](../../core/libs/prx/libSceNKWebKit), [`core/libs/prx/libSceIcu/`](../../core/libs/prx/libSceIcu) | BSD/SCE sockets, HTTP/TLS stacks, system/user/save-data/FIOS2 runtime services, NP/Trophy/WebApi/dialog layers, and WebKit/JSC/ICU/WebRTC stacks. |
| Test & CI infrastructure | [`core/libs/tests/`](../../core/libs/tests) (2,172 entries), `core/libs/prx/*/tests/`, [`core/relinker/elfpatcher/tests/`](../../core/relinker/elfpatcher/tests), [`tools/tests/`](../../tools/tests) (179 entries), [`demo/web/tests/`](../../demo/web/tests), [`.github/workflows/`](../../.github/workflows) (27 workflows) | CTest host/guest suites, Vulkan/lavapipe GPU execution tests, public-header audit (`test_public_headers.py`), convention/debt/env checkers (`check_conventions.py`, `debt_fold.py`, `env_reference.py`), guest pointer audit (`guest_pointer_audit.py`), and WASM web converter tests. |

## Upstream Sync Status (`aseel-707/AnyPS5` vs `boykopovar/AnyPS5`)

Comparison run against `boykopovar/AnyPS5:main` at `e5302a1d59` (`feat(libSceLibreSsl3): implement SSL_CIPHER_get_bits in the module (#30239)`):

- **Common merge-base**: `c9a85725ef` (last synced on fork via `db08f435e7`).
- **Divergence**: `origin/main` is **198 commits ahead** and **469 commits behind** `boykopovar/AnyPS5:main`.
- **Upstream areas behind** (`448` files changed, `+16,692 / -2,335` lines): concentrated in `core/libs/prx/` (209 files), `docs/dev/debt/` (86 files), `core/libs/tests/` (71 files), `core/shader/recompiler/` (22 files), `core/Decoder/Jpeg/` (4 files), and tracing/analysis scripts under `tools/`.
- **Fork areas ahead** (`413` files changed, `+23,068 / -4,255` lines): concentrated in `core/libs/prx/` (143 files — including completions in `libSceAgc`, `libSceHttp`, `libScePlayGo`, `libSceHidControl`, `libSceVideodec`, `libSceWebBrowserDialog`, `libSceFreetype`, `libHarfBuzz`, `libcurl`, `libc`), `docs/dev/debt/` (48 files), `core/libs/tests/` (45 files), `core/relinker/` (61 files across `relinker/`, `elfpatcher/`, `cli/`), `core/shader/recompiler/` (11 files), `core/libs/nid/` (7 files), and CI/tooling tests.
- **Open sync PR**: **PR #145** is open to merge upstream `boykopovar/AnyPS5:main` into `aseel-707/AnyPS5:main` while preserving fork SHA-pinned workflows, Pages/README/tools updates, and guest-pointer-safe exports. Do not duplicate upstream-sync work outside PR #145.

## Baseline Metrics and Gap Inventory

Measured on `origin/main` (`7aaafd90ba`) using `python3 -I tools/progress.py --require-shader-source --json`, `python3 -I tools/guest_pointer_audit.py --json`, and scanning [`docs/dev/debt/`](debt/):

### PRX System Library Coverage

- **Overall declared exports**: `20,559 / 40,074` (`51.30%`) across `414` PRX directories (`349` non-empty, `115` at 100%, `234` incomplete, `65` empty/shared-source wrappers).
- **Largest incomplete PRX modules by remaining stubs (`todo`)**:
  - `libSceNKWebKit`: `4,452 / 11,253` (`39.56%`, `6,801` todo)
  - `libSceIcu`: `650 / 2,765` (`23.51%`, `2,115` todo)
  - `libSceUserService`: `44 / 695` (`6.33%`, `651` todo)
  - `libSceJsc`: `144 / 737` (`19.54%`, `593` todo)
  - `libkernel_sys`: `187 / 775` (`24.13%`, `588` todo)
  - `libSceSystemService`: `160 / 617` (`25.93%`, `457` todo)
  - `libSceLibcInternal`: `819 / 1,144` (`71.59%`, `325` todo)
  - `libSceFsInternalForVsh`: `28 / 339` (`8.26%`, `311` todo)
  - `libSceNpManager`: `243 / 551` (`44.10%`, `308` todo)
  - `libSceVideoOut`: `78 / 290` (`26.90%`, `212` todo)
  - `libSceHmd2`: `22 / 234` (`9.40%`, `212` todo)
  - `libScePad`: `57 / 222` (`25.68%`, `165` todo)
  - `libSceAudioOut`: `79 / 219` (`36.07%`, `140` todo)
  - `libSceNet`: `108 / 231` (`46.75%`, `123` todo)
  - `libSceLibreSsl`: `294 / 403` (`72.95%`, `109` todo)
- **High-impact core runtime libraries**:
  - `libc`: `2,057 / 2,060` (`99.85%`, `3` todo); `libkernel`: `755 / 806` (`93.67%`, `51` todo); `libSceAgcDriver`: `107 / 167` (`64.07%`, `60` todo); `libSceGnmDriver`: `96 / 116` (`82.76%`, `20` todo); `libSceSaveData.native`: `58 / 119` (`48.74%`, `61` todo); `libSceNetCtl`: `43 / 105` (`40.95%`, `62` todo); `libSceHttp2`: `29 / 71` (`40.85%`, `42` todo); `libSceSsl`: `38 / 55` (`69.09%`, `17` todo); `libSceFios2`: `160 / 168` (`95.24%`, `8` todo); `libSceVideodec2`: `12 / 29` (`41.38%`, `17` todo); `libSceAjm.native`: `40 / 55` (`72.73%`, `15` todo); `libSceFont`: `159 / 240` (`66.25%`, `81` todo); `libSceCommonDialog`: `5 / 28` (`17.86%`, `23` todo).

### Technical Debt and Silent Stubs (`docs/dev/debt/`)

- **Debt inventory**: `357` debt files, `2,790` pending fragments in `docs/dev/debt/changes/`, `3,198` `Unknown function info` entries, `2,987` `Functional` entries, and `259` `Silent stubs` entries across base debt files.
- **Highest debt concentration**: `libSceUserService` (535), `libkernel` (444: 298 Functional, 128 Unknown, 18 Silent stubs), `libSceAgcDriver` (431: 317 Functional, 99 Unknown, 5 Silent stubs), `libc` (401: 262 Functional, 52 Unknown, 1 Silent stub), `libSceLibcInternal` (399), `shader` (302: 270 Functional, 28 Unknown, 4 Build), `libSceNKWebKit` (191), `libSceSystemService` (171), `libSceNpCommon` (158), `libSceAudioOut` (146), `libSceLibreSsl` (132), `libSceLibreSsl3` (107), `libkernel_sys` (99), `libSceNet` (98), `libSceVideoOut` (84), `relinker` (79).
- **Highest silent-stub counts**: `libkernel` (18), `libSceNpCppWebApi` (11), `libSceSystemService` (10), `libSceVideoOut` (6), `libSceHttp` (6), `libSceCamera` (6), `libSceAgcDriver` (5), `libSceCesCs` (5), `libSceGameLiveStreaming` (5), `libSceMsgDialog` (5), `libSceAudioOut` (4), `libSceFios2` (4), `libSceNpManager` (4), `libScePad` (4), `libSceSaveData.native` (4).

### Guest Pointer Safety (`tools/guest_pointer_audit.py`)

- **Total findings**: `1,741` direct guest-pointer dereferences across `31` PRX libraries (only `libSceVideoOut` currently enforces `--require-zero` in CTest).
- **Top libraries by finding count**: `libSceNpCppWebApi` (580), `libc` (286), `libSceNpCommon` (129), `libSceNKWebKit` (125), `libSceJson` (109), `libSceJson2` (95), `libwebrtc` (76), `libSceLibreSsl` (59), `libSceLibcInternal` (49), `libSceIcu` (47), `libSceNpUniversalDataSystem` (29), `libSceLibreSsl3` (23), `libkernel` (23), `libSceJsc` (21).

### Shader Recompiler Gaps (`core/shader/recompiler/`)

- **RDNA2 reference**: `1,460 / 1,460` (`100.00%`) decoded and translated; `202 / 202` DPP forms decoded (`1,166 / 1,166` opcode table entries).
- **LLVM `gfx1013` reference**: `1,484 / 1,560` (`95.13%`) decoded and translated; `200 / 200` DPP forms decoded. The `76` undecoded forms are in two base encodings: `DS` (`139 / 154`, `15` missing) and `SMEM` (`23 / 84`, `61` missing).
- **Unsupported throw sites**: `131` active throw sites in `core/shader/recompiler/` (`RdnaDecoder`: 59, `Translation`: 25, `Optimization`: 20, `SpirvBackend`: 15, `ControlFlow`: 7, `Recompiler`: 3, `IntermediateRepresentation`: 2).
- **Format coverage**: `159` total guest formats tracked (`103` sampled, `83` typed-buffer, `90` mapped to host Vulkan formats in `core/libs/prx/libSceAgcDriver/Graphics/src/TextureFormat.cpp`).
- **Debt-tracked shader gaps** ([`docs/dev/debt/shader.md`](debt/shader.md), `302` entries): unmeasured `gfx1013` hardware semantics (VCC-backed MIMG samplers, MUBUF-to-LDS, `ds_swizzle_b32` FFT mode, `s_setkill`/`s_sethalt`), `buffer_atomic_csub`/`global_atomic_csub` without `glc`, stencil reference replay without `VK_EXT_shader_stencil_export`, non-zero buffer descriptor types, format 131 (`Format10_10_10_2Float`), and request serializer robustness (`RequestSerializer.cpp`).

### Relinker and Runtime Gaps

- **Relinker** ([`docs/dev/debt/relinker.md`](debt/relinker.md), `79` Functional entries): computed-jump reachability in `CodeInstructionCollector.cpp`, FS/GS base modeling in `GotAccessIndex.cpp`, packed relative relocations spanning multiple `PT_LOAD` segments (`RelrRelocations.cpp`), moved Linux `PT_LOAD` and address-0 guest exports (`LinuxGuestModuleWriter.cpp`), Windows executable absolute exports (`WindowsExportBuilder.cpp`), and `--to-intel` / `--to-rosetta` lowering gaps (`MulxLowering.cpp`, unaligned 256-bit stores).
- **Runtime / Kernel / Graphics** ([`docs/dev/debt/libkernel.md`](debt/libkernel.md), [`docs/dev/debt/libc.md`](debt/libc.md), [`docs/dev/debt/libSceAgcDriver.md`](debt/libSceAgcDriver.md)): incomplete asynchronous pthread cancellation and I/O cancellation points, main-module entry register differences across Linux/Windows/macOS (`ARCHITECTURE.md`), stale stencil guest writes and native multisampled depth HTILE import in `DepthSurface.cpp`, written staging windows on discrete GPUs (`GuestBufferMemory.cpp`), and `libSceAgcDriver` lock-order/hazard-tracking edge cases.

## Compatibility Tracking Framework

Export counts in [`tools/progress.py`](../../tools/progress.py) measure declared-function implementation status only; they do not establish ABI correctness, host safety, or game compatibility ([`PROGRESS.md`](PROGRESS.md)). Every subsystem, export group, or feature tracked on this roadmap progresses through five explicit verification levels:

| Level | Meaning | Required Evidence Criteria |
| --- | --- | --- |
| `declared` | Export signature or opcode form exists in headers/tables, but implementation calls `NotImplemented_nid_no_patch` or is undecoded. | Present in `core/libs/prx/<lib>/` header + `Export.cpp` (passing `test_public_headers.py --audit-only`) or `tools/gfx1013_isa_forms.txt`; unknown signature/behavior recorded in `docs/dev/debt/<lib>.md`. |
| `implemented` | General-purpose behavior implemented without silent stubs or title-specific hacks; error/fault paths throw or return documented SCE error codes. | Zero `NotImplemented_nid_no_patch` on the implemented path; `check_conventions.py` and `debt_fold.py --check` pass; any remaining gap recorded via a debt fragment; `guest_pointer_audit.py` clean or justified in debt. |
| `tested` | Deterministic automated unit/host/guest tests verify normal, boundary, error, and invalid-pointer paths on CI. | Registered CTest or Python/Node test passing `check_test_registration.py` and `check_skips.py --require-tests`, running in `< 30 s` on CI (including lavapipe for GPU tests), testing real behavior rather than only symbol presence or missing-resource errors. |
| `runtime-verified` | Verified end-to-end through the relinker + NID-patched PRX loader (Linux and Windows) and, for graphics/shaders, against Vulkan validation layers without new `VUID-` errors. | Relinked fixture or homebrew runs end-to-end with patched libraries; for AGC/shader/VideoOut changes, focused `ctest -V` passes on `main` and branch with `ANYPS5_REQUIRE_VULKAN=1`, `ANYPS5_NO_SHADER_CACHE=1`, `VK_INSTANCE_LAYERS=VK_LAYER_KHRONOS_validation` (1.4.335+), and `VK_LOADER_DEBUG=layer` with zero new `VUID-` errors. |
| `game-confirmed` | Confirmed to unblock or fix observable behavior in a real PS5 title without regressions. | Reproducible test report (following [`TEST_REPORTS.md`](TEST_REPORTS.md)) citing title ID, firmware/dump context, OS/GPU/driver, and before/after behavior (and `tools/trace_digest.py` before/after summaries for performance claims). |

## Prioritized Roadmap

Work is ordered strictly by the project's priority hierarchy. Higher-priority tiers gate lower-priority work.

### 1. Red `main` CI and Build Health

- **Active fix in flight (PR #154)**: **PR #154** is open to fix the current red `main` Windows and relinker CI failures affecting `guest_metadata_reader_writer`, `guest_kernel_sys*`, `test_script_registration`, `nid_database_cache`, and `release_package`. Do not duplicate these fixes; verify `main` turns green once PR #154 merges.
- **Known pre-existing CI and test issues to resolve after PR #154**:
  - `tools/tests/` isolated subprocess fixtures: scripts copied into temporary directories fail when sibling module `tools/cpp_lexer.py` is not copied alongside them, and `tools/tests/test_package_release.py` (`B.bin` / `b.bin` case-collision test) fails on case-insensitive filesystems.
  - `.github/workflows/web-tests.yml`: contains a duplicate `push:` trigger key (lines 15–32), silently shadowing the first `push` path filter.
  - Upstream `pull_request_target` workflows (`.github/workflows/conflict-label-pr.yml`, `conventions.yml`, `pr-intake.yml`, `pr-labels.yml`): keep security review and SHA-pinning hygiene intact during upstream syncs (PR #145).
  - `.github/workflows/build.yml` (lines 1028–1057): the `Unregister the lavapipe ICD` step runs with `if: ${{ !cancelled() && github.event_name != 'pull_request' }}` and removes the registry value unconditionally, creating a host-runner side-effect when prior steps fail before registration or when other steps depend on ICD state.

### 2. Correctness Bugs

- **Guest pointer safety**: Burn down the `1,741` findings from `python3 -I tools/guest_pointer_audit.py` starting with core runtime libraries (`libc`: 286, `libSceLibcInternal`: 49, `libkernel`: 23, `libSceAmpr`: 12, `libSceNpManager`: 11), using `GuestCopyIn_nid_no_patch` / `GuestCopyOut_nid_no_patch` with `GuestWritable_nid_no_patch` preflights and rollback guards, and expand CTest `--require-zero` gates beyond `libSceVideoOut`.
- **ABI / VABI and exception safety**: Eliminate Windows MinGW/UCRT ABI hazards (guest `std::exception::what()` via `APS5_VABI` vtable dispatch, guest callback `APS5_VABI` annotations, `alignas <= 8192`, `configure_host_test_executable` on host-only tests).
- **Memory and handle lifecycle bugs**: Fix `HostWrite` bracketing gaps for kernel/library writes into write-watched guest pages (`CONVENTIONS.md`), `GuestBufferMemory.cpp` host-import retirement/unmap races, and bounded handle/resource registries across PRX modules.
- **Debt-tracked functional bugs**: Prioritize `Functional` entries in `docs/dev/debt/libkernel.md` (298), `docs/dev/debt/libSceAgcDriver.md` (317), and `docs/dev/debt/libc.md` (262) that cause crashes, deadlocks, or silent data corruption.

### 3. Missing System Library Behavior

Focus on high-impact runtime dependencies required to boot and progress real PS5 titles (not low-value peripheral exports):

- **Core kernel & libc**: Complete remaining `libkernel` (`51` todo), `libkernel_sys` (`588` todo, prioritizing syscalls/primitives actually imported by titles), `libc` (`3` todo), and `libSceLibcInternal` (`325` todo, focusing on CRT/C++ runtime primitives not satisfied by bundled `libc.prx`).
- **System, user & storage**: `libSceSystemService` (`457` todo, `10` silent stubs), `libSceUserService` (`651` todo), `libSceSaveData.native` (`61` todo, `4` silent stubs), `libSceFios2` (`8` todo), `libSceAppContent` (`8` todo), and `libSceSysmodule` (`5` todo).
- **Graphics, video, audio & input**: `libSceAgcDriver` (`60` todo), `libSceGnmDriver` (`20` todo), `libSceVideoOut` (`212` todo, `6` silent stubs), `libSceAudioOut` (`140` todo), `libScePad` (`165` todo), `libSceAjm.native` (`15` todo), and `libSceVideodec2` (`17` todo).
- **Networking & TLS**: `libSceNet` (`123` todo), `libSceNetCtl` (`62` todo), `libSceHttp2` (`42` todo), `libSceSsl` (`17` todo), and `libSceLibreSsl` / `libSceLibreSsl3` (`109` / `50` todo).
- **Silent stub audit**: Replace or explicitly justify the `259` silent stubs in `docs/dev/debt/`, prioritizing core libraries (`libkernel`, `libSceSystemService`, `libSceVideoOut`, `libSceAgcDriver`, `libSceAudioOut`, `libScePad`, `libSceSaveData.native`).

### 4. PRX Compatibility

- **NID patching & export hygiene**: Keep `core/libs/nid/` ELF/PE/Mach-O patchers in parity, prevent duplicate patched NID collisions, and maintain 100% pass rate on `core/libs/tests/test_public_headers.py --audit-only`.
- **Patched-library loading & precedence**: Ensure consistent bundled-module vs host-PRX precedence across Linux (`DT_NEEDED` in `GuestModuleBuilder.cpp`) and Windows (`WindowsEntryStubBuilder.cpp`), including deferred module initialization (`DynamicLoader.cpp`) and `libSceLibcInternal` fallback behavior.
- **Windows / Linux / macOS parity**: Close platform-specific gaps in `libkernel` (equeue/kqueue, sockets, file locking, symlinks, process exec), `libSceVideoOut`, and `libSceAudioOut`.

### 5. Relinker Correctness

- **Analysis & relocation correctness** (`core/relinker/relinker/`): Address computed-jump discovery (`CodeInstructionCollector.cpp`), FS/GS base tracking (`GotAccessIndex.cpp`), multi-segment `RELR` tables (`RelrRelocations.cpp`), and syscall scanner edge cases (`SyscallScanner.cpp`).
- **Platform patchers** (`core/relinker/elfpatcher/`): Fix moved `PT_LOAD` and address-0 guest exports on Linux (`LinuxGuestModuleWriter.cpp`), absolute ELF symbols on Windows (`WindowsExportBuilder.cpp`), and harmonize main-module entry register contracts across Linux/Windows/macOS (`EntryStubBuilder.cpp`, `WindowsEntryStubBuilder.cpp`, `MacOsImage.cpp`).
- **Codegen lowering** (`core/relinker/codegen/`): Verify `--to-intel` guest-module trampolines on real workloads and close `--to-rosetta` wide-store / `MULX` fault-delivery gaps.

### 6. Shader Translation (`RDNA2` / `gfx1013` -> SPIR-V / Vulkan)

- **Close `gfx1013` reference gaps**: Implement and verify the `76` undecoded `gfx1013` base forms (`15` in `DS`, `61` in `SMEM`) in `core/shader/recompiler/RdnaDecoder/` and `Translation/`.
- **Burn down unsupported throws & format gaps**: Triage the `131` unsupported-throw sites (`RdnaDecoder`: 59, `Translation`: 25, `Optimization`: 20, `SpirvBackend`: 15) and extend the `159`-format mapping table (`103` sampled / `83` buffer / `90` host Vulkan in `TextureFormat.cpp`).
- **Hardware-verified semantics & Vulkan validation**: Measure unverified `gfx1013` behaviors (MUBUF-to-LDS, VCC-backed MIMG samplers, `buffer_atomic_csub`/`global_atomic_csub` without `glc`, `s_setkill`/`s_sethalt`) via [`HW_ORACLE.md`](HW_ORACLE.md) and require zero new `VUID-` validation errors on `VK_LAYER_KHRONOS_validation` (1.4.335+) for every AGC/shader change.

### 7. Runtime Stability

- **Threading & cancellation**: Close deferred/asynchronous cancellation gaps in `core/libs/prx/libkernel/Pthread/src/Thread.cpp` and `Cancel.hpp` (I/O and sleep cancellation points, cancel vs exit/detach races, reclaimed handle rejection).
- **Signals, exceptions & traps**: Harden guest fault delivery (`GuestFaultCopy`, Linux `PROT_NONE` read traps + `GuestWriteWatchReadTraps_nid_postfix`, Windows VEH/SEH and `GetWriteWatch` settle behavior).
- **Filesystem & path confinement**: Enforce strict `/app0`, `/data`, `/temp0`, and savedata path confinement across `libkernel`, `libc`, `libSceFios2`, and `libSceSaveData.native` on both Linux and Windows.

### 8. Test Coverage

- **Behavior over stub-existence**: Split tests that only exercise missing-resource/uninitialized error paths from tests that verify end-to-end runtime behavior, state transitions, and rollback on guest memory faults.
- **CI hygiene**: Keep every test under the 30 s CI budget (including cold lavapipe GPU tests), ensure all `tools/tests/test_*.py` scripts are registered (`check_test_registration.py`), and prevent silent test skips (`check_skips.py --require-tests`).
- **Regression tests**: Every bug fix and PRX slice adds targeted regression tests in `core/libs/tests/` or `core/libs/prx/<lib>/tests/cmake/<target>.cmake`.

### 9. Performance

- **Measurement-gated only**: Every `perf` change must provide `tools/trace_digest.py` before/after summaries from the same machine and scene (or script timings for `perf(tools|ci|build)`).
- **High-leverage targets**: Shader compilation/specialization latency (`PipelineJournal.cpp`, `ShaderDiskCache.cpp`, `APS5_DRAW_PIPELINE` / `DrawPipeline.cpp`), host-import vs copy thresholds on discrete NVIDIA/AMD GPUs (`GuestBufferMemory.cpp`), and `GuestCopyIn`/`GuestCopyOut` overhead on hot libc/kernel paths (`CONVENTIONS.md`).

### 10. Tooling and Documentation

- **Debt folding & fragment hygiene**: Fold or prune the `2,790` pending fragments in `docs/dev/debt/changes/` via `tools/debt_fold.py` once coordinated with upstream sync (PR #145) so debt queries stay fast and conflict-free.
- **Documentation accuracy**: Keep `README.md` fork progress tables, `docs/dev/ENVIRONMENT.md` (`env_reference.py --check`), and `docs/dev/roadmap.md` aligned with `origin/main` after major milestones.

## Top Next Actionable Work Items

The items below are concrete, scoped, non-overlapping with open PRs (**PR #145** upstream sync and **PR #154** red `main` CI fix), and ordered by priority:

1. **Fix `.github/workflows/web-tests.yml` duplicate `push:` key and `build.yml` lavapipe ICD unregister guard** *(Tier 1 — CI & Build Health)*
   - **Files**: `.github/workflows/web-tests.yml` (lines 15–32), `.github/workflows/build.yml` (lines 1028–1057).
   - **Action**: Merge the duplicate `push:` blocks in `web-tests.yml` into one valid trigger; gate `Unregister the lavapipe ICD` in `build.yml` on the registration step having succeeded (and check key existence before `Remove-ItemProperty`).
   - **Verification**: Run `actionlint` (with `shellcheck`), `python3 -I tools/check_conventions.py --base origin/main --head HEAD`, and `python3 -I tools/tests/test_workflow_security.py`.

2. **Fix `tools/tests/` subprocess isolation for `cpp_lexer.py` and case-insensitive `B.bin`/`b.bin` collision** *(Tier 1 — CI & Build Health)*
   - **Files**: `tools/tests/test_package_release.py` (around lines 2923–2932) and `tools/tests/` fixtures that copy standalone scripts without sibling `tools/cpp_lexer.py`.
   - **Action**: Copy `tools/cpp_lexer.py` (or pass `PYTHONPATH`) in isolated subprocess fixtures; guard or adapt the `B.bin`/`b.bin` fixture so ordering is tested without failing on case-insensitive filesystems (Windows/macOS).
   - **Verification**: Run affected `tools/tests/test_*.py` suites and `python3 -I tools/check_test_registration.py build`.

3. **Eliminate direct guest-pointer dereferences in `libkernel` (`23` findings) and gate `libkernel` with `--require-zero`** *(Tier 2 — Correctness Bugs)*
   - **Files**: `core/libs/prx/libkernel/` sources reported by `python3 -I tools/guest_pointer_audit.py libkernel --json`, plus `CMakeLists.txt` (guest pointer audit CTest registration).
   - **Action**: Replace raw guest pointer reads/writes with `GuestCopyIn_nid_no_patch` / `GuestCopyOut_nid_no_patch` (and `GuestWritable_nid_no_patch` preflights where partial writes would violate error semantics), add fault-path tests, and enable `--require-zero libkernel`.
   - **Verification**: `python3 -I tools/guest_pointer_audit.py --require-zero libkernel`, `core/libs/tests/test_public_headers.py --audit-only`, and targeted `ctest --test-dir build -R '^guest_kernel'`.

4. **Eliminate direct guest-pointer dereferences in `libSceAmpr` (`12` findings) and `libSceNpManager` (`11` findings)** *(Tier 2 — Correctness Bugs)*
   - **Files**: `core/libs/prx/libSceAmpr/`, `core/libs/prx/libSceNpManager/`.
   - **Action**: Audit and convert all flagged exports to checked guest copies with rollback/error-code tests.
   - **Verification**: `python3 -I tools/guest_pointer_audit.py --require-zero libSceAmpr libSceNpManager` and targeted CTests (`guest_ampr`, `libSceNpManager` suites).

5. **Close high-impact `libkernel` and `libSceSaveData.native` missing runtime behaviors** *(Tier 3 — Missing System Library Behavior)*
   - **Files**: `core/libs/prx/libkernel/` (`51` remaining stubs), `core/libs/prx/libSceSaveData.native/` (`61` remaining stubs, `4` silent stubs), and corresponding tests in `core/libs/prx/libkernel/tests/cmake/` and `core/libs/tests/`.
   - **Action**: Implement scoped slices (15–35 exports/PR) of title-imported exports with full guest-pointer safety, path confinement, and zero disguised stubs; update debt via `docs/dev/debt/changes/` fragments.
   - **Verification**: `tools/progress.py --module <lib>`, `tools/debt_fold.py --check`, `test_public_headers.py --audit-only`, and `< 30 s` behavior + fault-path CTests.

6. **Close `gfx1013` `DS` (`15` missing) and `SMEM` (`61` missing) decoder/translator gaps in scoped slices** *(Tier 6 — Shader Translation)*
   - **Files**: `core/shader/recompiler/RdnaDecoder/src/`, `core/shader/recompiler/Translation/src/`, `tools/gfx1013_isa_forms.txt`.
   - **Action**: Implement well-sourced `DS` and `SMEM` instruction forms citing exact AMD ISA / LLVM / Mesa references (throwing on any unverified edge case and recording in `docs/dev/debt/changes/`).
   - **Verification**: `python3 -I tools/progress.py --require-shader-source --json`, relinker/shader unit CTests, and Vulkan validation run (`ANYPS5_REQUIRE_VULKAN=1`, `ANYPS5_NO_SHADER_CACHE=1`, `VK_INSTANCE_LAYERS=VK_LAYER_KHRONOS_validation`, `VK_LOADER_DEBUG=layer`) with zero new `VUID-` errors.
