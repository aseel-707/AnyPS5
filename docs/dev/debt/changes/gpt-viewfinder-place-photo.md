# libScePad

## add Functional

- [scePadGetTriggerEffectState without live trigger reports](../../../core/libs/prx/libScePad/src/PadState.cpp) (libScePad) - For an enabled weapon effect, a fully pressed trigger in the sampled input maps to state 5 using the [tested live status mapping](../../../core/libs/tests/GuestPadTriggerEffects.cpp). This is a host approximation for devices without trigger telemetry. Partial travel, force thresholds and intermediate states are not inferred. A live report takes precedence.
