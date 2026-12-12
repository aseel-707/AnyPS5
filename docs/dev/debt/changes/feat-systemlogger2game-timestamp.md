# libSceSystemLogger2Game

## change [libSceSystemLogger2Game additional exports]

- [libSceSystemLogger2Game additional exports](../../../core/libs/prx/libSceSystemLogger2Game/Export.cpp) - these name/NID pairs are present in the 13.60 export inventory. `sceSystemLogger2GameGetTimestamp` takes a `SceSystemLogger2Timestamp*` and writes the same 0x30-byte secure-clock timestamp as `libSceSystemLogger2`; the local backend does not model this module's IPMI client initialization. `sceSystemLogger2GameSetEvent` validates the `libSceSystemLogger2` event record layout via guest copies (returning `0x818C0002` for invalid or unreadable fields while preserving `errno`) and returns `0x818C000E` because the console logger daemon is absent. Timestamp layout was read from fw 13.42 disassembly; neither export is tested on a console.
