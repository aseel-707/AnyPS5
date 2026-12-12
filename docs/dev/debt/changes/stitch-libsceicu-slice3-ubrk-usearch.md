# libSceIcu

## remove `-Hc6XkAq-eU`

## remove `bZT8JIrrg3I`

## remove `fsgqunLD2b8`

## remove `cL3dlqTcRqk`

## remove `dC+0Pz5afr0`

## remove `+Nd4bYkEgRc`

## remove `av8J5NBkbRE`

## remove `ypOz3lP3VhE`

## remove `n6SEUE4Txvg`

## remove `4Uj1DZGlHTw`

## remove `NfGO57hqUEw`

## remove `9hkT1aMC0Rs`

## remove `tGeOQLpMGgA`

## remove `NtjY-lZG4ss`

## remove `qQMUbG5L6oE`

## add Functional

- [ICU BreakIterator exports](../../../core/libs/prx/libSceIcu/BreakIterator.cpp) wrap vendored ICU 78.1 for all 15 unprefixed `ubrk_*` exports and 7 `_nid_postfix` exports (`ubrk_openRules`, `ubrk_openBinaryRules`, `ubrk_getBinaryRules`, `ubrk_safeClone`, `ubrk_getRuleStatusVec`, `ubrk_getLocaleByType`, `ubrk_refreshUText`) with host-bridged guest `UText` support. `GuestFault_nid_no_patch` is called on null/unmapped `status` (except `ubrk_openRules` and `ubrk_safeClone` null `status`), unregistered non-null `UBreakIterator*` handles, invalid/unmapped guest strings, rule/output buffers, `UParseError`, `pBufferSize`, or `UText`/`UTextFuncs` pointers. Locale-based `ubrk_open` requires `brkitr/*.brk` data via `udata_setCommonData`. Unverified on a console. Closes when: compared with the console.
- [ICU StringSearch ICU 78.1 backend](../../../core/libs/prx/libSceIcu/StringSearch.cpp) wraps vendored ICU 78.1 for all 9 `usearch_*_nid_postfix` exports (`usearch_open`, `usearch_getCollator`, `usearch_getMatchedLength`, `usearch_next`, `usearch_reset`, `usearch_setAttribute`, `usearch_setOffset`, `usearch_setPattern`, `usearch_setText`). `GuestFault_nid_no_patch` is called on null/unmapped `status`, unregistered non-null `UStringSearch*` or `UBreakIterator*` handles, and unreadable guest locale/pattern/text pointers. Collation-backed searches require `coll/` and `brkitr/` data via `udata_setCommonData`. Unverified on a console. Closes when: compared with the console.
