# libSceNpSpeechToText

## remove | `sceNpSpeechToTextInitialize` | `WuUZSVsrAUM` |

## add Silent stubs

- [sceNpSpeechToTextInitialize, sceNpSpeechToTextTerminate](../../../core/libs/prx/libSceNpSpeechToText/Export.cpp) (libSceNpSpeechToText) - `sceNpSpeechToTextInitialize` validates the 64-byte parameter (`0x20000` at offset 0, bytes `0x04..0x3f` zero) via `GuestCopyIn_nid_no_patch` and returns `0` after setting a local host-side initialized flag (or `0x8193F001` on double initialization); `sceNpSpeechToTextTerminate` clears that flag and returns `0` when initialized without starting or tearing down a console speech-to-text service. Closes when: measured on a PS5. Labels: console, tested.

## change [The uninitialized answers]

- [The uninitialized answers](../../../core/libs/prx/libSceNpSpeechToText/Export.cpp) (libSceNpSpeechToText) - `sceNpSpeechToTextCreateContext`, `sceNpSpeechToTextDestroyContext`, `sceNpSpeechToTextGetEvent`, `sceNpSpeechToTextStart` and `sceNpSpeechToTextStop` return `0x8193F000` while uninitialized and throw via `NotImplemented_nid_no_patch` once initialized, because their initialized paths and argument ABIs have not been verified on a console. Closes when: measured on a PS5. Labels: console, tested.
