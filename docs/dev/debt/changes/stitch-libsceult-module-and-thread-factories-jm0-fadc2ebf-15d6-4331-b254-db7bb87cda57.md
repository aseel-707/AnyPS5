# libSceUlt

## change [Ult factory and creation exports]

- [Ult factory and creation exports](../../../core/libs/prx/libSceUlt/Export.cpp) (libSceUlt) - non-underscored creation exports, `sceUltModuleInitialize`/`Finalize`, `sceUltKernelThreadFactory*`, `sceUltUlthreadFactory*`, and `sceUltAbstractThreadFactory*` are absent from the supplied module; their signatures and behavior are host-designed and unverified on console hardware. `sceUltModuleInitialize`/`Finalize` reference-count module initialization and tear down ULT state on the last release; factories enforce max-thread limits (`ULT_ERROR_BUSY`), spawn real kernel pthreads or ulthreads on an internal runtime inside `workArea`, and return `ULT_ERROR_NULL` with `errno` preserved on inaccessible guest pointers. Closes when: measured on a PS5.
