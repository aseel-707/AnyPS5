# libfreetype

## add Functional

- [FT_Gzip_Uncompress guest pointers](../../../core/libs/prx/libfreetype/src/Gzip.cpp) (libfreetype) copies `outputLength`, `input` (in 4 KiB chunks after `GuestReadable` preflight) and `output`, and reads each memory callback via `GuestCopyIn`/`GuestCopyOut`, preserving `errno`. An unreadable `outputLength` or `input`, an unreadable or null `alloc`, `free` or `realloc` read when FreeType 2.15.0 calls it, and an unwritable `output` or `outputLength` call `GuestFault_nid_no_patch`, because [ftgzip.c](https://github.com/freetype/freetype/blob/37515cf56ba3349656049edbed89ffc6f6466f2d/src/gzip/ftgzip.c#L710-L770) dereferences `*output_len` first and `inflateInit2` always allocates through `alloc`; `realloc` is never read. Output and length written before a faulting `free` (or faulting `outputLength`) are written first. Host allocation failure returns `FT_Err_Out_Of_Memory`.
