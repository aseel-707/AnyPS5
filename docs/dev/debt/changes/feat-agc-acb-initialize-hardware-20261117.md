# libSceAgc

## remove sceAgcAcbInitializeDefaultHardwareState

## add Functional

- [sceAgcAcbInitializeDefaultHardwareState](../../../core/libs/prx/libSceAgc/Unimplemented.cpp) copies the active initialized context's compute-default packets, or returns null when none exist. Its signature and allocation/callback behavior come from static PPSA06652 compatibility code, not authenticated firmware or a new console measurement. Three published console cases cover only the uninitialized null return. Initialized versions 8, 10 and 13 are tested against the shared register tables; active selection, capacity failure and callback behavior lack console measurements. A null buffer after initialization throws and a missing growth callback returns null instead of reproducing the module's invalid dereference. Invalid host pointers and concurrent writes to the same buffer remain unmeasured.
