# libcairo

## change [GlyphDrawing.cpp]

- [GlyphDrawing.cpp](../../../core/libs/prx/libcairo/GlyphDrawing.cpp) - console behaviour of `cairo_show_glyphs` and `cairo_glyph_path` is unmeasured. They copy guest glyph arrays in bounded chunks while preserving `errno`, call `GuestFault_nid_no_patch` on a null context or unreadable glyph array, and forward to bundled Cairo 1.18.0. Without a FreeType backend, toy faces fall back to Cairo's twin font, so glyph shapes and paths differ from the console. On 32-bit `unsigned long` hosts, glyph indices above `ULONG_MAX` throw.

## change [FreeType font faces from patterns]

- [FreeType font faces from patterns](../../../core/libs/prx/libcairo/src/FtFontFace.cpp) follow Cairo 1.18.0 [cairo-ft-font.c](https://gitlab.freedesktop.org/cairo/cairo/-/blob/1.18.0/src/cairo-ft-font.c) through the guest Fontconfig and `access` exports. A pattern's `ftface`, else a readable `file` and its `index`, together with derived load flags and options, look up the face cache; an unreadable file gives the file-not-found nil face, and a pattern with neither keeps a copy. A null pattern or null `ftface` calls `GuestFault_nid_no_patch` because Cairo dereferences it. Console behaviour is unmeasured.
