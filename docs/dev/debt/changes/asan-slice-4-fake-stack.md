# libSceAddressSanitizer

## add Functional

- [Fake stack exports (__asan_stack_malloc_0..10, __asan_stack_malloc_always_0..10, __asan_stack_free_0..10, __asan_get_current_fake_stack, __asan_addr_is_in_fake_stack, __asan_destroy_fake_stack)](../../../core/libs/prx/libSceAddressSanitizer/Export.cpp) (libSceAddressSanitizer) - unmeasured on PS5 hardware: PS5 fake-stack slab layout, frame quarantine, shadow-memory poisoning, and `__asan_destroy_fake_stack` signature/arguments remain unverified; frames are backed by per-thread aligned guest heap allocations reserving the final pointer-sized word for the release flag, reclaimed or reused on subsequent allocations when cleared, freed only by the owning thread on `__asan_stack_free_*`, and `__asan_addr_is_in_fake_stack` returns frame begin (no-partial-write preflight assumes stable mappings). Closes when: measured on a PS5.
