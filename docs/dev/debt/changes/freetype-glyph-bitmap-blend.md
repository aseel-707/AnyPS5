# libfreetype

## change [FT_Bitmap_Blend]

- [FT_Bitmap_Blend](../../../core/libs/prx/libfreetype/src/BitmapBlend.cpp): Console signature is unmeasured. Guest bitmaps use the host layout and blend via pinned [ftbitmap.c](https://github.com/freetype/freetype/blob/37515cf56ba3349656049edbed89ffc6f6466f2d/src/base/ftbitmap.c#L765-L1039). Source/target records, target offset and source pixels (4 KiB chunks) are copied safely; glyph-slot targets sync their host slot via the `FT_Bitmap_Copy` owner registry, and buffers use the library's host allocator. Unreadable or unwritable records, offsets or pixels return `FT_Err_Invalid_Argument` without calling FreeType (host-boundary validation, not console-measured). Offsets outside host `FT_Pos` on Windows and unreadable library handles also return `FT_Err_Invalid_Argument`.
