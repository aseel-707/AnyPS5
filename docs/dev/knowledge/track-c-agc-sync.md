# Track C: AGC Cross-Queue Synchronization & Heap-Run Triage & CI Stress-Test Specification

> **Status: static audit — unverified unless a source commit, PR, or run ID is cited.** This report was written from static code inspection; proposed designs, edge cases, diffs, and test matrices below were **not** verified by running code, builds, or tests in this PR. Copied from local PC audit notes so cloud agents can read it (original target HEAD was `be4eef926e`; check current `main` before editing code).

- **Target repo**: `aseel-707/AnyPS5` (static audit at `main` HEAD `be4eef926e`)
- **Scope**: PRs `#340`, `#341`, `#342`, `#343` and `tools/frame_replay_*.py`
- **Execution policy**: Static code inspection and authoring only. All build, CTest, Vulkan validation, and frame-replay commands below are **for CI / off-machine execution only**.

---

## 1. Executive Summary & Triage Verdict

All triage findings, race proofs, replacement designs, and #343 soundness claims below are from static inspection (**unverified** by running the proposed code or stress tests).

| PR | Title / Topic | Current State | Triage Verdict | Blocking Defect / Critical Interaction |
|---|---|---|---|---|
| **#340** | `fix(agc): reject stale label memory when another queue has an unlanded store` (Hole A) | Draft | **Needs follow-up fixes before merge** | (1) **`heldAtSubmit` bypass**: `noteHeldAtSubmit()` (`Submission.cpp:1430`) reads raw guest memory without calling `OwnStoreRejects`, so `WaitMemory.cpp:371` bypasses #340 whenever the producer retired before its GPU label landed. (2) **Hole A2 (`DrawPipeline::Queue0()` blindness)**: Queue 0 pipelined labels sit in `DrawPipeline::Queue0()` / `DrawFinisher` before reaching `Recorder::labels`. (3) **`overwritten` & `wideLabels` gaps** in `Recorder::unlandedOwnLabel` (`Recorder.cpp:2042-2055`). |
| **#341** | `fix(agc): keep a wait open while another queue still has to store its label` (Hole B) | Draft (Rev 2 `fc7040338bd` **withdrawn**) | **Replace with lock-free per-write execution watermark** | Rev 1 (`669d368c101`) blocked valid waits when a store had already landed in a still-busy submission (`unfinishedWrites` drops only at full submission retirement). Rev 2 (`fc7040338bd`) introduced a **correctness regression** (`latestStoresSatisfy` accepts frame `N-1` stores while frame `N`'s reset is pending) and a **+343 to +689 ms/flip (+22.5%–46.1%) slowdown** from `heldBehind` stalls and `labelStoresMutex` contention. |
| **#342** | `fix(agc): erase later cross-queue held waits on indirect buffer expansion` | Draft (depends on #341) | **Rebase onto unified #341 fix + close 3 edge cases** | (1) **Already-executing consumer**: `refreshIndirectSegment()` erases from `otherWorker.pending`, missing a later submission already popped onto another worker's stack (`QueueWorker.cpp:353`). (2) **REWIND-tail `received` inversion**: `executeRewindTail()` assigns a fresh `++eventSerial` (`Submission.cpp:1029`), making `later.received > submission.received` false for consumers submitted before the tail released. (3) Misses non-`0x37`/`0x49` label resets (`0x50` DMA, `0x40` `COPY_DATA`, `0x83`). |
| **#343** | `perf(agc): skip heap run refreshes on epoch-reused address space` | Draft (-7.1% to -10.1% median frame time in GoWR menu) | **Soundness hole found — requires overlap guard before merge** | On the `DrawPipeline` committer thread (`proofThread == true`, `DrawPipeline.cpp:626`), draws (`isDraw == true`, `DrawPipeline.cpp:729`) that write a **tiled `StorageTexture`, resident color target, or mirror-backed BDA/descriptor range** do **not** bump `GuestMemory::ProofSerial()`. Skipping `refreshHeapRuns(*space, blocks)` when `reuse == true` (`GuestBufferMemory.cpp:7636-7655`) skips `syncHeapRange()` (`GuestBufferMemory.cpp:4301-4323`), dropping both `StorageTexture::MirrorPublishScope` (`mirrorPublishes`) and `recorder->PendingWriteOverlaps()` syncs, causing stale heap-mirror reads on consecutive draws in the same `CollectEpoch`. |

**Recommended merge order**:
1. Land unified **#340 + #341 + #342** cross-queue label synchronization (either as a coordinated stack: #340 with `noteHeldAtSubmit` + Hole A2 fix -> #341 lock-free `writeId` design -> #342 with executing-submission + REWIND-tail fix, or clean paired PRs with zero gap between Stages 1–3).
2. Land **#343** with the `StorageTexture` / `Recorder::PendingWrite` heap-run overlap guard (preserving the ~95% epoch-reuse speedup whenever draws write outside `heapRuns`) and the `DrawPipeline` committer-thread regression test.

---

## 2. AGC Cross-Queue Label & Wait Architecture (Code Reference)

A label write travels through **five distinct state layers** before landing in guest memory, while a `WAIT_REG_MEM` (`0x3c`) / `WAIT_REG_MEM_64` (`0x93`) checks them across **four mutex domains**:

```mermaid
flowchart LR
    S["1. Submit / Indirect Expand<br/>Driver::mutex<br/>Submission::labelWrites<br/>QueueWorker::unfinishedWrites<br/>Submission::heldAtSubmit"] --> P["2. Queue 0 DrawPipeline / DrawFinisher<br/>DrawPipeline::mutex<br/>enqueueLabelPacket()"]
    P --> D["3. Worker-Local DeferredLabels<br/>thread_local + Recorder::queuedLabels<br/>(labelTableMutex)"]
    S -->|"Async queues 0x20..0x58"| D
    D --> R["4. Recorder Pending Label Table<br/>GuestMemory::GpuMutex + labelTableMutex<br/>Recorder::labels & wideLabels"]
    R --> H["5. Executed Store History & Guest RAM<br/>Driver::labelStoresMutex<br/>labelStores[addr][4], labelTakes<br/>Vulkan GPU / finish() store"]
```

### 2.1 Key Code Locations on `main` (`be4eef926e`)

