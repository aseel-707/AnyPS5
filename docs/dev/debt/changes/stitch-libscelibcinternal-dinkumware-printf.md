# libSceLibcInternal

## change `_Printf`, `_Putfld`, `_Putstr`, `_Puttxt`

- [Additional imported names](../../../core/libs/prx/libSceLibcInternal/Export.cpp) (libSceLibcInternal) - `_Plsw`, `_Pmsw`, `_Pow`, `_Quad`, `_Quadph`, `_Readloc`

## add Functional

- [_Litob, _Ldtob, _Genld, _Putfld, _Putstr, _Puttxt and _Printf](../../../core/libs/prx/libSceLibcInternal/PrintfInternals.cpp) (libSceLibcInternal) - follow the standard Dinkumware C99/C11 `<xstdio.h>` `_Pft` layout and formatting rules; exact console `libSceLibcInternal.sprx` struct offsets, prototypes, and edge-case behaviors are unverified on hardware. Unreadable or unwritable guest pointers throw `std::invalid_argument` while preserving `errno`, and incomplete `%` conversions throw instead of reading past the format terminator.
