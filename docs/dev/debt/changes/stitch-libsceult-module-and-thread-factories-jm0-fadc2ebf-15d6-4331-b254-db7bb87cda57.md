# libSceUlt

## change [Ult factory and creation exports]

- [Ult factory and creation exports](../../../core/libs/prx/libSceUlt/Export.cpp) (libSceUlt) - non-underscored creation exports, `sceUltModuleInitialize`/`Finalize`, `sceUltKernelThreadFactory*`, `sceUltUlthreadFactory*`, and `sceUltAbstractThreadFactory*` are absent from the supplied module; their signatures, error codes, and lifecycle contracts are unverified on console hardware. Unverified host contracts: `sceUltModuleInitialize`/`Finalize` reference-count module state and tear down on the last release while `sceUltFinalize` returns `ULT_ERROR_BUSY` if module references remain; ordinary `sceUltUlthreadJoin`/`TryJoin` reject factory-owned handles with `ULT_ERROR_STATE`; inaccessible guest pointers return `ULT_ERROR_NULL` with `errno` preserved. Closes when: measured on a PS5.
