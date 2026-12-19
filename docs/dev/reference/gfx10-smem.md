# gfx10.1 scalar memory stores and atomics

This note collects what LLVM's AMDGPU backend says about the scalar memory (SMEM) stores, scalar atomics and cache discards that gfx1013 has and RDNA2 does not. It is the source for decoding and translating them. Everything here comes from LLVM at tag `llvmorg-20.1.0`; AMD's RDNA ISA document was not reachable when this was written, so anything LLVM does not state is listed under "Not stated" and must not be guessed.

Sources (all at `llvmorg-20.1.0`):

- [AMDGPU.td](https://github.com/llvm/llvm-project/blob/llvmorg-20.1.0/llvm/lib/Target/AMDGPU/AMDGPU.td#L1668-L1720): `FeatureISAVersion10_1_Common` has `FeatureScalarStores` and `FeatureScalarAtomics`, and `FeatureISAVersion10_1_3` (gfx1013) builds on it. GFX10.3 (RDNA2) does not have them.
- [SMInstructions.td](https://github.com/llvm/llvm-project/blob/llvmorg-20.1.0/llvm/lib/Target/AMDGPU/SMInstructions.td): the pseudo instructions (lines 362-477) and the GFX10 encodings (lines 1189-1336).
- [AMDGPUAsmGFX10.rst](https://github.com/llvm/llvm-project/blob/llvmorg-20.1.0/llvm/docs/AMDGPU/AMDGPUAsmGFX10.rst#L1006) (SMEM table), the operand pages `gfx10_sdata_5e9fb5.rst`, `gfx10_sdata_90678d.rst`, `gfx10_sdata_c1aec6.rst`, `gfx10_sdata_6fbc49.rst`, `gfx10_sbase_020892.rst`, `gfx10_sbase_b0aa25.rst`, `gfx10_soffset_73dae7.rst` and `gfx10_soffset_0f304c.rst` in the same folder, and [AMDGPUModifierSyntax.rst](https://github.com/llvm/llvm-project/blob/llvmorg-20.1.0/llvm/docs/AMDGPUModifierSyntax.rst) (`glc`, `offset21s`, `offset20u`).

## Encoding

Two dwords, from `SMEM_Real_10Plus_common` and `SMEM_Real_gfx10` (SMInstructions.td lines 1192-1213):

| Bits | Field |
| --- | --- |
| 5:0 | `sbase` register number divided by 2 |
| 12:6 | `sdst` for loads; `sdata` for stores; for atomics `sdst` when GLC is set and `sdata` otherwise (they are the same register, lines 1225-1230 and 1289-1301) |
| 14 | DLC |
| 16 | GLC |
| 25:18 | opcode |
| 31:26 | `0x3d` |
| 52:32 | 21-bit immediate offset |
| 63:57 | `soffset` register; `null` (`SGPR_NULL`) when only the immediate is used |

## Operands

- `s_store_*` and `s_atomic_*`: `sbase` is a 64-bit address in 2 SGPRs. The register `soffset` is an unsigned byte offset; the immediate is a signed 21-bit byte offset (`offset21s`, -0x100000 to 0xFFFFF).
- `s_buffer_store_*` and `s_buffer_atomic_*`: `sbase` is a 128-bit buffer resource ("provides a base address, a size, and a stride"). `soffset` and the immediate are unsigned (`offset20u`, 0 to 0xFFFFF).
- Atomics: `sdata` is the input data. With GLC set, the same registers receive "the memory value before the operation". Sizes: 1 dword for the 32-bit forms, 2 for `_X2` and for `cmpswap`, 4 for `cmpswap_x2`.

## Opcodes

Stores (`FeatureScalarStores`): `s_store_dword` 0x10, `_dwordx2` 0x11, `_dwordx4` 0x12; `s_buffer_store_dword` 0x18, `_dwordx2` 0x19, `_dwordx4` 0x1a. Scratch loads and stores (0x05-0x07, 0x15-0x17) are LLVM-only for `FeatureScalarFlatScratchInsts` and are not in `tools/gfx1013_isa_forms.txt`.

Atomics (`FeatureScalarAtomics`), in the order swap, cmpswap, add, sub, smin, umin, smax, umax, and, or, xor, inc, dec:

| Family | 32-bit | 64-bit (`_X2`) |
| --- | --- | --- |
| `s_buffer_atomic_*` | 0x40-0x4c | 0x60-0x6c |
| `s_atomic_*` | 0x80-0x8c | 0xa0-0xac |

Cache: `s_dcache_discard` 0x28 and `s_dcache_discard_x2` 0x29 (`SM_Pseudo_Discards`, address operands only).

These match the decimal opcodes in `tools/gfx1013_isa_forms.txt`.

## Not stated

LLVM gives the encodings and operand roles only. It does not state:

- which half of the `cmpswap` data is the compare value and which the new value;
- the exact results of `inc`, `dec`, `smin`/`smax` and the other operations, beyond their names;
- how `s_buffer_*` forms apply the resource's size and stride (range checks, swizzle);
- what `s_dcache_discard` does to the data, or how stores and atomics order against the scalar data cache;
- whether the low address bits are ignored for misaligned accesses.

The vector `buffer_atomic_*` rules already in the recompiler are an analogy, not a source. An implementation that depends on one of these points needs AMD's ISA text, a hardware measurement, or another cited source, and must throw until it has one, as the DS src2 forms did.
