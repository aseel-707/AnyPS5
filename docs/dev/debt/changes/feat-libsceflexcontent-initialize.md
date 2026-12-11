# libSceFlexContent

## change [12 exports (5 without a known name, bound by NID)]

- [12 exports (5 without a known name, bound by NID)](../../../core/libs/prx/libSceFlexContent/Export.cpp) (libSceFlexContent) - every function export of `libSceFlexContent.sprx` from the firmware 13.60 export table, names from aerolib.csv only where `tools/nid_names.py` `compute_nid` reproduces the NID. Signatures, parameter layouts and IPMI service protocols for the non-lifecycle exports remain unknown.

## change [sceFlexContentTerminate, sceFlexContentMount, sceFlexContentGetDownloadProgress, sceFlexContentDelete, sceFlexContentGetLatestVersion, sceFlexContentGetInstalledVersion and the 5 NID-bound exports]

- [sceFlexContentInitialize, sceFlexContentTerminate, sceFlexContentMount, sceFlexContentGetDownloadProgress, sceFlexContentDelete, sceFlexContentGetLatestVersion, sceFlexContentGetInstalledVersion and the 5 NID-bound exports](../../../core/libs/prx/libSceFlexContent/Export.cpp) (libSceFlexContent) - `sceFlexContentInitialize` and `sceFlexContentTerminate` track local initialization state (`0x81B60001` when not initialized, `0x81B60002` when already initialized) without an IPMI client; the remaining 10 exports return `0x81B60001` before initialization and throw `std::runtime_error` once initialized. Pre-init `0x81B60001` is from firmware 13.42 disassembly; post-init behaviour is not measured on a console.
