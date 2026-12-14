# libkernel

## change [AIO request ownership]

- [AIO request ownership](../../../core/libs/prx/libkernel/Aio/src/Aio.cpp) - cancelling a processing request returns `2` (`AioProcessing`) and deleting one returns `SCE_KERNEL_ERROR_EBUSY` (`0x80020010`) without removing it; `sceKernelAioDeleteRequests` throws on a mixed processing/finished batch before deleting any entry; console behavior and native cancellation guarantees are unverified, and the Lapse exploit's [`_aio_multi_delete`](https://github.com/Al-Azif/psfree-lapse/blob/b6bccb39a9e5a1a2d64e99c0d9404aad523fa4f0/src/lapse.mjs#L558-L604) does not show that path. Requests run inside submit, so only an in-flight submit is processing. The registry holds at most 511 undeleted submissions, reserves a Multiple batch together and never reuses positive ids; exhaustion throws (console limits unmeasured). A thrown transfer releases unpublished reservations without undoing earlier ones. Background execution needs atomic retention of native file and archive/shm metadata across close/dup2.

# libSceAppContent

## change [sceAppContentDownload0Expand, sceAppContentDownload0Shrink, sceAppContentDownload1Shrink and sceAppContentDownload2Shrink]

- [sceAppContentDownload0Expand, sceAppContentDownload0Shrink, sceAppContentDownload1Shrink and sceAppContentDownload2Shrink](../../../core/libs/prx/libSceAppContent/Export.cpp) (libSceAppContent) - how the system service treats the size is unverified on a console. The `libSceAppContent.sprx` in the `fakelib/` of a PPSA01649 01.055.000 dump (SHA-256 `b3e8cbe8f324ca1b`..., firmware unknown, read from disassembly) returns `NOT_INITIALIZED`, then forwards one 8-byte argument to the service; only the `/download2` pair answers `PARAMETER` for 0 first. PPSA01649 passes a size in GiB shifted left by 10 and retries after `0x80d90008`; [dlc_emu](https://github.com/drakmor/dlc_emu/blob/fcf69b16d46a9850578bce19dc2c1b4dc867cbb5/src/dlc_modules/sceappcontent_exports.cpp#L233-L247) declares a mount point instead and forwards it unchecked. `Download0Expand` raises the `/download0` quota to that many MiB, never answers `0x80d90008` and throws for 0; the shrink functions throw after their checks.
