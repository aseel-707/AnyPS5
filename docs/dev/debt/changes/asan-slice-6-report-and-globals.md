# libSceAddressSanitizer

## add Functional

- [__asan_report_exp_load1..16/__asan_report_exp_store1..16/__asan_report_exp_load_n/__asan_report_exp_store_n](../../../core/libs/prx/libSceAddressSanitizer/Export.cpp) (libSceAddressSanitizer) - experimental report exports record a thread-safe host-side last-error-report snapshot, invoke any callback set by `__asan_set_error_report_callback`, return cleanly for `_noabort` variants, and terminate via `GuestFault_nid_no_patch` instead of `_exit`/`SIGABRT` for aborting variants. Closes when: measured on a PS5
- [__asan_register_globals/__asan_register_elf_globals/__asan_register_image_globals/__asan_locate_address/__asan_describe_address](../../../core/libs/prx/libSceAddressSanitizer/Export.cpp) (libSceAddressSanitizer) - globals registration, dynamic-init state (`__asan_before_dynamic_init`/`__asan_after_dynamic_init`/`__asan_handle_no_return`), and address lookup/description use a host-side table rather than real shadow-memory redzone poisoning; exact PS5 report formatting and struct ABI remain unverified. Closes when: measured on a PS5
