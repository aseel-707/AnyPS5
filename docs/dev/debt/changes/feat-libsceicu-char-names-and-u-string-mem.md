# libSceIcu

## add Functional

- [Unicode character names](../../../core/libs/prx/libSceIcu/CharNames.cpp) (libSceIcu) - `u_charName`, `u_charFromName`, and `u_enumCharNames` wrap ICU 78.1 `unames.cpp` backed by embedded `unames.icu` data. Guest buffers, status pointers, and enumeration callbacks are validated with `GuestCopyIn_nid_no_patch`, `GuestCopyOut_nid_no_patch`, `GuestWritable_nid_no_patch`, and executable-address checks, faulting invalid pointers via `GuestFault_nid_no_patch` while preserving `errno`. Console behavior is unverified. Closes when: compared with a console.
- [UTF-16 string and memory guest faults](../../../core/libs/prx/libSceIcu/Copy.cpp) (libSceIcu) - `u_strcpy`, `u_strncpy`, `u_strcat`, `u_strncat`, `u_memcpy`, `u_memmove`, `u_memset`, `u_memchr`, `u_memrchr`, `u_strchr`, `u_strrchr`, `u_strcmpCodePointOrder`, `u_strncmpCodePointOrder`, `u_strspn`, `u_strcspn`, `u_strpbrk`, `u_strtok_r`, `u_countChar32`, `u_unescape`, `u_austrcpy`, `u_austrncpy`, `u_uastrcpy`, and `u_uastrncpy` route invalid guest pointer accesses through `GuestFault_nid_no_patch` while preserving `errno`. Console fault behavior is unverified. Closes when: compared with a console.
