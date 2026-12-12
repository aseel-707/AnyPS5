# libSceUserService

## change [sceUserServiceSetForegroundUser]
- [sceUserServiceSetForegroundUser](../../../core/libs/prx/libSceUserService/Export.cpp) (libSceUserService) - updates the in-memory foreground user ID for logged-in users (`0x80960009` if not logged in) and falls back to the first connected user on disconnect; console error precedence and cross-process shell foreground state are unmeasured.

## add Functional
- [Slice 1 per-user profile and settings exports](../../../core/libs/prx/libSceUserService/Export.cpp) (libSceUserService) - 34 per-user profile, privacy, controller, input, and audio settings getters/setters store values in memory per user slot rather than `libSceRegMgr`; defaults, value ranges, and returning `USER_SERVICE_ERROR_INVALID_ARGUMENT` with caller `errno` preserved on unwritable/unreadable guest pointers are host-safety fallbacks not measured on a console.
