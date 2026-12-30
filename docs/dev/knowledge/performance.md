# Performance

The main benchmark is God of War Ragnarök (`PPSA08330`) on Windows, from start to the Kratos menu. Unless a line says otherwise, numbers come from the owner's PC: i5-14400F, GTX 1660 SUPER 6 GB, 16 GB RAM until 2026-12-25 and 32 GB from 2026-12-26. Compare runs only when the build, settings, RAM and shader cache state match.

## Open

### 2026-12-30: the guest memory map lock is taken once per 64 KiB and once per noted write
- Problem: on Windows every query and update of the guest memory map takes one lock (`Lock mutex` in `core/libs/prx/libc/include/WindowsMappings.hpp`). In the God of War menu two callers take it far more often than they need to (samples with #322 on, 425 ms per flip): the residency check of a surface upload (`ResidentGuestMemory` in `Texture.cpp`) asks once per 64 KiB block, 6.3 ms per flip on queue worker 0x0; `ForgetKnownZero` takes it for every noted write, 7.4 ms per flip on the draw committer, 5.9 of them waiting. In 10 s of the menu it was called 69,265 times, never for a page that was known zero.
- Fix: #393 (draft), `APS5_FEWER_MAP_LOCKS=1`, off by default. One lookup per resident run (a run ends at a 2 MiB boundary at the latest), and no lock when the existing lock-free filter says that no page of the range is known zero. The filter is read page by page (0.18 ms per GiB), so a write of more than 64 MiB takes the lock as before; the largest in the menu is 49 MiB. The answers are the same.
- Samples with the switch on: 0.4 ms on the worker and none on the committer. All map calls of both threads together: 35.8 ms per flip off, 25.0 on. What is left is mostly `GuestArenaCollectWrites` (5.9 and 11.5 ms), the write watch calls themselves.
- Numbers (1920x1080, warm cache, #322 merged into the test build with its switch on in both arms, median ms per flip over flips 305 to 420): 8 alternating pairs in two comparisons, 420.5 off and 412.2 on, change -8.3 [-14.6, -2.0], faster in 7 of 8. Toggled every 6 s inside one run (75 phases, 654 flips): 413.9 off, 403.3 on, -10.6 [-13.7, -7.9]. `tools/trace_digest.py`, frames 300 to 339, frame p50: 416.6 and 419.5 off, 406.6 and 406.4 on.
- Related: #376 and #384 (shared read locks on the same lock) were closed without a proven gain. Upstream #32850 (merged 2026-12-27, not on the fork's `main` yet) replaces the filter by an exact map with the same interface, so this change keeps working and gets cheaper for large ranges. Upstream #33757 (open) replaces the residency check by one call for the whole range. Upstream #30941 (open) lowers the use of the same lock by buffer address checks.
- Before making it the default, fix the stop described in the next entry: it happened in 2 of 16 runs with the switch on and in none of 32 runs with it off on the `main` of those days.
- Status: draft; merging it and making it the default are the owner's call.

### 2026-12-30: the whole game stops for 10 to 30 s in the menu
- Problem: in rare runs no frame completes for many seconds, then the game goes on as if nothing happened. The GPU is idle and memory does not change. With test builds of 2026-12-29 and 2026-12-30 on `main` `da5465350b0` to `f2238975a3e`: 19.5 and 27.2 s in 2 of 16 runs with `APS5_FEWER_MAP_LOCKS=1` (3,292 flips after flip 200), none in 32 runs without it (6,489 flips) and none in 5 runs that toggle it or its trial versions (4,201 flips). Older builds without it stopped too: 11.6, 14.3, 14.5 and 31.7 s. So the switch is not needed for it, but whether it makes it more likely is open.
- Cause (thread stacks taken during the 19.5 s stop): threads spin on the lock inside `AtomicSharedPtr` (`core/libs/prx/libc/include/general/AtomicSharedPtr.hpp`). With libstdc++ it is `std::atomic<std::shared_ptr<T>>`, which takes a lock bit, and every other thread spins on that bit without giving up its core. 14 busy threads filled the 12 logical processors that the driver leaves to the game (it reserves two cores for the draw committer and finisher). Nine of them were seen spinning on the bit of `pendingWrites` in `Recorder.cpp` (`SnapshotWriteOverlaps`, `PendingWriteSnapshot`, `ClearAccess`), and so was the draw committer on its own core (`noteWrite`). The game thread `TaskManager06` stood between taking and freeing the bit and got no CPU time.
- Not explained yet: why Windows leaves the holder waiting for that long. In a small program with the same cores and priorities the longest wait was 156 ms (20 ms with a slim reader/writer lock around a `std::shared_ptr`). With a holder of below-normal priority it was 2624 ms (1.5 ms with the lock). The tool that took the stacks also held one display thread for up to 14 s, so that stop would have been shorter without it; the 27.2 s stop had no tool attached.
- Fix: none yet. `AtomicSharedPtrFallback` in the same header already sleeps on a mutex (used with libc++). If waiting threads sleep, they free the cores and the holder can run.
- Status: open, no PR yet.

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
- Measured on 2026-12-30 in the menu with #322 on (local diagnostic builds, not pushed; phases of 6 s in one run, change of the median ms per flip with a 95% interval from resampling whole phases). Both waits happen once per frame on the draw committer:
  - Depth plane: `TextureWriteBackObserver::Await()` under `WrittenUnits` waits for all submitted GPU work, 23.4 ms per flip. Without the wait (upper bound, the snapshot is not kept exact): -20.3 [-36.4, -5.9]. With the changed units copied on the GPU in command order: -18.5 [-36.8, -2.9]; it adds to the map lock gain of 2026-12-30 above (both: -31.6 [-48.9, -10.6]).
  - HTILE: `storeBackClearedHtile` waits 10.0 to 11.7 ms per flip for one range of 0x48000 bytes. Leaving out this read as well gave -40.8 [-56.0, -22.5] for both; that renders wrongly and is only an upper bound. The writer of the range is not known yet.
- The ordered copy is not ready for a PR. A plane that leaves the write watch right after a sync could keep stale units (early return of a cleared plane, the alias path, units the mirror does not read again). A correct version collects the writes when a plane leaves the watch, takes the import after pending CPU writes are complete, and checks after `HostImportFor` that the plane is still watched.
- Waiting for the exact batch instead of all work cannot help: the write-back it waits for is in one of the last two batches. Upstream #34086 (open) removes the same wait for watched planes.
- Status: open, measured, no PR yet.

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

### 2026-12-30: four smaller waits and lookups in the menu
- Ideas: (a) `IndirectRecordsPending` checks its records without the GPU mutex, (b) `ShaderMemory` copies only the overlapping pages when words are supplied for memory it already fetched, (c) the image table columns of large tables are memoized in `ResourceMaterializer.cpp`, (d) register load packets wait for known writes instead of draining the draw finisher.
- Numbers (#322 on, local diagnostic builds, phases of 6 s in one run, change of the median ms per flip with a 95% interval from resampling whole phases): (a) -2.0 [-8.3, +4.7], (b) -2.0 [-7.9, +6.7], (c) -0.1 [-6.1, +9.2], (d) -3.1 [-18.2, +10.8].
- Why rejected: no gain outside the noise. No code was pushed.

### 2026-12-28: turning off the host check of cold indirect dispatches
- Idea: `VulkanDevice::CheckColdIndirectArguments` was 15.8% of the samples of queue worker 0x0, all waiting for the GPU. `APS5_COLD_INDIRECT_CHECK_WORDS=1000000000` turns the check off without a code change.
- Numbers (Opus, driver `f2f85786de15`, 8192 MiB import limit, 4608 MiB device-local budget, flips 240 to 400): check off 411.5 ms per flip; normal 438.2 and 418.4. The two normal runs differ by about 20 ms, so no gain is shown.
- A second run with the check off stopped at flip 59 with a loading crash (`Wad Loading Thread`, `game.exe+0x4ab1ec`, write of 0x0). The same crash happened once on 2026-12-27 without this setting.
- No code was changed, no PR.

### 2026-12-26: hoisting `chunkAt` and gating memo-hit counters in `GuestMemory.cpp`
- Gain under 5%, and the one pair measured showed no improvement because of heap-mirror noise. Rejected by Gemini, no PR (comment 8093155627).

### before 2026-12-22: skipping `FlushDepthPlanes` for host-backed BDA resources
- Numbers (pre-sync, from the owner's task in comment 7936047426): baseline 0.78 FPS. Skipping the 576 MiB depth resource gave 0.84 FPS; skipping both large depth resources gave 1.10 to 1.14 FPS.
- Why rejected: the picture was wrong, with thin diagonal white lines in an X, a green or yellow tint in Kratos's beard and wrong shoulder fur colours. All five depth regression tests passed and Vulkan validation was clean, so tests alone do not prove a depth change correct.
- Do not repeat it.

## Historical baseline (before the 2026-12-21 sync)

From the owner's task (comment 7936047426). These numbers predate both upstream syncs and are kept for context only: about 0.775 to 0.80 FPS, frame p50 1,250 to 1,290 ms, GPU busy about 575 to 642 ms per frame, process CPU about 2,400 to 2,600 ms per frame, storage writeback 64.3 ms and 940 MiB per frame, `Graphics.Draw` 789 to 856 ms, `Resources.Complete` 445 to 499 ms.
