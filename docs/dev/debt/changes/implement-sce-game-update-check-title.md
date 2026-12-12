# libSceGameUpdate

## remove [sceGameUpdateCheckTitle]

## add Silent stubs

- [sceGameUpdateCheckTitle](../../../core/libs/prx/libSceGameUpdate/Export.cpp) (libSceGameUpdate) - validates requestId, titleId, param, result, initialization, and abort state, then answers no update (`found` and `addcont_found` cleared, the rest untouched, return 0) without contacting the patch service, matching `sceGameUpdateCheck`. Unreadable/unwritable guest pointers return `0x80412803` instead of faulting the host; exact console signature, titleId validation, and offline answers are unmeasured. Closes when: measured on a PS5
