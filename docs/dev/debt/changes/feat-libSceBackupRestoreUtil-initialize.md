# libSceBackupRestoreUtil

## change [sceBackupRestoreUtilInitialize and sceBackupRestoreUtilTerminate]

- [sceBackupRestoreUtilInitialize and sceBackupRestoreUtilTerminate](../../../core/libs/prx/libSceBackupRestoreUtil/Export.cpp) (libSceBackupRestoreUtil) - `sceBackupRestoreUtilInitialize` validates a `BackupRestoreUtilInitParam` (`size == 0x10`, `reserved == 0`) via `GuestCopyIn_nid_no_patch`, tracks thread-safe initialization state, and returns `0x81300001` on double initialization or `0x81300002` on null, unreadable, or invalid parameters; `sceBackupRestoreUtilTerminate` clears the state and returns `0`. While initialized, the other 19 exports return `0x81300003` instead of performing console backup/restore IPC. Parameter layout and initialized-state error codes are not verified against a console.
