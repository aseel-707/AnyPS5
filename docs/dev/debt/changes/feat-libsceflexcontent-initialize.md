# libSceFlexContent

## add Silent stubs

- [sceFlexContentInitialize](../../../core/libs/prx/libSceFlexContent/Export.cpp) (libSceFlexContent) - tracks local initialization state and returns `0` (or `0x81B60002` if already initialized) without creating an IPMI client backend; `sceFlexContentTerminate` resets that local state (`0` when initialized, `0x81B60001` when not).

## change [12 exports (5 without a known name, bound by NID)]

- [12 exports (5 without a known name, bound by NID)](../../../core/libs/prx/libSceFlexContent/Export.cpp) (libSceFlexContent) - every function export of `libSceFlexContent.sprx` from the firmware 13.60 export table, names from aerolib.csv only where `tools/nid_names.py` `compute_nid` reproduces the NID. Signatures, parameter layouts and IPMI service protocols for the non-lifecycle exports remain unknown.

## change [sceFlexContentTerminate, sceFlexContentMount, sceFlexContentGetDownloadProgress, sceFlexContentDelete, sceFlexContentGetLatestVersion, sceFlexContentGetInstalledVersion and the 5 NID-bound exports]

- [sceFlexContentTerminate, sceFlexContentMount, sceFlexContentGetDownloadProgress, sceFlexContentDelete, sceFlexContentGetLatestVersion, sceFlexContentGetInstalledVersion and the 5 NID-bound exports](../../../core/libs/prx/libSceFlexContent/Export.cpp) (libSceFlexContent) - pre-init `0x81B60001` is from firmware 13.42 disassembly; post-init behaviour (including `0x81B60002` on double init and the 10 deferred exports throwing through `NotImplemented_nid_no_patch` once initialized) is not measured on a console.
