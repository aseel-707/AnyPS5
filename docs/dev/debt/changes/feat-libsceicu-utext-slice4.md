# libSceIcu

## add Functional

- [ICU UText C API exports](../../../core/libs/prx/libSceIcu/UText.cpp) implement `utext_setup`, `utext_openUChars`, `utext_openConstUnicodeString`, and 21 `utext_*_nid_postfix` exports (`openUTF8`, `clone`, `equals`, `nativeLength`, `isLengthExpensive`, `char32At`, `current32`, `next32`, `previous32`, `next32From`, `previous32From`, `getNativeIndex`, `setNativeIndex`, `moveIndex32`, `getPreviousNativeIndex`, `extract`, `isWritable`, `hasMetaData`, `replace`, `copy`, `freeze`) via vendored ICU 78.1 with guest-pointer checks and `APS5_VABI` provider tables; `utext_openUnicodeString_nid_postfix`, `utext_openReplaceable_nid_postfix`, and `utext_openCharacterIterator_nid_postfix` remain `NotImplemented_nid_no_patch`. Closes when: those C++-object open exports are implemented and verified on a console.
