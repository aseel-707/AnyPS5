# libSceNpSpeechToText

## remove | `sceNpSpeechToTextInitialize` | `WuUZSVsrAUM` |

## change [The uninitialized answers]

- [The uninitialized answers](../../../core/libs/prx/libSceNpSpeechToText/Export.cpp) (libSceNpSpeechToText) - `sceNpSpeechToTextInitialize` validates the 64-byte parameter (`0x20000` at offset 0, bytes `0x04..0x3f` zero) via `GuestCopyIn_nid_no_patch` and tracks module initialization state, returning `0x8193F001` on double initialization; `sceNpSpeechToTextTerminate` resets that state and returns `0` when initialized or `0x8193F000` when not. `sceNpSpeechToTextCreateContext`, `sceNpSpeechToTextDestroyContext`, `sceNpSpeechToTextGetEvent`, `sceNpSpeechToTextStart` and `sceNpSpeechToTextStop` still return `0x8193F000` because their initialized paths and argument ABIs have not been verified on a console. Closes when: measured on a PS5. Labels: console, tested.
