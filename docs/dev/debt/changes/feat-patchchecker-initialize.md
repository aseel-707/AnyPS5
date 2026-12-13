# libScePatchCheckerClient

## add Silent stubs

- [scePatchCheckerInitialize and scePatchCheckerTerminate](../../../core/libs/prx/libScePatchCheckerClient/Export.cpp) (libScePatchCheckerClient) - tracks local-only initialization state under a mutex, returning `0` on first initialization, `0x80182401` on repeated initialization, and `0` on `scePatchCheckerTerminate` whether initialized or not, without creating or connecting an IPMI client. The host lacks the `ScePatchChecker` IPMI system service, so the 10 service exports continue returning `0x80182402`.
