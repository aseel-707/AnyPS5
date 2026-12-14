# libSceAddressSanitizer

## add Functional

- [__ubsan_default_options, __ubsan_current_error_report, __ubsan_current_error_report_size, __ubsan_get_current_report_data, __ubsan_handle_*](../../../core/libs/prx/libSceAddressSanitizer/Export.cpp) (libSceAddressSanitizer) - PS5 console UBSan report formatting, `UBSAN_OPTIONS` parsing, per-location deduplication, suppression lists, and `_abort` termination semantics are unmeasured; the implementation follows LLVM compiler-rt x86_64 descriptor layouts, records mutex-protected formatted reports in fixed buffers, and faults through `GuestFault_nid_no_patch` on `_abort` handlers, `builtin_unreachable`, `missing_return`, or unreadable/unwritable guest pointers. Closes when: measured on a PS5
