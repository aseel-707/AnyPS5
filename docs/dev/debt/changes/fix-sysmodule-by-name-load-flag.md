# libSceSysmodule

## change [sceSysmoduleLoadModuleByNameInternal]

- [sceSysmoduleLoadModuleByNameInternal](../../../core/libs/prx/libSceSysmodule/Export.cpp) (libSceSysmodule) - firmware 4.03 `libSceSysmodule.sprx` uses `sceKernelLoadStartModuleForSysmodule`, which ORs 0x10000 into the flags. Here flags equal to 0x10000 take that helper, which forwards to `sceKernelLoadStartModule` with flags 0 and marks no system module; for other flags we strip that implicit bit. Other nonzero bits still get EINVAL from the host public loader and their effects are unknown. A null name gets EINVAL. The loader receives `args`, `argp`, null options and `res` for each `/<root>/<tier>/lib/<name>.<ext>` until a positive result or the last error. Firmware tries sandbox, `system_ex` and `system` roots with `priv_ex`, `common_ex`, `priv` and `common` tiers for .sprx before .prx. Only `/<sandbox>/common/lib/` and `/system/common/lib/` map to `libs/<name>.prx` here. Other candidates fall through.
