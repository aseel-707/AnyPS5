# libSceFreeType

## add Functional

- [FT_Done_FreeType unregistered library handles](../../../core/libs/prx/libSceFreeType/Export.cpp) (libSceFreeType) - `FT_Done_FreeType` checks the live library registry before dereferencing the handle and returns `FT_Err_Invalid_Library_Handle` for unregistered, already-freed, or unmapped pointers; console behavior on non-null invalid library handles is unverified. Disposing a library created with `FT_New_Library` still throws (`NotImplemented_nid_no_patch`).
- [FT_Library_SetLcdFilter, FT_Library_SetLcdFilterWeights guest faults](../../../core/libs/prx/libSceFreeType/src/LcdFilter.cpp) (libSceFreeType) - when subpixel rendering is enabled, unreadable or misaligned `library` handles and unreadable `weights` buffers raise a guest fault while preserving `errno`; console behavior on faulted pointers is unverified.
