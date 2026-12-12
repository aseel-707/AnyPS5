# libSceAddressSanitizer

## add Functional

- [Slice 7 sanitizer runtime, coverage, fiber, hooks, stats, and symbolization exports](../../../core/libs/prx/libSceAddressSanitizer/Export.cpp) (libSceAddressSanitizer) - console shadow memory, binary `.sancov` dump format, and DWARF file/line symbolization remain unimplemented for the 24 implemented Slice 7 exports (`__asan_get_alloc/free_stack`, `__asan_malloc_stats`, `__asan_option_detect_stack_use_after_return`, `__asan_print_accumulated_stats`, `__asan_update_allocation_context`, `__sancov_default_options`, `__sanitizer_cov_*`, `__sanitizer_dump_*`, `__sanitizer_*_switch_fiber`, `__sanitizer_malloc/free_hook`, `__sanitizer_get_unmapped_bytes`, `__sanitizer_*_report_path`, `__sanitizer_ptr_cmp/sub`, `__sanitizer_print_stack_trace`, `__sanitizer_symbolize_*`). Closes when: verified on PS5.
