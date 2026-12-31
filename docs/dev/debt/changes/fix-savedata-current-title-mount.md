# libSceSaveData.native

## add Functional

- [sceSaveDataMount](../../../core/libs/prx/libSceSaveData.native/Export.cpp) (libSceSaveData.native and libSceSaveData) - the legacy mount wrapper uses the same single-title storage policy as `sceSaveDataMountInternal` and `sceSaveDataMountSys`. A missing or matching title ID opens the current title's save through `sceSaveDataMount3`. An unreadable `SceSaveDataTitleId` returns `SAVE_DATA_ERROR_PARAMETER` and another title returns `SAVE_DATA_ERROR_NOT_FOUND` before directory lookup or output writes. These are host policy choices. Cross-title storage, fingerprint verification and the console's error precedence for these inputs remain unverified.
