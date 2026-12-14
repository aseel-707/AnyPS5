# libSceSaveData.native

## add Functional

- [sceSaveDataMountInternal, sceSaveDataMountSys, sceSaveDataUmountSys, sceSaveDataDirNameSearchInternal](../../../core/libs/prx/libSceSaveData.native/Export.cpp) (libSceSaveData.native) - internal/system mount, unmount, and search variants reuse the host mount/search/slot machinery with checked guest copies and `errno` preservation; console privilege checks and transaction semantics are unmeasured. Closes when: measured on a PS5. Labels: console, tested.
- [sceSaveDataCheckBackupDataLight, sceSaveDataCheckBackupDataForCdlg, sceSaveDataCheckBackupDataInternal, sceSaveDataRestoreBackupDataForCdlg, sceSaveDataInitializeForCdlg, sceSaveDataShutdownStart](../../../core/libs/prx/libSceSaveData.native/Export.cpp) (libSceSaveData.native) - CommonDialog/internal backup check/restore, CommonDialog init, and shutdown-start delegate to the host backup and lifecycle state with durable restore-swap recovery on startup and retry; console-specific dialog privilege checks and async cancellation semantics are unmeasured. Closes when: measured on a PS5. Labels: console, tested.
