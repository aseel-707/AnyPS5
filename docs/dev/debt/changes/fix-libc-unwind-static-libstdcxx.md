# libc

## add Functional

- [Linux static-libstdc++ host unwinding](../../../core/libs/prx/libc/src/exception/Unwind.cpp) (libc) - on Linux, `_Unwind_RaiseException`, `_Unwind_Resume`, and `_Unwind_Resume_or_Rethrow` delegate non-native exceptions encountering an unknown personality (and `_Unwind_DeleteException` delegates GNU C++ exceptions) to `libgcc_s.so.1`, so host libraries with a private `libstdc++` (such as Vulkan layers linked with `-static-libstdc++`) can throw and catch internally while `libc.prx` is loaded with `RTLD_GLOBAL`. Unwinding such an exception out of that library across guest or `libc.prx` frames that carry `libc.prx`'s personality remains unsupported, because `libgcc_s.so.1` passes its own `_Unwind_Context` layout rather than `libc.prx`'s.