| Mechanism | File & Lines | Lock Held | Role |
|---|---|---|---|
| Submit-time `heldAtSubmit` & `labelWrites` scan | `core/libs/prx/libSceAgcDriver/Execution/src/Driver/Queues/Submission.cpp:1406-1431` (`Driver::noteHeldAtSubmit`) | `Driver::mutex` | Scans `0x49`/`0x37` writes into `submission.labelWrites`; marks `0x3c`/`0x93` in `submission.heldAtSubmit` if guest memory currently satisfies the wait and no same-queue `unfinishedWrites` overlaps. |
| Enqueue into `QueueWorker::unfinishedWrites` | `Submission.cpp:1372-1404` (`Driver::enqueue`) | `Driver::mutex` | Increments `worker.unfinishedWrites[dword]` for each entry in `submission.labelWrites`. |
| Indirect buffer re-read & `heldAtSubmit` invalidation | `Submission.cpp:432-532` (`Driver::refreshIndirectSegment`) | `Driver::mutex` (lines 519-527) | Re-reads modified indirect buffer at execution; adds new label writes to `worker.unfinishedWrites`; currently erases `heldAtSubmit` only in `submission` (`cursor >= after`) and `worker.pending` of `submission.queue`. |
| REWIND tail acceptance | `Submission.cpp:959-1051` (`Driver::executeRewindTail`) | `Driver::mutex` (lines 1023-1044) | Copies released tail, calls `reserveOutputs(tail)` (which calls `noteHeldAtSubmit`), and assigns a **new** `tail.received = ++eventSerial`. |
| Retirement of `unfinishedWrites` (normal vs deferred) | `QueueWorker.cpp:74-86` (`deferCompletion`), `QueueWorker.cpp:126-151` (`completeSubmission`), `QueueWorker.cpp:417-432` (`Driver::run`) | `Driver::mutex` | Decrements `unfinishedWrites` only when the **entire submission** retires (on Queue 0, deferred until `DrawPipeline::Queue0()` finishes the `Completion` item). |
| Queue 0 pipelined wait fast-path | `PacketExecution.cpp:365-384` (`Driver::execute`) | None (`DrawPipeline::Queue0()` internal lock) | Checks `DrawPipeline::Queue0().PendingLabel()`, then `Pm4::WaitSatisfiedUnchecked() && !OwnStoreRejects()`. |
| Full `WAIT_REG_MEM` evaluation | `WaitMemory.cpp:162-167` (`OwnStoreRejects`), `WaitMemory.cpp:297-640` (`Driver::waitMemory`) | Unlocked -> `labelTableMutex` -> `GpuMutex` | Evaluates in order: (1) `memorySatisfied()`, (2) `if (heldAtSubmit) return;`, (3) `storedSince()`, (4) `Recorder::LookupLabel()`, (5) polling loop. |
| Recorder unlanded label check | `Graphics/src/Recorder.cpp:2036-2055` (`UnlandedOwnLabel` / `unlandedOwnLabel`) | `Recorder::labelTableMutex` | Composes unlanded `labels` and `queuedLabels` entries matching `entry->queue == queue && !entry->overwritten`. |
| Recorder pending label lookup & late trust | `Graphics/src/Recorder.cpp:626-631` (`LateTrustEnabled`), `Recorder.cpp:5538-5585` (`lookupLabel`) | `Recorder::labelTableMutex` | Resolves pending labels with `entry->stamp > afterStamp` (or `<= afterStamp` only if `APS5_LABEL_TRUST_LATE=1`). |
| Label store ring buffer & wait-take tracking | `Synchronization/LabelHistory.cpp:14-31` (`noteLabelStore`), `LabelHistory.cpp:143-164` (`storedSince`), `LabelStores.hpp:9` (`LabelStoreHistory = 4`), `LabelTakes.hpp` | `Driver::labelStoresMutex` | Keeps the 4 most recent stores per dword; `storedSince` matches `store.stamp > received` (and `> taken` for cross-queue stores). |
| Producer-chain stall detector & wait-free ordering | `LabelHistory.cpp:73-112` (`findWaitProducer`), `Submission.cpp:1299-1305` (`orderReleased`) | `Driver::mutex` | Both consult `worker.unfinishedWrites` to detect producer progress or release wait-free async queues behind Queue 0. |
| Heap-run mirror refresh & epoch reuse | `Graphics/src/GuestBufferMemory.cpp:4279-4327` (`syncRange`, `syncHeapRange`), `4632-4644` (`refreshHeapRuns`), `7606-7665` (`takeSpace`) | `GuestMemory::GpuMutex` | `takeSpace()` checks `reuse = epochMirrors() && epoch != 0 && refreshedEpoch == epoch && refreshedProof == proof`. |

### 2.2 Lock Hierarchy (Verified Safe)

From static inspection of all call sites:
1. `Driver::mutex` (submission queue, `workers`, `unfinishedWrites`, `eopFlips`)
2. `GuestMemory::GpuMutex` (recursive; Vulkan command recording, `GuestBufferMemory`, `StorageTexture`, `Recorder`)
3. Leaf locks (never acquire `Driver::mutex` or `GpuMutex`):
   - `Recorder::labelTableMutex` (`Recorder.cpp:599-605`: explicitly documented leaf lock; safe to acquire inside `Driver::mutex` in `noteHeldAtSubmit()`)
   - `Driver::labelStoresMutex` (leaf lock; only touches `labelStores` and `labelTakes`)
   - `DrawPipeline::mutex` (leaf lock for `PendingLabel` / `Overlaps` queries; never calls back into `Driver::mutex`)

---

## 3. Root-Cause Analysis, Interactions, and Edge Cases

### 3.1 Interaction Matrix Between #340, #341, and #342 (The Three-Stage Handoff)

A cross-queue label reset (e.g., Queue `0` resetting `L = 0` at frame start while guest RAM still holds `19` from frame `N-1`, and compute Queue `0x24` waiting for `L >= 2`) passes through **three lifecycle stages**. Each PR only covers a slice — and **gaps exist at the seams between them**:

| Stage of Queue `0`'s Reset (`L = 0`) | Where `L = 0` Lives | #340 Alone | #341 Rev 1 (`669d368`) | #341 Rev 2 (`fc70403`) | #342 Alone | **Critical Gap Found in Audit** |
|---|---|---|---|---|---|---|
| **Stage 1a**: Queued or executing on Queue `0` before reaching `WRITE_DATA` | `worker.unfinishedWrites` | **MISSED** (Hole B) | Blocked (`heldAtSubmit` dropped) | **BROKEN** if frame `N-1` stored `19` (`latestStoresSatisfy` passes early!) | Covered only if from re-read IB | Must distinguish **unexecuted** vs **already-executed** stores without trusting pre-submission frame `N-1` stores. |
| **Stage 1b**: Enqueued in `DrawPipeline::Queue0()` or `DrawFinisher` (not yet committed to `Recorder::labels`) | `worker.unfinishedWrites` + `DrawPipeline::Queue0()` | **MISSED** (Hole A2!) | Protected for submit-time `heldAtSubmit`, **MISSED** if `0x24` already executing! | Same | Same | If `0x24` is already past `Submit()` (not `heldAtSubmit`) and executes `waitMemory()`, `OwnStoreRejects` checks `Recorder::labels` only — **not** `DrawPipeline::Queue0()` / `DrawFinisher`! |
| **Stage 2**: Recorded in `Recorder::labels` / `queuedLabels`, not yet landed on GPU | `Recorder::labels` (guest RAM still `19`) | `memorySatisfied()` rejects, **BUT `heldAtSubmit` BYPASSES IT!** | Protected only if Queue `0`'s submission hasn't retired yet | Same | Same | **Major #340+#341 seam bug**: If Queue `0` records `L = 0` to `Recorder::labels` and retires before GPU lands it, `noteHeldAtSubmit()` reads stale `19` from RAM (`Submission.cpp:1430`), sets `heldAtSubmit`, and `WaitMemory.cpp:371` passes immediately right after #340 rejected line 365! |
| **Stage 2b**: Reset was overwritten by a later GPU write (`entry->overwritten == true`) or issued via >64 B `DMA_DATA` (`wideLabels`) | `Recorder::labels` (`overwritten`) or `Recorder::wideLabels` | **MISSED** | Missed once retired | Missed | Missed | `unlandedOwnLabel()` (`Recorder.cpp:2049`) skips `entry->overwritten` and never checks `wideLabels`, letting stale guest memory pass! |
| **Stage 3**: Landed in guest memory | Guest RAM (`L == 0`) | Passes safely | Passes safely | Passes safely | Passes safely | Safe; `Recorder::finish()` removes `labels` entry only after GPU/completion store lands. |

### 3.2 Detailed Audit of #340 (Hole A — `OwnStoreRejects` / `UnlandedOwnLabel`)

1. **`heldAtSubmit` bypasses #340 (`Submission.cpp:1430` -> `WaitMemory.cpp:365-376`)**:
   - In `WaitMemory.cpp:365-376`:
     ```cpp
     if (memorySatisfied()) { ... return; }   // #340 rejects stale RAM here
     if (heldAtSubmit) { ... return; }        // <-- BYPASSES #340 immediately!
     ```
   - `noteHeldAtSubmit()` (`Submission.cpp:1430`) tests `Pm4::WaitComparesValue(packet, Pm4::LoadLabel(address, bytes))` directly against guest RAM. Even for a **single queue**, if submission 1 recorded an unlanded reset into `Recorder::labels` and retired before submission 2 arrived, `noteHeldAtSubmit()` sets `heldAtSubmit` from stale RAM and defeats `OwnStoreRejects()`.
   - **Fix**: Call `OwnStoreRejects(packet, address, bytes, submission.queue)` (with `allQueues = true`) inside `noteHeldAtSubmit()` before inserting `cursor` into `submission.heldAtSubmit` (safe: `labelTableMutex` is a leaf lock).

