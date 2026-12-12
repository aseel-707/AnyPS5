# libSceIdu

## add Unknown function info

- [sceIduInit and sceIduTerm](../../../core/libs/prx/libSceIdu/Export.cpp) (libSceIdu) - `sceIduInit` validates a non-null 8-byte parameter block (`size == 8`) via guest copies and tracks local initialized state under a mutex, returning `0xFFFFFF9B` when already initialized; `sceIduTerm` clears that state and returns 0. The `0xFFFFFF9B` already-initialized code and the meaning of the second 32-bit word are unverified on console hardware, and the remaining 19 exports still return their pre-initialization answers.
