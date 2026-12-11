# libScePadTracker

## change [scePadTrackerCalibrate, scePadTrackerInit, scePadTrackerReadState, scePadTrackerTerm and scePadTrackerUpdate]

- [scePadTrackerInit, scePadTrackerCalibrate and scePadTrackerTerm](../../../core/libs/prx/libScePadTracker/Export.cpp) (libScePadTracker) - follow firmware 13.42 ([reading and harness run](https://github.com/boykopovar/AnyPS5/issues/21753#issuecomment-6932874919), not on a console). `Init(void* memA, void* memB, int32_t a, int32_t b)` returns `0x80c40003` for memory that is null or not 16 KiB aligned or `a` outside 0-6 or `b` outside 0-7, then `0x80c40002` when initialized, else 0. The console then sets up its camera tracker and ignores the result; nothing here tracks, and `Term` doesn't reset the pads' light bars as the console's does. `Calibrate(void)` and `Term(void)` return `0x80c40001` before `Init`, else 0

## add Unknown function info

- [scePadTrackerReadState and scePadTrackerUpdate](../../../core/libs/prx/libScePadTracker/Export.cpp) (libScePadTracker) - `ReadState(int32_t handle, void* state)` returns `0x80c40001` before `Init`, `0x80c40003` for a null or unwritable `0x18`-byte `state`, and `0x80c40004` when `handle` is not in the active handle table (including `handle <= 0`). `Update(const void* data)` returns `0x80c40001` before `Init`, `0x80c40003` for a null or unreadable `0x40`-byte record, else copies the record and returns 0 without camera-based pad tracking. Closes when: camera tracker fields and console behaviour for unwritable buffers are verified on a PS5

## add Silent stubs

- [scePadTrackerUpdate](../../../core/libs/prx/libScePadTracker/Export.cpp) (libScePadTracker) - after checking initialization and copying the `0x40`-byte input record into local state, returns 0 without a live camera/controller tracking backend, so `trackedHandles` is never populated and `scePadTrackerReadState` continues to return `0x80c40004` (`HANDLE_NOT_FOUND`). Closes when: camera-based pad tracking populates tracked handle state
