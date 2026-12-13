# libSceIcu

## add Functional

- [ICU trace, numbering system, IDNA UTS46, locale display names, and line orientation exports](../../../core/libs/prx/libSceIcu/Trace.cpp) (`utrace_*`, `unumsys_*`, `uidna_*`, `uldn_*`, `uloc_getLineOrientation`) are backed by vendored ICU 78.1 (`uts46.nrm` embedded via `cmake/Icu.cmake`). `utrace_setFunctions` and `utrace_getFunctions` currently dispatch explicit guest `utrace_entry` / `utrace_exit` / `utrace_data` calls through `libSceIcu`'s private callback table and do not yet subscribe to vendored ICU's internal trace hooks. Console ICU 68.2 ABI details, callback edge cases, and localized resource data have not been verified on hardware.
- [Invalid guest pointers and unregistered handles](../../../core/libs/prx/libSceIcu/FieldPositionIterator.cpp) in `ufieldpositer_*`, `ulistfmt_*`, `ureldatefmt_*`, `unorm2_close`, `uset_close`, `uloc_getDefault`, `uloc_setDefault`, and `uloc_getTableStringWithFallback` raise `GuestFault_nid_no_patch` while preserving `errno`; hardware fault behavior for foreign handles has not been verified.
