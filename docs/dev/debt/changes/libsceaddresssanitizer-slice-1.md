# libSceAddressSanitizer

## add Functional

- [Allocator, memory intrinsics, unaligned access, and poison tracking](../../../core/libs/prx/libSceAddressSanitizer/Export.cpp) (libSceAddressSanitizer) - Exact PS5 `libSceAddressSanitizer_nosubmission.prx` shadow granularity, quarantine, redzone, and fault semantics are unmeasured on console. Slice 1 delegates the ASan allocator exports to the shared guest `libc` heap without quarantine, redzones, or post-free poison (so non-ASan `libc` reuse does not fault), tracks poison in a byte-exact interval map rather than an 8-byte-granule shadow mapping, and faults via `GuestFault_nid_no_patch` on null/inaccessible/poisoned ranges in `__asan_memcpy`/`memmove`/`memset`, on null/inaccessible guest memory in `__sanitizer_unaligned_{load,store}{16,32,64}`, on unwritable `__asan_posix_memalign` out-pointers, and on invalid contiguous container bounds. Closes when: measured on a PS5. Labels: console, tested.
