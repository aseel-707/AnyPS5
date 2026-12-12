# libSceAddressSanitizer

## add Functional

- [__asan_exp_{load,store}{1,2,4,8,16,N}[_noabort] and __asan_report_{load,store}{1,2,4,8,16,_n}[_noabort]](../../../core/libs/prx/libSceAddressSanitizer/Export.cpp) (libSceAddressSanitizer) - PS5 shadow-memory poison checks, `exp` experiment-ID semantics, console report formatting/callbacks, register/stack capture, and console abort/fault behavior are unmeasured on PS5. `__asan_exp_*` validates guest readability (accounting for armed read traps) or writability and records violation metadata, faulting via `GuestFault_nid_no_patch` on aborting variants; `__asan_report_*` records violation metadata and faults via `GuestFault_nid_no_patch` on aborting variants while `_noabort` variants return cleanly. Closes when: measured on a PS5.
