# libc

## add Functional

- [std::__1::__fs::filesystem::__absolute](../../../core/libs/prx/libc/src/LibcxxFilesystemAbsolute.cpp) (libc) follows libc++ 18.1.8 [`__do_absolute` and `__current_path`](https://github.com/llvm/llvm-project/blob/llvmorg-18.1.8/libcxx/src/filesystem/operations.cpp#L65-L79); the console's libc++ version is unverified. A given `error_code` is cleared to 0 in the module's libc++ system category before the path is read. When guest `getcwd` fails, a non-null `error_code` receives its errno in the generic category and returns an empty path, while a null `error_code` throws `std::__1::__fs::filesystem::filesystem_error` (derived from `std::__1::system_error`) with the generic error code and input path. An unwritable `error_code` faults before the result is written.
