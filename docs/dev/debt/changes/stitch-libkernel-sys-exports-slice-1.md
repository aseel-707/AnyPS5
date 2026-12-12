# libkernel_sys

## add Functional

- [Slice 1 memory, module, and process exports](../../../core/libs/prx/libkernel_sys/Export.Discovery.cpp) (libkernel_sys) — `sceKernelDirectMemoryQueryForId`, `sceKernelGetAppInfoByAppId`, `sceKernelGetAppCategoryTypeByAppId`, `sceKernelGetProcessName`, and `sceKernelSetProcessName` operate on the single host process (accepting `pid` 0, -1, or the calling pid, and `appId` 0 or 1, returning `ESRCH` for other IDs). `sceKernelSandboxPath` formats `"/"` plus `sceKernelGetFsSandboxRandomWord()` into the guest buffer. `__sys_kqueueex` validates the optional name and flags (`0` or `1`) and delegates to `kqueue` without persisting the debug name in the host kernel.
