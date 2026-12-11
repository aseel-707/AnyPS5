# libSceLibcInternal

## add Functional

- [`_Getfld`, `_Getfloat`, `_Getint` and `_Getstr`](../../../core/libs/prx/libSceLibcInternal/ScanfHelpers.cpp) (libSceLibcInternal) are not verified against `libSceLibcInternal.sprx` or measured on a console. The `_Sft` layout (`DinkumScanfState`, 80 bytes on LP64) and `GET`/`UNGET`/`GETN`/`UNGETN` callback protocol follow Dinkumware C99/C11 `xstdio.h`. Only the C locale is supported (ASCII whitespace and `.` decimal point, no multibyte state or thousands separator); wide `%lc`/`%ls`/`%l[` zero-extend single bytes to 16-bit `char16_t`. Null, unreadable or unwritable guest data pointers (and a null `pfn` callback) throw `std::invalid_argument` instead of faulting. Closes when: verified against console `libSceLibcInternal.sprx`.
