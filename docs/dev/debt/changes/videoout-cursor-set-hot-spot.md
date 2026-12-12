# libSceVideoOut

## change [sceVideoOutCursorEnable, sceVideoOutCursorDisable, sceVideoOutCursorSetImageAddress, sceVideoOutCursorSetPosition]

- [sceVideoOutCursorEnable, sceVideoOutCursorDisable, sceVideoOutCursorSetImageAddress, sceVideoOutCursorSetPosition, sceVideoOutCursorSetHotSpot, sceVideoOutCursorSet2xMagnify, sceVideoOutCursorIsUpdatePending, sceVideoOutSysCursorEnable, sceVideoOutSysCursorDisable, sceVideoOutSysCursorSetPosition, sceVideoOutSysCursorIsUpdatePending](../../../core/libs/prx/libSceVideoOut/src/Output.cpp) - no cursor is shown; non-null readable addresses in `CursorEnable`/`SysCursorEnable`/`CursorSetImageAddress` throw not-implemented. On PS5 (fw 12.70), open handle, no buffer registered: `CursorEnable`/`CursorSetImageAddress(handle, 0, NULL)` returned `0x80290002`, `CursorSetPosition(handle, 0, 100, 100)` and `CursorDisable(handle, 0)` returned `0`, all returned `0x8029000b` for handle `-1`; closed handle, index 1, other coords, `SetHotSpot`, `Set2xMagnify`, `IsUpdatePending`, `SysCursor*` unmeasured. Closes when: host cursor rendering is added.