2. **Hole A2: `DrawPipeline::Queue0()` and `DrawFinisher` blindness (`PacketMemory.cpp:585-624`, `WaitMemory.cpp:162-167`)**:
   - On Queue `0`, when `DrawPipeline::Active()` is true, `enqueueLabelPacket()` pushes `WRITE_DATA`/`RELEASE_MEM` onto `DrawPipeline::Queue0()` (or first onto `DrawFinisher` if `DrawFinisher::Overlap() && DrawFinisher::Busy()`).
   - Until `draw-commit` executes `commitLabel()`, the label is **not** in `Recorder::labels` or `Recorder::queuedLabels`.
   - Queue `0`'s own fast path (`PacketExecution.cpp:368`) queries `DrawPipeline::Queue0().PendingLabel(awaited, awaitedBytes)`, **but** `OwnStoreRejects()` in `WaitMemory.cpp:162` does **not**!
   - If Queue `0x24` is already executing a submission (so `heldAtSubmit` is false) and reaches `WAIT_REG_MEM L >= 2` while Queue `0` has `WRITE_DATA L = 0` sitting in `DrawPipeline::Queue0()` or `DrawFinisher` (and guest RAM still holds `19`), `memorySatisfied()` returns `true` and Queue `0x24` races ahead!
   - **Fix**: Extend `OwnStoreRejects()` (when cross-queue check is enabled) to also consult `DrawPipeline::Queue0().PendingLabel(awaited, bytes)` (and `DrawFinisher::Get().PendingLabel(...)` when `DrawFinisher::Busy()`), overlaying any pending Queue 0 value onto `memory` if it is newer than (or absent from) `Recorder::labels`. Note that `DrawPipeline::PendingLabel` and `DrawFinisher::PendingLabel` already exist (`DrawPipeline.hpp:100, 224`) and only take their respective leaf mutexes.
   - *Subtle ordering nuance*: If both `DrawPipeline::Queue0()` and `Recorder::labels` have entries for `awaited`, `DrawPipeline::Queue0()`'s entry is strictly **newer** than Queue `0`'s recorded entries in `Recorder::labels` (because Queue `0` executes in FIFO order through `DrawFinisher -> DrawPipeline -> commitLabel -> Recorder::labels`), whereas an async queue's entry in `Recorder::labels` could be concurrent. Checking `DrawPipeline` when `Recorder::UnlandedOwnLabel` has no non-satisfying entry (or composing Queue `0`'s `DrawPipeline` entry over Queue `0`'s `Recorder` entry) is sound and deadlock-free.

3. **`entry->overwritten` and `Recorder::wideLabels` holes (`Recorder.cpp:2042-2055`)**:
   - Line 2049: `if (entry == nullptr || entry->queue != queue || entry->overwritten) continue;`
   - When `entry->overwritten == true`, a GPU shader/DMA write in the open/in-flight batch overwrote the label dword after the label packet was recorded, meaning the true post-GPU value is **unknown** and guest RAM is **guaranteed stale**. Skipping it causes `OwnStoreRejects()` to return `false` (accepting stale RAM!).
   - Similarly, if a >64-byte `DMA_DATA` fill clears a table of labels (`Recorder.cpp:5486-5491`), `labels.erase(...)` removes the 4-byte entries and inserts a `WideLabel`, which `unlandedOwnLabel()` ignores.
   - **Fix**: Return a `bool unknownPending` flag (or reject stale memory whenever an awaited dword is covered by an `overwritten` entry or a `wideLabels` entry whose bytes do not satisfy the wait; `wideLabels` actually stores the exact `bytes` vector at `Recorder.cpp:5488`!).

4. **Poll-loop wake / flush when `ownStoreUnlanded` rejects on another queue's `queuedLabels` (`WaitMemory.cpp:445`, `DeferredLabels.cpp:96`)**:
   - If Queue `0x24` is rejected because Queue `0` has a reset in `Recorder::queuedLabels` (not yet recorded into `Recorder::labels`), `WaitMemory.cpp:445`'s `pollService` triggers `ReapRecorded()` (because `ownStoreUnlanded == true`), and `labelFlushDue()` only flushes `deferredLabels()` of **Queue `0x24`'s own thread** (`DeferredLabels.cpp:96`). Queue `0` will record its `queuedLabels` at its next packet or deadline (`flushBetweenPackets`), unless Queue `0` itself is blocked in `waitMemory()` waiting on Queue `0x24`!
   - **Deadlock invariant**: Ensure any worker entering `waitMemory()`'s blocked loop flushes its own `deferredLabels()` before blocking (`recordQueuedLabelsBeforeRead` or `flushBetweenPackets` already runs before `waitMemory` at `PacketExecution.cpp:427` because `NeedsRecordedLabels(0x3c/0x93) == true`, **except** when `QueuedLabelTable() == true`! Look at `PacketFlush.cpp:40`: `needsRecord = !queuedTable && NeedsRecordedLabels(header) && !selfLocking;`!).
   - **Caught latent deadlock**: When `QueuedLabelTable() == true` (default!), if Queue `0` queues `WRITE_DATA L = 0` into `deferredLabels()`, then immediately executes a `WAIT_REG_MEM` that blocks, `flushBetweenPackets()` sets `needsRecord = false` and uses `try_lock()`, which can fail — leaving `L = 0` in Queue `0`'s `deferredLabels()` until `labelFlushDeadline()` expires (and `labelFlushDue()` in Queue `0`'s poll loop will flush it after `labelFlushDeadline()`, adding latency). Flushing own `deferredLabels()` before sleeping in `waitMemory()` eliminates that stall window.

### 3.3 Detailed Audit of #341 (Hole B — `noteHeldAtSubmit` & Performance Regression)

#### Why Both Revisions of #341 Failed
1. **Revision 1 (`669d368c101`)**: Checked `any_of(workers)` for `unfinishedWrites.contains(dword)` and omitted `heldAtSubmit`.
   - **Failure**: `unfinishedWrites` is decremented only when the **entire submission** completes (`QueueWorker.cpp:136, 429`). On Queue `0`, deferred completion via `DrawPipeline` keeps `unfinishedWrites` populated long after an early `WRITE_DATA L = 1` has already executed and landed!
   - Result: Consumer submits `wait(L == 1)` while producer is busy on later work -> `heldAtSubmit` dropped -> CPU resets `L = 0` before consumer reaches wait -> `storedSince` rejects `L = 1` because `store.stamp <= received` (`LabelHistory.cpp:150`) -> **hang**.
2. **Revision 2 (`fc7040338bd` — withdrawn)**: Moved waits into `Submission::heldBehind` and checked `latestStoresSatisfy()` in `WaitMemory.cpp:371`.
   - **Correctness Failure (Sonnet withdrawal)**: `latestStoresSatisfy()` scanned `labelStores` for the producer queue's newest executed store **with no lower bound on its stamp/submission**, so a satisfying store (`L = 19`) from frame `N-1` satisfied the wait while frame `N`'s reset (`L = 0`) was still unexecuted in `unfinishedWrites` — **reopening the original Kratos black-hand bug**.
   - **Performance Regression (+343 to +689 ms/flip in GoWR menu)**:
     - Gemini's A/B on identical build/settings (`main + #344 + #345 ON`): `200-240` regressed from `1494.2` -> `2183.1 ms/flip` (`+46.1%`), `240-300` from `1526.0` -> `1868.8 ms/flip` (`+22.5%`).
     - Causes: (a) `heldBehind` forces `labelStoresMutex` acquisition and linear `labelStores` scans on the wait hot path, plus `std::map` mutations on writes; (b) `LabelStoreHistory = 4` (`LabelStores.hpp:9`) truncates history under rapid reuse; (c) blocking compute queue `0x24` behind Queue `0`'s frame resets legitimately serializes work that previously raced ahead (so any correct fix must separate *unavoidable serialization cost* from *lock/data-structure overhead* using paired `trace_digest.py` attribution of `Driver.MemoryWait.blocked`).

#### Recommended Replacement Design for #341: Lock-Free Per-Write Execution Watermark (Zero `heldBehind`, Zero `labelStoresMutex` on Wait Hot Path)

Keep `Submission::heldAtSubmit` as a simple `std::set<std::size_t>` (zero extra runtime checks in `waitMemory()`!), and distinguish **unexecuted** from **already-executed** label writes using a per-queue monotonic `writeId`:

1. **Data structures (`Submission.hpp`)**:
   - In `Submission`:
     - Replace `std::vector<std::uint64_t> labelWrites;` with:
       ```cpp
       struct LabelWriteRecord {
           std::size_t cursor;
           std::uint64_t dword;
           std::uint64_t writeId = 0;
       };
       std::vector<LabelWriteRecord> labelWrites;
       std::uint64_t maxLabelWriteId = 0;
       ```
   - In `QueueWorker`:
     - Keep `unfinishedWrites` for `findWaitProducer()` and `orderReleased()` (or update both cleanly).
     - Add:
       ```cpp
       std::uint64_t nextLabelWriteId = 0;
       std::unordered_map<std::uint64_t, std::uint64_t> latestScheduledWrite;
       alignas(64) std::atomic<std::uint64_t> executedLabelWriteId{0};
       ```
