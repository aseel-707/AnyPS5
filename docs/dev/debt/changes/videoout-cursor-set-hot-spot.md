# libSceVideoOut

## change [sceVideoOutCursorEnable, sceVideoOutCursorDisable, sceVideoOutCursorSetImageAddress, sceVideoOutCursorSetPosition]

- [sceVideoOutCursorEnable, sceVideoOutCursorDisable, sceVideoOutCursorSetImageAddress, sceVideoOutCursorSetPosition, sceVideoOutCursorSetHotSpot, sceVideoOutCursorSet2xMagnify, sceVideoOutCursorIsUpdatePending, sceVideoOutSysCursorEnable, sceVideoOutSysCursorDisable, sceVideoOutSysCursorSetPosition, sceVideoOutSysCursorIsUpdatePending](../../../core/libs/prx/libSceVideoOut/src/Output.cpp) - tracks per-port cursor state (enabled, readable image address, position, hot spot, 2x magnify, pending update cleared on vblank) for indices 0-1 without rendering a host cursor overlay. Measured on PS5 (fw 12.70): handle -1 returns 0x8029000b, null image address returns 0x80290002, and `CursorSetPosition`/`CursorDisable` return 0; index 1, `IsUpdatePending`, `Set2xMagnify`, `SysCursor*`, and `GuestReadable_nid_no_patch` probing are unmeasured. Closes when: host cursor rendering and console measurements are complete.

