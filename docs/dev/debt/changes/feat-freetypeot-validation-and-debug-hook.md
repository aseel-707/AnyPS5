# libSceFreeTypeOt

## add Unknown function info

- [FT_OpenType_Validate, FT_OpenType_Free, FT_TrueTypeGX_Validate, FT_TrueTypeGX_Free](../../../core/libs/prx/libSceFreeTypeOt/src/Validation.cpp) (libSceFreeTypeOt, `g8eLxL9VAhU`, `C-PpdS5zris`, `4+SScYDT5Pg`, `4xG87W9dTSg`) - console prototypes are unverified; follows bundled FreeType 2.15.0 `ftotval.c`/`ftgxval.c` and registers `otv_module_class`/`gxv_module_class` on demand (system FreeType modules apply under `ANYPS5_USE_SYSTEM_DEPS=ON`).
- [FT_Set_Debug_Hook](../../../core/libs/prx/libSceFreeTypeOt/src/Library.cpp) (libSceFreeTypeOt, `uK7vGxAQVxM`) - console prototype is unverified; forwards to bundled FreeType 2.15.0 `FT_Set_Debug_Hook` (any `FT_DEBUG_HOOK_TRUETYPE` callback receives host FreeType 2.15.0's `TT_ExecContext` layout).
