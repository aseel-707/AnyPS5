# libSceAddressSanitizer

## add Functional

- [Allocator, memory intrinsics, unaligned access, and poison tracking](../../../core/libs/prx/libSceAddressSanitizer/Export.cpp) (libSceAddressSanitizer) - Slice 1 delegates `__asan_malloc`/`free`/`calloc`/`realloc`/`memalign`/`aligned_alloc`/`posix_memalign`/`reallocalign` to the guest `libc` heap without quarantine delay or redzones, tracks poison state in a byte-exact interval map instead of an 8-byte-granule shadow mapping, and faults via `GuestFault_nid_no_patch` on null/unreadable/unwritable/poisoned accesses in `__asan_memcpy`/`memmove`/`memset`, `__sanitizer_unaligned_{load,store}{16,32,64}`, unwritable `__asan_posix_memalign` out-pointers, and invalid contiguous container bounds. Exact PS5 `libSceAddressSanitizer_nosubmission.prx` shadow granularity, quarantine, and fault semantics remain unmeasured on console. Closes when: measured on a PS5. Labels: console, tested.
