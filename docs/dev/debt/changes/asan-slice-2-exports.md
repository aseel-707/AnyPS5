# libSceAddressSanitizer

## add Functional

- [ASan Slice 2 runtime init, shadow mapping, shadow setters, alloca poisoning, and load/store checks](../../../core/libs/prx/libSceAddressSanitizer/Export.cpp) (libSceAddressSanitizer) - implements 45 standard LLVM compiler-rt ASan exports (`__asan_init`, `__asan_init_v5`, `__asan_version_mismatch_check_v6..v8`, `__asan_get_shadow_mapping`, `__asan_alloca_poison`, `__asan_allocas_unpoison`, `__asan_set_shadow_00..07/f1/f2/f3/f5/f8`, `__asan_{load,store}{1,2,4,8,16,N}{,_noabort}`). Uses one interval poison map for alloca redzones and `__asan_set_shadow_*` (translating shadow addresses via `scale=3`, `offset=0x7fff8000` without reserving 16 TiB shadow memory; direct inline shadow accesses are not backed). Aborting checks call `GuestFault_nid_no_patch`; `_noabort` checks record violations and return, and recorded `_noabort` violations are never reported. Console-specific shadow offset and error report formatting remain unverified.
