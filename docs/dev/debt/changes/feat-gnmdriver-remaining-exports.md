# libSceGnmDriver

## add Unknown function info

- [sceGnmInsertSetColorMarker](../../../core/libs/prx/libSceGnmDriver/Export.cpp) (libSceGnmDriver, PS4) - writes the `0x6875000f` color marker NOP packet matching `sceGnmInsertPushColorMarker` (`0x6875000e`) and shadPS4's PS4 packet layout, returning -1 on null, unreadable, unwritable, or mismatched-size inputs without modifying `errno`. Not measured on a console.
- [sceGnmDrawIndexMultiInstanced, sceGnmDrawOpaqueAuto](../../../core/libs/prx/libSceGnmDriver/Export.Draw.cpp) (libSceGnmDriver, PS4) - mode-aware writers using `sceKernelIsNeoMode` for the Neo initiator bits (`0xe0000000`) while keeping the GCN `DmaIndex` (`0x80`) and `UseOpaque` (`0x40`) bits, matching `libSceGnmDriverForNeoMode` (PS4 10.71 disassembly) in Neo mode and leaving unused NOP payload words untouched. Not measured on a console.

## add Functional

- [Remaining unimplemented GNM exports](../../../core/libs/prx/libSceGnmDriver/Export.cpp) (libSceGnmDriver, PS4) - `sceGnmDebugHardwareStatus`, `sceGnmDisableMipStatsReport`, `sceGnmRequestMipStatsReportAndReset`, `sceGnmSetupMipStatsReport`, `sceGnmGetEqTimeStamp`, and `sceGnmRequestFlipAndSubmitDone` still throw `NotImplemented_nid_no_patch`: debug dumps and mip-stats hardware reports are absent from the AGC/Vulkan backend, AGC EQ delivery does not populate GPU timestamps in `KernelEvent.data`, and `sceGnmRequestFlipAndSubmitDone`'s ABI signature and errors are unverified.
