# libfreetype

## add Functional

- [FT_Gzip_Uncompress guest pointers](../../../core/libs/prx/libfreetype/src/Gzip.cpp) (libfreetype) preflights `input` readability and `output`/`outputLength` writability, reads `input` in 4 KiB chunks, and copies `memory`, `outputLength`, `input`, and `output` through `GuestCopyIn`/`GuestCopyOut`, returning `FT_Err_Invalid_Argument` with `errno` preserved on invalid or read-only guest addresses instead of dereferencing them on the host.
