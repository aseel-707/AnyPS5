# libSceAddressSanitizer

## add Functional

- [Fake stack exports (__asan_stack_malloc_0..10, __asan_stack_malloc_always_0..10, __asan_stack_free_0..10, __asan_get_current_fake_stack, __asan_addr_is_in_fake_stack, __asan_destroy_fake_stack)](../../../core/libs/prx/libSceAddressSanitizer/Export.cpp) (libSceAddressSanitizer) - unmeasured on PS5 hardware: PS5 fake-stack slab layout, frame quarantine, shadow-memory poisoning on stack frames, `__asan_destroy_fake_stack` signature/arguments, and cross-thread free rules remain unverified; frames are backed by per-thread aligned guest heap allocations and freed immediately on `__asan_stack_free_*`, and `__asan_addr_is_in_fake_stack` returns the frame begin address rather than a real stack pointer and its no-partial-write preflight assumes stable output buffer mappings during the call (concurrent unmapping between the two `GuestCopyOut_nid_no_patch` calls is not transactional). Closes when: measured on a PS5.
