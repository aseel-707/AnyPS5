# libc

## add Functional

- [std::__1::locale](../../../core/libs/prx/libc/src/LibcxxLocale.cpp) (libc) - provides classic "C" facet objects for `ctype<char>`, `codecvt<char, char, __mbstate_t>`, `codecvt<char32_t, char, __mbstate_t>`, `collate<char>`, `messages<char>`, `numpunct<char>`, `numpunct<wchar_t>` (16-bit `wchar_t`) and `time_put<char, ostreambuf_iterator<char>>`. `global`, named and combining constructors are not exported, so the default constructor gives the classic locale. The ten exports follow [LLVM libc++ 17 locale.cpp](https://github.com/llvm/llvm-project/blob/llvmorg-17.0.6/libcxx/src/locale.cpp): a shared reference-counted implementation, "C" for classic, "*" after an install, `bad_cast` for an absent facet. The one-pointer object follows libc++ 17 `<__locale>`, not a console module; the implementation behind it is a host object. Null/unreadable locales, negative ids and invalid facets throw `invalid_argument`, where libc++ crashes or throws `length_error`.
