# shader

## change The 64-bit forms also scale the offset by 4

- [DS src2 operations](../../../core/shader/recompiler/Translation/src/MemoryInstructions/SharedMemoryInstructions.cpp) (`ds_*_src2_*`, GFX10.1 only) GDS and 64-bit forms with `offset1[7]` set throw, and console `gfx1013` behaviour is unverified (only desktop GFX10.1 `gfx1010` RX 5700 XT was measured). The 64-bit forms are not measured: they clear bits 2:0 of `A` and `B`, as [CLRX](https://github.com/CLRX/CLRX-mirror/blob/master/doc/GcnInstrsDs.md) gives for `DS_ADD_SRC2_U64`. The 32-bit forms skip misaligned `A`, read `DS[B]` non-atomically before updating `DS[A]`, and treat out-of-bounds `B` as 0: for `offset1[7]` clear, `B = A + 4 * sext(offset1[6:0]:offset0)`; for `offset1[7]` set (all 16 opcodes in wave32 and wave64), `A' = A[15:0]`, `A[17:16] != 0` skips, and `B = A'` when `A[31:16] == 0` else `A' + ((A[31:20] << 5) | 8)` unsigned, ignoring `offset[14:0]`. `ds_min_src2_f32`, `ds_max_src2_f32` and `ds_add_src2_f32` matched `ds_min_f32`, `ds_max_f32` and `ds_add_f32` on `gfx1010` across all 64 `FLOAT_MODE` `ieee`/`denorm32`/`round32`/`dx10_clamp` combinations.

## remove with the matching 32-bit atomic, so the read of `B` is not atomic
