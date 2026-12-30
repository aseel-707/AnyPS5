# Performance

The main benchmark is God of War Ragnarök (`PPSA08330`) on Windows, from start to the Kratos menu. Unless a line says otherwise, numbers come from the owner's PC: i5-14400F, GTX 1660 SUPER 6 GB, 16 GB RAM until 2026-12-25 and 32 GB from 2026-12-26. Compare runs only when the build, settings, RAM and shader cache state match.

## Open

### 2026-12-29: a cold indirect dispatch that stays empty makes the CPU wait for the GPU in every menu frame
- Problem: `VulkanDevice::CheckColdIndirectArguments` (commit `3623d10af1c`) reads the arguments of a large indirect compute dispatch (32768 SPIR-V words or more) on the CPU while its pipeline is not built. In the menu the arguments stay empty, so the dispatch is skipped, the pipeline is never built and the wait returns in every frame.
- Fix: #322 (draft), `APS5_COLD_INDIRECT_PREBUILD=1`, off by default. An empty result starts building the pipeline in the background; later dispatches use the GPU indirect path without the CPU wait.
- Numbers (Claude, `da5465350b0` plus #322, one driver, only the switch differs, `experiment_runner.py --separate-warmup`, alternating runs, 8192 MiB import limit, 4608 MiB device-local budget, 99 to 169 shader misses per run, no crash). Median ms per flip:

| Flips | Off | On |
|---|---|---|
| 180-200 | 601.5, 547.1 | 600.4, 545.6 |
| 200-240 | 566.1, 504.1 | 464.5, 432.9 |
| 240-300 | 522.6, 489.5 | 436.7, 440.6 |
| 305-420 | 491.2, 499.6 | 428.3, 427.0 |

- One sampled run each: the check took 87.1 ms per flip on queue worker 0x0 with the switch off and 0.0 with it on.
- Not explained: with the switch on, single flips of 1.6 to 2.1 s appear at 181 to 193 (both runs) and at 288 and 294 (one run), so the mean of 180-200 is higher (792.2 and 716.9 against 656.8 and 583.5).
- Do not compare runs that share one shader cache folder: once any run has built this pipeline, `pipelines.journal` keeps it and every later run is faster, with or without the switch. The pre-sync driver has the same wait: without the old journal it gave 504 ms per flip against 408 and 436 with it (one run against two), so most of the "slowdown after the Dec 25 sync" was a cache difference.
- Not measured: other scenes, long runs, other GPUs.
- Status: #322 draft; merging it and making it the default are the owner's call.

### 2026-12-27: every shadow map flush allocates and frees a 576 MiB save buffer
- Problem: the draw committer stalls 144 to 164 ms once per flip in `GuestBuffer.UploadGpuWait`, mostly in `vkFreeMemory` in CPU samples of a build from before #344. A trace of `main` shows 6 buffer allocations and 6 frees, 3456 MiB each way, over 6 flips.
- Cause: `StorageTexture::prepareStoredSave` makes a new host buffer as large as the whole image for each write-back that has an observer (the storage mirror of a depth plane), although a flush stores only a small part of it.
- Fix: draft `claude/compact-write-back-saves` sizes the buffer for the stored ranges and the saved units. It is behind `APS5_COMPACT_WRITE_BACK_SAVES`, off by default. #252 changes how long the same buffer is kept, not how large it is.
- Numbers (one run, switch turned on and off every 15 s from flip 185 to 480): mean 1687 ms per flip off, 1433 ms on. On was faster than the neighbouring off phases in 14 of 14 phases, by 252 ms on average (standard error 32 ms). A second run with 60 s phases and a screenshot every 4 flips had only 3 comparisons: 122 ms faster (standard error 53 ms).
- Trace of flips 250 to 255, one separate run each: buffer allocations 3456.0 MiB on `main`, 42.7 MiB with the switch on; `GuestBuffer.UploadGpuWait` 157 ms per flip and 27 ms. The frame p50 was still 1148 ms on `main` and 1261 ms with the switch on, so separate runs do not show the gain.
- Picture: 73 shots rated without knowing the switch state. Heavy corruption in 5 of 38 with it off and 5 of 34 with it on (one shot at a phase change left out). The corruption is also on plain `main`.
- With an 8 GB host-import limit the gain is gone (2026-12-28, one run, 15 s phases, flips 185 to 780): 510.7 ms per flip off, 517.3 ms on; on was 10.9 ms slower than its neighbouring off phases (standard error 9.0 ms, 9 phases). The numbers above were measured with 5120 MiB, where refused imports crowd the video memory.
- Status: draft, off by default. No measured speed reason to turn it on at 8 GB.
- Do not change: every stored range must still reach the observer; only the buffer's layout changes.
- Do not set `APS5_TRACE_HOST_MEMORY` in timed runs: a run with it took 5.6 to 6.1 s per flip.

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
- Cause of the slow menu: an import over the limit is refused, and the data is kept as a heap mirror in video memory instead. The limit came from the test tools, not from the driver, whose own default is higher on this PC.
- Fix: `tools/experiment_runner.py` and `tools/bad_draw_finder.py` now set 8192. The driver default is unchanged; #349 (draft) works on that.
- Numbers (Opus, 2026-12-28, driver `f2f85786de15`, 4608 MiB device-local budget, 24576 MiB guard, warm cache, `APS5_TRACE_MEMORY_BUDGET=1`, one run each in the order 5, 6, 8, 8, 6, 5 GB, flip 305, no crash):

| Limit | ms per flip 200-240 | ms per flip 240-300 | Peak private MiB | Refused imports | Heap mirrors in video memory, mean MiB |
|---|---|---|---|---|---|
| 5 GB | 1116.0, 1570.8 | 1121.3, 1316.4 | 18112, 18309 | 607521, 875180 | 631, 807 |
| 6 GB | 491.6, 521.5 | 478.0, 521.5 | 15968, 16137 | none logged | 16, 16 |
| 8 GB | 491.6, 501.8 | 477.2, 493.0 | 16824, 16432 | none logged | 16, 16 |

- Do not compare runs at 5120 with runs at 8192. The speed results of #355, #362 and #371 were measured at 5120 and need new runs.
- Not measured: gameplay after the menu, a 16 GB PC, and `bad_draw_finder.py` replays at 8192.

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

### 2026-12-28: turning off the host check of cold indirect dispatches
- Idea: `VulkanDevice::CheckColdIndirectArguments` was 15.8% of the samples of queue worker 0x0, all waiting for the GPU. `APS5_COLD_INDIRECT_CHECK_WORDS=1000000000` turns the check off without a code change.
- Numbers (Opus, driver `f2f85786de15`, 8192 MiB import limit, 4608 MiB device-local budget, flips 240 to 400): check off 411.5 ms per flip; normal 438.2 and 418.4. The two normal runs differ by about 20 ms, so no gain is shown.
- A second run with the check off stopped at flip 59 with a loading crash (`Wad Loading Thread`, `game.exe+0x4ab1ec`, write of 0x0). The same crash happened once on 2026-12-27 without this setting.
- No code was changed, no PR.
- Status: superseded by the 2026-12-29 entry on cold indirect dispatches under Open (#322). These runs shared one cache folder, so the pipeline built by a check-off run could also speed up the later normal run (418.4). With separate caches the wait costs about 68 ms per flip. The loading crash is not explained by this.

### 2026-12-26: hoisting `chunkAt` and gating memo-hit counters in `GuestMemory.cpp`
- Gain under 5%, and the one pair measured showed no improvement because of heap-mirror noise. Rejected by Gemini, no PR (comment 8093155627).

### before 2026-12-22: skipping `FlushDepthPlanes` for host-backed BDA resources
- Numbers (pre-sync, from the owner's task in comment 7936047426): baseline 0.78 FPS. Skipping the 576 MiB depth resource gave 0.84 FPS; skipping both large depth resources gave 1.10 to 1.14 FPS.
- Why rejected: the picture was wrong, with thin diagonal white lines in an X, a green or yellow tint in Kratos's beard and wrong shoulder fur colours. All five depth regression tests passed and Vulkan validation was clean, so tests alone do not prove a depth change correct.
- Do not repeat it.

## Historical baseline (before the 2026-12-21 sync)

From the owner's task (comment 7936047426). These numbers predate both upstream syncs and are kept for context only: about 0.775 to 0.80 FPS, frame p50 1,250 to 1,290 ms, GPU busy about 575 to 642 ms per frame, process CPU about 2,400 to 2,600 ms per frame, storage writeback 64.3 ms and 940 MiB per frame, `Graphics.Draw` 789 to 856 ms, `Resources.Complete` 445 to 499 ms.
