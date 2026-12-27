# Performance

The main benchmark is God of War Ragnarök (`PPSA08330`) on Windows, from start to the Kratos menu. Unless a line says otherwise, numbers come from the owner's PC: i5-14400F, GTX 1660 SUPER 6 GB, 16 GB RAM until 2026-12-25 and 32 GB from 2026-12-26. Compare runs only when the build, settings, RAM and shader cache state match.

## Open

### 2026-12-27: sampled texture eviction thrashing at the 4608 MiB device-local budget
- Problem: on `main` with `APS5_DEVICE_LOCAL_BUDGET_MIB=4608`, God of War Ragnarök (`PPSA08330`, menu, GTX 1660 SUPER 6 GB) has a fast state (1.1 to 1.2 s/flip, ~5 MiB/flip released) and a slow state (1.9 to 2.0 s/flip, 250 to 390 MiB/flip released; rank correlation 0.85 across 10 runs, CPU samples show 30.3% of the draw committer in `Texture::Texture` under `resolveImageTables` and 4.7% in `ReleaseTextureCaches`).
- Cause: `ReleaseTextureCaches` (`ShaderResources.cpp`) evicted sampled textures from the back of the LRU list without checking `CachedTexture::present`, whereas storage images in the same function protected entries used in the current or previous present (`lastPresent`). When device-local heap 0 hit 4608 MiB, `Context::DeviceMemoryType` reclaimed active sampled textures every flip. However, a pure-ON trace run showed that protecting sampled textures alone does not prevent entering the 4608 MiB slow state: when the active working set still exceeds 4608 MiB, pressure shifts to the storage image cache (`active storage image cache budget` collapses from 2304 MiB to 842–891 MiB, `cached storage images` drops to 0 MiB, `storage_image_write_back` rises from 264.9 to 1196.5 MiB/present, `detile_upload` rises from 235.0 to 1313.2 MiB/present, and `GPU busy` rises from 250.2 to 547.5 ms/present as storage textures spill to host memory).
- Fix: runtime switch `APS5_SAMPLED_KEEP_RECENT` (off by default, toggleable via `APS5_AB`) skips sampled textures used in the current or previous present during soft budget reclaims (`Context::DeviceMemoryType`, `force = false`), evicting older sampled textures first and then older storage images, while keeping real out-of-memory recovery (`BufferPool::allocateMemoryWithReuse`, `force = true`) able to evict recent sampled textures.
- PRs: draft PR on `perf/keep-active-sampled-textures` (topic issue #364).
- Numbers (Gemini, GTX 1660 SUPER 6 GB, Windows, warm cache, 4608 MiB budget, 24576 MiB guard, commit `5c9a5c8ef07`):
  - In-run A/B (`keep-recent-ab1-a-1-1227-224438`, `APS5_AB=15:APS5_SAMPLED_KEEP_RECENT`, `APS5_AB_START=185`, `APS5_AB_SETTLE=3`, flip 480, entered slow state at flip 275): `ab_split.py` A (off) 1877.61 ms vs B (on) 1656.66 ms, B-A `-220.95 ms (-11.8%)`, B vs neighbouring A `-218.79 ± 35.03 ms` (`SD 135.68, n=15`); B beat both neighbouring A phases in 11 of 11 slow-state phases. Texture cache releases dropped 9.5x from `243.76 MiB/flip` (A: 35,101 MiB, 47,626 entries) to `25.59 MiB/flip` (B: 3,864 MiB, 4,080 entries, 201,288 recent kept; 83.20 MiB/flip overall). Peak private 19754 MiB (headroom 4822 MiB), `game_ded` max 5006 MiB (p50 4308 MiB), `game_shared` max 7363 MiB. Screenshots (`screenshot_metrics.py`): 1/12 heavy particle corruption off vs 1/11 on (pre-existing on `main`), no new artifacts.
  - Pure-ON trace (`keep-recent-trace-on-a-1-1227-225813`, `APS5_SAMPLED_KEEP_RECENT=1`, `APS5_TRACE_FRAMES=250:6`, `APS5_PROFILE_GPU=1`, flip 305): 180-200 `2251.2`, 200-240 `1905.8`, 240-300 `1917.8 ms/flip`, trace p50 `2008.6 ms` (vs `main` fast trace `1148.1 ms`), texture cache releases `13.16 MiB/flip` (4,015 MiB total including 60 forced OOM recoveries totaling 2,160 MiB), peak private 18556 MiB (headroom 6020 MiB), `game_ded` max 4766 MiB (p50 3682 MiB).
- Status: draft (off by default); proven to reduce slow-state frame time by ~219 ms (-11.8%) and sampled eviction 9.5x, but does not by itself eliminate the 4608 MiB slow state when storage images spill to host memory.
- Do not change: real out-of-memory recovery (`BufferPool::allocateMemoryWithReuse`, `force = true`) must remain able to evict recent sampled textures; in `keep-recent-trace-on` it recovered 60 real OOMs without crashing.

### 2026-12-26: menu frames 180 to 240 take 2 to 3 s on main after the Dec 25 sync
- Problem: on `main` (`f4c4aef40f4`) plus draft #341, frames 180 to 240 take 1.9 to 3.9 s, then settle near 1.1 to 1.2 s from frame 240.
- Cause: the heap-mirror working set grows to about 800 MiB. Each 16 MiB slab the device refuses makes `shrinkHeapMirrorBudget()` cut `heapMirrorMemoryLimit` by 256 MiB, which brings evict and rebuild bursts and copies over 64 MiB. This code came from upstream with the Dec 25 sync (#336); Sonnet checked that commits `1743177ae4a` and `89e32920720` are on `main` and not in `1d4bc90530c` (comment 8093707739). Not caused by shader compilation: three of the runs had no shader misses.
- Fix: #344 (draft) cuts the budget by 32 MiB instead and skips set lookups for mirrors with more than two owners.
- Numbers (Gemini, comment 8093155627, 3 alternating pairs, 1920x1080, device-local budget 4608 MiB, warm cache): frames 200 to 240 median 2376.2 ms without, 1297.1 ms with. Frames 180 to 200 median 2266.8 ms to 1646.2 ms. Frames 240 to 300 median 1227.6 ms to 1150.1 ms. Budget lowers per run 14 to 2. Peak private memory unchanged (18334 to 18538 MiB). The third run without #344 is an outlier.
- Status: #344 draft, waiting for CI, a GPU test of `agc_driver_resident_heap_mirror*`, and the owner.
- Do not change: the mirror budget may still shrink on a refusal; only the step size changes.
- Unverified: why `main` at about 3 s per frame in these runs compares with about 0.5 s in the 2026-12-22 runs. Settings, RAM and build differ.

### 2026-12-26: about 6 million heap-run refreshes every 10 s after the menu settles
- Problem: even with no rebuilds or evictions, `refreshHeapRuns` runs 5.6 to 6.0 million times per 10 s (Gemini, comment 8095131954). In menu samples, `refreshHeapRuns` was 15.22% of draw committer samples, 71.2% of them from `GuestBufferMemory::takeSpace()` (#343 body).
- Fix: #343 (draft) skips the refresh and block compare when the address space is already reused in the same epoch and proof.
- Status: draft; meant to land after #344.

### 2026-12-26: host-import budget refusals
- Problem: `APS5_HOST_IMPORT_MIB=5120` was set in the test runs and stayed full (5120 of 5120 MiB) while Windows reported about 15.5 GB for host heap 1. Runs logged 633,807 to 1,008,030 refused imports and 615k to 844k remembered refusals (comment 8095131954).
- Fix: none yet. Raising the default would use more RAM, so it must be checked against the memory guard.
- Status: open, owner's call on whether to work on it next.

### 2026-12-25: render thread waits on GPU depth writes (about 300 ms per frame)
- Problem: the draw committer thread spends about 26% of its time (about 300 ms of a 1180 ms frame) waiting for depth writes.
- Cause (code reading, comment 8068941993): two paths. `storeBackClearedHtile` reads the HTILE words back through `GuestMemory::Read`, which waits on the GPU when none of the three fast paths match. `DepthSurface::SyncFromMemory` through `WrittenUnits` calls `GuestMemory::FlushGpuWrites` on the whole plane when write collection is refused. Upstream's Dec 25 Hi-Z patch fix (`9f02de2981e`) matches only one exact shader form and does not cover God of War.
- Status: open, analysis only, no PR yet. Unverified in the game.

### 2026-12-25: compute shader `0x10527b8200`
- Was about 289 ms of GPU time per frame in two dispatches before the Dec 25 sync (comment 8059918038). On `main` after the sync it is 10.2 to 12.0 ms per frame (comment 8093155627).
- The shader runs through the two-lanes-per-invocation fallback; the reason and the SPIR-V cost breakdown are in comment 8073391502. Drafts #337, #338 and #339 target this shader.
- Status: the big cost is gone on `main`; the three drafts are not measured on the current `main`.

## Measured settings

### 2026-12-25: device-local budget
- `APS5_DEVICE_LOCAL_BUDGET_MIB`: median frame time from flip 185, alternating runs: 3072 MiB crashed once and gave 1838 ms once; 4608 MiB gave 1180 and 1176 ms; 5376 MiB gave 1125 and 1120 ms (comment 8059918038, 16 GB PC).
- At 3072 MiB, `Resources.Complete.Images` took 832 ms per frame against 22 ms at 4608 MiB, because the driver keeps evicting and rebuilding images.
- This is a setting, not a code change. Use 4608 MiB on the 6 GB card for comparable runs.

## Merged

### 2026-12-22: depth writeback marks only the units under a draw's scissor
- Problem: every depth-writing draw marked the whole depth plane changed, so later reads copied 64 KiB units the draw could not touch.
- Fix: a draw marks the units its scissor reaches, rounded outwards. Clears, copies into the depth image, guest writes, unmaps, pending copies, multiple viewports, layered or multisampled draws and overlapping surfaces still mark the whole plane.
- PRs: #248 (merged as `1ca5651a5d0` after the owner's game test, which reached flip 195 with a clean picture).
- Numbers: Windows CI 7,673 tests, 0 failed. No speed number was measured.
- Do not change: keep the whole-plane fallbacks above. No flush, barrier or wait may be skipped.

### 2026-12-22: upstream ports and staging reuse
- PRs: #247 (merged `1d4bc90`) combined #239 (Resources.Complete stage attribution and small staging-shadow reuse), #243 (DirectMemory pin waits and shared mappings), #245 (persistent APR handles and overlapped batch reads) and #246 (sampled-digest memo). #244 (NpTrophy) merged alone.
- Numbers: Windows 7,672 passed, 0 failed.
- Do not change: a device buffer must never take a staging-shadow slab slot (a CodeRabbit Major on #247, fixed with the test `DeviceBufferSkipsStagingShadowSlabSlots`).

## Rejected

### 2026-12-26: hoisting `chunkAt` and gating memo-hit counters in `GuestMemory.cpp`
- Gain under 5%, and the one pair measured showed no improvement because of heap-mirror noise. Rejected by Gemini, no PR (comment 8093155627).

### before 2026-12-22: skipping `FlushDepthPlanes` for host-backed BDA resources
- Numbers (pre-sync, from the owner's task in comment 7936047426): baseline 0.78 FPS. Skipping the 576 MiB depth resource gave 0.84 FPS; skipping both large depth resources gave 1.10 to 1.14 FPS.
- Why rejected: the picture was wrong, with thin diagonal white lines in an X, a green or yellow tint in Kratos's beard and wrong shoulder fur colours. All five depth regression tests passed and Vulkan validation was clean, so tests alone do not prove a depth change correct.
- Do not repeat it.

## Historical baseline (before the 2026-12-21 sync)

From the owner's task (comment 7936047426). These numbers predate both upstream syncs and are kept for context only: about 0.775 to 0.80 FPS, frame p50 1,250 to 1,290 ms, GPU busy about 575 to 642 ms per frame, process CPU about 2,400 to 2,600 ms per frame, storage writeback 64.3 ms and 940 MiB per frame, `Graphics.Draw` 789 to 856 ms, `Resources.Complete` 445 to 499 ms.
