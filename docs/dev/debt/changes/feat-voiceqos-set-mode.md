# libSceVoiceQoS

## add Functional

- [sceVoiceQoSSetMode](../../../core/libs/prx/libSceVoiceQoS/Export.cpp) (libSceVoiceQoS) - takes a single `int32_t` mode (`0` normal, `1` HQ), returns `0x804E0901` before initialization and `0x804E0902` for other values, and updates connection bitrate bounds between normal (`3850..7300` or `3850..22533`) and HQ (`24000..48000`) while resetting to normal on End/Init. The signature and mode values are inferred because the export is absent from the inspected firmware modules. Closes when: measured on a PS5 or confirmed from a firmware module exporting `sceVoiceQoSSetMode`.