2. **At `enqueue()` and `refreshIndirectSegment()` (already under `Driver::mutex`)**:
   - For each `entry` in `submission.labelWrites` (in `cursor` order):
     - `entry.writeId = ++worker.nextLabelWriteId;`
     - `worker.latestScheduledWrite[entry.dword] = entry.writeId;`
   - Set `submission.maxLabelWriteId = worker.nextLabelWriteId;` (or highest `writeId` assigned to this submission).
   - Cleanup: When `worker.unfinishedWrites[dword]` drops to `0` in `forgetUnfinishedWrites()`, erase `dword` from `worker.latestScheduledWrite` as well (keeps map bounded and tiny — typically <32 entries!).
3. **At execution time (NO `Driver::mutex` needed!)**:
   - Maintain a monotonic helper `advanceExecutedWriteId(QueueWorker& worker, std::uint64_t id)` using atomic max (`fetch_max` / CAS loop with `memory_order_release`).
   - **Non-pipelined path (async queues `0x20..0x58`, and Queue `0` when `!pipelined`)**:
     - Advance `worker.executedLabelWriteId` to `entry.writeId` **strictly AFTER** `WriteLabelOnGpu()` inserts into `Recorder::labels` (or `FrameRecorder::StoreGpuBytes()` lands in guest memory, or the packet is skipped by `predicated`/`COND_EXEC`).
     - Wait: for `DeferLabels()` (`PacketMemory.cpp:150-162`), the write is NOT in `Recorder::queuedLabels` until `noteQueuedLabels()` runs! So advance `executedLabelWriteId` either after `noteQueuedLabels()` (when `QueuedLabelTable()` is on) or inside `recordDeferredLabels()` right after `WriteLabelOnGpu()`.
   - **Pipelined Queue `0` path (`DrawPipeline::Queue0()`)**:
     - Pass `entry.writeId` into the `enqueueLabelPacket` lambda (`PacketMemory.cpp:610`), and advance `workers.at(0).executedLabelWriteId` inside `commitLabel()` **strictly AFTER** `WriteLabelOnGpu()` / `FrameRecorder::StoreGpuBytes()` completes!
     - At `completeSubmission()` / end of `Driver::run()` (before `forgetUnfinishedWrites`), advance `executedLabelWriteId` to `submission.maxLabelWriteId` as a catch-all for any skipped/predicated writes.
4. **At `noteHeldAtSubmit()` (`Submission.cpp:1406-1431`, already under `Driver::mutex`)**:
   - For each `dword` in `[address, address + bytes)`:
     - Reject if `dword` is in current `submission.labelWrites` (earlier in same submission).
     - For every `[otherQueue, otherWorker]` in `workers`:
       - If `auto it = otherWorker.latestScheduledWrite.find(dword); it != otherWorker.latestScheduledWrite.end()`:
         - If `it->second > otherWorker.executedLabelWriteId.load(std::memory_order_acquire)` -> `return;` (an unexecuted write to `dword` is pending!).
   - Also reject if `OwnStoreRejects(packet, address, bytes, submission.queue)` (with `allQueues = true`, covering Stage 2 in `Recorder::labels`/`queuedLabels` and Stage 1b in `DrawPipeline::Queue0()`!).
   - Only if all checks pass and `Pm4::WaitComparesValue(packet, Pm4::LoadLabel(address, bytes))` holds -> insert `cursor` into `submission.heldAtSubmit`!

