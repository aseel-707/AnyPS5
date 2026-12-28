# Graphics

Picture faults seen in God of War Ragnarök (`PPSA08330`) on Windows, mostly on the Kratos menu, with their causes and fixes. Replays use `agc_frame_replay` on the saved three-frame menu capture; a result from a replay is not a result from the running game until it is checked there.

## Open

### 2026-12-26: distorted cave background
- Cause (proposed by Gemini, comment 8095131954): formatted buffer loads (`buffer_load_format_*`, `tbuffer_load_format_*`) use the exact byte address. The RDNA 2 ISA guide, section 8.1.7, describes a `DWORD` alignment mode that rounds the element address down to `min(element size, 4)`. A retail PS5 vertex shader reads `16_16_16_16` positions at stride 6, which only matches when odd vertices round down.
- Fix: #345 (draft, `[needs game test]`) rounds formatted load addresses and keeps bounds checks on the unrounded offset. It also changes six expected values in `BufferFormat.cpp`.
- Status: not built or run yet.
- Open questions: the evidence is one shader of one title, and the change affects every formatted load in every title. In GPU-descriptor mode the base and the offset are rounded separately, which differs from rounding their sum when the base is not 4-byte aligned; no test covers that case. Hardware vertex fetch (`VertexInput.hpp`) does not round either and is out of scope for #345.

### 2026-12-24: small intermittent differences between replays
- With all fixes and present counting, 17 of 18 replays gave identical frames; one differed by a few pixels by one colour level, with no lost results (comment 8055819065). Cause unknown. A hash comparison alone can report a difference nobody can see.

### 2026-12-24: synchronization validation hazards
- Synchronization validation on the menu replay reported 5525 `SYNC-HAZARD-WRITE-AFTER-WRITE`, mostly between compute dispatches. Not yet checked whether they are real or writes to separate parts of one buffer (comment 8041495908).
- Core validation reported 0 errors. Use a `vk_layer_settings.txt` with its own `log_filename`; without it the layer logged nothing at all, so an empty log proves nothing.

## Fixed in drafts, waiting for a game test

