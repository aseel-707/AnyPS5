# libSceHmd

## add Functional

- [libSceHmd internal configuration and output min-color state](../../../core/libs/prx/libSceHmd/Export.cpp) (libSceHmd) - `sceHmdInternal{Get,Set}VirtualDisplay{Size,Depth,Height}`, `sceHmdInternal{Get,Set}Brightness`, `sceHmdInternal{Get,Set}IPD`, `sceHmdInternal{Get,Set}IpdSettingEnableForSystemService`, `sceHmdInternal{Get,Set}Debug{Mode,TextMode,SocialScreenMode}`, `sceHmdInternal{Get,Set}DemoMode`, `sceHmdSetVr2dEnable`, `sceHmdDistortionSetOutputMinColor` and `sceHmdReprojectionSetOutputMinColor` maintain host-side module state without physical PSVR hardware or system-service IPC; firmware upper bounds and default values are unmeasured on PS5.
- [libSceHmd handle-gated internal device, LED and 3D audio send calls](../../../core/libs/prx/libSceHmd/Export.cpp) (libSceHmd) - `sceHmdInternalGetEyeStatus`, `sceHmdInternalGetDeviceInformationByHandle`, `sceHmdInternalGetStatusReport`, `sceHmdInternalBindDeviceWithUserId`, `sceHmdInternalSetLedOn`, `sceHmdInternalSetM2LedOn`, `sceHmdInternalSetM2LedBrightness`, `sceHmdInternalGetDefaultLedData` and `sceHmdInternalSetDefaultLedData` validate arguments and return `NotInitialized` or `InvalidHandle` on the disconnected-headset path; `sceHmdInternal3dAudioSendData` validates port, buffer readability and size, then returns `AudioNotOpened` matching `sceHmdInternal3dAudioClose`. Connected-headset and opened-audio behavior remain unimplemented.

## change [sceHmdInternalGetDefaultLedData]

- [sceHmdInternalGetDefaultLedData](../../../core/libs/prx/libSceHmd/Export.cpp) takes an unused handle, a 32-bit mask output and a nine-byte LED output. Output sizes match the paired setter; mask bits and LED payload semantics remain unresolved. On the disconnected-headset path it validates non-null outputs and returns `NotInitialized` or `InvalidHandle`.
