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

### 2026-12-25: black patch on Kratos's hand
- Cause: compute queue `0x24` waits on counters that queue 0 resets at the start of each frame. A `WAIT_REG_MEM` whose label already matched at submission was remembered as passed while another queue still had a store to that label pending, so four waits passed too early in nearly every menu frame.
- Fix: #341 (draft) looks for unfinished stores to the label in every queue. #340 covers stores the recorder already holds; they do not touch the same code.
- Numbers: the new test `testLabelHeldWhileAnotherQueueResetsIt` fails 3 of 3 without the fix and passes 3 of 3 with it. Gemini's runs on `main` plus #341 show the hand clean.
- Review: Sonnet found one Major, not seen in game runs: a label store that already landed still counts until its submission completes, so a valid wait can block, and could hang if the label is reset first (comment 8093707739).
- Do not change: the debt fragment lists the cases #341 does not cover.
- 2026-12-27, replacement for #341, off by default (`APS5_CROSS_QUEUE_LABEL_WAITS=1`): the driver counts, per label dword and queue, the stores that are submitted but not executed. A wait is remembered as passed only when no queue has one ahead and the newest executed store has landed or satisfies it.
- Why not #341 as it is: it accepts a satisfying value another queue stored in an earlier frame, so the wait still passes early. The counting follows the track C proposal in #352, but under the existing label store lock instead of separate atomics, because every executed label store already takes it.
- Numbers for the replacement: `agc_driver_cross_queue_label_waits` and `agc_driver_unlanded_label_reset` fail 3 of 3 with the switch off and pass 3 of 3 with it on. A single-threaded timing of the counting alone, with 600 label stores and 600 waits per flip, takes about 0.21 ms per flip; lock contention and the waits that now block correctly are not in it.
- Game test of the replacement (#355), 2026-12-28: black patch in 0 of 484 menu screenshots with the switch on and in 4 of 298 with it off, two runs of 420 s each in the order on, off, off, on, on a GTX 1660 SUPER, together with #291, #292 and #293 and `APS5_ORDERED_TURNS=1` so that streaks do not hide the hand. The patch came in both runs with the switch off, only among the first 24 menu screenshots, and the light fog behind Kratos is missing in the same frames. Take a screenshot at nearly every flip to test this; one every 10 s misses it.
- Game runs of the replacement (2026-12-27, two alternating runs per side plus a warm-up with the switch on): the patch shows in 1 of 46 usable screenshots with the switch off and 0 of 65 with it on, too few to prove the fix. Frames 180 to 300 were about 10% slower with it on, within the run-to-run noise seen so far. Heavy whole-screen corruption: 2 of 48 off, 6 of 71 on; it also appears without the change, and a link is not ruled out.
- Merge with the 2026-12-27 upstream sync: `main` now hands the label writes of a submission to the tail or rewritten commands it runs, and back, so the store counts follow that one list. Counting the handed-over writes a second time leaves them counted for ever; `agc_driver_commands_written_after_submit_label_waits` checks that no count is left.
- Test trap: a driver test mode that has run no dispatch has no device yet, so its labels are stored by the CPU; run `testHeaderWithoutProgramAddress` first when a test needs a label recorded on the GPU.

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
