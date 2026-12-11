# libSceOpusSilkEnc

## add Functional

- [sceOpusSilkEncEncodeWithPriorityAndTimeout and sceOpusSilkEncEncodeFloatWithPriorityAndTimeout](../../../core/libs/prx/libSceOpusSilkEnc/Export.cpp) (libSceOpusSilkEnc) - encode synchronously through `libopus` for all timeout values (zero, finite and `0xFFFFFFFF`), leaving `batchId` untouched and ignoring `priority` for scheduling after validating 20 to 100. Guest `samples` and `data` pointers are checked with `GuestCopyIn_nid_no_patch`, `GuestWritable_nid_no_patch` and `GuestCopyOut_nid_no_patch` while preserving `errno`, throwing on inaccessible pointers as a host-safety fallback. Closes when: console timeout and `batchId` behaviour is measured or the library runs through our AJM
