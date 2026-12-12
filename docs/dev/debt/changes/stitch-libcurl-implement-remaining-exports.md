# libcurl

## add Functional

- [`curl_m*printf` / `curl_mv*printf`](../../../core/libs/prx/libcurl/src/MPrintf.cpp) - console formatting specifics remain unverified. Adapted from [lib/mprintf.c](https://github.com/curl/curl/blob/801bd5138ce31aa0d906fa4e2eabfc599d74e793/lib/mprintf.c) using SysV x86-64 `VaList`, LP64 `long`/`%ln` widths, guest `FileStream` I/O, and the active guest allocator for `curl_maprintf`/`curl_mvaprintf`.

## remove [`curl_maprintf`]

## remove [`curl_mfprintf`]

## remove [`curl_mprintf`]

## remove [`curl_msnprintf`]

## remove [`curl_msprintf`]

## remove [`curl_mvaprintf`]

## remove [`curl_mvfprintf`]

## remove [`curl_mvprintf`]

## remove [`curl_mvsnprintf`]

## remove [`curl_mvsprintf`]
