# libSceSrcUtl

## change [sceSrcUtilityCreateEx, sceSrcUtilityInitialize, sceSrcUtilityInitializeEx, sceSrcUtilityFinalize, sceSrcUtilityDeleteEx, sceSrcUtilityFlush and sceSrcUtilityResample]

- [sceSrcUtilityCreateEx, sceSrcUtilityInitialize, sceSrcUtilityInitializeEx, sceSrcUtilityFinalize, sceSrcUtilityDeleteEx, sceSrcUtilityFlush, sceSrcUtilityGetDelaySamples, sceSrcUtilityResample and sceSrcUtilityTerminateEx](../../../core/libs/prx/libSceSrcUtl/Export.cpp) (libSceSrcUtl) - execute end-to-end sample rate conversion through AJM codec 19 (`libswresample`), preserving firmware 13.42 argument validation and the 0x9678-byte handle layout (`0xDEADBEEFBAADF00D` at 0x9470, priority at 0x2C, state at 0x30, AJM context at 0x9478). `GetDelaySamples` queries `swr_get_delay` via `sceAjmBatchJobGetResampleInfo`; `TerminateEx` unregisters codec 19, finalizes the AJM context, and clears `*context` (its exact ABI and null-path return value are unmeasured). AJM uses default `SwrContext` filter settings for modes 0-2. Closes when: measured on a PS5.

## remove [sceSrcUtilityFinalize, sceSrcUtilityFlush, sceSrcUtilityGetDelaySamples, sceSrcUtilityInitialize, sceSrcUtilityInitializeEx and sceSrcUtilityResample]

## remove [sceSrcUtilityCreateEx, sceSrcUtilityDeleteEx and sceSrcUtilityTerminateEx]
