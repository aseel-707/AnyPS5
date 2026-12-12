# libSceNpEulaDialog

## remove [sceNpEulaDialogCheckVersion and sceNpEulaDialogCheckVersionAbort]

## add Functional

- [sceNpEulaDialogCheckVersion](../../../core/libs/prx/libSceNpEulaDialog/Export.cpp) (libSceNpEulaDialog) - offline only, not measured on a console: after checking initialization (`0x80B80003`), `value <= 0` or null/unreadable `callback` (`0x8055A800`, preserving host `errno` via `GuestReadable_nid_no_patch` as a host-safety fallback), and `sceUserServiceIsLoggedIn(userId)` (`USER_SERVICE_ERROR_NOT_INITIALIZED` / `USER_SERVICE_ERROR_NOT_LOGGED_IN`), returns `SCE_NP_ERROR_SIGNED_OUT` (`0x80550006`) without spawning a callback thread because there is no PlayStation Network. `sceNpEulaDialogCheckVersionAbort(void)` returns `0x80B80003` before `sceNpEulaDialogInitialize` and `0x80B80006` otherwise, as no check request runs.
