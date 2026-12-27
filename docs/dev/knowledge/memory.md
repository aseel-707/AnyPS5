# Memory

RAM and VRAM use in God of War Ragnarök (`PPSA08330`) on the owner's Windows PC (GTX 1660 SUPER 6 GB; 16 GB RAM until 2026-12-25, 32 GB from 2026-12-26). The test scripts stop a run above about 17.5 GB of private memory; see [decisions.md](decisions.md).

## Open

### 2026-12-26: peak memory on 32 GB RAM
- On `main` (`f4c4aef40f4`) plus draft #341, peak private memory in the menu is 18.3 to 20.4 GB (Gemini, comment 8093155627). On the 16 GB PC the same build hit the 17.5 GB guard before the menu, at flips 154 to 184 (#343 body).
- Status: the menu is reachable on 32 GB. The 16 GB case still needs the memory drafts below.

### 2026-12-26: heap-mirror budget cuts
- Each refused 16 MiB slab cut the heap-mirror budget by 256 MiB, giving 79k to 87k mirror evictions and about 9.8 GB per frame of `buffer_pool` churn. #344 (draft) cuts by 32 MiB. Details in [performance.md](performance.md).

### 2026-12-26: host-import budget
- `APS5_HOST_IMPORT_MIB=5120` stayed full in the runs while Windows reported about 15.5 GB for host heap 1, with 633,807 to 1,008,030 refused imports (comment 8095131954).
- Draft #349 (`770df72c39d`) limits growth and retire credit using a Windows memory sample. It keeps 1,024 MiB spare below 17,500 MiB private and in free RAM and commit. Other allocations can use that space between samples. Keep both external stops ([issue 176, comment 7951783658](https://github.com/aseel-707/AnyPS5/issues/176#issuecomment-7951783658)). See [performance.md](performance.md) for the override and comparison settings. Game impact is unverified.

### 2026-12-22: where private memory goes before the menu (16 GB PC)
- Run A on `main` `1d4bc90530c`, private commit 17,135 MiB: guest memory 5,991 MiB (the title's own), C++ heap 4,422 MiB (grew 276 to 782 to 4,422 MiB, owner unknown then), write-combined memory 4,359 MiB, which follows device-local VRAM (Gemini's runs, summarised by Opus in comment 7945424695).
- Ruled out as the main owner: the heap cache (`APS5_HEAP_CACHE_MIB=256` saved only 164 MiB) and the pipeline journal (`APS5_NO_PIPELINE_JOURNAL=1` changed nothing).
- Run D, `APS5_DEVICE_LOCAL_BUDGET_MIB=3072`: VRAM down 860 MiB, write-combined down 865 MiB, peak commit down 669 MiB, and the run reached flip 192, but p50 was 499 ms against 342 ms.
- Status: superseded in part by the draft chain below. On the current `main`, use 4608 MiB for speed runs on the 6 GB card (see [performance.md](performance.md)).

## Drafts that cut memory (not merged)

### 2026-12-24: the memory draft chain lets the menu replay finish under the guard
- The chain ending at `5d179bca98f` contains #250 to #255 plus heap-mirror and SPIR-V disk cache commits (#260 keeps compiled SPIR-V in the mapped disk cache).
- Numbers (menu replay, host import 3584 MiB, device-local budget 4608 MiB, one run each, comment 8040344283): `main` `1ca5651a5d0` stopped at 88 s with 0 frames, peak 17,574 MiB private, 4,967 MiB process heap. The chain finished in 132 s, peak 15,053 MiB private, 1,706 MiB process heap. Merged into the combined test branch, it finished all 17 replays, peaking at 14,700 to 17,422 MiB.
- Not measured: which commit in the chain saves the most.
- Status: drafts. #251, #254 and #255 also change depth and storage baselines and wait for a picture check.

### 2026-12-22: dispatch cache limit
- Run E, dispatch cache 256 MiB instead of 1 GiB: heap 1,040 MiB smaller and the game reached flip 196, but the guard still stopped it at 17,774 MiB. Run F with the same cache quit by itself at 71.9 s with memory to spare; that exit had to be explained before proposing a new default (comment 7948494146).
- #253 (draft) scales the dispatch cache budget with installed memory.

### 2026-12-22: texture caches that follow free Windows commit
- #249 (draft) releases idle texture-cache images when Windows is short of commit. It saved only 117 MiB in one run and the game still stopped at flip 184. Keep it a draft (comment 7948494146).

### 2026-12-22: combined memory test
- `all-3072` (combined memory drafts, device-local budget 3072 MiB) was the first run no memory guard stopped: 7 minutes, flip 247. `all-4608` still hit the private memory guard at flip 224 (comment 7952838646).

## Other titles

### 2026-12-24: Astro Bot (`PPSA21567`)
- Reached the memory guard in all three runs on the 16 GB PC; neither heap switch lowered the total. The owner stopped Astro Bot runs until the new RAM was in (comment 8040344283).

## Do not change

- The 17.5 GB private memory guard in the test scripts, and the `COMMIT_HEAD` minimum of 1024 MiB.
- Never solve a speed problem by letting a cache grow without a bound.
