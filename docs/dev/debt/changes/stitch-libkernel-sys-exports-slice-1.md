# libkernel_sys

## add Functional

- [Slice 1 memory, module, and process exports](../../../core/libs/prx/libkernel_sys/Export.Discovery.cpp) (libkernel_sys) — `sceKernelDirectMemoryQueryForId`, `sceKernelGetAppInfoByAppId`, `sceKernelGetAppCategoryTypeByAppId`, `sceKernelGetProcessName`, and `sceKernelSetProcessName` operate on the single host process (accepting `pid` 0, -1, or the calling pid, and `appId` 0 or 1, returning `ESRCH` for other IDs). `sceKernelSandboxPath` formats `"/"` plus `sceKernelGetFsSandboxRandomWord()` into the guest buffer. `__sys_kqueueex` validates the optional name and flags (`0` or `1`) and delegates to `kqueue` without persisting the debug name in the host kernel. `pthread_setschedother_np` follows the firmware 13.42 two-argument `(thread, priority)` form and delegates to `pthread_setprio` without applying the console's timesharing scheduling class on the host.

## remove | `__sys_dl_get_info` | `YbAunrti+54` |

## remove | `__sys_dl_get_info_2` | `lCp17SqY3Nc` |

## remove | `__sys_dl_get_list` | `XujojypwYYc` |

## remove | `__sys_dynlib_get_info2` | `nTc+tFajGqQ` |

## remove | `__sys_dynlib_get_info_for_libdbg` | `K7xiuldOPKw` |

## remove | `__sys_dynlib_get_list2` | `P0jjY6bxakI` |

## remove | `__sys_dynlib_get_list_for_libdbg` | `vpo3SbGFuEk` |

## remove | `__sys_kqueueex` | `2M+dFM8Wmq4` |

## remove | `sceKernelGetAppCategoryTypeByAppId` | `fh-Bb3wl0Vs` |

## remove | `sceKernelGetAppInfo2` | `d7xu4QDJw8Q` |

## remove | `sceKernelMapFlexibleMemoryInternal2` | `dYK287SsmDs` |

## remove | `sceKernelMapFlexibleMemoryInternal` | `z68xkNPqNRk` |

## remove | `sceKernelMapNamedFlexibleMemoryInternal2` | `n7I71nQgO3M` |

## remove | `sceKernelMapNamedSystemFlexibleMemory2` | `QS0AbROQuJM` |
