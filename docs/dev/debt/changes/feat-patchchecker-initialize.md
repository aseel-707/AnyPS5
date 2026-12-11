# libScePatchCheckerClient

## add Functional

- [scePatchCheckerInitialize and scePatchCheckerTerminate](../../../core/libs/prx/libScePatchCheckerClient/Export.cpp) (libScePatchCheckerClient) - tracks initialization state under a mutex, returning `0x80182401` on repeated initialization and `0` on `scePatchCheckerTerminate` whether initialized or not. The host has no `ScePatchChecker` IPMI system service, so no IPMI client is created or connected and the 10 service exports continue returning `0x80182402`.
