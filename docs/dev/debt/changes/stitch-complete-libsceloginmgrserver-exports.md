# libSceLoginMgrServer

## change [sceLoginMgrServerInitialize and sceLoginMgrServerIsRequestedCdlgClose]

- [sceLoginMgrServerInitialize and sceLoginMgrServerIsRequestedCdlgClose](../../../core/libs/prx/libSceLoginMgrServer/Export.cpp) (libSceLoginMgrServer) - `sceLoginMgrServerInitialize` tracks mutex-protected lifecycle state (`0x813E0002` on double-init) paired with `sceLoginMgrServerTerminate` (`0x813E0001` when uninitialized), and `sceLoginMgrServerIsRequestedCdlgClose(bool*)` writes the close-request flag via `GuestCopyOut` (`0x813E0003` on null or unwritable pointer) without requiring initialization. The `bool*` ABI and `0x813E0002`/`0x813E0003` codes have not been measured on a console. Closes when: measured on a PS5

## change [The answers before initialization]

- [The answers before initialization](../../../core/libs/prx/libSceLoginMgrServer/Export.cpp) (libSceLoginMgrServer) - `sceLoginMgrServerInitialize` and `sceLoginMgrServerTerminate` manage the mutex-protected initialization count, and `sceLoginMgrServerIsRequestedCdlgClose` queries the close-request flag without checking that count; the remaining 34 exports still return only `0x813E0001`. In firmware 13.42's `libSceLoginMgrServer.sprx` (SHA-256 `0312dff8c52048ddea216c15af57f90b4c081824d475f7e07aa1ba71449ec6f4`), read from disassembly and not run on a console, each of those exports locks the object at `0x10018` and returns `0x813E0001` while the count at `0x10028` is 0, whereas `sceLoginMgrServerIsRequestedCdlgClose` (`0x25b0`) has no such check.
