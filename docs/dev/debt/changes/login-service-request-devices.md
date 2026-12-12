# libSceLoginService

## add Silent stubs

- [sceLoginServiceRequestDevices](../../../core/libs/prx/libSceLoginService/Export.cpp) - copies and records the 64-byte device request locally and returns 0 when initialized without presenting a PSN or ShellUI login overlay, because AnyPS5 has no PSN login service.