### 2026-12-27: coloured streaks and large coloured shapes across the menu
- Problem: PPSA08330, Kratos menu. Orange, blue and green lines and large shapes cross the picture, different in every frame.
- Cause: the particle compute program hands out output ranges with `ds_ordered_count`, which the console serves in launch order. The driver let the workgroups count in any order, so the first group of an emitter swapped out a wrong total, and draws read slots of other emitters. In two replays of one recording the draw count of one emitter was 36 and 1968.
- Fix: #291 counts one workgroup at a time, #292 adds the GDS base from `M0`, #293 lets 16 waves take turns. Since 2026-12-28 (owner's decision) that is the default in #293: device creation checks with small dispatches whether the device can do it and falls back to one workgroup at a time if a wave misses its turn there; a turn missed later stops the driver with a message. `APS5_NO_ORDERED_TURNS=1` forces one workgroup at a time. The check took 81 ms (median; 59 to 218 ms) over 247 device creations with the validation layer (GTX 1660 SUPER) and passed every time; its small programs do not prove that a heavy title program always gets its turn. The new default was not run in the game. All three are drafts.
- PRs: #291 (draft), #292 (draft), #293 (draft).
- Numbers (measured before that change, when the switch `APS5_ORDERED_TURNS=1` turned the turns on): with the three drafts and the switch, 3 of 3 replays are clean and their 36 particle draw counts are identical. In the running game (one run of 420 s each, GTX 1660 SUPER) 0 of 23 screenshots have streaks, against at least 9 of 31 on `main` at `c39ab6a14af`.
- Status: draft. The picture is checked in the game; the speed is not. The shader cache was cold in the run with the fix and warm on `main`, so its frame time and memory cannot be compared. One workgroup at a time was not run in the game after the merge with `main`, and 3 of 3 replays of it stopped at the 17,500 MiB memory guard.
- Not fixed by this: the black patch on the hand (1 of 23 screenshots in the run with the fix, without #355) and the vertical stretched stripes at the waist.
- Do not change: `ShaderDiskCache` `FormatVersion` is 128, 129 and 130 in the three drafts. `main` had reached the number #291 used while the stored layout differs, and git reports no conflict for that; check the number again at every merge.

### 2026-12-25: black patch on Kratos's hand
- Cause: compute queue `0x24` waits on counters that queue 0 resets at the start of each frame. A `WAIT_REG_MEM` whose label already matched at submission was remembered as passed while another queue still had a store to that label pending, so four waits passed too early in nearly every menu frame.
- Fix: #341 (draft) looks for unfinished stores to the label in every queue. #340 covers stores the recorder already holds; they do not touch the same code.
- Numbers: the new test `testLabelHeldWhileAnotherQueueResetsIt` fails 3 of 3 without the fix and passes 3 of 3 with it. Gemini's runs on `main` plus #341 show the hand clean.
- Review: Sonnet found one Major, not seen in game runs: a label store that already landed still counts until its submission completes, so a valid wait can block, and could hang if the label is reset first (comment 8093707739).
- Do not change: the debt fragment lists the cases #341 does not cover.

### 2026-12-24: large white glow over Kratos
- Cause: a host import makes Windows report every imported page as written, even when no byte changed. The rule in `StorageTexture::keepGuestNewer` that protects newer CPU writes ignored the "touched, not stored" mark and threw away the GPU result, up to a whole 33 MB image (comment 8042606077). GPU barrier order is not the cause: the glow stayed with all barrier switches set (comment 8041495908).
- Fix: #331 (draft).
- Numbers: in 50 replays where GPU results were dropped, 18 had the large glow; in 10 where nothing was dropped, none did.
- Merge order: #270 changed the same call; whichever merges second passes the new `storesOnly` argument.

### 2026-12-24: storage images lost while their own draw is built (small white ball)
- Cause: when the storage image cache is over budget, the first draw of a batch could evict one of its own images while the draw was still being prepared, and the GPU's result was thrown away (comment 8043637982).
- Fix: #332 (draft).
- Numbers: with presents counted, 0 of 6 replays lost results with #332, 6 of 6 without (5 to 99 lost results per run). The white ball appeared in the run with the most losses (comment 8055819065).

### 2026-12-24: blue smoke
- Cause: the game writes a depth plane with a compute shader and depth-tests particles against it. If the driver had evicted that storage image, the new depth surface started from the clear value instead of guest memory, so hidden particles were drawn (comment 8048042797).
- Fix: #333 (draft). Its first commit stopped rendering depth over read-only memory; Windows CI caught that and the second commit fixed it. No smoke in 12 runs after that.

### 2026-12-24: replay tool did not count presents
- Cause: `agc_frame_replay` never told the driver a frame was presented, so under memory pressure it released images still in use. Many replay-only differences came from this (comment 8048042797).
- Fix: #334 (draft). Replay evidence collected without it should be repeated.

### 2026-12-24: border colour errors with `APS5_BINDLESS_IMAGES=1`
- Cause: the bindless heap never read the border colour table, so every sampler using it was refused, with 22 to 28 errors per run.
- Fix: #335 (draft). The errors are gone in 6 of 6 replays; the picture of this scene does not change (comment 8055819065).
- Note: in the running game with `APS5_BINDLESS_IMAGES=1` the menu was not reached in 420 s, with stalls up to 103 s; cause unknown (comment 8059918038).

## Explained, nothing to fix in the drawing code

### 2026-12-25: stretched fur strips at Kratos's waist
- The draw has valid texture coordinates and samplers. About a third of its vertices hang low because the bone matrices the game wrote are already low, before any GPU work.
- With the guest clock slowed so each frame advanced about 34 ms, the strips shrank and the fur looked normal after about 48 frames (one run). At the normal 1.9 s per frame they stayed in all 14 shots of an earlier run (comment 8059918038).
- So the cure is speed, not a drawing fix. No switch tried removed the strips (comment 8040344283).

## Rejected

### before 2026-12-22: skipping `FlushDepthPlanes` for host-backed BDA resources
- Faster, but it drew thin diagonal white lines in an X, a green or yellow tint in Kratos's beard and wrong shoulder fur colours. See [performance.md](performance.md). Do not repeat it.

## Reference values

- Historical correct menu screenshot (owner's task, comment 7936047426): beard G/R about 0.64 to 0.66 and B/R about 0.44 to 0.51, shoulder G/R about 0.55 to 0.58. Diagnostic only; never put these values in code.
- Faults already known on `main` as of 2026-12-22 (comment 7952838646): black triangles, a purple or blue tint, thin blue or yellow lines. A broken picture at flip 181 also appears on builds from before #248, so #248 did not cause it (comment 7948494146).
