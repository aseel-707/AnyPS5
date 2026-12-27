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

- [ICU BreakIterator exports](../../../core/libs/prx/libSceIcu/BreakIterator.cpp) wrap vendored ICU 78.1 for all 22 `ubrk_*` exports with host-bridged guest `UText` support. Unverified on a console. `GuestFault_nid_no_patch` fires on invalid/unmapped guest pointers, buffers, handles, non-executable `UTextFuncs`, or invalid `UText` chunk metadata (except null `status` in `ubrk_openRules`/`ubrk_safeClone`). As host-side deadlock/corruption guards (not console-verified), `GuestFault_nid_no_patch` also fires on same-thread reentry into an active `UBreakIterator*` (including during `ubrk_setUText`/`ubrk_refreshUText` preparation and `ubrk_close`) and on contended cross-object locks inside guest `UText` callbacks. Binary-rule `RBBIDataHeader` bounds, trie entries, and lookahead ordering are validated before ICU intake. Locale-based `ubrk_open` uses the source-built break data. `ubrk_getAvailable` also faults for a negative index or one equal to the count, where `locavailable.cpp` reads outside its array. Closes when: compared with the console.

## change [ICU string search exports]

- [ICU string search exports](../../../core/libs/prx/libSceIcu/StringSearch.cpp) wrap vendored ICU 78.1 for all 9 `usearch_*_nid_postfix` exports. Unverified on a console. `GuestFault_nid_no_patch` fires on null/unmapped `status`, unregistered non-null `UStringSearch*`/`UBreakIterator*` handles, and unreadable guest pointers. As host-side deadlock/corruption guards (not console-verified), `GuestFault_nid_no_patch` also fires on same-thread reentry with an already active `UStringSearch*` or bound `UBreakIterator*` and on contended cross-object locks inside guest `UText` callbacks. Because the PS5 `libSceIcu` inventory has no `usearch_close` export, opened searches remain retained until process exit. Collation-backed searches require `coll/` and `brkitr/` data via `udata_setCommonData`. Closes when: compared with the console.
