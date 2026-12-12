# libSceAgc

## change [sceAgcSetSubmitMode]

- [sceAgcSetSubmitMode](../../../core/libs/prx/libSceAgc/Misc/src/Suspend.cpp) (libSceAgc) - forwards to `AgcDriverSetSubmitMode_nid_postfix`, which returns `0x8a6d0005` while the driver is stopping and otherwise sets bit `0x20000` in the driver's submit flags for any nonzero mode and clears it for 0, then returns 0, matching the SDK 9.04 `oFb2hMcoJa4` flag update. What bit `0x20000` changes during submission on console hardware is not traced. Closes when: console submit-flag effect is measured. Labels: console

## change [sceAgcSuspendPointAndCheckStatus]

- [sceAgcSuspendPointAndCheckStatus](../../../core/libs/prx/libSceAgc/Export.cpp) (libSceAgc) - calls `AgcDriverSuspendPoint_nid_postfix` to enqueue the suspend boundary and check driver failure/stopping state, then returns 0. Console-specific status return codes beyond driver failure checks are unmeasured. Closes when: measured on a PS5. Labels: console

## change [`sceAgcAcbInitializeDefaultHardwareState`]

- [sceAgcAcbInitializeDefaultHardwareState](../../../core/libs/prx/libSceAgc/Export.cpp) (libSceAgc) - validates the `CommandBuffer*` guest pointer and emits a compute `DISPATCH_RESET` packet followed by `SET_SH_REG` packets initializing default compute SH registers (`0x204`-`0x206`, `0x215`-`0x21a`, `0x224`-`0x228`, `0x22a`, `0x240`-`0x24f`). Exact console packet layout and any additional parameters are unmeasured. Closes when: measured on a PS5. Labels: console

# libSceAgcVsh

## change `rPtseVo5ToI`

- Two further firmware exports remain [unwired](../../../core/libs/prx/libSceAgcVsh/Export.cpp) and unnamed: `Xvcgh9xNNkY` (reporter-trap body in Vsh; `libSceAgc.sprx` serves a real body at `va=0x5280`) and `rPtseVo5ToI` (reporter-trap in Vsh; resolves by NID hash to `sceAgcAcbInitializeDefaultHardwareState`, which `libSceAgc.sprx` serves at `va=0x940` and [libSceAgc](../../../core/libs/prx/libSceAgc/Export.cpp) implements). All five NIDs are absent from the 3.20 export inventory that generated the [stub list](../../../core/libs/prx/libSceAgcVsh/Export.cpp), and `Aozdh0bCcO0`/`MGEQMJBhdtc`/`ddU6mOWyY40`/`Xvcgh9xNNkY` remain absent from aerolib.
