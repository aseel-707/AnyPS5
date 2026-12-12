# libkernel_sys

## remove `2M+dFM8Wmq4`
## remove `YbAunrti+54`
## remove `XujojypwYYc`
## remove `nTc+tFajGqQ`
## remove `P0jjY6bxakI`

## add Functional

- [`__sys_kqueueex`](../../../core/libs/prx/libkernel_sys/AdditionalExports.cpp) (libkernel_sys) creates a named kqueue descriptor via `KernelKqueueEx_nid_no_patch` when `flags == 0` and throws `NotImplemented_nid_no_patch` for non-zero flags. Guest names are copied with a 32-byte cap (`ENAMETOOLONG` when longer, `EFAULT` when unreadable), matching `sceKernelCreateEqueue` rather than console-measured truncation behavior. Unverified on a console. Closes when: compared with a retail PS5.
- [`__sys_dl_get_list`, `__sys_dl_get_info`, `__sys_dynlib_get_list2` and `__sys_dynlib_get_info2`](../../../core/libs/prx/libkernel_sys/AdditionalExports.cpp) (libkernel_sys) forward to `sceKernelGetModuleList`, `sceKernelGetModuleInfo`, `sceKernelGetModuleList2` and `sceKernelGetModuleInfo2`, converting non-zero `SCE_KERNEL_ERROR_*` results to `-1` with guest errno `result & 0xFFFF`. They inherit the module-list and module-info limitations in [libkernel debt](libkernel.md). Unverified on a console. Closes when: compared with a retail PS5.

# libkernel_web

## add Functional

- [`__sys_kqueueex`, `__sys_dl_get_list`, `__sys_dl_get_info`, `__sys_dynlib_get_list2` and `__sys_dynlib_get_info2`](../../../core/libs/prx/libkernel_web/Export.cpp) (libkernel_web) forward to the corresponding `libkernel_sys` helpers, assuming the same prototypes and POSIX errno behavior. Whether the console's `libkernel_web` variants differ from `libkernel_sys` is not known. Closes when: compared with the console.