#### Claimed Coverage Across All 5 Edge Cases (unverified)
1. **Pending frame `N` reset while frame `N-1` value sits in RAM (Kratos hand bug)**: Frame `N`'s reset has `writeId > executedLabelWriteId` -> `heldAtSubmit` NOT set -> **FIXED**.
2. **Producer already stored `L = 1` and is busy on later work (GPT/Sonnet Major on #341 Rev 1)**: `L = 1` already committed -> `executedLabelWriteId >= writeId`, and `Recorder::labels` has `L = 1` (satisfies wait, so `OwnStoreRejects` is false) -> `heldAtSubmit` IS set -> **FIXED**.
3. **Producer stored `L = 19` in frame `N-1` and has pending `L = 0` in frame `N` (Sonnet withdrawal bug on #341 Rev 2)**: `latestScheduledWrite[L]` holds frame `N`'s `writeId > executedLabelWriteId` -> `heldAtSubmit` NOT set -> **FIXED**.
4. **Same submission writes `L = 1` then later resets `L = 0`**: `latestScheduledWrite[L]` holds the **second** (reset) `writeId`! Even after `L = 1` executes, `executedLabelWriteId < resetWriteId` -> `heldAtSubmit` NOT set -> **FIXED**.
5. **Producer executed `L = 0` into `Recorder::labels` (GPU not done yet, RAM still `19`) and retired**: `executedLabelWriteId >= writeId`, **but** `OwnStoreRejects(allQueues=true)` sees `L = 0` in `Recorder::labels` -> `heldAtSubmit` NOT set -> **FIXED**.
6. **Runtime overhead**: **Zero** `heldBehind` map, **zero** `labelStoresMutex` locks on `waitMemory()`, **zero** `Driver::mutex` locks per packet — only one atomic release store per executed label write and a fast hash lookup over active workers at `Submit()` time!

> **Caveat on `executeRewindTail()` / `refreshIndirectSegment()` `writeId` monotonicity**:
> When `refreshIndirectSegment()` discovers new label writes in the **currently executing** submission (`Submission.cpp:518-527`), assigning `writeId = ++worker.nextLabelWriteId` would give them a `writeId` **larger** than already-queued later submissions on the same queue! If `executedLabelWriteId` jumped to `submission.maxLabelWriteId` when the earlier submission finished, it would prematurely mark the later queued submissions' writes as executed!
> **Solution**: Never let `refreshIndirectSegment()` allocate from `nextLabelWriteId` above already-queued submissions. Instead, use a **per-dword unexecuted counter** `std::unordered_map<std::uint64_t, std::atomic<std::uint32_t>>` (or simpler: store an `std::shared_ptr<std::atomic<std::uint32_t>>` / `std::atomic<std::uint32_t>` slot per active dword in `QueueWorker`, incremented under `Driver::mutex` at `enqueue()`/`refreshIndirectSegment()` and decremented atomically with `fetch_sub(1, memory_order_acq_rel)` when each individual write executes or is skipped!).
> **CHECK THAT**: A per-dword `std::atomic<std::uint32_t> unexecuted` counter inside `QueueWorker::unfinishedWrites` (`struct UnfinishedWrite { std::uint32_t submissions; std::atomic<std::uint32_t> unexecuted; };`, stored in `std::unordered_map<std::uint64_t, std::unique_ptr<UnfinishedWrite>>` or `std::map` for pointer stability!) completely eliminates out-of-order `writeId` issues with `refreshIndirectSegment()` AND REWIND tails, handles multi-write submissions identically (counter = 2 -> 1 -> 0), requires **zero** `Driver::mutex` at packet execution (just `entry.counter->fetch_sub(1, std::memory_order_acq_rel)` via a raw/shared pointer captured at enqueue time, valid because `submissions > 0` pins the entry until `forgetUnfinishedWrites`!), and handles every single one of Cases 1–5 identically!
> **Therefore, the per-dword atomic `unexecuted` counter (pinned by `submissions` refcount in `unfinishedWrites`) is strictly superior to a single scalar `writeId`!**

### 3.4 Detailed Audit of #342 (Indirect Buffer Expansion Cross-Queue Invalidation)

1. **Already-executing consumer submission (`QueueWorker.cpp:353`)**:
   - In `Driver::run()`, `submission = std::move(pending.front()); pending.pop_front();` moves the consumer's `Submission` off `otherWorker.pending` before execution begins.
   - If Queue `0x24` is executing an earlier packet (e.g., waiting on `gateA`) while Queue `0` expands an indirect buffer containing `WRITE_DATA L = 0`, #342's loop over `otherWorker.pending` misses Queue `0x24`'s active `submission.heldAtSubmit`!
   - **Concrete fix**: Add a global `std::atomic<std::uint64_t> indirectLabelEpoch{0};` and, under `Driver::mutex`, a small ring/list of `{std::uint64_t producerReceived; std::uint64_t dword;}` entries appended by `refreshIndirectSegment()` when `!written.empty()`, and pruned once all workers' executing/pending submissions have `received > entry.producerReceived` (or kept bounded by active worker count). In `WaitMemory.cpp:371`:
     - Fast path (99.99% of runs where no indirect buffer expanded a label): `if (heldAtSubmit)` checks `indirectLabelEpoch.load(std::memory_order_acquire) == 0` -> zero lock, zero overhead!
     - Only if `indirectLabelEpoch != 0`: verify under `Driver::mutex` that no indirect expansion with `producerReceived < submission.received` wrote `awaited` (and erase/skip `heldAtSubmit` if one did).

2. **REWIND-tail `received` ordering inversion (`Submission.cpp:1029`)**:
   - `executeRewindTail()` sets `tail.received = ++eventSerial;` when the REWIND tail is read at execution time, *not* when the original submission entered the driver.
   - If Queue `0` submits a REWIND buffer (serial 10, `received = 10`), Queue `0x24` submits a dependent wait (serial 11, `received = 11`), then the CPU releases Queue `0`'s REWIND tail (`tail.received = 12`), and that tail's indirect segment expands `WRITE_DATA L = 0`: #342's predicate `later.received > submission.received` checks `11 > 12` (**false!**) and fails to invalidate Queue `0x24`'s `heldAtSubmit`!
   - **Fix**: Propagate `std::uint64_t originReceived` on `Submission` (set to `submission.received` on normal `Submit()`, inherited as `tail.originReceived = stalled.originReceived` in `executeRewindTail()`), and compare `later.received > submission.originReceived` in `refreshIndirectSegment()`.

3. **Non-`0x37`/`0x49` label resets in `noteHeldAtSubmit` and `refreshIndirectSegment`**:
   - Both `collectLabelDwords()` (`Submission.cpp:69-77`) and `noteHeldAtSubmit()` (`Submission.cpp:1410`) only decode `0x49` (`RELEASE_MEM`) and `0x37` (`WRITE_DATA`).
   - A `DMA_DATA` (`0x50`) literal fill or `COPY_DATA` (`0x40`) resetting a label dword (up to 64 bytes, 4-byte aligned, unconditional) is already decoded by `Pm4::DecodeStores(packet)` (used in `LabelHistory.cpp:66` for `noteLabelIssue`!).
   - **Recommendation**: Reuse `Pm4::DecodeStores(packet)` (for `0x40`, `0x50`, `0x83` with `!store.conditional && KeepsLabelStore(...)`) in both `collectLabelDwords()` and `noteHeldAtSubmit()` so DMA-based label resets cannot bypass #341/#342.

4. **`SubmissionCapture` / `Pm4Analysis` divergence**:
   - `SubmissionCapture::Take()` snapshots `heldAtSubmit` at `Submit()` (`Submission.cpp:1166`), before `refreshIndirectSegment()` mutates `submission.commands` and `submission.heldAtSubmit`. Offline `Pm4Analysis` (`tools/Pm4Analysis.cpp:564-631`) will not reflect post-expansion invalidations; document this as a known replay-analysis limitation (or emit an indirect-expansion event in `SubmissionCapture`).

### 3.5 Detailed Audit of #343 (`GuestBufferMemory::takeSpace()` Heap-Run Epoch Reuse — static audit, unverified)

#### Exact Soundness Defect Found in `GuestBufferMemory.cpp:7625-7660`

On `main`, `GuestBufferMemory::takeSpace()` (`GuestBufferMemory.cpp:7606-7665`) executes:
```cpp
    StoreDepthExpandWrites(context);
    completeSpaceWrites();
    for (const auto& [begin, end] : reads) StorageTexture::FlushPending(begin, static_cast<std::size_t>(end - begin), nullptr, "imported buffer region");
    if (!space->base.empty()) {
        const auto begin = space->base.front().begin;
        StorageTexture::PublishShadowsOnly(begin, static_cast<std::size_t>(space->base.back().end - begin), PublishScope::Whole, "address-based heaps");
    }
    std::vector<RefreshBlock> blocks;
    const auto epoch = GuestMemory::CollectEpoch();
    const auto proof = GuestMemory::ProofSerial();
    const bool reuse = epochMirrors() && epoch != 0 && space->refreshedEpoch.load(std::memory_order_relaxed) == epoch && space->refreshedProof.load(std::memory_order_relaxed) == proof;
    if (reuse) {
        noteEpochMirrors(true, *space);
    } else {
        for (const auto index : space->writableMirrors) { ... }
        if (epochMirrors()) noteEpochMirrors(false, *space);
    }
    mirrorPublishes.clear();
    const PublishingScope publishingScope(mirrorPublishes);
    const auto checked = refreshHeapRuns(*space, blocks);   // <-- #343 skips this when reuse == true
    compareBlocks(blocks);                                  // <-- #343 skips this when reuse == true
```

**Proof that `reuse == true` is UNSOUND when skipping `refreshHeapRuns(*space, blocks)`**:

1. **The `DrawPipeline` committer thread suppresses `proofSerial` bumps on draws**:
   - `DrawPipeline::enqueue()` calls `GuestMemory::MarkProofThread()` when spawning the `draw-commit` thread (`DrawPipeline.cpp:626`), setting `thread_local bool proofThread = true` (`GuestMemory.cpp:2959`).
   - Consequently, `GpuMutexType::acquired()` (`GuestMemory.cpp:4222`: `if (!proofThread) breakProofSerial();`) does **not** increment `proofSerial`.
   - In `DrawPipeline::run()` (`DrawPipeline.cpp:728-729`), `if (!isDraw) GuestMemory::BreakProofs(StoreSite::NonDraw);` does **not** increment `proofSerial` for draws (`isDraw == true`).
2. **Draw 1 can write into a `heapRun` WITHOUT incrementing `proofSerial` or `CollectEpoch`**:
   - **Path 1 (Dirty `StorageTexture` / tiled render target inside a `heapRun`)**:
     - `Draw.cpp:3582-3591` (`residents[index]->MarkDirty()` / `MarkSliceDirty()` / `MarkDrawn()`) and `ShaderResources::MarkGpuWrites` (`ShaderResources.cpp:10124-10128`, `storageTextures[index]->MarkDirty()`) call `StorageTexture::markLayersPending()` (`Texture.cpp:5755`).
     - `markLayersPending()` calls `GuestMemory::NoteGpuPending(...)`, which does **not** call `breakProofSerial()` or `BreakProofs()`.
     - Note: `ShaderResources::WriteBack()` (`ShaderResources.cpp:10051`) calls `BreakProofs(StoreSite::WriteBack)` only when the Vulkan batch **finishes** (`Recorder::finish()`), **not** when Draw 1 is recorded into the open batch (and reusable draws don't even run `WriteBack()`, see `Draw.cpp:3577`).
   - **Path 2 (Descriptor write or writable BDA store targeting a mirror-backed `heapRun`)**:
     - `ShaderResources::MarkGpuWrites` (`ShaderResources.cpp:10142-10149`) calls `recorder.NotePendingWrites(...)`, `recorder.NotePendingReach(...)`, and `guestMemory.MarkDirectWrites(recorder)`.
     - `MarkDirectWrites()` (`GuestBufferMemory.cpp:10682`) calls `GuestMemory::MarkPossiblyWritten` (which bumps `proofSerial` via `OpenStore`) **only** when `region.direct != nullptr || (region.gpuCopy && region.copiedBack)`. For a **mirror-backed** region (`region.mirror != nullptr`, `region.direct == nullptr`, `region.gpuCopy == false`), `MarkDirectWrites` does **not** bump `proofSerial`!
     - `Draw.cpp:3575` calls `BreakProofs(CopiedWriters)` **only** when `resources->HasCopiedWrites()` is true (CPU-copied buffer, not a resident heap mirror).
3. **Draw 2 immediately retakes `space` in the same `CollectEpoch`**:
   - `epoch` is unchanged, `proof` is unchanged -> `reuse == true`.
   - `takeSpace()` runs `PublishShadowsOnly()` (which only publishes **unit shadows**, **not** `StorageTexture` pending results!) and `FlushPending` only on descriptor `reads` (not `space->heapRuns`).
   - With #343 skipping `refreshHeapRuns(*space, blocks)`:
     - `prepareHeapRange()` -> `syncHeapRange()` (`GuestBufferMemory.cpp:4301-4323`) is **never called**!
     - `StorageTexture::MirrorPublishScope` + `GuestMemory::FlushGpuWrites()` is **never called**, so `mirrorPublishes` stays empty and `publishIntoMirrors()` (`GuestBufferMemory.cpp:11350`) is a no-op -> Draw 2 reads **stale texels** from the heap mirror (exact failure mode warned about in `ResidentHeapMirror.cpp:1164`!).
     - `recorder->PendingWriteOverlaps(run.begin, run.bytes)` -> `recorder->Sync()` (`GuestBufferMemory.cpp:4286-4290`) is **never called**, so Draw 2 reads **stale buffer bytes** from the heap mirror!
4. **Why #343's tests and GoWR runs didn't catch this**:
   - In `agc_driver_graphics` and `ResidentHeapMirror.cpp:1168` (`ReusedBuildPublishTests`), the test runs on the main test thread (`proofThread == false`), where every `GpuMutex` lock bumps `proofSerial`, and `StoreImage` is a compute dispatch rather than a pipelined `isDraw == true` draw on `DrawPipeline::Queue0()`.
   - In GoWR menu, #343's visual check only measured `MAE=2.38, PctGt16=3.45%` against animated menu screenshots, where non-zero pixel drift is indistinguishable from snow/mist animation.

#### Concrete, Fast & Sound Fix for #343

Do **not** unconditionally call `BreakProofs()` in `StorageTexture::markLayersPending()` (that would fire on every color-target draw and drop `reuse` from ~95% to 0%). Instead, guard `reuse` in `takeSpace()` specifically against GPU writes that **overlap `space->heapRuns`**:

1. **Compute/cache the bounding interval (or sorted run list) on `AddressSpace`** (`planSpaceMirrors`, `GuestBufferMemory.cpp:4611`):
   - Already present: `space->heapRuns` is sorted by `begin`, with `run.begin` and `run.bytes`.
2. **In `takeSpace()` (`GuestBufferMemory.cpp:7636`)**, before trusting `reuse` to skip `refreshHeapRuns(*space, blocks)`:
   - Check if `!space->heapRuns.empty()` and either:
     - `StorageTexture::AnyPendingOverlaps(heapRunRanges)` is true (fast range check against pending storage textures; already exists at `Texture.cpp` / `PacketMemory.cpp:32`), **OR**
     - `auto* recorder = Recorder::Active(); recorder != nullptr && recorder->PendingWriteOverlaps(heapRunsBegin, heapRunsEnd - heapRunsBegin)` (or per-run check if sparse) is true.
   - If **either** is true, set `reuseHeapRuns = false` and run `refreshHeapRuns(*space, blocks)` + `compareBlocks(blocks)` (which populates `mirrorPublishes`, syncs overlapping pending writes, and updates `space->verified[run]`).
   - If **neither** is true (the ~95% common case where draw color targets live in host imports or outside `heapRuns` and no un-synced write overlaps `heapRuns`) and `reuse == true`:
     - Safely skip `refreshHeapRuns(*space, blocks)` and `compareBlocks(blocks)`!
     - Also extend `APS5_VERIFY_DRAW_PIPELINE=1` (`noteEpochMirrors`, `GuestBufferMemory.cpp:7530-7552`) to periodically spot-check `space->heapMirrors` (in addition to `space->writableMirrors`) so verification mode catches any future stale heap-mirror regression automatically.
3. **Note on `MirrorStats::refreshes`**:
   - Expose `MirrorStats::refreshes` (from `Mirrors().refreshes`, incremented in `syncRange()` at `GuestBufferMemory.cpp:4291`) as #343 proposes, so unit tests can assert `refreshes` stays constant on clean epoch reuse and increments by 1 on a new epoch or overlapping `StorageTexture`/BDA write.
4. **Interaction with #341 (Epoch Bumps)**:
   - Remember `WaitMemory.cpp:344` (`EpochPoint`): when a cross-queue wait passes via `heldAtSubmit` (`WaitMemory.cpp:372`), `epochPoint.inherit = false` and `bumpWaitEpoch(address, bytes, 0)` runs — bumping `CollectEpoch()`! When #341 drops `heldAtSubmit` and the wait instead passes via `storedSince()` or `Recorder::LookupLabel()` from another queue, `epochPoint.since = storeOrderingSince(...)` inherits the writer's epoch (`BumpCollectEpochSince`), reducing unnecessary `CollectEpoch` churn and keeping `takeSpace()` reuse high!

---

## 4. Cross-Reference with `tools/frame_replay_*.py`

Inspection of `tools/frame_replay_compare.py`, `tools/frame_replay_report.py`, and `tools/frame_replay_sweep.py` reveals both what they already guarantee and what gaps exist for testing #340–#343:

### 4.1 What the Existing Replay Harness Guarantees
- **Strict synchronization replay (`frame_replay_compare.py:306`)**: Always invokes `agc_frame_replay <capture> --strict --no-synthesize --repeat <N>`.
- **Automatic hang/timeout/synthesis rejection (`frame_replay_report.py:203-222`)**: Any nonzero `pace_timeouts`, `of_them_synthesized`, `unfinished`, `stale_registrations`, or `failed_registrations` marks the trial unhealthy and excludes it from paired metrics.
- **Automatic Vulkan validation gating (`frame_replay_compare.py:59-64, 146-149, 240-247`; `frame_replay_report.py:227-228`)**: When `VK_INSTANCE_LAYERS=VK_LAYER_KHRONOS_validation` is set in shared `environment`, the runner forces `VK_LOADER_DEBUG=layer`, verifies `Insert instance layer "VK_LAYER_KHRONOS_validation"` appears (and no missing-layer message), and fails the trial on any `Validation Error`, `VUID-*`, or `SYNC-HAZARD-*` line.
- **Environment key rules (`frame_replay_compare.py:45-57`)**:
  - Allowed key pattern: `^(?:APS5_|ANYPS5_|VK_)[A-Z0-9_]+$`.
  - Forbidden (runner-controlled): `ANYPS5_REQUIRE_VULKAN`, `ANYPS5_HOST_REPORT`, `ANYPS5_SHADER_CACHE_DIR`, `APS5_FRAME_CAPTURE*`.
  - Shared-only (forbidden in per-arm `environment`): `VK_*`, `ANYPS5_GPU`, `ANYPS5_GPU_INDEX`.
- **Multi-case comparison (`frame_replay_sweep.py:67-130`)**: Enforces byte-identical staged capture and baseline runtime/recipe across all `--case` bundles and reports paired `warm_ms_per_frame` and `warm_gpu_ms_per_frame` medians (passes `2..repeat`).

### 4.2 Gaps in `frame_replay_*.py` for #340–#343 Validation
1. **No per-frame or wait-outcome telemetry parsing (`frame_replay_report.py:45, 259`)**:
   - `LIMITATIONS[4]` explicitly notes final display-buffer comparison does not establish every-frame or temporal correctness — critical for #340/#341 because Kratos's hand race can occur on intermediate frames!
   - `parse_replay_result()` does not extract `[wait]` (`WaitOutcomes`: `atEntry`, `fromRecorder`, `timedOut`), `[labels]` (`queuedHits`, `pollLabelRecords`), `[epoch-mirrors]` (`reused` vs `refreshed`, `verify: differing`), or `[landwait]` counters from `stderr.txt`.
2. **Replay scheduling caveat (`frame_replay_report.py:217-218`)**:
   - Captures where `released_waits > 0` or `of_them_from_earlier_writes > 0` alter original inter-queue timing, so a clean replay is necessary but **not sufficient** to prove #340/#341 race closure (synthetic multi-queue C++ stress tests in Section 5 are mandatory alongside live game A/B).
3. **`SYNC-HAZARD-*` caveat (`docs/dev/knowledge/graphics.md:19-21`)**:
   - Enabling Khronos synchronization validation alongside core validation logs ~5,525 pre-existing `SYNC-HAZARD-WRITE-AFTER-WRITE` warnings on GoWR replays, which `frame_replay_report.py:228` will flag as trial issues. Keep recipes on standard `VK_LAYER_KHRONOS_validation` (core validation >= `1.4.335`) unless explicitly auditing sync hazards separately.

### 4.3 Ready-to-Use `aps5-frame-replay-recipe/1` Template (Off-Machine / CI)

Save per-case recipes (e.g. `recipe_pr343.json`) and run with `frame_replay_compare.py` + `frame_replay_sweep.py`:

```json
{
  "format": "aps5-frame-replay-recipe/1",
  "capture": "<relative-or-abs-path-to-sealed-capture>",
  "trials": 5,
  "warmups": 1,
  "repeat": 4,
  "timeout": 300,
  "log_mib": 32,
  "environment": {
    "APS5_DEVICE_LOCAL_BUDGET_MIB": "4608",
    "APS5_PROFILE_DRAW": "1"
  },
  "arms": {
    "baseline": {
      "runtime": "<path-to-main-runtime-dir>",
      "replay": "agc_frame_replay.exe",
      "inspect": "agc_frame_capture_inspect.exe",
      "commit": "<40-char-main-sha>",
      "library_dirs": ["."],
      "environment": {}
    },
    "candidate": {
      "runtime": "<path-to-candidate-runtime-dir>",
      "replay": "agc_frame_replay.exe",
      "inspect": "agc_frame_capture_inspect.exe",
      "commit": "<40-char-candidate-sha>",
      "library_dirs": ["."],
      "environment": {}
    }
  }
}
```

Recommended 4-case sweep matrix (all sharing the identical `baseline` runtime & capture):
1. `sync-340-only`: candidate with #340 (+ `noteHeldAtSubmit` + Hole A2 fix); also run an A/B toggle bundle with `"APS5_NO_CROSS_QUEUE_UNLANDED_LABEL_CHECK": "1"` on baseline vs unset on candidate.
2. `sync-340-341-342`: candidate with unified #340 + lock-free per-dword `unexecuted` #341 + #342 executing-submission/REWIND fix.
3. `heap-343-verified`: candidate with fixed #343 + `"APS5_VERIFY_DRAW_PIPELINE": "1"` in both arms (verifies `differing == 0` in `[epoch-mirrors]` logs!).
4. `combined-340-343`: full stack with `VK_INSTANCE_LAYERS=VK_LAYER_KHRONOS_validation` in top-level `environment` (verifies 0 `VUID-` errors and identical pixel hashes).

---

## 5. CI / Off-Machine Stress-Test Specification

> **Conventions reminder (`AGENTS.md`)**: No comments in C++ test code; use aligned words with `std::atomic_ref<std::uint32_t>` (never plain `volatile` stores/loads that race with `Pm4.hpp:126-129` atomic loads); prove blocked state via `DriverTestAccess::AwaitedAddress(queue) == addr` (never bare `300 ms` sleeps); register any new test file in `core/libs/prx/libSceAgcDriver/CMakeLists.txt` / `tests/cmake/`.

### 5.1 Cross-Queue Synchronization Stress Matrix (Target: `tests/Submit.cpp` + `tests/CrossQueueStaleLabel.cpp`)

| ID | Scenario | Target PR(s) | Setup & Deterministic Synchronization Steps | Expected Result (Fails Before / Passes After) |
|---|---|---|---|---|
| **S1** | **Hole A + `heldAtSubmit` bypass** | `#340` + `#341` | Queue `0` lands `L = 19`. Queue `0` submits `[dataFill(4 MiB), WRITE_DATA L = 0, dataFill(4 MiB), WRITE_DATA payload = 0xCAFE, RELEASE_MEM L = 2]` (submission 1). Wait until `Recorder::PendingLabelIn(&L, 4)` is true and Queue `0` finishes submitting (or retires submission 1 while GPU fill keeps `L = 0` unlanded in `Recorder::labels`, `L` in RAM still `19`). Queue `0x24` submits `[WAIT_REG_MEM L >= 2, COPY_DATA payload -> out, WRITE_DATA done = 1]`. Repeat 32x. | **Fails on `main` and on #340 alone** (`heldAtSubmit` set from stale RAM `19` -> `out != 0xCAFE`). **Passes** when `noteHeldAtSubmit()` checks `OwnStoreRejects(..., allQueues=true)`. |
| **S2** | **Hole A2: `DrawPipeline::Queue0()` blindness** | `#340` | Ensure `DrawPipeline::Depth() > 0`. Queue `0` lands `L = 19`. Queue `0x24` submits `[WAIT_REG_MEM gate == 1, WAIT_REG_MEM L >= 2, COPY_DATA payload -> out, WRITE_DATA done = 1]`; wait until `AwaitedAddress(0x24) == &gate`. Queue `0` submits `[slow pipelined draws/fills, WRITE_DATA L = 0, WRITE_DATA payload = 0xBEEF, RELEASE_MEM L = 2]`; once `DrawPipeline::Queue0().PendingLabel(&L, 4)` holds `0` (before `commitLabel` runs), release `gate = 1`. | **Fails on #340 alone** (`OwnStoreRejects` misses `DrawPipeline::Queue0()` -> `0x24` passes on `19`). **Passes** when `OwnStoreRejects` consults `DrawPipeline::Queue0().PendingLabel`. |
| **S3** | **Landed store in still-busy submission (#341 Rev 1 regression)** | `#341` | Producer (`0` and `0x21`) submits `[WRITE_DATA L = 1, WAIT_REG_MEM gate2 == 1]`. Wait until `AwaitedAddress(producer) == &gate2` and `atomic_ref(L).load() == 1`. Consumer (`0x20`) submits `[WAIT_REG_MEM start == 1, WAIT_REG_MEM L == 1, WRITE_DATA end = 1]`. Wait until `AwaitedAddress(0x20) == &start`. Release `gate2 = 1`, wait for `FindWaitProducer(&L, 4, tok) == false`, clear `L = 0` on CPU, set `start = 1`. | **Fails (hangs) on #341 Rev 1 (`669d368c101`)**. **Passes** (<500 ms, `end == 1`) with per-dword atomic `unexecuted` counter. |
| **S4** | **Stale frame `N-1` store + pending frame `N` reset (#341 Rev 2 withdrawal regression)** | `#341` | Queue `0` submits `[WRITE_DATA L = 19]` and `WaitIdle` (so `labelStores[&L]` holds `{queue=0, value=19}`). Queue `0` submits `[WAIT_REG_MEM gate == 1, WRITE_DATA L = 0, WRITE_DATA payload = 0x1234, RELEASE_MEM L = 2]`. Wait until `AwaitedAddress(0) == &gate`. Queue `0x24` submits `[WAIT_REG_MEM L >= 2, COPY_DATA payload -> out, WRITE_DATA done = 1]`. Wait until `AwaitedAddress(0x24) == &L` (proves `0x24` blocked!). Release `gate = 1`. | **Fails on withdrawn #341 Rev 2 (`fc7040338bd`)** (`latestStoresSatisfy` sees `19` from frame `N-1` and passes early). **Passes** (`AwaitedAddress(0x24) == &L` before `gate = 1`, and `out == 0x1234` after). |
| **S5** | **Two writes to same label in one submission (`L = 1` then `L = 0`)** | `#341` | Queue `0` submits `[WRITE_DATA L = 1, WAIT_REG_MEM gate == 1, WRITE_DATA L = 0, WRITE_DATA payload = 0x5678, WRITE_DATA L = 2]`. Wait until `AwaitedAddress(0) == &gate` and `L == 1`. Queue `0x24` submits `[WAIT_REG_MEM L >= 1, ...]` (wait for `L >= 2` or `L == 1` after `start` gate). Verify second pending write (`unexecuted == 1`) still prevents `heldAtSubmit` until `L = 0` executes. | **Passes** only when `unexecuted` counts per-store occurrences (2 -> 1 -> 0), not a single boolean flag. |
| **S6** | **Predicated / `COND_EXEC`-skipped label write** | `#341` | Queue `0` submits `[COND_EXEC (cond == 0) { WRITE_DATA L = 0 }, WAIT_REG_MEM gate == 1]`. Wait until `AwaitedAddress(0) == &gate`. Verify `unexecuted` decrements when `COND_EXEC` skips the block (and/or at submission exit) so `unexecuted` never leaks > 0. | Prevents permanent `unexecuted > 0` leak that would disable `heldAtSubmit` on `L` forever. |
| **S7** | **Indirect buffer expansion vs already-executing consumer & REWIND tail** | `#342` | **(a)** Queue `0` submits `[WAIT_REG_MEM g0 == 1, INDIRECT_BUFFER(ib)]` where `ib` initially holds NOPs; Queue `0x20` submits `[WAIT_REG_MEM g1 == 1, WAIT_REG_MEM L == 1, WRITE_DATA done = 1]`. Wait until `AwaitedAddress(0) == &g0` AND `AwaitedAddress(0x20) == &g1` (Queue `0x20` is ALREADY popped from `pending`!). Patch `ib` to `[WRITE_DATA L = 0]` (via GPU write / driver store so `refreshIndirectSegment` triggers), release `g0 = 1`, wait for `L == 0`, release `g1 = 1`. Assert `AwaitedAddress(0x20) == &L` (`done == 0`). **(b)** Repeat with `ib` inside a Queue `0` **REWIND tail** released after Queue `0x20` submitted. | **Fails on #342 as currently written** (both executing consumer and REWIND tail bypass #342). **Passes** with `indirectLabelEpoch` + `originReceived`. |
| **S8** | **8-byte `WAIT_REG_MEM_64` partial-dword, masked-off dword, `overwritten`, & `wideLabels` resets** | `#340` + `#341` | Repeat S1/S4 with 64-bit `L[2]` resetting only `L[0]` or `L[1]`: (a) awaited dword reset -> must block; (b) masked-off dword reset (`mask = 0xffffffff00000000` while `L[0]` reset) -> must NOT falsely stall; (c) reset via 256-byte `DMA_DATA` fill (`wideLabels`) -> must reject stale RAM; (d) shader BDA write setting `entry->overwritten = true` over unlanded label -> must reject stale RAM. | Verifies 64-bit mask semantics and closes `wideLabels`/`overwritten` holes. |
| **S9** | **Multi-queue contention storm (stress fuzz)** | `#340` + `#341` + `#342` | 4 queues (`0`, `0x20`, `0x24`, `0x28`) running 256 cyclic frames over 4 shared monotonic counter labels (`L0..L3`) with alternating resets (`0`), payloads, and `RELEASE_MEM` signals (`>= 2`), mixing direct `WRITE_DATA`, indirect buffers, and GPU fills. | 0 payload mismatches, 0 wait timeouts (`WaitOutcomes::timedOut == 0`), 0 `VUID-` errors across 256 frames. |

### 5.2 Heap-Run Epoch Reuse Stress Matrix (Target: `tests/execution/ResidentHeapMirror.cpp` & `tests/Graphics.cpp`)

| ID | Scenario | Target PR | Setup & Assertions | Expected Result |
|---|---|---|---|---|
| **H1** | **Pipelined Draw 1 writes tiled `StorageTexture` inside `heapRun`, Draw 2 retakes space in same `CollectEpoch`** | `#343` | Run through `Driver` on Queue `0` with `DrawPipeline::Depth() > 0` (so both draws execute on `draw-commit` where `proofThread == true` and `isDraw == true`) inside ONE submission (same `CollectEpoch`, no `WAIT_REG_MEM` / drain between Draw 1 and Draw 2). Force a resident heap mirror over `heap` via `ImportBudget`. Draw 1 writes a tiled `StorageTexture` (or color target) at `heap + 0` with `0.75f`; Draw 2 (address-based BDA read of `heap + 0`) retakes the cached `AddressSpace`. Assert Draw 2 outputs `0.75f` (not `0.0f` or previous `0.25f`). | **Fails on #343 as currently written** (stale heap mirror because `proofSerial` did not bump and `syncHeapRange`/`MirrorPublishScope` was skipped). **Passes** with the `StorageTexture::AnyPendingOverlaps` + `Recorder::PendingWriteOverlaps` guard. |
| **H2** | **Pipelined Draw 1 performs BDA/descriptor write into mirror-backed `heapRun`, Draw 2 reads it in same `CollectEpoch`** | `#343` | Same single-submission `DrawPipeline` setup as H1, but Draw 1 writes a buffer inside the heap mirror via writable BDA (`!bdaReadOnly`) or descriptor bound to the mirror. Draw 2 immediately reads that address via BDA in the same epoch. Assert Draw 2 observes Draw 1's written value. | **Fails on #343 as currently written** (`MarkDirectWrites` only marks `direct`/`gpuCopy` regions, not mirrors; `syncRange()`'s `PendingWriteOverlaps` sync is skipped). **Passes** with the overlap guard. |
| **H3** | **Clean epoch reuse preserves 0-refresh fast path** | `#343` | Two consecutive draws on `DrawPipeline` in the same `CollectEpoch` whose color target is **outside** `heapRuns` (host-imported). Assert `MirrorCounters().refreshes` does NOT increase on Draw 2, and `AddressSpaceCounters().hits` increases by 1. Then trigger a new `CollectEpoch` (`BumpCollectEpoch()`) and assert Draw 3 increments `MirrorCounters().refreshes` by 1. | Verifies #343's full ~95% speedup is preserved whenever draws do not touch `heapRuns`. |
| **H4** | **Cross-thread `takeSpace()` isolation** | `#343` | Thread A (`DrawPipeline` committer, `epoch = E`) refreshes `space`; Thread B (compute queue `0x24`, `proofThread == false`) writes guest memory inside a `heapRun` and acquires `GpuMutex` (bumping `proofSerial`); Thread A retakes `space` still at `epoch = E`. Assert `proofSerial` mismatch forces `refreshHeapRuns` and Thread A observes Thread B's write. | Verifies `refreshedProof` catches cross-thread writes even when Thread A's `CollectEpoch` did not advance. |

---

## 6. Off-Machine / CI Verification Commands (Do NOT Run Locally)

### 6.1 Focused Build & CTest with Vulkan Validation (`>= 1.4.335`)

```powershell
# Windows (via tools/agent_build.ps1 lock on owner PC or GitHub Actions runner):
$env:ANYPS5_REQUIRE_VULKAN = "1"
$env:ANYPS5_NO_SHADER_CACHE = "1"
$env:VK_INSTANCE_LAYERS = "VK_LAYER_KHRONOS_validation"
$env:VK_LOADER_DEBUG = "layer"

cmake --build build --target agc_driver_tests agc_driver_cross_queue_stale_label_tests agc_driver_graphics_tests agc_driver_resident_heap_mirror_tests agc_driver_pm4_replay_tests

ctest --test-dir build -R "^(agc_driver|agc_driver_cross_queue_stale_label|agc_driver_wait_producer_chain|agc_driver_eop_interrupts|agc_driver_pm4_replay|agc_driver_graphics|agc_driver_resident_heap_mirror|agc_driver_address_draw_space_reuse.*)$" --no-tests=error --output-junit build/ctest_agc_sync.xml -V
```

**Mandatory log assertions (per `AGENTS.md`)**:
- Confirm `Insert instance layer "VK_LAYER_KHRONOS_validation"` appears in test logs.
- Confirm zero `was not found but was requested by env var VK_INSTANCE_LAYERS` lines.
- Confirm zero new `VUID-` lines compared to `main`.

### 6.2 Static / Repository Hygiene Checks (CI)

```powershell
python tools/check_conventions.py --base origin/main
python tools/debt_fold.py --check
python tools/check_test_registration.py build
python tools/check_skips.py build/ctest_agc_sync.xml --require-tests
python tools/pr_overlap.py --branch <branch-name>
```

### 6.3 Frame Replay A/B & Sweep (CI / Dedicated GPU Host)

```powershell
python tools/frame_replay_compare.py validate recipe_sync_340_342.json
python tools/frame_replay_compare.py run recipe_sync_340_342.json --output out/bundle_sync_340_342
python tools/frame_replay_compare.py run recipe_heap_343_verified.json --output out/bundle_heap_343
python tools/frame_replay_sweep.py `
  --case "sync-340-342" out/bundle_sync_340_342 `
  --case "heap-343-verified" out/bundle_heap_343
```

---

## 7. Technical Debt Fragment Updates Required With Patches

Per `AGENTS.md` and `docs/dev/TechnicalDebt.md#fragments`, add/update fragments under `docs/dev/debt/changes/`:
- **Cross-queue waits (`fix-cross-queue-held-label.md`)**: Remove the resolved cases once covered (landed store in busy submission, `Recorder::labels` unlanded reset, `DrawPipeline` queued reset, executing-submission indirect expansion, REWIND-tail indirect expansion) and retain only genuinely open gaps (e.g., `APS5_LABEL_TRUST_LATE=1` Hole C, conditional/predicated GPU-computed addresses, offline `SubmissionCapture` pre-expansion `heldAtSubmit` snapshot).
- **Heap-run epoch reuse (`perf-heap-run-epoch-reuse.md`)**: Document that `takeSpace()` skips `refreshHeapRuns` when `CollectEpoch` and `ProofSerial` match and no pending `StorageTexture` or `Recorder` write overlaps `space->heapRuns`.
