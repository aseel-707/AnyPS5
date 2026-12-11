# libSceBackupRestoreUtil

## add Silent stubs

- [sceBackupRestoreUtilInitialize](../../../core/libs/prx/libSceBackupRestoreUtil/Export.cpp) (libSceBackupRestoreUtil) - validates an assumed 16-byte `BackupRestoreUtilInitParam` (`size == 0x10`, `reserved == 0`) via `GuestCopyIn_nid_no_patch` and tracks local mutex-protected initialization state (`0x81300001` on double init, `0x81300002` on null/unreadable/invalid input) without performing console backup/restore IPC; initialized calls to the other 19 exports throw via `NotImplemented_nid_no_patch(__func__)`. Closes when: verified against PS5 console disassembly or runtime behaviour.

## change [sceBackupRestoreUtilInitialize and sceBackupRestoreUtilTerminate]

- [sceBackupRestoreUtilInitialize and sceBackupRestoreUtilTerminate](../../../core/libs/prx/libSceBackupRestoreUtil/Export.cpp) (libSceBackupRestoreUtil) - names and NIDs are present in the [PS5 3.20 export inventory](https://github.com/DNNDHH/PS5-3.20_Libs/blob/b2a77c09cd71c01f34c790cfbe98c751a13262ad/libSceBackupRestoreUtil.c), but their prototypes are unverified. `sceBackupRestoreUtilInitialize` uses an unverified 16-byte `BackupRestoreUtilInitParam` (`size`, `reserved`) layout and local initialization state (`0x81300001` already initialized, `0x81300002` invalid argument); `sceBackupRestoreUtilTerminate` takes no parameters and clears that state, returning `0`. Initialized calls to the other 19 exports call `NotImplemented_nid_no_patch(__func__)`. Closes when: signatures and parameter layout are verified on a PS5.
