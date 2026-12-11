# libSceVorbisDec

## change [sceVorbisDecGetDecodePriority]

- [sceVorbisDecGetDecodePriority](../../../core/libs/prx/libSceVorbisDec/Export.cpp) (libSceVorbisDec) - implemented as `(void* vf, int* priority)` returning `0`, `OV_EINVAL` for null/unopened handles or null `priority`, and `OV_EFAULT` for unwritable guest pointers, using per-handle priority defaulting to 40 (PS5 AJM audio codec range 20..100); exact signature and error codes are unverified on a PS5. Closes when: measured on a PS5

## change [sceVorbisDecGetLastDecodeError]

- [sceVorbisDecGetLastDecodeError](../../../core/libs/prx/libSceVorbisDec/Export.cpp) (libSceVorbisDec) - implemented as `(void* vf)` returning the last `OV_*` decode/seek/control error recorded on the handle (`0` when none, `OV_EINVAL` for null/unopened handles); exact signature and error codes are unverified on a PS5. Closes when: measured on a PS5

## change [sceVorbisDecSetDecodePriority]

- [sceVorbisDecSetDecodePriority](../../../core/libs/prx/libSceVorbisDec/Export.cpp) (libSceVorbisDec) - implemented as `(void* vf, int priority)` validating range 20..100 (matching PS5 AJM audio codec priority bounds) and returning `0` or `OV_EINVAL`; priority is stored per handle without hardware AJM scheduling, and exact signature and error codes are unverified on a PS5. Closes when: measured on a PS5
