# libScePlayGo

## change [scePlayGoSnapshot]

- [scePlayGoSnapshot](../../../core/libs/prx/libScePlayGo/Export.cpp) (libScePlayGo) - validates handle (`SCE_PLAYGO_ERROR_BAD_HANDLE`) and guest filename (`SCE_PLAYGO_ERROR_BAD_POINTER` for null or unmapped pointers, `SCE_PLAYGO_ERROR_INVALID_ARGUMENT` for empty, overlong, or directory paths), resolves the path, and writes a plain-text snapshot of PlayGo state (initialized flag, install speed, language mask, optional chunk masks, and known chunks at `LOCAL_FAST`), returning `SCE_PLAYGO_ERROR_EIO` on file I/O failure; signature follows [pgo_stub](https://github.com/drakmor/pgo_stub/blob/c95dec777563/library.h#L130) and [rps5e](https://github.com/keklick1337/rps5e/blob/7028192c3246/crates/ps5hle/src/playgo.rs#L711-L715), while the exact console file format and error codes are unverified. Closes when: measured on a PS5. Labels: console, tested.
