# libSceAudioOut

## remove [sceAudioOutOpenEx]
## remove [sceAudioOutDeviceIdOpen]
## remove [sceAudioOutPtOpen]
## remove [sceAudioOutPtClose]
## remove [sceAudioOutPtGetLastOutputTime]
## remove [sceAudioOutExPtOpen]
## remove [sceAudioOutExPtClose]
## remove [sceAudioOutExPtGetLastOutputTime]
## remove [sceAudioOutExGetLastOutputTime]
## remove [sceAudioOutExConfigureOutputMode]
## remove [sceAudioOutExSystemInfoIsSupportedAudioOutExMode]
## remove [sceAudioOutExGetSystemInfo]
## remove [sceAudioOutExGetOutputInfo]
## remove [sceAudioOutSysConfigureOutputMode]
## remove [sceAudioOutSysGetMonitorInfo]
## remove [sceAudioOutSysHdmiMonitorInfoIsSupportedAudioOutMode]
## remove [sceAudioOutSysGetSystemInfo]
## remove [sceAudioOutSysGetOutputInfo]
## remove [sceAudioOutSetPadSpkVolume]
## remove [sceAudioOutSetAllMute]
## remove [sceAudioOutSetVolumeDown]
## remove [sceAudioOutGetHandleStatusInfo]
## remove [sceAudioOutGetSimulatedBusUsableStatusByBusType]
## remove [sceAudioOutAttachToApplicationByPid]
## remove [sceAudioOutDetachFromApplicationByPid]
## remove [sceAudioOutGetFocusEnablePid]
## remove [sceAudioOut2PortRegister]
## remove [sceAudioOut2PortUnregister]
## remove `sceAudioOut2GetSystemDebugState`
## remove `sceAudioOut2GetLoContextParam`
## remove `sceAudioOut2LoPortGetParam`
## remove `sceAudioOut2GetLoContextHandle`
## remove `sceAudioOut2GetMainUserHandle`
## remove `sceAudioOut2GetDebugMemoryInfo`
## remove `sceAudioOutSysGetLastOutputTime`

## add Functional

- [sceAudioOutOpenEx, sceAudioOutDeviceIdOpen, sceAudioOutPt* and sceAudioOutExPt*](../../../core/libs/prx/libSceAudioOut/src/AudioOut.cpp) (libSceAudioOut) - `sceAudioOutOpenEx`, `sceAudioOutDeviceIdOpen` and `sceAudioOutPtOpen` forward to `sceAudioOutOpen` after validating parameters; `sceAudioOutExPtOpen` forwards to `sceAudioOutExOpen`. `sceAudioOutPtClose`/`sceAudioOutExPtClose` close matching ports and `*GetLastOutputTime` (including `sceAudioOutExGetLastOutputTime` and `sceAudioOutSysGetLastOutputTime`) report the port's last output timestamp via checked guest writes preserving `errno`. Device-ID routing and console-specific passthrough semantics are unmeasured. Closes when: measured on a PS5.

- [sceAudioOutEx* and sceAudioOutSys* info/mode queries](../../../core/libs/prx/libSceAudioOut/src/AudioOut.cpp) (libSceAudioOut) - `sceAudioOutExConfigureOutputMode`, `sceAudioOutExGetSystemInfo`, `sceAudioOutExGetOutputInfo`, `sceAudioOutExSystemInfoIsSupportedAudioOutExMode`, `sceAudioOutSysConfigureOutputMode`, `sceAudioOutSysGetMonitorInfo`, `sceAudioOutSysHdmiMonitorInfoIsSupportedAudioOutMode`, `sceAudioOutSysGetSystemInfo` and `sceAudioOutSysGetOutputInfo` track the configured Ex/Sys mode and target and expose host-side mode support masks (`0x61F` for Ex, bit 5 for Sys TrueHD MAT) with checked guest memory access preserving `errno`. Struct layouts and hardware EDID/HDMI descriptors are unmeasured. Closes when: measured on a PS5.

- [sceAudioOutSetPadSpkVolume, sceAudioOutSetAllMute, sceAudioOutSetVolumeDown, status and PID focus](../../../core/libs/prx/libSceAudioOut/src/AudioOut.cpp) (libSceAudioOut) - `sceAudioOutSetPadSpkVolume` validates pad-speaker ports and range `0..127` and scales output gain; `sceAudioOutSetAllMute` (`0..1`) and `sceAudioOutSetVolumeDown` (`0..1`) scale mixed host output. `sceAudioOutGetHandleStatusInfo`, `sceAudioOutGetSimulatedBusUsableStatusByBusType`, `sceAudioOutAttachToApplicationByPid`, `sceAudioOutDetachFromApplicationByPid` and `sceAudioOutGetFocusEnablePid` maintain local port-status and attached-PID state with checked guest writes preserving `errno`. Exact console struct fields, error precedence and system-service PID focus are unmeasured. Closes when: measured on a PS5.

- [AudioOut2 introspection and port registration](../../../core/libs/prx/libSceAudioOut/src/AudioOut2Context.cpp) (libSceAudioOut) - `sceAudioOut2GetLoContextHandle`, `sceAudioOut2GetLoContextParam`, `sceAudioOut2LoPortGetParam`, `sceAudioOut2GetMainUserHandle`, `sceAudioOut2GetDebugMemoryInfo`, `sceAudioOut2GetSystemDebugState`, `sceAudioOut2PortRegister` and `sceAudioOut2PortUnregister` expose live local AudioOut2 context/port/user/debug state with checked guest reads/writes preserving `errno`. Exact console struct layout for `AudioOut2DebugMemoryInfo`, port registration side effects and unmapped-pointer error codes are unmeasured. Closes when: measured on a PS5.
